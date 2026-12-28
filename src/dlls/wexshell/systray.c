/*
 * Copyright (C) 2004 Mike Hearn, for CodeWeavers
 * Copyright (C) 2005 Robert Shearman
 * Copyright (C) 2008 Alexandre Julliard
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

#include <assert.h>

#include <windows.h>
#include <ntuser.h>
#include <commctrl.h>
#include <shellapi.h>

#include <wine/debug.h>
#include <wine/list.h>
#include <wine/wex_hotkey.h>

#include "explorer_private.h"
#include "notifyprops.h"
#include "desktop_view.h"
#include "shellfolders.h"
#include "resource.h"
#include "wexres.h"
#include "wexhost.h"
#include "wexlogon.h"
#include "wexwayland.h"
#include "linux_windows.h"
#include "shell_dpi.h"
#include "toasts.h"
#include "appmenu.h"

WINE_DEFAULT_DEBUG_CHANNEL(systray);

#define TRAY_MINIMIZE_ALL 419

/* the Windows key shortcuts of the taskbar, as on Windows XP (ids as in ReactOS) */
#define IDHK_RUN            0x1f4
#define IDHK_MINIMIZE_ALL   0x1f5
#define IDHK_RESTORE_ALL    0x1f6
#define IDHK_EXPLORE        0x1f8
#define IDHK_FIND           0x1f9
#define IDHK_SYS_PROPERTIES 0x1fd
#define IDHK_DESKTOP        0x1fe
#define IDHK_LOCK           WEX_IDHK_LOCK
#define IDHK_ATTENTION      0x200   /* Ctrl+Alt+Delete */
#define IDHK_TASKMGR        0x201   /* Ctrl+Shift+Esc */
#define TRAY_MINIMIZE_ALL_UNDO 416

struct notify_data_icon
{
    /* data for the icon bitmap */
    UINT width;
    UINT height;
    UINT planes;
    UINT bpp;
};

struct notify_data  /* platform-independent format for NOTIFYICONDATA */
{
    LONG  hWnd;
    UINT  uID;
    UINT  uFlags;
    UINT  uCallbackMessage;
    struct notify_data_icon icon_info; /* systray icon bitmap info */
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    union {
        UINT uTimeout;
        UINT uVersion;
    } u;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID  guidItem;
    struct notify_data_icon balloon_icon_info; /* balloon icon bitmap info */
    BYTE icon_data[];
};

#define ICON_DISPLAY_HIDDEN -1
#define ICON_DISPLAY_DOCKED -2

/* an individual systray icon, unpacked from the NOTIFYICONDATA and always in unicode */
struct icon
{
    struct list    entry;
    HICON          image;    /* the image to render */
    HWND           owner;    /* the HWND passed in to the Shell_NotifyIcon call */
    HWND           window;   /* the adaptor window */
    BOOL           layered;  /* whether we are using a layered window */
    HWND           tooltip;  /* Icon tooltip */
    UINT           state;    /* state flags */
    UINT           id;       /* the unique id given by the app */
    UINT           callback_message;
    int            display;  /* index in display list, or -1 if hidden */
    WCHAR          tiptext[128]; /* Tooltip text. If empty => tooltip disabled */
    WCHAR          info_text[TOAST_BALLOON_TEXT_MAX + 1];   /* info balloon text; a program's icon has 255 characters */
    WCHAR          info_title[TOAST_BALLOON_TITLE_MAX + 1]; /* info balloon title; 63 */
    UINT           info_flags;      /* flags for info balloon */
    UINT           info_timeout;    /* timeout for info balloon */
    HICON          info_icon;       /* info balloon icon */
    UINT           version;         /* notify icon api version */
    DWORD          last_active;     /* tick of the last change by the program, for "hide inactive icons" */
    BOOL           auto_hidden;     /* hidden only because it is inactive */
    int            behavior;        /* NOTIFY_*, -1 until read from the registry */
    DWORD          native_token, native_flags;
    WCHAR          native_key[300];
    BOOL           toast;           /* the shell's own, while it shows a program's notification (toasts.c) */
    BOOL           closed;          /* the user closed the balloon */
    BOOL           hot, pressed;    /* the mouse is on it, a button of it is down: for a style with plates */
};

#define WM_NATIVE_TRAY (WM_APP + 42)
#define WM_TOAST_REQUEST (WM_APP + 43)
#define TOAST_ICON_ID 0x7fffffff    /* native icons have bit 31 set */
static BOOL native_tray_input(struct icon *icon, UINT msg, WPARAM wparam);
static BOOL native_tray_init_menu(HMENU menu);
static DWORD native_menu_token;

static struct list icon_list = LIST_INIT( icon_list );

static HWND tray_window;

static unsigned int nb_displayed;

static BOOL enable_taskbar; /* show full taskbar, with dedicated systray area */
static BOOL show_systray; /* show a standalone systray window */
static BOOL enable_dock; /* allow systray icons to be docked in the host systray */
static BOOL no_tray_items; /* hide the systray and all systray icons */

static int icon_cx, icon_cy, tray_width, tray_height, tray_top;
static int start_button_width, taskbar_button_width;
static WCHAR start_label[50];

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef USER_DEFAULT_SCREEN_DPI
#define USER_DEFAULT_SCREEN_DPI 96
#endif

static struct icon *balloon_icon;
static HWND balloon_window;
static POINT balloon_pos;

#define MIN_DISPLAYED 8
#define ICON_BORDER  2

#define BALLOON_CREATE_TIMER 1
#define BALLOON_SHOW_TIMER   2

#define BALLOON_CREATE_TIMEOUT   2000
#define BALLOON_TOAST_TIMEOUT    7000
#define BALLOON_TOAST_WIDTH      300
#define BALLOON_SHOW_MIN_TIMEOUT 10000
#define BALLOON_SHOW_MAX_TIMEOUT 30000

#define WM_POPUPSYSTEMMENU  0x0313

static LRESULT WINAPI shell_traywnd_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam );
static LRESULT WINAPI tray_icon_wndproc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam );

static void show_icon( struct icon *icon );
static void hide_icon( struct icon *icon );
static BOOL delete_icon( struct icon *icon );

static WNDCLASSEXW shell_traywnd_class =
{
    .cbSize = sizeof(WNDCLASSEXW),
    .style = CS_DBLCLKS | CS_HREDRAW,
    .lpfnWndProc = shell_traywnd_proc,
    .hbrBackground = (HBRUSH)COLOR_WINDOW,
    .lpszClassName = L"Shell_TrayWnd",
};
static WNDCLASSEXW tray_icon_class =
{
    .cbSize = sizeof(WNDCLASSEXW),
    .style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS,
    .lpfnWndProc = tray_icon_wndproc,
    .lpszClassName = L"__wine_tray_icon",
};

static void do_hide_systray(void);
static void do_show_systray(void);

/* Retrieves icon record by owner window and ID */
static struct icon *get_icon(HWND owner, UINT id)
{
    struct icon *this;

    /* search for the icon */
    LIST_FOR_EACH_ENTRY( this, &icon_list, struct icon, entry )
        if ((this->id == id) && (this->owner == owner)) return this;

    return NULL;
}

static void init_common_controls(void)
{
    static BOOL initialized = FALSE;

    if (!initialized)
    {
        INITCOMMONCONTROLSEX init_tooltip;

        init_tooltip.dwSize = sizeof(INITCOMMONCONTROLSEX);
        init_tooltip.dwICC = ICC_TAB_CLASSES|ICC_STANDARD_CLASSES;

        InitCommonControlsEx(&init_tooltip);
        initialized = TRUE;
    }
}

/* Creates tooltip window for icon. */
static void create_tooltip(struct icon *icon)
{
    TTTOOLINFOW ti;

    init_common_controls();
    icon->tooltip = CreateWindowExW( WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP,
                                     CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                     icon->window, NULL, NULL, NULL );

    ZeroMemory(&ti, sizeof(ti));
    ti.cbSize = sizeof(TTTOOLINFOW);
    ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
    ti.hwnd = icon->window;
    ti.uId = (UINT_PTR)icon->window;
    ti.lpszText = icon->tiptext;
    SendMessageW(icon->tooltip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}

static void set_balloon_position( struct icon *icon )
{
    RECT rect;
    POINT pos;

    GetWindowRect( icon->window, &rect );
    pos.x = (rect.left + rect.right) / 2;
    pos.y = (rect.top + rect.bottom) / 2;
    SendMessageW( balloon_window, TTM_TRACKPOSITION, 0, MAKELONG( pos.x, pos.y ));
}

static void update_systray_balloon_position(void)
{
    RECT rect;
    POINT pos;

    if (!balloon_icon) return;
    GetWindowRect( balloon_icon->window, &rect );
    pos.x = (rect.left + rect.right) / 2;
    pos.y = (rect.top + rect.bottom) / 2;
    if (pos.x == balloon_pos.x && pos.y == balloon_pos.y) return; /* nothing changed */
    balloon_pos = pos;
    SendMessageW( balloon_window, TTM_TRACKPOSITION, 0, MAKELONG( pos.x, pos.y ));
}

static BOOL notify_owner( struct icon *icon, UINT msg, LPARAM lparam );

/* A click on a balloon closes it and tells the icon's program, as on XP. (comctl32's tooltips have no close button.) */
static LRESULT CALLBACK balloon_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR data )
{
    struct icon *icon = balloon_icon;

    switch (msg)
    {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONUP:
        if (hwnd != balloon_window || !icon) break;
        icon->closed = TRUE;
        SetTimer( icon->window, BALLOON_SHOW_TIMER, 0, NULL );
        if (!icon->toast) notify_owner( icon, NIN_BALLOONUSERCLICK, 0 );    /* may delete the icon */
        return 0;
    case WM_NCDESTROY:
        RemoveWindowSubclass( hwnd, balloon_proc, id );
        break;
    }
    return DefSubclassProc( hwnd, msg, wparam, lparam );
}

static void balloon_create_timer( struct icon *icon )
{
    TTTOOLINFOW ti;

    init_common_controls();
    balloon_window = CreateWindowExW( WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
                                      WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX | TTS_BALLOON | TTS_CLOSE,
                                      CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                      icon->window, NULL, NULL, NULL );
    SetWindowSubclass( balloon_window, balloon_proc, 1, 0 );

    memset( &ti, 0, sizeof(ti) );
    ti.cbSize = sizeof(TTTOOLINFOW);
    ti.hwnd = icon->window;
    ti.uId = (UINT_PTR)icon->window;
    ti.uFlags = TTF_TRACK | TTF_IDISHWND;
    ti.lpszText = icon->info_text;
    SendMessageW( balloon_window, TTM_ADDTOOLW, 0, (LPARAM)&ti );
    if (icon->toast) SendMessageW( balloon_window, TTM_SETMAXTIPWIDTH, 0, shell_scale( BALLOON_TOAST_WIDTH ) );
    if ((icon->info_flags & NIIF_ICON_MASK) == NIIF_USER)
    {
        SendMessageW( balloon_window, TTM_SETTITLEW, (WPARAM)icon->info_icon, (LPARAM)icon->info_title );
    }
    else
    {
        UINT info_flags_wparam = icon->info_flags & NIIF_ERROR;

        if (icon->info_flags & NIIF_LARGE_ICON)
            info_flags_wparam += TTI_ERROR;
        SendMessageW( balloon_window, TTM_SETTITLEW, info_flags_wparam, (LPARAM)icon->info_title );
    }
    balloon_icon = icon;
    balloon_pos.x = balloon_pos.y = MAXLONG;
    update_systray_balloon_position();
    SendMessageW( balloon_window, TTM_TRACKACTIVATE, TRUE, (LPARAM)&ti );
    KillTimer( icon->window, BALLOON_CREATE_TIMER );
    SetTimer( icon->window, BALLOON_SHOW_TIMER, icon->info_timeout, NULL );
}

static BOOL show_balloon( struct icon *icon )
{
    if (!enable_taskbar && !show_systray) return FALSE;  /* systray has been hidden */
    if (icon->display == ICON_DISPLAY_HIDDEN) return FALSE;  /* not displayed */
    if (!icon->info_text[0]) return FALSE;  /* no balloon */
    balloon_icon = icon;
    icon->closed = FALSE;
    SetTimer( icon->window, BALLOON_CREATE_TIMER, icon->toast ? 0 : BALLOON_CREATE_TIMEOUT, NULL );
    return TRUE;
}

static void hide_balloon( struct icon *icon )
{
    if (!balloon_icon) return;
    if (balloon_window)
    {
        HWND window = balloon_window;

        balloon_window = 0;     /* its TTN_POP is not the user's */
        KillTimer( balloon_icon->window, BALLOON_SHOW_TIMER );
        DestroyWindow( window );
    }
    else KillTimer( balloon_icon->window, BALLOON_CREATE_TIMER );
    balloon_icon = NULL;
}

static void show_next_balloon(void)
{
    struct icon *icon;

    LIST_FOR_EACH_ENTRY( icon, &icon_list, struct icon, entry )
        if (show_balloon( icon )) return;
    toasts_pump();
}

static void update_balloon( struct icon *icon )
{
    if (balloon_icon == icon)
    {
        hide_balloon( icon );
        show_balloon( icon );
    }
    else if (!balloon_icon)
    {
        show_balloon( icon );
    }
}

static void balloon_timer( struct icon *icon )
{
    icon->info_text[0] = 0;  /* clear text now that balloon has been shown */
    hide_balloon( icon );
    if (icon->toast)
    {
        toasts_balloon_ended( icon->closed );   /* removes the icon and shows the next balloon */
        return;
    }
    show_next_balloon();
}

/* Synchronize tooltip text with tooltip window */
static void update_tooltip_text(struct icon *icon)
{
    TTTOOLINFOW ti;

    ZeroMemory(&ti, sizeof(ti));
    ti.cbSize = sizeof(TTTOOLINFOW);
    ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
    ti.hwnd = icon->window;
    ti.uId = (UINT_PTR)icon->window;
    ti.lpszText = icon->tiptext;

    SendMessageW(icon->tooltip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
}

static RECT get_tray_clock_rect(void)
{
    RECT rc;
    int clock_width = taskbar_settings_get()->show_clock ? tray_clock_width() : 0;
    rc.right = tray_width - TASKBAR_SIZE( tray_margin );
    rc.left = rc.right - clock_width;
    rc.top = tray_top + TASKBAR_SIZE( tray_margin );
    rc.bottom = tray_top + tray_height - TASKBAR_SIZE( tray_margin );
    return rc;
}

static void place_clock(void)
{
    RECT rc = get_tray_clock_rect();
    int margin = TASKBAR_SIZE( tray_margin );

    tray_clock_resize( rc.left + margin, rc.top + margin, rc.right - rc.left - 2 * margin, rc.bottom - rc.top - 2 * margin );
}

/* the size of an icon's window: the picture with a border, or the place of the style with room for a plate */
static void update_icon_size(void)
{
    int width = enable_taskbar ? TASKBAR_SIZE( tray_icon ) : 0;

    icon_cx = width ? width : shell_metric( SM_CXSMICON ) + 2 * shell_scale( ICON_BORDER );
    icon_cy = width ? TASKBAR_SIZE( first_row ) : shell_metric( SM_CYSMICON ) + 2 * shell_scale( ICON_BORDER );
}

#define INACTIVE_AFTER (5 * 60 * 1000)
static BOOL tray_expanded;
static DWORD tray_expanded_hover_tick;

static void refresh_inactive_icons(void);

/* ---- Customize Notifications: per icon behavior ---- */

static const WCHAR behavior_key[] = L"Software\\WineExplorer\\TrayIcons";

static void icon_key( struct icon *icon, WCHAR *key )
{
    WCHAR path[MAX_PATH] = L"", *name;
    DWORD pid = 0, len = MAX_PATH;
    HANDLE process;

    if (icon->native_key[0]) { lstrcpynW(key, icon->native_key, 300); return; }

    GetWindowThreadProcessId( icon->owner, &pid );
    if ((process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid )))
    {
        QueryFullProcessImageNameW( process, 0, path, &len );
        CloseHandle( process );
    }
    name = wcsrchr( path, '\\' );
    swprintf( key, 300, L"%s|%u", name ? name + 1 : L"unknown", icon->id );
    CharLowerW( key );
}

