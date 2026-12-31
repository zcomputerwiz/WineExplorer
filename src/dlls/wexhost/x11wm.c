/*
 * WineExplorer host services - X11 window manager for Linux windows
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

/* Programs that are not ours (native Linux programs, Steam, Proton games: anything outside our wineserver) map
 * their windows on the root window.  We are the window manager there: each window goes into the X window of a
 * Win32 "host" window that the shell creates, so it lives in the virtual desktop with the Win32 z-order, frame,
 * taskbar button and activation.  See docs/LINUX_WINDOWS.md.
 *
 * ICCCM/EWMH handling follows dwm (MIT/X Consortium License, (c) 2006-2026 Anselm R Garbe, Hiltjo Posthuma and
 * others: checkotherwm, scan, sendevent, setfocus, the ignored errors) and Gamescope's steamcompmgr (BSD-2-Clause,
 * (c) 2013-2022 Valve Corporation: size hints, unmanaged map and configure requests).  Openbox was consulted for
 * behavior only.
 *
 * Threads: one unix thread reads X events and queues WEX_WM_EVENTs for x11_wm_next_event; the shell's calls run on its
 * own threads.  Every use of our Display holds x_mutex.  Errors on our Display are expected (windows vanish at any
 * time) and only recorded; errors on other displays go to the previous handler (winex11's). */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <dlfcn.h>
#ifdef SONAME_LIBX11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <X11/extensions/sync.h>
enum { x_control_mask = ControlMask, x_lock_mask = LockMask, x_numlock_mask = Mod2Mask };
#undef Status
#undef ControlMask
#endif

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include "wine/debug.h"
#include "wexhost_unix.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

#ifdef SONAME_LIBX11

#define X11_FUNCS \
    FUNC(XOpenDisplay) FUNC(XCloseDisplay) FUNC(XSetErrorHandler) FUNC(XInternAtoms) FUNC(XSelectInput) \
    FUNC(XSync) FUNC(XFlush) FUNC(XPending) FUNC(XNextEvent) FUNC(XQueryTree) FUNC(XGetWindowAttributes) \
    FUNC(XGetWindowProperty) FUNC(XFree) FUNC(XChangeProperty) FUNC(XDeleteProperty) FUNC(XCreateSimpleWindow) \
    FUNC(XDestroyWindow) FUNC(XMapWindow) FUNC(XReparentWindow) FUNC(XMoveResizeWindow) FUNC(XConfigureWindow) \
    FUNC(XSetWindowBackgroundPixmap) FUNC(XChangeSaveSet) FUNC(XSetInputFocus) FUNC(XGetInputFocus) FUNC(XSendEvent) FUNC(XKillClient) \
    FUNC(XGrabButton) FUNC(XUngrabButton) FUNC(XGrabKey) FUNC(XUngrabKey) FUNC(XAllowEvents) \
    FUNC(XKeysymToKeycode) FUNC(XGetWMNormalHints) FUNC(XGetClassHint) FUNC(XGetTransientForHint) FUNC(XGetWMProtocols) \
    FUNC(XGetWMHints) FUNC(XGetTextProperty) FUNC(Xutf8TextPropertyToTextList) FUNC(XFreeStringList) \
    FUNC(XLookupKeysym) FUNC(XGrabPointer) FUNC(XUngrabPointer) FUNC(XCreateFontCursor) FUNC(XFreeCursor) \
    FUNC(XCheckTypedEvent) FUNC(XGrabKeyboard) FUNC(XUngrabKeyboard) FUNC(XCreateWindow)
/* libXext, optional: without it no client gets _NET_WM_SYNC_REQUEST */
#define XSYNC_FUNCS \
    FUNC(XSyncQueryExtension) FUNC(XSyncInitialize) FUNC(XSyncQueryCounter) FUNC(XSyncCreateAlarm) \
    FUNC(XSyncChangeAlarm) FUNC(XSyncDestroyAlarm)
#define FUNC(name) static typeof(name) *p##name;
X11_FUNCS
XSYNC_FUNCS
#undef FUNC

enum atom
{
    WM_PROTOCOLS, WM_DELETE_WINDOW, WM_TAKE_FOCUS, WM_STATE, WM_CHANGE_STATE, UTF8_STRING,
    NET_SUPPORTED, NET_SUPPORTING_WM_CHECK, NET_WM_NAME, NET_WM_ICON, NET_ACTIVE_WINDOW, NET_CLIENT_LIST,
    NET_CLOSE_WINDOW, NET_FRAME_EXTENTS, NET_REQUEST_FRAME_EXTENTS,
    NET_WM_STATE, NET_WM_STATE_FULLSCREEN, NET_WM_STATE_MAXIMIZED_VERT, NET_WM_STATE_MAXIMIZED_HORZ,
    NET_WM_STATE_HIDDEN, NET_WM_STATE_ABOVE, NET_WM_STATE_FOCUSED, NET_WM_STATE_MODAL,
    NET_WM_WINDOW_TYPE, NET_WM_WINDOW_TYPE_NORMAL, NET_WM_WINDOW_TYPE_DIALOG, NET_WM_WINDOW_TYPE_UTILITY,
    NET_WM_WINDOW_TYPE_TOOLBAR, NET_WM_WINDOW_TYPE_SPLASH, NET_WM_WINDOW_TYPE_DOCK, NET_WM_WINDOW_TYPE_DESKTOP,
    NET_WM_WINDOW_TYPE_MENU, NET_WM_WINDOW_TYPE_DROPDOWN_MENU, NET_WM_WINDOW_TYPE_POPUP_MENU,
    NET_WM_WINDOW_TYPE_TOOLTIP, NET_WM_WINDOW_TYPE_NOTIFICATION, NET_WM_WINDOW_TYPE_COMBO, NET_WM_WINDOW_TYPE_DND,
    MOTIF_WM_HINTS, NET_WM_MOVERESIZE, GTK_SHOW_WINDOW_MENU, NET_WM_PID,
    NET_WM_SYNC_REQUEST, NET_WM_SYNC_REQUEST_COUNTER, WEX_REMADE_FRAME,
    ATOM_COUNT
};

static const char * const atom_names[ATOM_COUNT] =
{
    "WM_PROTOCOLS", "WM_DELETE_WINDOW", "WM_TAKE_FOCUS", "WM_STATE", "WM_CHANGE_STATE", "UTF8_STRING",
    "_NET_SUPPORTED", "_NET_SUPPORTING_WM_CHECK", "_NET_WM_NAME", "_NET_WM_ICON", "_NET_ACTIVE_WINDOW",
    "_NET_CLIENT_LIST", "_NET_CLOSE_WINDOW", "_NET_FRAME_EXTENTS", "_NET_REQUEST_FRAME_EXTENTS",
    "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ",
    "_NET_WM_STATE_HIDDEN", "_NET_WM_STATE_ABOVE", "_NET_WM_STATE_FOCUSED", "_NET_WM_STATE_MODAL",
    "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_NORMAL", "_NET_WM_WINDOW_TYPE_DIALOG", "_NET_WM_WINDOW_TYPE_UTILITY",
    "_NET_WM_WINDOW_TYPE_TOOLBAR", "_NET_WM_WINDOW_TYPE_SPLASH", "_NET_WM_WINDOW_TYPE_DOCK",
    "_NET_WM_WINDOW_TYPE_DESKTOP", "_NET_WM_WINDOW_TYPE_MENU", "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU",
    "_NET_WM_WINDOW_TYPE_POPUP_MENU", "_NET_WM_WINDOW_TYPE_TOOLTIP", "_NET_WM_WINDOW_TYPE_NOTIFICATION",
    "_NET_WM_WINDOW_TYPE_COMBO", "_NET_WM_WINDOW_TYPE_DND",
    "_MOTIF_WM_HINTS", "_NET_WM_MOVERESIZE", "_GTK_SHOW_WINDOW_MENU", "_NET_WM_PID",
    "_NET_WM_SYNC_REQUEST", "_NET_WM_SYNC_REQUEST_COUNTER", "_WEX_REMADE_FRAME",
};

#define MWM_HINTS_DECORATIONS 2

struct client
{
    Window window;
    Window parent;        /* the host's X window once managed */
    BOOL   managed;
    BOOL   modal;         /* a dialog that locks its owner (_NET_WM_STATE_MODAL) */
    int    ignore_unmaps; /* unmaps caused by reparenting a mapped window */
    RECT   screen;        /* client area on the screen, as last configured */
    POINT  place;         /* its place in the host's X window */
    /* EWMH _NET_WM_SYNC_REQUEST, for clients that list it and give a counter (sync_request) */
    XSyncCounter sync_counter;   /* None without the protocol */
    XSyncAlarm   sync_alarm;     /* fires when the counter reaches sync_base + sync_count */
    UINT64       sync_base;      /* the counter's value when the window was managed */
    UINT64       sync_count;     /* resizes sent with a request: the serial of the last one (its low 32 bits) */
    RECT         sync_rect;      /* the geometry sent with it */
};

#define MAX_CLIENTS 512
#define EVENT_QUEUE 512

