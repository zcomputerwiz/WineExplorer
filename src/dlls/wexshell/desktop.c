/*
 * Explorer desktop support
 *
 * Copyright 2006 Alexandre Julliard
 * Copyright 2013 Hans Leidekker for CodeWeavers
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

#define COBJMACROS
#define OEMRESOURCE
#include <windows.h>
#include <winternl.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <ntuser.h>
#include <wexhost.h>
#include <wexshell.h>

#include "wine/debug.h"
#include "explorer_private.h"
#include "pointer_rings.h"
#include "resource.h"
#include "restrictions.h"
#include "shellfolders.h"
#include "wexsafemode.h"

#include "module.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

static BOOL shell_mode;   /* WineExplorer interactive shell: taskbar, Start menu, desktop view */
static HWND shell_desktop;
static HWINEVENTHOOK composition_shadow_hook;
extern DWORD dwm_composition_start(void);
static BOOL composition_running;
static BOOL composition_stop( BOOL clear );
static void composition_failed( DWORD err );
#define WM_COMPOSITION_ENDED (WM_APP + 0x60)   /* to the desktop window; wParam: the error */
extern BOOL dwm_bridge_stop( BOOL clear );
extern BOOL dwm_clock_stop(void);

/* The class shadow (CS_DROPSHADOW) through the backend-neutral WexWmSetClassShadow. Under Wayland the surface may not
 * exist yet when the window is shown, so the request is repeated for about half a second; under X11 a window without
 * an identity publishes its own flag (winex11), as before. */
struct class_shadow
{
    HWND hwnd;
    BOOL shadow;
};

static DWORD WINAPI class_shadow_proc( void *arg )
{
    struct class_shadow *job = arg;
    int tries;

    /* only a show is repeated, and only while the window is still shown: a later hide must not be overtaken */
    for (tries = 0; tries < 10 && IsWindow( job->hwnd ) && IsWindowVisible( job->hwnd ); tries++)
    {
        if (WexWmSetClassShadow( job->hwnd, job->shadow ) != ERROR_NOT_READY) break;
        Sleep( 50 );
    }
    HeapFree( GetProcessHeap(), 0, job );
    return 0;
}

static void class_shadow( HWND hwnd, BOOL shadow )
{
    struct class_shadow *job;
    DWORD backend, capabilities;
    HANDLE thread;

    if (WexWmSetClassShadow( hwnd, shadow ) != ERROR_NOT_READY) return;
    if (!shadow) return;   /* a hide of a window without a surface has nothing to remove */
    if (WexWmGetCapabilities( &backend, &capabilities ) || backend != WEX_WM_BACKEND_WAYLAND) return;
    if (!(job = HeapAlloc( GetProcessHeap(), 0, sizeof(*job) ))) return;
    job->hwnd = hwnd;
    job->shadow = shadow;
    if ((thread = CreateThread( NULL, 0, class_shadow_proc, job, 0, NULL ))) CloseHandle( thread );
    else HeapFree( GetProcessHeap(), 0, job );
}

static void CALLBACK composition_shadow_event( HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                               LONG object, LONG child, DWORD thread, DWORD time )
{
    BOOL shadow = FALSE;
    if (!hwnd || object != OBJID_WINDOW || child != CHILDID_SELF ||
        GetAncestor( hwnd, GA_ROOT ) != hwnd ||
        !(GetClassLongW( hwnd, GCL_STYLE ) & CS_DROPSHADOW)) return;
    if (event == EVENT_OBJECT_SHOW)
        SystemParametersInfoW( SPI_GETDROPSHADOW, 0, &shadow, 0 );
    /* Cross-process property reads can be zero (X11). In that case winex11 publishes
     * _WEX_DROPSHADOW on the X window and compose.c reads it directly. */
    class_shadow( hwnd, shadow );
}

#define IDHK_TASKLIST 1   /* Ctrl+Esc on the shell window */
#define IDHK_SNAPSHOT 2   /* only to ask whether Print Screen is another program's */
#define WM_SNAPSHOT (WM_APP + 0x61)   /* to the desktop window; wParam: only the active window, lParam: the MOD_ flags */

