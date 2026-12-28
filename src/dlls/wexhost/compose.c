/*
 * WineExplorer host services - optional XRender compositor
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

/* Original implementation using the public X Composite, Damage, Fixes,
 * Shape and Render APIs. No reference implementation code is copied.
 * All entry points run under x11wm's x_mutex, on its Display and event loop.
 * Only root/desktop children are redirected: Wine owns deeper client surfaces.
 */
#if 0
#pragma makedep unix
#endif

#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <stdint.h>
#include <pthread.h>
#include <time.h>
#include <math.h>
#if defined(SONAME_LIBX11) && defined(SONAME_LIBXCOMPOSITE) && defined(SONAME_LIBXFIXES) && defined(SONAME_LIBXRENDER)
#define COMPOSE_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/shape.h>
#undef Status
#undef ControlMask
#endif
#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include "winternl.h"
#include "wine/debug.h"
#include "wine/dwm_protocol.h"
#include "wexhost_unix.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

#ifdef COMPOSE_X11

/* Wine's configure does not probe libXdamage. These are the public Damage 1.0
 * ABI declarations, kept here to avoid changing stock configure or requiring
 * the optional Xdamage development header. NonEmpty reports accumulated damage;
 * XDamageSubtract transfers the precise region and rearms notification. */
typedef XID Damage;
typedef struct
{
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Drawable drawable;
    Damage damage;
    int level;
    Bool more;
    Time timestamp;
    XRectangle area, geometry;
} compose_damage_event;
static Bool (*pXDamageQueryExtension)( Display *, int *, int * );
static int (*pXDamageQueryVersion)( Display *, int *, int * );
static Damage (*pXDamageCreate)( Display *, Drawable, int );
static void (*pXDamageDestroy)( Display *, Damage );
static void (*pXDamageSubtract)( Display *, Damage, XserverRegion, XserverRegion );

/* X Present (docs/GRAPHICS_PRIOR_ART_AUDIT.md A4): the frame clock ticks at the vertical blank that shows a composed
 * paint, stamped with PresentCompleteNotify's UST, as wexcomp ticks on its output's present event. Wine's configure
 * probes neither xcb nor libXpresent, so the two requests go through xcb on the Display's own connection
 * (libX11-xcb), declared here from the public ABI and loaded like Xdamage. Xlib drops the generic events of an
 * extension without a handler: present_wire keeps them in Xlib's queue as cookies, and compose_event reads them. Only
 * the first 32 bytes of the protocol's CompleteNotify are read: evtype at 8, serial at 20, UST at 24. */
typedef struct xcb_connection_t xcb_connection_t;
typedef struct { unsigned int sequence; } xcb_void_cookie_t;
static xcb_connection_t *(*pXGetXCBConnection)( Display * );
static Bool (*(*pXESetWireToEventCookie)( Display *, int, Bool (*)( Display *, XGenericEventCookie *, void * ) ))
            ( Display *, XGenericEventCookie *, void * );
static uint32_t (*pxcb_generate_id)( xcb_connection_t * );
static int (*pxcb_flush)( xcb_connection_t * );
static xcb_void_cookie_t (*pxcb_present_select_input)( xcb_connection_t *, uint32_t eid, uint32_t window,
                                                       uint32_t mask );
static xcb_void_cookie_t (*pxcb_present_notify_msc)( xcb_connection_t *, uint32_t window, uint32_t serial,
                                                     uint64_t target_msc, uint64_t divisor, uint64_t remainder );
#define PRESENT_COMPLETE_NOTIFY      1
#define PRESENT_COMPLETE_NOTIFY_MASK 2
#define PRESENT_LOST_US              500000   /* a blank that never comes: tick at the paint as without Present */

#define X11_FUNCS \
    FUNC(XCreateImage) \
    FUNC(XQueryTree) FUNC(XGetWindowAttributes) FUNC(XFree) FUNC(XSelectInput) \
    FUNC(XSync) FUNC(XInternAtom) FUNC(XGetSelectionOwner) FUNC(XSetSelectionOwner) \
    FUNC(XCreateSimpleWindow) FUNC(XDestroyWindow) FUNC(XGetWindowProperty) \
    FUNC(XCreatePixmap) FUNC(XFreePixmap) FUNC(XTranslateCoordinates) FUNC(XSendEvent) \
    FUNC(XGrabServer) FUNC(XUngrabServer) FUNC(XChangeProperty) \
    FUNC(XGetImage) FUNC(XPutImage) FUNC(XCreateGC) FUNC(XFreeGC) \
    FUNC(XQueryExtension) FUNC(XGetEventData) FUNC(XFreeEventData)
#define COMPOSITE_FUNCS \
    FUNC(XCompositeQueryExtension) FUNC(XCompositeQueryVersion) FUNC(XCompositeRedirectSubwindows) \
    FUNC(XCompositeUnredirectSubwindows) FUNC(XCompositeNameWindowPixmap) \
    FUNC(XCompositeGetOverlayWindow) FUNC(XCompositeReleaseOverlayWindow)
#define FIXES_FUNCS \
    FUNC(XFixesQueryExtension) FUNC(XFixesQueryVersion) FUNC(XFixesCreateRegion) \
    FUNC(XFixesDestroyRegion) FUNC(XFixesSetRegion) FUNC(XFixesUnionRegion) \
    FUNC(XFixesIntersectRegion) FUNC(XFixesSubtractRegion) FUNC(XFixesTranslateRegion) \
    FUNC(XFixesCreateRegionFromWindow) FUNC(XFixesSetPictureClipRegion) \
    FUNC(XFixesSetWindowShapeRegion) FUNC(XFixesFetchRegion)
#define RENDER_FUNCS \
    FUNC(XRenderQueryExtension) FUNC(XRenderQueryVersion) FUNC(XRenderFindVisualFormat) \
    FUNC(XRenderCreatePicture) FUNC(XRenderFreePicture) FUNC(XRenderComposite) \
    FUNC(XRenderFillRectangle) FUNC(XRenderCreateSolidFill) FUNC(XRenderFindStandardFormat) \
    FUNC(XRenderSetPictureTransform) FUNC(XRenderSetPictureFilter)
#define SHAPE_FUNCS FUNC(XShapeQueryExtension) FUNC(XShapeSelectInput) FUNC(XShapeInputSelected)
#define FUNC(name) static typeof(name) *p##name;
X11_FUNCS
COMPOSITE_FUNCS
FIXES_FUNCS
RENDER_FUNCS
SHAPE_FUNCS
#undef FUNC

struct window
{
    struct window *next;
    Window id, parent;
    XWindowAttributes attr;
    int x, y;
    long added_mask;
    Bool added_shape;
    BOOL seen;
    Pixmap pixmap;
    Picture picture, alpha;
    BOOL shadow;
    unsigned int corner;
    Damage damage;
    unsigned long opacity;
    BOOL glass;
    BOOL frame_glass;
    BOOL aero_frame;         /* a Vista/7 glass frame: visible to the window's edges */
    BOOL dark_frame;      /* and the window has a dark title: a stronger shadow */
    BOOL full_frame;      /* and it is maximized or full screen: no shadow, border or corners */
    unsigned int border;  /* 8 no border, 16 its colour is in bits 8 to 31; else the usual one */
    int client[4];
    XRectangle kept_opaque[5];   /* opaque_parts before the client became empty (a minimize) */
    unsigned int kept_opaque_count;
    int margin[4];
    unsigned int backdrop;   /* WEX_BACKDROP_* */
    unsigned int tint;       /* with WEX_BACKDROP_TINT: 0xAABBGGRR */
    unsigned int blend;      /* with WEX_BACKDROP_BLEND: WEX_BLEND_PACK (lightness, luminosity opacity, tint alpha) */
    int region[4];           /* with WEX_BACKDROP_REGION: left, top, right, bottom in the client area */
    BOOL blur_expanded;      /* expand_blur_damage: this frame's damage already covers the blur area */
    Window above;            /* the sibling below, from the last ConfigureNotify */
    BOOL above_known;
    BOOL fresh;              /* tracked since the last frame: its area is damaged once */
};

static Display *dpy;
static Window root, desktop, owner, overlay;
static Window active_window;   /* the foreground window (compose_active): its shadow is stronger */
static Atom selection, opacity_atom, shadow_atom, margins_atom, backdrop_atom;
static int *x_error, damage_base, shape_base;
static BOOL enabled, redirected_root, redirected_desktop, tree_dirty, full_repaint, dirty;
static BOOL libraries_tried, libraries_loaded;
static struct window *windows;
static XserverRegion damage_region, scratch, clip;
static Pixmap back_pixmap;
static Picture back_picture, overlay_picture;
static int width, height;
static long desktop_added_mask;
/* Frame clock (docs/DWM_ARCHITECTURE.md section 2.3): the shared page, set by compose_clock under x_mutex
 * and written by compose_paint/compose_set under the same lock. The WM loop is not a Wine thread and must
 * not call Nt* waits or events: it bumps clock_generation, and a Wine thread of the shell waits for it in
 * compose_clock_wait and pulses the Win32 event. */
static struct dwm_clock_page *clock_page;
/* X Present (see above): present_conn is set while the root's CompleteNotify events are selected; one NotifyMSC is
 * outstanding at a time (present_pending), present_again asks for the next blank too (a paint after the request). */
static xcb_connection_t *present_conn;
static int present_opcode;
static uint32_t present_eid, present_serial;
static BOOL present_pending, present_again;
static UINT64 present_sent_us;
/* live thumbnails, replaced as a whole by compose_thumbnails under x_mutex */
#define WATCH_AFTER_US 30000000
static UINT64 slow_us;   /* a frame that takes longer is slow, 0: none is */
static struct { unsigned int skip, samples, slow; UINT64 start, after; } watch;   /* watch_frame; none before "after" */
static struct { unsigned int slow; UINT64 next; } doubt;   /* too_slow: slow measurements so far, when to take the next; 0: none */

static struct compose_thumb thumbs[WEX_THUMB_MAX];
static unsigned int thumb_count;

static BOOL load_libraries(void)
{
    void *lib;
    if (libraries_tried) return libraries_loaded;
    libraries_tried = TRUE;
    /* Handles stay loaded for the lifetime of the Unix library, like x11wm. */
#define FUNC(name) if (!(p##name = dlsym( lib, #name ))) return FALSE;
    if (!(lib = dlopen( SONAME_LIBX11, RTLD_NOW ))) return FALSE;
    X11_FUNCS
    if (!(lib = dlopen( SONAME_LIBXCOMPOSITE, RTLD_NOW ))) return FALSE;
    COMPOSITE_FUNCS
    if (!(lib = dlopen( SONAME_LIBXFIXES, RTLD_NOW ))) return FALSE;
    FIXES_FUNCS
    if (!(lib = dlopen( SONAME_LIBXRENDER, RTLD_NOW ))) return FALSE;
    RENDER_FUNCS
    if (!(lib = dlopen( "libXext.so.6", RTLD_NOW ))) return FALSE;
    SHAPE_FUNCS
    if (!(lib = dlopen( "libXdamage.so.1", RTLD_NOW ))) return FALSE;
    FUNC(XDamageQueryExtension)
    FUNC(XDamageQueryVersion)
    FUNC(XDamageCreate)
    FUNC(XDamageDestroy)
    FUNC(XDamageSubtract)
#undef FUNC
    libraries_loaded = TRUE;
    return TRUE;
}

static BOOL sync_ok(void)
{
    pXSync( dpy, False );
    return !*x_error;
}

static struct window *find_window( Window id )
{
    struct window *w;
    for (w = windows; w; w = w->next) if (w->id == id) return w;
    return NULL;
}

static void free_surface( struct window *w )
{
    if (w->picture) pXRenderFreePicture( dpy, w->picture );
    if (w->pixmap) pXFreePixmap( dpy, w->pixmap );
    w->picture = w->pixmap = 0;
}

static void free_window( struct window *w, BOOL destroyed )
{
    free_surface( w );
    if (w->alpha) pXRenderFreePicture( dpy, w->alpha );
    if (w->damage) pXDamageDestroy( dpy, w->damage );
    if (!destroyed)
    {
        XWindowAttributes attr;
        if (pXGetWindowAttributes( dpy, w->id, &attr ))
        {
            /* Remove only bits added by us, preserving WM changes meanwhile. */
            pXSelectInput( dpy, w->id, attr.your_event_mask & ~w->added_mask );
            if (w->added_shape) pXShapeSelectInput( dpy, w->id, 0 );
        }
    }
    free( w );
}

/* The last picture of windows that were unmapped (minimized or hidden), so their thumbnails keep showing them, as on
 * Windows. A named window pixmap stays valid after the unmap. Freed when the window is destroyed or mapped again.
 * ponytail: 16 slots, oldest replaced first; a per-window budget if taskbars with more minimized windows matter. */
#define RETAINED_MAX 16
static struct retained { Window id; Pixmap pixmap; Picture picture; int width, height, depth; UINT64 when;
                         XRectangle opaque[5]; unsigned int opaque_count; } retained[RETAINED_MAX];
static unsigned int retained_next;

static UINT64 now_ms(void)
{
    struct timespec ts;
    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * (UINT64)1000 + ts.tv_nsec / 1000000;
}

static BOOL is_offscreen( const struct window *w )
{
    return w->x + w->attr.width <= 0 || w->y + w->attr.height <= 0;
}

static void free_retained( struct retained *r )
{
    if (r->picture) pXRenderFreePicture( dpy, r->picture );
    if (r->pixmap) pXFreePixmap( dpy, r->pixmap );
    memset( r, 0, sizeof(*r) );
}

static struct retained *find_retained( Window id )
{
    unsigned int i;
    for (i = 0; i < RETAINED_MAX; i++) if (retained[i].id == id) return &retained[i];
    return NULL;
}

static void drop_retained( Window id )
{
    struct retained *r;
    if (id && (r = find_retained( id ))) free_retained( r );
}

/* The parts of a glass window that are drawn without their alpha (GDI leaves it 0), in window coordinates: the client less
 * its margins, and the frame unless that is glass too. The rest of the window blends. */
static unsigned int opaque_parts( const struct window *w, XRectangle parts[5] )
{
    int win_w = w->attr.width + 2 * w->attr.border_width, win_h = w->attr.height + 2 * w->attr.border_width;
    int left = w->client[0], top = w->client[1], right = left + w->client[2], bottom = top + w->client[3];
    BOOL full_glass = w->margin[0] == -1 || w->margin[1] == -1 || w->margin[2] == -1 || w->margin[3] == -1;
    int box[5][4] = {{ left + w->margin[0], top + w->margin[2], right - w->margin[1], bottom - w->margin[3] },
                     { 0, 0, win_w, top }, { 0, bottom, win_w, win_h },
                     { 0, top, left, bottom }, { right, top, win_w, bottom }};
    unsigned int i, count = 0;

    if (!w->glass || w->attr.depth != 32) return 0;
    for (i = full_glass ? 1 : 0; i < (w->frame_glass ? 1 : 5); i++)
    {
        if (box[i][2] <= box[i][0] || box[i][3] <= box[i][1]) continue;
        parts[count].x = box[i][0];
        parts[count].y = box[i][1];
        parts[count].width = box[i][2] - box[i][0];
        parts[count].height = box[i][3] - box[i][1];
        count++;
    }
    return count;
}

/* Wine shrinks a window to its icon size just before unmapping it on minimize: a picture kept at that resize
 * (less than a second ago) is the one to show, not the icon-sized one */
static void retain_surface( struct window *w )
{
    struct retained *r;
    if (!w->picture || (w->parent != desktop && w->parent != root)) return;
    if ((r = find_retained( w->id )) && now_ms() - r->when < 1000) return;
    drop_retained( w->id );
    r = &retained[retained_next++ % RETAINED_MAX];
    if (r->id) free_retained( r );
    r->id = w->id;
    r->pixmap = w->pixmap;
    r->picture = w->picture;
    r->width = w->attr.width + 2 * w->attr.border_width;
    r->height = w->attr.height + 2 * w->attr.border_width;
    r->depth = w->attr.depth;
    r->when = now_ms();
    if (w->glass && (!w->client[2] || !w->client[3]))   /* the margins are the icon's already, the picture is not */
    {
        memcpy( r->opaque, w->kept_opaque, sizeof(r->opaque) );
        r->opaque_count = w->kept_opaque_count;
    }
    else r->opaque_count = opaque_parts( w, r->opaque );
    w->picture = w->pixmap = 0;
}