static pthread_once_t load_once = PTHREAD_ONCE_INIT;
static BOOL loaded;
static pthread_mutex_t x_mutex = PTHREAD_MUTEX_INITIALIZER;
static Display *display;
static Window root, desktop_window, check_window;
static Atom atoms[ATOM_COUNT];
static int (*previous_handler)( Display *, XErrorEvent * );
static int x_error;
static struct client clients[MAX_CLIENTS];
static unsigned int client_count;
static Window active_window;
static Window focus_window;   /* the one x11_wm_focus chose last */
static BOOL focus_lost;       /* it is gone, or was not on the screen yet */
static Window drag_window;   /* moved or sized for its program (_NET_WM_MOVERESIZE) */
static Cursor drag_cursor;
static KeyCode grab_codes[16];   /* the keycodes of shell_key_grabs (shellkeys.c), 0 where there is none */
static pthread_t loop_thread;
static int wake_pipe[2] = { -1, -1 };
static BOOL running;
static BOOL xsync_loaded;
static int sync_event_base;   /* 0 when the server has no SYNC extension */

static pthread_mutex_t queue_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t queue_cond = PTHREAD_COND_INITIALIZER;
static WEX_WM_EVENT queue[EVENT_QUEUE];
static unsigned int queue_head, queue_count;
static BOOL queue_stopped;

static BOOL load_xsync(void)
{
    void *xext = dlopen( "libXext.so.6", RTLD_NOW );
    if (!xext) return FALSE;
#define FUNC(name) if (!(p##name = dlsym( xext, #name ))) return FALSE;
    XSYNC_FUNCS
#undef FUNC
    return TRUE;
}

static void load_library(void)
{
    void *x11 = dlopen( SONAME_LIBX11, RTLD_NOW );
    if (!x11) return;
#define FUNC(name) if (!(p##name = dlsym( x11, #name ))) return;
    X11_FUNCS
#undef FUNC
    loaded = TRUE;
    xsync_loaded = load_xsync();
}

/* Windows vanish between an event and our requests about them, so errors on our display are normal. */
static int error_handler( Display *dpy, XErrorEvent *event )
{
    if (dpy != display) return previous_handler ? previous_handler( dpy, event ) : 0;
    TRACE( "X error %d request %d resource %lx\n", event->error_code, event->request_code, event->resourceid );
    x_error = event->error_code;
    return 0;
}

static void push_event( const WEX_WM_EVENT *event )
{
    pthread_mutex_lock( &queue_mutex );
    if (queue_count < EVENT_QUEUE)
    {
        queue[(queue_head + queue_count) % EVENT_QUEUE] = *event;
        queue_count++;
        pthread_cond_signal( &queue_cond );
    }
    else ERR( "event queue full, event %u for %lx dropped\n", event->type, (unsigned long)event->window );
    pthread_mutex_unlock( &queue_mutex );
}

static void push_simple( DWORD type, Window window, DWORD value )
{
    WEX_WM_EVENT event;
    memset( &event, 0, sizeof(event) );
    event.type = type;
    event.window = window;
    event.value = value;
    push_event( &event );
}

/* Events read while answering a shell call stay in Xlib's queue: make the loop look again. */
static void wake_loop(void)
{
    char c = 0;
    if (wake_pipe[1] != -1) write( wake_pipe[1], &c, 1 );
}

static struct client *find_client( Window window )
{
    unsigned int i;
    for (i = 0; i < client_count; i++) if (clients[i].window == window) return &clients[i];
    return NULL;
}

static struct client *find_client_by_parent( Window parent )
{
    unsigned int i;
    for (i = 0; i < client_count; i++) if (clients[i].managed && clients[i].parent == parent) return &clients[i];
    return NULL;
}

static struct client *add_client( Window window )
{
    struct client *client = find_client( window );
    if (client) return client;
    if (client_count == MAX_CLIENTS) return NULL;
    client = &clients[client_count++];
    memset( client, 0, sizeof(*client) );
    client->window = window;
    return client;
}

static void remove_client( struct client *client )
{
    if (client->window == active_window) active_window = 0;
    if (client->sync_alarm) pXSyncDestroyAlarm( display, client->sync_alarm );
    *client = clients[--client_count];
}

static void update_client_list(void)
{
    Window list[MAX_CLIENTS];
    unsigned int i, count = 0;
    for (i = 0; i < client_count; i++) if (clients[i].managed) list[count++] = clients[i].window;
    pXChangeProperty( display, root, atoms[NET_CLIENT_LIST], XA_WINDOW, 32, PropModeReplace, (unsigned char *)list, count );
}

/* Property of 32-bit items (longs in Xlib); returns the count, *data freed with XFree. */
static unsigned long get_property( Window window, Atom property, Atom type, unsigned long max, unsigned long **data )
{
    Atom actual;
    int format;
    unsigned long count = 0, left;
    unsigned char *value = NULL;

    *data = NULL;
    if (pXGetWindowProperty( display, window, property, 0, max, False, type, &actual, &format, &count, &left,
                             &value ) != Success || !value)
        return 0;
    if (format != 32 || !count) { pXFree( value ); return 0; }
    *data = (unsigned long *)value;
    return count;
}

static Atom get_atom_property( Window window, Atom property )
{
    unsigned long *data;
    Atom ret = None;
    if (get_property( window, property, XA_ATOM, 1, &data )) ret = data[0];
    if (data) pXFree( data );
    return ret;
}

static void set_wm_state( Window window, long state )
{
    long data[2] = { state, None };
    pXChangeProperty( display, window, atoms[WM_STATE], atoms[WM_STATE], 32, PropModeReplace, (unsigned char *)data, 2 );
}

static BOOL has_protocol( Window window, Atom protocol )
{
    Atom *protocols;
    int count;
    BOOL ret = FALSE;
    if (pXGetWMProtocols( display, window, &protocols, &count ))
    {
        while (!ret && count--) ret = protocols[count] == protocol;
        pXFree( protocols );
    }
    return ret;
}

/* value: the 64-bit number of _NET_WM_SYNC_REQUEST, 0 for the other protocols */
static void send_protocol( Window window, Atom protocol, UINT64 value )
{
    XEvent event;
    memset( &event, 0, sizeof(event) );
    event.type = ClientMessage;
    event.xclient.window = window;
    event.xclient.message_type = atoms[WM_PROTOCOLS];
    event.xclient.format = 32;
    event.xclient.data.l[0] = protocol;
    event.xclient.data.l[1] = CurrentTime;
    event.xclient.data.l[2] = (DWORD)value;
    event.xclient.data.l[3] = (DWORD)(value >> 32);
    pXSendEvent( display, window, False, NoEventMask, &event );
}

/* ICCCM 4.1.7: windows that take input get the focus, those that ask for WM_TAKE_FOCUS get the message too */
static void focus_client( struct client *client )
{
    XWMHints *hints = pXGetWMHints( display, client->window );
    BOOL input = !hints || !(hints->flags & InputHint) || hints->input;

    if (hints) pXFree( hints );
    if (input) pXSetInputFocus( display, client->window, RevertToParent, CurrentTime );
    if (has_protocol( client->window, atoms[WM_TAKE_FOCUS] )) send_protocol( client->window, atoms[WM_TAKE_FOCUS], 0 );
}

/* ICCCM 4.1.5: tell the program where its window really is on the screen */
static void send_configure( struct client *client )
{
    XEvent event;
    memset( &event, 0, sizeof(event) );
    event.type = ConfigureNotify;
    event.xconfigure.display = display;
    event.xconfigure.event = client->window;
    event.xconfigure.window = client->window;
    event.xconfigure.x = client->screen.left;
    event.xconfigure.y = client->screen.top;
    event.xconfigure.width = client->screen.right - client->screen.left;
    event.xconfigure.height = client->screen.bottom - client->screen.top;
    event.xconfigure.above = None;
    pXSendEvent( display, client->window, False, StructureNotifyMask, &event );
}

/* EWMH _NET_WM_SYNC_REQUEST, as Mutter and KWin use it: a resize carries a new number, the client sets its counter to
 * that number once it has drawn at the new size, and the alarm then reports the geometry to the shell as the answer to
 * that configure (sync_answer, WEX_WM_EVENT.serial; D6 in docs/WAYLAND_PER_MONITOR_DPI.md).  Only resizes carry one, as
 * in Mutter: a client draws nothing for a move and would never answer. */
static UINT64 sync_value( XSyncValue value )
{
    return ((UINT64)(unsigned int)value.hi << 32) | value.lo;
}

static void sync_setup( struct client *client )
{
    unsigned long *data;
    XSyncValue value;

    if (!sync_event_base || !has_protocol( client->window, atoms[NET_WM_SYNC_REQUEST] )) return;
    if (get_property( client->window, atoms[NET_WM_SYNC_REQUEST_COUNTER], XA_CARDINAL, 1, &data ) &&
        pXSyncQueryCounter( display, data[0], &value ))
    {
        client->sync_counter = data[0];
        /* the numbers go on from the counter's value: an earlier window manager may have left it above ours */
        client->sync_base = sync_value( value );
    }
    if (data) pXFree( data );
}