/* Print Screen puts a picture of all monitors on the clipboard, with Alt one of the active window as it is seen */
static void snapshot( BOOL active, UINT modifiers )
{
    RECT rect, screen;
    HDC hdc, mem;
    HBITMAP bitmap;
    BOOL done;

    /* a program that took the key gets it alone */
    if (!RegisterHotKey( shell_desktop, IDHK_SNAPSHOT, modifiers, VK_SNAPSHOT )) return;
    UnregisterHotKey( shell_desktop, IDHK_SNAPSHOT );

    SetRect( &screen, 0, 0, GetSystemMetrics( SM_CXVIRTUALSCREEN ), GetSystemMetrics( SM_CYVIRTUALSCREEN ) );
    OffsetRect( &screen, GetSystemMetrics( SM_XVIRTUALSCREEN ), GetSystemMetrics( SM_YVIRTUALSCREEN ) );
    rect = screen;
    if (active)
    {
        HWND hwnd = GetForegroundWindow();
        MONITORINFO info = { sizeof(info) };

        if (!hwnd) return;
        if (FAILED(DwmGetWindowAttribute( hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect) )) &&
            !GetWindowRect( hwnd, &rect )) return;
        /* a maximized window's frame lies outside its monitor */
        if (IsZoomed( hwnd ) && GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST ), &info ))
            screen = info.rcMonitor;
        if (!IntersectRect( &rect, &rect, &screen )) return;
    }

    hdc = GetDC( NULL );
    mem = CreateCompatibleDC( hdc );
    if ((bitmap = CreateCompatibleBitmap( hdc, rect.right - rect.left, rect.bottom - rect.top )))
    {
        HGDIOBJ old = SelectObject( mem, bitmap );
        done = BitBlt( mem, 0, 0, rect.right - rect.left, rect.bottom - rect.top, hdc, rect.left, rect.top, SRCCOPY );
        SelectObject( mem, old );
        if (done && OpenClipboard( shell_desktop ))
        {
            EmptyClipboard();
            if (SetClipboardData( CF_BITMAP, bitmap )) bitmap = NULL;
            CloseClipboard();
        }
        if (bitmap) DeleteObject( bitmap );
    }
    DeleteDC( mem );
    ReleaseDC( NULL, hdc );
}

static WNDPROC desktop_orig_wndproc;