static void remove_window( Window id, BOOL destroyed )
{
    struct window **entry;
    if (destroyed) drop_retained( id );
    for (entry = &windows; *entry; entry = &(*entry)->next)
        if ((*entry)->id == id)
        {
            struct window *w = *entry;
            *entry = w->next;
            if (!destroyed) retain_surface( w );
            free_window( w, destroyed );
            break;
        }
}

static unsigned long get_cardinal( Window id, Atom atom, unsigned long fallback )
{
    Atom actual;
    int format;
    unsigned long count, left, value = fallback;
    unsigned char *data = NULL;
    if (pXGetWindowProperty( dpy, id, atom, 0, 1, False, XA_CARDINAL,
                             &actual, &format, &count, &left, &data ) == Success &&
        actual == XA_CARDINAL && format == 32 && count == 1)
        value = *(unsigned long *)data;
    if (data) pXFree( data );
    return value;
}

/* _WEX_DWM_BACKDROP: backdrop, tint, region[4] */
static void update_backdrop( struct window *w )
{
    Atom actual;
    int format, i;
    unsigned long count, left;
    unsigned char *data = NULL;
    w->backdrop = 0;
    w->blend = 0;
    if (pXGetWindowProperty( dpy, w->id, backdrop_atom, 0, 7, False, XA_CARDINAL,
                             &actual, &format, &count, &left, &data ) == Success &&
        actual == XA_CARDINAL && format == 32 && (count == 6 || count == 7))
    {
        unsigned long *values = (unsigned long *)data;
        w->backdrop = values[0];
        w->tint = values[1];
        for (i = 0; i < 4; i++) w->region[i] = (int)values[2 + i];
        if (count == 7 && (w->backdrop & WEX_BACKDROP_BLEND)) w->blend = values[6];
    }
    if (data) pXFree( data );
}

static void update_opacity( struct window *w )
{
    XRenderColor color = { 0, 0, 0, 0 };
    unsigned long opacity = get_cardinal( w->id, opacity_atom, 0xffffffff );
    if (opacity == w->opacity) return;
    if (w->alpha) pXRenderFreePicture( dpy, w->alpha );
    w->alpha = 0;
    w->opacity = opacity;
    if (opacity != 0xffffffff)
    {
        color.alpha = opacity >> 16;
        w->alpha = pXRenderCreateSolidFill( dpy, &color );
    }
}

/* DWM glass margins (P7a): the client rectangle and the four margins, in window coordinates.
 * A margin of -1 (0xffffffff) means the whole client area is glass. The 9th value is a flags word:
 * bit 0 means the frame is glass too (P10b), bit 1 an Aero frame, bit 2 dark mode, the rest is for border. Returns whether anything changed (winex11 rewrites it on every move). */
static BOOL update_margins( struct window *w )
{
    Atom actual;
    int format;
    unsigned long count, left;
    unsigned char *data = NULL;
    const struct window old = *w;
    if (pXGetWindowProperty( dpy, w->id, margins_atom, 0, 9, False, XA_CARDINAL,
                             &actual, &format, &count, &left, &data ) == Success &&
        actual == XA_CARDINAL && format == 32 && (count == 8 || count == 9))
    {
        unsigned long *values = (unsigned long *)data;
        if (w->client[2] && w->client[3] && (!values[2] || !values[3]))
            w->kept_opaque_count = opaque_parts( w, w->kept_opaque );
        w->glass = TRUE;
        w->frame_glass = count == 9 && (values[8] & 1);
        w->aero_frame = w->frame_glass && (values[8] & 2);
        w->dark_frame = w->frame_glass && (values[8] & 4);
        w->full_frame = w->frame_glass && (values[8] & 32);
        w->border = w->frame_glass ? (unsigned int)values[8] & ~(7u | 32u) : 0;
        w->client[0] = values[0];
        w->client[1] = values[1];
        w->client[2] = values[2];
        w->client[3] = values[3];
        w->margin[0] = (int)values[4];
        w->margin[1] = (int)values[5];
        w->margin[2] = (int)values[6];
        w->margin[3] = (int)values[7];
    }
    else
    {
        w->glass = FALSE;
        w->frame_glass = FALSE;
        w->aero_frame = w->dark_frame = w->full_frame = FALSE;
    }
    if (data) pXFree( data );
    if (w->glass == old.glass && w->frame_glass == old.frame_glass && w->aero_frame == old.aero_frame &&
        w->dark_frame == old.dark_frame && w->full_frame == old.full_frame && w->border == old.border &&
        (!w->glass || (!memcmp( w->client, old.client, sizeof(w->client) ) &&
                       !memcmp( w->margin, old.margin, sizeof(w->margin) ))))
        return FALSE;
    if (w->glass) TRACE( "glass %lx depth %d client %d,%d %dx%d frame %d\n", w->id, w->attr.depth,
                         w->client[0], w->client[1], w->client[2], w->client[3], w->frame_glass );
    return TRUE;
}

/* Damage a window's area with the reach of its shadows (P14). x, y: the window's inside corner in root coordinates,
 * as struct window keeps it. */
#define CLASS_REACH 16
#define FRAME_REACH 88   /* the longest of shadow_shapes */
static void damage_rect( const struct window *w, int x, int y, int width, int height, int border )
{
    int reach = w->glass && w->frame_glass ? FRAME_REACH : CLASS_REACH;
    XRectangle r;
    r.x = x - border - reach;
    r.y = y - border - reach;
    r.width = width + 2 * (border + reach);
    r.height = height + 2 * (border + reach);
    pXFixesSetRegion( dpy, scratch, &r, 1 );
    pXFixesUnionRegion( dpy, damage_region, damage_region, scratch );
    dirty = TRUE;
}

static void damage_window( const struct window *w )
{
    damage_rect( w, w->x, w->y, w->attr.width, w->attr.height, w->attr.border_width );
}

static struct window *track_window( Window id, Window parent )
{
    struct window *w = find_window( id );
    XWindowAttributes attr;
    Window child;
    int x, y;
    long mask = PropertyChangeMask | StructureNotifyMask;
    if (id == overlay || id == owner || !pXGetWindowAttributes( dpy, id, &attr ) ||
        attr.class == InputOnly || attr.map_state != IsViewable) return NULL;
    if (!pXTranslateCoordinates( dpy, id, root, 0, 0, &x, &y, &child )) return NULL;
    if (!w)
    {
        if (!(w = calloc( 1, sizeof(*w) ))) return NULL;
        w->id = id;
        w->fresh = TRUE;
        w->opacity = 0xffffffff;
        w->added_mask = mask & ~attr.your_event_mask;
        pXSelectInput( dpy, id, attr.your_event_mask | mask );
        w->added_shape = !pXShapeInputSelected( dpy, id );
        pXShapeSelectInput( dpy, id, ShapeNotifyMask );
        *x_error = 0;
        w->damage = pXDamageCreate( dpy, id, 3 /* XDamageReportNonEmpty */ );
        if (!sync_ok()) { w->damage = 0; free_window( w, FALSE ); return NULL; }
        w->next = windows;
        windows = w;
    }
    if (w->attr.width != attr.width || w->attr.height != attr.height ||
        w->attr.border_width != attr.border_width || w->parent != parent)
        free_surface( w );
    /* moved or resized before its ConfigureNotify came: repaint where it was, and where it is (fresh) */
    if (!w->fresh && (w->x != x || w->y != y || w->attr.width != attr.width || w->attr.height != attr.height ||
                      w->attr.border_width != attr.border_width))
    {
        damage_window( w );
        w->fresh = TRUE;
    }
    w->attr = attr;
    w->parent = parent;
    w->x = x;
    w->y = y;
    w->seen = TRUE;
    /* mapped again on screen: live pixels from now on (Wine maps a minimized window off screen, at -32000) */
    if (!is_offscreen( w )) drop_retained( id );
    update_opacity( w );
    update_margins( w );
    w->shadow = !!get_cardinal( w->id, shadow_atom, 0 );
    update_backdrop( w );
    return w;
}

static void scan_children( Window parent )
{
    Window dummy, *children = NULL;
    unsigned int i, count;
    if (!pXQueryTree( dpy, parent, &dummy, &dummy, &children, &count )) return;
    for (i = 0; i < count; i++) track_window( children[i], parent );
    if (children) pXFree( children );
}

static void scan_windows(void)
{
    struct window *w, **entry;
    for (w = windows; w; w = w->next) w->seen = FALSE;
    scan_children( root );
    scan_children( desktop );
    for (entry = &windows; *entry; )
    {
        w = *entry;
        if (!w->seen) { damage_window( w ); *entry = w->next; free_window( w, FALSE ); }
        else entry = &w->next;
    }
    tree_dirty = FALSE;
}

static void free_output(void)
{
    if (overlay_picture) pXRenderFreePicture( dpy, overlay_picture );
    if (back_picture) pXRenderFreePicture( dpy, back_picture );
    if (back_pixmap) pXFreePixmap( dpy, back_pixmap );
    if (overlay) pXCompositeReleaseOverlayWindow( dpy, root );
    overlay = overlay_picture = back_picture = back_pixmap = 0;
}

static BOOL create_output(void)
{
    XWindowAttributes attr;
    XRenderPictFormat *format;
    XserverRegion empty;
    if (!pXGetWindowAttributes( dpy, root, &attr )) return FALSE;
    width = attr.width;
    height = attr.height;
    *x_error = 0;
    overlay = pXCompositeGetOverlayWindow( dpy, root );
    if (!sync_ok() || !overlay || !pXGetWindowAttributes( dpy, overlay, &attr )) return FALSE;
    pXSelectInput( dpy, overlay, ExposureMask );
    empty = pXFixesCreateRegion( dpy, NULL, 0 );
    pXFixesSetWindowShapeRegion( dpy, overlay, ShapeInput, 0, 0, empty );
    pXFixesDestroyRegion( dpy, empty );
    if (!(format = pXRenderFindVisualFormat( dpy, attr.visual ))) return FALSE;
    back_pixmap = pXCreatePixmap( dpy, root, width, height, attr.depth );
    back_picture = pXRenderCreatePicture( dpy, back_pixmap, format, 0, NULL );
    overlay_picture = pXRenderCreatePicture( dpy, overlay, format, 0, NULL );
    return sync_ok();
}

/* Cached Mica (P12a): the desktop picture averaged down by repeated halving (a bilinear sample between four pixels
 * is a 2x2 box filter) and scaled back up with bilinear filtering, then tinted where it is painted. Rebuilt when the
 * desktop is damaged or resized; it never samples other windows. */
#define MICA_STEPS 5
static BOOL name_surface( struct window *w );
static Pixmap mica_pixmap;
static Picture mica_picture;
static BOOL mica_dirty = TRUE;

static void free_mica(void)
{
    if (mica_picture) pXRenderFreePicture( dpy, mica_picture );
    if (mica_pixmap) pXFreePixmap( dpy, mica_pixmap );
    mica_picture = mica_pixmap = 0;
    mica_dirty = TRUE;
}

static void set_scale( Picture picture, double sx, double sy, const char *filter )
{
    XTransform transform = {{{ 0 }}};
    transform.matrix[0][0] = XDoubleToFixed( sx );
    transform.matrix[1][1] = XDoubleToFixed( sy );
    transform.matrix[2][2] = XDoubleToFixed( 1 );
    pXRenderSetPictureTransform( dpy, picture, &transform );
    pXRenderSetPictureFilter( dpy, picture, filter, NULL, 0 );
}

/* The wallpaper: the lowest mapped child covering the whole virtual desktop, which is the shell's desktop window
 * (redirected on its own, so the desktop pixmap does not have it), else the desktop itself. */
static Window mica_source;

static struct window *wallpaper_window( struct window *desk )
{
    Window dummy, *children = NULL;
    unsigned int i, count = 0;
    struct window *w = NULL;

    if (pXQueryTree( dpy, desktop, &dummy, &dummy, &children, &count ))
        for (i = 0; i < count && !w; i++)
            if ((w = find_window( children[i] )) &&
                (w->x != desk->x || w->y != desk->y || w->attr.width != desk->attr.width ||
                 w->attr.height != desk->attr.height)) w = NULL;
    if (children) pXFree( children );
    return w ? w : desk;
}

/* The luminosity and colour blend (blend_pixmap) is done on the smallest, blurred image, before it is scaled up: the
 * backdrop there is smooth, so this is the same picture at a thousandth of the pixels. */
struct blend_params { unsigned int blend, tint; };
static BOOL blend_pixmap( Pixmap pixmap, const XRenderPictFormat *format, int pw, int ph, unsigned int blend,
                          unsigned int tint );

/* Halve source (width x height) steps times, then scale it back up into dest at (x, y), through mask (a window's
 * opacity) if any; the source's transform is reset afterwards. With bp the smallest image is blended first and
 * *blended says whether that worked. */
static void blur_into( Picture source, int width, int height, int steps, Picture dest, int x, int y, Picture mask,
                       const struct blend_params *bp, BOOL *blended )
{
    XRenderPictureAttributes attr = { 0 };
    XRenderPictFormat *format = pXRenderFindStandardFormat( dpy, PictStandardRGB24 );
    Pixmap pixmap[2] = { 0 };
    Picture level[2] = { 0 }, from = source;
    int i, w = width, h = height;

    if (blended) *blended = FALSE;
    if (!format) return;
    attr.repeat = RepeatPad;   /* the upscale samples half a pixel past the edges */
    for (i = 0; i < steps && w > 1 && h > 1; i++)
    {
        int next = i & 1, nw = w / 2, nh = h / 2;
        if (level[next]) pXRenderFreePicture( dpy, level[next] );
        if (pixmap[next]) pXFreePixmap( dpy, pixmap[next] );
        pixmap[next] = pXCreatePixmap( dpy, root, nw, nh, 24 );
        level[next] = pXRenderCreatePicture( dpy, pixmap[next], format, CPRepeat, &attr );
        set_scale( from, (double)w / nw, (double)h / nh, "bilinear" );
        pXRenderComposite( dpy, PictOpSrc, from, None, level[next], 0, 0, 0, 0, 0, 0, nw, nh );
        from = level[next];
        w = nw;
        h = nh;
    }
    if (bp && i > 0 && blended) *blended = blend_pixmap( pixmap[(i - 1) & 1], format, w, h, bp->blend, bp->tint );
    set_scale( from, (double)w / width, (double)h / height, "bilinear" );
    pXRenderComposite( dpy, mask ? PictOpOver : PictOpSrc, from, mask, dest, 0, 0, 0, 0, x, y, width, height );
    set_scale( source, 1, 1, "nearest" );
    for (i = 0; i < 2; i++)
    {
        if (level[i]) pXRenderFreePicture( dpy, level[i] );
        if (pixmap[i]) pXFreePixmap( dpy, pixmap[i] );
    }
}

static void build_mica( struct window *desk )
{
    XRenderPictFormat *format;

    free_mica();
    mica_dirty = FALSE;
    if (!desk) return;
    desk = wallpaper_window( desk );
    mica_source = desk->id;
    if (!name_surface( desk ) || !(format = pXRenderFindStandardFormat( dpy, PictStandardRGB24 ))) return;
    *x_error = 0;
    mica_pixmap = pXCreatePixmap( dpy, root, desk->attr.width, desk->attr.height, 24 );
    mica_picture = pXRenderCreatePicture( dpy, mica_pixmap, format, 0, NULL );
    blur_into( desk->picture, desk->attr.width, desk->attr.height, MICA_STEPS, mica_picture, 0, 0, None, NULL, NULL );
    if (!sync_ok())
    {
        free_mica();
        mica_dirty = FALSE;   /* until the desktop changes again */
    }
    TRACE( "mica from %lx %dx%d depth %d (desktop %lx)\n", desk->id, desk->attr.width, desk->attr.height,
           desk->attr.depth, desktop );
}

/* Live blur (P12b): what is already composed below the window, blurred in place. The back buffer holds this
 * frame's lower windows only where it was repainted, so expand_blur_damage repaints a blurred window's whole
 * area (plus the reach of the filter) whenever any of it is damaged; the window never samples itself. */
#define BLUR_STEPS 3      /* Aero glass and ACCENT_ENABLE_BLURBEHIND */
#define ACRYLIC_STEPS 5   /* Acrylic */
#define BLUR_REACH (1 << ACRYLIC_STEPS)

