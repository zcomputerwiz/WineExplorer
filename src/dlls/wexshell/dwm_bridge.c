/*
 * WineExplorer Desktop Environment - bridge from the DWM broker to the desktop compositor
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/* docs/DWM_ARCHITECTURE.md section 4: application DLL -> broker -> this bridge -> wexhost -> the compositor.
 * The bridge waits for broker changes and hands the ones the compositor draws to wexhost. It only
 * runs while composition is on. Nothing here draws, and nothing here is needed for the attributes to read back. */

#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <wexhost.h>
#include "wine/debug.h"
#include "wine/dwm_protocol.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexshell);

#define DWM_BRIDGE_RETRY_MS   50     /* while a window waits for its X window or wex handle */
#define DWM_BRIDGE_IDLE_MS    1000   /* no broker */
#define DWM_BRIDGE_PENDING    64     /* first size of the table of windows with effects */
#define DWM_BRIDGE_RETRIES    200    /* retry passes (DWM_BRIDGE_RETRY_MS apart) for a window without an identity yet */

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWA_MICA_EFFECT
#define DWMWA_MICA_EFFECT 1029
#endif

HRESULT WINAPI WexDwmpPoll( UINT64 since_revision, DWORD cursor, void *out, DWORD *out_len );
HRESULT WINAPI WexDwmpThumbList( UINT64 since_revision, void *out, DWORD *out_len );

struct pending
{
    HWND hwnd;
    DWORD radius;
    BOOL dark;
    DWORD backdrop_type;
    DWORD mica_effect;
    DWORD blur;   /* DWM_WINE_BLUR_* */
    DWORD tint;   /* DWM_ATTR_WINE_TINT */
    DWORD rgn[2]; /* DWM_ATTR_WINE_RGN_LT, _RB */
    DWORD frame;  /* DWM_ATTR_WINE_FRAME: 0 none, 1 Windows 10/11, 2 Aero, 3 flat8 */
    WEX_WM_IDENTITY identity;  /* the surface and scale the effects were applied to */
    BOOL identity_valid;
    int tries;
};

/* Live thumbnails (P8): the broker list is resolved by wexhost on every update,
 * since a window may acquire its backend identity after registration. */
static struct dwm_thumb thumb_list[DWM_THUMB_MAX];
static unsigned int thumb_list_count;
static UINT64 thumb_revision;
static BOOL thumbs_waiting;

/* The broker's thumbnail flags map one-to-one onto the compositor's (equal values); fill the destination's flags,
 * opacity and the two rectangles from the broker record */
static void thumb_fill( UINT32 *flags, UINT32 *opacity, INT32 *dest, INT32 *source, const struct dwm_thumb *t )
{
    *flags = (t->flags & DWM_THUMB_VISIBLE ? WEX_THUMB_VISIBLE : 0) | (t->flags & DWM_THUMB_HAS_SOURCE ? WEX_THUMB_HAS_SOURCE : 0);
    *opacity = t->opacity;
    memcpy( dest, t->dest_rect, sizeof(t->dest_rect) );
    memcpy( source, t->source, sizeof(t->source) );
}

static void sync_thumbnails( BOOL have_broker )
{
    unsigned char buf[sizeof(struct dwm_thumb_list_reply) + DWM_THUMB_MAX * sizeof(struct dwm_thumb)];
    const struct dwm_thumb_list_reply *reply = (const struct dwm_thumb_list_reply *)buf;
    WEX_WINDOW_THUMB out[WEX_THUMB_MAX];
    DWORD len = sizeof(buf), i, count = 0;
    DWORD err;
    BOOL visible = FALSE;

    thumbs_waiting = FALSE;
    if (!have_broker) thumb_list_count = 0, thumb_revision = 0;
    else
    {
        err = WexDwmpThumbList( thumb_revision, buf, &len );
        if (err || len < sizeof(*reply) || reply->count > DWM_THUMB_MAX ||
            len < sizeof(*reply) + reply->count * sizeof(struct dwm_thumb))
            thumbs_waiting = TRUE; /* retry a notification whose list could not be read */
        else if (reply->count || reply->revision != thumb_revision)
        {
            memcpy( thumb_list, buf + sizeof(*reply), reply->count * sizeof(struct dwm_thumb) );
            thumb_list_count = reply->count;
            thumb_revision = reply->revision;
            TRACE( "%u thumbnails, revision %I64u\n", thumb_list_count, thumb_revision );
        }
    }
    for (i = 0; i < thumb_list_count; i++)
    {
        const struct dwm_thumb *t = &thumb_list[i];
        out[count].dest = UlongToHandle( t->dest );
        out[count].src = UlongToHandle( t->src );
        if (t->flags & DWM_THUMB_VISIBLE) visible = TRUE;
        if ((t->flags & DWM_THUMB_VISIBLE) && IsWindow(out[count].dest) && IsWindow(out[count].src))
        {
            WEX_WM_IDENTITY identity;
            if (WexWmGetEffectIdentity(out[count].dest, &identity) ||
                WexWmGetEffectIdentity(out[count].src, &identity)) thumbs_waiting = TRUE;
        }
        thumb_fill( &out[count].flags, &out[count].opacity, out[count].dest_rect, out[count].source_rect, t );
        count++;
    }
    err = WexWmApplyThumbnails( out, count );
    if (visible && err == ERROR_NOT_READY) thumbs_waiting = TRUE;
}

