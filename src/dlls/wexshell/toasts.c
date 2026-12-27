/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Programs' notifications in the shell; see toasts.h. toastpipe.c brings Windows requests,
 * wexhost (notify.c) brings org.freedesktop.Notifications requests, toastqueue.c keeps what waits.
 *
 * Design notes:
 * - Converts straight-alpha ARGB32 pixels from Linux notifications to premultiplied alpha
 *   in one place (premultiply_argb) when storing toast->picture for GdiAlphaBlend.
 * - Limits the pending Linux list (shows and closes) to 32 items; anything beyond is dropped
 *   (and shows receive NotificationClosed reason 4, undefined). Each entry allocates only its
 *   actual string and pixel lengths.
 * - Always shows sender proof on the last line (even when app_name is empty).
 * - Persistent/critical notifications (timeout_ms == 0) stay, but yield after 30 s when
 *   another notification (Windows toast, tray balloon, or Linux) is waiting, and return afterwards.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include "wine/debug.h"
#include "wexhost.h"
#include "startpipe.h"
#include "toastpipe.h"
#include "toasts.h"

WINE_DEFAULT_DEBUG_CHANNEL(wextoast);

#define TOAST_TIMER         0x7457  /* on the taskbar's window, with a function of its own */
#define TOAST_YIELD_TIMER   0x7458  /* persistent toast yields after 30 s when another waits */
#define TOAST_LOOK_MS       1000    /* something waits that cannot be shown now */
#define TOAST_SHOWN_TEXT    400     /* characters of a text that a balloon shows */
#define TOAST_DEFAULT_MS    7000
#define TOAST_YIELD_MS      30000
#define LINUX_PENDING_MAX   32

/* ToastDismissalReason (plus REASON_CROWDED_OUT for Linux notifications) */
enum { REASON_USER_CANCELED, REASON_APPLICATION_HIDDEN, REASON_TIMED_OUT, REASON_CROWDED_OUT };

struct toast_linux_ctx
{
    UINT32 id;
    BOOL   has_default;
    BOOL   replaced;
};

/* compact variable-size pending item (no 19 KB WEX_NOTIFY_EVENT embedded) */
struct linux_item
{
    struct linux_item *next;
    DWORD  event;
    DWORD  id;
    DWORD  replaces_id;
    DWORD  urgency;
    DWORD  flags;
    DWORD  timeout_ms;
    UINT   width;
    UINT   height;
    char  *sender;
    char  *proof;
    char  *app_name;
    char  *summary;
    char  *body;
    DWORD *pixels;      /* straight-alpha ARGB32, only allocated when width && height */
};

static CRITICAL_SECTION linux_cs;
static BOOL linux_cs_init;
static struct linux_item *linux_head, **linux_tail = &linux_head;
static UINT linux_pending_count;
static UINT toast_message;
static BOOL notify_started;

static void toast_ended( struct toast *toast, enum toast_end why );

/* a toast's context is its request (Windows) or toast_linux_ctx (Linux), from the moment it is in the queue */
static struct toast_queue queue = { .ended = toast_ended };
static struct toast *shown;
static DWORD shown_since;
static HWND toast_window;

/* single conversion point from straight-alpha ARGB32 to premultiplied ARGB32 */
static void premultiply_argb( DWORD *dst, const DWORD *src, size_t count )
{
    size_t i;
    for (i = 0; i < count; i++)
    {
        DWORD p = src[i];
        unsigned int a = (p >> 24) & 0xff;
        unsigned int r = (p >> 16) & 0xff;
        unsigned int g = (p >> 8) & 0xff;
        unsigned int b = p & 0xff;
        if (a < 255)
        {
            r = (r * a + 127) / 255;
            g = (g * a + 127) / 255;
            b = (b * a + 127) / 255;
        }
        dst[i] = ((DWORD)a << 24) | (r << 16) | (g << 8) | b;
    }
}

static void free_linux_item( struct linux_item *item )
{
    if (!item) return;
    free( item->sender );
    free( item->proof );
    free( item->app_name );
    free( item->summary );
    free( item->body );
    free( item->pixels );
    free( item );
}

static char *dup_nonempty( const char *s )
{
    if (!s || !s[0]) return NULL;
    return strdup( s );
}