static void sync_request( struct client *client )
{
    const unsigned long mask = XSyncCACounter | XSyncCAValueType | XSyncCAValue | XSyncCATestType | XSyncCADelta |
                               XSyncCAEvents;
    XSyncAlarmAttributes attr;
    UINT64 value;

    if (!client->sync_counter) return;
    do client->sync_count++; while (!(DWORD)client->sync_count);   /* serial 0 means the client's own change */
    client->sync_rect = client->screen;
    value = client->sync_base + client->sync_count;
    send_protocol( client->window, atoms[NET_WM_SYNC_REQUEST], value );
    /* delta 0: the alarm fires once, when the counter reaches the value, and waits for the next request */
    memset( &attr, 0, sizeof(attr) );
    attr.trigger.counter = client->sync_counter;
    attr.trigger.value_type = XSyncAbsolute;
    attr.trigger.wait_value.hi = value >> 32;
    attr.trigger.wait_value.lo = (DWORD)value;
    attr.trigger.test_type = XSyncPositiveComparison;
    attr.events = True;
    if (client->sync_alarm) pXSyncChangeAlarm( display, client->sync_alarm, mask, &attr );
    else client->sync_alarm = pXSyncCreateAlarm( display, mask, &attr );
}

static void sync_answer( const XSyncAlarmNotifyEvent *notify )
{
    struct client *client;
    WEX_WM_EVENT event;
    unsigned int i;

    for (i = 0; i < client_count; i++) if (clients[i].sync_alarm == notify->alarm) break;
    if (i == client_count) return;
    client = &clients[i];
    /* the answer to an earlier request, read after the alarm moved on: that configure is superseded */
    if (!client->managed || sync_value( notify->counter_value ) < client->sync_base + client->sync_count) return;
    memset( &event, 0, sizeof(event) );
    /* an observation, not a request: a CONFIGURE would make the shell place the frame again (fit_dialog) */
    event.type = WEX_WM_OBSERVED;
    event.window = client->window;
    event.rect = client->sync_rect;
    event.serial = (DWORD)client->sync_count;
    TRACE( "%lx drew serial %u at %s\n", client->window, event.serial, wine_dbgstr_rect( &event.rect ) );
    push_event( &event );
}

static void set_frame_extents( Window window )
{
    long extents[4] = { 0, 0, 0, 0 };   /* the frame is the host's, outside our X tree for the program */
    pXChangeProperty( display, window, atoms[NET_FRAME_EXTENTS], XA_CARDINAL, 32, PropModeReplace,
                      (unsigned char *)extents, 4 );
}

static void grab_input( Window window, BOOL grab )
{
    static const unsigned int locks[] = { 0, x_lock_mask, x_numlock_mask, x_lock_mask | x_numlock_mask };
    unsigned int i;

    if (!grab)
    {
        pXUngrabButton( display, AnyButton, AnyModifier, window );
        pXUngrabKey( display, AnyKey, AnyModifier, window );
        return;
    }
    /* click to activate: the click is replayed to the program afterwards (wm_loop) */
    pXGrabButton( display, AnyButton, AnyModifier, window, False, ButtonPressMask, GrabModeSync, GrabModeAsync,
                  None, None );
    /* the shell keys (shellkeys.c): the program has the keyboard, so Wine never sees them; key_event replays them
     * into Wine. A passive grab holds the keyboard while its key is down, so every key of the combination comes here. */
    for (i = 0; i < shell_key_grab_count && i < ARRAYSIZE(grab_codes); i++)
    {
        unsigned int j, mods = shell_key_grabs[i].modifiers;

        if (!grab_codes[i]) continue;
        if (mods == SHELL_MOD_ANY)
        {
            pXGrabKey( display, grab_codes[i], AnyModifier, window, True, GrabModeAsync, GrabModeAsync );
            continue;
        }
        mods = (mods & SHELL_MOD_SHIFT ? ShiftMask : 0) | (mods & SHELL_MOD_CTRL ? x_control_mask : 0) |
               (mods & SHELL_MOD_ALT ? Mod1Mask : 0);
        for (j = 0; j < ARRAYSIZE(locks); j++)
            pXGrabKey( display, grab_codes[i], mods | locks[j], window, True, GrabModeAsync, GrabModeAsync );
    }
}

static DWORD window_type( Window window )
{
    Atom type = get_atom_property( window, atoms[NET_WM_WINDOW_TYPE] );
    if (type == atoms[NET_WM_WINDOW_TYPE_DIALOG]) return WEX_WM_TYPE_DIALOG;
    if (type == atoms[NET_WM_WINDOW_TYPE_UTILITY] || type == atoms[NET_WM_WINDOW_TYPE_TOOLBAR]) return WEX_WM_TYPE_UTILITY;
    if (type == atoms[NET_WM_WINDOW_TYPE_SPLASH]) return WEX_WM_TYPE_SPLASH;
    return WEX_WM_TYPE_NORMAL;
}

/* Docks, desktops, menus and the like are shown as they are, without a host. */
static BOOL is_unmanaged_type( Window window )
{
    Atom type = get_atom_property( window, atoms[NET_WM_WINDOW_TYPE] );
    return type == atoms[NET_WM_WINDOW_TYPE_DOCK] || type == atoms[NET_WM_WINDOW_TYPE_DESKTOP] ||
           type == atoms[NET_WM_WINDOW_TYPE_MENU] || type == atoms[NET_WM_WINDOW_TYPE_DROPDOWN_MENU] ||
           type == atoms[NET_WM_WINDOW_TYPE_POPUP_MENU] || type == atoms[NET_WM_WINDOW_TYPE_TOOLTIP] ||
           type == atoms[NET_WM_WINDOW_TYPE_NOTIFICATION] || type == atoms[NET_WM_WINDOW_TYPE_COMBO] ||
           type == atoms[NET_WM_WINDOW_TYPE_DND];
}

static DWORD net_wm_states( Window window, BOOL *modal )
{
    unsigned long *data, count, i;
    DWORD states = 0;

    count = get_property( window, atoms[NET_WM_STATE], XA_ATOM, 32, &data );
    for (i = 0; i < count; i++)
    {
        if (data[i] == atoms[NET_WM_STATE_FULLSCREEN]) states |= WEX_WM_STATE_FULLSCREEN;
        else if (data[i] == atoms[NET_WM_STATE_MAXIMIZED_VERT] || data[i] == atoms[NET_WM_STATE_MAXIMIZED_HORZ])
            states |= WEX_WM_STATE_MAXIMIZED;
        else if (data[i] == atoms[NET_WM_STATE_HIDDEN]) states |= WEX_WM_STATE_MINIMIZED;
        else if (data[i] == atoms[NET_WM_STATE_ABOVE]) states |= WEX_WM_STATE_ABOVE;
        else if (data[i] == atoms[NET_WM_STATE_MODAL]) *modal = TRUE;
    }
    if (data) pXFree( data );
    return states;
}

/* does a dialog of the window lock it? Such a dialog says so itself; a tool window or "Find" does not */
static BOOL has_modal_dialog( Window window )
{
    unsigned int i, depth;
    Window owner;

    for (i = 0; i < client_count; i++)
    {
        if (clients[i].window == window || !clients[i].managed || !clients[i].modal) continue;
        /* the dialog of a dialog, too */
        for (owner = clients[i].window, depth = 0; depth < 8; depth++)
            if (!pXGetTransientForHint( display, owner, &owner ) || owner == window) break;
        if (owner == window) return TRUE;
    }
    return FALSE;
}

static DWORD state_from_atom( Atom atom )
{
    if (atom == atoms[NET_WM_STATE_FULLSCREEN]) return WEX_WM_STATE_FULLSCREEN;
    if (atom == atoms[NET_WM_STATE_MAXIMIZED_VERT] || atom == atoms[NET_WM_STATE_MAXIMIZED_HORZ]) return WEX_WM_STATE_MAXIMIZED;
    if (atom == atoms[NET_WM_STATE_HIDDEN]) return WEX_WM_STATE_MINIMIZED;
    if (atom == atoms[NET_WM_STATE_ABOVE]) return WEX_WM_STATE_ABOVE;
    return 0;
}

static void get_size_limits( Window window, WEX_WM_EVENT *event )
{
    XSizeHints hints;
    long supplied = 0;

    if (!pXGetWMNormalHints( display, window, &hints, &supplied )) return;
    if (supplied & PMinSize) { event->min_size.cx = hints.min_width; event->min_size.cy = hints.min_height; }
    if (supplied & PMaxSize) { event->max_size.cx = hints.max_width; event->max_size.cy = hints.max_height; }
}

static BOOL no_border( Window window )
{
    unsigned long *data;
    BOOL ret = FALSE;
    /* flags, functions, decorations, input mode, status */
    if (get_property( window, atoms[MOTIF_WM_HINTS], atoms[MOTIF_WM_HINTS], 5, &data ) >= 3)
        ret = (data[0] & MWM_HINTS_DECORATIONS) && !data[2];
    if (data) pXFree( data );
    return ret;
}

