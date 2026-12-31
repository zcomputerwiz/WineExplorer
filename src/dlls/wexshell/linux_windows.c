/*
 * WineExplorer Desktop Environment - windows of Linux programs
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

/* Every window of a program outside our wineserver (native Linux programs, Steam, Proton games) gets a Win32
 * window of ours, the host, and wexhost places the program's X window into the host's client area.  From then on
 * the host is an ordinary window: taskbar button, Alt+Tab, frame and caption from the visual style, z-order,
 * minimize and maximize.  The host passes what happens to it on to the program (size, close, states) and the
 * program's requests (title, icon, size, fullscreen, activation) come back as WEX_WM_EVENTs.
 * The opt-in Wayland lab path instead binds a proxy through wexhost, consumes
 * complete observations separately from requests, and leaves unsupported native
 * decoration/window states unmanaged. See docs/LINUX_WINDOWS.md and WAYLAND_L2.md. */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <ntuser.h>
#include <wexhost.h>
#include <wexwayland.h>

#include "wine/debug.h"
#include "wine/experimental.h"
#include "wine/list.h"
#include "linux_windows.h"
#include "wexres.h"
#include "shellres.h"

#include "module.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define IDT_MANAGE      1
#define MANAGE_RETRIES  40              /* 50 ms each: the host's X window reaches the server with Wine's next flush */
#define ICON_PIXELS     (256 * 256)
#ifndef WM_DPICHANGED
#define WM_DPICHANGED   0x02E0
#endif
#ifndef USER_DEFAULT_SCREEN_DPI
#define USER_DEFAULT_SCREEN_DPI 96
#endif
#ifndef WEX_WAYLAND_SCALE_PROP
#define WEX_WAYLAND_SCALE_PROP L"__wine_wayland_scale_120"
#define WEX_WAYLAND_SCALE_EVENT_MESSAGE L"WineExplorer.WaylandScaleChanged"
#define WEX_WAYLAND_PLACEMENT_SCALE_PROP L"__wex_placement_scale_120"
#define WEX_WAYLAND_PLACED_SCALE_PROP L"__wex_placed_scale_120"
#endif

static const WCHAR host_class[] = L"WineExplorerLinuxWindow";
static const WCHAR events_class[] = L"WineExplorerLinuxWindows";
static const WCHAR whole_window_prop[] = L"__wine_x11_whole_window";

struct linux_window
{
    struct list entry;
    UINT64 window;          /* the program's X window */
    HWND   host;
    BOOL   managed;         /* placed into the host */
    BOOL   reconciling, state_pending;
    BOOL   interactive, geometry_pending, scale_hold;   /* scale_hold: a scale change owns the placement for now */
    RECT   requested_geometry, observed_geometry;
    DWORD  geometry_requested_at;
    DWORD  observed_states, requested_states;
    UINT64 owner;
    BOOL   gone;            /* the program let it go: nothing to release */
    int    retries;
    DWORD  window_type;
    DWORD  flags;
    DWORD  initial_states;
    SIZE   min_size, max_size;
    BOOL   fullscreen;
    HMONITOR asked_monitor;   /* the monitor the program named in the full-screen request being applied, or NULL */
    UINT_PTR saved_scale;     /* the scale saved_rect was made for (WEX_WAYLAND_PLACEMENT_SCALE_PROP), 0 when it had none */
    BOOL   full_on_asked;     /* it is full screen on a monitor it named: a maximized window goes back to its own */
    BOOL   born_fullscreen;   /* the native was full screen before it had a host (BINT-26): it has no windowed rectangle yet */
    BOOL   born_maximized;    /* the same for a native that was maximized before it had a host */
    BOOL   first_state;       /* no state has been applied yet: a minimize now is the hand-over of one asked for before the first map (BINT-34) */
    LONG   saved_style;
    RECT   saved_rect;
    HICON  icon, small_icon;
    UINT   dpi;
    SIZE   margins;         /* what the frame added to the client area when the window was last neither minimized nor maximized */
    UINT   margins_scale;   /* and the scale it had then */
    BOOL   iconic;          /* minimized since */
    SIZE   intended;        /* client size in 96-DPI units, as placed by the program, the user or the shell */
    BOOL   sizing_internal; /* the frame follows a snapped answer or a DPI change: not a new intended size */
    RECT   observed_at_request; /* the observation when the pending request was made (a stale answer, RESNAP R2) */
    BOOL   zoomed;          /* maximized at the last configure_host: the next size is a restore's (RESNAP, review) */
    DWORD  answered;        /* the newest group serial the compositor has tagged an answer with (D6) */
};

#define WM_POPUPSYSTEMMENU 0x0313   /* undocumented: what the taskbar sends to show a window's system menu */

static struct list windows = LIST_INIT( windows );
static HWND events_hwnd;
static HWINEVENTHOOK foreground_hook;
/* What the running backend lets the shell do (WexWmGetCapabilities), 0 until it runs. WEX_WM_CAP_X11_PARENT: the shell
 * puts the program's X window into the host and places it (X11). WEX_WM_CAP_OBSERVE: the compositor owns the native
 * toplevel, the shell observes it and frames it (Wayland). */
static DWORD wm_caps;
static UINT wayland_scale_message;
#define WM_LINUX_FOREGROUND (WM_APP + 91)

/* a program moving or sizing its window from its own title bar (WEX_WM_MOVERESIZE) */
static struct
{
    struct linux_window *lw;
    DWORD direction;        /* 0-7 edges from the top-left corner clockwise, 8 move */
    POINT start;
    RECT  rect;
} drag;

static struct linux_window *find_window( UINT64 window )
{
    struct linux_window *lw;
    LIST_FOR_EACH_ENTRY( lw, &windows, struct linux_window, entry ) if (lw->window == window) return lw;
    return NULL;
}

/* Give back a native window the shell does not host: a parented X window is shown without a frame, an observed
 * toplevel stays the compositor's. */
static void release_native( UINT64 window )
{
    if (wm_caps & WEX_WM_CAP_X11_PARENT) WexWmManage( window, 0, NULL, NULL );
    else WexWmRelease( window, NULL );
}

static void destroy_host( struct linux_window *lw )
{
    struct linux_window *child;

    /* DestroyWindow also destroys same-thread owned windows. Native children
     * have independent lifetimes: detach their proxies before removing a frame,
     * even if the compositor's parent-change observation is still queued. Keep
     * the native owner ID so a returning owner proxy can be linked again. */
    if (wm_caps & WEX_WM_CAP_OBSERVE)
        LIST_FOR_EACH_ENTRY( child, &windows, struct linux_window, entry )
            if (child != lw && GetWindow( child->host, GW_OWNER ) == lw->host)
                SetWindowLongPtrW( child->host, GWLP_HWNDPARENT, 0 );
    DestroyWindow( lw->host );
}

static void host_style( const struct linux_window *lw, BOOL owned, DWORD *style, DWORD *ex_style )
{
    *ex_style = 0;
    if (lw->window_type == WEX_WM_TYPE_SPLASH) *style = WS_POPUP;
    /* the program draws its title bar; the window menu, minimize and maximize still work through the host */
    else if (lw->flags & WEX_WM_NO_BORDER) *style = WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    else if (lw->window_type == WEX_WM_TYPE_DIALOG) *style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
    else if (lw->window_type == WEX_WM_TYPE_UTILITY)
    {
        *style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME;
        *ex_style = WS_EX_TOOLWINDOW;
    }
    else *style = WS_OVERLAPPEDWINDOW;

    if (lw->min_size.cx && lw->min_size.cx == lw->max_size.cx && lw->min_size.cy == lw->max_size.cy)
        *style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    /* a program's own main window gets a taskbar button even without a frame (Steam draws its own) */
    if (lw->window_type == WEX_WM_TYPE_SPLASH) *ex_style |= WS_EX_TOOLWINDOW;
    else if (!owned && (*style & WS_POPUP)) *ex_style |= WS_EX_APPWINDOW;
}

/* The host's client area, relative to the host's X window and on the screen.  In the virtual desktop Wine draws
 * the frame itself, so the X window covers the whole window rectangle. */
static void client_geometry( const struct linux_window *lw, RECT *client, RECT *screen )
{
    RECT window, rc;
    POINT origin = { 0, 0 };

    GetWindowRect( lw->host, &window );
    GetClientRect( lw->host, &rc );
    ClientToScreen( lw->host, &origin );
    SetRect( screen, origin.x, origin.y, origin.x + rc.right, origin.y + rc.bottom );
    *client = *screen;
    OffsetRect( client, -window.left, -window.top );
}

/* The frame around a client rectangle. With per-monitor DPI on, the host's own margins: AdjustWindowRectEx takes the
 * thread's DPI and AdjustWindowRectExForDpi the window's, while Wine draws the frame with the same metrics at every DPI,
 * so after a scale change every observation moved the frame by the difference and the native window crept (B231). */
static void host_frame_rect( HWND host, RECT *rect, DWORD style, DWORD ex_style )
{
    RECT window, client;
    POINT origin = { 0, 0 };

    if (wex_dpi_switch() && host && GetWindowRect( host, &window ) && GetClientRect( host, &client ) &&
        client.right > 0 && client.bottom > 0 && ClientToScreen( host, &origin ))
    {
        rect->left -= origin.x - window.left;
        rect->top -= origin.y - window.top;
        rect->right += window.right - (origin.x + client.right);
        rect->bottom += window.bottom - (origin.y + client.bottom);
        return;
    }
    AdjustWindowRectEx( rect, style, FALSE, ex_style );
}

static void send_states( struct linux_window *lw, BOOL focused )
{
    DWORD states = 0;

    if (wm_caps & WEX_WM_CAP_OBSERVE)
    {
        if (lw->reconciling) return;
        states = IsIconic(lw->host) ? WEX_WM_STATE_MINIMIZED : 0;
        if ((lw->state_pending ? lw->requested_states : lw->observed_states) == states) return;
        lw->requested_states = states;
        lw->state_pending = TRUE;
        TRACE("host %p request states %#lx observed %#lx\n", lw->host, states, lw->observed_states);
        /* An active hosted group already follows the Wine frame's minimize /
         * restore through the driver. Sending the same operation on the bridge's
         * independent connection can arrive after a newer native-side change. */
        if ((ULONG_PTR)GetPropW(lw->host,WEX_WAYLAND_GROUP_PROP) != WEX_WAYLAND_GROUP_ACTIVE &&
            WexWmSetState(lw->window,states)) lw->state_pending = FALSE;
        return;
    }

    if (IsIconic( lw->host )) states |= WEX_WM_STATE_MINIMIZED;
    else if (lw->fullscreen) states |= WEX_WM_STATE_FULLSCREEN;
    else if (IsZoomed( lw->host )) states |= WEX_WM_STATE_MAXIMIZED;
    if (GetWindowLongW( lw->host, GWL_EXSTYLE ) & WS_EX_TOPMOST) states |= WEX_WM_STATE_ABOVE;
    if (focused) states |= WEX_WM_STATE_FOCUSED;
    WexWmSetState( lw->window, states );
}

static void update_title( struct linux_window *lw )
{
    WCHAR title[512];
    if (!WexWmGetTitle( lw->window, title, ARRAY_SIZE(title) )) SetWindowTextW( lw->host, title );
}

static HICON create_icon( const DWORD *pixels, DWORD width, DWORD height )
{
    BITMAPINFO info = { { sizeof(BITMAPINFOHEADER) } };
    ICONINFO icon = { TRUE };
    HICON ret = NULL;
    void *bits;

    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -(LONG)height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    if (!(icon.hbmColor = CreateDIBSection( NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0 ))) return NULL;
    memcpy( bits, pixels, width * height * 4 );   /* _NET_WM_ICON is ARGB, as a 32-bit icon with alpha */
    if ((icon.hbmMask = CreateBitmap( width, height, 1, 1, NULL ))) ret = CreateIconIndirect( &icon );
    DeleteObject( icon.hbmColor );
    if (icon.hbmMask) DeleteObject( icon.hbmMask );
    return ret;
}

/* the icon of a Linux program's window (window) or of a window of another Wine process (hwnd) */
static HICON get_icon( HWND hwnd, UINT64 window, DWORD size )
{
    WEX_ICON icon = { malloc( ICON_PIXELS * sizeof(DWORD) ), ICON_PIXELS };
    HICON ret = NULL;

    if (icon.pixels && !WexWmGetIcon( hwnd, window, size, &icon ))
        ret = icon.width ? create_icon( icon.pixels, icon.width, icon.height ) : wexres_unix_icon( icon.file, size );
    free( icon.pixels );
    return ret;
}

HICON linux_windows_copy_icon( HWND hwnd, DWORD size )
{
    return get_icon( hwnd, 0, size );
}