/* tells the program, once; the caller frees the toast */
static void end_toast( struct toast *toast, UINT32 reason )
{
    if (toast->source.kind == TOAST_LINUX)
    {
        struct toast_linux_ctx *ctx = toast->context;
        toast->context = NULL;
        if (!ctx) return;
        if (!ctx->replaced)
        {
            DWORD dbus_reason = WEX_NOTIFY_REASON_EXPIRED;
            if (reason == REASON_USER_CANCELED) dbus_reason = WEX_NOTIFY_REASON_DISMISSED;
            else if (reason == REASON_APPLICATION_HIDDEN) dbus_reason = WEX_NOTIFY_REASON_CLOSED;
            else if (reason == REASON_CROWDED_OUT) dbus_reason = WEX_NOTIFY_REASON_UNDEFINED;
            WexNotifyClosed( ctx->id, dbus_reason );
        }
        free( ctx );
        return;
    }
    else
    {
        struct toast_request *request = toast->context;
        toast->context = NULL;
        if (!request) return;
        toast_request_ended( request, reason );
        toast_request_free( request );
    }
}

static void toast_ended( struct toast *toast, enum toast_end why )
{
    if (toast->source.kind == TOAST_LINUX)
    {
        UINT32 reason = REASON_TIMED_OUT;
        if (why == TOAST_END_CANCELLED) reason = REASON_APPLICATION_HIDDEN;
        else if (why == TOAST_END_CROWDED_OUT) reason = REASON_CROWDED_OUT;
        end_toast( toast, reason );
        return;
    }
    end_toast( toast, why == TOAST_END_EXPIRED || why == TOAST_END_CROWDED_OUT ? REASON_TIMED_OUT : REASON_APPLICATION_HIDDEN );
}

/* the screen shows something else than the user's desktop: the lock screen, a consent prompt, the screen saver */
static BOOL desktop_is_covered(void)
{
    WCHAR name[64] = L"", own[64] = L"";
    BOOL saver = FALSE;
    HDESK desktop;
    DWORD len;

    if (SystemParametersInfoW( SPI_GETSCREENSAVERRUNNING, 0, &saver, 0 ) && saver) return TRUE;
    if (!(desktop = OpenInputDesktop( 0, FALSE, DESKTOP_READOBJECTS ))) return TRUE;
    if (!GetUserObjectInformationW( desktop, UOI_NAME, name, sizeof(name), &len )) name[0] = 0;
    CloseDesktop( desktop );
    /* the taskbar's own, whatever it is called */
    if (!GetUserObjectInformationW( GetThreadDesktop( GetCurrentThreadId() ), UOI_NAME, own, sizeof(own), &len )) return TRUE;
    return wcsicmp( name, own ) != 0;
}

/* the picture as an icon of the usual size, with its proportions; NULL without one */
static HICON picture_icon( const struct toast *toast )
{
    BITMAPINFO info = { { sizeof(info.bmiHeader) } };
    int size = GetSystemMetrics( SM_CXICON ), width, height;
    ICONINFO icon_info = { TRUE };
    HGDIOBJ old_from, old_to;
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    HBITMAP from;
    HICON icon = NULL;
    HDC dc_from, dc_to;
    void *bits;

    if (!toast->picture) return NULL;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biWidth = toast->picture_width;
    info.bmiHeader.biHeight = -(int)toast->picture_height;
    if ((from = CreateDIBSection( NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0 )))
        memcpy( bits, toast->picture, (SIZE_T)toast->picture_width * toast->picture_height * 4 );
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    if ((icon_info.hbmColor = CreateDIBSection( NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0 )))
        memset( bits, 0, (SIZE_T)size * size * 4 );
    icon_info.hbmMask = CreateBitmap( size, size, 1, 1, NULL );
    dc_from = CreateCompatibleDC( NULL );
    dc_to = CreateCompatibleDC( NULL );
    if (from && icon_info.hbmColor && icon_info.hbmMask && dc_from && dc_to)
    {
        width = height = size;
        if (toast->picture_width > toast->picture_height)
            height = max( 1, MulDiv( size, toast->picture_height, toast->picture_width ) );
        else
            width = max( 1, MulDiv( size, toast->picture_width, toast->picture_height ) );
        old_from = SelectObject( dc_from, from );
        old_to = SelectObject( dc_to, icon_info.hbmColor );
        SetStretchBltMode( dc_to, HALFTONE );
        GdiAlphaBlend( dc_to, (size - width) / 2, (size - height) / 2, width, height,
                       dc_from, 0, 0, toast->picture_width, toast->picture_height, blend );
        SelectObject( dc_from, old_from );
        SelectObject( dc_to, old_to );
        icon = CreateIconIndirect( &icon_info );
    }
    DeleteDC( dc_from );
    DeleteDC( dc_to );
    DeleteObject( from );
    DeleteObject( icon_info.hbmColor );
    DeleteObject( icon_info.hbmMask );
    return icon;
}