/* A window asks to be shown: describe it to the shell, which creates its host and calls x11_wm_manage. */
static void map_request( Window window, BOOL existing )
{
    XWindowAttributes attr;
    XWMHints *hints;
    struct client *client;
    WEX_WM_EVENT event;
    Window owner = None;

    if ((client = find_client( window )))
    {
        if (client->managed) pXMapWindow( display, window );
        return;   /* otherwise the shell is creating its host already */
    }
    if (window == desktop_window || window == check_window || !pXGetWindowAttributes( display, window, &attr ) ||
        attr.override_redirect || is_unmanaged_type( window ) || !(client = add_client( window )))
    {
        if (!existing) pXMapWindow( display, window );
        return;
    }

    pXSelectInput( display, window, compose_event_mask( window, PropertyChangeMask | StructureNotifyMask ) );
    memset( &event, 0, sizeof(event) );
    event.type = WEX_WM_MAP;
    event.window = window;
    event.rect.left = attr.x;
    event.rect.top = attr.y;
    event.rect.right = attr.x + attr.width;
    event.rect.bottom = attr.y + attr.height;
    if (pXGetTransientForHint( display, window, &owner ) && owner != root) event.owner = owner;
    event.window_type = window_type( window );
    get_size_limits( window, &event );
    /* a window placed by its program or the user (-geometry) keeps its place; GTK maps at the origin with a user
     * position when it means "anywhere", so the origin never counts as a choice */
    if (attr.x || attr.y) event.flags |= WEX_WM_POSITION;
    if (no_border( window )) event.flags |= WEX_WM_NO_BORDER;
    if (existing) event.flags |= WEX_WM_EXISTING;
    event.states = net_wm_states( window, &client->modal );
    if ((hints = pXGetWMHints( display, window )))
    {
        if ((hints->flags & StateHint) && hints->initial_state == IconicState) event.states |= WEX_WM_STATE_MINIMIZED;
        pXFree( hints );
    }
    if (existing && attr.map_state != IsUnmapped) client->ignore_unmaps++;
    TRACE( "map %lx %s owner %lx type %u flags %x states %x\n", window, wine_dbgstr_rect( &event.rect ), owner,
           event.window_type, event.flags, event.states );
    push_event( &event );
}

static void end_drag( int x, int y );
static void end_replay_for( Window window );

/* The program withdrew or destroyed its window: hand it back to the root window and tell the shell. */
static void withdraw( struct client *client, BOOL destroyed )
{
    Window window = client->window;
    BOOL managed = client->managed;

    TRACE( "withdraw %lx destroyed %d\n", window, destroyed );
    if (drag_window == window) end_drag( 0, 0 );
    end_replay_for( window );
    if (!destroyed)
    {
        pXSelectInput( display, window, compose_event_mask( window, NoEventMask ) );
        if (managed)
        {
            grab_input( window, FALSE );
            pXReparentWindow( display, window, root, client->screen.left, client->screen.top );
            pXChangeSaveSet( display, window, SetModeDelete );
        }
        set_wm_state( window, WithdrawnState );
    }
    if (client->parent) pXSelectInput( display, client->parent, compose_event_mask( client->parent, NoEventMask ) );
    remove_client( client );
    if (managed) update_client_list();
    push_simple( WEX_WM_WITHDRAW, window, 0 );
}

/* Wine makes a frame's X window again when its visual changes (a theme with desktop effects) and takes what is inside into the new
 * one (move_foreign_children() in winex11.drv): follow the window there. The grabs and the save set stay with the window.
 * TRUE when it is mapped in a frame of ours, so that an UnmapNotify came from such a move and not from its program. */
static BOOL follow_parent( struct client *client )
{
    Window window = client->window, top, parent = 0, focus, *children = NULL;
    XWindowAttributes attr;
    unsigned int count;
    int revert;

    if (!client->managed || !pXQueryTree( display, window, &top, &parent, &children, &count )) return FALSE;
    if (children) pXFree( children );
    if (!parent || !pXGetWindowAttributes( display, window, &attr )) return FALSE;
    if (parent != client->parent)
    {
        unsigned long *before;

        if (!get_property( parent, atoms[WEX_REMADE_FRAME], XA_WINDOW, 1, &before )) return FALSE;  /* another program took it */
        pXFree( before );
        TRACE( "%lx moved from %lx to %lx\n", window, client->parent, parent );
        client->parent = parent;
        pXSelectInput( display, parent, compose_event_mask( parent, FocusChangeMask | SubstructureRedirectMask ) );
        pXGetInputFocus( display, &focus, &revert );
        if (focus == parent) focus_client( client );
        push_simple( WEX_WM_REHOSTED, window, 0 );
    }
    return attr.map_state != IsUnmapped;
}

static void configure_request( XConfigureRequestEvent *request )
{
    struct client *client = find_client( request->window );
    XWindowChanges changes;
    WEX_WM_EVENT event;

    if (!client || !client->managed)
    {
        changes.x = request->x;
        changes.y = request->y;
        changes.width = request->width;
        changes.height = request->height;
        changes.border_width = request->border_width;
        changes.sibling = request->above;
        changes.stack_mode = request->detail;
        pXConfigureWindow( display, request->window, request->value_mask, &changes );
        return;
    }
    memset( &event, 0, sizeof(event) );
    event.type = WEX_WM_CONFIGURE;
    event.window = client->window;
    event.rect = client->screen;
    if (request->value_mask & (CWX | CWY))
    {
        event.flags |= WEX_WM_MOVE;
        if (request->value_mask & CWX)
        {
            event.rect.right += request->x - event.rect.left;
            event.rect.left = request->x;
        }
        if (request->value_mask & CWY)
        {
            event.rect.bottom += request->y - event.rect.top;
            event.rect.top = request->y;
        }
    }
    if (request->value_mask & (CWWidth | CWHeight))
    {
        event.flags |= WEX_WM_SIZE;
        if (request->value_mask & CWWidth) event.rect.right = event.rect.left + request->width;
        if (request->value_mask & CWHeight) event.rect.bottom = event.rect.top + request->height;
    }
    /* ICCCM 4.1.5: the answer to a request that changes nothing (for now) is the current geometry */
    send_configure( client );
    if (event.flags) push_event( &event );
}

static void push_point( DWORD type, Window window, DWORD value, int x, int y )
{
    WEX_WM_EVENT event;
    memset( &event, 0, sizeof(event) );
    event.type = type;
    event.window = window;
    event.value = value;
    event.rect.left = event.rect.right = x;
    event.rect.top = event.rect.bottom = y;
    push_event( &event );
}

static void end_drag( int x, int y )
{
    pXUngrabPointer( display, CurrentTime );
    if (drag_cursor) pXFreeCursor( display, drag_cursor );
    drag_cursor = 0;
    push_point( WEX_WM_DRAG, drag_window, 1, x, y );
    drag_window = 0;
}

/* EWMH _NET_WM_MOVERESIZE from a window that draws its own title bar (GTK, Steam): as window managers do, we grab
 * the pointer and the shell moves or sizes the host while it moves; Wine's own move loop cannot be used, it never
 * saw the button go down. */
static void start_drag( struct client *client, long direction, int x, int y )
{
    static const unsigned int cursors[9] =
    {
        XC_top_left_corner, XC_top_side, XC_top_right_corner, XC_right_side, XC_bottom_right_corner,
        XC_bottom_side, XC_bottom_left_corner, XC_left_side, XC_fleur
    };

    if (drag_window || direction < 0 || direction > 8) return;
    drag_cursor = pXCreateFontCursor( display, cursors[direction] );
    if (pXGrabPointer( display, root, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync,
                       None, drag_cursor, CurrentTime ) != GrabSuccess)
    {
        WARN( "cannot grab the pointer to move %lx\n", client->window );
        pXFreeCursor( display, drag_cursor );
        drag_cursor = 0;
        return;
    }
    drag_window = client->window;
    push_point( WEX_WM_MOVERESIZE, drag_window, direction, x, y );
}

static void client_message( XClientMessageEvent *message )
{
    struct client *client = find_client( message->window );
    WEX_WM_EVENT event;

    if (message->message_type == atoms[NET_REQUEST_FRAME_EXTENTS])
    {
        set_frame_extents( message->window );
        return;
    }
    if (!client) return;
    if (message->message_type == atoms[NET_WM_STATE])
    {
        memset( &event, 0, sizeof(event) );
        event.type = WEX_WM_STATE;
        event.window = client->window;
        event.value = message->data.l[0];
        event.states = state_from_atom( message->data.l[1] ) | state_from_atom( message->data.l[2] );
        if (message->data.l[1] == atoms[NET_WM_STATE_MODAL] || message->data.l[2] == atoms[NET_WM_STATE_MODAL])
            client->modal = message->data.l[0] == 2 ? !client->modal : message->data.l[0] == 1;
        if (event.states) push_event( &event );
    }
    else if (message->message_type == atoms[NET_ACTIVE_WINDOW]) push_simple( WEX_WM_ACTIVATE, client->window, 0 );
    else if (message->message_type == atoms[WM_CHANGE_STATE] && message->data.l[0] == IconicState)
        push_simple( WEX_WM_MINIMIZE, client->window, 0 );
    else if (message->message_type == atoms[NET_CLOSE_WINDOW])
    {
        if (has_protocol( client->window, atoms[WM_DELETE_WINDOW] )) send_protocol( client->window, atoms[WM_DELETE_WINDOW], 0 );
        else pXKillClient( display, client->window );
    }
    else if (message->message_type == atoms[NET_WM_MOVERESIZE] && client->managed)
    {
        /* x, y, direction (0-7 edges, 8 move, 9-10 keyboard, 11 cancel), button, source */
        if (message->data.l[2] == 11) { if (drag_window == client->window) end_drag( message->data.l[0], message->data.l[1] ); }
        else start_drag( client, message->data.l[2], message->data.l[0], message->data.l[1] );
    }
    else if (message->message_type == atoms[GTK_SHOW_WINDOW_MENU] && client->managed)
        push_point( WEX_WM_MENU, client->window, 0, message->data.l[1], message->data.l[2] );
    else TRACE( "unhandled client message %lu for %lx\n", message->message_type, message->window );
}