static BOOL live_blur( const struct window *w )
{
    return (w->backdrop & (WEX_BACKDROP_BLUR | WEX_BACKDROP_ACRYLIC)) && w->glass && w->attr.depth == 32;
}

static XRectangle blur_area( const struct window *w )
{
    XRectangle r;
    int x = max( w->x - BLUR_REACH, 0 ), y = max( w->y - BLUR_REACH, 0 );
    int right = min( w->x + w->attr.width + 2 * w->attr.border_width + BLUR_REACH, width );
    int bottom = min( w->y + w->attr.height + 2 * w->attr.border_width + BLUR_REACH, height );
    r.x = x;
    r.y = y;
    r.width = max( right - x, 0 );
    r.height = max( bottom - y, 0 );
    return r;
}

/* Repeated until nothing grows: one blurred window's expansion may reach another already visited. Each window
 * expands at most once, so this ends. */
static void expand_blur_damage(void)
{
    struct window *w;
    BOOL grown;
    for (w = windows; w; w = w->next) w->blur_expanded = FALSE;
    do
    {
        grown = FALSE;
        for (w = windows; w; w = w->next)
        {
            XRectangle r, *rects;
            int count = 0;
            if (w->blur_expanded || !live_blur( w )) continue;
            r = blur_area( w );
            pXFixesSetRegion( dpy, scratch, &r, 1 );
            pXFixesIntersectRegion( dpy, scratch, scratch, damage_region );
            if ((rects = pXFixesFetchRegion( dpy, scratch, &count ))) pXFree( rects );
            if (!count) continue;
            pXFixesSetRegion( dpy, scratch, &r, 1 );
            pXFixesUnionRegion( dpy, damage_region, damage_region, scratch );
            w->blur_expanded = grown = TRUE;
        }
    } while (grown);
}

/* The luminosity and colour blend of docs/MATERIAL_BLEND_NOTE.md on a pixmap of the blurred backdrop, per pixel on the
 * CPU: x = b + L (SetLum(b, Y) - b), out = x + a (SetLum(t, Lum(x)) - x), with the luma weights 0.30, 0.59, 0.11 and
 * the clip of the non-separable blend modes. blend is WEX_BLEND_PACK(Y, L, a); tint is 0xAABBGGRR (its alpha unused). */
static double luma( const double *c ) { return 0.30 * c[0] + 0.59 * c[1] + 0.11 * c[2]; }

static void set_lum( double *c, double l )
{
    double d = l - luma( c ), n, x;
    int i;

    for (i = 0; i < 3; i++) c[i] += d;
    n = min( min( c[0], c[1] ), c[2] );
    x = max( max( c[0], c[1] ), c[2] );
    if (n < 0) for (i = 0; i < 3; i++) c[i] = l + (c[i] - l) * l / (l - n);
    if (x > 1) for (i = 0; i < 3; i++) c[i] = l + (c[i] - l) * (1 - l) / (x - l);
}

static void blend_rgb( double *c, unsigned int blend, const double *tint )
{
    double y = (blend & 0xff) / 255.0, opacity = (blend >> 8 & 0xff) / 255.0, alpha = (blend >> 16 & 0xff) / 255.0;
    double s[3], x[3], t[3];
    int i;

    for (i = 0; i < 3; i++) s[i] = c[i];
    set_lum( s, y );
    for (i = 0; i < 3; i++) x[i] = c[i] + opacity * (s[i] - c[i]);
    for (i = 0; i < 3; i++) t[i] = tint[i];
    set_lum( t, luma( x ) );
    for (i = 0; i < 3; i++) c[i] = x[i] + alpha * (t[i] - x[i]);
}

/* The pixel layout is the one of the XRender format the pixmap's picture was made with (the pixmap's own image has no
 * masks): 8 bit channels with distinct byte shifts, a 32 bit pixel, either byte order. Anything else returns FALSE, and
 * the caller draws the tint over the backdrop as before. */
static BOOL blend_layout( const XRenderPictFormat *format, const XImage *image, int *shift )
{
    const XRenderDirectFormat *d;

    if (!format || format->type != PictTypeDirect || image->bits_per_pixel != 32) return FALSE;
    d = &format->direct;
    if (d->redMask != 0xff || d->greenMask != 0xff || d->blueMask != 0xff) return FALSE;
    if ((d->red | d->green | d->blue) & 7) return FALSE;
    if (d->red > 24 || d->green > 24 || d->blue > 24) return FALSE;
    if (d->red == d->green || d->red == d->blue || d->green == d->blue) return FALSE;
    shift[0] = d->red; shift[1] = d->green; shift[2] = d->blue;
    return image->byte_order == LSBFirst || image->byte_order == MSBFirst;
}

static unsigned int get_pixel( const unsigned char *p, int byte_order )
{
    return byte_order == LSBFirst ? p[0] | p[1] << 8 | p[2] << 16 | (unsigned int)p[3] << 24
                                  : p[3] | p[2] << 8 | p[1] << 16 | (unsigned int)p[0] << 24;
}

static void put_pixel( unsigned char *p, unsigned int v, int byte_order )
{
    if (byte_order == LSBFirst) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
    else { p[3] = v; p[2] = v >> 8; p[1] = v >> 16; p[0] = v >> 24; }
}

/* The same blend in integers, for the common case of a neutral tint (all the materials' own tints): the luma is
 * (77 r + 151 g + 28 b) >> 8, the weights 0.30, 0.59, 0.11 in 256ths. Y, L and a are 0..255. The luminosity step shifts
 * every channel by the same amount unless a channel leaves 0..255 (a saturated colour), when SetLum clips toward the
 * new luma; the colour step with a neutral tint moves each channel toward the luma by a. Equal to blend_rgb to one level. */
static inline int idiv255( int v ) { return v >= 0 ? (v * 257 + 32768) >> 16 : -((-v * 257 + 32768) >> 16); }

static inline unsigned int blend_neutral( int r, int g, int b, int y, int lop, int alpha )
{
    int c[3] = { r, g, b }, i, s[3], d = y - ((77 * r + 151 * g + 28 * b + 128) >> 8);
    int n = min( min( r, g ), b ) + d, x = max( max( r, g ), b ) + d, lx;

    for (i = 0; i < 3; i++) s[i] = c[i] + d;
    if (n < 0) for (i = 0; i < 3; i++) s[i] = y + (s[i] - y) * y / (y - n);
    if (x > 255) for (i = 0; i < 3; i++) s[i] = y + (s[i] - y) * (255 - y) / (x - y);
    for (i = 0; i < 3; i++) s[i] = c[i] + idiv255( (s[i] - c[i]) * lop );
    lx = (77 * s[0] + 151 * s[1] + 28 * s[2] + 128) >> 8;
    for (i = 0; i < 3; i++)
    {
        s[i] += idiv255( (lx - s[i]) * alpha );
        s[i] = s[i] < 0 ? 0 : s[i] > 255 ? 255 : s[i];
    }
    return s[0] << 16 | s[1] << 8 | s[2];   /* r, g, b as 0xRRGGBB */
}

/* trace of the cost of the CPU pass (get image, per pixel blend, put image), a line per 60 calls; +wexhost */
static void blend_stats( int pw, int ph, double ms, const double *part )
{
    static double total, worst, parts[3];
    static int calls;
    int i;

    total += ms;
    for (i = 0; i < 3; i++) parts[i] += part[i];
    if (ms > worst) worst = ms;
    if (++calls < 60) return;
    TRACE( "blend %dx%d: %d calls, mean %.3f ms (get %.3f, blend %.3f, put %.3f), worst %.3f ms.\n", pw, ph, calls,
           total / calls, parts[0] / calls, parts[1] / calls, parts[2] / calls, worst );
    calls = 0;
    total = worst = parts[0] = parts[1] = parts[2] = 0;
}

static BOOL blend_pixmap_timed( Pixmap pixmap, const XRenderPictFormat *format, int pw, int ph, unsigned int blend,
                                unsigned int tint, double *part );

static BOOL blend_pixmap( Pixmap pixmap, const XRenderPictFormat *format, int pw, int ph, unsigned int blend,
                          unsigned int tint )
{
    struct timespec t0, t1;
    double part[3] = { 0, 0, 0 };
    BOOL ok;

    clock_gettime( CLOCK_MONOTONIC, &t0 );
    ok = blend_pixmap_timed( pixmap, format, pw, ph, blend, tint, part );
    clock_gettime( CLOCK_MONOTONIC, &t1 );
    if (ok) blend_stats( pw, ph, (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6, part );
    return ok;
}

static double elapsed_ms( const struct timespec *a, const struct timespec *b )
{
    return (b->tv_sec - a->tv_sec) * 1000.0 + (b->tv_nsec - a->tv_nsec) / 1e6;
}

static BOOL blend_pixmap_timed( Pixmap pixmap, const XRenderPictFormat *format, int pw, int ph, unsigned int blend,
                                unsigned int tint, double *part )
{
    struct timespec t0, t1, t2, t3;
    XImage *image;
    double tint_rgb[3] = { (tint & 0xff) / 255.0, (tint >> 8 & 0xff) / 255.0, (tint >> 16 & 0xff) / 255.0 };
    BOOL ok = FALSE, neutral = (tint & 0xff) == (tint >> 8 & 0xff) && (tint & 0xff) == (tint >> 16 & 0xff);
    int shift[3], x, y, i;
    GC gc;

    clock_gettime( CLOCK_MONOTONIC, &t0 );
    image = pXGetImage( dpy, pixmap, 0, 0, pw, ph, AllPlanes, ZPixmap );
    clock_gettime( CLOCK_MONOTONIC, &t1 );
    part[0] = elapsed_ms( &t0, &t1 );
    if (!image) return FALSE;
    if (blend_layout( format, image, shift ) && (gc = pXCreateGC( dpy, pixmap, 0, NULL )))
    {
        unsigned int keep = ~(0xffu << shift[0] | 0xffu << shift[1] | 0xffu << shift[2]);
        int by = blend & 0xff, bl = blend >> 8 & 0xff, ba = blend >> 16 & 0xff;

        for (y = 0; y < ph; y++)
        {
            unsigned char *row = (unsigned char *)image->data + y * image->bytes_per_line;
            for (x = 0; x < pw; x++)
            {
                unsigned int pixel = get_pixel( row + x * 4, image->byte_order ), out;

                if (neutral)
                {
                    unsigned int rgb = blend_neutral( pixel >> shift[0] & 0xff, pixel >> shift[1] & 0xff,
                                                      pixel >> shift[2] & 0xff, by, bl, ba );
                    out = (pixel & keep) | (rgb >> 16) << shift[0] | (rgb >> 8 & 0xff) << shift[1] | (rgb & 0xff) << shift[2];
                }
                else
                {
                    double c[3] = { (pixel >> shift[0] & 0xff) / 255.0, (pixel >> shift[1] & 0xff) / 255.0,
                                    (pixel >> shift[2] & 0xff) / 255.0 };

                    out = pixel & keep;
                    blend_rgb( c, blend, tint_rgb );
                    for (i = 0; i < 3; i++)
                        out |= (c[i] <= 0 ? 0 : c[i] >= 1 ? 255 : (unsigned int)(c[i] * 255 + 0.5)) << shift[i];
                }
                put_pixel( row + x * 4, out, image->byte_order );
            }
        }
        clock_gettime( CLOCK_MONOTONIC, &t2 );
        part[1] = elapsed_ms( &t1, &t2 );
        pXPutImage( dpy, pixmap, gc, image, 0, 0, 0, 0, pw, ph );
        pXFreeGC( dpy, gc );
        clock_gettime( CLOCK_MONOTONIC, &t3 );
        part[2] = elapsed_ms( &t2, &t3 );
        ok = TRUE;
    }
    else WARN( "no blend for a %dx%d image of %d bits, byte order %d: the tint is drawn over.\n", pw, ph,
               image->bits_per_pixel, image->byte_order );
    image->f.destroy_image( image );
    return ok;
}

/* the tint colour of the blend: the one the shell sent (0xAABBGGRR), else the gray default of the material */
static unsigned int blend_tint( const struct window *w )
{
    unsigned int gray = w->backdrop & WEX_BACKDROP_DARK ? 0x20 : 0xf3;
    return (w->backdrop & WEX_BACKDROP_TINT) ? w->tint : 0xff000000 | gray << 16 | gray << 8 | gray;
}

/* A premultiplied tint over the back picture, faded with the window's opacity */
static void fill_tint( const struct window *w, XRenderColor tint, int x, int y, int width, int height )
{
    if (w->opacity != 0xffffffff)
    {
        double scale = w->opacity / 4294967295.0;
        tint.alpha *= scale;
        tint.red *= scale;
        tint.green *= scale;
        tint.blue *= scale;
    }
    if (tint.alpha) pXRenderFillRectangle( dpy, PictOpOver, back_picture, &tint, x, y, width, height );
}

/* Under the glass of a window with a live blur or a gradient accent (the back picture's clip is set, and restored
 * to clip afterwards): the blur, narrowed to the box of DwmEnableBlurBehindWindow's region, then the tint
 * (GradientColor, or for Acrylic without one F3F3F3 light, 202020 dark, at 70 %). */
static void paint_accent( const struct window *w )
{
    XRenderPictureAttributes attr = { 0 };
    XRenderPictFormat *format = pXRenderFindStandardFormat( dpy, PictStandardRGB24 );
    XRectangle r = blur_area( w );
    XserverRegion area = clip;
    XRenderColor tint = { 0 };
    BOOL acrylic = !!(w->backdrop & WEX_BACKDROP_ACRYLIC);
    BOOL blended = FALSE;   /* the luminosity and colour blend replaced the blur copy and the tint */

    if (!format || !r.width || !r.height) return;
    if (w->backdrop & WEX_BACKDROP_REGION)
    {
        XRectangle box;
        box.x = w->x + w->client[0] + w->region[0];
        box.y = w->y + w->client[1] + w->region[1];
        box.width = max( w->region[2] - w->region[0], 0 );
        box.height = max( w->region[3] - w->region[1], 0 );
        area = pXFixesCreateRegion( dpy, &box, 1 );
        pXFixesIntersectRegion( dpy, area, area, clip );
        pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, area );
    }
    if (live_blur( w ))
    {
        Pixmap pixmap = pXCreatePixmap( dpy, root, r.width, r.height, 24 );
        Picture copy;
        attr.repeat = RepeatPad;
        copy = pXRenderCreatePicture( dpy, pixmap, format, CPRepeat, &attr );
        pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, None );
        pXRenderComposite( dpy, PictOpSrc, back_picture, None, copy, r.x, r.y, 0, 0, 0, 0, r.width, r.height );
        pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, area );
        {
            struct blend_params bp = { w->blend, blend_tint( w ) };
            BOOL want = (w->blend & WEX_BLEND_VALID) && acrylic;

            blur_into( copy, r.width, r.height, acrylic ? ACRYLIC_STEPS : BLUR_STEPS, back_picture, r.x, r.y, w->alpha,
                       want ? &bp : NULL, &blended );
        }
        pXRenderFreePicture( dpy, copy );
        pXFreePixmap( dpy, pixmap );
    }
    /* ponytail: no noise under the Acrylic tint; the luminosity layer is the blend above when the shell sent one */
    if (blended) tint.alpha = 0;
    else if (w->backdrop & WEX_BACKDROP_TINT)
    {
        unsigned int a = w->tint >> 24;
        tint.alpha = a * 257;
        tint.red = (w->tint & 0xff) * a * 257 / 255;
        tint.green = (w->tint >> 8 & 0xff) * a * 257 / 255;
        tint.blue = (w->tint >> 16 & 0xff) * a * 257 / 255;
    }
    else if (acrylic)
    {
        unsigned int gray = w->backdrop & WEX_BACKDROP_DARK ? 0x20 : 0xf3;
        tint.alpha = 0xb333;
        tint.red = tint.green = tint.blue = gray * 257 * (tint.alpha / 65535.0);
    }
    fill_tint( w, tint, r.x, r.y, r.width, r.height );
    if (area != clip)
    {
        pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, clip );
        pXFixesDestroyRegion( dpy, area );
    }
}

/* Under the glass of a Mica window (the back picture's clip is set): the cached desktop, then the tint
 * (light F3F3F3 at 50 %, dark 202020 at 80 %, premultiplied). Opaque tint when there is no cached desktop. */