/* window procedure for the desktop window */
static LRESULT WINAPI desktop_wnd_proc( HWND hwnd, UINT message, WPARAM wp, LPARAM lp )
{
    TRACE( "got msg %04x wp %Ix lp %Ix\n", message, wp, lp );

    switch(message)
    {
    case WM_COMPOSITION_ENDED:
        if (!composition_running) return 0;
        composition_stop( TRUE );
        composition_failed( wp );
        return 0;

    case WM_SNAPSHOT:
        snapshot( wp, lp );
        return 0;

    case WM_SYSCOMMAND:
        switch(wp & 0xfff0)
        {
        case SC_CLOSE:
            if (shell_mode) power_mgmt_show_shutdown_dialog( hwnd );   /* Alt+F4 on the Windows desktop */
            else ExitWindows( 0, 0 );
            return 0;
        case SC_TASKLIST:
            /* Ctrl+Esc and the Windows key reach the shell window as on Windows: they open (or close) Start */
            if (shell_mode)
            {
                startmenu_toggle();
                return 0;
            }
            break;
        }
        break;

    case WM_HOTKEY:
        if (wp == IDHK_TASKLIST) PostMessageW( hwnd, WM_SYSCOMMAND, SC_TASKLIST, 0 );
        return 0;

    case WM_CLOSE:
        /* wineserver posts this when no other program uses the desktop any more (also when a thread of ours that
         * used it ends): a plain desktop goes away then, the shell stays.  Sent, it is someone closing it. */
        if (!shell_mode) PostQuitMessage(0);
        else if (InSendMessage()) power_mgmt_show_shutdown_dialog( hwnd );
        return 0;

    case WM_SETCURSOR:
        return (LRESULT)SetCursor( LoadCursorA( 0, (LPSTR)IDC_ARROW ) );

    case WM_NCHITTEST:
        return HTCLIENT;

    case WM_ERASEBKGND:
        return TRUE;

    case WM_DISPLAYCHANGE:
    {
        LRESULT result = desktop_orig_wndproc( hwnd, message, wp, lp );
        int new_w = LOWORD(lp);
        int new_h = HIWORD(lp);
        if (!new_w || !new_h)
        {
            new_w = GetSystemMetrics(SM_CXSCREEN);
            new_h = GetSystemMetrics(SM_CYSCREEN);
        }
        TRACE("desktop_wnd_proc: WM_DISPLAYCHANGE %dx%d @ %Id bpp\n", new_w, new_h, wp);
        if (shell_mode)
        {
            desktop_view_on_display_change(new_w, new_h);
        }
        return result;
    }

    case WM_DPICHANGED:
        if (shell_mode)
            desktop_view_on_display_change(GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
        /* The desktop window is anchored at the screen origin; do not move it to the suggested rect. */
        RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
        return 0;

    case WM_SIZE:
    {
        int new_w = LOWORD(lp);
        int new_h = HIWORD(lp);
        if (shell_mode && (wp == SIZE_RESTORED || wp == SIZE_MAXIMIZED) && new_w && new_h)
        {
            desktop_view_on_display_change(new_w, new_h);
        }
        break;
    }

    case WM_SETTINGCHANGE:
        if (wp == SPI_SETDESKWALLPAPER)
        {
            /* user32 tells this window of every change, also of one that is not saved or not announced to all windows */
            SystemParametersInfoW( SPI_SETDESKWALLPAPER, 0, NULL, FALSE );   /* forgets the value this process knows */
            desktop_view_wallpaper_changed();
        }
        return 0;

    case WM_PARENTNOTIFY:
        handle_parent_notify( (HWND)lp, wp );
        return 0;

    case WM_LBUTTONDBLCLK:
        return 0;

    case WM_KEYDOWN:
    case WM_KEYUP:
        if (shell_mode && desktop_view_get_hwnd())
            return SendMessageW( desktop_view_get_hwnd(), message, wp, lp );
        break;

    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            BeginPaint( hwnd, &ps );
            if (shell_mode)
            {
                /* The bottommost desktop view paints the wallpaper and icons.
                 * Painting them again on the X11 parent can cover application
                 * windows while a display change is being redrawn. */
                if (!desktop_view_get_hwnd()) PaintDesktop( ps.hdc );
            }
            EndPaint( hwnd, &ps );
        }
        return 0;
    }

    return desktop_orig_wndproc( hwnd, message, wp, lp );
}

static HWND shell_hwnd;

/* The Windows key alone (down and up with no other key between) opens Start; with another key it is a shortcut */
static LRESULT CALLBACK winkey_hook( int code, WPARAM wp, LPARAM lp )
{
    static BOOL win_down, win_used;
    const KBDLLHOOKSTRUCT *kb = (const KBDLLHOOKSTRUCT *)lp;

    if (code == HC_ACTION)
    {
        BOOL win = kb->vkCode == VK_LWIN || kb->vkCode == VK_RWIN;
        BOOL down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;

        pointer_rings_key( kb->vkCode, down );

        if (kb->vkCode == VK_SNAPSHOT)
        {
            static BOOL held;

            if (down && !held)
            {
                BOOL alt = !!(kb->flags & LLKHF_ALTDOWN);
                UINT modifiers = (alt ? MOD_ALT : 0) | (GetAsyncKeyState( VK_CONTROL ) < 0 ? MOD_CONTROL : 0) |
                                 (GetAsyncKeyState( VK_SHIFT ) < 0 ? MOD_SHIFT : 0) | (win_down ? MOD_WIN : 0);
                PostMessageW( shell_hwnd, WM_SNAPSHOT, alt, modifiers );
            }
            held = down;
        }

        /* Alt+Tab: the switcher takes Tab and its navigation keys */
        if (alttab_key( kb->vkCode, down )) return 1;

        if (win && down)
        {
            if (!win_down) win_used = FALSE;
            win_down = TRUE;
        }
        else if (win)
        {
            if (win_down && !win_used)
            {
                shell_key_pressed();
                PostMessageW( shell_hwnd, WM_SYSCOMMAND, SC_TASKLIST, 0 );
            }
            win_down = FALSE;
        }
        else if (down && win_down)
        {
            win_used = TRUE;
            /* NoWinKeys: the Windows key still opens Start by itself, its combinations do nothing */
            if (shell_restricted( L"NoWinKeys" )) return 1;
        }
        /* Ctrl+Esc, not Ctrl+Shift+Esc (Task Manager) */
        else if (down && kb->vkCode == VK_ESCAPE && GetAsyncKeyState( VK_CONTROL ) < 0 &&
                 GetAsyncKeyState( VK_SHIFT ) >= 0 && !(kb->flags & LLKHF_ALTDOWN)) shell_key_pressed();
    }
    return CallNextHookEx( NULL, code, wp, lp );
}