static void property_notify( XPropertyEvent *property )
{
    struct client *client = find_client( property->window );
    WEX_WM_EVENT event;

    if (!client || property->state != PropertyNewValue) return;
    if (property->atom == atoms[NET_WM_NAME] || property->atom == XA_WM_NAME)
        push_simple( WEX_WM_TITLE, client->window, 0 );
    else if (property->atom == atoms[NET_WM_ICON]) push_simple( WEX_WM_ICON, client->window, 0 );
    else if (property->atom == XA_WM_NORMAL_HINTS)
    {
        memset( &event, 0, sizeof(event) );
        event.type = WEX_WM_HINTS;
        event.window = client->window;
        get_size_limits( client->window, &event );
        push_event( &event );
    }
}

/* The X11 side of the shell keys (shellkeys.c has the combinations and the replay): our passive grabs bring the
 * keys here; Alt+Tab holds the keyboard with an active grab until Alt is released. */
static BOOL x11_hold_keyboard( BOOL hold )
{
    if (!hold)
    {
        pXUngrabKeyboard( display, CurrentTime );
        return TRUE;
    }
    return pXGrabKeyboard( display, root, False, GrabModeAsync, GrabModeAsync, CurrentTime ) == GrabSuccess;
}

static const struct shell_key_backend x11_shell_keys = { push_event, x11_hold_keyboard };
static struct shell_replay replay;
static Window replay_window;   /* the window that had the keyboard */

/* Alt+F4 closes the window before its F4 comes up: end the replay with the window, or it would never end */
static void end_replay_for( Window window )
{
    if (replay.active && !replay.alt_tab && replay_window == window) shell_key_end( &replay, &x11_shell_keys );
}

static void key_event( XKeyEvent *key )
{
    BOOL up = key->type == KeyRelease;

    if (!replay.active && !up) replay_window = key->window;
    shell_key_event( &replay, &x11_shell_keys, pXLookupKeysym( key, 0 ), key->keycode,
                     (key->state & ShiftMask ? SHELL_MOD_SHIFT : 0) | (key->state & x_control_mask ? SHELL_MOD_CTRL : 0) |
                     (key->state & Mod1Mask ? SHELL_MOD_ALT : 0), up );
}

static void handle_event( XEvent *event )
{
    struct client *client;

    compose_event( event );
    if (event->type == DestroyNotify && focus_window && event->xdestroywindow.window == focus_window)
    {
        focus_window = 0;
        focus_lost = TRUE;
    }
    else if (event->type == MapNotify && focus_lost)
    {
        focus_lost = FALSE;
        push_simple( WEX_WM_REFOCUS, 0, 0 );
    }
    if (sync_event_base && event->type == sync_event_base + XSyncAlarmNotify)
    {
        sync_answer( (XSyncAlarmNotifyEvent *)event );
        return;
    }
    switch (event->type)
    {
    case MapRequest:
        map_request( event->xmaprequest.window, FALSE );
        break;
    case ConfigureRequest:
        configure_request( &event->xconfigurerequest );
        break;
    case UnmapNotify:
        /* reported to the window itself and to its parent: count the window's own report (or ICCCM's synthetic one) */
        if (event->xunmap.event != event->xunmap.window && !event->xunmap.send_event) break;
        if (!(client = find_client( event->xunmap.window ))) break;
        if (client->ignore_unmaps && !event->xunmap.send_event) client->ignore_unmaps--;
        else if (event->xunmap.send_event || !follow_parent( client )) withdraw( client, FALSE );
        break;
    case ReparentNotify:
        /* a window that is not mapped (minimized) moves without an UnmapNotify */
        if (event->xreparent.event == event->xreparent.window && (client = find_client( event->xreparent.window )) &&
            client->managed && event->xreparent.parent != client->parent && event->xreparent.parent != root) follow_parent( client );
        break;
    case DestroyNotify:
        if ((client = find_client( event->xdestroywindow.window ))) withdraw( client, TRUE );
        break;
    case ClientMessage:
        client_message( &event->xclient );
        break;
    case PropertyNotify:
        property_notify( &event->xproperty );
        break;
    case FocusIn:
        /* Wine focused the host's X window: the keyboard belongs to the program inside */
        if (event->xfocus.detail != NotifyInferior && event->xfocus.detail != NotifyPointer &&
            (client = find_client_by_parent( event->xfocus.window )))
        {
            Window focus;
            int revert;
            /* A queued FocusIn may outlive a switch to another Win32 process.
             * Also leave focus on GTK child widgets instead of moving it back. */
            pXGetInputFocus( display, &focus, &revert );
            if (focus == client->parent) focus_client( client );
        }
        break;
    case ButtonPress:
        TRACE( "button %u on %lx, active %lx\n", event->xbutton.button, event->xbutton.window, active_window );
        pXAllowEvents( display, ReplayPointer, CurrentTime );
        /* Win32 focus can change in another process before its deactivation
         * reaches us. A cached active_window is not enough to suppress a click. */
        if ((client = find_client( event->xbutton.window )))
            push_simple( WEX_WM_ACTIVATE, client->window, !has_modal_dialog( client->window ) );
        break;
    case MotionNotify:
        if (!drag_window) break;
        while (pXCheckTypedEvent( display, MotionNotify, event )) ;   /* only the latest position matters */
        push_point( WEX_WM_DRAG, drag_window, 0, event->xmotion.x_root, event->xmotion.y_root );
        break;
    case ButtonRelease:
        if (drag_window) end_drag( event->xbutton.x_root, event->xbutton.y_root );
        break;
    case KeyPress:
    case KeyRelease:
        key_event( &event->xkey );
        break;
    }
}

static void *wm_loop( void *arg )
{
    struct pollfd fds[2];
    BOOL pending;
    DWORD ended;

    fds[0].fd = ConnectionNumber( display );
    fds[1].fd = wake_pipe[0];
    for (;;)
    {
        pthread_mutex_lock( &x_mutex );
        if (!running) { pthread_mutex_unlock( &x_mutex ); break; }
        while (running && pXPending( display ))
        {
            XEvent event;
            pXNextEvent( display, &event );
            handle_event( &event );
        }
        compose_paint();
        if ((ended = compose_ended())) push_simple( WEX_WM_COMPOSITION, 0, ended );
        pXFlush( display );
        /* Queries made while painting can read events into Xlib's queue. Do
         * not sleep waiting for socket bytes that Xlib has already consumed. */
        pending = pXPending( display ) != 0;
        pthread_mutex_unlock( &x_mutex );

        fds[0].events = fds[1].events = POLLIN;
        if (poll( fds, 2, pending ? 0 : 1000 ) > 0 && (fds[1].revents & POLLIN))
        {
            char buffer[64];
            while (read( wake_pipe[0], buffer, sizeof(buffer) ) > 0) ;
        }
    }
    return NULL;
}

static void set_supported(void)
{
    static const enum atom supported[] =
    {
        NET_SUPPORTED, NET_SUPPORTING_WM_CHECK, NET_WM_NAME, NET_WM_ICON, NET_ACTIVE_WINDOW, NET_CLIENT_LIST,
        NET_CLOSE_WINDOW, NET_FRAME_EXTENTS, NET_REQUEST_FRAME_EXTENTS, NET_WM_STATE, NET_WM_STATE_FULLSCREEN,
        NET_WM_STATE_MAXIMIZED_VERT, NET_WM_STATE_MAXIMIZED_HORZ, NET_WM_STATE_HIDDEN, NET_WM_STATE_ABOVE,
        NET_WM_STATE_FOCUSED, NET_WM_WINDOW_TYPE, NET_WM_WINDOW_TYPE_NORMAL, NET_WM_WINDOW_TYPE_DIALOG,
        NET_WM_WINDOW_TYPE_UTILITY, NET_WM_WINDOW_TYPE_SPLASH, NET_WM_MOVERESIZE, GTK_SHOW_WINDOW_MENU,
    };
    Atom list[ARRAYSIZE(supported) + 1];
    static const char name[] = "WineExplorer";
    unsigned int i, count;

    for (i = 0; i < ARRAYSIZE(supported); i++) list[i] = atoms[supported[i]];
    count = i;
    if (sync_event_base) list[count++] = atoms[NET_WM_SYNC_REQUEST];
    check_window = pXCreateSimpleWindow( display, root, -1, -1, 1, 1, 0, 0, 0 );
    pXChangeProperty( display, check_window, atoms[NET_SUPPORTING_WM_CHECK], XA_WINDOW, 32, PropModeReplace,
                      (unsigned char *)&check_window, 1 );
    pXChangeProperty( display, check_window, atoms[NET_WM_NAME], atoms[UTF8_STRING], 8, PropModeReplace,
                      (const unsigned char *)name, sizeof(name) - 1 );
    pXChangeProperty( display, root, atoms[NET_SUPPORTING_WM_CHECK], XA_WINDOW, 32, PropModeReplace,
                      (unsigned char *)&check_window, 1 );
    pXChangeProperty( display, root, atoms[NET_SUPPORTED], XA_ATOM, 32, PropModeReplace, (unsigned char *)list, count );
    pXDeleteProperty( display, root, atoms[NET_CLIENT_LIST] );
    pXDeleteProperty( display, root, atoms[NET_ACTIVE_WINDOW] );
}