static void paint_mica( const struct window *w )
{
    struct window *desk = find_window( desktop );
    XRenderColor tint;
    unsigned int gray = w->backdrop & WEX_BACKDROP_DARK ? 0x20 : 0xf3;
    /* the tint the shell sent (its shared table, wexhost.h: wex_material_default_tint), else the same values here */
    unsigned int red = gray, green = gray, blue = gray;
    unsigned int alpha = w->backdrop & WEX_BACKDROP_DARK ? 0xcc : 0x80;

    if (w->backdrop & WEX_BACKDROP_TINT)
    {
        red = w->tint & 0xff; green = w->tint >> 8 & 0xff; blue = w->tint >> 16 & 0xff;
        alpha = w->tint >> 24;
    }
    if (mica_dirty) build_mica( desk );
    if ((w->blend & WEX_BLEND_VALID) && mica_picture && desk)
    {
        /* the window's box of the cached desktop (already blurred, so smooth) sampled down to a 32nd, blended on the CPU
         * there, and scaled up under the clip and opacity */
        XRenderPictFormat *format = pXRenderFindStandardFormat( dpy, PictStandardRGB24 );
        XRenderPictureAttributes attr = { 0 };
        int x = max( w->x, 0 ), y = max( w->y, 0 );
        int right = min( w->x + w->attr.width + 2 * w->attr.border_width, width );
        int bottom = min( w->y + w->attr.height + 2 * w->attr.border_width, height );
        int bw = right - x, bh = bottom - y, nw = max( bw / 32, 1 ), nh = max( bh / 32, 1 );

        if (format && bw > 0 && bh > 0)
        {
            Pixmap small = pXCreatePixmap( dpy, root, nw, nh, 24 );
            Picture small_picture;
            XTransform transform = {{{ 0 }}};
            BOOL done;

            attr.repeat = RepeatPad;
            small_picture = pXRenderCreatePicture( dpy, small, format, CPRepeat, &attr );
            transform.matrix[0][0] = XDoubleToFixed( (double)bw / nw );
            transform.matrix[1][1] = XDoubleToFixed( (double)bh / nh );
            transform.matrix[0][2] = XDoubleToFixed( x - desk->x );
            transform.matrix[1][2] = XDoubleToFixed( y - desk->y );
            transform.matrix[2][2] = XDoubleToFixed( 1 );
            pXRenderSetPictureTransform( dpy, mica_picture, &transform );
            pXRenderSetPictureFilter( dpy, mica_picture, "bilinear", NULL, 0 );
            pXRenderComposite( dpy, PictOpSrc, mica_picture, None, small_picture, 0, 0, 0, 0, 0, 0, nw, nh );
            set_scale( mica_picture, 1, 1, "nearest" );
            if ((done = blend_pixmap( small, format, nw, nh, w->blend, blend_tint( w ) )))
            {
                set_scale( small_picture, (double)nw / bw, (double)nh / bh, "bilinear" );
                pXRenderComposite( dpy, w->alpha ? PictOpOver : PictOpSrc, small_picture, w->alpha, back_picture,
                                   0, 0, 0, 0, x, y, bw, bh );
            }
            pXRenderFreePicture( dpy, small_picture );
            pXFreePixmap( dpy, small );
            if (done) return;
        }
    }
    tint.alpha = 0xffff;
    if (mica_picture && desk)
    {
        pXRenderComposite( dpy, w->alpha ? PictOpOver : PictOpSrc, mica_picture, w->alpha, back_picture,
                           0, 0, 0, 0, desk->x, desk->y, desk->attr.width, desk->attr.height );
        tint.alpha = alpha * 257;
    }
    tint.red = red * 257 * (tint.alpha / 65535.0);
    tint.green = green * 257 * (tint.alpha / 65535.0);
    tint.blue = blue * 257 * (tint.alpha / 65535.0);
    fill_tint( w, tint, 0, 0, width, height );
}

static void unredirect(void)
{
    struct window *w;
    unsigned int i;
    free_mica();
    for (w = windows; w; w = w->next) free_surface( w );
    for (i = 0; i < RETAINED_MAX; i++) if (retained[i].id) free_retained( &retained[i] );
    free_output();
    if (redirected_desktop) pXCompositeUnredirectSubwindows( dpy, desktop, CompositeRedirectManual );
    if (redirected_root) pXCompositeUnredirectSubwindows( dpy, root, CompositeRedirectManual );
    redirected_root = redirected_desktop = FALSE;
}

static DWORD redirect(void)
{
    /* Synchronize each level separately: never undo another client's redirect
     * after BadAccess. x11wm's handler records errors on this Display. */
    *x_error = 0;
    pXCompositeRedirectSubwindows( dpy, root, CompositeRedirectManual );
    if (!sync_ok()) return *x_error == BadAccess ? ERROR_ALREADY_EXISTS : ERROR_GEN_FAILURE;
    redirected_root = TRUE;
    *x_error = 0;
    pXCompositeRedirectSubwindows( dpy, desktop, CompositeRedirectManual );
    if (!sync_ok()) return *x_error == BadAccess ? ERROR_ALREADY_EXISTS : ERROR_GEN_FAILURE;
    redirected_desktop = TRUE;
    if (!create_output()) return ERROR_GEN_FAILURE;
    full_repaint = dirty = TRUE;
    return ERROR_SUCCESS;
}

static BOOL is_fullscreen( struct window *w )
{
    XserverRegion shape;
    XRectangle *rects;
    int count;
    BOOL full = FALSE;
    /* Conservative: no ARGB, opacity, border, shape holes or windows above it.
     * An opaque Wine host containing a foreign ARGB child remains a D2 limit. */
    if (!w || w->id == desktop || w->attr.depth == 32 || w->opacity != 0xffffffff ||
        w->attr.border_width || w->x != 0 || w->y != 0 ||
        w->attr.width != width || w->attr.height != height) return FALSE;
    shape = pXFixesCreateRegionFromWindow( dpy, w->id, WindowRegionBounding );
    rects = pXFixesFetchRegion( dpy, shape, &count );
    if (rects && count == 1 && !rects[0].x && !rects[0].y &&
        rects[0].width == width && rects[0].height == height) full = TRUE;
    if (rects) pXFree( rects );
    pXFixesDestroyRegion( dpy, shape );
    return full;
}

static struct window *top_window( Window parent )
{
    Window dummy, *children = NULL;
    unsigned int count;
    struct window *w = NULL;
    if (!pXQueryTree( dpy, parent, &dummy, &dummy, &children, &count )) return NULL;
    while (count && !(w = find_window( children[--count] ))) ;
    if (children) pXFree( children );
    return w;
}

static BOOL bypass_fullscreen(void)
{
    struct window *top = top_window( root );
    if (top && top->id == desktop) top = top_window( desktop );
    return is_fullscreen( top );
}

static BOOL name_surface( struct window *w )
{
    XRenderPictFormat *format;
    XRenderPictureAttributes attr = { 0 };
    if (w->picture) return TRUE;
    if (!(format = pXRenderFindVisualFormat( dpy, w->attr.visual ))) return FALSE;
    *x_error = 0;
    w->pixmap = pXCompositeNameWindowPixmap( dpy, w->id );
    if (!sync_ok()) { w->pixmap = 0; return FALSE; }
    /* The desktop's separately redirected children are painted below. Ordinary
     * hosts retain their nonredirected inferiors in the named window pixmap. */
    attr.subwindow_mode = IncludeInferiors;
    w->picture = pXRenderCreatePicture( dpy, w->pixmap, format, CPSubwindowMode, &attr );
    if (!sync_ok()) { free_surface( w ); return FALSE; }
    return TRUE;
}

/* Shadows. Each kind is one picture of its corners and one of each side (one pixel wide, repeated), drawn once and used for
 * windows of any size. The numbers were measured on Windows (docs/VISUAL_AUDIT_2026-12-22.md): the alpha beside the middle of
 * each side, from the edge outwards. Where only the first one and the last above 2 are known the fall is
 * cubic, with the length that fits both. The corners of these are not measured: the sides are blended by the angle.
 * Windows 11's shadow is not the same along a side: it is made of three blurred boxes, moved down. These were fitted to the
 * sides, the edges and a diagonal of one window of 386x233; they are within 3 steps of 255 there, 1 on average.
 * Between the measured places the fall is taken to be the same as at the middle of the side.
 * On Windows 10 neither shadow grows with the DPI. */
#define MAX_REACH FRAME_REACH
enum shadow_kind
{
    SHADOW_SQUARE, SHADOW_SQUARE_INACTIVE,   /* Windows 10 */
    SHADOW_AERO, SHADOW_AERO_INACTIVE,       /* not measured: Windows 10's around round corners */
    SHADOW_ROUND, SHADOW_ROUND_INACTIVE,     /* Windows 11 */
    SHADOW_DARK, SHADOW_DARK_INACTIVE,       /* with DWMWA_USE_IMMERSIVE_DARK_MODE */
    SHADOW_SMALL,                            /* Windows 11's small corners */
    SHADOW_CLASS,                            /* menus, tooltips and lists (CS_DROPSHADOW), Windows 10: right and below only */
    SHADOW_KINDS
};
enum { LEFT, TOP, RIGHT, BOTTOM };
/* The same numbers are in wexcomp's wex-shadow.c; scripts/wexbuild-root/dwm-frame-check.py checks both. */
static const struct shadow_shape
{
    int radius;            /* of the frame's corners; how far the corner pictures reach into the frame */
    BYTE reach[4], first[4];   /* the length, and the alpha beside the edge */
    const BYTE *side[4];       /* in full, reach numbers */
    struct { double alpha, blur_x, blur_y, down, grow_x, grow_y; } box[3];   /* or three boxes about the size of the frame */
} shadow_shapes[SHADOW_KINDS] =
{
#define SQUARE_SIDES \
    { (const BYTE[]){ 42, 34, 28, 23, 19, 16, 15, 13, 11, 9, 7, 5, 4, 3, 2, 1, 1 }, \
      (const BYTE[]){ 39, 32, 26, 20, 16, 14, 13, 11, 9, 7, 5, 4, 3, 2, 1, 1 }, \
      (const BYTE[]){ 56, 48, 42, 36, 31, 28, 25, 22, 20, 17, 15, 13, 11, 9, 7, 5, 4, 3, 2, 1, 1 }, \
      (const BYTE[]){ 60, 52, 46, 40, 36, 32, 28, 25, 22, 20, 17, 15, 13, 11, 9, 7, 5, 4, 3, 2, 1, 1 } }
    { 0, { 17, 16, 21, 22 }, { 42, 39, 56, 60 }, SQUARE_SIDES },
    { 0, { 18, 19, 17, 16 }, { 30, 28, 50, 54 } },
    { 6, { 17, 16, 21, 22 }, { 42, 39, 56, 60 }, SQUARE_SIDES },
    { 6, { 18, 19, 17, 16 }, { 30, 28, 50, 54 } },
    { 8, { 48, 40, 48, MAX_REACH }, .box = {{ 0.212, 13.2, 13.8, 8.0, 3.1, 4.4 },
        { 0.089, 15.1, 15.0, 81.4, 10.5, -33.5 }, { 0.081, 59.2, 16.0, 17.7, -64.4, 12.2 }} },
    { 8, { 48, 40, 48, MAX_REACH }, .box = {{ 0.155, 7.2, 8.6, 3.6, -0.5, -0.3 },
        { 0.049, 11.2, 14.0, 85.8, 12.5, -33.6 }, { 0.085, 27.4, 12.0, 20.1, -9.4, 10.5 }} },
    { 8, { 48, 40, 48, MAX_REACH }, .box = {{ 0.473, 12.8, 14.4, 7.1, 3.8, 4.3 },
        { 0.195, 16.2, 15.0, 80.6, 9.3, -32.7 }, { 0.201, 53.9, 14.2, 15.0, -64.7, 10.3 }} },
    { 8, { 48, 40, 48, MAX_REACH }, .box = {{ 0.368, 6.7, 8.0, 3.0, -0.2, -0.1 },
        { 0.101, 11.0, 14.6, 84.3, 12.4, -33.2 }, { 0.179, 28.0, 12.3, 20.2, -12.3, 9.6 }} },
    { 4, { 16, 1, 16, 26 }, { 8, 2, 8, 26 } },
    { 5, { 0, 0, 5, 5 }, { 0, 0, 113, 113 },
      { NULL, NULL, (const BYTE[]){ 113, 84, 43, 14, 3 }, (const BYTE[]){ 113, 84, 43, 14, 3 } } },
#undef SQUARE_SIDES
};

/* alpha masks made here, in the X server */
struct mask { Pixmap pixmap; Picture picture; };
static struct shadow { BOOL made; struct mask corner[4], side[4]; } shadows[SHADOW_KINDS];

static void free_mask( struct mask *m )
{
    if (m->picture) pXRenderFreePicture( dpy, m->picture );
    if (m->pixmap) pXFreePixmap( dpy, m->pixmap );
    memset( m, 0, sizeof(*m) );
}

/* bytes: cx * cy alpha values. An empty mask is no error: nothing is drawn with it. */
static BOOL make_mask( struct mask *m, const BYTE *bytes, int cx, int cy, int repeat )
{
    XRenderPictFormat *format = pXRenderFindStandardFormat( dpy, PictStandardA8 );
    XRenderPictureAttributes attr = { .repeat = repeat };
    XImage *image;
    GC gc;
    int y;

    if (cx <= 0 || cy <= 0) return TRUE;
    if (!format || !(image = pXCreateImage( dpy, NULL, 8, ZPixmap, 0, NULL, cx, cy, 8, 0 ))) return FALSE;
    if (!(image->data = malloc( image->bytes_per_line * cy ))) { XDestroyImage( image ); return FALSE; }
    for (y = 0; y < cy; y++) memcpy( image->data + y * image->bytes_per_line, bytes + y * cx, cx );
    *x_error = 0;
    m->pixmap = pXCreatePixmap( dpy, root, cx, cy, 8 );
    gc = pXCreateGC( dpy, m->pixmap, 0, NULL );
    pXPutImage( dpy, m->pixmap, gc, image, 0, 0, 0, 0, cx, cy );
    pXFreeGC( dpy, gc );
    XDestroyImage( image );
    m->picture = pXRenderCreatePicture( dpy, m->pixmap, format, CPRepeat, &attr );
    if (sync_ok()) return TRUE;
    free_mask( m );
    return FALSE;
}

/* the alpha at distance d (0: beside the edge) of a side */
static double side_alpha( const struct shadow_shape *shape, int side, double d )
{
    int reach = shape->reach[side], i = d;
    double a, b;

    if (d < 0) return shape->first[side] * max( 1 + d, 0 );   /* under the smooth edge of the corner */
    if (d >= reach) return 0;
    if (!shape->side[side]) return shape->first[side] * (1 - d / reach) * (1 - d / reach) * (1 - d / reach);
    a = shape->side[side][i];
    b = i + 1 < reach ? shape->side[side][i + 1] : 0;
    return a + (b - a) * (d - i);
}

static struct shadow *get_shadow( enum shadow_kind kind )
{
    const struct shadow_shape *shape = &shadow_shapes[kind];
    struct shadow *shadow = &shadows[kind];
    BYTE *bytes;
    int i, x, y;

    if (shadow->made) return shadow;
    shadow->made = TRUE;   /* a failure is not tried again */
    if (!(bytes = malloc( (MAX_REACH + 16) * (MAX_REACH + 16) ))) return shadow;
    for (i = 0; i < 4; i++)
    {
        int reach = shape->reach[i];
        for (x = 0; x < reach; x++) bytes[i == LEFT || i == TOP ? reach - 1 - x : x] = side_alpha( shape, i, x ) + 0.5;
        make_mask( &shadow->side[i], bytes, i == LEFT || i == RIGHT ? reach : 1, i == LEFT || i == RIGHT ? 1 : reach, RepeatNormal );
    }
    for (i = 0; i < 4; i++)   /* left top, right top, left bottom, right bottom */
    {
        int h = i & 1 ? RIGHT : LEFT, v = i & 2 ? BOTTOM : TOP;
        int cx = shape->reach[h] + shape->radius, cy = shape->reach[v] + shape->radius;

        for (y = 0; y < cy; y++)
            for (x = 0; x < cx; x++)
            {
                /* from the middle of the corner's circle, outwards */
                double dx = (h == LEFT ? cx - 1 - x : x) + 0.5, dy = (v == TOP ? cy - 1 - y : y) + 0.5, sq = dx * dx + dy * dy, a;

                if (kind == SHADOW_CLASS)
                {
                    /* a box moved to the right and down: it begins as softly as it ends */
                    int in = shape->radius, ox = (int)dx - in, oy = (int)dy - in;
                    a = 0;
                    if (h == RIGHT && v == BOTTOM && (ox >= 0 || oy >= 0))
                        a = side_alpha( shape, RIGHT, max( ox, 0 ) ) * side_alpha( shape, BOTTOM, max( oy, 0 ) ) / 113;
                    else if (h == RIGHT && v == TOP && ox >= 0 && oy < 0)
                        a = side_alpha( shape, RIGHT, ox ) * side_alpha( shape, BOTTOM, (int)dy ) / 113;
                    else if (h == LEFT && v == BOTTOM && oy >= 0 && ox < 0)
                        a = side_alpha( shape, BOTTOM, oy ) * side_alpha( shape, RIGHT, (int)dx ) / 113;
                }
                else
                {
                    double d = sqrt( sq ) - shape->radius - 0.5;
                    a = (side_alpha( shape, h, d ) * dx * dx + side_alpha( shape, v, d ) * dy * dy) / sq;
                }
                bytes[y * cx + x] = a + 0.5;
            }
        make_mask( &shadow->corner[i], bytes, cx, cy, RepeatNone );
    }
    free( bytes );
    return shadow;
}