static int icon_behavior( struct icon *icon )
{
    if (icon->behavior < 0)
    {
        WCHAR key[300];
        DWORD val = NOTIFY_HIDE_WHEN_INACTIVE, size = sizeof(val);

        icon_key( icon, key );
        if (RegGetValueW( HKEY_CURRENT_USER, behavior_key, key, RRF_RT_REG_DWORD, NULL, &val, &size )) val = NOTIFY_HIDE_WHEN_INACTIVE;
        icon->behavior = val <= NOTIFY_ALWAYS_SHOW ? val : NOTIFY_HIDE_WHEN_INACTIVE;
    }
    return icon->behavior;
}

int systray_enum_icons( TRAY_ICON_INFO *out, int max )
{
    struct icon *icon;
    int n = 0;

    LIST_FOR_EACH_ENTRY( icon, &icon_list, struct icon, entry )
    {
        if (n >= max) break;
        if (!icon->window || (icon->state & NIS_HIDDEN) || icon->toast) continue;
        icon_key( icon, out[n].key );
        lstrcpynW( out[n].text, icon->tiptext[0] ? icon->tiptext : out[n].key, ARRAY_SIZE(out[n].text) );
        out[n].icon = icon->image ? CopyIcon( icon->image ) : NULL;
        out[n].behavior = icon_behavior( icon );
        n++;
    }
    return n;
}

void systray_set_behavior( const WCHAR *key, int behavior )
{
    HKEY hkey;
    DWORD val = behavior;

    if (behavior < NOTIFY_HIDE_WHEN_INACTIVE || behavior > NOTIFY_ALWAYS_SHOW) return;

    if (!RegCreateKeyExW( HKEY_CURRENT_USER, behavior_key, 0, NULL, 0, KEY_WRITE, NULL, &hkey, NULL ))
    {
        RegSetValueExW( hkey, key, 0, REG_DWORD, (BYTE *)&val, sizeof(val) );
        RegCloseKey( hkey );
    }
    systray_reset_behaviors();
}

void systray_reset_behaviors(void)
{
    struct icon *icon;

    LIST_FOR_EACH_ENTRY( icon, &icon_list, struct icon, entry ) if (!icon->toast) icon->behavior = -1;
    if (tray_window) refresh_inactive_icons();
}

static BOOL setting_hide_inactive(void)
{
    return taskbar_settings_get()->hide_inactive_icons;
}

static BOOL chevron_visible(void)
{
    struct icon *icon;

    if (!setting_hide_inactive()) return FALSE;
    if (tray_expanded) return TRUE;
    LIST_FOR_EACH_ENTRY( icon, &icon_list, struct icon, entry )
        if (icon->auto_hidden && !(icon->state & NIS_HIDDEN)) return TRUE;
    return FALSE;
}

static SIZE get_tray_chevron_size(void)
{
    SIZE size = { shell_metric( SM_CXSMICON ), shell_metric( SM_CYSMICON ) };
    HTHEME theme = theme_open( tray_window, tray_expanded ? L"TrayNotifyHorizOpen::Button" : L"TrayNotifyHoriz::Button" );

    if (theme)
    {
        SIZE themed;
        if (shell_theme_part_size( theme, NULL, BP_PUSHBUTTON, PBS_DEFAULTED, &themed ) &&
            themed.cx > 0 && themed.cy > 0) size = themed;
        CloseThemeData( theme );
    }
    if (theme_taskbar_sizes()->tray_icon)   /* the arrow has a place like an icon's */
    {
        size.cx = TASKBAR_SIZE( tray_icon );
        size.cy = TASKBAR_SIZE( first_row );
    }
    return size;
}

static RECT get_tray_notify_rect(void)
{
    RECT rc;
    RECT background = {0, 0, 200, 30}, content;
    HTHEME theme = theme_open( tray_window, L"TrayNotifyHoriz::TrayNotify" );
    int clock_width = taskbar_settings_get()->show_clock ? tray_clock_width() : 0;
    int icons_width = nb_displayed > 0 ? (nb_displayed * icon_cx + TASKBAR_SIZE( tray_gap )) : 0;
    int left_padding = chevron_visible() ? get_tray_chevron_size().cx : 0;
    int total_width;

    /* The theme's left transition remains when the chevron is hidden.
     * Keep icons inside its content area rather than over that transition. */
    if (theme)
    {
        if (SUCCEEDED( GetThemeBackgroundContentRect( theme, NULL, TNP_BACKGROUND, 0,
                                                     &background, &content ) ))
            left_padding = max( left_padding, shell_scale( content.left - background.left ) );
        CloseThemeData( theme );
    }
    total_width = clock_width + icons_width + TASKBAR_SIZE( tray_gap ) + left_padding;

    rc.right = tray_width - TASKBAR_SIZE( tray_margin );
    rc.left = rc.right - total_width;
    rc.top = tray_top + TASKBAR_SIZE( tray_margin );
    rc.bottom = tray_top + tray_height - TASKBAR_SIZE( tray_margin );
    return rc;
}

static RECT get_tray_chevron_rect(void)
{
    RECT notify = get_tray_notify_rect(), rect;
    SIZE size = get_tray_chevron_size();
    int first = TASKBAR_SIZE( first_row );
    int height = min( size.cy, first );
    int top = tray_top + (first - height) / 2;

    SetRect( &rect, notify.left, top, notify.left + size.cx, top + height );
    return rect;
}

/* get the position of an icon in the tray */
static POINT get_icon_pos( struct icon *icon )
{
    POINT pos;

    if (enable_taskbar)
    {
        RECT rcClock = get_tray_clock_rect();
        int icons_width = nb_displayed * icon_cx;
        pos.x = rcClock.left - TASKBAR_SIZE( tray_gap ) - icons_width + (icon->display * icon_cx);
        pos.y = tray_top + (TASKBAR_SIZE( first_row ) - icon_cy) / 2;   /* the icons stay in the first row */
    }
    else
    {
        pos.x = icon_cx * icon->display;
        pos.y = 0;
    }

    return pos;
}

#define IDT_AUTOHIDE 9998
#define IDT_THEMEREDRAW 9997
#define IDT_ICON_AGING 9996
#define IDT_FULLSCREEN_GONE 9993   /* while the taskbar is lowered: is the full-screen window still there? (B408) */
static BOOL taskbar_hidden;
static BOOL tray_polling;
/* the foreground window is a full-screen window on the taskbar's monitor: the taskbar is not topmost, below it (as Windows
 * does, and the compositor then lets an opaque full-screen window be scanned out); the window it is below */
static BOOL fullscreen_app;
static HWND abn_windows[32];   /* the windows of the 53 notices not yet ended by a 54 */

/* ABN_FULLSCREENAPP follows the FULLSCREENENTER/EXIT notices as a set of windows: TRUE when it goes from empty to not empty,
 * FALSE when it is empty again (53 A, 53 B, 54 A leaves it on); the lowering follows the walk (Windows 10, probe a18, case 47c:
 * the notice comes at the show of a full-screen popup that does not have the foreground, and the taskbar stays on top) */
static void abn_update( DWORD code, HWND hwnd )
{
    BOOL was = FALSE, now = FALSE;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(abn_windows); i++) if (abn_windows[i]) { was = TRUE; break; }
    for (i = 0; i < ARRAY_SIZE(abn_windows); i++)
    {
        if (abn_windows[i] && (!IsWindow( abn_windows[i] ) || (code == 54 && abn_windows[i] == hwnd))) abn_windows[i] = NULL;
        else if (code == 53 && abn_windows[i] == hwnd) code = 0;   /* already in */
    }
    /* only the windows of the taskbar's monitor count; the 54 removal is by window whatever the monitor */
    if (code == 53 && IsWindow( hwnd ) && MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST ) == MonitorFromWindow( tray_window, MONITOR_DEFAULTTONEAREST ))
        for (i = 0; i < ARRAY_SIZE(abn_windows); i++) if (!abn_windows[i]) { abn_windows[i] = hwnd; break; }
    for (i = 0; i < ARRAY_SIZE(abn_windows); i++) if (abn_windows[i]) { now = TRUE; break; }
    if (now != was) appbar_notify_fullscreen( now );
}
static HWND fullscreen_hwnd;
static DWORD fullscreen_tid;
#define WM_TRAY_FSCHECK (WM_APP + 33)
#define WM_TRAY_HIGHCONTRAST (WM_APP + 35)   /* a program switched high contrast */
#define WM_TRAY_RELOWER (WM_APP + 34)   /* the taskbar was shown again while lowered: below the full-screen window once more */
#define WM_TRAY_FSDUMP_CODE 0xD0D0   /* WM_TRAY_FSCHECK with this code writes the ring instead */
static void lower_tray(void);

static void update_tray_timer(void)
{
    BOOL needed = enable_taskbar && (taskbar_settings_get()->autohide || tray_expanded);

    if (needed == tray_polling) return;
    tray_polling = needed;
    if (needed) tray_polling = SetTimer(tray_window, IDT_AUTOHIDE, 150, NULL) != 0;
    else KillTimer(tray_window, IDT_AUTOHIDE);
}

static void arm_icon_aging(void)
{
    struct icon *icon;
    DWORD now = GetTickCount(), delay = INFINITE;

    KillTimer(tray_window, IDT_ICON_AGING);
    if (!setting_hide_inactive() || tray_expanded) return;
    LIST_FOR_EACH_ENTRY(icon, &icon_list, struct icon, entry)
    {
        DWORD age, remaining;
        if (!icon->window || (icon->state & NIS_HIDDEN) || icon->auto_hidden ||
            icon->display == ICON_DISPLAY_HIDDEN ||
            icon_behavior(icon) != NOTIFY_HIDE_WHEN_INACTIVE) continue;
        age = now - icon->last_active;
        remaining = age > INACTIVE_AFTER ? 1 : INACTIVE_AFTER + 1 - age;
        delay = min(delay, remaining);
    }
    if (delay != INFINITE) SetTimer(tray_window, IDT_ICON_AGING, delay, NULL);
}

static const WCHAR rows_key[] = L"Software\\WineExplorer\\Taskbar";
static int tray_rows;   /* rows of task buttons; an unlocked taskbar is made taller by dragging its top edge */

static int max_rows(void)
{
    int first = TASKBAR_SIZE( first_row );
    int pitch = max( 1, TASKBAR_SIZE( row_pitch ) );
    return max( 1, (GetSystemMetrics( SM_CYSCREEN ) / 2 - first) / pitch + 1 );
}

/* an unlocked taskbar with a visual style has a sizing border of four pixels above the Start button */
static void update_tray_top(void)
{
    if (!tray_rows)
    {
        DWORD rows = 1, size = sizeof(rows);
        RegGetValueW( HKEY_CURRENT_USER, rows_key, L"Rows", RRF_RT_REG_DWORD, NULL, &rows, &size );
        tray_rows = rows;
    }
    tray_rows = max( 1, min( tray_rows, max_rows() ));
    tray_top = taskbar_settings_get()->lock_taskbar ? 0 : TASKBAR_SIZE( sizing_border );
    tray_height = TASKBAR_SIZE( first_row ) + (tray_rows - 1) * TASKBAR_SIZE( row_pitch );
}

static BOOL sizing_rows;

/* the top edge of an unlocked taskbar changes its height */
static BOOL on_sizing_edge( int y )
{
    return !taskbar_settings_get()->lock_taskbar && y >= 0 && y < max( tray_top, shell_scale( 3 ) );
}

static void place_start_button(void)
{
    /* the Start button stays in the first row */
    startbutton_resize( theme_taskbar_sizes()->start_left, tray_top + TASKBAR_SIZE( start_top ), start_button_width,
                        TASKBAR_SIZE( first_row ) - TASKBAR_SIZE( start_less ) );
}

/* Always on top, auto-hide and the work area follow the taskbar settings */
static void position_taskbar(void)
{
    TASKBAR_SETTINGS *s = taskbar_settings_get();
    int screen_h = GetSystemMetrics( SM_CYSCREEN );
    int total = tray_top + tray_height;
    int y = (s->autohide && taskbar_hidden) ? screen_h - 2 : screen_h - total;
    /* like Windows XP: the taskbar only takes its place out of the work area when it stays on top and does not hide */
    BOOL reserves = !s->autohide && s->always_on_top;
    RECT shown = { 0, screen_h - total, tray_width, screen_h };

    appbar_publish_reservation(tray_window, ABE_BOTTOM, reserves ? total : 0);
    SetWindowPos( tray_window, (s->always_on_top || s->autohide) ? HWND_TOPMOST : HWND_NOTOPMOST, 0, y,
                  tray_width, total, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS | (fullscreen_app ? SWP_NOZORDER : 0) );
    if (fullscreen_app) lower_tray();   /* showing it again puts it at the top of the non-topmost band, above the window */
    /* Off-screen auto-hide pixels cannot be reused when the tray is revealed. */
    RedrawWindow( tray_window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW );
    appbar_taskbar_placed( &shown, reserves );
}

static void autohide_tick(void)
{
    TASKBAR_SETTINGS *s = taskbar_settings_get();
    int screen_h = GetSystemMetrics( SM_CYSCREEN );
    POINT pt;
    BOOL over;

    if (!s->autohide)
    {
        if (taskbar_hidden) { taskbar_hidden = FALSE; position_taskbar(); }
        return;
    }
    GetCursorPos( &pt );
    over = pt.y >= (taskbar_hidden ? screen_h - 1 : screen_h - tray_top - tray_height);
    if (over && taskbar_hidden) { taskbar_hidden = FALSE; position_taskbar(); }
    else if (!over && !taskbar_hidden && !startmenu_view_is_open() &&
             GetAncestor( GetForegroundWindow(), GA_ROOT ) != tray_window && !GetCapture())
    {
        taskbar_hidden = TRUE;
        position_taskbar();
    }
}

/* A window that is not the desktop, the shell, the taskbar or a menu of it */
static BOOL is_shell_window(HWND hwnd)
{
    WCHAR name[32];

    if (hwnd == GetDesktopWindow() || hwnd == GetShellWindow() || GetAncestor( hwnd, GA_ROOT ) == tray_window) return TRUE;
    if (!GetClassNameW( hwnd, name, ARRAY_SIZE(name) )) return FALSE;
    return !wcscmp( name, L"Progman" ) || !wcscmp( name, L"WorkerW" ) || !wcscmp( name, L"Shell_TrayWnd" ) ||
           !wcscmp( name, L"SHELLDLL_DefView" ) || !wcscmp( name, L"#32768" );
}

/* Windows' rule (ReactOS traywnd.cpp, HSHELL_RUDEAPPACTIVATED; confirmed on Windows 10 19045): only the foreground window counts,
 * only when it is visible, not minimized, not the shell, has no caption and its rectangle contains the taskbar's monitor. The taskbar then drops its topmost status and goes below that
 * window, and the appbars hear ABN_FULLSCREENAPP(TRUE); any other foreground window (Alt+Tab, the Win key, Start), or the
 * window leaving the monitor, puts it back on top (FALSE). Called on every event that can change it, the restore first. */
/* Windows 10 (probes a5, a6): a captioned window at exactly the monitor's rectangle, or maximized normally, does not take it; a
 * caption-less one whose rectangle contains the monitor's does (8 px larger on each side too), tool and topmost windows
 * included (a10); an iconic one gives it back. The shell's desktop view (SHELLDLL_DefView, a screen-sized caption-less popup
 * here) is the shell: a click on the desktop gives the taskbar back (batch 1254, popups stage: the clock's tooltip was covered). */
static BOOL qualifies_fullscreen(HWND hwnd)
{
    HMONITOR monitor;

    return hwnd && IsWindow( hwnd ) && IsWindowVisible( hwnd ) && !IsIconic( hwnd ) && !is_shell_window( hwnd ) &&
           wex_window_covers_monitor( hwnd, FALSE, &monitor ) &&
           monitor == MonitorFromWindow( tray_window, MONITOR_DEFAULTTONEAREST );
}