static HANDLE bridge_thread, bridge_stop;
static HDESK bridge_desktop;
/* Every window with effects, applied or waiting; grown as needed, a gone window's slot is reused. */
static struct pending *pending;
static unsigned int pending_count;
static BOOL materials_on;
/* Only the bridge thread and its out-of-context WinEvent callback use this. */
static BOOL windows_changed;

static void CALLBACK bridge_window_event( HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                          LONG object, LONG child, DWORD thread, DWORD time )
{
    if (!hwnd || object != OBJID_WINDOW || child != CHILDID_SELF) return;
    if (event == EVENT_OBJECT_CREATE || event == EVENT_OBJECT_DESTROY ||
        event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_LOCATIONCHANGE)
        windows_changed = TRUE;
}

/* Called before starting the bridge, or after its thread has finished. */
static void reset_bridge_state(void)
{
    DWORD err;
    free( pending );
    pending = NULL;
    pending_count = 0;
    thumb_list_count = 0;
    thumb_revision = 0;
    thumbs_waiting = FALSE;
    err = WexWmApplyThumbnails( NULL, 0 );
    if (err) WexWmApplyThumbnails( NULL, 0 ); /* one bounded retry for a remote scene clear */
}

/* DWMWCP_DEFAULT is square except for glass frames, which the compositor rounds; the corner policy of a theme era
 * comes with the open styles (P13) */
static DWORD corner_radius( DWORD preference )
{
    switch (preference)
    {
    case 1: return WEX_CORNER_SQUARE;  /* DWMWCP_DONOTROUND */
    case 2: return 8;   /* DWMWCP_ROUND */
    case 3: return 4;   /* DWMWCP_ROUNDSMALL */
    default: return 0;  /* DEFAULT */
    }
}

/* The DwmMaterials gate (HKCU\Software\WineExplorer\Shell), read once at thread start: off by default, and
 * forced off by high contrast or a disabled transparency, so the backdrop is never drawn in those modes. */
static void read_materials_gate(void)
{
    DWORD value = 0, size = sizeof(value);
    HIGHCONTRASTW hc;

    materials_on = FALSE;
    if (RegGetValueW( HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", L"DwmMaterials",
                      RRF_RT_REG_DWORD, NULL, &value, &size ) != ERROR_SUCCESS || !value) return;
    materials_on = TRUE;
    memset( &hc, 0, sizeof(hc) );
    hc.cbSize = sizeof(hc);
    if (SystemParametersInfoW( SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0 ) && (hc.dwFlags & HCF_HIGHCONTRASTON))
    {
        materials_on = FALSE;
        return;
    }
    if (RegGetValueW( HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      L"EnableTransparency", RRF_RT_REG_DWORD, NULL, &value, &size ) == ERROR_SUCCESS && !value)
        materials_on = FALSE;
    TRACE( "materials gate %s\n", materials_on ? "on" : "off" );
}

/* The backdrop the compositor draws for a window: Mica for the main-window and tabbed backdrops, or when the
 * app asked for the Mica effect without opting out; Acrylic for the transient backdrop (type 3); else the blur
 * or gradient asked for through DwmEnableBlurBehindWindow or ACCENT_POLICY, with its tint and region. */