/* windows already on the screen, owners before their transients */
static void scan(void)
{
    Window dummy, owner, *children = NULL;
    unsigned int i, count = 0, pass;
    XWindowAttributes attr;

    if (!pXQueryTree( display, root, &dummy, &dummy, &children, &count )) return;
    for (pass = 0; pass < 2; pass++)
        for (i = 0; i < count; i++)
        {
            if (!pXGetWindowAttributes( display, children[i], &attr ) || attr.map_state != IsViewable) continue;
            if ((pXGetTransientForHint( display, children[i], &owner ) != 0) != (pass == 1)) continue;
            map_request( children[i], TRUE );
        }
    if (children) pXFree( children );
}

NTSTATUS x11_wm_start( void *args )
{
    struct wm_start_params *params = args;

    pthread_once( &load_once, load_library );
    if (!loaded) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    pthread_mutex_lock( &x_mutex );
    if (running) { pthread_mutex_unlock( &x_mutex ); params->err = ERROR_ALREADY_EXISTS; return STATUS_SUCCESS; }
    pthread_mutex_unlock( &x_mutex );
    if (!(display = pXOpenDisplay( NULL ))) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }

    pthread_mutex_lock( &x_mutex );
    root = DefaultRootWindow( display );
    desktop_window = params->desktop;
    focus_window = 0;
    focus_lost = FALSE;
    previous_handler = pXSetErrorHandler( error_handler );
    /* only one client may redirect the root window's children: fails while another window manager runs */
    x_error = 0;
    pXSelectInput( display, root, SubstructureRedirectMask | SubstructureNotifyMask );
    pXSync( display, False );
    if (x_error)
    {
        pthread_mutex_unlock( &x_mutex );
        WARN( "another window manager is running\n" );
        pXCloseDisplay( display );
        display = NULL;
        params->err = ERROR_ALREADY_EXISTS;
        return STATUS_SUCCESS;
    }
    pXInternAtoms( display, (char **)atom_names, ATOM_COUNT, False, atoms );
    sync_event_base = 0;
    if (xsync_loaded)
    {
        int error, major = SYNC_MAJOR_VERSION, minor = SYNC_MINOR_VERSION;
        if (!pXSyncQueryExtension( display, &sync_event_base, &error ) || !pXSyncInitialize( display, &major, &minor ))
            sync_event_base = 0;
    }
    {
        unsigned int i;
        for (i = 0; i < ARRAYSIZE(grab_codes); i++)
            grab_codes[i] = i < shell_key_grab_count ? pXKeysymToKeycode( display, shell_key_grabs[i].keysym ) : 0;
    }
    /* for WEX_WM_REFOCUS: programs' windows are the desktop's children (the compositor adds to this what it needs) */
    if (desktop_window && desktop_window != root) pXSelectInput( display, desktop_window, SubstructureNotifyMask );
    set_supported();
    scan();
    pXSync( display, False );
    pthread_mutex_unlock( &x_mutex );

    if (pipe( wake_pipe ))
    {
        wake_pipe[0] = wake_pipe[1] = -1;
        pXCloseDisplay( display );
        display = NULL;
        params->err = ERROR_NOT_ENOUGH_MEMORY;
        return STATUS_SUCCESS;
    }
    else
    {
        fcntl( wake_pipe[0], F_SETFL, O_NONBLOCK );
        fcntl( wake_pipe[1], F_SETFL, O_NONBLOCK );
    }
    pthread_mutex_lock( &x_mutex );
    running = TRUE;
    pthread_mutex_unlock( &x_mutex );
    pthread_mutex_lock( &queue_mutex );
    queue_stopped = FALSE;
    pthread_mutex_unlock( &queue_mutex );
    if (pthread_create( &loop_thread, NULL, wm_loop, NULL ))
    {
        pthread_mutex_lock( &x_mutex );
        running = FALSE;
        pthread_mutex_unlock( &x_mutex );
        close( wake_pipe[0] ); close( wake_pipe[1] );
        wake_pipe[0] = wake_pipe[1] = -1;
        pXCloseDisplay( display ); display = NULL;
        params->err = ERROR_NOT_ENOUGH_MEMORY;
        return STATUS_SUCCESS;
    }
    TRACE( "managing the display, desktop window %lx\n", desktop_window );
    params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