/* BINT-37: the rule is evaluated at once on each trigger (a SHELLHOOK message: CREATED, DESTROYED, RUDEAPPACTIVATED,
 * MONITORCHANGED, FULLSCREENENTER, FULLSCREENEXIT; pure z-order moves trigger nothing), against the current z-order on the
 * taskbar's monitor (Windows 10 19045, probes a5-a15): walk down from the top, skipping hidden, iconic, tool and shell
 * windows, windows of other monitors, and topmost windows that do not cover the monitor. The first window left decides: it
 * keeps the taskbar lowered when it is the remembered full-screen window, on its thread (not the shell's own, which hosts
 * every native's frame) or in its owner chain; with no valid remembered window a full-screen candidate lowers it; anything
 * else restores it. */
/* what the last evaluations saw, for finding a race afterwards (capture on failure, no tracing: the table driver asks for the ring
 * with the private message WexTrayFsDump only when a row failed) */
struct fs_walk
{
    HWND first;         /* the walk's first window */
    int index;          /* its place in the z-order (0 = the top window), counting the skipped ones */
    int skipped;        /* windows skipped before it (hidden, iconic, tool, shell, other monitor, topmost not covering) */
    int trigger_pos;    /* the trigger window's place in the z-order, -1 when it is not there */
    DWORD first_tid, first_pid;
    LONG first_ex, trigger_ex;   /* extended styles (topmost, tool) of the first window and of the trigger window */
};

struct fs_eval
{
    LARGE_INTEGER time;
    DWORD trigger;      /* the SHELLHOOK code, 0 for another reason */
    HWND trigger_hwnd;
    struct fs_walk walk;
    HWND target;        /* the window the taskbar stays below, NULL: restored */
    BOOL was_on;
    BOOL skipped;       /* a 0x8004 with window 0: nothing was evaluated */
    BOOL restored;      /* the taskbar was put back: what SetWindowPos returned, the extended style before and after it */
    BOOL result;
    DWORD ex_before, ex_after;
};

#define FS_TRIGGER_AGAIN 0xd0d1   /* no SHELLHOOK code: the taskbar was put back by the timer, after a first try that did not work */

static struct fs_eval fs_ring[64];
static unsigned int fs_ring_count;

static void fullscreen_walk( HWND trigger, struct fs_walk *walk )
{
    HMONITOR tray_monitor = MonitorFromWindow( tray_window, MONITOR_DEFAULTTONEAREST ), monitor;
    HWND w;
    int n = 0;

    memset( walk, 0, sizeof(*walk) );
    walk->trigger_pos = -1;
    for (w = GetTopWindow( NULL ); w; w = GetWindow( w, GW_HWNDNEXT ), n++)
    {
        LONG ex = GetWindowLongW( w, GWL_EXSTYLE );
        BOOL skip;

        if (w == trigger) { walk->trigger_pos = n; walk->trigger_ex = ex; }
        if (walk->first) continue;   /* the rest only for the trigger's place */
        /* tool windows are left out of the walk, unless it is the one the user is in: full-screen players and games are tool
         * windows (Windows 10, probes a10 and a15) */
        skip = !IsWindowVisible( w ) || IsIconic( w ) || ((ex & WS_EX_TOOLWINDOW) && w != GetForegroundWindow()) || is_shell_window( w ) ||
               MonitorFromWindow( w, MONITOR_DEFAULTTONEAREST ) != tray_monitor ||
               ((ex & WS_EX_TOPMOST) && !wex_window_covers_monitor( w, FALSE, &monitor ));
        if (skip) { walk->skipped++; continue; }
        walk->first = w;
        walk->index = n;
        walk->first_tid = GetWindowThreadProcessId( w, &walk->first_pid );
        walk->first_ex = ex;
    }
}

static BOOL in_owner_chain( HWND a, HWND b )
{
    HWND o;

    for (o = a; o; o = GetWindow( o, GW_OWNER )) if (o == b) return TRUE;
    for (o = b; o; o = GetWindow( o, GW_OWNER )) if (o == a) return TRUE;
    return FALSE;
}

/* the window the taskbar stays below for the walk's first window, or NULL: restore */
static HWND fullscreen_target( HWND first )
{
    BOOL valid;

    HWND foreground = GetForegroundWindow();

    if (!first || startmenu_view_is_open()) return NULL;
    if (foreground && GetAncestor( foreground, GA_ROOT ) == tray_window) return NULL;   /* the Win key, the Start button */
    /* the window the user is in covers the monitor: it is the full-screen window, also when another program's was remembered
     * (Alt+Tab from one full-screen program to another) */
    if (first == foreground && qualifies_fullscreen( first )) return first;
    valid = fullscreen_hwnd && qualifies_fullscreen( fullscreen_hwnd ) &&
            GetWindowThreadProcessId( fullscreen_hwnd, NULL ) == fullscreen_tid;
    if (valid)
    {
        DWORD pid, tid = GetWindowThreadProcessId( first, &pid );

        if (first == fullscreen_hwnd || in_owner_chain( first, fullscreen_hwnd )) return fullscreen_hwnd;
        if (tid == fullscreen_tid && pid != GetCurrentProcessId()) return fullscreen_hwnd;
        return NULL;
    }
    return qualifies_fullscreen( first ) ? first : NULL;
}

/* not topmost, and below the full-screen window: HWND_NOTOPMOST is the top of the non-topmost band, below the window when it is
 * topmost, so only a non-topmost full-screen window needs the second step */