static WEX_WINDOW_EFFECT pending_effect( const struct pending *p )
{
    WEX_WINDOW_EFFECT effect = { 0 };
    DWORD mode = p->blur & DWM_WINE_BLUR_MODE;
    struct wex_material_blend blend;

    effect.tint = p->tint;
    effect.radius = p->frame == 3 ? 0 : p->radius;
    effect.default_radius = p->frame == 3 ? 0 : (p->frame ? (p->frame == 2 ? 6 : 8) : 0);
    effect.shadow = p->frame != 0 && p->frame != 3;
    effect.dark = p->dark;
    effect.materials = materials_on;
    SetRect( &effect.region, (SHORT)LOWORD( p->rgn[0] ), (SHORT)HIWORD( p->rgn[0] ),
             (SHORT)LOWORD( p->rgn[1] ), (SHORT)HIWORD( p->rgn[1] ) );

    if ((p->backdrop_type == 2 || p->backdrop_type == 4) || (p->mica_effect && p->backdrop_type != 1))
        effect.kind = WEX_EFFECT_MICA;
    else if (p->backdrop_type == 3)
        effect.kind = WEX_EFFECT_ACRYLIC;
    else if (mode != DWM_WINE_BLUR_NONE)
    {
        effect.kind = mode == DWM_WINE_BLUR_ACRYLIC ? WEX_EFFECT_ACRYLIC :
                      mode == DWM_WINE_BLUR_GRADIENT ? WEX_EFFECT_GRADIENT : WEX_EFFECT_BLUR;
        effect.tinted = !!(p->blur & DWM_WINE_BLUR_TINTED);
        effect.has_region = !!(p->blur & DWM_WINE_BLUR_REGION);
    }
    /* a material without the app's own tint gets the shared default (wexhost.h), so both compositors draw the same */
    if (!effect.tinted)
    {
        /* the tabbed backdrop (Mica Alt) is Mica on the wire, with its own tint */
        DWORD tint_kind = (effect.kind == WEX_EFFECT_MICA && p->backdrop_type == 4) ? WEX_EFFECT_MICA_ALT : effect.kind;
        if (wex_material_default_tint( tint_kind, effect.dark, &effect.tint )) effect.tinted = TRUE;
        /* the material's own look (no tint of the app's): the luminosity and colour blend, where the composer has it */
        if (effect.tinted && wex_material_default_blend( tint_kind, effect.dark, &blend ))
            effect.blend = WEX_BLEND_PACK( blend.lum_y, blend.lum_opacity, blend.tint_alpha );
    }
    if (p->frame == 3)
    {
        /* flat8 owns an opaque accent frame; no compositor backdrop is allowed to show through it. */
        effect.kind = WEX_EFFECT_NONE;
        effect.blend = 0;
        effect.tinted = FALSE;
        effect.has_region = FALSE;
    }
    return effect;
}

static DWORD (WINAPI *apply_effects_ex)( HWND, const WEX_WINDOW_EFFECT *, DWORD, WEX_WM_EFFECT_RESULT * );
static BOOL apply_effects_ex_resolved;

/* 1 applied, 0 waiting for identity/backend, -1 the window is gone. */
static int apply_window( HWND hwnd, struct pending *p )
{
    WEX_WINDOW_EFFECT effect;
    WEX_WM_EFFECT_RESULT result;
    WEX_WM_IDENTITY identity;

    if (!IsWindow( hwnd )) return -1;
    if (WexWmGetEffectIdentity( hwnd, &identity )) return 0;
    effect = pending_effect( p );
    if (!apply_effects_ex_resolved)
    {
        HMODULE host = GetModuleHandleW( L"wexhost.dll" );
        apply_effects_ex = host ? (void *)GetProcAddress( host, "WexWmApplyEffectsEx" ) : NULL;
        apply_effects_ex_resolved = TRUE;
    }
    /* a wexhost without the sized export does not know the blend: the original call, the tint is drawn over */
    if (apply_effects_ex) apply_effects_ex( hwnd, &effect, sizeof(effect), &result );
    else WexWmApplyEffects( hwnd, &effect, &result );
    if (!result.retry)
    {
        p->identity = identity;
        p->identity_valid = TRUE;
    }
    return !result.retry;
}