/* A shadow of blurred boxes. Windows has one picture for all sizes: the middles of its sides are the same beside windows of
 * 386x233 and 1000x700, and between fixed corners a side is stretched. So it is rendered for the smaller one, and the
 * sides between the corners are scaled. The pictures include the frame's border, which is translucent. */
#define BOX_W 386
#define BOX_H 233
#define BOX_IN 12   /* the corner's part of a side: from the first pixels along both windows, about */

static const struct shadow *get_box_shadow( enum shadow_kind kind )
{
    const struct shadow_shape *shape = &shadow_shapes[kind];
    struct shadow *shadow = &shadows[kind];
    double across[3][BOX_W + 2 * MAX_REACH], down[3][BOX_H + 2 * MAX_REACH];
    int i, j, x, y, left = shape->reach[LEFT], top = shape->reach[TOP], round = shape->radius - 1;
    int cx = left + BOX_W + shape->reach[RIGHT], cy = top + BOX_H + shape->reach[BOTTOM];
    BYTE *bytes;

    if (shadow->made) return shadow;
    shadow->made = TRUE;   /* a failure is not tried again */
    if (!(bytes = malloc( cx * cy ))) return shadow;
    for (i = 0; i < 3; i++)
    {
        double k = 1 / (shape->box[i].blur_x * sqrt( 2 )), grow = shape->box[i].grow_x, move = shape->box[i].down;
        for (x = 0; x < cx; x++)
            across[i][x] = (erf( (x - left + 0.5 + grow) * k ) - erf( (x - left + 0.5 - BOX_W - grow) * k )) / 2;
        k = 1 / (shape->box[i].blur_y * sqrt( 2 ));
        grow = shape->box[i].grow_y;
        for (y = 0; y < cy; y++)
            down[i][y] = (erf( (y - top + 0.5 + grow - move) * k ) - erf( (y - top + 0.5 - BOX_H - grow - move) * k )) / 2;
    }
    for (i = 0; i < 8; i++)   /* corners: left top, right top, left bottom, right bottom; then the sides */
    {
        int side = i - 4;
        int x1 = i < 4 ? (i & 1 ? left + BOX_W - BOX_IN : 0) : side == LEFT ? 0 : side == RIGHT ? left + BOX_W - 1 : left + BOX_IN;
        int x2 = i < 4 ? (i & 1 ? cx : left + BOX_IN) : side == LEFT ? left + 1 : side == RIGHT ? cx : left + BOX_W - BOX_IN;
        int y1 = i < 4 ? (i & 2 ? top + BOX_H - BOX_IN : 0) : side == TOP ? 0 : side == BOTTOM ? top + BOX_H - 1 : top + BOX_IN;
        int y2 = i < 4 ? (i & 2 ? cy : top + BOX_IN) : side == TOP ? top + 1 : side == BOTTOM ? cy : top + BOX_H - BOX_IN;
        BYTE *p = bytes;

        for (y = y1; y < y2; y++)
            for (x = x1; x < x2; x++)
            {
                /* nothing where the frame within its border covers all of a pixel: glass would show it */
                int in_x = min( x - left, left + BOX_W - 1 - x ) - 1, in_y = min( y - top, top + BOX_H - 1 - y ) - 1;
                int dx = max( round - in_x, 0 ), dy = max( round - in_y, 0 );
                double light = 1;

                for (j = 0; j < 3; j++) light *= 1 - shape->box[j].alpha * across[j][x] * down[j][y];
                *p++ = in_x >= 0 && in_y >= 0 && dx * dx + dy * dy <= round * round ? 0 : 255 * (1 - light) + 0.5;
            }
        make_mask( i < 4 ? &shadow->corner[i] : &shadow->side[side], bytes, x2 - x1, y2 - y1, i < 4 ? RepeatNone : RepeatPad );
    }
    free( bytes );
    return shadow;
}

/* around the rectangle r (root coordinates), with the clip that is set */
static void draw_shadow( const struct window *w, enum shadow_kind kind, const XRectangle *r )
{
    const struct shadow_shape *shape = &shadow_shapes[kind];
    BOOL box = shape->box[0].alpha != 0;
    const struct shadow *shadow = box ? get_box_shadow( kind ) : get_shadow( kind );
    int left = shape->reach[LEFT], top = shape->reach[TOP], right = shape->reach[RIGHT], bottom = shape->reach[BOTTOM];
    int size = box ? BOX_IN : shape->radius, in = min( size, min( r->width, r->height ) / 2 ), cut = size - in;
    int inner_w = r->width - 2 * in, inner_h = r->height - 2 * in, x2 = r->x + r->width, y2 = r->y + r->height;
    XRenderColor color = { 0, 0, 0, 0xffff };
    Picture black;
    int i;

    if (w->opacity != 0xffffffff) color.alpha = w->opacity >> 16;   /* a fading window fades its shadow too */
    black = pXRenderCreateSolidFill( dpy, &color );
#define DRAW( mask, mx, my, x, y, cx, cy ) \
    if ((mask).picture && (cx) > 0 && (cy) > 0) \
        pXRenderComposite( dpy, PictOpOver, black, (mask).picture, back_picture, 0, 0, mx, my, x, y, cx, cy )
    if (box)   /* with the border's pixel */
    {
        for (i = 0; i < 4; i++)
            if (shadow->side[i].picture && inner_w > 0 && inner_h > 0)
                set_scale( shadow->side[i].picture, i == LEFT || i == RIGHT ? 1 : (double)(BOX_W - 2 * BOX_IN) / inner_w,
                           i == LEFT || i == RIGHT ? (double)(BOX_H - 2 * BOX_IN) / inner_h : 1, "bilinear" );
        left++; top++; right++; bottom++; x2--; y2--;
        DRAW( shadow->side[RIGHT], 0, 0, x2, r->y + in, right, inner_h );
        DRAW( shadow->side[BOTTOM], 0, 0, r->x + in, y2, inner_w, bottom );
        DRAW( shadow->side[LEFT], 0, 0, r->x - left + 1, r->y + in, left, inner_h );
        DRAW( shadow->side[TOP], 0, 0, r->x + in, r->y - top + 1, inner_w, top );
        left--; top--; right--; bottom--; x2++; y2++;
    }
    else
    {
    DRAW( shadow->side[LEFT], 0, 0, r->x - left, r->y + in, left, inner_h );
    DRAW( shadow->side[TOP], 0, 0, r->x + in, r->y - top, inner_w, top );
    DRAW( shadow->side[RIGHT], 0, 0, x2, r->y + in, right, inner_h );
    DRAW( shadow->side[BOTTOM], 0, 0, r->x + in, y2, inner_w, bottom );
    }
    DRAW( shadow->corner[0], 0, 0, r->x - left, r->y - top, left + in, top + in );
    DRAW( shadow->corner[1], cut, 0, x2 - in, r->y - top, right + in, top + in );
    DRAW( shadow->corner[2], 0, cut, r->x - left, y2 - in, left + in, bottom + in );
    DRAW( shadow->corner[3], cut, cut, x2 - in, y2 - in, right + in, bottom + in );
#undef DRAW
    pXRenderFreePicture( dpy, black );
}

/* the shadow of a CS_DROPSHADOW class, outside the window */
static void paint_shadow( const struct window *w, XserverRegion parent_clip )
{
    int border = w->attr.border_width;
    XRectangle r = { w->x - border, w->y - border, w->attr.width + 2 * border, w->attr.height + 2 * border };

    if (!w->shadow) return;
    pXFixesIntersectRegion( dpy, clip, damage_region, parent_clip ? parent_clip : damage_region );
    pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, clip );
    draw_shadow( w, SHADOW_CLASS, &r );
}

/* Smooth corners: what is below a window's corners is kept before the window is painted, and laid over them again as far as
 * the round shape does not cover each pixel. This way it is the same for opaque, glass and fading windows. */
#define MAX_RADIUS 16
static struct { struct mask outside[4], ring[4], inside[4]; } corners[MAX_RADIUS + 1];
static struct mask kept;   /* four corners beside each other, in the back buffer's format */
static struct mask pixel;  /* one pixel of a frame's border, repeated */

/* how much of pixel x, y (from the corner of the frame) is within radius of the corner's middle, 0 to 1 */
static double coverage( int radius, double within, int x, int y )
{
    int i, j, count = 0;

    for (i = 0; i < 16; i++)
        for (j = 0; j < 16; j++)
        {
            double dx = radius - x - (i + 0.5) / 16, dy = radius - y - (j + 0.5) / 16;
            count += dx * dx + dy * dy <= within * within;
        }
    return count / 256.0;
}

static BOOL prepare_corners( int radius )
{
    BYTE outside[MAX_RADIUS * MAX_RADIUS], ring[MAX_RADIUS * MAX_RADIUS], inside[MAX_RADIUS * MAX_RADIUS];
    XRenderPictureAttributes attr = { .repeat = RepeatNormal };
    XRenderPictFormat *format;
    XWindowAttributes window;
    int i, x, y;

    if (!kept.picture)
    {
        if (!pXGetWindowAttributes( dpy, overlay, &window ) || !(format = pXRenderFindVisualFormat( dpy, window.visual )))
            return FALSE;
        *x_error = 0;
        kept.pixmap = pXCreatePixmap( dpy, root, 4 * MAX_RADIUS, MAX_RADIUS, window.depth );
        kept.picture = pXRenderCreatePicture( dpy, kept.pixmap, format, 0, NULL );
        if (!(format = pXRenderFindStandardFormat( dpy, PictStandardARGB32 ))) return FALSE;
        pixel.pixmap = pXCreatePixmap( dpy, root, 1, 1, 32 );
        pixel.picture = pXRenderCreatePicture( dpy, pixel.pixmap, format, CPRepeat, &attr );
        if (!sync_ok()) { free_mask( &kept ); free_mask( &pixel ); return FALSE; }
    }
    for (i = 0; i < 4 && !corners[radius].ring[i].picture; i++)
    {
        for (y = 0; y < radius; y++)
            for (x = 0; x < radius; x++)
            {
                int cx = i & 1 ? radius - 1 - x : x, cy = i & 2 ? radius - 1 - y : y;
                outside[y * radius + x] = (1 - coverage( radius, radius, cx, cy )) * 255 + 0.5;
                /* the border, and all but what is within it */
                ring[y * radius + x] = (coverage( radius, radius, cx, cy ) - coverage( radius, radius - 1, cx, cy )) * 255 + 0.5;
                inside[y * radius + x] = (1 - coverage( radius, radius - 1, cx, cy )) * 255 + 0.5;
            }
        if (!make_mask( &corners[radius].outside[i], outside, radius, radius, RepeatNone ) ||
            !make_mask( &corners[radius].ring[i], ring, radius, radius, RepeatNone ) ||
            !make_mask( &corners[radius].inside[i], inside, radius, radius, RepeatNone )) return FALSE;
    }
    return TRUE;
}

static BOOL draws_border( const struct window *w, int radius );
static Picture border_fill( const struct window *w );

/* what: the frame in root coordinates; keep before the window is painted, else round after it */
static void paint_corners( struct window *w, const XRectangle *what, int radius, BOOL ring, BOOL keep, XserverRegion parent_clip )
{
    int i, border = w->attr.border_width;

    pXFixesIntersectRegion( dpy, clip, damage_region, parent_clip ? parent_clip : damage_region );
    pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, clip );
    for (i = 0; i < 4; i++)
    {
        int x = i & 1 ? what->x + what->width - radius : what->x, y = i & 2 ? what->y + what->height - radius : what->y;

        if (keep)
        {
            pXRenderComposite( dpy, PictOpSrc, back_picture, None, kept.picture, x, y, 0, 0, i * MAX_RADIUS, 0, radius, radius );
            continue;
        }
        pXRenderComposite( dpy, PictOpOver, kept.picture, ring ? corners[radius].inside[i].picture : corners[radius].outside[i].picture,
                           back_picture, i * MAX_RADIUS, 0, 0, 0, x, y, radius, radius );
        if (ring)
        {
            /* the border follows the corner, in the colour it has beside it, over the shadow as there */
            int px = i & 2 ? what->x : what->x + radius + 1, py = i & 2 ? what->y + what->height / 2 : what->y;
            Picture fill = draws_border( w, radius ) ? border_fill( w ) : 0;
            pXRenderComposite( dpy, PictOpSrc, fill ? fill : w->picture, fill ? None : w->alpha, pixel.picture,
                               px - w->x + border, py - w->y + border, 0, 0, 0, 0, 1, 1 );
            if (fill) pXRenderFreePicture( dpy, fill );
            pXRenderComposite( dpy, PictOpOver, pixel.picture, corners[radius].ring[i].picture, back_picture,
                               0, 0, 0, 0, x, y, radius, radius );
        }
    }
}

static void free_shapes(void)
{
    int i, j;

    for (i = 0; i < SHADOW_KINDS; i++)
        for (j = 0; j < 4; j++) { free_mask( &shadows[i].corner[j] ); free_mask( &shadows[i].side[j] ); }
    for (i = 0; i <= MAX_RADIUS; i++)
        for (j = 0; j < 4; j++) { free_mask( &corners[i].outside[j] ); free_mask( &corners[i].ring[j] ); free_mask( &corners[i].inside[j] ); }
    memset( shadows, 0, sizeof(shadows) );
    free_mask( &kept );
    free_mask( &pixel );
}

static BOOL is_thumbnail_source( Window id )
{
    unsigned int i;
    for (i = 0; i < thumb_count; i++) if (thumbs[i].src == id) return TRUE;
    return FALSE;
}

/* The source of live thumbnails changed: repaint where they are shown, not the whole screen. The destination
 * rectangles are relative to the destination window (its rectangle, border included). */
static void damage_thumbnail_destinations( Window src )
{
    unsigned int i;

    for (i = 0; i < thumb_count; i++)
    {
        const struct compose_thumb *t = &thumbs[i];
        struct window *dest;
        XRectangle r;

        if (t->src != src || !(t->flags & WEX_THUMB_VISIBLE) || !(dest = find_window( t->dest_window ))) continue;
        r.x = dest->x - dest->attr.border_width + t->dest[0];
        r.y = dest->y - dest->attr.border_width + t->dest[1];
        r.width = max( t->dest[2] - t->dest[0], 0 );
        r.height = max( t->dest[3] - t->dest[1], 0 );
        pXFixesSetRegion( dpy, scratch, &r, 1 );
        pXFixesUnionRegion( dpy, damage_region, damage_region, scratch );
    }
}

/* value * num / den, to the nearest; none is negative */
static int scale_coord( int value, int num, int den )
{
    return value <= 0 ? 0 : ((INT64)value * num + den / 2) / den;
}

/* Live thumbnails (P8): after a destination window, scale each visible source into it, inside the clip that
 * window was painted with. Sources are top-level windows tracked here; minimized ones have no pixels yet. */