static void lower_tray(void)
{
    HWND w;
    BOOL below = FALSE;

    if (!fullscreen_app || !IsWindow( fullscreen_hwnd )) return;
    /* HWND_NOTOPMOST on a window that is not topmost already moves it to the top of the band, above the full-screen window */
    if (GetWindowLongW( tray_window, GWL_EXSTYLE ) & WS_EX_TOPMOST)
        SetWindowPos( tray_window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW );
    if (GetWindowLongW( fullscreen_hwnd, GWL_EXSTYLE ) & WS_EX_TOPMOST) return;
    for (w = fullscreen_hwnd; w; w = GetWindow( w, GW_HWNDNEXT )) if (w == tray_window) { below = TRUE; break; }
    if (!below) SetWindowPos( tray_window, fullscreen_hwnd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
}

static BOOL tray_wants_topmost(void)
{
    const TASKBAR_SETTINGS *s = taskbar_settings_get();

    return s->always_on_top || s->autohide;
}

/* the taskbar gets its place back. What ends the timer is that it has it, not that it was asked for (B408): a window can stay
 * behind although SetWindowPos says that it worked */
static void restore_tray( struct fs_eval *eval )
{
    BOOL want = tray_wants_topmost();

    eval->restored = TRUE;
    eval->ex_before = GetWindowLongW( tray_window, GWL_EXSTYLE );
    eval->result = SetWindowPos( tray_window, want ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
    eval->ex_after = GetWindowLongW( tray_window, GWL_EXSTYLE );
    if (want && !(eval->ex_after & WS_EX_TOPMOST)) SetTimer( tray_window, IDT_FULLSCREEN_GONE, 1000, NULL );
    else KillTimer( tray_window, IDT_FULLSCREEN_GONE );
}

/* the timer after a restore that did not work. Only a try that works is written to the ring, the others would fill it */
static void restore_tray_again(void)
{
    struct fs_eval eval = {0};

    if (!tray_wants_topmost() || (GetWindowLongW( tray_window, GWL_EXSTYLE ) & WS_EX_TOPMOST))
    {
        KillTimer( tray_window, IDT_FULLSCREEN_GONE );
        return;
    }
    restore_tray( &eval );
    if (!(eval.ex_after & WS_EX_TOPMOST)) return;
    QueryPerformanceCounter( &eval.time );
    eval.trigger = FS_TRIGGER_AGAIN;
    fs_ring[fs_ring_count++ % ARRAY_SIZE(fs_ring)] = eval;
}

static void dump_fs_ring(void);
static void update_fullscreen_app( DWORD trigger, HWND trigger_hwnd )
{
    HWND foreground;
    BOOL on;
    struct fs_eval *eval;

    if (!enable_taskbar || !tray_window) return;
    if (trigger == 53 || trigger == 54 || trigger == HSHELL_WINDOWDESTROYED) abn_update( trigger, trigger_hwnd );
    eval = &fs_ring[fs_ring_count++ % ARRAY_SIZE(fs_ring)];
    memset( eval, 0, sizeof(*eval) );
    QueryPerformanceCounter( &eval->time );
    eval->trigger = trigger;
    eval->trigger_hwnd = trigger_hwnd;
    eval->was_on = fullscreen_app;
    /* window 0: the foreground went to a window the taskbar does not track (a palette, the task switcher, a full-screen tool
     * window), which changes nothing (Windows 10, probes a16, a18) unless it is the taskbar's own foreground (the Win key,
     * Start): that one is a tool window too and must give the taskbar back */
    if (trigger == HSHELL_RUDEAPPACTIVATED && !trigger_hwnd)
    {
        HWND fg = GetForegroundWindow();

        /* a Start menu that does not take the foreground and is not open as a view would not evaluate here */
        if (!(fg && GetAncestor( fg, GA_ROOT ) == tray_window) && !startmenu_view_is_open())
        {
            eval->skipped = TRUE;
            return;
        }
    }
    fullscreen_walk( trigger_hwnd, &eval->walk );
    foreground = fullscreen_target( eval->walk.first );
    eval->target = foreground;
    on = foreground != NULL;
    if (on == fullscreen_app && (!on || foreground == fullscreen_hwnd)) return;
    TRACE( "full-screen app %d (window %p, was %d %p)\n", on, foreground, fullscreen_app, fullscreen_hwnd );
    if (on)
    {
        /* the property first: the driver reads it with the z-order change below */
        SetPropW( tray_window, WEX_WAYLAND_NOTOPMOST_PROP, (HANDLE)1 );
        fullscreen_app = TRUE;
        fullscreen_hwnd = foreground;
        fullscreen_tid = GetWindowThreadProcessId( foreground, NULL );
        lower_tray();
        /* the end of the window is told (by its program, by the server when that was killed) and looked at once each time. Once in a
         * test all of these looks left the taskbar behind (B408): it looks again until it is back */
        SetTimer( tray_window, IDT_FULLSCREEN_GONE, 1000, NULL );
        /* Windows 10 (probe a7): a full-screen popup that gets a caption through SetWindowLong + SWP_FRAMECHANGED, same rectangle,
         * gives topmost back: Wine's EVENT_OBJECT_LOCATIONCHANGE for the remembered window covers it (CASE=fstaskbar, caption round,
         * passes with a 10 s timer in place of the event, so no timer is kept) */
    }
    else
    {
        RemovePropW( tray_window, WEX_WAYLAND_NOTOPMOST_PROP );
        fullscreen_app = FALSE;
        /* fullscreen_hwnd stays while it is valid: the FULLSCREENENTER of the window that restored the taskbar (Windows
         * 10 probe, case 19) must not lower it again, and the remembered window itself lowers it when it is first again */
        restore_tray( eval );
    }
}

/* the SHELLHOOK codes that make the taskbar evaluate the rule (BINT-37); called from the task band's hook window */
void tray_shell_hook( WPARAM code, HWND hwnd )
{
    switch (code)
    {
    case HSHELL_WINDOWCREATED:
    case HSHELL_WINDOWDESTROYED:
    case HSHELL_RUDEAPPACTIVATED:
    case 0x10:   /* HSHELL_MONITORCHANGED */
    case 53:     /* HSHELL_FULLSCREENENTER */
    case 54:     /* HSHELL_FULLSCREENEXIT */
        if (tray_window) PostMessageW( tray_window, WM_TRAY_FSCHECK, code, (LPARAM)hwnd );
        break;
    }
}

/* the ring written to a file, oldest first, when the table driver asks (WexTrayFsDump) */
static void dump_fs_ring(void)
{
    unsigned int n = min( fs_ring_count, ARRAY_SIZE(fs_ring) ), i, first = fs_ring_count - n;
    LARGE_INTEGER freq, t0;
    WCHAR path[MAX_PATH + 16];
    HANDLE file;
    char line[400];
    DWORD len;

    /* the user's own folder: the lines have window titles in them */
    if (!GetTempPathW( MAX_PATH, path )) return;
    wcscat( path, L"wex-fs-ring.txt" );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) return;
    QueryPerformanceFrequency( &freq );
    for (i = 0; i < n; i++)
    {
        const struct fs_eval *e = &fs_ring[(first + i) % ARRAY_SIZE(fs_ring)];
        WCHAR title[32] = {0};

        if (!i) t0 = e->time;
        if (e->walk.first) GetWindowTextW( e->walk.first, title, ARRAY_SIZE(title) );
        len = snprintf( line, sizeof(line), "%8.1f ms trigger %#lx %p pos %d | first %p (%ls) index %d skipped %d tid %lu pid %lu | ex first %#lx trigger %#lx | target %p was_on %d%s\r\n",
                        (e->time.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart, e->trigger, e->trigger_hwnd, e->walk.trigger_pos,
                        e->walk.first, title, e->walk.index, e->walk.skipped, e->walk.first_tid, e->walk.first_pid, e->walk.first_ex, e->walk.trigger_ex, e->target, e->was_on, e->skipped ? " (skipped: window 0)" : "" );
        WriteFile( file, line, len, &len, NULL );
        if (e->restored)
        {
            len = snprintf( line, sizeof(line), "            put back%s: SetWindowPos returned %d, style %#lx before, %#lx after: %s\r\n",
                            e->trigger == FS_TRIGGER_AGAIN ? " by the timer" : "", e->result, e->ex_before, e->ex_after,
                            (e->ex_after & WS_EX_TOPMOST) ? "topmost" : "NOT topmost" );
            WriteFile( file, line, len, &len, NULL );
        }
    }
    CloseHandle( file );
}

static void update_tray_layout(void);

static void track_tray_mouse(HWND hwnd)
{
    TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };
    TrackMouseEvent(&track);
}

static void refresh_inactive_icons(void)
{
    struct icon *icon;
    BOOL changed = FALSE, want_hide;

    LIST_FOR_EACH_ENTRY( icon, &icon_list, struct icon, entry )
    {
        if (!icon->window || (icon->state & NIS_HIDDEN)) continue;
        {
            int behavior = icon_behavior( icon );
            want_hide = setting_hide_inactive() && !tray_expanded && behavior != NOTIFY_ALWAYS_SHOW &&
                        (behavior == NOTIFY_ALWAYS_HIDE || GetTickCount() - icon->last_active > INACTIVE_AFTER);
        }
        if (want_hide && !icon->auto_hidden && icon->display != ICON_DISPLAY_HIDDEN)
        {
            icon->auto_hidden = TRUE;
            hide_icon( icon );
            changed = TRUE;
        }
        else if (!want_hide && icon->auto_hidden)
        {
            icon->auto_hidden = FALSE;
            show_icon( icon );
            changed = TRUE;
        }
    }
    if (changed && enable_taskbar) update_tray_layout();
    arm_icon_aging();
    update_tray_timer();
}

static void update_tray_layout(void)
{
    if (!enable_taskbar || !tray_window) return;
    {
        RECT rcTray = get_tray_notify_rect();
        int taskband_x, taskband_w;
        struct icon *icon;

        toolbars_layout( tray_window, start_button_width + TASKBAR_SIZE( start_gap ), rcTray.left, tray_top, tray_height, &taskband_x, &taskband_w );
        place_clock();
        taskband_resize( taskband_x, tray_top, taskband_w, tray_height );

        /* Relayout tray icons */
        LIST_FOR_EACH_ENTRY( icon, &icon_list, struct icon, entry )
        {
            if (icon->display >= 0 && icon->window)
            {
                POINT pos = get_icon_pos( icon );
                SetWindowPos( icon->window, 0, pos.x, pos.y, icon_cx, icon_cy,
                              SWP_NOACTIVATE | SWP_NOZORDER );
                InvalidateRect( icon->window, NULL, TRUE );   /* the background under it may have changed */
            }
        }

        InvalidateRect( tray_window, NULL, FALSE );
    }
}

/* get the size of the stand-alone tray window */
static SIZE get_window_size(void)
{
    SIZE size;
    RECT rect;

    rect.left = 0;
    rect.top = 0;
    rect.right = icon_cx * max( nb_displayed, MIN_DISPLAYED );
    rect.bottom = icon_cy;
    AdjustWindowRect( &rect, WS_CAPTION, FALSE );
    size.cx = rect.right - rect.left;
    size.cy = rect.bottom - rect.top;
    return size;
}

/* synchronize tooltip position with tooltip window */
static void update_tooltip_position( struct icon *icon )
{
    TTTOOLINFOW ti;

    ZeroMemory(&ti, sizeof(ti));
    ti.cbSize = sizeof(TTTOOLINFOW);
    ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
    ti.hwnd = icon->window;
    ti.uId = (UINT_PTR)icon->window;
    ti.lpszText = icon->tiptext;
    SendMessageW( icon->tooltip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti );
    if (balloon_icon == icon) set_balloon_position( icon );
}

static void paint_layered_icon( struct icon *icon )
{
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    int width = shell_metric( SM_CXSMICON );
    int height = shell_metric( SM_CYSMICON );
    BITMAPINFO *info;
    HBITMAP dib, mask;
    HDC hdc;
    RECT rc;
    SIZE size;
    POINT pos;
    int i, x, y;
    void *color_bits, *mask_bits;
    DWORD *ptr;
    BOOL has_alpha = FALSE;
    HICON scaled, image;

    GetWindowRect( icon->window, &rc );
    size.cx = rc.right - rc.left;
    size.cy = rc.bottom - rc.top;
    pos.x = (size.cx - width) / 2;
    pos.y = (size.cy - height) / 2;

    if (!(info = calloc( 1, FIELD_OFFSET( BITMAPINFO, bmiColors[2] ) ))) return;
    scaled = shellres_scaled_icon( icon->image, width );
    image = scaled ? scaled : icon->image;
    info->bmiHeader.biSize = sizeof(info->bmiHeader);
    info->bmiHeader.biWidth = size.cx;
    info->bmiHeader.biHeight = size.cy;
    info->bmiHeader.biBitCount = 32;
    info->bmiHeader.biPlanes = 1;
    info->bmiHeader.biCompression = BI_RGB;

    hdc = CreateCompatibleDC( 0 );
    if (!(dib = CreateDIBSection( 0, info, DIB_RGB_COLORS, &color_bits, NULL, 0 ))) goto done;
    SelectObject( hdc, dib );
    DrawIconEx( hdc, pos.x, pos.y, image, width, height, 0, 0, DI_DEFAULTSIZE | DI_NORMAL );

    /* check if the icon was drawn with an alpha channel */
    for (i = 0, ptr = color_bits; i < size.cx * size.cy; i++)
        if ((has_alpha = (ptr[i] & 0xff000000) != 0)) break;

    if (!has_alpha)
    {
        unsigned int width_bytes = (size.cx + 31) / 32 * 4;

        info->bmiHeader.biBitCount = 1;
        info->bmiColors[0].rgbRed = 0;
        info->bmiColors[0].rgbGreen = 0;
        info->bmiColors[0].rgbBlue = 0;
        info->bmiColors[0].rgbReserved = 0;
        info->bmiColors[1].rgbRed = 0xff;
        info->bmiColors[1].rgbGreen = 0xff;
        info->bmiColors[1].rgbBlue = 0xff;
        info->bmiColors[1].rgbReserved = 0;

        if (!(mask = CreateDIBSection( 0, info, DIB_RGB_COLORS, &mask_bits, NULL, 0 ))) goto done;
        memset( mask_bits, 0xff, width_bytes * size.cy );
        SelectObject( hdc, mask );
        DrawIconEx( hdc, pos.x, pos.y, image, width, height, 0, 0, DI_DEFAULTSIZE | DI_MASK );

        for (y = 0, ptr = color_bits; y < size.cy; y++)
            for (x = 0; x < size.cx; x++, ptr++)
                if (!((((BYTE *)mask_bits)[y * width_bytes + x / 8] << (x % 8)) & 0x80))
                    *ptr |= 0xff000000;

        SelectObject( hdc, dib );
        DeleteObject( mask );
    }

    UpdateLayeredWindow( icon->window, 0, NULL, NULL, hdc, NULL, 0, &blend, ULW_ALPHA );
done:
    free( info );
    if (scaled) DestroyIcon( scaled );
    if (hdc) DeleteDC( hdc );
    if (dib) DeleteObject( dib );
}

static BOOL notify_owner( struct icon *icon, UINT msg, LPARAM lparam )
{
    WPARAM wp = icon->id;
    LPARAM lp = msg;

    if (icon->version >= NOTIFYICON_VERSION_4)
    {
        POINT pt = {.x = (short)LOWORD(lparam), .y = (short)HIWORD(lparam)};
        ClientToScreen( icon->window, &pt );
        wp = MAKEWPARAM( pt.x, pt.y );
        lp = MAKELPARAM( msg, icon->id );
    }

    TRACE( "relaying 0x%x\n", msg );
    if (!SendNotifyMessageW( icon->owner, icon->callback_message, wp, lp ) &&
        (GetLastError() == ERROR_INVALID_WINDOW_HANDLE))
    {
        WARN( "application window was destroyed, removing icon %u\n", icon->id );
        delete_icon( icon );
        return FALSE;
    }
    return TRUE;
}

/* window procedure for the individual tray icon window */
/* the background of the taskbar and the notification area, also used behind the icons of the tray */
static void paint_tray_background( HWND hwnd, HDC hdc, RECT *rc )
{
    HTHEME theme = theme_open( hwnd, L"TaskBar" );
    RECT rcTop;

    if (theme)
    {
        HTHEME tray_theme = theme_open( hwnd, L"TrayNotifyHoriz::TrayNotify" );
        RECT body = *rc;

        /* XP keeps the background and controls fixed when unlocking: the
         * additional four pixels are the theme's separate sizing strip. */
        body.top += tray_top;
        DrawThemeBackground( theme, hdc, TBP_BACKGROUNDBOTTOM, 0, &body, NULL );
        if (tray_theme)
        {
            RECT rcTray = get_tray_notify_rect();
            rcTray.top = body.top;
            rcTray.bottom = rc->bottom;
            DrawThemeBackground( tray_theme, hdc, TNP_BACKGROUND, 0, &rcTray, NULL );
            CloseThemeData( tray_theme );
        }
        if (tray_top)
        {
            RECT sizing = *rc;
            sizing.bottom = sizing.top + tray_top;
            DrawThemeBackground( theme, hdc, TBP_SIZINGBARBOTTOM, 0, &sizing, NULL );
        }
        CloseThemeData( theme );
    }
    else
    {
        FillRect( hdc, rc, GetSysColorBrush( COLOR_BTNFACE ) );

        /* Continuous highlight line of 1 pixel (at 96 DPI) across the top of the taskbar */
        rcTop = *rc;
        rcTop.top = shell_scale( 1 );
        rcTop.bottom = rcTop.top + shell_scale( 1 );
        FillRect( hdc, &rcTop, GetSysColorBrush( COLOR_3DHIGHLIGHT ) );
    }
}

static void icon_plate( struct icon *icon, BOOL hot, BOOL pressed )
{
    if (icon->hot == hot && icon->pressed == pressed) return;
    icon->hot = hot;
    icon->pressed = pressed;
    if (enable_taskbar && !icon->layered && theme_taskbar_sizes()->tray_icon) InvalidateRect( icon->window, NULL, TRUE );
}

/* the arrow for the hidden icons, for a style with plates */
static BOOL chevron_hot;

static void chevron_plate( BOOL hot )
{
    RECT rect;

    if (chevron_hot == hot) return;
    chevron_hot = hot;
    if (!theme_taskbar_sizes()->tray_icon) return;
    rect = get_tray_chevron_rect();
    InvalidateRect( tray_window, &rect, FALSE );
}

static LRESULT WINAPI tray_icon_wndproc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    struct icon *icon = (struct icon *)GetWindowLongPtrW( hwnd, GWLP_USERDATA );

    TRACE( "hwnd %p, msg %#x, wparam %#Ix, lparam %#Ix\n", hwnd, msg, wparam, lparam );

    switch (msg)
    {
    case WM_NCCREATE:
    {
        /* set the icon data for the window from the data passed into CreateWindow */
        const CREATESTRUCTW *info = (const CREATESTRUCTW *)lparam;
        icon = info->lpCreateParams;
        SetWindowLongPtrW( hwnd, GWLP_USERDATA, (LONG_PTR)icon );
        break;
    }

    case WM_CLOSE:
        if (icon->display == ICON_DISPLAY_DOCKED)
        {
            TRACE( "icon %u no longer embedded\n", icon->id );
            hide_icon( icon );
            show_icon( icon );
        }
        return 0;

    case WM_CREATE:
        icon->window = hwnd;
        create_tooltip( icon );
        break;

    case WM_SIZE:
    case WM_MOVE:
        if (icon->layered) paint_layered_icon( icon );
        break;

    case WM_ERASEBKGND:
        /* an icon on the taskbar shows the taskbar under it, not what was drawn there before */
        if (icon && !icon->layered && GetParent( hwnd ) == tray_window)
        {
            RECT place;

            DrawThemeParentBackground( hwnd, (HDC)wparam, NULL );
            GetClientRect( hwnd, &place );
            shell_draw_plate( (HDC)wparam, L"TrayNotify::Toolbar", &place, icon->hot, icon->pressed );
            return 1;
        }
        break;

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        RECT rc;
        HDC hdc;
        int cx, cy;

        if (icon->layered) break;

        cx = shell_metric( SM_CXSMICON );
        cy = shell_metric( SM_CYSMICON );
        hdc = BeginPaint( hwnd, &ps );
        GetClientRect( hwnd, &rc );
        TRACE( "painting rect %s\n", wine_dbgstr_rect( &rc ) );
        shellres_draw_icon( hdc, (rc.left + rc.right - cx) / 2, (rc.top + rc.bottom - cy) / 2, icon->image, cx );
        EndPaint( hwnd, &ps );
        return 0;
    }

    case WM_MOUSEMOVE:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDBLCLK:
    {
        MSG message = {.hwnd = hwnd, .message = msg, .wParam = wparam, .lParam = lparam};
        icon_plate( icon, TRUE, (wparam & (MK_LBUTTON | MK_RBUTTON)) != 0 );
        if (msg == WM_MOUSEMOVE) track_tray_mouse(hwnd);
        else
        {
            icon->last_active = GetTickCount();
            arm_icon_aging();
        }
        SendMessageW( icon->tooltip, TTM_RELAYEVENT, 0, (LPARAM)&message );
        if (native_tray_input(icon, msg, wparam)) return 0;
        if (!notify_owner( icon, msg, lparam )) break;
        if (icon->version > 0)
        {
            if (msg == WM_LBUTTONUP) notify_owner( icon, NIN_SELECT, lparam );
            if (msg == WM_RBUTTONUP) notify_owner( icon, WM_CONTEXTMENU, lparam );
        }
        break;
    }

    case WM_WINDOWPOSCHANGING:
        if (icon->display == ICON_DISPLAY_HIDDEN)
        {
            /* Changing the icon's parent via SetParent would activate it, stealing the focus. */
            WINDOWPOS *wp = (WINDOWPOS*)lparam;
            wp->flags |= SWP_NOACTIVATE;
        }
        break;

    case WM_MOUSELEAVE:
        icon_plate( icon, FALSE, FALSE );
        if (tray_expanded) tray_expanded_hover_tick = GetTickCount();
        autohide_tick();
        break;

    case WM_WINDOWPOSCHANGED:
        update_systray_balloon_position();
        break;

    case WM_TIMER:
        switch (wparam)
        {
        case BALLOON_CREATE_TIMER: balloon_create_timer( icon ); break;
        case BALLOON_SHOW_TIMER: balloon_timer( icon ); break;
        }
        return 0;

    case WM_NOTIFY:
        if (balloon_window && balloon_icon == icon && ((NMHDR *)lparam)->hwndFrom == balloon_window &&
            ((NMHDR *)lparam)->code == TTN_POP)
        {
            /* closed by the user: its time is up, but not before the tooltip is done with this message */
            icon->closed = TRUE;
            SetTimer( hwnd, BALLOON_SHOW_TIMER, 0, NULL );
            return 0;
        }
        break;
    }

    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

/* the icons of the notification area keep the order they were added in, whatever was hidden meanwhile */
static void renumber_icons(void)
{
    struct icon *ptr;
    int n = 0;

    LIST_FOR_EACH_ENTRY( ptr, &icon_list, struct icon, entry )
    {
        POINT pos;
        if (ptr->display < 0) continue;
        ptr->display = n++;
        if (!ptr->window) continue;
        update_tooltip_position( ptr );
        pos = get_icon_pos( ptr );
        SetWindowPos( ptr->window, 0, pos.x, pos.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER );
    }
}

/* add an icon to the system tray window */
static void systray_add_icon( struct icon *icon )
{
    POINT pos;

    if (icon->display != ICON_DISPLAY_HIDDEN) return;  /* already added */

    SetWindowLongW( icon->window, GWL_STYLE, (GetWindowLongW( icon->window, GWL_STYLE ) & ~WS_POPUP) | WS_CHILD );
    SetParent( icon->window, tray_window );
    icon->display = nb_displayed++;
    renumber_icons();   /* icons that were hidden come back where they were */
    pos = get_icon_pos( icon );
    SetWindowPos( icon->window, 0, pos.x, pos.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW );

    if (enable_taskbar) update_tray_layout();
    else if (nb_displayed == 1 && show_systray) do_show_systray();
    TRACE( "added %u now %d icons\n", icon->id, nb_displayed );
}

/* remove an icon from the stand-alone tray */
static void systray_remove_icon( struct icon *icon )
{
    struct icon *ptr;
    POINT pos;

    if (icon->display == ICON_DISPLAY_HIDDEN) return;  /* already removed */

    assert( nb_displayed );
    LIST_FOR_EACH_ENTRY( ptr, &icon_list, struct icon, entry )
    {
        if (ptr == icon) continue;
        if (ptr->display < icon->display) continue;
        ptr->display--;
        update_tooltip_position( ptr );
        pos = get_icon_pos( ptr );
        SetWindowPos( ptr->window, 0, pos.x, pos.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER );
    }

    if (!--nb_displayed && !enable_taskbar) do_hide_systray();
    if (enable_taskbar) update_tray_layout();
    TRACE( "removed %u now %d icons\n", icon->id, nb_displayed );

    icon->display = ICON_DISPLAY_HIDDEN;
    SetParent( icon->window, GetDesktopWindow() );
    SetWindowLongW( icon->window, GWL_STYLE, (GetWindowLongW( icon->window, GWL_STYLE ) & ~WS_CHILD) | WS_POPUP );
}

/* make an icon visible */
static void show_icon(struct icon *icon)
{
    TRACE( "id=0x%x, hwnd=%p\n", icon->id, icon->owner );

    if (no_tray_items) return;

    if (icon->display != ICON_DISPLAY_HIDDEN) return;  /* already displayed */

    if (enable_dock)
    {
        DWORD old_exstyle = GetWindowLongW( icon->window, GWL_EXSTYLE );

        /* make sure it is layered before calling into the driver */
        SetWindowLongW( icon->window, GWL_EXSTYLE, old_exstyle | WS_EX_LAYERED );
        paint_layered_icon( icon );

        if (!NtUserMessageCall( icon->window, WINE_SYSTRAY_DOCK_INSERT, icon_cx, icon_cy,
                                icon, NtUserSystemTrayCall, FALSE ))
            SetWindowLongW( icon->window, GWL_EXSTYLE, old_exstyle );
        else
        {
            icon->display = ICON_DISPLAY_DOCKED;
            icon->layered = TRUE;
            SendMessageW( icon->window, WM_SIZE, SIZE_RESTORED, MAKELONG( icon_cx, icon_cy ) );
        }
    }
    systray_add_icon( icon );

    update_tooltip_position( icon );
    update_balloon( icon );
}