static BOOL same_identity( const WEX_WM_IDENTITY *a, const WEX_WM_IDENTITY *b )
{
    return a->backend == b->backend && a->window == b->window && a->scale == b->scale &&
           !strcmp( a->handle, b->handle );
}

/* Whether a window whose effects were applied has a new X window, Wayland surface or Wayland scale since;
 * none of these changes the broker revision. A window without an identity at the moment has not moved yet. */
static BOOL effects_moved( const struct pending *p )
{
    WEX_WM_IDENTITY identity;

    if (WexWmGetEffectIdentity( p->hwnd, &identity )) return FALSE;
    return !p->identity_valid || !same_identity( &identity, &p->identity );
}

static void retry_pending(void)
{
    unsigned int i;

    for (i = 0; i < pending_count; i++)
    {
        int r;
        if (!pending[i].hwnd) continue;
        if (!IsWindow( pending[i].hwnd )) { pending[i].hwnd = NULL; continue; }
        /* A window still waiting keeps the retries it has left, so one that never gets an identity is
         * given up on. The broker carries the complete 32-bit HWND, including Wine generation bits. */
        if (!pending[i].tries && effects_moved( &pending[i] )) pending[i].tries = DWM_BRIDGE_RETRIES;
        if (!pending[i].tries) continue;
        r = apply_window( pending[i].hwnd, &pending[i] );
        if (r < 0) pending[i].hwnd = NULL;
        else if (r > 0) pending[i].tries = 0;
        else if (--pending[i].tries <= 0) pending[i].hwnd = NULL;
    }
}

/* The theme turned composition off while programs run: their windows lose what the compositor drew for them. The broker keeps
 * what they asked for, so it comes back with the bridge's first poll. On the bridge's thread, at its end. */
static BOOL bridge_clear;

static void clear_effects(void)
{
    unsigned int i;

    for (i = 0; i < pending_count; i++)
    {
        if (!pending[i].hwnd) continue;
        pending[i] = (struct pending){ .hwnd = pending[i].hwnd };
        apply_window( pending[i].hwnd, &pending[i] );
    }
}

/* Whether effects or thumbnails are still waiting for their backend. */
static BOOL pending_waiting(void)
{
    unsigned int i;

    for (i = 0; i < pending_count; i++)
        if (pending[i].hwnd && pending[i].tries) return TRUE;
    return thumbs_waiting;
}

static void apply_change( const struct dwm_change *change )
{
    HWND hwnd = UlongToHandle( change->hwnd );
    struct pending *p = NULL;
    unsigned int i;
    int free_slot = -1;

    if (change->attribute != DWMWA_WINDOW_CORNER_PREFERENCE &&
        change->attribute != DWMWA_USE_IMMERSIVE_DARK_MODE &&
        change->attribute != DWMWA_SYSTEMBACKDROP_TYPE &&
        change->attribute != DWMWA_MICA_EFFECT &&
        (change->attribute < DWM_ATTR_WINE_BLUR || change->attribute > DWM_ATTR_WINE_LAST))
        return;
    for (i = 0; i < pending_count; i++)
    {
        if (pending[i].hwnd == hwnd) { p = &pending[i]; break; }
        if (!pending[i].hwnd && free_slot < 0) free_slot = i;
    }
    if (!p && free_slot < 0)
    {
        unsigned int count = max( pending_count * 2, DWM_BRIDGE_PENDING );
        struct pending *grown = realloc( pending, count * sizeof(*grown) );

        if (!grown) { ERR( "no memory for the effects of %p\n", hwnd ); return; }
        memset( grown + pending_count, 0, (count - pending_count) * sizeof(*grown) );
        free_slot = pending_count;
        pending = grown;
        pending_count = count;
    }
    if (!p)
    {
        p = &pending[free_slot];
        *p = (struct pending){ .hwnd = hwnd };
    }
    switch (change->attribute)
    {
    case DWMWA_WINDOW_CORNER_PREFERENCE:
        p->radius = corner_radius( change->value );
        break;
    case DWMWA_USE_IMMERSIVE_DARK_MODE:
        p->dark = change->value != 0;
        break;
    case DWMWA_SYSTEMBACKDROP_TYPE:
        p->backdrop_type = change->value;
        break;
    case DWMWA_MICA_EFFECT:
        p->mica_effect = change->value;
        break;
    case DWM_ATTR_WINE_BLUR:
        p->blur = change->value;
        break;
    case DWM_ATTR_WINE_TINT:
        p->tint = change->value;
        break;
    case DWM_ATTR_WINE_RGN_LT:
    case DWM_ATTR_WINE_RGN_RB:
        p->rgn[change->attribute - DWM_ATTR_WINE_RGN_LT] = change->value;
        break;
    case DWM_ATTR_WINE_FRAME:
        p->frame = change->value;
        break;
    }
    switch (apply_window( hwnd, p ))
    {
    case -1: p->hwnd = NULL; break;   /* gone */
    case 0:  p->tries = DWM_BRIDGE_RETRIES; break;
    default: p->tries = 0; break;
    }
}