/* at most max characters, with an ellipsis for what is left out, never half a surrogate pair */
static void copy_shortened( WCHAR *dst, const WCHAR *src, size_t max )
{
    size_t len = wcslen( src );

    if (len <= max)
    {
        wcscpy( dst, src );
        return;
    }
    len = max - 1;
    if (src[len - 1] >= 0xd800 && src[len - 1] < 0xdc00) len--;
    memcpy( dst, src, len * sizeof(WCHAR) );
    dst[len] = 0x2026;
    dst[len + 1] = 0;
}

C_ASSERT( TOAST_BALLOON_TEXT_MAX >= TOAST_SHOWN_TEXT + 2 + 2 * TOAST_NAME_MAX + 5 );

static BOOL show( const struct toast *toast )
{
    WCHAR title[TOAST_BALLOON_TITLE_MAX + 1], source[2 * TOAST_NAME_MAX + 4];
    WCHAR text[TOAST_BALLOON_TEXT_MAX + 1], part[TOAST_SHOWN_TEXT + 1];
    HICON image;
    BOOL ret;

    /* Whose it is, always the last line and always there: a package's name from its manifest, or what a program calls itself
     * with the name of its executable. A title can say anything. */
    if (toast->source.name[0] && toast->source.proof[0])
        swprintf( source, ARRAY_SIZE(source), L"%s (%s)", toast->source.name, toast->source.proof );
    else if (toast->source.proof[0])
        wcscpy( source, toast->source.proof );
    else if (toast->source.name[0])
        wcscpy( source, toast->source.name );
    else
        wcscpy( source, L"Notification" );

    copy_shortened( title, toast->title, TOAST_BALLOON_TITLE_MAX );
    copy_shortened( part, toast->text, TOAST_SHOWN_TEXT );
    swprintf( text, ARRAY_SIZE(text), L"%s%s%s", part, part[0] ? L"\n\n" : L"", source );
    image = picture_icon( toast );
    ret = systray_show_toast( title, text, source, image,
                              toast->has_timeout ? toast->timeout_ms : TOAST_DEFAULT_MS );
    if (image) DestroyIcon( image );
    return ret;
}

static void CALLBACK timer_proc( HWND hwnd, UINT msg, UINT_PTR id, DWORD time )
{
    toasts_pump();
}

/* If a persistent/critical toast has been shown for >= 30 s and another toast or tray
 * balloon waits, move it to the tail of the queue (without closing it) so the waiting one can show. */
static BOOL maybe_yield_persistent(void)
{
    struct toast *cur = shown, **link;
    DWORD elapsed;

    if (!cur || !cur->has_timeout || cur->timeout_ms != 0 ||
        (!queue.first && !systray_has_waiting_balloon())) return FALSE;
    elapsed = GetTickCount() - shown_since;
    if (elapsed < TOAST_YIELD_MS)
    {
        SetTimer( toast_window, TOAST_YIELD_TIMER, TOAST_YIELD_MS - elapsed, timer_proc );
        return FALSE;
    }
    KillTimer( toast_window, TOAST_YIELD_TIMER );
    shown = NULL;
    cur->next = NULL;
    for (link = &queue.first; *link; link = &(*link)->next) ;
    *link = cur;
    systray_hide_toast();   /* calls back to toasts_pump(), showing the next waiting toast */
    return TRUE;
}