static void paint_thumbnails( struct window *dest )
{
    unsigned int i;

    for (i = 0; i < thumb_count; i++)
    {
        const struct compose_thumb *t = &thumbs[i];
        struct window *src;
        struct retained *r;
        XTransform transform = {{{ 0 }}};
        XRenderColor color = { 0, 0, 0, 0 };
        Picture mask = 0, picture;
        XRectangle opaque[5];
        unsigned int j, opaque_count, part_count = 0;
        int sx, sy, sw, sh, depth, op, dw = t->dest[2] - t->dest[0], dh = t->dest[3] - t->dest[1];

        if (t->dest_window != dest->id || !(t->flags & WEX_THUMB_VISIBLE) || dw <= 0 || dh <= 0) continue;
        if ((src = find_window( t->src )) && !(is_offscreen( src ) && find_retained( t->src )))
        {
            if (src == dest || !name_surface( src )) continue;
            picture = src->picture;
            sw = src->attr.width + 2 * src->attr.border_width;
            sh = src->attr.height + 2 * src->attr.border_width;
            depth = src->attr.depth;
            opaque_count = opaque_parts( src, opaque );
        }
        else if ((r = find_retained( t->src )))   /* minimized: its last picture */
        {
            picture = r->picture;
            sw = r->width;
            sh = r->height;
            depth = r->depth;
            opaque_count = r->opaque_count;
            memcpy( opaque, r->opaque, sizeof(opaque) );
        }
        else continue;
        sx = sy = 0;
        if (t->flags & WEX_THUMB_HAS_SOURCE)
        {
            sx = max( t->source[0], 0 );
            sy = max( t->source[1], 0 );
            sw = min( t->source[2], sw ) - sx;
            sh = min( t->source[3], sh ) - sy;
        }
        if (sw <= 0 || sh <= 0) continue;
        transform.matrix[0][0] = XDoubleToFixed( (double)sw / dw );
        transform.matrix[0][2] = XDoubleToFixed( sx );
        transform.matrix[1][1] = XDoubleToFixed( (double)sh / dh );
        transform.matrix[1][2] = XDoubleToFixed( sy );
        transform.matrix[2][2] = XDoubleToFixed( 1 );
        if (t->opacity < 255)
        {
            color.alpha = t->opacity * 257;
            mask = pXRenderCreateSolidFill( dpy, &color );
        }
        pXRenderSetPictureTransform( dpy, picture, &transform );
        pXRenderSetPictureFilter( dpy, picture, "bilinear", NULL, 0 );
        /* where the opaque parts land, inside the thumbnail */
        for (j = 0; j < opaque_count; j++)
        {
            int left = scale_coord( max( opaque[j].x - sx, 0 ), dw, sw );
            int top = scale_coord( max( opaque[j].y - sy, 0 ), dh, sh );
            int right = scale_coord( min( opaque[j].x + opaque[j].width - sx, sw ), dw, sw );
            int bottom = scale_coord( min( opaque[j].y + opaque[j].height - sy, sh ), dh, sh );

            if (right <= left || bottom <= top) continue;
            opaque[part_count].x = dest->x + t->dest[0] + left;
            opaque[part_count].y = dest->y + t->dest[1] + top;
            opaque[part_count].width = right - left;
            opaque[part_count].height = bottom - top;
            part_count++;
        }
        if (part_count)
        {
            XserverRegion parts = pXFixesCreateRegion( dpy, opaque, part_count );

            pXFixesIntersectRegion( dpy, scratch, clip, parts );
            pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, scratch );
            /* the picture's alpha means nothing here: take the opacity's share of what is below away, then add the
             * picture's share */
            if (mask) pXRenderFillRectangle( dpy, PictOpOver, back_picture, &color, dest->x + t->dest[0],
                                             dest->y + t->dest[1], dw, dh );
            pXRenderComposite( dpy, mask ? PictOpAdd : PictOpSrc, picture, mask, back_picture, 0, 0, 0, 0,
                               dest->x + t->dest[0], dest->y + t->dest[1], dw, dh );
            pXFixesSubtractRegion( dpy, scratch, clip, parts );
            pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, scratch );
            pXFixesDestroyRegion( dpy, parts );
        }
        op = mask || depth == 32 ? PictOpOver : PictOpSrc;
        pXRenderComposite( dpy, op, picture, mask, back_picture, 0, 0, 0, 0,
                           dest->x + t->dest[0], dest->y + t->dest[1], dw, dh );
        if (part_count) pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, clip );
        memset( &transform, 0, sizeof(transform) );
        transform.matrix[0][0] = transform.matrix[1][1] = transform.matrix[2][2] = XDoubleToFixed( 1 );
        pXRenderSetPictureTransform( dpy, picture, &transform );
        pXRenderSetPictureFilter( dpy, picture, "nearest", NULL, 0 );
        if (mask) pXRenderFreePicture( dpy, mask );
    }
}

/* Glass frames (P10b) have invisible resize bands left, right and below, like Windows 10 and 11: the visible frame
 * is the client, the caption and a one-pixel border; an Aero frame (P13) is visible to the window's edges. Not for a
 * maximized window (its frame is off screen).
 * ponytail: the band is the client's left offset less the border, taken for the right and bottom too (a left
 * scroll bar or uneven frame metrics would skew it); publish the insets if that matters. */
/* a window that draws its own frame: its client area is all of it (Chromium, Electron) */
static BOOL own_frame( const struct window *w )
{
    return !w->client[0] && !w->client[1] && w->client[2] == w->attr.width && w->client[3] == w->attr.height;
}

/* its border is the outermost pixel of the window; the program's picture begins within it, as on Windows 11 */
static BOOL draws_border( const struct window *w, int radius )
{
    return own_frame( w ) && !w->aero_frame && radius > 4;
}

/* #757575 at 40 %, as uxtheme draws it into other frames, or as DWMWA_BORDER_COLOR has it */
static Picture border_fill( const struct window *w )
{
    BOOL chosen = !!(w->border & 16);
    double opacity = (chosen ? 1 : w->border & 8 ? 0 : 0.4) * (w->opacity >> 16);
    unsigned int rgb = chosen ? w->border >> 8 : 0x757575;
    XRenderColor color = { opacity * (rgb & 0xff) / 255, opacity * (rgb >> 8 & 0xff) / 255,
                           opacity * (rgb >> 16 & 0xff) / 255, opacity };
    return pXRenderCreateSolidFill( dpy, &color );
}

static void paint_border( const struct window *w, const XRectangle *f, int radius, XserverRegion parent_clip )
{
    Picture fill = border_fill( w );

    pXFixesIntersectRegion( dpy, clip, damage_region, parent_clip ? parent_clip : damage_region );
    pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, clip );
#define DRAW( x, y, cx, cy ) pXRenderComposite( dpy, PictOpOver, fill, None, back_picture, 0, 0, 0, 0, x, y, cx, cy )
    DRAW( f->x + radius, f->y, f->width - 2 * radius, 1 );
    DRAW( f->x + radius, f->y + f->height - 1, f->width - 2 * radius, 1 );
    DRAW( f->x, f->y + radius, 1, f->height - 2 * radius );
    DRAW( f->x + f->width - 1, f->y + radius, 1, f->height - 2 * radius );
#undef DRAW
    pXRenderFreePicture( dpy, fill );
}

static BOOL frame_bounds( const struct window *w, XRectangle *r )
{
    int inset = w->aero_frame || own_frame( w ) ? 0 : w->client[0] - 1;
    int win_w = w->attr.width + 2 * w->attr.border_width, win_h = w->attr.height + 2 * w->attr.border_width;

    if (w->full_frame && w->glass && w->attr.depth == 32)
    {
        /* its frame is outside of its monitor, where there may be another; a scroll bar is on one side only */
        inset = max( 0, min( w->client[0], win_w - w->client[0] - w->client[2] ));
        r->x = inset;
        r->y = min( inset, max( 0, w->client[1] ));
        r->width = max( 1, win_w - 2 * inset );
        r->height = max( 1, win_h - r->y - inset );
        return TRUE;
    }
    if (!w->glass || !w->frame_glass || w->attr.depth != 32 || (inset <= 0 && !w->aero_frame && !own_frame( w )) ||
        win_w <= 2 * inset || win_h <= inset) return FALSE;
    r->x = inset;
    r->y = 0;
    r->width = win_w - 2 * inset;
    r->height = win_h - inset;
    return w->x + inset > 0 || w->x + inset + r->width < width;
}

/* The shadow around the visible frame, outside of it only: glass would show it. frame: root coordinates */
static void paint_frame_shadow( const struct window *w, const XRectangle *frame, int radius, XserverRegion parent_clip )
{
    BOOL active = w->id == active_window;
    enum shadow_kind kind = w->aero_frame ? (active ? SHADOW_AERO : SHADOW_AERO_INACTIVE) :
                            !radius ? (active ? SHADOW_SQUARE : SHADOW_SQUARE_INACTIVE) :
                            radius <= 4 ? SHADOW_SMALL :
                            w->dark_frame ? (active ? SHADOW_DARK : SHADOW_DARK_INACTIVE) : active ? SHADOW_ROUND : SHADOW_ROUND_INACTIVE;
    int in = shadow_shapes[kind].radius;
    int rim = shadow_shapes[kind].box[0].alpha != 0;   /* a translucent border: the shadow is below it */
    /* all but the squares of the corners */
    XRectangle r[2] = {{ frame->x + in, frame->y + rim, max( frame->width - 2 * in, 0 ), max( frame->height - 2 * rim, 0 ) },
                       { frame->x + rim, frame->y + in, max( frame->width - 2 * rim, 0 ), max( frame->height - 2 * in, 0 ) }};
    XserverRegion hole = pXFixesCreateRegion( dpy, r, 2 );

    pXFixesIntersectRegion( dpy, clip, damage_region, parent_clip ? parent_clip : damage_region );
    pXFixesSubtractRegion( dpy, clip, clip, hole );
    pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, clip );
    draw_shadow( w, kind, frame );
    pXFixesDestroyRegion( dpy, hole );
}

/* the back buffer's clip for one paint: the damage inside area, inside the parent's clip, minus hole (when given) */
static void set_paint_clip( XserverRegion area, XserverRegion parent_clip, XserverRegion hole )
{
    pXFixesIntersectRegion( dpy, clip, damage_region, area );
    if (parent_clip) pXFixesIntersectRegion( dpy, clip, clip, parent_clip );
    if (hole) pXFixesSubtractRegion( dpy, clip, clip, hole );
    pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, clip );
}

/* the window's picture, border included, over or onto the back buffer at the window's place */
static void composite_window( struct window *w, int op )
{
    int border = w->attr.border_width;

    pXRenderComposite( dpy, op, w->picture, w->alpha, back_picture, 0, 0, 0, 0,
                       w->x - border, w->y - border,
                       w->attr.width + 2 * border, w->attr.height + 2 * border );
}

static void paint_window( struct window *w, XserverRegion parent_clip )
{
    XserverRegion shape;
    XRectangle frame, round = { 0 };
    BOOL has_frame;
    unsigned int radius;
    int border;
    if (!w || !name_surface( w )) return;
    paint_shadow( w, parent_clip );
    shape = pXFixesCreateRegionFromWindow( dpy, w->id, WindowRegionBounding );
    border = w->attr.border_width;
    radius = w->corner == WEX_CORNER_SQUARE ? 0 : w->corner;
    if ((has_frame = frame_bounds( w, &frame )))
    {
        /* the visible frame is round unless the window asked for square corners, as on Windows 11 */
        XserverRegion visible;
        /* ponytail: Aero corners are 6 px all round; Windows 7 rounds the bottom less, unmeasured */
        if (w->corner != WEX_CORNER_SQUARE && !radius) radius = w->aero_frame ? 6 : 8;
        if (w->full_frame) radius = 0;
        round = frame;
        if (draws_border( w, radius ) && frame.width > 2 && frame.height > 2)
        {
            frame.x++; frame.y++;
            frame.width -= 2; frame.height -= 2;
        }
        visible = pXFixesCreateRegion( dpy, &frame, 1 );
        pXFixesIntersectRegion( dpy, shape, shape, visible );
        pXFixesDestroyRegion( dpy, visible );
        round.x += w->x;
        round.y += w->y;
        if (!w->full_frame) paint_frame_shadow( w, &round, radius, parent_clip );
    }
    else if (radius)
    {
        int count = 0;
        XRectangle *rects = pXFixesFetchRegion( dpy, shape, &count );

        round.width = w->attr.width + 2 * border;
        round.height = w->attr.height + 2 * border;
        round.x = w->x - border;
        round.y = w->y - border;
        if (!rects || count != 1 || rects[0].width != round.width || rects[0].height != round.height) radius = 0;
        if (rects) pXFree( rects );
    }
    if (radius > MAX_RADIUS) radius = MAX_RADIUS;
    if (round.width < 2 * radius || round.height < 2 * radius || (radius && !prepare_corners( radius ))) radius = 0;
    if (radius) paint_corners( w, &round, radius, FALSE, TRUE, parent_clip );
    if (w->glass && w->attr.depth == 32)
    {
        XserverRegion glass;
        XRectangle glass_rect, inner_rect;
        BOOL full_glass = (w->margin[0] == -1 || w->margin[1] == -1 ||
                           w->margin[2] == -1 || w->margin[3] == -1);

        if (has_frame) glass_rect = frame;
        else if (w->frame_glass)
        {
            /* the frame is glass too (P10b): the glass region starts as the whole window */
            glass_rect.x = 0;
            glass_rect.y = 0;
            glass_rect.width = w->attr.width + 2 * border;
            glass_rect.height = w->attr.height + 2 * border;
        }
        else
        {
            glass_rect.x = w->client[0];
            glass_rect.y = w->client[1];
            glass_rect.width = w->client[2];
            glass_rect.height = w->client[3];
        }
        glass = pXFixesCreateRegion( dpy, &glass_rect, 1 );
        if (!full_glass)
        {
            /* XRectangle sizes are unsigned: clamp before storing */
            int inner_w = w->client[2] - w->margin[0] - w->margin[1];
            int inner_h = w->client[3] - w->margin[2] - w->margin[3];
            inner_rect.x = w->client[0] + w->margin[0];
            inner_rect.y = w->client[1] + w->margin[2];
            inner_rect.width = max( inner_w, 0 );
            inner_rect.height = max( inner_h, 0 );
            {
                XserverRegion inner = pXFixesCreateRegion( dpy, &inner_rect, 1 );
                pXFixesSubtractRegion( dpy, glass, glass, inner );
                pXFixesDestroyRegion( dpy, inner );
            }
        }
        /* clip the glass region to the window shape, then move both to root coordinates */
        pXFixesIntersectRegion( dpy, glass, glass, shape );
        pXFixesTranslateRegion( dpy, shape, w->x, w->y );
        pXFixesTranslateRegion( dpy, glass, w->x, w->y );
        /* The opaque part (shape minus glass) keeps its colors: the back buffer has no alpha. When the window as a whole is
         * translucent, its opacity's share of what is below is taken away first, then the window's share is added; the
         * picture's own alpha means nothing here (GDI leaves it 0), as in paint_thumbnails (BINT-108). */
        set_paint_clip( shape, parent_clip, glass );
        if (w->alpha)
        {
            XRenderColor share = { 0, 0, 0, w->opacity >> 16 };
            pXRenderFillRectangle( dpy, PictOpOver, back_picture, &share, w->x - border, w->y - border,
                                   w->attr.width + 2 * border, w->attr.height + 2 * border );
        }
        composite_window( w, w->alpha ? PictOpAdd : PictOpSrc );
        /* the glass part blends with what is below, so the desktop shows through */
        set_paint_clip( glass, parent_clip, 0 );
        if (w->backdrop & WEX_BACKDROP_MICA) paint_mica( w );
        else if (w->backdrop & (WEX_BACKDROP_BLUR | WEX_BACKDROP_ACRYLIC | WEX_BACKDROP_GRADIENT)) paint_accent( w );
        composite_window( w, PictOpOver );
        pXFixesDestroyRegion( dpy, glass );
        /* thumbnails go over the whole window, not only its glass */
        set_paint_clip( shape, parent_clip, 0 );
    }
    else
    {
        pXFixesTranslateRegion( dpy, shape, w->x, w->y );
        set_paint_clip( shape, parent_clip, 0 );
        /* A uniform alpha mask also requires Over for an otherwise opaque visual. */
        composite_window( w, w->attr.depth == 32 || w->alpha ? PictOpOver : PictOpSrc );
    }
    pXFixesDestroyRegion( dpy, shape );
    /* an Aero frame has its corners drawn in the style */
    if (radius) paint_corners( w, &round, radius, has_frame && !w->aero_frame && (!own_frame( w ) || draws_border( w, radius )), FALSE, parent_clip );
    if (radius && has_frame && draws_border( w, radius )) paint_border( w, &round, radius, parent_clip );
    paint_thumbnails( w );
}