static DWORD WINAPI bridge_proc( void *arg )
{
    unsigned char buf[sizeof(struct dwm_poll_reply) + DWM_POLL_MAX_CHANGES * sizeof(struct dwm_change)];
    UINT64 revision = 0, snapshot_revision = 0;
    DWORD cursor = 0;
    DWORD wait = 0, last_retry = GetTickCount();
    HANDLE objs[2] = { bridge_stop, NULL };
    DWORD count = 1;
    HWINEVENTHOOK hook;

    SetThreadDesktop( bridge_desktop );
    windows_changed = FALSE;
    /* A remap or scale change need not change a broker attribute. Keep those
     * identity checks event driven as well, including unchanged thumbnails. */
    hook = SetWinEventHook( EVENT_OBJECT_CREATE, EVENT_OBJECT_LOCATIONCHANGE, NULL,
                           bridge_window_event, 0, 0, WINEVENT_OUTOFCONTEXT );
    if (!hook) WARN( "Could not watch backend window changes\n" );
    read_materials_gate();
    {
        /* Create before the initial snapshot so a concurrent change stays signalled.
         * Without the event, use the same slow fallback as an absent broker. */
        WCHAR desk_name[MAX_PATH], name[MAX_PATH + 64];

        if (GetUserObjectInformationW( bridge_desktop, UOI_NAME, desk_name, ARRAY_SIZE( desk_name ), NULL ))
        {
            lstrcpynW( name, DWM_CHANGE_EVENT_NAME, ARRAY_SIZE( name ) );
            lstrcatW( name, desk_name );
            if ((objs[1] = CreateEventW( NULL, FALSE, FALSE, name ))) count = 2;
        }
    }
    for (;;)
    {
        const struct dwm_poll_reply *reply = (const struct dwm_poll_reply *)buf;
        const struct dwm_change *changes = (const struct dwm_change *)(buf + sizeof(*reply));
        DWORD len = sizeof(buf);
        DWORD i, r;

        r = MsgWaitForMultipleObjects( count, objs, FALSE, wait, QS_ALLINPUT );
        if (r == WAIT_OBJECT_0 || r == WAIT_FAILED) break;
        if (r == WAIT_OBJECT_0 + count)
        {
            MSG msg;
            while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
            {
                TranslateMessage( &msg );
                DispatchMessageW( &msg );
            }
            if (!windows_changed) continue;
            windows_changed = FALSE;
            last_retry = GetTickCount() - DWM_BRIDGE_RETRY_MS;
        }

        /* by elapsed time, so that a burst of change events does not use up a window's retries */
        if (GetTickCount() - last_retry >= DWM_BRIDGE_RETRY_MS)
        {
            retry_pending();
            last_retry = GetTickCount();
        }
        if (WexDwmpPoll( revision, cursor, buf, &len ) || len < sizeof(*reply) ||
            reply->count > DWM_POLL_MAX_CHANGES ||
            len < sizeof(*reply) + reply->count * sizeof(*changes))
        {
            /* no broker (or it restarted): ask for the whole table again when it is back */
            if (wait != DWM_BRIDGE_IDLE_MS) TRACE( "no broker\n" );
            revision = 0;
            cursor = 0;
            wait = DWM_BRIDGE_IDLE_MS;
            sync_thumbnails( FALSE );
            continue;
        }
        wait = count == 2 && hook ? INFINITE : DWM_BRIDGE_IDLE_MS;
        sync_thumbnails( TRUE );
        if (reply->count) TRACE( "poll: %lu changes, revision %I64u\n", (DWORD)reply->count, (UINT64)reply->revision );
        for (i = 0; i < reply->count; i++) apply_change( &changes[i] );
        /* a snapshot's pages are read while the table changes: the log is resumed from its first page's
         * revision, so what changed in pages already read comes again */
        if ((reply->flags & DWM_POLL_SNAPSHOT) && !cursor) snapshot_revision = reply->revision;
        if (reply->flags & DWM_POLL_MORE)
        {
            if (reply->flags & DWM_POLL_SNAPSHOT) cursor += reply->count;
            else revision = reply->revision;
            wait = 0;
        }
        else
        {
            revision = (reply->flags & DWM_POLL_SNAPSHOT) ? snapshot_revision : reply->revision;
            cursor = 0;
            /* a window without an identity yet is retried soon, not at the next poll */
            if (pending_waiting()) wait = DWM_BRIDGE_RETRY_MS;
        }
    }
    if (bridge_clear) clear_effects();
    if (hook) UnhookWinEvent( hook );
    if (objs[1]) CloseHandle( objs[1] );
    return 0;
}