/* make an icon invisible */
static void hide_icon(struct icon *icon)
{
    TRACE( "id=0x%x, hwnd=%p\n", icon->id, icon->owner );

    if (icon->display == ICON_DISPLAY_HIDDEN) return;  /* already hidden */

    if (enable_dock && NtUserMessageCall( icon->window, WINE_SYSTRAY_DOCK_REMOVE, 0, 0,
                                          NULL, NtUserSystemTrayCall, FALSE ))
    {
        icon->display = ICON_DISPLAY_HIDDEN;
        icon->layered = FALSE;
        SetWindowLongW( icon->window, GWL_EXSTYLE, GetWindowLongW( icon->window, GWL_EXSTYLE ) & ~WS_EX_LAYERED );
    }
    ShowWindow( icon->window, SW_HIDE );
    systray_remove_icon( icon );

    update_balloon( icon );
    update_tooltip_position( icon );
}

/* Modifies an existing icon record */
/* TRUE if two icon handles show the same picture */
static BOOL same_icon( HICON a, HICON b )
{
    ICONINFO ia, ib;
    BITMAP ba, bb;
    BOOL same = FALSE;

    if (!GetIconInfo( a, &ia )) return FALSE;
    if (!GetIconInfo( b, &ib )) { DeleteObject( ia.hbmColor ); DeleteObject( ia.hbmMask ); return FALSE; }
    if (GetObjectW( ia.hbmMask, sizeof(ba), &ba ) && GetObjectW( ib.hbmMask, sizeof(bb), &bb ) &&
        ba.bmWidth == bb.bmWidth && ba.bmHeight == bb.bmHeight)
    {
        int size = ba.bmWidthBytes * ba.bmHeight, cmp = 0;
        BYTE *x = malloc( 2 * size ), *y;

        if (x)
        {
            y = x + size;
            GetBitmapBits( ia.hbmMask, size, x );
            GetBitmapBits( ib.hbmMask, size, y );
            cmp = memcmp( x, y, size );
            free( x );
        }
        if (!cmp && ia.hbmColor && ib.hbmColor && GetObjectW( ia.hbmColor, sizeof(ba), &ba ) &&
            GetObjectW( ib.hbmColor, sizeof(bb), &bb ) && ba.bmWidthBytes == bb.bmWidthBytes && ba.bmHeight == bb.bmHeight)
        {
            size = ba.bmWidthBytes * ba.bmHeight;
            x = malloc( 2 * size );
            if (x)
            {
                y = x + size;
                GetBitmapBits( ia.hbmColor, size, x );
                GetBitmapBits( ib.hbmColor, size, y );
                same = !memcmp( x, y, size );
                free( x );
            }
        }
    }
    DeleteObject( ia.hbmColor ); DeleteObject( ia.hbmMask );
    DeleteObject( ib.hbmColor ); DeleteObject( ib.hbmMask );
    return same;
}

static BOOL modify_icon( struct icon *icon, NOTIFYICONDATAW *nid )
{
    BOOL activity = FALSE;
    BOOL had_chevron = chevron_visible();

    TRACE( "id=0x%x, hwnd=%p\n", nid->uID, nid->hWnd );

    /* demarshal the request from the NID */
    if (!icon)
    {
        WARN( "Invalid icon ID (0x%x) for HWND %p\n", nid->uID, nid->hWnd );
        return FALSE;
    }

    if (nid->uFlags & NIF_STATE)
    {
        icon->state = (icon->state & ~nid->dwStateMask) | (nid->dwState & nid->dwStateMask);
    }

    if (nid->uFlags & NIF_ICON)
    {
        /* a new picture counts as activity, the same picture again (a tooltip refresh) does not */
        if (!icon->image || !nid->hIcon || !same_icon( icon->image, nid->hIcon )) activity = TRUE;
        if (icon->image) DestroyIcon(icon->image);
        icon->image = CopyIcon(nid->hIcon);

        if (icon->display >= 0)
            InvalidateRect( icon->window, NULL, TRUE );
        else if (icon->layered)
            paint_layered_icon( icon );
        else if (enable_dock)
            NtUserMessageCall( icon->window, WINE_SYSTRAY_DOCK_CLEAR, 0, 0,
                               NULL, NtUserSystemTrayCall, FALSE );
    }

    if (nid->uFlags & NIF_MESSAGE)
    {
        icon->callback_message = nid->uCallbackMessage;
    }
    if (nid->uFlags & NIF_TIP)
    {
        lstrcpynW( icon->tiptext, nid->szTip, ARRAY_SIZE( icon->tiptext ));
        update_tooltip_text( icon );
    }
    if (nid->uFlags & NIF_INFO && nid->cbSize >= NOTIFYICONDATAA_V2_SIZE)
    {
        lstrcpynW( icon->info_text, nid->szInfo, ARRAY_SIZE( nid->szInfo ));
        lstrcpynW( icon->info_title, nid->szInfoTitle, ARRAY_SIZE( nid->szInfoTitle ));
        icon->info_flags = nid->dwInfoFlags;
        icon->info_timeout = max(min(nid->uTimeout, BALLOON_SHOW_MAX_TIMEOUT), BALLOON_SHOW_MIN_TIMEOUT);

        if (icon->info_icon) DestroyIcon( icon->info_icon );
        icon->info_icon = CopyIcon( nid->hBalloonIcon );

        update_balloon( icon );
    }
    if ((nid->uFlags & NIF_INFO) && nid->szInfo[0]) activity = TRUE;
    if (activity) icon->last_active = GetTickCount();
    icon->auto_hidden = setting_hide_inactive() && !tray_expanded &&
                        icon_behavior( icon ) != NOTIFY_ALWAYS_SHOW &&
                        (icon_behavior( icon ) == NOTIFY_ALWAYS_HIDE ||
                         GetTickCount() - icon->last_active > INACTIVE_AFTER);
    if ((icon->state & NIS_HIDDEN) || icon->auto_hidden) hide_icon( icon );
    else show_icon( icon );
    /* An initially hidden icon changes the chevron without changing the
     * visible icon count. Reserve its space before the task band paints it. */
    if (enable_taskbar && had_chevron != chevron_visible()) update_tray_layout();
    arm_icon_aging();
    return TRUE;
}

/* Adds a new icon record to the list */
static BOOL add_icon(NOTIFYICONDATAW *nid)
{
    struct icon  *icon;

    TRACE( "id=0x%x, hwnd=%p\n", nid->uID, nid->hWnd );

    if ((icon = get_icon(nid->hWnd, nid->uID)))
    {
        WARN( "duplicate tray icon add, buggy app?\n" );
        return FALSE;
    }

    if (!(icon = calloc( 1, sizeof(*icon) )))
    {
        ERR( "out of memory\n" );
        return FALSE;
    }

    ZeroMemory(icon, sizeof(struct icon));
    icon->id     = nid->uID;
    icon->owner  = nid->hWnd;
    icon->display = ICON_DISPLAY_HIDDEN;
    icon->toast  = nid->hWnd == tray_window && nid->uID == TOAST_ICON_ID;
    icon->behavior = icon->toast ? NOTIFY_ALWAYS_SHOW : -1;
    icon->last_active = GetTickCount();

    CreateWindowExW( 0, tray_icon_class.lpszClassName, NULL, WS_CLIPSIBLINGS | WS_POPUP,
                     0, 0, icon_cx, icon_cy, 0, NULL, NULL, icon );
    if (!icon->window) ERR( "Failed to create systray icon window\n" );

    list_add_tail(&icon_list, &icon->entry);

    return modify_icon( icon, nid );
}

/* Deletes tray icon window and icon record */
static BOOL delete_icon( struct icon *icon )
{
    BOOL had_chevron = chevron_visible();
    hide_icon( icon );
    list_remove( &icon->entry );
    if (enable_taskbar && had_chevron != chevron_visible()) update_tray_layout();
    DestroyWindow( icon->tooltip );
    DestroyWindow( icon->window );
    DestroyIcon( icon->image );
    free( icon );
    arm_icon_aging();
    return TRUE;
}

/* what toasts.c needs: one notification at a time, shown as the balloon of an icon of the shell's own */
BOOL systray_can_show_toast(void)
{
    return enable_taskbar && !no_tray_items && !balloon_icon && !fullscreen_app;
}

BOOL systray_show_toast( const WCHAR *title, const WCHAR *text, const WCHAR *source, HICON image )
{
    NOTIFYICONDATAW nid = { .cbSize = sizeof(nid), .hWnd = tray_window, .uID = TOAST_ICON_ID, .uFlags = NIF_ICON | NIF_TIP };
    struct icon *icon;

    nid.hIcon = LoadIconW( 0, (const WCHAR *)IDI_APPLICATION );
    lstrcpynW( nid.szTip, source, ARRAY_SIZE(nid.szTip) );
    if (!add_icon( &nid ) || !(icon = get_icon( tray_window, TOAST_ICON_ID ))) return FALSE;
    if (icon->display == ICON_DISPLAY_HIDDEN)
    {
        delete_icon( icon );
        return FALSE;
    }
    lstrcpynW( icon->info_title, title, ARRAY_SIZE(icon->info_title) );
    lstrcpynW( icon->info_text, text, ARRAY_SIZE(icon->info_text) );
    icon->info_flags = image ? NIIF_USER : NIIF_NONE;
    icon->info_icon = image ? CopyIcon( image ) : NULL;
    icon->info_timeout = BALLOON_TOAST_TIMEOUT;
    update_balloon( icon );
    return TRUE;
}

void systray_hide_toast(void)
{
    struct icon *icon = get_icon( tray_window, TOAST_ICON_ID );

    if (!icon) return;
    if (icon->info_icon) DestroyIcon( icon->info_icon );
    icon->info_icon = NULL;
    icon->info_text[0] = 0;
    delete_icon( icon );
    if (!balloon_icon) show_next_balloon();
}

static void CALLBACK native_tray_event(const WEX_TRAY_ITEM *item, void *context)
{
    WEX_TRAY_ITEM *copy = malloc(sizeof(*copy));
    if (!copy) return;
    *copy = *item;
    if (!PostMessageW(context, WM_NATIVE_TRAY, 0, (LPARAM)copy)) free(copy);
}

static HICON native_tray_image(const WEX_TRAY_ITEM *item)
{
    BITMAPINFO info = {{sizeof(BITMAPINFOHEADER)}};
    ICONINFO ii = {TRUE};
    DWORD *bits;
    HICON image;
    unsigned int i;
    if (!item->width || !item->height || item->width > 64 || item->height > 64) return CopyIcon(LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION));
    info.bmiHeader.biWidth = item->width;
    info.bmiHeader.biHeight = -(int)item->height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    ii.hbmColor = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    ii.hbmMask = CreateBitmap(item->width, item->height, 1, 1, NULL);
    if (!ii.hbmColor || !ii.hbmMask)
    { DeleteObject(ii.hbmColor); DeleteObject(ii.hbmMask); return NULL; }
    for (i = 0; i < item->width * item->height; i++)
    {
        DWORD p = item->pixels[i], a = p >> 24;
        bits[i] = (a << 24) | (((p >> 16 & 255) * a / 255) << 16) |
                  (((p >> 8 & 255) * a / 255) << 8) | ((p & 255) * a / 255);
    }
    image = CreateIconIndirect(&ii);
    DeleteObject(ii.hbmColor); DeleteObject(ii.hbmMask);
    return image;
}

static void native_tray_update(const WEX_TRAY_ITEM *item)
{
    NOTIFYICONDATAW nid = {.cbSize = sizeof(nid), .hWnd = tray_window, .uID = 0x80000000u | item->token};
    struct icon *icon = get_icon(nid.hWnd, nid.uID);
    if (item->event == WEX_TRAY_REMOVED) { if (icon) delete_icon(icon); return; }
    if (!icon)
    {
        /* Establish the stable Linux identity before reading hide preferences. */
        nid.uFlags = NIF_STATE; nid.dwStateMask = NIS_HIDDEN; nid.dwState = NIS_HIDDEN;
        if (!add_icon(&nid)) return;
        icon = get_icon(nid.hWnd, nid.uID);
        MultiByteToWideChar(CP_UTF8, 0, item->id[0] ? item->id : item->title, -1, icon->native_key, ARRAY_SIZE(icon->native_key));
        CharLowerW(icon->native_key);
        icon->behavior = -1;
    }
    icon->native_token = item->token; icon->native_flags = item->flags;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_STATE;
    nid.dwStateMask = NIS_HIDDEN;
    nid.dwState = item->flags & WEX_TRAY_PASSIVE ? NIS_HIDDEN : 0;
    nid.hIcon = native_tray_image(item);
    MultiByteToWideChar(CP_UTF8, 0, item->tooltip[0] ? item->tooltip : item->title, -1, nid.szTip, ARRAY_SIZE(nid.szTip));
    modify_icon(icon, &nid);
    DestroyIcon(nid.hIcon);
}

static HMENU native_tray_menu(const WEX_TRAY_MENU *layout, INT parent, unsigned int depth)
{
    HMENU menu = CreatePopupMenu();
    MENUINFO info = {.cbSize = sizeof(info), .fMask = MIM_MENUDATA, .dwMenuData = parent};
    unsigned int i, j;
    if (!menu || depth > 16) return menu;
    SetMenuInfo(menu, &info);
    for (i = 0; i < layout->count; i++)
    {
        const WEX_TRAY_MENU_ENTRY *entry = &layout->entries[i];
        MENUITEMINFOW mii = {.cbSize = sizeof(mii), .fMask = MIIM_ID | MIIM_STATE | MIIM_FTYPE};
        WCHAR text[256], label[512];
        unsigned int a = 0, b = 0;
        if (entry->parent != parent || !entry->visible) continue;
        mii.wID = entry->id;
        mii.fState = (entry->enabled ? MFS_ENABLED : MFS_DISABLED) | (entry->checked ? MFS_CHECKED : 0);
        mii.fType = entry->separator ? MFT_SEPARATOR : entry->toggle == 2 ? MFT_RADIOCHECK : MFT_STRING;
        MultiByteToWideChar(CP_UTF8, 0, entry->label, -1, text, ARRAY_SIZE(text));
        while (text[a] && b < ARRAY_SIZE(label) - 2)
        {
            if (text[a] == '_' && text[a + 1] == '_') { label[b++] = '_'; a += 2; continue; }
            if (text[a] == '&') label[b++] = '&';
            label[b++] = text[a] == '_' ? '&' : text[a];
            a++;
        }
        label[b] = 0;
        mii.fMask |= MIIM_STRING; mii.dwTypeData = label;
        for (j = 0; j < layout->count; j++) if (layout->entries[j].parent == entry->id)
        { mii.fMask |= MIIM_SUBMENU; mii.hSubMenu = native_tray_menu(layout, entry->id, depth + 1); break; }
        InsertMenuItemW(menu, GetMenuItemCount(menu), TRUE, &mii);
    }
    return menu;
}

static BOOL native_tray_init_menu(HMENU menu)
{
    MENUINFO info = {.cbSize = sizeof(info), .fMask = MIM_MENUDATA};
    WEX_TRAY_MENU *layout;
    HMENU replacement;
    if (!native_menu_token) return FALSE;
    if (!GetMenuInfo(menu, &info) || !info.dwMenuData) return TRUE; /* Root was fetched immediately before opening. */
    if (!(layout = calloc(1, sizeof(*layout)))) return TRUE;
    /* AboutToShow is required for lazy dbusmenu submenus. Fetch each actual
     * opening, so LayoutUpdated/ItemsPropertiesUpdated never leave a cached
     * submenu stale between openings. IDs remain the application's IDs. */
    if (!WexTrayGetMenu(native_menu_token, info.dwMenuData, layout))
    {
        replacement = native_tray_menu(layout, info.dwMenuData, 0);
        if (replacement)
        {
            while (GetMenuItemCount(menu) > 0) DeleteMenu(menu, 0, MF_BYPOSITION);
            while (GetMenuItemCount(replacement) > 0)
            {
                WCHAR text[512];
                MENUITEMINFOW mii = {.cbSize = sizeof(mii), .fMask = MIIM_ID | MIIM_STATE | MIIM_FTYPE | MIIM_SUBMENU | MIIM_STRING,
                    .dwTypeData = text, .cch = ARRAY_SIZE(text)};
                if (!GetMenuItemInfoW(replacement, 0, TRUE, &mii)) break;
                RemoveMenu(replacement, 0, MF_BYPOSITION);
                InsertMenuItemW(menu, GetMenuItemCount(menu), TRUE, &mii);
            }
            DestroyMenu(replacement);
        }
    }
    free(layout);
    return TRUE;
}