/* Set the shell window if appropriate for the current desktop. We should set
   the shell window on the "Default" desktop on a visible window station, but
   not for other desktops. */
static void set_shell_window( HWND hwnd )
{
    HWINSTA winsta;
    USEROBJECTFLAGS flags;
    HDESK desk;
    WCHAR desk_name[MAX_PATH];

    if (!(winsta = GetProcessWindowStation()) ||
        !GetUserObjectInformationW( winsta, UOI_FLAGS, &flags, sizeof(flags), NULL ) ||
        !(flags.dwFlags & WSF_VISIBLE))
    {
        return;
    }

    if (!(desk = GetThreadDesktop( GetCurrentThreadId() )) ||
        !GetUserObjectInformationW( desk, UOI_NAME, desk_name, ARRAY_SIZE( desk_name ), NULL ) ||
        wcscmp( desk_name, L"Default" ))
    {
        return;
    }

    SetShellWindow( hwnd );
    if (shell_mode)
    {
        /* what Windows does for the shell window: Ctrl+Esc, and the Windows key pressed and released alone */
        RegisterHotKey( hwnd, IDHK_TASKLIST, MOD_CONTROL, VK_ESCAPE );
        shell_hwnd = hwnd;
        SetWindowsHookExW( WH_KEYBOARD_LL, winkey_hook, explorer_hInstance, 0 );
    }
}

/* XP's message box after logging on in Safe Mode (docs/SAFE_MODE_WORKORDER.md C2), in WineExplorer's own words.
 * Until it is answered the desktop shows only its Safe Mode painting, without icons or taskbar. Yes, the default,
 * goes on; No logs off, until a restore tool can take the place of XP's System Restore (owner decision 2). Safe Mode
 * with Command Prompt starts no Explorer, so it never shows the box. */
static void safe_mode_message(void)
{
    static const WCHAR text[] =
        L"WineExplorer is running in Safe Mode.\n\n"
        L"Safe Mode starts only the services WineExplorer needs, so that you can find and fix a problem caused by a "
        L"program, a driver or a setting. Some devices and features may not be available in Safe Mode.\n\n"
        L"To keep working in Safe Mode, click Yes. To log off instead, click No.";

    desktop_view_hold_icons(TRUE);
    if (MessageBoxW(NULL, text, L"Desktop", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON1 | MB_SETFOREGROUND) == IDNO)
        ExitWindowsEx(EWX_LOGOFF | EWX_FORCEIFHUNG, 0);
    desktop_view_hold_icons(FALSE);
}

BOOL WINAPI WexShellStart(DWORD version, HWND hwnd, UINT width, UINT height,
                           BOOL show_systray, BOOL no_tray_items)
{
    USEROBJECTFLAGS uof;
    HDESK desk = GetThreadDesktop(GetCurrentThreadId());
    if (version != WEX_SHELL_VERSION || !hwnd) return FALSE;
    shell_mode = TRUE;
    shell_desktop = hwnd;
    desktop_orig_wndproc = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)desktop_wnd_proc);
    initialize_appbar();
    /* like on Windows, the desktop stays while the shell runs, with or without programs */
    if (GetUserObjectInformationW( desk, UOI_FLAGS, &uof, sizeof(uof), NULL ))
    {
        uof.dwFlags |= DF_WINE_SHELL_DESKTOP;
        /* the Wayland session: the compositor leaves Wine's windows to Wine, so win32u keeps them on the outputs
         * that there are, by the same rule as in the X11 session (explorer's /monitors) */
        if (!(uof.dwFlags & (DF_WINE_VIRTUAL_DESKTOP | DF_WINE_ROOT_DESKTOP)) &&
            GetModuleHandleW( L"winewayland.drv" )) uof.dwFlags |= DF_WINE_HOST_MONITORS;
        SetUserObjectInformationW( desk, UOI_FLAGS, &uof, sizeof(uof) );
    }

    theme_init( hwnd );
    desktop_view_create( hwnd, width, height );
    uac_agent_start();
    linux_windows_start();
    composition_follow_theme();
    shellfolder_link_media_folders();

    if (wex_safe_mode()) safe_mode_message();
    initialize_systray(FALSE, TRUE, show_systray, no_tray_items);
    set_shell_window(hwnd);
    return TRUE;
}