void dwm_bridge_start(void)
{
    DWORD enabled = 0, size = sizeof(enabled);

    if (bridge_thread) return;
    if (RegGetValueW( HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", L"DwmService",
                      RRF_RT_REG_DWORD, NULL, &enabled, &size ) || !enabled) return;
    if (!(bridge_desktop = GetThreadDesktop( GetCurrentThreadId() ))) return;
    if (!(bridge_stop = CreateEventW( NULL, TRUE, FALSE, NULL ))) return;
    reset_bridge_state();
    bridge_thread = CreateThread( NULL, 0, bridge_proc, NULL, 0, NULL );
    if (!bridge_thread)
    {
        CloseHandle( bridge_stop );
        bridge_stop = NULL;
    }
    TRACE( "bridge thread %p\n", bridge_thread );
}

/* clear: the shell goes on without composition; otherwise the shell ends, and another one takes the windows over */
BOOL dwm_bridge_stop( BOOL clear )
{
    if (!bridge_thread) return TRUE;
    bridge_clear = clear;
    SetEvent( bridge_stop );
    if (WaitForSingleObject( bridge_thread, 3000 ) != WAIT_OBJECT_0) return FALSE;
    CloseHandle( bridge_thread );
    CloseHandle( bridge_stop );
    bridge_thread = bridge_stop = NULL;
    reset_bridge_state();
    return TRUE;
}

/* Frame clock (docs/DWM_ARCHITECTURE.md section 2.3, P6 slice 1): a per-desktop shared page the compositor
 * publishes one record into per composed frame, plus the event it pulses. dwmapi opens the same objects
 * read-only to pace DwmFlush and fill DwmGetCompositionTimingInfo. */
static HANDLE clock_mapping, clock_event, clock_thread;
static struct dwm_clock_page *clock_page;
static volatile LONG clock_stopping;

/* The compositor runs on a Unix thread that cannot touch Win32 events: this thread waits for its frames and
 * pulses the event dwmapi's DwmFlush waits on. */
static DWORD WINAPI clock_proc( void *arg )
{
    UINT64 generation = 0, last = 0;

    while (!InterlockedCompareExchange( &clock_stopping, 0, 0 ))
    {
        /* a frame, or the end of the clock (dwm_clock_stop); nothing wakes it on an idle desktop */
        if (WexWmWaitFrame( &generation, INFINITE )) break;
        if (generation != last) PulseEvent( clock_event );
        last = generation;
    }
    return 0;
}

BOOL dwm_clock_stop(void);