static BOOL native_tray_input(struct icon *icon, UINT msg, WPARAM wparam)
{
    POINT pt, native;
    ULONG_PTR scale;
    DWORD token = icon->native_token, flags = icon->native_flags;
    if (!token) return FALSE;
    GetCursorPos(&pt);
    native = pt;
    /* Native menus and XEmbed's XTest replay use compositor logical pixels.
     * Keep Win32 popup coordinates physical. At 150%, replaying physical
     * coordinates put volumeicon's plug beyond the XWayland screen. */
    scale = (ULONG_PTR)GetPropW(tray_window, WEX_WAYLAND_SCALE_PROP);
    if (scale)
    {
        native.x = MulDiv(pt.x, 120, scale);
        native.y = MulDiv(pt.y, 120, scale);
    }
    if (msg == WM_RBUTTONUP || (msg == WM_LBUTTONUP && (flags & WEX_TRAY_ITEM_MENU)))
    {
        WEX_TRAY_MENU *layout = calloc(1, sizeof(*layout));
        if (layout && !WexTrayGetMenu(token, 0, layout))
        {
            HMENU menu = native_tray_menu(layout, 0, 0);
            UINT cmd;
            SetForegroundWindow(tray_window);
            native_menu_token = token;
            cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, tray_window, NULL);
            native_menu_token = 0;
            DestroyMenu(menu);
            if (cmd) WexTrayAction(token, WEX_TRAY_CLICK_MENU, GetTickCount(), 0, cmd);
            PostMessageW(tray_window, WM_NULL, 0, 0);
        }
        else WexTrayAction(token, WEX_TRAY_CONTEXT, native.x, native.y, 0);
        free(layout);
    }
    else if (msg == WM_LBUTTONUP || msg == WM_MBUTTONUP)
        WexTrayAction(token, msg == WM_LBUTTONUP ? WEX_TRAY_ACTIVATE : WEX_TRAY_SECONDARY, native.x, native.y, 0);
    else if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL)
        WexTrayAction(token, msg == WM_MOUSEHWHEEL ? WEX_TRAY_SCROLL_HORIZONTAL : WEX_TRAY_SCROLL,
                      native.x, native.y, GET_WHEEL_DELTA_WPARAM(wparam));
    return TRUE;
}

/* cleanup icons belonging to a window that has been destroyed */
static void cleanup_systray_window( HWND hwnd )
{
    NOTIFYICONDATAW nid = {.cbSize = sizeof(nid), .hWnd = hwnd};
    struct icon *icon, *next;

    LIST_FOR_EACH_ENTRY_SAFE( icon, next, &icon_list, struct icon, entry )
        if (icon->owner == hwnd) delete_icon( icon );

    NtUserMessageCall( hwnd, WINE_SYSTRAY_CLEANUP_ICONS, 0, 0, NULL, NtUserSystemTrayCall, FALSE );
}

/* update the taskbar buttons when something changed */
static void sync_taskbar_buttons(void)
{
    if (!enable_taskbar) return;
    taskband_sync_windows();
}

static BOOL handle_incoming(HWND hwndSource, COPYDATASTRUCT *cds)
{
    struct icon *icon = NULL;
    const struct notify_data *data;
    const BYTE *icon_data;
    NOTIFYICONDATAW nid;
    int ret = FALSE;

    if (cds->cbData < sizeof(*data)) return FALSE;
    data = cds->lpData;
    icon_data = data->icon_data;

    nid.cbSize           = sizeof(nid);
    nid.hWnd             = LongToHandle( data->hWnd );
    /* the taskbar's own icons (Linux programs', notifications) are not for a program to add or change */
    if (nid.hWnd == tray_window) return FALSE;
    nid.uID              = data->uID;
    nid.uFlags           = data->uFlags;
    nid.uCallbackMessage = data->uCallbackMessage;
    nid.hIcon            = 0;
    nid.dwState          = data->dwState;
    nid.dwStateMask      = data->dwStateMask;
    nid.uTimeout         = data->u.uTimeout;
    nid.dwInfoFlags      = data->dwInfoFlags;
    nid.guidItem         = data->guidItem;
    lstrcpyW( nid.szTip, data->szTip );
    lstrcpyW( nid.szInfo, data->szInfo );
    lstrcpyW( nid.szInfoTitle, data->szInfoTitle );
    nid.hBalloonIcon     = 0;

    /* FIXME: if statement only needed because we don't support interprocess
     * icon handles */
    if (nid.uFlags & NIF_ICON)
    {
        LONG cbMaskBits;
        LONG cbColourBits;

        cbMaskBits = (data->icon_info.width * data->icon_info.height + 15) / 16 * 2;
        cbColourBits = (data->icon_info.planes * data->icon_info.width * data->icon_info.height * data->icon_info.bpp + 15) / 16 * 2;

        if (cds->cbData < sizeof(*data) + cbMaskBits + cbColourBits)
        {
            ERR( "buffer underflow\n" );
            return FALSE;
        }
        nid.hIcon = CreateIcon(NULL, data->icon_info.width, data->icon_info.height, data->icon_info.planes, data->icon_info.bpp,
                               icon_data, icon_data + cbMaskBits);
        icon_data += cbMaskBits + cbColourBits;
    }

    if ((nid.uFlags & NIF_INFO) && (nid.dwInfoFlags & NIIF_ICON_MASK) == NIIF_USER)
    {
        /* Balloon icon */
        LONG cbMaskBits;
        LONG cbColourBits;

        cbMaskBits = (data->balloon_icon_info.width * data->balloon_icon_info.height + 15) / 16 * 2;
        cbColourBits = (data->balloon_icon_info.planes * data->balloon_icon_info.width * data->balloon_icon_info.height * data->balloon_icon_info.bpp + 15) / 16 * 2;

        if (cds->cbData < ((char*)icon_data - (char*)data) + cbMaskBits + cbColourBits)
        {
            ERR( "buffer underflow\n" );
            return FALSE;
        }
        nid.hBalloonIcon = CreateIcon(NULL, data->balloon_icon_info.width, data->balloon_icon_info.height, data->balloon_icon_info.planes, data->balloon_icon_info.bpp,
                                      icon_data, icon_data + cbMaskBits);
    }
    /* try forwarding to the display driver first */
    if (cds->dwData == NIM_ADD || !(icon = get_icon( nid.hWnd, nid.uID )))
    {
        if ((ret = NtUserMessageCall( hwndSource, WINE_SYSTRAY_NOTIFY_ICON, cds->dwData, 0,
                                      &nid, NtUserSystemTrayCall, FALSE )) != -1)
            goto done;
        ret = FALSE;
    }

    switch (cds->dwData)
    {
    case NIM_ADD:
        ret = add_icon(&nid);
        break;
    case NIM_DELETE:
        if (icon) ret = delete_icon( icon );
        break;
    case NIM_MODIFY:
        if (icon) ret = modify_icon( icon, &nid );
        break;
    case NIM_SETVERSION:
        if (icon)
        {
            icon->version = nid.uVersion;
            ret = TRUE;
        }
        break;
    default:
        FIXME( "unhandled tray message: %Id\n", cds->dwData );
        break;
    }

done:
    if (nid.hIcon) DestroyIcon( nid.hIcon );
    if (nid.hBalloonIcon) DestroyIcon( nid.hBalloonIcon );
    sync_taskbar_buttons();
    return ret;
}

#define WM_TRAY_CLOCKMENU (WM_APP + 31)

/* the windows as they were before Cascade, Tile or Minimize All, for the Undo item, the topmost first */
struct undo_window
{
    HWND  hwnd;
    DWORD pid;
    RECT  rect;       /* when it is neither maximized nor minimized, in screen coordinates */
    BOOL  maximized;
};

static struct
{
    struct undo_window windows[64];
    int  count;
    UINT label_id;
    BOOL is_minimize_all;
} undo_state;

struct window_list
{
    HMONITOR monitor;
    HWND *windows;
    int count, max;
};

static BOOL CALLBACK collect_window( HWND hwnd, LPARAM lparam )
{
    struct window_list *list = (struct window_list *)lparam;
    DWORD style = GetWindowLongW( hwnd, GWL_STYLE );

    if (list->count == list->max) return FALSE;
    if ((style & WS_MINIMIZE) || !taskband_is_task_window( hwnd )) return TRUE;
    if (GetWindowLongW( hwnd, GWL_EXSTYLE ) & WS_EX_TOOLWINDOW) return TRUE;
    if (list->monitor && ((style & WS_DISABLED) || (style & WS_CAPTION) != WS_CAPTION ||
                          MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST ) != list->monitor)) return TRUE;
    list->windows[list->count++] = hwnd;
    return TRUE;
}

/* The programs' windows that are not minimized, the topmost first; with a monitor those on it that can be arranged */
static int collect_windows( HMONITOR monitor, HWND *windows, int max )
{
    struct window_list list = { monitor, windows, 0, max };

    EnumWindows( collect_window, (LPARAM)&list );
    return list.count;
}

/* Asynchronous, so that a program that does not answer does not stop the taskbar */
static void place_window( HWND hwnd, const RECT *rect )
{
    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS;

    if (IsZoomed( hwnd ) || IsIconic( hwnd )) ShowWindowAsync( hwnd, SW_SHOWNOACTIVATE );
    if (!(GetWindowLongW( hwnd, GWL_STYLE ) & WS_THICKFRAME)) flags |= SWP_NOSIZE;
    SetWindowPos( hwnd, NULL, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top, flags );
}

/* Not CascadeWindows and TileWindows: Wine's wait for every program, leave maximized windows maximized, and
 * CascadeWindows takes the size from the right and bottom edge, which is wrong on a second monitor. */
static void cascade_windows( const RECT *work, const HWND *windows, int count )
{
    int step = GetSystemMetrics( SM_CYCAPTION ) + GetSystemMetrics( SM_CYSIZEFRAME );
    int width = (work->right - work->left) * 3 / 4, height = (work->bottom - work->top) * 3 / 4;
    int x = work->left, y = work->top;
    RECT rect;

    /* the bottommost window first, so that every title can be seen */
    while (count--)
    {
        SetRect( &rect, x, y, x + width, y + height );
        place_window( windows[count], &rect );
        x += step;
        y += step;
        if (x + width > work->right) x = work->left;
        if (y + height > work->bottom) y = work->top;
    }
}

static void tile_windows( const RECT *work, const HWND *windows, int count, BOOL horizontal )
{
    int root = 1, columns, rows, col, row, width, height;
    RECT rect;

    while ((root + 1) * (root + 1) <= count) root++;
    columns = horizontal ? root : count / root;
    width = (work->right - work->left) / columns;
    for (col = 0; col < columns; col++)
    {
        /* what does not divide evenly goes to the last columns */
        rows = count / columns + (col >= columns - count % columns);
        height = (work->bottom - work->top) / rows;
        for (row = 0; row < rows; row++)
        {
            SetRect( &rect, 0, 0, width, height );
            OffsetRect( &rect, work->left + col * width, work->top + row * height );
            place_window( *windows++, &rect );
        }
    }
}

static void undo_save( UINT label_id, const HWND *windows, int count, BOOL is_minimize_all )
{
    int i;

    if (!count) return;
    for (i = 0; i < count && i < ARRAY_SIZE(undo_state.windows); i++)
    {
        struct undo_window *win = &undo_state.windows[i];
        WINDOWPLACEMENT place = { sizeof(place) };
        MONITORINFO info = { sizeof(info) };

        win->hwnd = windows[i];
        win->pid = 0;
        GetWindowThreadProcessId( windows[i], &win->pid );
        win->maximized = IsZoomed( windows[i] );
        GetWindowRect( windows[i], &win->rect );
        /* the placement counts from what bars take at the left and top of the monitor (B385) */
        if (win->maximized && GetWindowPlacement( windows[i], &place ) &&
            GetMonitorInfoW( MonitorFromWindow( windows[i], MONITOR_DEFAULTTONEAREST ), &info ))
        {
            win->rect = place.rcNormalPosition;
            OffsetRect( &win->rect, info.rcWork.left - info.rcMonitor.left, info.rcWork.top - info.rcMonitor.top );
        }
    }
    undo_state.count = i;
    undo_state.label_id = label_id;
    undo_state.is_minimize_all = is_minimize_all;
}

/* the window is still there, and its handle is not that of a newer one */
static BOOL undo_window_exists( const struct undo_window *win )
{
    DWORD pid = 0;

    return GetWindowThreadProcessId( win->hwnd, &pid ) && pid == win->pid;
}

static BOOL undo_available(void)
{
    int i;

    /* the windows have been shown again some other way */
    if (undo_state.is_minimize_all && !toolbars_desktop_shown()) return FALSE;
    for (i = 0; i < undo_state.count; i++) if (undo_window_exists( &undo_state.windows[i] )) return TRUE;
    return FALSE;
}

/* SetWindowPlacement does nothing for the window of another process in Wine */
static void undo_apply(void)
{
    int i;

    if (!undo_available()) return;
    /* the topmost window last, which keeps their order */
    for (i = undo_state.count - 1; i >= 0; i--)
    {
        const struct undo_window *win = &undo_state.windows[i];

        if (!undo_window_exists( win )) continue;
        if (undo_state.is_minimize_all)
        {
            if (IsIconic( win->hwnd )) ShowWindowAsync( win->hwnd, SW_RESTORE );
            continue;
        }
        place_window( win->hwnd, &win->rect );
        if (win->maximized) ShowWindowAsync( win->hwnd, SW_MAXIMIZE );
    }
    if (undo_state.is_minimize_all) toolbars_clear_desktop_shown();
    undo_state.count = 0;
}

/* Show the Desktop and Minimize All, or the windows again */
static void toggle_desktop(void)
{
    HWND windows[64];

    if (!toolbars_desktop_shown())
        undo_save( IDS_UNDO_MINIMIZE_ALL, windows, collect_windows( NULL, windows, ARRAY_SIZE(windows) ), TRUE );
    else if (undo_state.is_minimize_all) undo_state.count = 0;
    show_desktop_toggle();
}

/* the windows and the monitor are looked at when the command is chosen, not when the menu opened */
static void arrange_windows( UINT cmd, HMONITOR monitor )
{
    MONITORINFO info = { sizeof(info) };
    HWND windows[64];
    int count = collect_windows( monitor, windows, ARRAY_SIZE(windows) );

    if (!count || !GetMonitorInfoW( monitor, &info )) return;
    undo_save( cmd == IDM_TASKBAR_CASCADE ? IDS_UNDO_CASCADE : IDS_UNDO_TILE, windows, count, FALSE );
    if (cmd == IDM_TASKBAR_CASCADE) cascade_windows( &info.rcWork, windows, count );
    else tile_windows( &info.rcWork, windows, count, cmd == IDM_TASKBAR_TILE_H );
}