void toasts_pump(void)
{
    struct toast *toast;

    if (!toast_window) return;
    if (shown)
    {
        maybe_yield_persistent();
        return;
    }
    KillTimer( toast_window, TOAST_YIELD_TIMER );
    while (queue.first)
    {
        if (!systray_can_show_toast() || desktop_is_covered())
        {
            SetTimer( toast_window, TOAST_TIMER, TOAST_LOOK_MS, timer_proc );
            return;
        }
        if (!(toast = toast_queue_next( &queue, GetTickCount() ))) break;
        shown = toast;
        shown_since = GetTickCount();
        if (show( toast ))
        {
            TRACE( "showing %u of %s\n", toast->id, debugstr_w( toast->source.key ) );
            if (toast->has_timeout && toast->timeout_ms == 0 && (queue.first || systray_has_waiting_balloon()))
                SetTimer( toast_window, TOAST_YIELD_TIMER, TOAST_YIELD_MS, timer_proc );
            break;
        }
        shown = NULL;
        end_toast( toast, REASON_TIMED_OUT );
        toast_free( toast );
    }
    KillTimer( toast_window, TOAST_TIMER );
}

/* the shown one is over; the balloon is gone already or goes now */
static void finish_shown( UINT32 reason )
{
    struct toast *toast = shown;

    if (!toast) return;
    KillTimer( toast_window, TOAST_YIELD_TIMER );
    shown = NULL;
    end_toast( toast, reason );
    toast_free( toast );
    systray_hide_toast();
}

void toasts_balloon_ended( BOOL by_user, BOOL clicked )
{
    if (shown && shown->source.kind == TOAST_LINUX && shown->context)
    {
        struct toast_linux_ctx *ctx = shown->context;
        if (clicked && ctx->has_default) WexNotifyAction( ctx->id, "default" );
    }
    finish_shown( by_user ? REASON_USER_CANCELED : REASON_TIMED_OUT );
}

static void utf8_to_clean_w( WCHAR *dst, size_t max, const char *src, BOOL lines )
{
    WCHAR tmp[TOAST_TEXT_MAX + 1];
    int len;

    dst[0] = 0;
    if (!src || !src[0]) return;
    len = MultiByteToWideChar( CP_UTF8, 0, src, -1, tmp, ARRAY_SIZE(tmp) );
    if (len <= 0)
    {
        len = (int)ARRAY_SIZE(tmp) - 1;
        MultiByteToWideChar( CP_UTF8, 0, src, (int)strlen( src ), tmp, len );
        tmp[len] = 0;
    }
    toast_clean_text( dst, max, tmp, wcslen( tmp ), lines );
}

/* called on wexhost's notify thread. Caps pending list (shows and closes) at LINUX_PENDING_MAX (32);
 * drops duplicate pending closes for the same id; allocates only actual string and pixel bytes needed. */
static void CALLBACK linux_notify_cb( const WEX_NOTIFY_EVENT *ev, void *unused )
{
    struct linux_item *item, *it;
    BOOL drop = FALSE;

    if (!linux_cs_init || !toast_window) return;

    EnterCriticalSection( &linux_cs );
    if (linux_pending_count >= LINUX_PENDING_MAX)
        drop = TRUE;
    else if (ev->event == WEX_NOTIFY_EVENT_CLOSE)
    {
        for (it = linux_head; it; it = it->next)
            if (it->event == WEX_NOTIFY_EVENT_CLOSE && it->id == ev->id) { drop = TRUE; break; }
    }
    LeaveCriticalSection( &linux_cs );
    if (drop)
    {
        if (ev->event == WEX_NOTIFY_EVENT_SHOW)
            WexNotifyClosed( ev->id, WEX_NOTIFY_REASON_UNDEFINED );
        return;
    }

    if (!(item = calloc( 1, sizeof(*item) )))
    {
        if (ev->event == WEX_NOTIFY_EVENT_SHOW) WexNotifyClosed( ev->id, WEX_NOTIFY_REASON_UNDEFINED );
        return;
    }
    item->event = ev->event;
    item->id = ev->id;
    item->replaces_id = ev->replaces_id;
    item->urgency = ev->urgency;
    item->flags = ev->flags;
    item->timeout_ms = ev->timeout_ms;
    item->sender = dup_nonempty( ev->sender );
    item->proof = dup_nonempty( ev->proof );
    item->app_name = dup_nonempty( ev->app_name );
    item->summary = dup_nonempty( ev->summary );
    item->body = dup_nonempty( ev->body );
    if (ev->width && ev->height && ev->width <= WEX_NOTIFY_ICON_MAX && ev->height <= WEX_NOTIFY_ICON_MAX)
    {
        size_t px_count = (size_t)ev->width * ev->height;
        if ((item->pixels = malloc( px_count * sizeof(DWORD) )))
        {
            memcpy( item->pixels, ev->pixels, px_count * sizeof(DWORD) );
            item->width = ev->width;
            item->height = ev->height;
        }
    }

    EnterCriticalSection( &linux_cs );
    if (linux_pending_count >= LINUX_PENDING_MAX)
    {
        LeaveCriticalSection( &linux_cs );
        free_linux_item( item );
        if (ev->event == WEX_NOTIFY_EVENT_SHOW)
            WexNotifyClosed( ev->id, WEX_NOTIFY_REASON_UNDEFINED );
        return;
    }
    if (ev->event == WEX_NOTIFY_EVENT_CLOSE)
    {
        struct linux_item *it;
        for (it = linux_head; it; it = it->next)
            if (it->event == WEX_NOTIFY_EVENT_CLOSE && it->id == ev->id)
            {
                LeaveCriticalSection( &linux_cs );
                free_linux_item( item );
                return;
            }
    }
    *linux_tail = item;
    linux_tail = &item->next;
    linux_pending_count++;
    LeaveCriticalSection( &linux_cs );
    PostMessageW( toast_window, toast_message, 0, 0 );
}