/* Peek (P11c): while set, only the desktop, the peeked window and the shell's own windows are drawn */
#define PEEK_KEEP_MAX 8
static Window peek_target, peek_keep[PEEK_KEEP_MAX];
static unsigned int peek_keep_count;

static BOOL peek_hides( Window id )
{
    unsigned int i;
    if (!peek_target || id == peek_target) return FALSE;
    for (i = 0; i < peek_keep_count; i++) if (peek_keep[i] == id) return FALSE;
    return TRUE;
}

static void paint_children( Window parent, BOOL skip_desktop, XserverRegion parent_clip )
{
    Window dummy, *children = NULL;
    unsigned int i, count, first = 0;
    if (!pXQueryTree( dpy, parent, &dummy, &dummy, &children, &count )) return;
    /* Root siblings below an opaque virtual desktop must stay below it. */
    if (skip_desktop && find_window( desktop ))
        for (i = 0; i < count; i++) if (children[i] == desktop) { first = i + 1; break; }
    for (i = first; i < count; i++)
        if ((!skip_desktop || children[i] != desktop) && !peek_hides( children[i] ))
            paint_window( find_window( children[i] ), parent_clip );
    if (children) pXFree( children );
}

DWORD compose_peek( unsigned long target, const UINT64 *keep, unsigned int count )
{
    unsigned int i;
    if (!enabled) return target ? ERROR_NOT_SUPPORTED : ERROR_SUCCESS;
    if (count > PEEK_KEEP_MAX) return ERROR_INVALID_PARAMETER;
    peek_target = target;
    for (i = 0; i < count; i++) peek_keep[i] = keep[i];
    peek_keep_count = count;
    full_repaint = dirty = TRUE;
    return ERROR_SUCCESS;
}

BOOL compose_enabled(void)
{
    return enabled;
}

/* a window the effects calls may change: not the root, the desktop or the composer's own windows */
static BOOL effect_target( unsigned long id )
{
    return id && id != root && id != desktop && id != overlay && id != owner;
}

/* a 32-bit property of an effect (kept on the X window so that it survives unmapping); FALSE when the window is gone.
 * The caller marks what to repaint and checks sync_ok(). */
static BOOL set_cardinals( unsigned long id, Atom atom, const unsigned long *value, int count )
{
    XWindowAttributes attr;

    *x_error = 0;
    if (!pXGetWindowAttributes( dpy, id, &attr )) return FALSE;
    pXChangeProperty( dpy, id, atom, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)value, count );
    return TRUE;
}

DWORD compose_shadow( unsigned long id, BOOL shadow )
{
    unsigned long value = !!shadow;
    if (!enabled) return ERROR_NOT_SUPPORTED;
    if (!effect_target( id )) return ERROR_INVALID_PARAMETER;
    if (!set_cardinals( id, shadow_atom, &value, 1 )) return ERROR_INVALID_WINDOW_HANDLE;
    tree_dirty = full_repaint = dirty = TRUE;
    return sync_ok() ? ERROR_SUCCESS : ERROR_INVALID_WINDOW_HANDLE;
}

/* kept as a property on the X window, like the shadow, so it survives unmapping (minimize) */
DWORD compose_backdrop( unsigned long id, unsigned int backdrop, unsigned int tint, const INT *region,
                        unsigned int blend )
{
    unsigned long value[7] = { backdrop, tint, region[0], region[1], region[2], region[3], blend };
    if (!enabled) return ERROR_NOT_SUPPORTED;
    if (backdrop & ~(WEX_BACKDROP_MICA | WEX_BACKDROP_BLUR | WEX_BACKDROP_ACRYLIC | WEX_BACKDROP_GRADIENT |
                     WEX_BACKDROP_DARK | WEX_BACKDROP_TINT | WEX_BACKDROP_REGION | WEX_BACKDROP_BLEND))
        return ERROR_INVALID_PARAMETER;
    if (!effect_target( id )) return ERROR_INVALID_PARAMETER;
    if (!set_cardinals( id, backdrop_atom, value, 7 )) return ERROR_INVALID_WINDOW_HANDLE;
    full_repaint = dirty = TRUE;
    return sync_ok() ? ERROR_SUCCESS : ERROR_INVALID_WINDOW_HANDLE;
}

DWORD compose_corner( unsigned long id, unsigned int radius )
{
    struct window *w;

    if (!enabled) return ERROR_NOT_SUPPORTED;
    if (radius > 16 && radius != WEX_CORNER_SQUARE) return ERROR_INVALID_PARAMETER;
    if (!effect_target( id )) return ERROR_INVALID_PARAMETER;
    if (!(w = find_window( id )))
    {
        if (tree_dirty) scan_windows();
        if (!(w = find_window( id ))) return ERROR_FILE_NOT_FOUND;
    }
    w->corner = radius;
    tree_dirty = full_repaint = dirty = TRUE;
    return ERROR_SUCCESS;
}

/* the foreground window's X window, or 0 */
void compose_active( unsigned long id )
{
    struct window *w;

    if (id == active_window) return;
    if (enabled && (w = find_window( active_window ))) damage_window( w );
    active_window = id;
    if (enabled && (w = find_window( active_window ))) damage_window( w );
}

static UINT64 now_us(void)
{
    struct timespec ts;
    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * (UINT64)1000000 + ts.tv_nsec / 1000;
}

/* one shown frame at shown_us (CLOCK_MONOTONIC): bump the counter, stamp it, and wake the waiters */
static void clock_tick( UINT64 shown_us )
{
    if (clock_page) wex_clock_tick( clock_page, wex_clock_qpc( (INT64)shown_us * 1000 ) );
}

static BOOL load_present(void)
{
    static BOOL tried, loaded;
    void *lib;
    if (tried) return loaded;
    tried = TRUE;
    if (!(lib = dlopen( SONAME_LIBX11, RTLD_NOW )) ||
        !(pXESetWireToEventCookie = dlsym( lib, "XESetWireToEventCookie" ))) return FALSE;
    if (!(lib = dlopen( "libX11-xcb.so.1", RTLD_NOW )) ||
        !(pXGetXCBConnection = dlsym( lib, "XGetXCBConnection" ))) return FALSE;
    if (!(lib = dlopen( "libxcb.so.1", RTLD_NOW )) || !(pxcb_generate_id = dlsym( lib, "xcb_generate_id" )) ||
        !(pxcb_flush = dlsym( lib, "xcb_flush" ))) return FALSE;
    if (!(lib = dlopen( "libxcb-present.so.0", RTLD_NOW )) ||
        !(pxcb_present_select_input = dlsym( lib, "xcb_present_select_input" )) ||
        !(pxcb_present_notify_msc = dlsym( lib, "xcb_present_notify_msc" ))) return FALSE;
    return loaded = TRUE;
}

/* Xlib's wire-to-cookie hook for the Present opcode: a copy of the event's first 32 bytes is the cookie's data */
static Bool present_wire( Display *display, XGenericEventCookie *cookie, void *wire )
{
    const unsigned char *bytes = wire;
    uint16_t evtype;
    memcpy( &evtype, bytes + 8, sizeof(evtype) );
    cookie->type = GenericEvent;
    cookie->serial = 0;
    cookie->send_event = (bytes[0] & 0x80) != 0;
    cookie->display = display;
    cookie->extension = bytes[1];
    cookie->evtype = evtype;
    if ((cookie->data = malloc( 32 ))) memcpy( cookie->data, bytes, 32 );
    return True;
}

/* Composition on: select the root's CompleteNotify events, or say once why the clock keeps ticking at the paint */
static void present_start(void)
{
    static BOOL reported;
    const char *missing = NULL;
    int event, error;
    present_conn = NULL;
    present_pending = present_again = FALSE;
    if (!load_present()) missing = "libX11-xcb, libxcb or libxcb-present";
    else if (!pXQueryExtension( dpy, "Present", &present_opcode, &event, &error )) missing = "Present extension";
    else if (!(present_conn = pXGetXCBConnection( dpy ))) missing = "xcb connection";
    if (missing)
    {
        present_opcode = 0;
        if (!reported) WARN( "no %s: the frame clock ticks when a frame is composed, not when it is shown\n", missing );
        reported = TRUE;
        return;
    }
    pXESetWireToEventCookie( dpy, present_opcode, present_wire );
    present_eid = pxcb_generate_id( present_conn );
    pxcb_present_select_input( present_conn, present_eid, root, PRESENT_COMPLETE_NOTIFY_MASK );
    pxcb_flush( present_conn );
    TRACE( "X Present: the frame clock follows the vertical blank\n" );
}

static void present_stop(void)
{
    if (!present_conn) return;
    pxcb_present_select_input( present_conn, present_eid, root, 0 );
    pxcb_flush( present_conn );
    present_conn = NULL;
    present_pending = FALSE;
}

/* an event at the root's next vertical blank (target 0, divisor 1: the next MSC) */
static void present_request(void)
{
    pxcb_present_notify_msc( present_conn, root, ++present_serial, 0, 1, 0 );
    pxcb_flush( present_conn );
    present_pending = TRUE;
    present_again = FALSE;
    present_sent_us = now_us();
}

/* A paint was composed: without Present it counts now (the caller flushes X right after); with Present it counts at
 * the blank that shows it, and paints before that blank are the same frame. */
static void present_paint(void)
{
    UINT64 now = now_us();
    if (!present_conn) clock_tick( now );
    else if (!present_pending) present_request();
    else if (now - present_sent_us > PRESENT_LOST_US)
    {
        clock_tick( now );
        present_request();
    }
    else present_again = TRUE;
}

/* CompleteNotify of the outstanding request: the frame was shown at UST */
static void present_complete( XGenericEventCookie *cookie )
{
    const unsigned char *wire;
    uint32_t serial;
    UINT64 ust;
    if (!pXGetEventData( dpy, cookie )) return;
    if ((wire = cookie->data) && cookie->evtype == PRESENT_COMPLETE_NOTIFY)
    {
        memcpy( &serial, wire + 20, sizeof(serial) );
        memcpy( &ust, wire + 24, sizeof(ust) );
        if (present_conn && present_pending && serial == present_serial)
        {
            present_pending = FALSE;
            clock_tick( ust );
            /* a paint after the request may only be shown at the next blank */
            if (present_again) present_request();
        }
    }
    pXFreeEventData( dpy, cookie );
}

/* composition went off: stop claiming composed frames and wake any waiter once */
static void clock_disable(void)
{
    if (!clock_page) return;
    wex_clock_stop( clock_page );
}

DWORD compose_thumbnails( const struct compose_thumb *list, unsigned int count )
{
    if (!enabled) return count ? ERROR_NOT_SUPPORTED : ERROR_SUCCESS;
    if (count > WEX_THUMB_MAX) return ERROR_INVALID_PARAMETER;
    if (count == thumb_count && !memcmp( thumbs, list, count * sizeof(*list) )) return ERROR_SUCCESS;
    memcpy( thumbs, list, count * sizeof(*list) );
    thumb_count = count;
    full_repaint = dirty = TRUE;
    return ERROR_SUCCESS;
}

DWORD compose_clock( void *page, HANDLE event )
{
    /* readers that still map an old page must stop waiting on it */
    if (page != clock_page) clock_disable();
    clock_page = page;
    return ERROR_SUCCESS;
}

long compose_event_mask( unsigned long id, long wm_mask )
{
    struct window *w;
    long required = PropertyChangeMask | StructureNotifyMask;
    if (!enabled) return wm_mask;
    if (id == desktop)
    {
        desktop_added_mask = SubstructureNotifyMask & ~wm_mask;
        wm_mask |= SubstructureNotifyMask;
    }
    if ((w = find_window( id )))
    {
        /* The WM may adopt or release a host after we tracked it. Remember its
         * latest mask, so disabling restores the WM's current requirements. */
        w->added_mask = required & ~wm_mask;
        wm_mask |= required;
    }
    return wm_mask;
}

/* Composition ends without the shell having asked for it: the shell hears of it from the loop. */
static DWORD ended_error;

static void compose_end( DWORD err )
{
    compose_set( dpy, root, desktop, x_error, FALSE, 0 );
    ended_error = err;
}

DWORD compose_ended(void)
{
    DWORD err = ended_error;

    ended_error = ERROR_SUCCESS;
    return err;
}

/* What a large change costs on this computer, in the server and without the screen: a picture of its size painted, half of it
 * blurred, a window over it, and the copy to the output. The best of five tries, since other programs run too; one good try
 * is enough, and after half a second there is no other. */
#define MEASURE_US 500000

static UINT64 measure_frame( unsigned int w, unsigned int h, UINT64 limit )
{
    static const XRenderColor back = { 0x4000, 0x6000, 0x8000, 0xffff }, over = { 0x2000, 0x2000, 0x2000, 0x8000 };
    XRenderPictFormat *format = pXRenderFindStandardFormat( dpy, PictStandardRGB24 );
    UINT64 best = ~(UINT64)0, begin, took, first;
    Pixmap pixmap[2];
    Picture picture[2];
    int i;

    if (!format || w < 16 || h < 16) return 0;
    for (i = 0; i < 2; i++)
    {
        pixmap[i] = pXCreatePixmap( dpy, root, w, h, 24 );
        picture[i] = pXRenderCreatePicture( dpy, pixmap[i], format, 0, NULL );
    }
    pXSync( dpy, False );
    first = now_us();
    for (i = 0; i < 5 && best > limit && now_us() - first < MEASURE_US; i++)
    {
        begin = now_us();
        pXRenderFillRectangle( dpy, PictOpSrc, picture[0], &back, 0, 0, w, h );
        blur_into( picture[0], w, h / 2, 3, picture[1], 0, 0, None, NULL, NULL );
        pXRenderFillRectangle( dpy, PictOpOver, picture[1], &over, w / 4, h / 4, w / 2, h / 2 );
        pXRenderComposite( dpy, PictOpSrc, picture[1], None, picture[0], 0, 0, 0, 0, 0, 0, w, h );
        pXSync( dpy, False );
        took = now_us() - begin;
        if (took < best) best = took;
    }
    for (i = 0; i < 2; i++)
    {
        pXRenderFreePicture( dpy, picture[i] );
        pXFreePixmap( dpy, pixmap[i] );
    }
    return best;
}