/* The taskbar's own menu (MENU_TRAYCONTEXT of the Windows shell); the notification area adds the clock items */
static void track_tray_menu( POINT pt, BOOL include_time )
{
    HMENU hMenu = CreatePopupMenu();
    HMENU hToolbars = NULL;
    HMONITOR mon = MonitorFromPoint( pt, MONITOR_DEFAULTTONEAREST );
    HWND first;
    TASKBAR_SETTINGS *settings = taskbar_settings_get();
    UINT gray = collect_windows( mon, &first, 1 ) ? 0 : MF_GRAYED;
    UINT cmd;

    if (include_time)
    {
        AppendMenuW( hMenu, MF_STRING, IDM_TASKBAR_SETTIME, L"&Adjust Date/Time" );
        SetMenuDefaultItem( hMenu, IDM_TASKBAR_SETTIME, FALSE );
        AppendMenuW( hMenu, MF_STRING, IDM_TASKBAR_NOTIFYCUST, L"&Customize Notifications..." );
        AppendMenuW( hMenu, MF_SEPARATOR, 0, NULL );
    }
    else
    {
        hToolbars = CreatePopupMenu();
        AppendMenuW( hToolbars, MF_STRING | (toolbars_is_visible( TOOLBAR_ADDRESS ) ? MF_CHECKED : 0), 3001, L"&Address" );
        AppendMenuW( hToolbars, MF_STRING | (toolbars_is_visible( TOOLBAR_LINKS ) ? MF_CHECKED : 0), 3002, L"&Links" );
        AppendMenuW( hToolbars, MF_STRING | (toolbars_is_visible( TOOLBAR_DESKTOP ) ? MF_CHECKED : 0), 3003, L"&Desktop" );
        AppendMenuW( hToolbars, MF_STRING | (toolbars_is_visible( TOOLBAR_QUICKLAUNCH ) ? MF_CHECKED : 0), 3004, L"&Quick Launch" );
        AppendMenuW( hToolbars, MF_STRING | (toolbars_is_visible( TOOLBAR_SEARCH ) ? MF_CHECKED : 0), 3006, L"&Search" );
        {
            int c;
            WCHAR cname[MAX_PATH];
            for (c = 0; c < TOOLBAR_CUSTOM_MAX; c++)
                if (toolbars_custom_name( TOOLBAR_CUSTOM + c, cname, MAX_PATH ))
                    AppendMenuW( hToolbars, MF_STRING | MF_CHECKED, 3010 + c, cname );
        }
        AppendMenuW( hToolbars, MF_SEPARATOR, 0, NULL );
        AppendMenuW( hToolbars, MF_STRING, 3005, L"&New Toolbar..." );
        AppendMenuW( hMenu, MF_POPUP, (UINT_PTR)hToolbars, L"&Toolbars" );
        AppendMenuW( hMenu, MF_SEPARATOR, 0, NULL );
    }
    AppendMenuW( hMenu, MF_STRING | gray, IDM_TASKBAR_CASCADE, L"Ca&scade Windows" );
    AppendMenuW( hMenu, MF_STRING | gray, IDM_TASKBAR_TILE_H, L"Tile Windows &Horizontally" );
    AppendMenuW( hMenu, MF_STRING | gray, IDM_TASKBAR_TILE_V, L"Tile Windows V&ertically" );
    AppendMenuW( hMenu, MF_STRING, IDM_TASKBAR_SHOWDESKTOP, toolbars_desktop_shown() ? L"&Show Open Windows" : L"&Show the Desktop" );
    if (undo_available())
    {
        WCHAR fmt[64], action[64], text[128];

        if (!LoadStringW( WexResModule(), IDS_UNDO_FORMAT, fmt, ARRAY_SIZE(fmt) ))
            lstrcpyW( fmt, L"&Undo %s" );
        if (!LoadStringW( WexResModule(), undo_state.label_id, action, ARRAY_SIZE(action) ))
            action[0] = 0;
        swprintf( text, ARRAY_SIZE(text), fmt, action );
        AppendMenuW( hMenu, MF_STRING, IDM_TASKBAR_UNDO, text );
    }
    AppendMenuW( hMenu, MF_SEPARATOR, 0, NULL );
    AppendMenuW( hMenu, MF_STRING, IDM_TASKBAR_TASKMGR, L"Tas&k Manager" );
    AppendMenuW( hMenu, MF_SEPARATOR, 0, NULL );
    AppendMenuW( hMenu, MF_STRING | (settings->lock_taskbar ? MF_CHECKED : 0), IDM_TASKBAR_LOCK, L"&Lock the Taskbar" );
    AppendMenuW( hMenu, MF_STRING, IDM_TASKBAR_PROPERTIES, L"P&roperties" );

    SetForegroundWindow( tray_window );
    cmd = TrackPopupMenu( hMenu, TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, tray_window, NULL );
    DestroyMenu( hMenu );

    switch (cmd)
    {
    case IDM_TASKBAR_SETTIME:
        ShellExecuteW( NULL, L"open", L"control.exe", L"timedate.cpl", NULL, SW_SHOWNORMAL );
        break;
    case IDM_TASKBAR_NOTIFYCUST:
        notifyprops_show( tray_window );
        break;
    case IDM_TASKBAR_CASCADE:
    case IDM_TASKBAR_TILE_H:
    case IDM_TASKBAR_TILE_V:
        arrange_windows( cmd, mon );
        break;
    case IDM_TASKBAR_SHOWDESKTOP:
        toggle_desktop();
        break;
    case IDM_TASKBAR_UNDO:
        undo_apply();
        break;
    case IDM_TASKBAR_TASKMGR:
        ShellExecuteW( NULL, L"open", L"taskmgr.exe", NULL, NULL, SW_SHOWNORMAL );
        break;
    case IDM_TASKBAR_LOCK:
        settings->lock_taskbar = !settings->lock_taskbar;
        taskbar_settings_save();
        toolbars_refresh();
        SendMessageW( tray_window, WM_SETTINGCHANGE, 0, 0 );
        break;
    case IDM_TASKBAR_PROPERTIES:
        taskbar_props_show( tray_window );
        break;
    case 3001: toolbars_set_visible( tray_window, TOOLBAR_ADDRESS, !toolbars_is_visible( TOOLBAR_ADDRESS ) ); break;
    case 3002: toolbars_set_visible( tray_window, TOOLBAR_LINKS, !toolbars_is_visible( TOOLBAR_LINKS ) ); break;
    case 3003: toolbars_set_visible( tray_window, TOOLBAR_DESKTOP, !toolbars_is_visible( TOOLBAR_DESKTOP ) ); break;
    case 3004: toolbars_set_visible( tray_window, TOOLBAR_QUICKLAUNCH, !toolbars_is_visible( TOOLBAR_QUICKLAUNCH ) ); break;
    case 3005: toolbars_choose_new( tray_window ); break;
    case 3006: toolbars_set_visible( tray_window, TOOLBAR_SEARCH, !toolbars_is_visible( TOOLBAR_SEARCH ) ); break;
    case 3010: case 3011: case 3012: case 3013: toolbars_set_visible( tray_window, TOOLBAR_CUSTOM + cmd - 3010, FALSE ); break;
    }
}

static void do_hide_systray(void)
{
    ShowWindow( tray_window, SW_HIDE );
}

static void do_show_systray(void)
{
    SIZE size;
    NONCLIENTMETRICSW ncm;
    HFONT font;
    HDC hdc;

    if (!enable_taskbar)
    {
        size = get_window_size();
        SetWindowPos( tray_window, 0, 0, 0, size.cx, size.cy, SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW );
        return;
    }

    hdc = GetDC( 0 );

    ncm.cbSize = sizeof(NONCLIENTMETRICSW);
    shell_nonclient_metrics( &ncm );
    font = CreateFontIndirectW( &ncm.lfCaptionFont );
    /* FIXME: Implement BCM_GETIDEALSIZE and use that instead. */
    SelectObject( hdc, font );
    GetTextExtentPointA( hdc, "abcdefghijklmnopqrstuvwxyz", 26, &size );
    taskbar_button_width = size.cx;
    GetTextExtentPointW( hdc, start_label, lstrlenW(start_label), &size );
    /* add some margins (FIXME) */
    size.cx += 12 + shell_metric( SM_CXSMICON );
    size.cy += 4;
    ReleaseDC( 0, hdc );
    DeleteObject( font );

    tray_width = GetSystemMetrics( SM_CXSCREEN );
    /* an icon pack installed since the last session: shell32's icons come from it from now on */
    if (shellres_sync_shell_icons()) shellres_reload_shell_icons();
    taskbar_settings_load();
    update_tray_top();
    tray_clock_measure();
    start_button_width = startbutton_get_desired_width();
    position_taskbar();
    update_tray_timer();

    /* Instantiate complete desktop taskbar components */
    {
        RECT rcTray = get_tray_notify_rect();
        RECT rcClock = get_tray_clock_rect();
        int taskband_x, taskband_w;

        startbutton_create( tray_window, 2, 2, start_button_width, 24 );
        place_start_button();

        toolbars_create( tray_window );
        toolbars_layout( tray_window, start_button_width + TASKBAR_SIZE( start_gap ), rcTray.left, tray_top, tray_height, &taskband_x, &taskband_w );

        tray_clock_create( tray_window, rcClock.left, rcClock.top, rcClock.right - rcClock.left, rcClock.bottom - rcClock.top );
        place_clock();

        taskband_create( tray_window, taskband_x, tray_top, taskband_w, tray_height );
        taskband_resize( taskband_x, tray_top, taskband_w, tray_height );

        shellservices_start();
    }

    sync_taskbar_buttons();
}

static void update_taskbar_layout(void)
{
    TASKBAR_SETTINGS *settings;
    RECT rcTray;
    int taskband_x;
    int taskband_w;

    taskbar_settings_load();
    update_tray_top();
    tray_clock_measure();
    settings = taskbar_settings_get();
    rcTray = get_tray_notify_rect();

    start_button_width = startbutton_get_desired_width();
    place_start_button();

    toolbars_layout( tray_window, start_button_width + TASKBAR_SIZE( start_gap ), rcTray.left, tray_top, tray_height, &taskband_x, &taskband_w );
    place_clock();
    taskband_resize( taskband_x, tray_top, taskband_w, tray_height );
    position_taskbar();
    tray_clock_show( settings->show_clock );
    update_tray_layout();   /* the icons follow the height of the taskbar */
}

static void refresh_tray_dpi_metrics( UINT dpi )
{
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    SIZE size;
    HDC hdc;
    HFONT font;

    shell_dpi_set( dpi );
    update_icon_size();
    if (shell_nonclient_metrics( &ncm ))
    {
        hdc = GetDC( 0 );
        if (hdc)
        {
            if ((font = CreateFontIndirectW( &ncm.lfCaptionFont )))
            {
                HFONT old = SelectObject( hdc, font );
                if (GetTextExtentPointA( hdc, "abcdefghijklmnopqrstuvwxyz", 26, &size ))
                    taskbar_button_width = size.cx;
                SelectObject( hdc, old );
                DeleteObject( font );
            }
            ReleaseDC( 0, hdc );
        }
    }
}