static void take_linux_close( UINT32 id, BOOL replaced )
{
    struct toast *toast;

    if (shown && shown->source.kind == TOAST_LINUX && shown->context &&
        ((struct toast_linux_ctx *)shown->context)->id == id)
    {
        if (replaced) ((struct toast_linux_ctx *)shown->context)->replaced = TRUE;
        finish_shown( REASON_APPLICATION_HIDDEN );
        return;
    }
    for (toast = queue.first; toast; toast = toast->next)
    {
        if (toast->source.kind != TOAST_LINUX || !toast->context) continue;
        if (((struct toast_linux_ctx *)toast->context)->id != id) continue;
        if (replaced) ((struct toast_linux_ctx *)toast->context)->replaced = TRUE;
        toast_queue_cancel( &queue, &toast->source, toast->id );
        return;
    }
}

static void take_linux_show( const struct linux_item *ev )
{
    struct toast_linux_ctx *ctx;
    struct toast *toast;

    if (ev->replaces_id)
        take_linux_close( ev->replaces_id, TRUE );

    if (!(toast = calloc( 1, sizeof(*toast) )) || !(ctx = calloc( 1, sizeof(*ctx) )))
    {
        free( toast );
        WexNotifyClosed( ev->id, WEX_NOTIFY_REASON_UNDEFINED );
        return;
    }
    ctx->id = ev->id;
    ctx->has_default = (ev->flags & WEX_NOTIFY_FLAG_DEFAULT_ACTION) != 0;
    toast->source.kind = TOAST_LINUX;
    utf8_to_clean_w( toast->source.key, TOAST_KEY_MAX, ev->sender ? ev->sender : "dbus", FALSE );
    utf8_to_clean_w( toast->source.name, TOAST_NAME_MAX, ev->app_name, FALSE );
    utf8_to_clean_w( toast->source.proof, TOAST_NAME_MAX, ev->proof, FALSE );
    utf8_to_clean_w( toast->title, TOAST_TITLE_MAX, ev->summary, FALSE );
    utf8_to_clean_w( toast->text, TOAST_TEXT_MAX, ev->body, TRUE );
    if (!toast->title[0] && !toast->text[0]) wcscpy( toast->title, L"Notification" );
    toast->has_timeout = TRUE;
    toast->timeout_ms = ev->timeout_ms;
    if (ev->pixels && ev->width && ev->height &&
        ev->width <= WEX_NOTIFY_ICON_MAX && ev->height <= WEX_NOTIFY_ICON_MAX)
    {
        size_t px_count = (size_t)ev->width * ev->height;
        if ((toast->picture = malloc( px_count * sizeof(DWORD) )))
        {
            /* single conversion point from straight alpha to premultiplied alpha */
            premultiply_argb( (DWORD *)toast->picture, ev->pixels, px_count );
            toast->picture_width = ev->width;
            toast->picture_height = ev->height;
        }
    }
    toast->context = ctx;
    if (!toast_queue_add( &queue, toast, GetTickCount() ))
    {
        WexNotifyClosed( ev->id, WEX_NOTIFY_REASON_UNDEFINED );
        free( ctx );
    }
}