static BOOL composition_stop( BOOL clear )
{
    if (!dwm_bridge_stop( clear ) || !dwm_clock_stop())
    {
        WARN( "DWM shutdown incomplete; retaining compositor resources\n" );
        return FALSE;
    }
    if (composition_shadow_hook) UnhookWinEvent( composition_shadow_hook );
    composition_shadow_hook = NULL;
    WexCompositionSetEnabled( FALSE );
    composition_running = FALSE;
    return TRUE;
}

/* The effects cannot be shown here. Without composition a frame of glass would be black, so they go for the programs as well, and
 * the frames are plain ones. The next logon and the next choice of a theme try again. */
static void composition_failed( DWORD err )
{
    ERR( "The desktop effects of the theme are off until the next logon: %s (error %lu).\n",
         err == ERROR_WEX_COMPOSITION_SLOW ? "this computer draws them too slowly" :
         err == ERROR_ALREADY_EXISTS ? "another program composes the screen" :
         err == ERROR_NOT_SUPPORTED ? "the X server has not got what they need" : "composition failed", err );
    theme_drop_desktop_effects();
    SendNotifyMessageW( HWND_BROADCAST, WM_DWMCOMPOSITIONCHANGED, 0, 0 );   /* the programs let go of their glass */
}

/* From linux_windows.c, on its thread: composition ended by itself. */
void composition_ended( DWORD err )
{
    if (shell_desktop) PostMessageW( shell_desktop, WM_COMPOSITION_ENDED, err, 0 );
}

/* Composition as the theme wants it (theme_engine.c): at the start of the shell, and after another theme or a change of the
 * box "Use desktop effects". Never in Safe Mode. On the thread of the desktop and the taskbar, whose messages the hook needs. */
void composition_follow_theme(void)
{
    static BOOL started;
    DWORD value = 0, size = sizeof(value), err = ERROR_SUCCESS;
    BOOL on, was = composition_running, enabled;

    RegGetValueW( HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", L"Composition", RRF_RT_REG_DWORD, NULL, &value, &size );
    on = value == 1 && !wex_safe_mode();
    /* It ended by itself and could not be put away then (WM_COMPOSITION_ENDED). It has to start again, or nobody would draw the glass. */
    if (on && was && !WexCompositionGetEnabled( &enabled ) && !enabled)
    {
        if (!composition_stop( FALSE )) { composition_failed( ERROR_BUSY ); return; }
        was = FALSE;
    }
    if (on == was) { started = TRUE; return; }
    if (!on) composition_stop( TRUE );
    else if (shell_desktop) SendMessageW( shell_desktop, WM_THEMECHANGED, 0, 0 );  /* the desktop starts the broker (dwm.exe) */
    if (on && (composition_running = !(err = dwm_composition_start())))
        composition_shadow_hook = SetWinEventHook( EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, NULL, composition_shadow_event, 0, 0,
                                                   WINEVENT_OUTOFCONTEXT );
    if (started && composition_running != was) SendNotifyMessageW( HWND_BROADCAST, WM_DWMCOMPOSITIONCHANGED, 0, 0 );
    started = TRUE;
    TRACE( "composition %d, asked for %d\n", composition_running, on );
    if (err) composition_failed( err );
}

void WINAPI WexShellStop(void)
{
    if (!composition_stop( FALSE )) return;
    linux_windows_stop();
    if (shell_desktop && desktop_orig_wndproc)
        SetWindowLongPtrW(shell_desktop, GWLP_WNDPROC, (LONG_PTR)desktop_orig_wndproc);
    shell_desktop = NULL;
    shell_mode = FALSE;
}