static void update_icon( struct linux_window *lw )
{
    int big_cx = (wex_dpi_switch() && lw->dpi) ? GetSystemMetricsForDpi( SM_CXICON, lw->dpi ) : GetSystemMetrics( SM_CXICON );
    int small_cx = (wex_dpi_switch() && lw->dpi) ? GetSystemMetricsForDpi( SM_CXSMICON, lw->dpi ) : GetSystemMetrics( SM_CXSMICON );
    HICON icon = get_icon( NULL, lw->window, big_cx );
    HICON small_icon = get_icon( NULL, lw->window, small_cx );

    /* like a Windows program without an icon: the generic program icon (shell32 resource 3) */
    if (!icon) icon = shellres_icon( 3, big_cx );
    if (!small_icon) small_icon = shellres_icon( 3, small_cx );

    SendMessageW( lw->host, WM_SETICON, ICON_BIG, (LPARAM)icon );
    SendMessageW( lw->host, WM_SETICON, ICON_SMALL, (LPARAM)small_icon );
    if (lw->icon) DestroyIcon( lw->icon );
    if (lw->small_icon) DestroyIcon( lw->small_icon );
    lw->icon = icon;
    lw->small_icon = small_icon;
}

/* A window that fills its monitor: maximized or full screen. A full-screen host is a popup that is not zoomed, so the
 * zoomed test alone took its monitor-sized rectangle for a size the user chose (BINT-23, S3). */
static BOOL fills_output( const struct linux_window *lw )
{
    return lw->fullscreen || IsZoomed( lw->host );
}

/* The rectangle a window gets that was made with CW_USEDEFAULT (win32u): a cascade position on the monitor's work area, and 3/4
 * of the work area's size less the offset of that position. What a native that was full screen or maximized before it had a
 * host leaves to: it never had a window of its own (BINT-26) */
static void default_window_rect( HWND host, RECT *rect )
{
    MONITORINFO monitor = { sizeof(monitor) };
    int step = GetSystemMetrics( SM_CYCAPTION ) + GetSystemMetrics( SM_CYSIZEFRAME );

    GetMonitorInfoW( MonitorFromWindow( host, MONITOR_DEFAULTTONEAREST ), &monitor );
    SetRect( rect, monitor.rcWork.left + step, monitor.rcWork.top + step, 0, 0 );
    rect->right = rect->left + (monitor.rcWork.right - monitor.rcWork.left) * 3 / 4 - step;
    rect->bottom = rect->top + (monitor.rcWork.bottom - monitor.rcWork.top) * 3 / 4 - step;
}

static struct linux_window *host_window( HWND hwnd );
extern void tray_shell_hook( WPARAM code, HWND hwnd );   /* systray.c */

static void set_fullscreen( struct linux_window *lw, BOOL fullscreen )
{
    MONITORINFO info = { sizeof(info) };
    HMONITOR monitor = lw->asked_monitor;

    lw->asked_monitor = NULL;
    TRACE( "host %p full screen %d (now %d, zoomed %d) monitor %p\n", lw->host, fullscreen, lw->fullscreen, IsZoomed( lw->host ), monitor );
    if (fullscreen && lw->fullscreen && monitor && monitor != MonitorFromWindow( lw->host, MONITOR_DEFAULTTONEAREST ) &&
        GetMonitorInfoW( monitor, &info ))
    {
        /* full screen already, and the program wants it on another monitor */
        lw->full_on_asked = TRUE;
        SetWindowPos( lw->host, NULL, info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
                      info.rcMonitor.bottom - info.rcMonitor.top, SWP_NOZORDER | SWP_NOACTIVATE );
    }
    if (fullscreen == lw->fullscreen) return;
    if (fullscreen)
    {
        /* a maximized window stays maximized (it keeps WS_MAXIMIZE, as a program's own full screen does) and leaves to its
         * maximized rectangle: restoring it first and maximizing again on the way back are layouts the frame would be asked
         * for and never reach, BINT-24 */
        if (IsIconic( lw->host )) ShowWindow( lw->host, SW_RESTORE );
        GetWindowRect( lw->host, &lw->saved_rect );
        lw->saved_style = GetWindowLongW( lw->host, GWL_STYLE );
        lw->saved_scale = (UINT_PTR)GetPropW( lw->host, WEX_WAYLAND_PLACEMENT_SCALE_PROP );
        if (lw->born_fullscreen)
        {
            /* the host was made at the native's full-screen size: leaving has no windowed rectangle to go back to, so the
             * CW_USEDEFAULT rule of win32u: a cascade position on the monitor's work area, and 3/4 of the work area's
             * size less the offset of that position (BINT-26) */
            lw->born_fullscreen = FALSE;
            default_window_rect( lw->host, &lw->saved_rect );
        }
        if (!(lw->full_on_asked = monitor && GetMonitorInfoW( monitor, &info )))
            GetMonitorInfoW( MonitorFromWindow( lw->host, MONITOR_DEFAULTTONEAREST ), &info );
        lw->fullscreen = TRUE; SetPropW( lw->host, WEX_FULLSCREEN_HOST_PROP, (HANDLE)1 );   /* wexhost leaves SC_RESTORE and SC_MAXIMIZE to the shell */
        SetWindowLongW( lw->host, GWL_STYLE, (lw->saved_style & ~(WS_CAPTION | WS_THICKFRAME)) | WS_POPUP );
        /* Windows keeps a full screen window above the taskbar by taking the taskbar's topmost status away (systray.c,
         * update_fullscreen_app), not by making the window topmost: a program the user switches to, and the topmost windows of
         * other programs, stay above a non-topmost full screen window (BINT-32). A window that was topmost stays so. */
        SetWindowPos( lw->host, HWND_TOP, info.rcMonitor.left, info.rcMonitor.top,
                      info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top,
                      SWP_FRAMECHANGED );
    }
    else
    {
        RECT rect = lw->saved_rect;

        lw->fullscreen = FALSE; RemovePropW( lw->host, WEX_FULLSCREEN_HOST_PROP );
        /* a scale that came while it was full screen (another monitor's, BINT-125) was taken note of and changed nothing
         * (scale_window_inner); the rectangle it goes back to is still the one for the scale from before. With per-monitor DPI
         * WM_DPICHANGED has converted it. */
        if (lw->saved_scale && !wex_dpi_switch()) SetPropW( lw->host, WEX_WAYLAND_PLACEMENT_SCALE_PROP, (HANDLE)lw->saved_scale );
        SetWindowLongW( lw->host, GWL_STYLE, lw->saved_style );
        if (lw->saved_style & WS_MAXIMIZE)
        {
            /* it was maximized: back to the work area as it is now, not as it was (a taskbar that moved, another monitor),
             * with the frame border a maximized window overhangs it by, if it has a frame */
            GetMonitorInfoW( lw->full_on_asked ? MonitorFromRect( &lw->saved_rect, MONITOR_DEFAULTTONEAREST )
                                               : MonitorFromWindow( lw->host, MONITOR_DEFAULTTONEAREST ), &info );
            rect = info.rcWork;
            if (!(lw->flags & WEX_WM_NO_BORDER)) InflateRect( &rect, GetSystemMetrics( SM_CXSIZEFRAME ), GetSystemMetrics( SM_CYSIZEFRAME ) );
        }
        /* the z-order is as it was: full screen changed no topmost state (a native that was above stays above) */
        SetWindowPos( lw->host, NULL, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                      SWP_FRAMECHANGED | SWP_NOZORDER );
    }
    /* maximized over the whole monitor it covers the same before and after, and win32u tells nobody (HSHELL_FULLSCREENENTER) */
    if (lw->saved_style & WS_MAXIMIZE) tray_shell_hook( fullscreen ? 53 : 54, lw->host );
}

BOOL wex_window_covers_monitor( HWND hwnd, BOOL exact, HMONITOR *ret )
{
    MONITORINFO info = { sizeof(info) };
    HMONITOR monitor = MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST );
    RECT rect;

    if (ret) *ret = monitor;
    if (GetWindowLongW( hwnd, GWL_STYLE ) & WS_CAPTION) return FALSE;
    /* a Linux program that draws its own frame, maximized while the taskbar hides itself: not full screen (BINT-128) */
    if (IsZoomed( hwnd ) && host_window( hwnd ) && !GetPropW( hwnd, WEX_FULLSCREEN_HOST_PROP )) return FALSE;
    if (!GetWindowRect( hwnd, &rect ) || !GetMonitorInfoW( monitor, &info )) return FALSE;
    if (exact) return EqualRect( &rect, &info.rcMonitor );
    return rect.left <= info.rcMonitor.left && rect.top <= info.rcMonitor.top &&
           rect.right >= info.rcMonitor.right && rect.bottom >= info.rcMonitor.bottom;
}