static void take_linux_requests(void)
{
    struct linux_item *list, *next;

    if (!linux_cs_init) return;
    EnterCriticalSection( &linux_cs );
    list = linux_head;
    linux_head = NULL;
    linux_tail = &linux_head;
    linux_pending_count = 0;
    LeaveCriticalSection( &linux_cs );

    for (; list; list = next)
    {
        next = list->next;
        if (list->event == WEX_NOTIFY_EVENT_SHOW)
            take_linux_show( list );
        else if (list->event == WEX_NOTIFY_EVENT_CLOSE)
            take_linux_close( list->id, FALSE );
        free_linux_item( list );
    }
}

static void take_show( struct toast_request *request )
{
    struct toast *toast = request->toast;
    BOOL replaces;

    request->toast = NULL;
    toast->context = request;
    /* the queue replaces what waits; what is on the screen is replaced here */
    replaces = shown && toast->tag[0] && shown->source.kind == toast->source.kind &&
               !wcscmp( shown->source.key, toast->source.key ) && !wcscmp( shown->tag, toast->tag ) &&
               !wcscmp( shown->group, toast->group );
    if (!toast_queue_add( &queue, toast, GetTickCount() ))
    {
        WARN( "%s sends too many\n", debugstr_w( request->source.key ) );
        toast_request_answer( request, WPN_E_TOAST_NOTIFICATION_DROPPED );
        toast_request_free( request );
        return;
    }
    toast_request_answer( request, S_OK );
    if (replaces) finish_shown( REASON_APPLICATION_HIDDEN );
}

static void take_hide( struct toast_request *request )
{
    struct toast *toast;

    if (shown && shown->context && toast_request_same( request, shown->context )) finish_shown( REASON_APPLICATION_HIDDEN );
    else for (toast = queue.first; toast; toast = toast->next)
    {
        if (!toast->context || !toast_request_same( request, toast->context )) continue;
        toast_queue_cancel( &queue, &toast->source, toast->id );
        break;
    }
    toast_request_answer( request, S_OK );
    toast_request_free( request );
}

void toasts_take_requests(void)
{
    struct toast_request *request;

    if (!toast_window) return;
    while ((request = toast_request_next()))
    {
        if (request->kind == TOAST_REQUEST_SHOW) take_show( request );
        else take_hide( request );
    }
    take_linux_requests();
    toasts_pump();
}

void toasts_start( HWND window, UINT message )
{
    DWORD err;

    toast_message = message;
    if (!linux_cs_init)
    {
        InitializeCriticalSection( &linux_cs );
        linux_cs_init = TRUE;
    }
    if (!toast_pipe_start( window, message )) WARN( "programs cannot show notifications\n" );
    toast_window = window;
    if (!notify_started)
    {
        err = WexNotifyStart( linux_notify_cb, NULL );
        if (!err) notify_started = TRUE;
        else WARN( "Linux notifications unavailable: %lu\n", err );
    }
    start_pipe_start();
}

void toasts_stop(void)
{
    struct linux_item *item, *next;
    struct toast *toast;

    if (notify_started)
    {
        WexNotifyStop();
        notify_started = FALSE;
    }
    if (linux_cs_init)
    {
        EnterCriticalSection( &linux_cs );
        item = linux_head;
        linux_head = NULL;
        linux_tail = &linux_head;
        linux_pending_count = 0;
        LeaveCriticalSection( &linux_cs );
        for (; item; item = next)
        {
            next = item->next;
            free_linux_item( item );
        }
    }
    while ((toast = queue.first))
    {
        queue.first = toast->next;
        if (toast->source.kind == TOAST_LINUX) free( toast->context );
        else toast_request_free( toast->context );
        toast_free( toast );
    }
    if (shown)
    {
        if (shown->source.kind == TOAST_LINUX) free( shown->context );
        else toast_request_free( shown->context );
        toast_free( shown );
        shown = NULL;
    }
    toast_window = NULL;
}