DWORD compose_set( void *display, unsigned long root_window, unsigned long desktop_window,
                   int *error, BOOL enable, DWORD slow_ms )
{
    struct window *w;
    XWindowAttributes attr;
    int event, err, major, minor;
    char name[40];
    DWORD result;
    BOOL doubtful = FALSE;
    if (enable == enabled) return ERROR_SUCCESS;
    if (!enable)
    {
        unredirect();
        while ((w = windows)) { windows = w->next; free_window( w, FALSE ); }
        if (pXGetWindowAttributes( dpy, desktop, &attr ))
            pXSelectInput( dpy, desktop, attr.your_event_mask & ~desktop_added_mask );
        pXFixesDestroyRegion( dpy, damage_region );
        pXFixesDestroyRegion( dpy, scratch );
        pXFixesDestroyRegion( dpy, clip );
        if (pXGetSelectionOwner( dpy, selection ) == owner)
            pXSetSelectionOwner( dpy, selection, None, CurrentTime );
        pXDestroyWindow( dpy, owner );
        present_stop();
        free_shapes();
        pXSync( dpy, False );
        owner = damage_region = scratch = clip = 0;
        enabled = dirty = tree_dirty = full_repaint = FALSE;
        clock_disable();
        return ERROR_SUCCESS;
    }
    if (!load_libraries()) return ERROR_NOT_SUPPORTED;
    dpy = display;
    root = root_window;
    desktop = desktop_window;
    x_error = error;
    if (!desktop || !pXGetWindowAttributes( dpy, desktop, &attr )) return ERROR_NOT_SUPPORTED;
    if (!pXCompositeQueryExtension( dpy, &event, &err ) ||
        !pXFixesQueryExtension( dpy, &event, &err ) ||
        !pXRenderQueryExtension( dpy, &event, &err ) ||
        !pXDamageQueryExtension( dpy, &damage_base, &err ) ||
        !pXShapeQueryExtension( dpy, &shape_base, &err )) return ERROR_NOT_SUPPORTED;
    major = minor = 0;
    if (!pXCompositeQueryVersion( dpy, &major, &minor ) || (!major && minor < 4)) return ERROR_NOT_SUPPORTED;
    major = 5; minor = 0;
    if (!pXFixesQueryVersion( dpy, &major, &minor ) || major < 2) return ERROR_NOT_SUPPORTED;
    major = 0; minor = 11;
    if (!pXRenderQueryVersion( dpy, &major, &minor ) || (!major && minor < 10)) return ERROR_NOT_SUPPORTED;
    major = 1; minor = 1;
    if (!pXDamageQueryVersion( dpy, &major, &minor ) || major < 1) return ERROR_NOT_SUPPORTED;
    slow_us = (UINT64)slow_ms * 1000;
    if (slow_us)
    {
        XWindowAttributes screen;
        UINT64 took = pXGetWindowAttributes( dpy, root, &screen ) ? measure_frame( screen.width, screen.height, slow_us ) : 0;

        TRACE( "a large change takes %u us, %u ms are slow\n", (unsigned int)took, (unsigned int)slow_ms );
        /* A logon is the busiest moment there is. Only what is hopeless ends here, the rest is measured again (too_slow). */
        if (took > slow_us * 4) return ERROR_WEX_COMPOSITION_SLOW;
        doubtful = took > slow_us;
    }
    memset( &watch, 0, sizeof(watch) );
    watch.after = now_us() + WATCH_AFTER_US;
    doubt.slow = doubtful;
    doubt.next = doubtful ? watch.after : 0;
    snprintf( name, sizeof(name), "_NET_WM_CM_S%d", DefaultScreen( dpy ) );
    selection = pXInternAtom( dpy, name, False );
    opacity_atom = pXInternAtom( dpy, "_NET_WM_WINDOW_OPACITY", False );
    shadow_atom = pXInternAtom( dpy, "_WEX_DROPSHADOW", False );
    margins_atom = pXInternAtom( dpy, "_WEX_DWM_MARGINS", False );
    backdrop_atom = pXInternAtom( dpy, "_WEX_DWM_BACKDROP", False );
    /* Selection check/claim is atomic with respect to other X clients. */
    pXGrabServer( dpy );
    if (pXGetSelectionOwner( dpy, selection ))
    {
        pXUngrabServer( dpy );
        return ERROR_ALREADY_EXISTS;
    }
    owner = pXCreateSimpleWindow( dpy, root, -1, -1, 1, 1, 0, 0, 0 );
    pXSetSelectionOwner( dpy, selection, owner, CurrentTime );
    if (pXGetSelectionOwner( dpy, selection ) != owner)
    {
        pXDestroyWindow( dpy, owner );
        owner = 0;
        pXUngrabServer( dpy );
        return ERROR_ALREADY_EXISTS;
    }
    pXUngrabServer( dpy );
    desktop_added_mask = SubstructureNotifyMask & ~attr.your_event_mask;
    pXSelectInput( dpy, desktop, attr.your_event_mask | SubstructureNotifyMask );
    damage_region = pXFixesCreateRegion( dpy, NULL, 0 );
    scratch = pXFixesCreateRegion( dpy, NULL, 0 );
    clip = pXFixesCreateRegion( dpy, NULL, 0 );
    enabled = TRUE; /* cleanup is now valid even after partial failure */
    result = redirect();
    if (result)
    {
        compose_set( display, root, desktop, error, FALSE, 0 );
        return result;
    }
    tree_dirty = TRUE;
    present_start();
    /* ICCCM manager announcement for clients watching compositor ownership. */
    {
        XEvent message = { 0 };
        message.xclient.type = ClientMessage;
        message.xclient.window = root;
        message.xclient.message_type = pXInternAtom( dpy, "MANAGER", False );
        message.xclient.format = 32;
        message.xclient.data.l[0] = CurrentTime;
        message.xclient.data.l[1] = selection;
        message.xclient.data.l[2] = owner;
        pXSendEvent( dpy, root, False, StructureNotifyMask, &message );
    }
    return ERROR_SUCCESS;
}

/* A window that only moved (same size, border and stacking) repaints where it was and where it is, with the reach
 * of its shadows, instead of the whole screen and a new scan of the tree. */
static BOOL move_only( struct window *w, const XConfigureEvent *ev )
{
    BOOL known = w->above_known && w->above == ev->above;

    w->above = ev->above;
    w->above_known = TRUE;
    if (!known || w->id == desktop || ev->width != w->attr.width || ev->height != w->attr.height ||
        ev->border_width != w->attr.border_width)
        return FALSE;
    damage_window( w );
    w->x += ev->x - w->attr.x;
    w->y += ev->y - w->attr.y;
    w->attr.x = ev->x;
    w->attr.y = ev->y;
    damage_window( w );
    return TRUE;
}

void compose_event( void *xevent )
{
    XEvent *event = xevent;
    struct window *w;
    Window id = 0;
    BOOL full = FALSE;
    if (!enabled) return;
    if (event->type == SelectionClear && event->xselectionclear.selection == selection)
    {
        compose_end( ERROR_ALREADY_EXISTS );   /* another program composes now */
        return;
    }
    if (event->type == GenericEvent && present_opcode && event->xcookie.extension == present_opcode)
    {
        present_complete( &event->xcookie );
        return;
    }
    if (event->type == damage_base)
    {
        compose_damage_event *damage = (compose_damage_event *)event;
        if (!(w = find_window( damage->drawable )) || w->damage != damage->damage) return;
        pXDamageSubtract( dpy, w->damage, None, scratch );
        pXFixesTranslateRegion( dpy, scratch, w->x, w->y );
        pXFixesUnionRegion( dpy, damage_region, damage_region, scratch );
        if (w->id == desktop || w->id == mica_source)
        {
            mica_dirty = TRUE;
            if (mica_picture) full_repaint = TRUE;
        }
        damage_thumbnail_destinations( w->id );
        dirty = TRUE;
        return;
    }
    if (event->type == shape_base + ShapeNotify)
    {
        /* the shape only changes what the window itself covers (winex11 sets it again on every move) */
        if ((w = find_window( ((XShapeEvent *)event)->window ))) damage_window( w );
        return;
    }
    /* A window that appears, goes, restacks or resizes repaints where it was and where it is (a new window once the
     * tree is scanned again, see compose_paint); the desktop, the Mica source and thumbnail sources repaint all. */
    switch (event->type)
    {
    case CreateNotify: id = event->xcreatewindow.window; break;   /* not visible before it is mapped */
    case MapNotify: id = event->xmap.window; break;
    case ConfigureNotify:
        id = event->xconfigure.window;
        if (!(w = find_window( id ))) break;
        if (move_only( w, &event->xconfigure )) return;
        damage_window( w );
        damage_rect( w, w->x + event->xconfigure.x - w->attr.x, w->y + event->xconfigure.y - w->attr.y,
                     event->xconfigure.width, event->xconfigure.height, event->xconfigure.border_width );
        full = id == desktop || id == mica_source || is_thumbnail_source( id );
        if (event->xconfigure.width != w->attr.width || event->xconfigure.height != w->attr.height)
        {
            retain_surface( w );  /* the size before a minimize; see retain_surface */
            free_surface( w );
            if (id == desktop || id == mica_source) mica_dirty = TRUE;
        }
        break;
    case ReparentNotify:
        id = event->xreparent.window;
        remove_window( id, FALSE );
        full = TRUE;
        break;
    case UnmapNotify:
    case DestroyNotify:
        id = event->type == UnmapNotify ? event->xunmap.window : event->xdestroywindow.window;
        if ((w = find_window( id )))
        {
            damage_window( w );
            full = id == desktop || id == mica_source || is_thumbnail_source( id );
        }
        remove_window( id, event->type == DestroyNotify );
        if (event->type == DestroyNotify && id == desktop) { compose_set( dpy, root, desktop, x_error, FALSE, 0 ); return; }
        break;
    case PropertyNotify:
        if (event->xproperty.atom == shadow_atom && (w = find_window( event->xproperty.window )))
        {
            w->shadow = !!get_cardinal( w->id, shadow_atom, 0 );
            full_repaint = dirty = TRUE;
        }
        if (event->xproperty.atom == opacity_atom && (w = find_window( event->xproperty.window )))
        {
            update_opacity( w );
            full_repaint = dirty = TRUE;
        }
        if (event->xproperty.atom == margins_atom && (w = find_window( event->xproperty.window )) &&
            update_margins( w ))
            full_repaint = dirty = TRUE;
        if (event->xproperty.atom == backdrop_atom && (w = find_window( event->xproperty.window )))
        {
            update_backdrop( w );
            full_repaint = dirty = TRUE;
        }
        return;
    case Expose: if (event->xexpose.window == overlay) full_repaint = dirty = TRUE; return;
    default: return;
    }
    /* Our overlay/selection windows must not recursively trigger rebuilding. */
    if (id == overlay || id == owner) return;
    tree_dirty = dirty = TRUE;
    if (full) full_repaint = TRUE;
}

/* P14 measurement: with +wexhost traces each frame waits for the server, and every 2 s the frame count, the average
 * and worst frame time (client and server work) and the full repaints are traced. */
static struct { UINT64 start, frames, total_us, worst_us, full; } stats;

static void frame_stats( UINT64 end, UINT64 took, BOOL full )
{
    if (!stats.start) stats.start = end;
    stats.frames++;
    stats.total_us += took;
    stats.full += full;
    if (took > stats.worst_us) stats.worst_us = took;
    if (end - stats.start < 2000000) return;
    TRACE( "frames %u in %u ms: average %u us, worst %u us, %u full\n", (unsigned int)stats.frames,
           (unsigned int)((end - stats.start) / 1000), (unsigned int)(stats.total_us / stats.frames),
           (unsigned int)stats.worst_us, (unsigned int)stats.full );
    memset( &stats, 0, sizeof(stats) );
}

/* A computer that is too slow for composition gives it up (compose_set looks at its start; this sees what the user has open).
 * Every 16th frame waits for the server and is timed, after a slow one the next too, until 20 frames over at least 5 s are
known: three quarters of them slow may be too slow. Not in the first 30 s, when the programs of the logon start. */
#define WATCH_EVERY    16
#define WATCH_SAMPLES  20
#define WATCH_US       5000000
#define WATCH_PAUSE_US 60000000

static BOOL watch_frame( UINT64 end, UINT64 took )
{
    BOOL slow = took > slow_us;

    watch.skip = slow ? 0 : WATCH_EVERY - 1;
    if (!slow && !watch.slow) { watch.samples = 0; return FALSE; }
    if (!watch.samples++) watch.start = end;
    watch.slow += slow;
    if (watch.samples < WATCH_SAMPLES || end - watch.start < WATCH_US) return FALSE;
    TRACE( "%u of %u frames were slow, the last one took %u us\n", watch.slow, watch.samples, (unsigned int)took );
    slow = watch.slow * 4 >= watch.samples * 3;
    watch.samples = watch.slow = 0;
    return slow;
}

static UINT64 measure_screen(void)
{
    UINT64 took = measure_frame( width, height, slow_us );

    TRACE( "a large change takes %u us, %u us are slow\n", (unsigned int)took, (unsigned int)slow_us );
    return took;
}

/* Load makes frames slow too: programs that start, a compiler, a client that floods the server. So slow frames only ask for a
 * measurement, which has five tries, and a slow measurement at the start for two more, half a minute apart. */
static BOOL too_slow( BOOL watched, UINT64 end, UINT64 took )
{
    if (doubt.next && end >= doubt.next)
    {
        if (measure_screen() <= slow_us) memset( &doubt, 0, sizeof(doubt) );
        else if (++doubt.slow >= 3) return TRUE;
        else doubt.next = now_us() + WATCH_AFTER_US;
        return FALSE;
    }
    if (!watched || !watch_frame( end, took )) return FALSE;
    if (measure_screen() > slow_us) return TRUE;
    TRACE( "the computer is not slow, only busy\n" );
    watch.after = now_us() + WATCH_PAUSE_US;
    return FALSE;
}

void compose_paint(void)
{
    XWindowAttributes attr;
    XRectangle rect;
    XRenderColor black = { 0, 0, 0, 0xffff };
    struct window *desk;
    XserverRegion desktop_clip = 0;
    UINT64 begin = 0, end;
    BOOL full, watched = FALSE;
    if (!enabled || !dirty) return;
    if (slow_us && now_us() > watch.after)
    {
        if (doubt.next) watched = TRUE;
        else if (watch.skip) watch.skip--;
        else watched = TRUE;
    }
    if (watched || TRACE_ON(wexhost)) begin = now_us();
    if (tree_dirty)
    {
        struct window *w;
        scan_windows();
        for (w = windows; w; w = w->next)
            if (w->fresh)
            {
                damage_window( w );
                w->fresh = FALSE;
            }
    }
    if (!pXGetWindowAttributes( dpy, root, &attr )) return;
    if (width != attr.width || height != attr.height)
    {
        width = attr.width;
        height = attr.height;
        free_output();
        full_repaint = TRUE;
    }
    if (bypass_fullscreen())
    {
        if (redirected_root) unredirect();
        dirty = FALSE;
        return;
    }
    if (!redirected_root)
    {
        DWORD result = redirect();
        if (result)
        {
            WARN( "cannot resume composition, error %u\n", (unsigned int)result );
            compose_end( result );
            return;
        }
    }
    else if (!overlay && !create_output())
    {
        compose_end( ERROR_GEN_FAILURE );
        return;
    }
    if ((full = full_repaint))
    {
        rect.x = rect.y = 0;
        rect.width = width;
        rect.height = height;
        pXFixesSetRegion( dpy, damage_region, &rect, 1 );
    }
    else expand_blur_damage();
    pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, damage_region );
    pXRenderFillRectangle( dpy, PictOpSrc, back_picture, &black, 0, 0, width, height );
    desk = find_window( desktop );
    paint_window( desk, 0 );
    if (desk)
    {
        desktop_clip = pXFixesCreateRegionFromWindow( dpy, desktop, WindowRegionBounding );
        pXFixesTranslateRegion( dpy, desktop_clip, desk->x, desk->y );
        paint_children( desktop, FALSE, desktop_clip );
        pXFixesDestroyRegion( dpy, desktop_clip );
    }
    paint_children( root, TRUE, 0 );
    pXFixesSetPictureClipRegion( dpy, back_picture, 0, 0, damage_region );
    pXFixesSetPictureClipRegion( dpy, overlay_picture, 0, 0, damage_region );
    pXRenderComposite( dpy, PictOpSrc, back_picture, None, overlay_picture,
                       0, 0, 0, 0, 0, 0, width, height );
    pXFixesSetRegion( dpy, damage_region, NULL, 0 );
    dirty = full_repaint = FALSE;
    present_paint();
    if (!begin) return;
    pXSync( dpy, False );
    end = now_us();
    if (TRACE_ON(wexhost)) frame_stats( end, end - begin, full );
    if (too_slow( watched, end, end - begin )) compose_end( ERROR_WEX_COMPOSITION_SLOW );
}

#else

DWORD compose_set( void *display, unsigned long root, unsigned long desktop, int *error, BOOL enabled, DWORD slow_ms )
{
    return enabled ? ERROR_NOT_SUPPORTED : ERROR_SUCCESS;
}
BOOL compose_enabled(void) { return FALSE; }
DWORD compose_ended(void) { return ERROR_SUCCESS; }
DWORD compose_shadow( unsigned long window, BOOL shadow ) { return ERROR_NOT_SUPPORTED; }
DWORD compose_corner( unsigned long window, unsigned int radius ) { return ERROR_NOT_SUPPORTED; }
DWORD compose_backdrop( unsigned long window, unsigned int backdrop, unsigned int tint, const INT *region,
                        unsigned int blend )
{ return ERROR_NOT_SUPPORTED; }
DWORD compose_clock( void *page, HANDLE event ) { return page ? ERROR_NOT_SUPPORTED : ERROR_SUCCESS; }
DWORD compose_thumbnails( const struct compose_thumb *list, unsigned int count ) { return count ? ERROR_NOT_SUPPORTED : ERROR_SUCCESS; }
DWORD compose_peek( unsigned long target, const UINT64 *keep, unsigned int count ) { return target ? ERROR_NOT_SUPPORTED : ERROR_SUCCESS; }
void compose_event( void *event ) { }
void compose_active( unsigned long window ) { }
void compose_paint(void) { }
long compose_event_mask( unsigned long window, long wm_mask ) { return wm_mask; }

#endif