NTSTATUS x11_wm_next_event( void *args )
{
    struct wm_next_event_params *params = args;

    pthread_mutex_lock( &queue_mutex );
    while (!queue_count && !queue_stopped) pthread_cond_wait( &queue_cond, &queue_mutex );
    if (queue_count)
    {
        params->event = queue[queue_head];
        queue_head = (queue_head + 1) % EVENT_QUEUE;
        queue_count--;
    }
    else
    {
        memset( &params->event, 0, sizeof(params->event) );
        params->event.type = WEX_WM_STOP;
    }
    pthread_mutex_unlock( &queue_mutex );
    params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

/* Starts a shell call on our display; NULL when the window manager does not run. */
static BOOL begin_call( DWORD *err )
{
    pthread_mutex_lock( &x_mutex );
    /* Stop can win the lock after a caller arrives. Check while holding it so
     * a late configure/focus request cannot use the closed X connection. */
    if (!running)
    {
        pthread_mutex_unlock( &x_mutex );
        *err = ERROR_NOT_SUPPORTED;
        return FALSE;
    }
    x_error = 0;
    return TRUE;
}

/* the loop is woken under the lock: stop closes the wake pipe under it */
static void end_call(void)
{
    pXFlush( display );
    wake_loop();
    pthread_mutex_unlock( &x_mutex );
}

NTSTATUS composition_set( void *args )
{
    struct composition_params *params = args;
    if (!begin_call( &params->err ))
    {
        if (!params->enabled) params->err = ERROR_SUCCESS;
        return STATUS_SUCCESS;
    }
    params->err = compose_set( display, root, desktop_window, &x_error, params->enabled, params->slow_ms );
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS composition_get( void *args )
{
    struct composition_params *params = args;
    pthread_mutex_lock( &x_mutex );
    params->enabled = running && compose_enabled();
    params->err = ERROR_SUCCESS;
    pthread_mutex_unlock( &x_mutex );
    if (!params->enabled) params->enabled = wayland_wm_composition();   /* a Wayland session composes too */
    return STATUS_SUCCESS;
}

NTSTATUS composition_shadow( void *args )
{
    struct composition_shadow_params *params = args;
    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = compose_shadow( params->window, params->shadow );
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS composition_corner( void *args )
{
    struct composition_corner_params *params = args;
    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = compose_corner( params->window, params->radius );
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS composition_backdrop( void *args )
{
    struct composition_backdrop_params *params = args;
    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = compose_backdrop( params->window, params->backdrop, params->tint, params->region, params->blend );
    end_call();
    return STATUS_SUCCESS;
}

static NTSTATUS x11_clock( void *args )
{
    struct wm_clock_params *params = args;
    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = compose_clock( (void *)(ULONG_PTR)params->page, (HANDLE)(ULONG_PTR)params->event );
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS composition_thumbs( void *args )
{
    struct composition_thumbs_params *params = args;
    if (!begin_call( &params->err ))
    {
        if (!params->count) params->err = ERROR_SUCCESS;
        return STATUS_SUCCESS;
    }
    params->err = compose_thumbnails( (const struct compose_thumb *)(ULONG_PTR)params->thumbs, params->count );
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS composition_peek( void *args )
{
    struct composition_peek_params *params = args;
    if (!begin_call( &params->err ))
    {
        if (!params->target) params->err = ERROR_SUCCESS;
        return STATUS_SUCCESS;
    }
    params->err = compose_peek( params->target, (const UINT64 *)(ULONG_PTR)params->keep, params->count );
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS x11_wm_manage( void *args )
{
    struct wm_manage_params *params = args;
    struct client *client;
    Window window = params->window, focus;
    int revert;
    RECT *rc = &params->client;

    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = ERROR_SUCCESS;
    if (!(client = find_client( window )))
        params->err = ERROR_INVALID_WINDOW_HANDLE;
    else if (!params->parent)
    {
        remove_client( client );
        pXMapWindow( display, window );
    }
    else
    {
        XWindowChanges changes = { .border_width = 0 };
        /* the save set brings the window back to the root if we go away */
        pXChangeSaveSet( display, window, SetModeInsert );
        pXConfigureWindow( display, window, CWBorderWidth, &changes );
        pXReparentWindow( display, window, params->parent, rc->left, rc->top );
        pXMoveResizeWindow( display, window, rc->left, rc->top, max( 1, rc->right - rc->left ), max( 1, rc->bottom - rc->top ) );
        /* Reparenting moves configure requests away from the root. Keep
         * intercepting them on the host so clients cannot outgrow its frame. */
        pXSelectInput( display, params->parent,
                       compose_event_mask( params->parent, FocusChangeMask | SubstructureRedirectMask ) );
        pXSync( display, False );
        if (x_error == BadMatch)
        {
            /* it shows its parent as its background, and the frame has another depth (a theme with desktop effects) */
            x_error = 0;
            pXSetWindowBackgroundPixmap( display, window, None );
            pXReparentWindow( display, window, params->parent, rc->left, rc->top );
            pXMoveResizeWindow( display, window, rc->left, rc->top, max( 1, rc->right - rc->left ), max( 1, rc->bottom - rc->top ) );
            pXSync( display, False );
        }
        if (x_error)
        {
            /* the host's X window is not on the server yet, or the program's window is gone */
            pXChangeSaveSet( display, window, SetModeDelete );
            params->err = ERROR_INVALID_WINDOW_HANDLE;
        }
        else
        {
            client->managed = TRUE;
            client->parent = params->parent;
            client->screen = params->screen;
            client->place.x = rc->left;
            client->place.y = rc->top;
            grab_input( window, TRUE );
            pXSync( display, False );
            if (x_error) WARN( "input grabs on %lx failed, error %d\n", window, x_error );
            set_wm_state( window, NormalState );
            set_frame_extents( window );
            sync_setup( client );
            sync_request( client );   /* the size the host gave it, answered with its first frame */
            pXMapWindow( display, window );
            send_configure( client );
            update_client_list();
            pXGetInputFocus( display, &focus, &revert );
            if (focus == params->parent) focus_client( client );
            TRACE( "managing %lx in %lx at %s\n", window, params->parent, wine_dbgstr_rect( rc ) );
        }
    }
    end_call();
    return STATUS_SUCCESS;
}

/* Has the program draw its window again, with all windows in it: a window without a background covers it and goes. */
static void redraw_client( const struct client *client, const RECT *rc )
{
    Window cover = pXCreateWindow( display, client->parent, rc->left, rc->top, max( 1, rc->right - rc->left ),
                                   max( 1, rc->bottom - rc->top ), 0, CopyFromParent, InputOutput, CopyFromParent, 0, NULL );
    pXMapWindow( display, cover );
    pXDestroyWindow( display, cover );
}

NTSTATUS x11_wm_configure( void *args )
{
    struct wm_window_params *params = args;
    struct client *client;
    RECT *rc = &params->client;

    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = ERROR_SUCCESS;
    if (!(client = find_client( params->window )) || !client->managed) params->err = ERROR_INVALID_WINDOW_HANDLE;
    else
    {
        BOOL resize = params->screen.right - params->screen.left != client->screen.right - client->screen.left ||
                      params->screen.bottom - params->screen.top != client->screen.bottom - client->screen.top;

        client->screen = params->screen;
        if (resize) sync_request( client );   /* EWMH: before the resize */
        pXMoveResizeWindow( display, client->window, rc->left, rc->top, max( 1, rc->right - rc->left ),
                            max( 1, rc->bottom - rc->top ) );
        /* A frame with another caption or border was painted before this, over the edge of the program's window at its old
         * place, and the X server moves those pixels along (BINT-96). A program that gets another size draws anyway. */
        if (!resize && (rc->left != client->place.x || rc->top != client->place.y)) redraw_client( client, rc );
        client->place.x = rc->left;
        client->place.y = rc->top;
        send_configure( client );
    }
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS x11_wm_set_state( void *args )
{
    struct wm_window_params *params = args;
    struct client *client;
    DWORD states = params->value;
    Atom list[7];
    unsigned int count = 0;

    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = ERROR_SUCCESS;
    if (!(client = find_client( params->window )) || !client->managed) params->err = ERROR_INVALID_WINDOW_HANDLE;
    else
    {
        if (states & WEX_WM_STATE_FULLSCREEN) list[count++] = atoms[NET_WM_STATE_FULLSCREEN];
        if (states & WEX_WM_STATE_MAXIMIZED)
        {
            list[count++] = atoms[NET_WM_STATE_MAXIMIZED_VERT];
            list[count++] = atoms[NET_WM_STATE_MAXIMIZED_HORZ];
        }
        if (states & WEX_WM_STATE_MINIMIZED) list[count++] = atoms[NET_WM_STATE_HIDDEN];
        if (states & WEX_WM_STATE_ABOVE) list[count++] = atoms[NET_WM_STATE_ABOVE];
        if (states & WEX_WM_STATE_FOCUSED) list[count++] = atoms[NET_WM_STATE_FOCUSED];
        if (client->modal) list[count++] = atoms[NET_WM_STATE_MODAL];
        pXChangeProperty( display, client->window, atoms[NET_WM_STATE], XA_ATOM, 32, PropModeReplace,
                          (unsigned char *)list, count );
        set_wm_state( client->window, (states & WEX_WM_STATE_MINIMIZED) ? IconicState : NormalState );
        if (states & WEX_WM_STATE_FOCUSED)
        {
            focus_client( client );
            active_window = client->window;
            pXChangeProperty( display, root, atoms[NET_ACTIVE_WINDOW], XA_WINDOW, 32, PropModeReplace,
                              (unsigned char *)&active_window, 1 );
        }
        else if (active_window == client->window)
        {
            active_window = 0;
            pXChangeProperty( display, root, atoms[NET_ACTIVE_WINDOW], XA_WINDOW, 32, PropModeReplace,
                              (unsigned char *)&active_window, 1 );
        }
    }
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS x11_wm_focus( void *args )
{
    struct wm_window_params *params = args;
    struct client *client;
    XWindowAttributes attrs;

    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = ERROR_SUCCESS;
    compose_active( params->window );
    focus_window = params->window;
    focus_lost = FALSE;
    client = find_client( params->window );
    if (!client) client = find_client_by_parent( params->window );
    if (!pXGetWindowAttributes( display, params->window, &attrs ) || attrs.map_state != IsViewable)
    {
        params->err = ERROR_INVALID_WINDOW_HANDLE;
        focus_lost = TRUE;   /* not there yet: again when something is mapped, which can be another window than this one */
    }
    else if (client) focus_client( client );
    else pXSetInputFocus( display, params->window, RevertToParent, CurrentTime );
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS x11_wm_close( void *args )
{
    struct wm_window_params *params = args;
    struct client *client;

    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = ERROR_SUCCESS;
    if (!(client = find_client( params->window ))) params->err = ERROR_INVALID_WINDOW_HANDLE;
    else if (has_protocol( client->window, atoms[WM_DELETE_WINDOW] )) send_protocol( client->window, atoms[WM_DELETE_WINDOW], 0 );
    else pXKillClient( display, client->window );
    end_call();
    return STATUS_SUCCESS;
}

static void release_client( struct client *client, const RECT *screen )
{
    Window window = client->window;

    pXSelectInput( display, window, compose_event_mask( window, NoEventMask ) );
    if (client->managed)
    {
        grab_input( window, FALSE );
        pXReparentWindow( display, window, root, screen->left, screen->top );
        pXChangeSaveSet( display, window, SetModeDelete );
        pXSelectInput( display, client->parent, compose_event_mask( client->parent, NoEventMask ) );
    }
    else pXMapWindow( display, window );   /* its host was never made: show it as it is */
    remove_client( client );
}

NTSTATUS x11_wm_release( void *args )
{
    struct wm_window_params *params = args;
    struct client *client;

    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = ERROR_SUCCESS;
    if (!(client = find_client( params->window ))) params->err = ERROR_INVALID_WINDOW_HANDLE;
    else
    {
        release_client( client, &params->screen );
        update_client_list();
    }
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS x11_wm_get_title( void *args )
{
    struct wm_get_title_params *params = args;
    XTextProperty text;
    char **list = NULL;
    int count;

    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = ERROR_NOT_FOUND;
    params->title[0] = 0;
    if ((pXGetTextProperty( display, params->window, &text, atoms[NET_WM_NAME] ) && text.nitems) ||
        (pXGetTextProperty( display, params->window, &text, XA_WM_NAME ) && text.nitems))
    {
        if (pXutf8TextPropertyToTextList( display, &text, &list, &count ) >= Success && count > 0 && *list)
        {
            snprintf( params->title, sizeof(params->title), "%s", *list );
            params->err = ERROR_SUCCESS;
        }
        if (list) pXFreeStringList( list );
        pXFree( text.value );
    }
    end_call();
    return STATUS_SUCCESS;
}

NTSTATUS x11_wm_get_icon( void *args )
{
    struct wm_get_icon_params *params = args;
    unsigned long *data, count, pos, best = 0, best_size = 0, size;
    DWORD *pixels = (DWORD *)(ULONG_PTR)params->pixels, i;
    char name[256] = "", class[256] = "";
    XClassHint hint = { 0 };

    params->width = params->height = 0;
    params->file[0] = 0;
    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = ERROR_NOT_FOUND;
    /* width, height, then width * height ARGB pixels, for each size */
    count = get_property( params->window, atoms[NET_WM_ICON], XA_CARDINAL, 1 << 22, &data );
    for (pos = 0; pos + 2 < count; pos += 2 + data[pos] * data[pos + 1])
    {
        if (!data[pos] || !data[pos + 1] || data[pos] > 1024 || data[pos + 1] > 1024 ||
            pos + 2 + data[pos] * data[pos + 1] > count)
            break;
        size = data[pos];
        /* the smallest one at least as large as asked, else the largest */
        if (!best_size || (best_size < params->size ? size > best_size : (size >= params->size && size < best_size)))
        {
            best = pos;
            best_size = size;
        }
    }
    if (best_size)
    {
        params->width = data[best];
        params->height = data[best + 1];
        if (params->width * params->height > params->max) params->err = ERROR_MORE_DATA;
        else
        {
            for (i = 0; i < params->width * params->height; i++) pixels[i] = data[best + 2 + i];
            params->err = ERROR_SUCCESS;
        }
    }
    if (data) pXFree( data );
    if (!best_size && pXGetClassHint( display, params->window, &hint ))
    {
        snprintf( name, sizeof(name), "%s", hint.res_name ? hint.res_name : "" );
        snprintf( class, sizeof(class), "%s", hint.res_class ? hint.res_class : "" );
        if (hint.res_name) pXFree( hint.res_name );
        if (hint.res_class) pXFree( hint.res_class );
    }
    end_call();
    /* xterm and others bring no picture: that of their menu entry */
    if (!best_size && (wex_icon_file( NULL, class, params->size, params->file, sizeof(params->file) ) ||
                       wex_icon_file( NULL, name, params->size, params->file, sizeof(params->file) ))) params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

NTSTATUS x11_wm_stop( void *args )
{
    struct wm_stop_params *params = args;

    params->err = ERROR_SUCCESS;
    if (!running) return STATUS_SUCCESS;
    pthread_mutex_lock( &x_mutex );
    compose_set( display, root, desktop_window, &x_error, FALSE, 0 );
    while (client_count) release_client( &clients[0], &clients[0].screen );
    pXDeleteProperty( display, root, atoms[NET_SUPPORTING_WM_CHECK] );
    pXDeleteProperty( display, root, atoms[NET_CLIENT_LIST] );
    pXDeleteProperty( display, root, atoms[NET_ACTIVE_WINDOW] );
    pXDestroyWindow( display, check_window );
    pXSelectInput( display, root, NoEventMask );
    pXSync( display, False );
    running = FALSE;
    pthread_mutex_unlock( &x_mutex );
    wake_loop();
    pthread_join( loop_thread, NULL );

    pthread_mutex_lock( &queue_mutex );
    queue_stopped = TRUE;
    pthread_cond_broadcast( &queue_cond );
    pthread_mutex_unlock( &queue_mutex );

    pthread_mutex_lock( &x_mutex );
    pXCloseDisplay( display );
    display = NULL;
    close( wake_pipe[0] );
    close( wake_pipe[1] );
    wake_pipe[0] = wake_pipe[1] = -1;
    pthread_mutex_unlock( &x_mutex );
    return STATUS_SUCCESS;
}

#else /* SONAME_LIBX11 */

#define STUB( name, params_type ) \
    NTSTATUS name( void *args ) { ((params_type *)args)->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
STUB( x11_wm_start, struct wm_start_params )
STUB( x11_wm_manage, struct wm_manage_params )
STUB( x11_wm_configure, struct wm_window_params )
STUB( x11_wm_set_state, struct wm_window_params )
STUB( x11_wm_close, struct wm_window_params )
STUB( x11_wm_release, struct wm_window_params )
STUB( x11_wm_get_title, struct wm_get_title_params )
STUB( x11_wm_get_icon, struct wm_get_icon_params )
STUB( x11_wm_stop, struct wm_stop_params )
STUB( x11_wm_focus, struct wm_window_params )
STUB( composition_set, struct composition_params )
STUB( composition_shadow, struct composition_shadow_params )
STUB( composition_corner, struct composition_corner_params )
STUB( composition_backdrop, struct composition_backdrop_params )
STUB( composition_thumbs, struct composition_thumbs_params )
STUB( composition_peek, struct composition_peek_params )
STUB( x11_clock, struct wm_clock_params )
NTSTATUS composition_get( void *args )
{
    struct composition_params *params = args;
    params->enabled = wayland_wm_composition();
    params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

NTSTATUS x11_wm_next_event( void *args )
{
    struct wm_next_event_params *params = args;
    memset( &params->event, 0, sizeof(params->event) );
    params->event.type = WEX_WM_STOP;
    params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

#endif


/* Compatibility exports and selected backend ops share the original locked
 * implementation. Tagged X11 input never masquerades as a Wayland handle. */
static NTSTATUS x11_thumbnails(void *args)
{
    struct wm_thumbnails_params *params = args;
    struct composition_thumbs_params request = { params->x11_thumbs, params->count };
    if (params->backend != WEX_WM_BACKEND_X11) params->err = ERROR_NOT_SUPPORTED;
    else
    {
        composition_thumbs( &request );
        params->err = request.err;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS x11_peek(void *args)
{
    struct wm_peek_params *params = args;
    struct composition_peek_params request = { params->x11_target, params->x11_keep, params->count };
    if (params->backend != WEX_WM_BACKEND_X11) params->err = ERROR_NOT_SUPPORTED;
    else
    {
        composition_peek( &request );
        params->err = request.err;
    }
    return STATUS_SUCCESS;
}

/* Use the legacy calls individually: corner first, backdrop even after a corner
 * error, first error wins. Retain their lock/flush boundaries and inactive-region
 * zeroing. Shadows remain owned by desktop.c and compose's glass-frame policy. */
static NTSTATUS x11_apply_effects(void *args)
{
    struct wm_apply_effects_params *params = args;
    const WEX_WINDOW_EFFECT *effect = &params->effect;
    static const DWORD backdrops[] = { WEX_BACKDROP_NONE, WEX_BACKDROP_BLUR, WEX_BACKDROP_ACRYLIC,
                                       WEX_BACKDROP_MICA, WEX_BACKDROP_GRADIENT };
    struct composition_backdrop_params backdrop = { params->window, 0, effect->tint };

    if (params->backend != WEX_WM_BACKEND_X11 || effect->kind > WEX_EFFECT_GRADIENT)
    {
        params->err = ERROR_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }
    /* one hold of the X lock for the whole set of effects (not one per entry point), so that nothing changes the
     * window between the corner and the backdrop */
    if (!begin_call( &params->err )) return STATUS_SUCCESS;
    params->err = compose_corner( params->window, effect->radius );
    if (effect->materials)
    {
        x_error = 0;   /* an X error of the corner is not the backdrop's */
        backdrop.backdrop = backdrops[effect->kind];
        if (effect->dark) backdrop.backdrop |= WEX_BACKDROP_DARK;
        if (effect->tinted) backdrop.backdrop |= WEX_BACKDROP_TINT;
        TRACE( "window %I64x kind %lu tinted %d blend %#lx.\n", (UINT64)params->window, (unsigned long)effect->kind,
               effect->tinted, (unsigned long)effect->blend );
        if (effect->blend & WEX_BLEND_VALID)
        {
            backdrop.backdrop |= WEX_BACKDROP_BLEND;
            backdrop.blend = effect->blend;
        }
        if (effect->has_region)
        {
            backdrop.backdrop |= WEX_BACKDROP_REGION;
            backdrop.region[0] = effect->region.left;
            backdrop.region[1] = effect->region.top;
            backdrop.region[2] = effect->region.right;
            backdrop.region[3] = effect->region.bottom;
        }
        backdrop.err = compose_backdrop( params->window, backdrop.backdrop, backdrop.tint, backdrop.region, backdrop.blend );
        if (!params->err) params->err = backdrop.err;
    }
    end_call();
    return STATUS_SUCCESS;
}

static NTSTATUS x11_wm_capabilities( void *args )
{
    struct wm_capabilities_params *params = args;

    pthread_mutex_lock( &x_mutex );
    params->backend = WEX_WM_BACKEND_X11;
    params->capabilities = WEX_WM_CAP_X11_PARENT;
    if (running && sync_event_base) params->capabilities |= WEX_WM_CAP_SYNC_SERIAL;
    params->err = ERROR_SUCCESS;
    pthread_mutex_unlock( &x_mutex );
    return STATUS_SUCCESS;
}

const struct wm_backend_ops x11_wm_backend =
{
    WEX_WM_BACKEND_X11, WEX_WM_CAP_X11_PARENT,
    x11_wm_start, x11_wm_next_event, x11_wm_manage, x11_wm_configure,
    x11_wm_set_state, x11_wm_close, x11_wm_release, x11_wm_get_title,
    x11_wm_get_icon, x11_wm_stop, x11_wm_focus, NULL,
    NULL, x11_wm_capabilities, NULL, x11_thumbnails, x11_peek, x11_apply_effects,
    x11_clock
};