static LRESULT WINAPI shell_traywnd_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (enable_taskbar && toolbars_task_gripper_message(hwnd, msg, wparam, lparam))
        return msg == WM_SETCURSOR ? TRUE : 0;
    {
        /* the taskbar's surface hears the output's scale change too: convert every window's placement (Wayland), once */
        static UINT scale_message;
        if (!scale_message) scale_message = RegisterWindowMessageW( L"WineExplorer.WaylandScaleChanged" );
        if (msg == scale_message)
        {
            /* lparam: a window's surface whose scale changed, reported by the driver (B209); none: the taskbar's own */
            if (lparam) wex_window_scale_changed( (HWND)lparam );
            else wex_scale_changed( wparam );
        }
    }
    switch (msg)
    {
    case WM_DESTROY:
        KillTimer(hwnd, IDT_AUTOHIDE);
        KillTimer(hwnd, IDT_ICON_AGING);
        tray_polling = FALSE;
        startmenu_clear_file_menus();
        WexTrayStop();
        shellservices_stop();
        break;

    case WM_NATIVE_TRAY:
        native_tray_update((const WEX_TRAY_ITEM *)lparam);
        free((void *)lparam);
        return 0;

    case WM_TOAST_REQUEST:
        toasts_take_requests();
        return 0;

    case WM_COPYDATA:
        return handle_incoming((HWND)wparam, (COPYDATASTRUCT *)lparam);

    case WM_DISPLAYCHANGE:
        update_fullscreen_app( 0, NULL );
        if (!enable_taskbar && (!show_systray || !nb_displayed)) do_hide_systray();
        else do_show_systray();
        break;

    case WM_TRAY_HIGHCONTRAST:
        theme_follow_high_contrast();
        break;

    case WM_TRAY_FSCHECK:
        if (wparam == WM_TRAY_FSDUMP_CODE) { dump_fs_ring(); return 0; }   /* the table driver asks for the ring, only when a row failed */
        update_fullscreen_app( wparam, (HWND)lparam );
        return 0;

    case WM_TRAY_RELOWER:
        lower_tray();
        return 0;

    case WM_SHOWWINDOW:
        if (wparam && fullscreen_app) PostMessageW( hwnd, WM_TRAY_RELOWER, 0, 0 );
        break;

    case WM_DPICHANGED:
    {
        UINT dpi = HIWORD( wparam );
        const RECT *suggested = (const RECT *)lparam;

        refresh_tray_dpi_metrics( dpi );
        if (enable_taskbar)
        {
            /* Edge-docked taskbar: keep its docked bottom edge, take the new size only,
             * re-apply its appbar/work-area reservation and repaint. */
            tray_width = GetSystemMetrics( SM_CXSCREEN );
            update_taskbar_layout();
        }
        else
        {
            struct icon *icon;
            LIST_FOR_EACH_ENTRY( icon, &icon_list, struct icon, entry )
            {
                if (icon->display >= 0 && icon->window)
                {
                    POINT pos = get_icon_pos( icon );
                    SetWindowPos( icon->window, 0, pos.x, pos.y, icon_cx, icon_cy,
                                  SWP_NOACTIVATE | SWP_NOZORDER );
                }
            }
            if (suggested)
                SetWindowPos( hwnd, NULL, suggested->left, suggested->top,
                              suggested->right - suggested->left, suggested->bottom - suggested->top,
                              SWP_NOZORDER | SWP_NOACTIVATE );
            RedrawWindow( hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW );
        }
        return 0;
    }

    case WM_WINDOWPOSCHANGING:
    {
        WINDOWPOS *p = (WINDOWPOS *)lparam;

        if (p->flags & SWP_SHOWWINDOW && (!show_systray || !nb_displayed) && !enable_taskbar)
        {
            TRACE( "WM_WINDOWPOSCHANGING clearing SWP_SHOWWINDOW.\n" );
            p->flags &= ~SWP_SHOWWINDOW;
        }
        break;
    }

    case WM_MOVE:
        update_systray_balloon_position();
        break;

    case WM_CLOSE:
        /* don't destroy the tray window, just hide it */
        ShowWindow( hwnd, SW_HIDE );
        hide_balloon( balloon_icon );
        show_systray = FALSE;
        return 0;

    case WM_DRAWITEM:
        if (startmenu_view_menu_icon(msg, lparam)) return TRUE;
        if (((MEASUREITEMSTRUCT*)lparam)->CtlType == ODT_MENU)
            return menu_wndproc(hwnd, msg, wparam, lparam);
        break;

    case WM_MEASUREITEM:
        if (startmenu_view_menu_icon(msg, lparam)) return TRUE;
        if (((MEASUREITEMSTRUCT*)lparam)->CtlType == ODT_MENU)
            return menu_wndproc(hwnd, msg, wparam, lparam);
        break;

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC real = BeginPaint( hwnd, &ps ), hdc;
        /* paint into a buffer and copy it at once: no flashing while the bands are moved or resized */
        HPAINTBUFFER buffer = BeginBufferedPaint( real, &ps.rcPaint, BPBF_COMPATIBLEBITMAP, NULL, &hdc );
        RECT rc;

        if (!buffer) hdc = real;
        GetClientRect( hwnd, &rc );
        paint_tray_background( hwnd, hdc, &rc );

        if (chevron_visible())
        {
            RECT chev = get_tray_chevron_rect();
            HTHEME button = theme_open( hwnd, tray_expanded ? L"TrayNotifyHorizOpen::Button" : L"TrayNotifyHoriz::Button" );
            shell_draw_plate( hdc, L"TrayNotify::Toolbar", &chev, chevron_hot, FALSE );
            if (button)
            {
                shell_draw_theme_part( button, hdc, 1, 1, &chev );
                CloseThemeData( button );
            }
            else
            {
                /* Windows Classic: the two arrows are plain text, no button */
                HFONT font = CreateFontW( -shell_scale( 11 ), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, 0, 0, L"Tahoma" );
                HFONT prev = SelectObject( hdc, font );
                SetBkMode( hdc, TRANSPARENT );
                SetTextColor( hdc, GetSysColor( COLOR_BTNTEXT ) );
                DrawTextW( hdc, tray_expanded ? L"\u00bb" : L"\u00ab", -1, &chev, DT_CENTER | DT_VCENTER | DT_SINGLELINE );
                SelectObject( hdc, prev );
                DeleteObject( font );
            }
        }

        /* Draw sunken border around entire notification area in Classic mode */
        if (enable_taskbar)
        {
            if (!theme_is_visual_styles_active())
            {
                RECT rcTray = get_tray_notify_rect();
                DrawEdge( hdc, &rcTray, EDGE_SUNKEN, BF_RECT );
            }
        }

        toolbars_draw_task_gripper( hwnd, hdc, tray_top, tray_height );

        if (buffer) EndBufferedPaint( buffer, TRUE );
        EndPaint( hwnd, &ps );
        return 0;
    }

    case WM_PRINTCLIENT:
    {
        /* the background the bands, the clock, the Start button and the tray icons draw under themselves
         * (DrawThemeParentBackground) */
        RECT rc;
        GetClientRect( hwnd, &rc );
        paint_tray_background( hwnd, (HDC)wparam, &rc );
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_COMMAND:
        if (HIWORD(wparam) == BN_CLICKED)
        {
            if (LOWORD(wparam) == TRAY_MINIMIZE_ALL || LOWORD(wparam) == TRAY_MINIMIZE_ALL_UNDO)
            {
                toggle_desktop();
                break;
            }
        }
        break;

    case WM_TRAY_CLOCKMENU:
    {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
        track_tray_menu( pt, TRUE );
        return 0;
    }

    case WM_CONTEXTMENU:
    {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
        track_tray_menu( pt, FALSE );
        break;
    }

    case WM_HOTKEY:
        switch (wparam)
        {
        case IDHK_RUN: startmenu_run( STARTMENU_CMD_RUN, hwnd ); break;
        case IDHK_FIND: startmenu_run( STARTMENU_CMD_SEARCH, hwnd ); break;
        case IDHK_EXPLORE: shellfolder_open( CSIDL_DRIVES, TRUE ); break;
        case IDHK_SYS_PROPERTIES: ShellExecuteW( NULL, L"open", L"control.exe", L"sysdm.cpl", NULL, SW_SHOWNORMAL ); break;
        case IDHK_RESTORE_ALL: if (undo_state.is_minimize_all) undo_apply(); break;
        case IDHK_LOCK: power_mgmt_execute_action( POWER_ACTION_LOCK ); break;
        case IDHK_ATTENTION:
        case IDHK_TASKMGR:
        {
            /* a key held down repeats its hotkey: one press starts one program */
            static DWORD last;
            DWORD now = GetTickCount();
            BOOL again = last && now - last < 1000;

            last = now;
            if (again) break;
            if (wparam == IDHK_ATTENTION) security_attention( hwnd );
            else ShellExecuteW( NULL, L"open", L"taskmgr.exe", NULL, NULL, SW_SHOWNORMAL );
            break;
        }
        case IDHK_MINIMIZE_ALL:
        case IDHK_DESKTOP:
            if (wparam == IDHK_MINIMIZE_ALL && toolbars_desktop_shown()) break;
            toggle_desktop();
            break;
        }
        return 0;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_INITMENUPOPUP:
        if (native_tray_init_menu((HMENU)wparam)) return 0;
        return menu_wndproc(hwnd, msg, wparam, lparam);
    case WM_MENUCOMMAND:
        return menu_wndproc(hwnd, msg, wparam, lparam);

    case WM_MENUSELECT:
        startmenu_view_menu_select( wparam, lparam );
        break;

    case WM_ENTERMENULOOP:
        startmenu_on_enter_menu_loop();
        break;

    case WM_THEMECHANGED:
        /* the icon packs belong to the theme: reload them everywhere */
        theme_reload();
        theme_sync_colors();
        shellres_reset();
        shellres_sync_shell_icons();
        shellres_reload_shell_icons();
        startmenu_reset_program_icons();
        update_icon_size();
        taskband_refresh_icons();
        desktop_view_refresh();
        toolbars_refresh();
        /* repaint everything once the change has settled (children paint late after a live switch) */
        SetTimer( hwnd, IDT_THEMEREDRAW, 300, NULL );
        /* fall through */
    case WM_SETTINGCHANGE:
        if (msg == WM_SETTINGCHANGE && wparam == SPI_SETWORKAREA) break;   /* the shell's own (appbar.c), or a program's: that one stays until a bar changes */
        /* not inside the program's SystemParametersInfo call: the theme takes a while */
        if (msg == WM_SETTINGCHANGE && wparam == SPI_SETHIGHCONTRAST) PostMessageW( hwnd, WM_TRAY_HIGHCONTRAST, 0, 0 );
        if (msg == WM_SETTINGCHANGE && lparam && !lstrcmpiW( (const WCHAR *)lparam, L"UserAccount" ))
            startmenu_view_user_changed();   /* User Accounts sends it after a new name or picture */
        update_taskbar_layout();
        autohide_tick();
        refresh_inactive_icons();
        RedrawWindow( hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN );
        break;

    case WM_TIMECHANGE:
        tray_clock_update();
        break;

    case WM_SETCURSOR:
    {
        POINT pt;
        GetCursorPos( &pt );
        ScreenToClient( hwnd, &pt );
        if (LOWORD(lparam) == HTCLIENT && on_sizing_edge( pt.y ))
        {
            SetCursor( LoadCursorW( 0, (const WCHAR *)IDC_SIZENS ) );
            return TRUE;
        }
        return DefWindowProcW( hwnd, msg, wparam, lparam );
    }

    case WM_MOUSEMOVE:
        track_tray_mouse(hwnd);
        {
            /* only a style that has a plate for it: asking for the place opens the style's data */
            RECT chev = { 0 };
            POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
            if (theme_taskbar_sizes()->tray_icon && chevron_visible()) chev = get_tray_chevron_rect();
            chevron_plate( PtInRect( &chev, pt ) );
        }
        if (sizing_rows && GetCapture() == hwnd)
        {
            /* the height snaps to whole rows of buttons, up to half the screen */
            POINT pt;
            int rows;

            int first = TASKBAR_SIZE( first_row );
            int pitch = max( 1, TASKBAR_SIZE( row_pitch ) );
            GetCursorPos( &pt );
            rows = (GetSystemMetrics( SM_CYSCREEN ) - pt.y - tray_top - first + pitch / 2) / pitch + 1;
            rows = max( 1, min( rows, max_rows() ));
            if (rows != tray_rows)
            {
                tray_rows = rows;
                update_taskbar_layout();
            }
        }
        return 0;

    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (sizing_rows)
        {
            DWORD rows = tray_rows;
            sizing_rows = FALSE;
            if (msg == WM_LBUTTONUP && GetCapture() == hwnd) ReleaseCapture();
            RegSetKeyValueW( HKEY_CURRENT_USER, rows_key, L"Rows", REG_DWORD, &rows, sizeof(rows) );
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (on_sizing_edge( (short)HIWORD(lparam) ))
        {
            sizing_rows = TRUE;
            SetCapture( hwnd );
            return 0;
        }
        if (chevron_visible())
        {
            RECT chev = get_tray_chevron_rect();
            POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
            if (PtInRect( &chev, pt ))
            {
                tray_expanded = !tray_expanded;
                tray_expanded_hover_tick = GetTickCount();
                refresh_inactive_icons();
                update_taskbar_layout();
                InvalidateRect( hwnd, NULL, FALSE );
                return 0;
            }
        }
        break;

    case WM_MOUSELEAVE:
        chevron_plate( FALSE );
        if (tray_expanded) tray_expanded_hover_tick = GetTickCount();
        autohide_tick();
        break;

    case WM_TIMER:
        if (wparam == IDT_FULLSCREEN_GONE)
        {
            if (!fullscreen_app) restore_tray_again();
            else if (!IsWindow( fullscreen_hwnd ))
            {
                abn_update( 0, NULL );
                update_fullscreen_app( 0, NULL );
            }
            return 0;
        }
        if (wparam == IDT_ICON_AGING)
        {
            KillTimer(hwnd, IDT_ICON_AGING);
            refresh_inactive_icons();
            return 0;
        }
        if (wparam == IDT_THEMEREDRAW)
        {
            KillTimer( hwnd, IDT_THEMEREDRAW );
            update_taskbar_layout();
            RedrawWindow( hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW );
            break;
        }
        if (wparam == IDT_AUTOHIDE)
        {
            static BOOL was_down;
            BOOL down = (GetAsyncKeyState( VK_LBUTTON ) & 0x8000) != 0;

            autohide_tick();
            /* the expanded notification area closes when something else is clicked */
            if (tray_expanded && down && !was_down)
            {
                POINT pt;
                RECT area = get_tray_notify_rect();
                GetCursorPos( &pt );
                ScreenToClient( tray_window, &pt );
                if (!PtInRect( &area, pt ))
                {
                    tray_expanded = FALSE;
                    refresh_inactive_icons();
                    update_taskbar_layout();
                }
            }
            if (tray_expanded)
            {
                POINT pt;
                RECT area = get_tray_notify_rect();
                GetCursorPos( &pt );
                ScreenToClient( tray_window, &pt );
                if (PtInRect( &area, pt ) || GetCapture()) tray_expanded_hover_tick = GetTickCount();
                else if (GetTickCount() - tray_expanded_hover_tick >= 5000)
                {
                    tray_expanded = FALSE;
                    refresh_inactive_icons();
                    update_taskbar_layout();
                }
            }
            was_down = down;
            update_tray_timer();
            return 0;
        }
        if (wparam == 9999)
        {
            KillTimer(hwnd, 9999);
            startmenu_on_enter_menu_loop();
            return 0;
        }
        break;

    case WM_ACTIVATE:
        if (LOWORD( wparam ) == WA_INACTIVE) startmenu_view_tray_deactivated();
        break;

    case WM_USER + 0:
        update_systray_balloon_position();
        return 0;

    case WM_USER + 1:
    {
        struct icon *icon;

        LIST_FOR_EACH_ENTRY( icon, &icon_list, struct icon, entry )
        {
            if (!icon->window) continue;
            hide_icon( icon );
            show_icon( icon );
        }

        return 0;
    }

    default:
        return DefWindowProcW( hwnd, msg, wparam, lparam );
    }
    return 0;
}

/* notification posted to the desktop window */
void handle_parent_notify( HWND hwnd, WPARAM wp )
{
    switch (LOWORD(wp))
    {
    case WM_CREATE:
        if (enable_taskbar) taskband_sync_windows();
        break;
    case WM_DESTROY:
        if (enable_taskbar) taskband_sync_windows();
        cleanup_systray_window( hwnd );
        break;
    }
    sync_taskbar_buttons();
}

/* this function creates the listener window */
void initialize_systray( BOOL arg_using_root, BOOL arg_enable_shell, BOOL arg_show_systray, BOOL arg_no_tray_items )
{
    RECT work_rect, primary_rect, taskbar_rect;

    shell_traywnd_class.hIcon = LoadIconW( 0, (const WCHAR *)IDI_WINLOGO );
    shell_traywnd_class.hCursor = LoadCursorW( 0, (const WCHAR *)IDC_ARROW );
    tray_icon_class.hIcon = shell_traywnd_class.hIcon;
    tray_icon_class.hCursor = shell_traywnd_class.hCursor;

    if (arg_using_root)
    {
        show_systray = arg_show_systray;
        enable_taskbar = FALSE;
        enable_dock = TRUE;
    }
    else
    {
        show_systray = arg_show_systray && !arg_enable_shell;
        enable_taskbar = arg_enable_shell;
        enable_dock = FALSE;
    }
    update_icon_size();

    no_tray_items = arg_no_tray_items;

    /* register the systray listener window class */
    if (!RegisterClassExW( &shell_traywnd_class ))
    {
        ERR( "Could not register SysTray window class\n" );
        return;
    }
    if (!RegisterClassExW( &tray_icon_class ))
    {
        ERR( "Could not register Wine SysTray window classes\n" );
        return;
    }

    if (enable_taskbar)
    {
        SystemParametersInfoW( SPI_GETWORKAREA, 0, &work_rect, 0 );
        SetRect( &primary_rect, 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ) );
        SubtractRect( &taskbar_rect, &primary_rect, &work_rect );

        tray_window = CreateWindowExW( WS_EX_TOPMOST | WS_EX_TOOLWINDOW, shell_traywnd_class.lpszClassName, NULL, WS_POPUP | WS_CLIPCHILDREN,
                                       taskbar_rect.left, taskbar_rect.top, taskbar_rect.right - taskbar_rect.left,
                                       taskbar_rect.bottom - taskbar_rect.top, 0, 0, 0, 0 );
    }
    else
    {
        SIZE size = get_window_size();
        tray_window = CreateWindowExW( 0, shell_traywnd_class.lpszClassName, L"", WS_CAPTION | WS_SYSMENU,
                                       CW_USEDEFAULT, CW_USEDEFAULT, size.cx, size.cy, 0, 0, 0, 0 );
        NtUserMessageCall( tray_window, WINE_SYSTRAY_DOCK_INIT, 0, 0, NULL, NtUserSystemTrayCall, FALSE );
    }

    if (!tray_window)
    {
        ERR( "Could not create tray window\n" );
        return;
    }

    if (enable_taskbar)
    {
        /* the full-screen rule is evaluated on SHELLHOOK messages (tray_shell_hook), not on WinEvents (BINT-37) */
        PostMessageW( tray_window, WM_TRAY_FSCHECK, 0, 0 );
        PostMessageW( tray_window, WM_TRAY_HIGHCONTRAST, 0, 0 );   /* a program may have switched it while there was no taskbar */
    }

    /* waylanddpi: start at the DPI of the taskbar's monitor; WM_DPICHANGED follows changes */
    if (wex_dpi_switch()) refresh_tray_dpi_metrics( GetDpiForWindow( tray_window ) );

    LoadStringW( NULL, IDS_START_LABEL, start_label, ARRAY_SIZE( start_label ));

    if (enable_taskbar)
    {
        static const struct { int id; UINT mod, key; } hotkeys[] =
        {
            { IDHK_RUN, MOD_WIN, 'R' }, { IDHK_MINIMIZE_ALL, MOD_WIN, 'M' }, { IDHK_RESTORE_ALL, MOD_WIN | MOD_SHIFT, 'M' },
            { IDHK_EXPLORE, MOD_WIN, 'E' }, { IDHK_FIND, MOD_WIN, 'F' }, { IDHK_SYS_PROPERTIES, MOD_WIN, VK_PAUSE },
            { IDHK_DESKTOP, MOD_WIN, 'D' }, { IDHK_LOCK, MOD_WIN, 'L' },
            { IDHK_ATTENTION, MOD_CONTROL | MOD_ALT, VK_DELETE }, { IDHK_TASKMGR, MOD_CONTROL | MOD_SHIFT, VK_ESCAPE },
        };
        unsigned int i;
        for (i = 0; i < ARRAY_SIZE(hotkeys); i++) RegisterHotKey( tray_window, hotkeys[i].id, hotkeys[i].mod, hotkeys[i].key );
        do_show_systray();
    }
    else do_hide_systray();
    if (enable_taskbar && !no_tray_items)
    {
        DWORD err = WexTrayStart(native_tray_event, tray_window);
        if (err) WARN("Native tray unavailable: %lu\n", err);
        toasts_start( tray_window, WM_TOAST_REQUEST );
    }

    /* As the XP taskbar does once it exists: programs with a notification icon add it again (a shell that started
     * after them, or again after it ended and was restarted) */
    if (enable_taskbar) PostMessageW( HWND_BROADCAST, RegisterWindowMessageW( L"TaskbarCreated" ), 0, 0 );
    if (enable_taskbar) app_menu_start();
}