void dwm_clock_start(void)
{
    DWORD enabled = 1, size = sizeof(enabled);
    WCHAR desk_name[MAX_PATH], name[MAX_PATH + 64], event_name[MAX_PATH + 64];
    HDESK desk;
    DEVMODEW mode;
    DWORD frequency;

    if (clock_page) return;
    /* rollback switch: default on */
    if (RegGetValueW( HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", L"DwmFrameClock",
                      RRF_RT_REG_DWORD, NULL, &enabled, &size ) == ERROR_SUCCESS && !enabled) return;
    if (!(desk = GetThreadDesktop( GetCurrentThreadId() ))) return;
    if (!GetUserObjectInformationW( desk, UOI_NAME, desk_name, ARRAY_SIZE( desk_name ), NULL )) return;
    lstrcpynW( name, DWM_CLOCK_NAME, ARRAY_SIZE( name ) );
    lstrcatW( name, desk_name );
    lstrcpynW( event_name, DWM_CLOCK_EVENT_NAME, ARRAY_SIZE( event_name ) );
    lstrcatW( event_name, desk_name );

    if (!(clock_mapping = CreateFileMappingW( INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                              sizeof(struct dwm_clock_page), name )))
    {
        WARN( "clock mapping, error %lu\n", GetLastError() );
        return;
    }
    if (!(clock_page = MapViewOfFile( clock_mapping, FILE_MAP_WRITE, 0, 0, sizeof(*clock_page) )))
    {
        CloseHandle( clock_mapping );
        clock_mapping = NULL;
        return;
    }

    /* refresh period in QPC units (100 ns); 60 Hz when the display does not report a frequency */
    memset( &mode, 0, sizeof(mode) );
    mode.dmSize = sizeof(mode);
    frequency = 60;
    if (EnumDisplaySettingsW( NULL, ENUM_CURRENT_SETTINGS, &mode ) &&
        (mode.dmFields & DM_DISPLAYFREQUENCY) && mode.dmDisplayFrequency > 1)
        frequency = mode.dmDisplayFrequency;
    clock_page->qpc_period = 10000000 / frequency;

    if (!(clock_event = CreateEventW( NULL, TRUE, FALSE, event_name )))
    {
        UnmapViewOfFile( clock_page );
        clock_page = NULL;
        CloseHandle( clock_mapping );
        clock_mapping = NULL;
        return;
    }

    if (WexWmSetClock( clock_page, clock_event ))
    {
        UnmapViewOfFile( clock_page );
        clock_page = NULL;
        CloseHandle( clock_mapping );
        clock_mapping = NULL;
        CloseHandle( clock_event );
        clock_event = NULL;
        return;
    }
    InterlockedExchange( &clock_stopping, FALSE );
    clock_thread = CreateThread( NULL, 0, clock_proc, NULL, 0, NULL );
    if (!clock_thread)
    {
        dwm_clock_stop();
        return;
    }
    TRACE( "frame clock on, period %I64d\n", clock_page->qpc_period );
}

BOOL dwm_clock_stop(void)
{
    if (!clock_page) return TRUE;
    /* Never release the page while a producer may still write it. This wakes the thread, which has to see that it is to end. */
    InterlockedExchange( &clock_stopping, TRUE );
    if (WexWmSetClock( NULL, NULL ))
    {
        InterlockedExchange( &clock_stopping, FALSE );
        return FALSE;
    }
    if (clock_thread)
    {
        if (WaitForSingleObject( clock_thread, 2000 ) != WAIT_OBJECT_0) return FALSE;
        CloseHandle( clock_thread );
        clock_thread = NULL;
    }
    UnmapViewOfFile( clock_page );
    clock_page = NULL;
    CloseHandle( clock_mapping );
    clock_mapping = NULL;
    CloseHandle( clock_event );
    clock_event = NULL;
    return TRUE;
}

/* The shell uses one startup path. Only explicit Wayland WM adoption skips
 * optional X redirection; the default-off Composition gate applies to both.
 * On success desktop.c installs its X11 shadow hook. */
DWORD dwm_composition_start(void)
{
    DWORD composition = 0, size = sizeof(composition), backend, capabilities, err;
    BOOL wayland;

    RegGetValueW( HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", L"Composition",
                  RRF_RT_REG_DWORD, NULL, &composition, &size );
    if (composition != 1) return ERROR_CANCELLED;
    wayland = !WexWmGetCapabilities( &backend, &capabilities ) && backend == WEX_WM_BACKEND_WAYLAND;
    if (!wayland && (err = WexCompositionSetEnabled( TRUE ))) return err;
    dwm_bridge_start();
    dwm_clock_start();
    return ERROR_SUCCESS;   /* composition is on with either backend (the class shadow hook needs it under Wayland too) */
}