static void apply_state( struct linux_window *lw, DWORD state, BOOL on )
{
    /* the born flag is for the first state applied after the adoption only: a native that gave up maximized before it
     * never sends one, and a later maximize (hours on, the window moved) must keep its own normal rectangle */
    BOOL born = lw->born_maximized;
    /* a born-minimized host is never the foreground window; a client's own minimize of an active window is not a
     * hand-over, and activation must pass to the next window as for any minimize (SW_MINIMIZE) */
    BOOL born_min = lw->first_state && state == WEX_WM_STATE_MINIMIZED && on && GetForegroundWindow() != lw->host;

    lw->first_state = FALSE;

    lw->born_maximized = FALSE;
    TRACE( "host %p state %#lx %d (full screen %d zoomed %d born max %d)\n", lw->host, state, on, lw->fullscreen, IsZoomed( lw->host ), born );
    switch (state)
    {
    case WEX_WM_STATE_FULLSCREEN:
        set_fullscreen( lw, on );
        break;
    case WEX_WM_STATE_MAXIMIZED:
        if (lw->fullscreen) break;
        if (on && born)
        {
            /* a window made maximized has its normal rectangle only in name: the default one (CW_USEDEFAULT), as a program
             * started with SW_SHOWMAXIMIZED has, so that restoring it gives a window of its own (BINT-26 follow-up) */
            WINDOWPLACEMENT placement = { sizeof(placement) };

            /* maximized first, then the normal rectangle is stored: setting it first would move the window there for one
             * layout transaction that nothing answers */
            ShowWindow( lw->host, SW_MAXIMIZE );
            GetWindowPlacement( lw->host, &placement );
            default_window_rect( lw->host, &placement.rcNormalPosition );
            placement.showCmd = SW_SHOWMAXIMIZED;
            SetWindowPlacement( lw->host, &placement );
            break;
        }
        ShowWindow( lw->host, on ? SW_MAXIMIZE : SW_RESTORE );
        break;
    case WEX_WM_STATE_MINIMIZED:
        /* a born-minimized native (BINT-34) is minimized as start /min and a Run: Minimized shortcut do, without
         * activation: no Windows program that asks for it leaves the foreground to another window otherwise */
        ShowWindow( lw->host, on ? (born_min ? SW_SHOWMINNOACTIVE : SW_MINIMIZE) : SW_RESTORE );
        break;
    case WEX_WM_STATE_ABOVE:
        SetWindowPos( lw->host, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
        break;
    }
}

static BOOL has_state( struct linux_window *lw, DWORD state )
{
    switch (state)
    {
    case WEX_WM_STATE_FULLSCREEN: return lw->fullscreen;
    case WEX_WM_STATE_MAXIMIZED: return IsZoomed( lw->host );
    case WEX_WM_STATE_MINIMIZED: return IsIconic( lw->host );
    case WEX_WM_STATE_ABOVE: return !!(GetWindowLongW( lw->host, GWL_EXSTYLE ) & WS_EX_TOPMOST);
    }
    return FALSE;
}

static void manage( struct linux_window *lw )
{
    RECT client, screen;
    DWORD state;

    client_geometry( lw, &client, &screen );
    if (!WexWmBindHost( lw->window, lw->host, &client, &screen ))
    {
        lw->managed = TRUE;
        if (wm_caps & WEX_WM_CAP_OBSERVE)
        {
            /* observations are not state requests; but a native that was full screen before it had a host (foot
             * --fullscreen, BINT-26) is hosted full screen: the compositor hands the state over with the group */
            /* the full screen itself is not applied here: the compositor hands the state over with the group, after the
             * first layout (its adoption) has ended, and set_fullscreen applies it then */
            if (lw->initial_states & WEX_WM_STATE_FULLSCREEN) lw->born_fullscreen = TRUE;
            return;
        }
        for (state = WEX_WM_STATE_FULLSCREEN; state <= WEX_WM_STATE_ABOVE; state <<= 1)
            if (lw->initial_states & state) apply_state( lw, state, TRUE );
        send_states( lw, GetForegroundWindow() == lw->host );
        return;
    }
    if (++lw->retries < MANAGE_RETRIES)
    {
        SetTimer( lw->host, IDT_MANAGE, 50, NULL );
        return;
    }
    ERR( "could not place window %I64x into %p, showing it without a frame\n", lw->window, lw->host );
    release_native( lw->window );
    lw->gone = TRUE;
    destroy_host( lw );
}

/* Applications may center a dialog using stale client geometry, or request a
 * size larger than the desktop. Keep automatic placement inside the owner's
 * monitor work area, including the themed frame and excluding the taskbar. */
static void fit_dialog( const struct linux_window *lw, HWND owner, DWORD style, DWORD ex_style, RECT *rect )
{
    MONITORINFO monitor = { sizeof(monitor) };
    RECT anchor = *rect, minimum = { 0, 0, lw->min_size.cx, lw->min_size.cy };
    int width = rect->right - rect->left, height = rect->bottom - rect->top;

    if (!owner && lw->window_type != WEX_WM_TYPE_DIALOG) return;
    if (owner) GetWindowRect( owner, &anchor );
    if (!GetMonitorInfoW( MonitorFromRect( &anchor, MONITOR_DEFAULTTONEAREST ), &monitor )) return;
    AdjustWindowRectEx( &minimum, style, FALSE, ex_style );
    if (style & WS_THICKFRAME)
    {
        width = min( width, max( minimum.right - minimum.left, monitor.rcWork.right - monitor.rcWork.left ) );
        height = min( height, max( minimum.bottom - minimum.top, monitor.rcWork.bottom - monitor.rcWork.top ) );
    }
    /* If the minimum size exceeds the work area, preserve it and keep the
     * caption reachable rather than centering part of it above the screen. */
    rect->left = max( monitor.rcWork.left, min( rect->left, monitor.rcWork.right - width ) );
    rect->top = max( monitor.rcWork.top, min( rect->top, monitor.rcWork.bottom - height ) );
    rect->right = rect->left + width;
    rect->bottom = rect->top + height;
}

/* The client size a scale conversion starts from (scale_window_inner), in device-independent units. Seeded when the
 * host is placed around the client it observed, and again when the user resizes: a native client that snaps its own
 * size (a terminal) can re-snap before the first conversion, and that size is then not what the window was meant to
 * have (BINT-2: foot 240x169 -> 267x165 converted to 409x282 instead of 368x288). */
static void keep_dip_client( HWND hwnd, int cx, int cy )
{
    if (cx > 0 && cy > 0 && cx < 65536 && cy < 65536)
        SetPropW( hwnd, L"__wex_dip_client", (HANDLE)(ULONG_PTR)MAKELONG( cx, cy ) );
}

static UINT applied_scale;   /* the scale the shell's placements are converted to (defined with the conversions) */

/* The linux_window a window is the host of, NULL for any other window (its GWLP_USERDATA is someone else's) */
static struct linux_window *host_window( HWND hwnd )
{
    WCHAR class[64];

    if (!hwnd || !GetClassNameW( hwnd, class, ARRAY_SIZE(class) ) || wcscmp( class, host_class )) return NULL;
    return (struct linux_window *)GetWindowLongPtrW( hwnd, GWLP_USERDATA );
}

/* A SetWindowPos of the shell's own that is not a new intended size (sizing_internal), nesting safely: the previous value
 * is put back, so a nested internal call cannot clear an outer one (review N1) */
static BOOL internal_begin( struct linux_window *lw, BOOL internal )
{
    BOOL previous;

    if (!lw) return FALSE;
    previous = lw->sizing_internal;
    lw->sizing_internal = internal;
    return previous;
}

static void internal_end( struct linux_window *lw, BOOL previous )
{
    if (lw) lw->sizing_internal = previous;
}

/* One snap (D6 follow-up 3, the RESNAP rule): a native client that snaps its size (a terminal fitting whole cells)
 * answers a size with one this near it, on both axes at once (a terminal snaps both; a change beyond one snap on either
 * axis is a resize, columns added). percent: 15, the tolerance of scale_window_inner (BINT-2) and of RESNAP; 20 for
 * scale_answer, whose answer to a scale conversion carries the conversion's own rounding as well as the snap (B213). */
static BOOL wex_within_snap( int want_w, int want_h, int got_w, int got_h, int percent )
{
    return abs( got_w - want_w ) <= max( 24, want_w * percent / 100 ) &&
           abs( got_h - want_h ) <= max( 24, want_h * percent / 100 );
}

/* The scale a window's client size is converted with to device-independent units: its DPI with per-monitor DPI on;
 * otherwise (GetDpiForWindow stays 96 then, at any output scale) the scale its placement was last converted to, as
 * scale_window_inner reads it, or the shell's applied scale. */
static UINT window_scale120( const struct linux_window *lw )
{
    UINT placed;

    if (wex_dpi_switch() && lw->dpi) return MulDiv( lw->dpi, 120, USER_DEFAULT_SCREEN_DPI );
    if ((placed = (ULONG_PTR)GetPropW( lw->host, WEX_WAYLAND_PLACEMENT_SCALE_PROP ))) return placed;
    return applied_scale ? applied_scale : 120;
}

/* The window's intended client size, from its client size in pixels, into both stores: lw->intended (96-DPI units at
 * the window's DPI, WM_DPICHANGED with per-monitor DPI on) and __wex_dip_client (120ths of the window's scale,
 * scale_window_inner), so a size that becomes the intent becomes it in both modes. Merging the two stores is a later
 * cleanup (WAYLAND_SCALE_TRANSACTION.md, follow-up 3). */
static void set_intended( struct linux_window *lw, int cx, int cy )
{
    UINT scale = window_scale120( lw );

    if (cx <= 0 || cy <= 0) return;
    if (lw->dpi)
    {
        lw->intended.cx = MulDiv( cx, USER_DEFAULT_SCREEN_DPI, lw->dpi );
        lw->intended.cy = MulDiv( cy, USER_DEFAULT_SCREEN_DPI, lw->dpi );
    }
    keep_dip_client( lw->host, MulDiv( cx, 120, scale ), MulDiv( cy, 120, scale ) );
}

/* The window's intended client size in pixels at its scale now (FALSE: none yet) */
static BOOL intended_pixels( const struct linux_window *lw, int *cx, int *cy )
{
    ULONG_PTR kept = (ULONG_PTR)GetPropW( lw->host, L"__wex_dip_client" );
    UINT scale = window_scale120( lw );

    if (!kept) return FALSE;
    *cx = MulDiv( LOWORD( kept ), scale, 120 );
    *cy = MulDiv( HIWORD( kept ), scale, 120 );
    return *cx > 0 && *cy > 0;
}

/* The new host's first placement. An observed toplevel is already on the screen: the frame goes around its client
 * area (the event being handled, mapped again against the new host's margins), and that size is the client's intended
 * size. A parented X window gets a client surface instead. */
static void map_place( struct linux_window *lw, DWORD style, DWORD ex_style )
{
    WEX_WM_EVENT mapped;

    if ((wm_caps & WEX_WM_CAP_OBSERVE) && !WexWmGetEvent( lw->window, &mapped ))
    {
        RECT rect;

        lw->observed_geometry = mapped.rect;
        lw->min_size = mapped.min_size; lw->max_size = mapped.max_size;
        rect = mapped.rect;
        host_frame_rect(lw->host,&rect,style,ex_style);
        SetWindowPos(lw->host,NULL,rect.left,rect.top,rect.right-rect.left,rect.bottom-rect.top,
                     SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
        /* the size the client was created with is its intended size until it, the user or a program resizes it */
        set_intended( lw, mapped.rect.right - mapped.rect.left, mapped.rect.bottom - mapped.rect.top );
    }
    /* Wine paints the host's surface with IncludeInferiors, over the program's window.  A client surface
     * (format -1, as for Vulkan) keeps the client area out of the host's surface, as for OpenGL windows.
     * SendMessageTimeout, because SendMessage within a thread calls the window procedure from user32 directly
     * and only win32u handles Wine's internal messages. */
    if (wm_caps & WEX_WM_CAP_X11_PARENT)
        SendMessageTimeoutW( lw->host, WM_WINE_SETPIXELFORMAT, (WPARAM)-1, TRUE, SMTO_NORMAL, 1000, NULL );
}

/* Bind an observed toplevel to its new host before the host is shown (owned hosts especially), and give the host's
 * native children their owner. A parented X window is bound by manage(), after ShowWindow. FALSE: the host is gone. */
static BOOL map_bind( struct linux_window *lw )
{
    struct linux_window *child;
    DWORD err;

    if (!(wm_caps & WEX_WM_CAP_OBSERVE)) return TRUE;
    err = WexWmBindHost(lw->window,lw->host,NULL,NULL);
    if (err != ERROR_SUCCESS && err != ERROR_IO_PENDING)
    {
        WARN("native %I64x initial host binding failed: %lu\n",lw->window,err);
        lw->gone = TRUE;
        WexWmRelease(lw->window,NULL);
        destroy_host(lw);
        return FALSE;
    }
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    if (!(lw->flags & WEX_WM_NO_BORDER))
        SetPropW(lw->host,WEX_WAYLAND_RESIZE_ENABLE_PROP,(HANDLE)1);
#endif
    LIST_FOR_EACH_ENTRY(child,&windows,struct linux_window,entry)
        if (child != lw && child->owner == lw->window)
            SetWindowLongPtrW(child->host,GWLP_HWNDPARENT,(LONG_PTR)lw->host);
    return TRUE;
}

static void map_window( const WEX_WM_EVENT *event )
{
    struct linux_window *lw, *owner = event->owner ? find_window( event->owner ) : NULL;
    DWORD style, ex_style;
    RECT rect = event->rect, work;
    int x, y, width, height;

    TRACE("native %I64x flags %#lx states %#lx geometry %s\n",event->window,event->flags,
          event->states,wine_dbgstr_rect(&event->rect));

    if ((wm_caps & WEX_WM_CAP_OBSERVE) && !(event->flags & WEX_WM_NO_BORDER) &&
        (event->states & WEX_WM_STATE_MINIMIZED)) return;

    if (find_window( event->window ) || !(lw = calloc( 1, sizeof(*lw) ))) return;
    lw->window = event->window;
    lw->window_type = event->window_type;
    lw->flags = event->flags;
    lw->initial_states = event->states;
    lw->first_state = !!(wm_caps & WEX_WM_CAP_OBSERVE);
    /* a native that was maximized before it had a host (BINT-26 follow-up). The compositor clears the native's own state when
     * it adopts it and hands it over as a state request, so the first observation already lacks MAXIMIZED: the flag stays
     * until that request is applied (a native that gave maximized up before the adoption would be maximized to the default
     * rectangle as well: no hand-over comes, and the flag only matters when the host is first maximized) */
    if ((wm_caps & WEX_WM_CAP_OBSERVE) && (event->states & WEX_WM_STATE_MAXIMIZED) && !(event->states & WEX_WM_STATE_FULLSCREEN))
        lw->born_maximized = TRUE;
    lw->observed_states = event->states & WEX_WM_STATE_MINIMIZED;
    lw->observed_geometry = event->rect;
    lw->owner = event->owner;
    lw->min_size = event->min_size;
    lw->max_size = event->max_size;
    host_style( lw, owner != NULL, &style, &ex_style );
    if ((wm_caps & WEX_WM_CAP_OBSERVE) && (lw->flags & WEX_WM_NO_BORDER)) style &= ~WS_MAXIMIZEBOX;
    /* CSD keeps the application's header bar. Its borderless host supplies the
     * Win32 identity for taskbar/Alt+Tab, and the compositor cuts out its entire
     * client area. Hosted SSD sizing uses the reviewed native transaction. */
#ifndef WEX_WAYLAND_RESIZE_ENABLE_PROP
    if (wm_caps & WEX_WM_CAP_OBSERVE) style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
#endif

    AdjustWindowRectEx( &rect, style, FALSE, ex_style );
    width = rect.right - rect.left;
    height = rect.bottom - rect.top;
    if ((wm_caps & WEX_WM_CAP_OBSERVE) || (event->flags & WEX_WM_EXISTING))
    {
        /* already on the screen: the program's content stays where it is */
        x = rect.left;
        y = rect.top;
    }
    else if (event->flags & WEX_WM_POSITION)
    {
        /* X11 window managers put the frame's top-left corner where the program asked (NorthWest gravity) */
        x = event->rect.left;
        y = event->rect.top;
    }
    else if (owner)
    {
        GetWindowRect( owner->host, &work );
        x = (work.left + work.right - width) / 2;
        y = (work.top + work.bottom - height) / 2;
    }
    else if (!(style & WS_POPUP))
    {
        x = CW_USEDEFAULT;
        y = 0;
    }
    else
    {
        SystemParametersInfoW( SPI_GETWORKAREA, 0, &work, 0 );
        x = (work.left + work.right - width) / 2;
        y = (work.top + work.bottom - height) / 2;
    }

    if (x != CW_USEDEFAULT)
    {
        SetRect( &rect, x, y, x + width, y + height );
        if (wm_caps & WEX_WM_CAP_X11_PARENT) fit_dialog( lw, owner ? owner->host : NULL, style, ex_style, &rect );
        x = rect.left;
        y = rect.top;
        width = rect.right - rect.left;
        height = rect.bottom - rect.top;
    }

    list_add_tail( &windows, &lw->entry );
    if (!CreateWindowExW( ex_style, host_class, L"", style, x, y, width, height, owner ? owner->host : NULL, 0,
                          explorer_hInstance, lw ))
    {
        ERR( "could not create a host for window %I64x\n", event->window );
        list_remove( &lw->entry );
        free( lw );
        release_native( event->window );
        return;
    }
    TRACE( "window %I64x host %p\n", lw->window, lw->host );
    if (!lw->dpi) lw->dpi = GetDpiForWindow( lw->host );
    map_place( lw, style, ex_style );
    update_title( lw );
    update_icon( lw );
    if (!map_bind( lw )) return;
    ShowWindow( lw->host, ((wm_caps & WEX_WM_CAP_OBSERVE) || (event->flags & WEX_WM_EXISTING)) ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL );
    manage( lw );
}

static void wex_scale_hold_observation( struct linux_window *lw );

/* Whether an observed native rectangle answers the placement a scale change asked for: at the same top left, and with
 * a size of its own choosing near the requested one (a terminal snaps to its cell grid). A rectangle sized for the
 * other scale (the answer to a layout request that was sent before the conversion) is not the answer. */
static BOOL scale_answer( const RECT *requested, const RECT *observed )
{
    int want_w = requested->right - requested->left, want_h = requested->bottom - requested->top;
    int got_w = observed->right - observed->left, got_h = observed->bottom - observed->top;
    return abs( observed->left - requested->left ) <= 2 && abs( observed->top - requested->top ) <= 2 &&
           wex_within_snap( want_w, want_h, got_w, got_h, 20 );
}

/* RESNAP R2 (untagged geometry, per-monitor DPI off): whether an observation answers the shell's pending request with a
 * size the native client snapped to: at the requested top left, within one snap of the requested size, and not the
 * observation from before the request (observed_at_request: untagged geometry cannot say what it answers, and the
 * native's previous size can be within one snap of a small request; taking it snapped the frame back, B231's shape).
 * It must also be no farther from the request, per axis, than the window was when the request was made. */
static BOOL snap_answer( const struct linux_window *lw, const RECT *observed )
{
    const RECT *want = &lw->requested_geometry, *before = &lw->observed_at_request;
    int want_w = want->right - want->left, want_h = want->bottom - want->top;
    int got_w = observed->right - observed->left, got_h = observed->bottom - observed->top;
    int before_w = before->right - before->left, before_h = before->bottom - before->top;

    if (EqualRect( observed, before )) return FALSE;
    /* review G1: the old size at a new place is stale too (a frame moved before the native answered reports the native
     * moved with its old size); it answers only a request for that same size. A native that snaps back to its old size
     * waits for the bound, as before. */
    if (got_w == before_w && got_h == before_h && (got_w != want_w || got_h != want_h)) return FALSE;
    if (abs( observed->left - want->left ) > 2 || abs( observed->top - want->top ) > 2) return FALSE;
    if (!wex_within_snap( want_w, want_h, got_w, got_h, 15 )) return FALSE;
    return abs( got_w - want_w ) <= abs( before_w - want_w ) && abs( got_h - want_h ) <= abs( before_h - want_h );
}

/* event: in Wine pixels, mapped against the frame by wexhost, which also keeps it for WexWmGetEvent. Without per-monitor
 * DPI it comes untagged (WEX_WM_HOSTED_UNTAGGED: D6's tags serve per-monitor DPI, where WM_DPICHANGED places the frame;
 * without it the shell converts every placement itself on the scale message, and a tagged client-made change at the
 * new scale was followed first and then converted again, so the frame shrank by the ratio twice, fcbe0483). */
static void observe_wayland_window(struct linux_window *lw, const WEX_WM_EVENT *event)
{
    RECT frame = event->rect, client, screen, current;
    struct linux_window *owner;
    HWND wanted_owner;
    DWORD style, ex_style;
    BOOL minimized;

    /* a native that left full screen before the handover came has no full screen to hand over (BINT-26) */
    if (lw->born_fullscreen && !lw->fullscreen && !(event->states & WEX_WM_STATE_FULLSCREEN)) lw->born_fullscreen = FALSE;
    if (!event->scale) wex_scale_hold_observation( lw );   /* untagged geometry only (D6) */
    if (!!(event->flags & WEX_WM_NO_BORDER) != !!(lw->flags & WEX_WM_NO_BORDER) ||
        (!(lw->flags & WEX_WM_NO_BORDER) && (event->states & WEX_WM_STATE_FULLSCREEN)))
    {
        /* Keep observing: a later supported policy/state can be adopted again. */
        lw->gone = TRUE;
        destroy_host(lw);
        return;
    }
    lw->reconciling = TRUE;
    lw->observed_geometry=event->rect;
    lw->min_size=event->min_size; lw->max_size=event->max_size;
    lw->owner=event->owner;
    owner=event->owner ? find_window(event->owner) : NULL;
    wanted_owner=owner ? owner->host : NULL;
    if (GetWindow(lw->host,GW_OWNER) != wanted_owner)
        SetWindowLongPtrW(lw->host,GWLP_HWNDPARENT,(LONG_PTR)wanted_owner);
    minimized=!!(event->states & WEX_WM_STATE_MINIMIZED);
    TRACE("host %p observed states %#lx iconic %d pending %d requested %#lx mapped %s scale %Iu geometry pending %d hold %d requested %s\n",
          lw->host,event->states,IsIconic(lw->host),lw->state_pending,lw->requested_states,
          wine_dbgstr_rect(&event->rect),
          (ULONG_PTR)GetPropW(lw->host,WEX_WAYLAND_SCALE_PROP),lw->geometry_pending,lw->scale_hold,
          wine_dbgstr_rect(&lw->requested_geometry));
    lw->observed_states=event->states & WEX_WM_STATE_MINIMIZED;
    if (lw->state_pending && lw->requested_states == lw->observed_states) lw->state_pending=FALSE;
    if (!lw->state_pending && !!IsIconic(lw->host) != minimized)
        ShowWindow(lw->host,minimized ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE);
    /* An observation queued before a local move must not undo that move.
     * Keep requests separate until acknowledged, while allowing recovery from
     * a compositor/client that never reaches the requested geometry. */
    /* After a scale change the shell's own placement is authoritative (wex_scale_changed): the native client's
     * rectangle answers it, with the size the client chose, and is not allowed to write the placement back before
     * it has caught up (the usual two seconds are too short for a client that snaps its size). */
    /* D6 (WAYLAND_PER_MONITOR_DPI.md): a compositor that tags its geometry says which configure of the frame's group
     * it answers. The frame owns the layout: an answer never moves it; the frame takes the size of an answer to its
     * latest request (a terminal snapping to whole rows), as a console window does; a change the native client made on
     * its own (serial 0) is taken, as a program's own SetWindowPos would be. No size matching, no timers. */
    if (event->scale)
    {
        /* A client-made change in another scale than the frame's is the compositor's relayout for a scale change that
         * WM_DPICHANGED has not brought to the frame yet: the conversion places the frame (keeping its top left,
         * growing it by the ratio); following this as well scaled the frame twice (B231). */
        BOOL relayout = !event->serial && wex_dpi_switch() && lw->dpi &&
                        event->scale != (DWORD)MulDiv(lw->dpi,120,USER_DEFAULT_SCREEN_DPI);
        DWORD group = (DWORD)(ULONG_PTR)GetPropW(lw->host,L"__wine_wayland_group_serial");
        /* A client-made change reported while the frame's latest request has no answer yet is the client's state
         * from before that request (a terminal still at its maximized size after a restore): the answer comes next
         * and the frame's request wins, as a frame's own SetWindowPos would (B231). The compositor answers every
         * request, including one that changes nothing. */
        BOOL stale = !event->serial && group && (LONG)(group - lw->answered) > 0;
        if (event->serial && (LONG)(event->serial - lw->answered) > 0) lw->answered = event->serial;
        TRACE("host %p serial %lu (group %lu) scale %lu%s%s\n",lw->host,event->serial,group,event->scale,
              relayout ? " (relayout)" : "",stale ? " (before the answer)" : "");
        lw->geometry_pending=event->serial || relayout || stale;
        lw->scale_hold=FALSE;
        /* The native client answered the frame's latest request with a size of its own (a terminal snaps to whole
         * cells). As a Windows console window does, the frame takes that size, keeping its top left: wexcomp holds
         * the group until the frame commits the matching size, and a frame that never follows ends in its timeout and
         * a rollback to the old place (B231). The driver's next request then matches the answer. */
        if (event->serial && event->serial == group &&
            !minimized && !lw->interactive && !lw->fullscreen && !(lw->flags & WEX_WM_NO_BORDER) &&
            !(event->states & (WEX_WM_STATE_MAXIMIZED | WEX_WM_STATE_FULLSCREEN)))
        {
            int dw, dh;
            client_geometry(lw,&client,&screen);
            dw = (event->rect.right - event->rect.left) - (screen.right - screen.left);
            dh = (event->rect.bottom - event->rect.top) - (screen.bottom - screen.top);
            if ((abs(dw) > 1 || abs(dh) > 1) && GetWindowRect(lw->host,&current))
            {
                BOOL previous;
                TRACE("host %p follows the answer: client %s answer %s\n",lw->host,wine_dbgstr_rect(&screen),
                      wine_dbgstr_rect(&event->rect));
                previous = internal_begin(lw,TRUE);
                SetWindowPos(lw->host,NULL,0,0,current.right-current.left+dw,current.bottom-current.top+dh,
                             SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                internal_end(lw,previous);
            }
        }
    }
    else if (lw->geometry_pending && (EqualRect(&lw->requested_geometry,&event->rect) ||
        (lw->scale_hold && scale_answer(&lw->requested_geometry,&event->rect)) ||
        (!lw->scale_hold && snap_answer(lw,&event->rect)) ||
        (!lw->interactive && (DWORD)(GetTickCount()-lw->geometry_requested_at)>=(lw->scale_hold ? 10000 : 2000))))
    {
        lw->geometry_pending=FALSE;
        lw->scale_hold=FALSE;
    }
    /* A full-screen host covers its monitor, whatever size the native has: one that rounds its size answers a layout from before
     * the full screen late, and following that moved the window by its old frame's borders again and again, off the screen. */
    if (!minimized && !lw->interactive && !lw->geometry_pending && !lw->fullscreen &&
        ((lw->flags & WEX_WM_NO_BORDER) ||
         !(event->states & (WEX_WM_STATE_MAXIMIZED | WEX_WM_STATE_FULLSCREEN))))
    {
        client_geometry(lw,&client,&screen);
        if (!EqualRect(&screen,&event->rect))
        {
            int intent_w, intent_h;
            /* RESNAP R1: the frame follows the native client's size, but a size within one snap of the window's intent
             * (both axes) is the client fitting its cells, not a new intent: the next scale conversion starts from the
             * intent, as scale_window_inner does without per-monitor DPI. A larger change is a resize and becomes the
             * intent, as a program's SetWindowPos does. */
            BOOL snap = intended_pixels( lw, &intent_w, &intent_h ) &&
                        wex_within_snap( intent_w, intent_h, event->rect.right - event->rect.left,
                                         event->rect.bottom - event->rect.top, 15 );
            style=GetWindowLongW(lw->host,GWL_STYLE); ex_style=GetWindowLongW(lw->host,GWL_EXSTYLE);
            host_frame_rect(lw->host,&frame,style,ex_style);
            GetWindowRect(lw->host,&current);
            TRACE("host %p frame %s current %s%s\n",lw->host,wine_dbgstr_rect(&frame),wine_dbgstr_rect(&current),
                  snap ? " (a snap: the intent stays)" : "");
            if (!EqualRect(&frame,&current))
            {
                BOOL previous = internal_begin( lw, snap || lw->sizing_internal );
                SetWindowPos(lw->host,NULL,frame.left,frame.top,frame.right-frame.left,frame.bottom-frame.top,
                             SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
                internal_end( lw, previous );
            }
        }
    }
    lw->reconciling = FALSE;
}

static void configure_window( struct linux_window *lw, const WEX_WM_EVENT *event )
{
    RECT rect = event->rect, window;
    DWORD style = GetWindowLongW( lw->host, GWL_STYLE ), ex_style = GetWindowLongW( lw->host, GWL_EXSTYLE );
    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;

    if (!lw->managed || lw->fullscreen || IsZoomed( lw->host ) || IsIconic( lw->host )) return;
    GetWindowRect( lw->host, &window );
    host_frame_rect( lw->host, &rect, style, ex_style );
    OffsetRect( &rect, event->rect.left - rect.left, event->rect.top - rect.top );
    if (!(event->flags & WEX_WM_MOVE))
        OffsetRect( &rect, window.left - rect.left, window.top - rect.top );
    if (!(event->flags & WEX_WM_SIZE))
    {
        rect.right = rect.left + window.right - window.left;
        rect.bottom = rect.top + window.bottom - window.top;
    }
    fit_dialog( lw, GetWindow( lw->host, GW_OWNER ), style, ex_style, &rect );
    if (!(event->flags & WEX_WM_MOVE)) flags |= SWP_NOMOVE;
    if (!(event->flags & WEX_WM_SIZE)) flags |= SWP_NOSIZE;
    if (rect.left != window.left || rect.top != window.top) flags &= ~SWP_NOMOVE;
    if (rect.right - rect.left != window.right - window.left || rect.bottom - rect.top != window.bottom - window.top)
        flags &= ~SWP_NOSIZE;
    TRACE( "host %p configure_window %s flags %#x event flags %#lx states %#lx zoomed %d\n", lw->host, wine_dbgstr_rect( &rect ), flags, (ULONG_PTR)event->flags, (ULONG_PTR)event->states, IsZoomed( lw->host ) );
    SetWindowPos( lw->host, NULL, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, flags );
}

static void drag_to( POINT pt )
{
    enum { LEFT = 1, TOP = 2, RIGHT = 4, BOTTOM = 8 };
    static const BYTE edges[8] = { LEFT | TOP, TOP, RIGHT | TOP, RIGHT, RIGHT | BOTTOM, BOTTOM, LEFT | BOTTOM, LEFT };
    MINMAXINFO info = { 0 };
    RECT rect = drag.rect;
    int dx = pt.x - drag.start.x, dy = pt.y - drag.start.y;
    BYTE edge;

    if (drag.direction == 8) OffsetRect( &rect, dx, dy );
    else
    {
        info.ptMinTrackSize.x = GetSystemMetrics( SM_CXMINTRACK );
        info.ptMinTrackSize.y = GetSystemMetrics( SM_CYMINTRACK );
        info.ptMaxTrackSize.x = GetSystemMetrics( SM_CXMAXTRACK );
        info.ptMaxTrackSize.y = GetSystemMetrics( SM_CYMAXTRACK );
        SendMessageW( drag.lw->host, WM_GETMINMAXINFO, 0, (LPARAM)&info );
        edge = edges[drag.direction];
        if (edge & LEFT) rect.left = min( rect.right - info.ptMinTrackSize.x, max( rect.right - info.ptMaxTrackSize.x, rect.left + dx ));
        if (edge & RIGHT) rect.right = max( rect.left + info.ptMinTrackSize.x, min( rect.left + info.ptMaxTrackSize.x, rect.right + dx ));
        if (edge & TOP) rect.top = min( rect.bottom - info.ptMinTrackSize.y, max( rect.bottom - info.ptMaxTrackSize.y, rect.top + dy ));
        if (edge & BOTTOM) rect.bottom = max( rect.top + info.ptMinTrackSize.y, min( rect.top + info.ptMaxTrackSize.y, rect.bottom + dy ));
    }
    SetWindowPos( drag.lw->host, NULL, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                  SWP_NOZORDER | SWP_NOACTIVATE );
}

/* clicked: the user clicked into the window itself and none of its dialogs locks it, so it gets the keyboard, as on Windows (BINT-182).
 * Otherwise (the taskbar, the program, a window with a locking dialog) its last active popup does. */
static void activate_host( HWND host, BOOL clicked )
{
    DWORD foreground_thread = GetWindowThreadProcessId( GetForegroundWindow(), NULL );
    DWORD self = GetCurrentThreadId();
    HWND target = clicked ? host : GetLastActivePopup( host );
    BOOL attached;

    /* The click occurred in a foreign X client, so Wine did not give our thread
     * the last input event. Join the current foreground queue while switching,
     * just as Alt+Tab does when a different Wine process owns the keyboard. */
    /* Preserve the shell's queue on detach; Wine rebuilds the first thread's
     * queue and would otherwise drop our active host and last-input time. */
    attached = foreground_thread && foreground_thread != self && AttachThreadInput( foreground_thread, self, TRUE );
    if (IsIconic( host )) ShowWindow( host, SW_RESTORE );
    SetForegroundWindow( target );
    if (attached) AttachThreadInput( foreground_thread, self, FALSE );
}

static void handle_event( const WEX_WM_EVENT *event )
{
    POINT pt = { event->rect.left, event->rect.top };
    struct linux_window *lw;
    DWORD state;

    if (event->type == WEX_WM_MAP)
    {
        map_window( event );
        return;
    }
    if ((wm_caps & WEX_WM_CAP_OBSERVE) && event->type == WEX_WM_OBSERVED)
    {
        if ((lw=find_window(event->window))) observe_wayland_window(lw,event);
        else map_window(event);
        return;
    }
    if (event->type == WEX_WM_KEY)
    {
        /* replayed into Wine: the keyboard hook, hotkeys and the focused host handle it as for a Windows program */
        INPUT input = { INPUT_KEYBOARD };
        WORD vk = event->value;

        input.ki.wVk = vk;
        input.ki.wScan = MapVirtualKeyW( vk, MAPVK_VK_TO_VSC );
        if (event->flags & WEX_WM_KEY_UP) input.ki.dwFlags |= KEYEVENTF_KEYUP;
        if (vk == VK_LWIN || vk == VK_RWIN || vk == VK_RMENU || vk == VK_RCONTROL || (vk >= VK_PRIOR && vk <= VK_DOWN) ||
            vk == VK_DELETE)
            input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        SendInput( 1, &input, sizeof(input) );
        return;
    }
    if (event->type == WEX_WM_COMPOSITION)
    {
        composition_ended( event->value );
        return;
    }
    if (event->type == WEX_WM_REFOCUS)
    {
        /* the driver makes a window's X window again when its visual changes, as with DwmExtendFrameIntoClientArea:
         * no change of the foreground, but the X focus and the active window's shadow have to follow */
        PostMessageW( events_hwnd, WM_LINUX_FOREGROUND, (WPARAM)GetForegroundWindow(), 0 );
        return;
    }
    if (!(lw = find_window( event->window ))) return;

    switch (event->type)
    {
    case WEX_WM_WITHDRAW:
        lw->gone = TRUE;
        destroy_host( lw );
        break;
    case WEX_WM_CONFIGURE:
        configure_window( lw, event );
        break;
    case WEX_WM_REHOSTED:
        /* a minimized frame has no client area: the program would lay itself out for 1x1; restoring places it */
        if (lw->managed && !lw->gone && !IsIconic( lw->host ))
        {
            RECT client, screen;

            client_geometry( lw, &client, &screen );
            WexWmConfigure( lw->window, &client, &screen );
        }
        break;
    case WEX_WM_TITLE:
        update_title( lw );
        break;
    case WEX_WM_ICON:
        update_icon( lw );
        break;
    case WEX_WM_STATE:
        if (event->flags & WEX_WM_OUTPUT)
        {
            POINT pt = { event->rect.left, event->rect.top };
            lw->asked_monitor = MonitorFromPoint( pt, MONITOR_DEFAULTTONULL );
        }
        for (state = WEX_WM_STATE_FULLSCREEN; state <= WEX_WM_STATE_ABOVE; state <<= 1)
        {
            if (!(event->states & state)) continue;
            apply_state( lw, state, event->value == 2 ? !has_state( lw, state ) : event->value == 1 );
        }
        send_states( lw, GetForegroundWindow() == lw->host );
        break;
    case WEX_WM_ACTIVATE:
        activate_host( lw->host, event->value );
        /* A click can restore X focus without changing the Win32 foreground,
         * in which case Wine sends no new WM_ACTIVATE to the host. */
        send_states( lw, GetForegroundWindow() == lw->host );
        break;
    case WEX_WM_MINIMIZE:
        ShowWindow( lw->host, SW_MINIMIZE );
        break;
    case WEX_WM_HINTS:
        lw->min_size = event->min_size;
        lw->max_size = event->max_size;
        break;
    case WEX_WM_MOVERESIZE:
        /* as on Windows, a maximized window is not moved or sized (the pointer grab ends with the button) */
        if (!lw->managed || lw->fullscreen || IsZoomed( lw->host ) || IsIconic( lw->host )) break;
        drag.lw = lw;
        drag.direction = event->value;
        drag.start = pt;
        GetWindowRect( lw->host, &drag.rect );
        break;
    case WEX_WM_DRAG:
        if (drag.lw != lw) break;
        drag_to( pt );
        if (event->value) drag.lw = NULL;
        break;
    case WEX_WM_MENU:
        PostMessageW( lw->host, WM_POPUPSYSTEMMENU, 0, MAKELPARAM( pt.x, pt.y ));
        break;
    }
}

static void limit_size( HWND hwnd, SIZE client, POINT *limit )
{
    RECT rect = { 0, 0, client.cx, client.cy };
    if (client.cx <= 0 && client.cy <= 0) return;
    host_frame_rect( hwnd, &rect, GetWindowLongW( hwnd, GWL_STYLE ), GetWindowLongW( hwnd, GWL_EXSTYLE ) );
    if (client.cx > 0) limit->x = rect.right - rect.left;
    if (client.cy > 0) limit->y = rect.bottom - rect.top;
}

/* Placement across an output scale change has ONE owner: the shell, here. (A Wayland session; docs/WAYLAND_DEFAULT.md,
 * "Restored live scaling".) Windows' own rule for a Per-Monitor-V2 window is the model: the window keeps its top left
 * and its device-independent size, so its physical size follows the scale ratio (WM_DPICHANGED's suggested rectangle).
 * Every normal top-level window is converted by the ratio around its top left, hosted frames and plain Wine windows
 * alike. The compositor and the driver follow what the shell sets (the hosted native client answers with the size it
 * chooses); nobody else writes placement during a scale change. Before, a plain window kept its physical size, a hosted
 * frame took the native rectangle in the compositor's logical coordinates, and the two directions of a change used
 * different models, so the factor compounded. Windows that are minimized, maximized or fullscreen keep their own policy. */
/* 120ths: the scale the placement was last converted to. A session starts at 100%: the driver posts no message while a
 * surface's scale stays at its initial 1.0, so the first message we see is already a change. */
static UINT applied_scale = 120;

/* Each window carries the scale its placement was last converted to (WEX_WAYLAND_PLACEMENT_SCALE_PROP, 120ths; the driver sets it with the
 * surface's first scale) and the scale of its own surface (WEX_WAYLAND_SCALE_PROP: a window moved to an output of another
 * scale gets a new one without the taskbar's or a hosted frame's scale message, B209). Both conversions, the global one
 * for every window and the one for a window the driver reports, go from the first to the second, once. The shell's
 * `scales` are the fallback for a window that has neither. */
static BOOL scale_window_inner( HWND hwnd, LPARAM lparam )
{
    const UINT *scales = (const UINT *)lparam;   /* old, new */
    DWORD style = GetWindowLongW( hwnd, GWL_STYLE );
    RECT rect, monitor;
    int width, height;
    UINT old_scale = (ULONG_PTR)GetPropW( hwnd, WEX_WAYLAND_PLACEMENT_SCALE_PROP );
    UINT new_scale = (ULONG_PTR)GetPropW( hwnd, WEX_WAYLAND_SCALE_PROP );
    UINT own[2];

    if (!old_scale) old_scale = scales[0];
    if (!new_scale) new_scale = scales[1];
    if (old_scale == new_scale) return TRUE;
    own[0] = old_scale;
    own[1] = new_scale;
    scales = own;
    /* Claimed at once, before the window is looked at or moved: SetWindowPos sends messages to the window's thread, and a
     * second report of the same change must find the window already converted; and a window that keeps its own policy
     * (minimized, maximized, fullscreen) is in the new scale too, or its next conversion would start from a stale one. */
    SetPropW( hwnd, WEX_WAYLAND_PLACEMENT_SCALE_PROP, (HANDLE)(ULONG_PTR)new_scale );

    if (!IsWindowVisible( hwnd ) || (style & WS_CAPTION) != WS_CAPTION || IsIconic( hwnd ) || IsZoomed( hwnd )) return TRUE;
    if (GetWindow( hwnd, GW_OWNER ) && (GetWindowLongW( hwnd, GWL_EXSTYLE ) & WS_EX_TOOLWINDOW)) return TRUE;
    if (!GetWindowRect( hwnd, &rect )) return TRUE;
    SetRect( &monitor, 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ) );
    if (rect.left <= 0 && rect.top <= 0 && rect.right >= monitor.right && rect.bottom >= monitor.bottom) return TRUE;
    /* The client area keeps its device-independent size; the frame around it (caption, borders) keeps its physical
     * metrics, as Wine draws it. Scaling the whole window rectangle grew the client by the frame's share too, and a
     * hosted native client that snaps its size (a terminal's cell grid) then lost a few pixels on every round trip. */
    /* A client that snaps its size (a terminal fits whole text rows) answers each conversion a little smaller; the
     * size it was meant to have (device-independent, kept in a property) is what the next conversion starts from, as
     * long as the window's size is within one such snap of it. A larger difference is a resize: it becomes the new
     * intended size. */
    {
        RECT client, frame;
        DWORD ex_style = GetWindowLongW( hwnd, GWL_EXSTYLE );
        ULONG_PTR kept = (ULONG_PTR)GetPropW( hwnd, L"__wex_dip_client" );
        int dip_w, dip_h, kept_w = LOWORD( kept ), kept_h = HIWORD( kept );
        GetClientRect( hwnd, &client );
        dip_w = MulDiv( client.right, 120, scales[0] );
        dip_h = MulDiv( client.bottom, 120, scales[0] );
        if (kept && wex_within_snap( kept_w, kept_h, dip_w, dip_h, 15 ))
        {
            dip_w = kept_w;
            dip_h = kept_h;
        }
        else if (dip_w > 0 && dip_h > 0 && dip_w < 65536 && dip_h < 65536)
            SetPropW( hwnd, L"__wex_dip_client", (HANDLE)(ULONG_PTR)MAKELONG( dip_w, dip_h ) );
        SetRect( &frame, 0, 0, MulDiv( dip_w, scales[1], 120 ), MulDiv( dip_h, scales[1], 120 ) );
        AdjustWindowRectEx( &frame, style, GetMenu( hwnd ) != NULL, ex_style );
        width = frame.right - frame.left;
        height = frame.bottom - frame.top;
    }
    TRACE( "window %p %s scale %u -> %u: %dx%d at the same top left\n", hwnd, wine_dbgstr_rect( &rect ), scales[0], scales[1], width, height );
    {
        /* A host's conversion keeps its intent (the property above): not a new intended size for configure_host, which
         * would round it again on every conversion (RESNAP, set_intended) */
        struct linux_window *lw = host_window( hwnd );
        BOOL previous = internal_begin( lw, TRUE );

        /* The top left is left out and not repeated: the user may be dragging the window across the monitors, and it
         * would go back to where it was when its rectangle was read (BINT-109). */
        SetWindowPos( hwnd, NULL, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER );
        internal_end( lw, previous );
    }
    return TRUE;
}

BOOL wex_dpi_switch(void)
{
    static LONG state;   /* 0: unread, 1: off, 2: on */
    LONG v = InterlockedCompareExchange( &state, 0, 0 );

    if (!v)
    {
        v = __wine_experimental_enabled( L"waylanddpi" ) ? 2 : 1;
        InterlockedExchange( &state, v );
    }
    return v == 2;
}

/* The conversion is done when the window has been moved: the driver's hosted-frame layout request waits for this mark
 * (WEX_WAYLAND_PLACED_SCALE_PROP), not for the claim, which is made before the move (B213: a request made between the
 * claim and the move asked for a client rectangle of the unconverted size). */
static BOOL CALLBACK scale_window( HWND hwnd, LPARAM lparam )
{
    BOOL ret;
    ULONG_PTR claimed;

    /* With per-monitor DPI on, win32u sends WM_DPICHANGED: per-monitor-aware windows (hosted frames included, Explorer
     * is per-monitor aware) resize themselves there, the others are drawn scaled by win32u (WINDOWS_MONITOR_DPI.md rules
     * 2b and 5). Converting here as well resized a frame twice. */
    if (wex_dpi_switch()) return TRUE;
    ret = scale_window_inner( hwnd, lparam );
    claimed = (ULONG_PTR)GetPropW( hwnd, WEX_WAYLAND_PLACEMENT_SCALE_PROP );

    if (claimed && claimed != (ULONG_PTR)GetPropW( hwnd, WEX_WAYLAND_PLACED_SCALE_PROP ))
    {
        SetPropW( hwnd, WEX_WAYLAND_PLACED_SCALE_PROP, (HANDLE)claimed );
        /* The move above ran the driver's hosting update on the window's thread before the mark existed, and a waiting
         * update schedules no retry: refresh the frame once more so the driver sees the mark (Codex review of B213).
         * Asynchronous, so a window whose thread stops answering does not stall the taskbar. */
        SetWindowPos( hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                      SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_ASYNCWINDOWPOS );
    }
    return ret;
}

/* KNOWN_BUGS B209 F1: SetWindowPos on another program's window waits for that program's thread, so converting it here (on
 * the taskbar's thread) let a program that stopped answering stall the taskbar on every scale change and every move
 * across outputs. Windows of other processes are converted on one worker thread, in the order the changes came (the
 * claim, the move and the placed mark keep their order: scale_window runs whole there). Explorer's own windows, hosted
 * frames among them, stay on the calling thread, where the hold logic after the conversion expects them converted.
 * A window whose program is hung (IsHungAppWindow, or no answer to WM_NULL in 0.5 s) stays queued and is retried a second
 * later, so it is converted once it answers and does not hold up the windows behind it; it is not dropped (claim and
 * mark are made only when it is converted). A window has at most one waiting conversion: a newer change for it updates
 * the target scale of the waiting one (keeping the scale it converts from), so a retried conversion never applies an
 * older target after a newer one. A destroyed window's work is dropped (IsWindow; Wine's window handles carry a
 * generation, so a reused handle is not the same value).
 * ponytail: one worker, so a program that stops answering between the WM_NULL and its conversion delays the windows
 * queued after it (not the taskbar); a worker per window if that ever matters. */
struct scale_work
{
    struct list entry;
    HWND hwnd;
    UINT scales[2];
    DWORD retry;            /* GetTickCount() before which a hung window is not tried again */
    BOOL deferred;
};
static struct list scale_queue = LIST_INIT( scale_queue );
static CRITICAL_SECTION scale_queue_cs;
static HANDLE scale_queue_event;
static INIT_ONCE scale_worker_once = INIT_ONCE_STATIC_INIT;

static DWORD WINAPI scale_worker( void *arg )
{
    for (;;)
    {
        struct scale_work *work = NULL, *item;
        DWORD now = GetTickCount(), wait = INFINITE;

        EnterCriticalSection( &scale_queue_cs );
        LIST_FOR_EACH_ENTRY( item, &scale_queue, struct scale_work, entry )
        {
            LONG left = item->deferred ? (LONG)(item->retry - now) : 0;
            if (left <= 0)
            {
                work = item;
                list_remove( &item->entry );
                break;
            }
            if ((DWORD)left < wait) wait = left;
        }
        LeaveCriticalSection( &scale_queue_cs );
        if (!work)
        {
            WaitForSingleObject( scale_queue_event, wait );
            continue;
        }
        if (!IsWindow( work->hwnd )) free( work );
        /* IsHungAppWindow says so only after 5 s without messages: a program that stopped answering just now would
         * block the worker in SetWindowPos with the windows behind it, so it is asked first (WM_NULL, 0.5 s) */
        else if (IsHungAppWindow( work->hwnd ) ||
                 !SendMessageTimeoutW( work->hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 500, NULL ))
        {
            work->deferred = TRUE;
            work->retry = GetTickCount() + 1000;
            EnterCriticalSection( &scale_queue_cs );
            /* a change queued for the window while it was out of the queue: that one goes to the newer target, from
             * the scale this one would have converted from (the window was never converted to this target) */
            LIST_FOR_EACH_ENTRY( item, &scale_queue, struct scale_work, entry )
            {
                if (item->hwnd != work->hwnd) continue;
                item->scales[0] = work->scales[0];
                item->deferred = TRUE;
                item->retry = work->retry;
                free( work );
                work = NULL;
                break;
            }
            if (work) list_add_tail( &scale_queue, &work->entry );
            LeaveCriticalSection( &scale_queue_cs );
        }
        else
        {
            scale_window( work->hwnd, (LPARAM)work->scales );
            free( work );
        }
    }
    return 0;
}

static BOOL CALLBACK start_scale_worker( INIT_ONCE *once, void *param, void **context )
{
    HANDLE thread;

    if (!(scale_queue_event = CreateEventW( NULL, FALSE, FALSE, NULL ))) return FALSE;
    InitializeCriticalSection( &scale_queue_cs );
    if (!(thread = CreateThread( NULL, 0, scale_worker, NULL, 0, NULL )))
    {
        /* InitOnce runs this again on the next call: leave nothing initialised */
        DeleteCriticalSection( &scale_queue_cs );
        CloseHandle( scale_queue_event );
        scale_queue_event = NULL;
        return FALSE;
    }
    CloseHandle( thread );
    return TRUE;
}

static BOOL CALLBACK scale_window_or_queue( HWND hwnd, LPARAM lparam )
{
    const UINT *scales = (const UINT *)lparam;
    struct scale_work *work, *new;
    DWORD pid = 0;

    if (wex_dpi_switch()) return TRUE;   /* see scale_window */
    GetWindowThreadProcessId( hwnd, &pid );
    if (pid == GetCurrentProcessId()) return scale_window( hwnd, lparam );
    /* no worker (out of resources): convert here, as before */
    if (!InitOnceExecuteOnce( &scale_worker_once, start_scale_worker, NULL, NULL ) || !scale_queue_event)
        return scale_window( hwnd, lparam );
    /* allocated first, so the lookup and the insertion are one step under the lock */
    if (!(new = calloc( 1, sizeof(*new) ))) return scale_window( hwnd, lparam );
    new->hwnd = hwnd;
    new->scales[0] = scales[0];
    new->scales[1] = scales[1];
    EnterCriticalSection( &scale_queue_cs );
    LIST_FOR_EACH_ENTRY( work, &scale_queue, struct scale_work, entry )
    {
        if (work->hwnd != hwnd) continue;
        work->scales[1] = scales[1];    /* the waiting conversion now goes to the newest target */
        LeaveCriticalSection( &scale_queue_cs );
        free( new );
        return TRUE;
    }
    list_add_tail( &scale_queue, &new->entry );
    LeaveCriticalSection( &scale_queue_cs );
    SetEvent( scale_queue_event );
    return TRUE;
}

/* The driver reports that one window's surface has a new scale (it moved to an output of another scale, or its
 * output's changed): convert that window only, from the scale it was last converted to. */
void wex_window_scale_changed( HWND hwnd )
{
    UINT scales[2] = { applied_scale, applied_scale };

    if (!IsWindow( hwnd )) return;
    scale_window_or_queue( hwnd, (LPARAM)scales );
}

/* An observed frame's placement (screen: its client area) is the shell's across a scale change: observations do not
 * write it back until the native client has answered it (observe_wayland_window). */
static void hold_placement( struct linux_window *lw, const RECT *screen )
{
    lw->requested_geometry = *screen;
    lw->geometry_requested_at = GetTickCount();
    lw->geometry_pending = TRUE;
    lw->scale_hold = TRUE;
}

/* The output scale is now `scale` (120ths): convert every window's placement once per change, whoever notices first
 * (a hosted frame's or the taskbar's scale message). */
void wex_scale_changed( UINT scale )
{
    UINT scales[2];

    struct linux_window *lw;
    RECT client, screen;

    if (!scale || scale == applied_scale) return;
    scales[0] = applied_scale;
    scales[1] = scale;
    applied_scale = scale;
    EnumWindows( scale_window_or_queue, (LPARAM)scales );
    /* A hosted frame's native client answers the conversion with a size of its own, through observations that can
     * arrive before this frame's own scale message: hold every hosted frame's converted placement now, so none of
     * those observations writes the native rectangle back as the placement (wex_scale_hold_observation). */
    if (!(wm_caps & WEX_WM_CAP_OBSERVE)) return;
    LIST_FOR_EACH_ENTRY( lw, &windows, struct linux_window, entry )
    {
        if (!lw->managed || !lw->host || (lw->flags & WEX_WM_NO_BORDER) ||
            !GetPropW( lw->host, WEX_WAYLAND_HOST_PROP )) continue;
        client_geometry( lw, &client, &screen );
        /* With per-monitor DPI on, a frame that WM_DPICHANGED has not reached yet is about to keep its top left and
         * grow by the ratio (rule 2): that is what its native client has to answer. Holding the old size took the
         * client's answer from the old frame for the answer to the change (B231). */
        if (wex_dpi_switch() && lw->dpi)
        {
            UINT old_scale = MulDiv( lw->dpi, 120, USER_DEFAULT_SCREEN_DPI );
            screen.right = screen.left + MulDiv( screen.right - screen.left, scale, old_scale );
            screen.bottom = screen.top + MulDiv( screen.bottom - screen.top, scale, old_scale );
        }
        hold_placement( lw, &screen );
    }
}

/* An observation of a hosted native client that already carries a new output scale, before the scale message that
 * announces it (the driver posts the message, the compositor's observations come on another connection): convert the
 * placement first, so the shell's rule is in force before the observation is looked at. */
static void wex_scale_hold_observation( struct linux_window *lw )
{
    ULONG_PTR scale;

    if (!(wm_caps & WEX_WM_CAP_OBSERVE) || !lw->host) return;
    if (!(scale = (ULONG_PTR)GetPropW( lw->host, WEX_WAYLAND_SCALE_PROP )))
        scale = (ULONG_PTR)GetPropW( FindWindowW( L"Shell_TrayWnd", NULL ), WEX_WAYLAND_SCALE_PROP );
    if (scale && scale != applied_scale) wex_scale_changed( scale );
}

/* The host moved or was sized: the backend follows (a parented X window is configured, an observed toplevel's frame
 * mask is updated). For an observed toplevel the shell also keeps the client's intended size (DIPs) and the placement
 * it asked for, until an observation answers it. */
static void configure_host( struct linux_window *lw, const WINDOWPOS *pos )
{
    HWND hwnd = lw->host;
    RECT client, screen;

    client_geometry( lw, &client, &screen );
    if (wm_caps & WEX_WM_CAP_OBSERVE)
    {
        BOOL zoomed = fills_output( lw );
        int cx = screen.right - screen.left, cy = screen.bottom - screen.top, intent_w, intent_h;
        /* review, finding 2: a restore's size is the restore rectangle (the size the frame last followed, or the driver's
         * conversion of it while maximized), not a new intent, when it is within one snap of the intent */
        BOOL near_intent = !zoomed && intended_pixels( lw, &intent_w, &intent_h ) &&
                           wex_within_snap( intent_w, intent_h, cx, cy, 15 );
        BOOL restore_snap = lw->zoomed && near_intent;
        /* The shell has asked for the intent, and before it saw the answer the window gets a size within one snap of it: that is
         * the answer, which the driver has applied (after a restore; a terminal then lost a row, BINT-64). */
        BOOL answer = near_intent && lw->geometry_pending && !lw->interactive &&
                      lw->requested_geometry.right - lw->requested_geometry.left == intent_w &&
                      lw->requested_geometry.bottom - lw->requested_geometry.top == intent_h;

        if (!lw->sizing_internal && !restore_snap && !answer && lw->dpi && !zoomed && !(pos->flags & SWP_NOSIZE))
            set_intended( lw, cx, cy );
        lw->zoomed = zoomed;
        if (!lw->reconciling && (pos->flags & (SWP_NOMOVE|SWP_NOSIZE)) != (SWP_NOMOVE|SWP_NOSIZE))
        {
            lw->requested_geometry=screen;
            lw->geometry_requested_at=GetTickCount();
            lw->geometry_pending=!EqualRect(&screen,&lw->observed_geometry);
            lw->observed_at_request=lw->observed_geometry;   /* RESNAP R2: an observation equal to it is stale */
        }
    }
    TRACE("host %p configure screen %s dpi %u scale %Iu pos %d,%d %dx%d flags %#x style %#lx\n",hwnd,wine_dbgstr_rect(&screen),
          GetDpiForWindow(hwnd),(ULONG_PTR)GetPropW(hwnd,WEX_WAYLAND_SCALE_PROP),pos->x,pos->y,pos->cx,pos->cy,pos->flags,
          GetWindowLongW(hwnd,GWL_STYLE));
    WexWmConfigure( lw->window, &client, &screen );
}

/* Review, finding 2: a restore from maximized goes to the intended client size when its restore rectangle is within one
 * snap of it. The restore rectangle holds the size the frame last followed (a snapped answer, R1) or the driver's ratio
 * conversion of it on a scale change while maximized; asking the native for that size again snapped it down one cell
 * per round (169 -> 165 -> 156). Wine asks the native for the intended size instead, as the first placement did.
 * Known limit (review): lw->zoomed changes only in configure_host, so a program that un-maximizes by clearing WS_MAXIMIZE
 * itself and then sets a size within one snap of the intent gets the intent, the same trade as R1. */
static void restore_to_intent( struct linux_window *lw, WINDOWPOS *pos )
{
    RECT area = { 0, 0, 1000, 1000 };
    int cx, cy, intent_w, intent_h, margin_w, margin_h;

    if (!lw->zoomed || IsZoomed( lw->host ) || IsIconic( lw->host ) || (pos->flags & SWP_NOSIZE) ||
        (lw->flags & WEX_WM_NO_BORDER) || !intended_pixels( lw, &intent_w, &intent_h )) return;
    /* the margins the host gets with its style now, for its own DPI. Those of its present rectangles are wrong when it
     * leaves full screen: it has none there, and it lost the frame's size from its client each time (BINT-124) */
    SendMessageW( lw->host, WM_NCCALCSIZE, FALSE, (LPARAM)&area );
    margin_w = 1000 - (area.right - area.left);
    margin_h = 1000 - (area.bottom - area.top);
    cx = pos->cx - margin_w;
    cy = pos->cy - margin_h;
    if ((cx == intent_w && cy == intent_h) || !wex_within_snap( intent_w, intent_h, cx, cy, 15 )) return;
    TRACE( "host %p restores to the intended client %dx%d, not %dx%d\n", lw->host, intent_w, intent_h, cx, cy );
    pos->cx = intent_w + margin_w;
    pos->cy = intent_h + margin_h;
}

/* After a scale change a maximized window's restore rectangle has the client's intended size at the new scale, at the same top
 * left. What it had was the size the client last answered with, converted: a terminal asked for that one lost a row (B231 with
 * per-monitor DPI, BINT-64 without, where the driver converts the rectangle before the shell hears of the scale). The scale (120ths) is
 * the message's: the window's placement scale can still be the old one, when the taskbar heard of the change first. */
static void restore_rect_to_intent( struct linux_window *lw, UINT scale )
{
    WINDOWPLACEMENT placement = { sizeof(placement) };
    ULONG_PTR kept = (ULONG_PTR)GetPropW( lw->host, L"__wex_dip_client" );
    RECT window, area;
    BOOL previous;

    if (!(wm_caps & WEX_WM_CAP_OBSERVE) || !lw->managed || (lw->flags & WEX_WM_NO_BORDER) || !IsZoomed( lw->host ) ||
        !kept || !scale) return;
    /* Wine's frame margins are the same maximized or not, at every DPI (host_frame_rect) */
    if (!GetWindowPlacement( lw->host, &placement ) || !GetWindowRect( lw->host, &window ) || !GetClientRect( lw->host, &area )) return;
    placement.rcNormalPosition.right = placement.rcNormalPosition.left + MulDiv( LOWORD( kept ), scale, 120 ) + (window.right - window.left) - area.right;
    placement.rcNormalPosition.bottom = placement.rcNormalPosition.top + MulDiv( HIWORD( kept ), scale, 120 ) + (window.bottom - window.top) - area.bottom;
    placement.showCmd = SW_SHOWNA;   /* stays maximized; SW_SHOWMAXIMIZED would activate it */
    TRACE( "host %p restores to %s\n", lw->host, wine_dbgstr_rect( &placement.rcNormalPosition ) );
    previous = internal_begin( lw, TRUE );
    SetWindowPlacement( lw->host, &placement );
    internal_end( lw, previous );
}

static SIZE get_frame_margins( HWND host )
{
    RECT area = { 0, 0, 1000, 1000 };
    SIZE ret;

    SendMessageW( host, WM_NCCALCSIZE, FALSE, (LPARAM)&area );
    ret.cx = 1000 - (area.right - area.left);
    ret.cy = 1000 - (area.bottom - area.top);
    return ret;
}

/* A window that was minimized while the theme changed comes back with the frame of the new one around the same client area: the
 * others kept theirs when it changed (win32u, update_frame_size), and only the frame's size is known of this one (BINT-183). */
static void restore_with_new_frame( struct linux_window *lw, WINDOWPOS *pos )
{
    SIZE margins;

    if (!lw->iconic || IsIconic( lw->host ) || (pos->flags & SWP_NOSIZE)) return;
    lw->iconic = FALSE;
    if (IsZoomed( lw->host ) || lw->fullscreen || (lw->flags & WEX_WM_NO_BORDER) || !lw->margins_scale || lw->margins_scale != window_scale120( lw )) return;
    margins = get_frame_margins( lw->host );
    pos->cx += margins.cx - lw->margins.cx;
    pos->cy += margins.cy - lw->margins.cy;
}

static LRESULT CALLBACK host_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    struct linux_window *lw = host_window( hwnd );   /* NULL before WM_NCCREATE */
    RECT client, screen;
    PAINTSTRUCT ps;

    if ((wm_caps & WEX_WM_CAP_OBSERVE) && wayland_scale_message && msg == wayland_scale_message && lw && lw->managed)
    {
        /* A hosted SSD frame owns its physical Win32 placement. The saved
         * native observation is in the previous logical coordinate space;
         * multiplying it by the new scale would enlarge and move the frame
         * before the driver's coordinated layout update can complete. */
        TRACE( "host %p scale message %Iu\n", hwnd, wp );
        wex_scale_changed( wp );   /* converts every window's placement (once per change); this frame's included */
        restore_rect_to_intent( lw, wp );
        /* Every hosted frame, whether its group is active or not at this moment: a native client that commits at the
         * new scale drops the group, and following its rectangle (the other scale's logical place) is what the hold
         * prevents. */
        if (!(lw->flags & WEX_WM_NO_BORDER) && GetPropW(hwnd,WEX_WAYLAND_HOST_PROP))
        {
            client_geometry(lw,&client,&screen);
            hold_placement( lw, &screen );
        }
        else lw->geometry_pending = FALSE;
        /* tagged geometry (D6) is mapped with its own scale when it comes: the saved one needs nothing now, and taking
         * a client-made one again would undo WM_DPICHANGED's rectangle */
        {
            WEX_WM_EVENT last;   /* the last observation, mapped with the frame's new scale */
            if (!WexWmGetEvent( lw->window, &last ) && !last.scale) observe_wayland_window( lw, &last );
        }
        return 0;
    }

    switch (msg)
    {
    case WM_NCCREATE:
        lw = ((CREATESTRUCTW *)lp)->lpCreateParams;
        lw->host = hwnd;
        lw->dpi = GetDpiForWindow( hwnd );
        SetWindowLongPtrW( hwnd, GWLP_USERDATA, (LONG_PTR)lw );
        WexWmSetHost( lw->window, hwnd );   /* wexhost maps the window's events against this frame from now on */
        break;
    case WM_DPICHANGED:
    {
        const RECT *suggested = (const RECT *)lp;
        UINT dpi = HIWORD( wp );
        UINT old_dpi = lw ? lw->dpi : 0;
        /* a window that has no caption and covers its monitor (a game-style full screen made by SetWindowPos, as a DPI-unaware
         * program does) is full screen too: the suggested rectangle is a windowed one, and the maximum track size (the
         * screen plus the frame at the new DPI) would clamp the physical size the "intended" rule makes of it (BINT-25) */
        BOOL covers_monitor = FALSE;

        if (lw && !lw->fullscreen && !IsZoomed( hwnd ) && !(GetWindowLongW( hwnd, GWL_STYLE ) & WS_CAPTION))
        {
            /* exactly the monitor's rectangle here (the tray's test accepts an oversized window) */
            covers_monitor = wex_window_covers_monitor( hwnd, TRUE, NULL );
        }

        TRACE( "host %p dpi %u suggested %s\n", hwnd, dpi, suggested ? wine_dbgstr_rect( suggested ) : "-" );
        if (lw && dpi)
        {
            RECT area;
            /* a host created at its size has had no sizing move yet: its intended size is its size now (not the
             * monitor's, when it is full screen: BINT-23 S3) */
            if (!lw->intended.cx && lw->dpi && !fills_output( lw ) && GetClientRect( hwnd, &area ))
                set_intended( lw, area.right, area.bottom );   /* at the old DPI, before lw->dpi changes */
            lw->dpi = dpi;
            if ((wm_caps & WEX_WM_CAP_OBSERVE) && lw->managed)
            {
                UINT scale = MulDiv( dpi, 120, USER_DEFAULT_SCREEN_DPI );
                SetPropW( hwnd, WEX_WAYLAND_PLACEMENT_SCALE_PROP, (HANDLE)(ULONG_PTR)scale );
                SetPropW( hwnd, WEX_WAYLAND_PLACED_SCALE_PROP, (HANDLE)(ULONG_PTR)scale );
            }
        }
        if (lw && (lw->fullscreen || covers_monitor))
        {
            /* the suggested rectangle is a windowed one: a full-screen window covers its monitor at the new scale, and the
             * rectangle it returns to keeps its size in device-independent units (the client's intent, as a restore
             * from maximized does below) */
            MONITORINFO info = { sizeof(info) };
            BOOL previous;

            if (lw->fullscreen && old_dpi && dpi && old_dpi != dpi)
            {
                lw->saved_rect.right = lw->saved_rect.left + MulDiv( lw->saved_rect.right - lw->saved_rect.left, dpi, old_dpi );
                lw->saved_rect.bottom = lw->saved_rect.top + MulDiv( lw->saved_rect.bottom - lw->saved_rect.top, dpi, old_dpi );
            }
            GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST ), &info );
            previous = internal_begin( lw, TRUE );
            SetWindowPos( hwnd, NULL, info.rcMonitor.left, info.rcMonitor.top,
                          info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top,
                          SWP_NOACTIVATE | SWP_NOZORDER );
            internal_end( lw, previous );
        }
        else if (suggested)
        {
            RECT target = *suggested, window, area;
            BOOL previous;
            /* A hosted client keeps its size in device-independent units across DPI changes, as a Windows window
             * does: scaling the client's snapped answer instead (a terminal rounds down to whole cells at each scale)
             * shrank the window a little on every change (B231). The frame's margins are the current ones. */
            if (lw && dpi && (wm_caps & WEX_WM_CAP_OBSERVE) && lw->managed && wex_dpi_switch() && lw->intended.cx && lw->intended.cy &&
                !(lw->flags & WEX_WM_NO_BORDER) && !IsZoomed( hwnd ) &&
                GetWindowRect( hwnd, &window ) && GetClientRect( hwnd, &area ))
            {
                target.right = target.left + MulDiv( lw->intended.cx, dpi, USER_DEFAULT_SCREEN_DPI ) +
                               (window.right - window.left) - area.right;
                target.bottom = target.top + MulDiv( lw->intended.cy, dpi, USER_DEFAULT_SCREEN_DPI ) +
                                (window.bottom - window.top) - area.bottom;
                TRACE( "host %p intended %ldx%ld: %s\n", hwnd, lw->intended.cx, lw->intended.cy,
                       wine_dbgstr_rect( &target ) );
            }
            previous = internal_begin( lw, TRUE );
            SetWindowPos( hwnd, NULL, target.left, target.top, target.right - target.left, target.bottom - target.top,
                          SWP_NOZORDER | SWP_NOACTIVATE );
            internal_end( lw, previous );
        }
        /* A maximized window keeps its size, and Windows shrinks its restore rectangle by old/new DPI
         * (WINDOWS_MONITOR_DPI.md rule 7); a per-monitor-aware program sets its own. */
        if (lw && wex_dpi_switch()) restore_rect_to_intent( lw, MulDiv( dpi, 120, USER_DEFAULT_SCREEN_DPI ) );
        lw = host_window( hwnd );
        if (lw)
        {
            if ((wm_caps & WEX_WM_CAP_OBSERVE) && lw->managed)
            {
                WEX_WM_EVENT mapped;
                /* the last observation, mapped again with the frame's new DPI */
                if (!WexWmGetEvent( lw->window, &mapped ))
                {
                    lw->observed_geometry = mapped.rect;
                    lw->min_size = mapped.min_size;
                    lw->max_size = mapped.max_size;
                }
                if (!(lw->flags & WEX_WM_NO_BORDER) && GetPropW( hwnd, WEX_WAYLAND_HOST_PROP ))
                {
                    client_geometry( lw, &client, &screen );
                    hold_placement( lw, &screen );
                }
            }
            update_icon( lw );
        }
        RedrawWindow( hwnd, NULL, NULL, RDW_INVALIDATE | RDW_FRAME );
        return 0;
    }
    case WM_SYSCOMMAND:
        /* the taskbar menu and Alt+Space reach a full-screen host too: restoring or maximizing it leaves full screen first
         * (a restore then has nothing more to do) */
        TRACE( "host %p syscommand %#Ix full screen %d\n", hwnd, wp, lw ? lw->fullscreen : -1 );
        if (lw && lw->fullscreen && ((wp & 0xfff0) == SC_RESTORE || (wp & 0xfff0) == SC_MAXIMIZE))
        {
            set_fullscreen( lw, FALSE );
            send_states( lw, GetForegroundWindow() == lw->host );
            if ((wp & 0xfff0) == SC_RESTORE) return 0;
        }
        break;
    case WM_WINDOWPOSCHANGING:
        if (lw && lw->managed) restore_with_new_frame( lw, (WINDOWPOS *)lp );
        if (lw && lw->managed && (wm_caps & WEX_WM_CAP_OBSERVE)) restore_to_intent( lw, (WINDOWPOS *)lp );
        break;
    case WM_WINDOWPOSCHANGED:
        if (lw && lw->managed && !IsIconic( hwnd )) configure_host( lw, (const WINDOWPOS *)lp );
        break;
    case WM_ENTERSIZEMOVE:
        if (lw && (wm_caps & WEX_WM_CAP_OBSERVE)) lw->interactive=TRUE;
        break;
    case WM_EXITSIZEMOVE:
        if (lw && (wm_caps & WEX_WM_CAP_OBSERVE))
        {
            RECT area;
            lw->interactive=FALSE;
            /* the user's size is the size the next scale conversion keeps (scale_window_inner), however small the change
             * (set_intended converts with the window's scale: lw->dpi stays 96 without per-monitor DPI) */
            if (lw->dpi && !IsZoomed( hwnd ) && GetClientRect( hwnd, &area ))
                set_intended( lw, area.right, area.bottom );
        }
        break;
    case WM_SIZE:
        if (lw && wp == SIZE_MINIMIZED) lw->iconic = lw->margins_scale != 0;
        else if (lw && wp == SIZE_RESTORED && !IsIconic( hwnd ) && !IsZoomed( hwnd ) && !lw->fullscreen)
        {
            lw->margins = get_frame_margins( hwnd );
            lw->margins_scale = window_scale120( lw );
        }
        if (lw && lw->managed) send_states( lw, GetForegroundWindow() == hwnd );
        break;
    case WM_ACTIVATE:
        if (lw && lw->managed) send_states( lw, LOWORD(wp) != WA_INACTIVE && GetForegroundWindow() == hwnd );
        break;
    case WM_CLOSE:
        /* the program decides: it closes the window (and we hear about it) or asks to save first */
        if (lw && !lw->gone) WexWmClose( lw->window );
        return 0;
    case WM_GETMINMAXINFO:
        if (lw)
        {
            MINMAXINFO *info = (MINMAXINFO *)lp;
            MONITORINFO monitor = { sizeof(monitor) };

            /* A program that draws its own frame has a host without a caption, and those are maximized over the whole
             * monitor. This one leaves the taskbar free, as its program expects (BINT-123). Screen coordinates here, as
             * win32u takes them. */
            if ((lw->flags & WEX_WM_NO_BORDER) && !lw->fullscreen &&
                GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST ), &monitor ))
            {
                info->ptMaxPosition.x = monitor.rcWork.left;
                info->ptMaxPosition.y = monitor.rcWork.top;
                info->ptMaxSize.x = monitor.rcWork.right - monitor.rcWork.left;
                info->ptMaxSize.y = monitor.rcWork.bottom - monitor.rcWork.top;
            }
            limit_size( hwnd, lw->min_size, &info->ptMinTrackSize );
            limit_size( hwnd, lw->max_size, &info->ptMaxTrackSize );
            TRACE( "host %p minmax: max size %ldx%ld track %ldx%ld (hints %ux%u, style %#lx)\n", hwnd, info->ptMaxSize.x, info->ptMaxSize.y,
                   info->ptMaxTrackSize.x, info->ptMaxTrackSize.y, (unsigned)lw->max_size.cx, (unsigned)lw->max_size.cy, GetWindowLongW( hwnd, GWL_STYLE ) );
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        /* the client area is the program's */
        BeginPaint( hwnd, &ps );
        EndPaint( hwnd, &ps );
        return 0;
    case WM_TIMER:
        if (wp == IDT_MANAGE)
        {
            KillTimer( hwnd, IDT_MANAGE );
            if (lw && !lw->managed && !lw->gone) manage( lw );
            return 0;
        }
        break;
    case WM_DESTROY:
        /* the host goes before the program's window (the shell exits): give it back to the root window */
        if (lw && !lw->gone)
        {
            client_geometry( lw, &client, &screen );
            WexWmRelease( lw->window, &screen );
        }
        break;
    case WM_NCDESTROY:
        if (lw)
        {
            if (drag.lw == lw) drag.lw = NULL;
            WexWmSetHost( lw->window, NULL );
            list_remove( &lw->entry );
            if (lw->icon) DestroyIcon( lw->icon );
            if (lw->small_icon) DestroyIcon( lw->small_icon );
            free( lw );
            SetWindowLongPtrW( hwnd, GWLP_USERDATA, 0 );
        }
        break;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static LRESULT CALLBACK events_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_LINUX_FOREGROUND)
    {
        struct linux_window *lw;
        HWND foreground = (HWND)wp;
        if (!foreground || foreground != GetForegroundWindow()) return 0;
        LIST_FOR_EACH_ENTRY( lw, &windows, struct linux_window, entry )
            if (lw->managed) send_states( lw, lw->host == foreground );
        if (!(wm_caps & WEX_WM_CAP_X11_PARENT)) return 0; /* the driver's activation already targets native content */
        WexWmFocus( (ULONG_PTR)GetPropW( foreground, whole_window_prop ) );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void CALLBACK foreground_changed( HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                        LONG object, LONG child, DWORD thread, DWORD time )
{
    if (events_hwnd) PostMessageW( events_hwnd, WM_LINUX_FOREGROUND, (WPARAM)hwnd, 0 );
}

/* on wexhost's thread: the hosts belong to the desktop thread */
/* on this (the desktop) thread, which the hosts belong to: WexWmStartHosted delivers here, in Wine pixels */
static void CALLBACK wm_callback( const WEX_WM_EVENT *event, void *context )
{
    handle_event( event );
}

void linux_windows_start(void)
{
    UINT64 desktop = (ULONG_PTR)GetPropW( GetDesktopWindow(), whole_window_prop );
    DWORD enabled = 1, size = sizeof(enabled), err, backend;
    WNDCLASSW cls = { 0 };
    WCHAR opt_in[2];
    BOOL wayland;

    RegGetValueW( HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", L"ManageLinuxWindows", RRF_RT_REG_DWORD,
                  NULL, &enabled, &size );
    if (!enabled) return;
    wayland = !desktop && GetEnvironmentVariableW(L"WEX_WAYLAND_NATIVE_WINDOWS",opt_in,ARRAY_SIZE(opt_in)) == 1 &&
              opt_in[0] == '1';
    if (wayland) wayland_scale_message = RegisterWindowMessageW(WEX_WAYLAND_SCALE_EVENT_MESSAGE);

    cls.lpfnWndProc = host_proc;
    cls.hInstance = explorer_hInstance;
    cls.hCursor = LoadCursorW( NULL, (LPCWSTR)IDC_ARROW );
    cls.lpszClassName = host_class;
    RegisterClassW( &cls );
    cls.lpfnWndProc = events_proc;
    cls.lpszClassName = events_class;
    RegisterClassW( &cls );
    events_hwnd = CreateWindowExW( 0, events_class, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, 0, explorer_hInstance, NULL );

    if ((err = WexWmStartHosted( wayland ? WEX_WM_BACKEND_WAYLAND : WEX_WM_BACKEND_AUTO, desktop,
                                 wex_dpi_switch() ? 0 : WEX_WM_HOSTED_UNTAGGED, wm_callback, NULL )))
    {
        WARN( "not managing Linux windows, error %lu\n", err );
        DestroyWindow( events_hwnd );
        events_hwnd = NULL;
        return;
    }
    /* Read before this thread handles the first event (the backend fills the bits even while it is not ready yet).
     * X11_PARENT and OBSERVE belong to the backend and do not change while it runs. */
    WexWmGetCapabilities( &backend, &wm_caps );
    TRACE( "backend %lu capabilities %#lx\n", backend, wm_caps );
    foreground_hook = SetWinEventHook( EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL,
                                       foreground_changed, 0, 0, WINEVENT_OUTOFCONTEXT );
}

void linux_windows_stop(void)
{
    struct linux_window *lw, *next;

    if (!events_hwnd) return;
    if (foreground_hook) UnhookWinEvent( foreground_hook );
    foreground_hook = NULL;
    WexWmStop();
    LIST_FOR_EACH_ENTRY_SAFE( lw, next, &windows, struct linux_window, entry )
    {
        lw->gone = TRUE;   /* released by WexWmStop */
        destroy_host( lw );
    }
    DestroyWindow( events_hwnd );
    events_hwnd = NULL;
}
