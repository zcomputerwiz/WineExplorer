/*
 * WineExplorer Desktop Environment - Power & Battery Tray Applet Implementation
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Implements the authentic Windows XP / Server 2003 system tray power and battery
 * monitor, featuring dynamic battery/AC plug icons, remaining time tooltips,
 * power scheme switching menu, and direct control panel integration.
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <shellapi.h>
#include <wexhost.h>
#include <wexpowercfg.h>

#include "wine/debug.h"
#include "resource.h"
#include "power_backend.h"
#include "powerpolicy.h"
#include "powertray.h"

#include "module.h"
#include "wexres.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define WM_POWERTRAY_NOTIFY  (WM_APP + 220)
#define WM_POWERTRAY_CHANGED (WM_APP + 221)
/* WM_APP + 222 is WEX_WM_POWER_APPLY (wexpowercfg.h) */
#define IDT_POWERTRAY_TIMER  103
#define IDT_POWERPOLICY      104

static HWND g_hwnd_powertray = NULL;
static NOTIFYICONDATAW g_pwr_nid = {0};
static POWER_STATUS_INFO g_pwr_status = {0};
static int g_current_pwr_icon = 0;
static BOOL g_icon_added = FALSE;
static BOOL g_power_watch;

static void update_pwr_tray_icon_and_tooltip(HWND hwnd)
{
    int new_icon_id;
    WCHAR new_tip[128] = {0};
    GLOBAL_USER_POWER_POLICY global;

    power_backend_get_status(&g_pwr_status);
    powerpolicy_set_source(g_pwr_status.has_battery && !g_pwr_status.ac_online);
    if (!g_power_watch || power_backend_uses_fallback())
        SetTimer(hwnd, IDT_POWERTRAY_TIMER, 30000, NULL);
    else
        KillTimer(hwnd, IDT_POWERTRAY_TIMER);

    /* "Always show icon on the taskbar" (powercfg.cpl); without it the icon is there while running on batteries */
    wex_power_read_global(&global, g_pwr_status.has_battery);
    if (!(global.GlobalFlags & EnableSysTrayBatteryMeter) && (!g_pwr_status.has_battery || g_pwr_status.ac_online))
    {
        if (g_icon_added)
        {
            Shell_NotifyIconW(NIM_DELETE, &g_pwr_nid);
            g_icon_added = FALSE;
        }
        return;
    }

    /* Select icon */
    if (g_pwr_status.ac_online || !g_pwr_status.has_battery)
    {
        new_icon_id = IDI_BATTERYPLUG;
        if (g_pwr_status.has_battery && g_pwr_status.is_charging)
            wsprintfW(new_tip, L"%d%% remaining (charging)", g_pwr_status.battery_percent);
        else
            lstrcpyW(new_tip, L"On AC power");
    }
    else
    {
        new_icon_id = IDI_BATT;
        if (g_pwr_status.time_remaining_min > 0)
        {
            int hours = g_pwr_status.time_remaining_min / 60;
            int mins = g_pwr_status.time_remaining_min % 60;
            wsprintfW(new_tip, L"%d:%02d hours (%d%%) remaining", hours, mins, g_pwr_status.battery_percent);
        }
        else
        {
            wsprintfW(new_tip, L"%d%% remaining", g_pwr_status.battery_percent);
        }
    }

    if (!g_icon_added)
    {
        g_current_pwr_icon = new_icon_id;
        memset(&g_pwr_nid, 0, sizeof(g_pwr_nid));
        g_pwr_nid.cbSize = sizeof(NOTIFYICONDATAW);
        g_pwr_nid.hWnd = hwnd;
        g_pwr_nid.uID = 1003;
        g_pwr_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        g_pwr_nid.uCallbackMessage = WM_POWERTRAY_NOTIFY;
        g_pwr_nid.hIcon = LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(new_icon_id));
        lstrcpynW(g_pwr_nid.szTip, new_tip, 128);

        Shell_NotifyIconW(NIM_ADD, &g_pwr_nid);
        g_icon_added = TRUE;
    }
    else if (new_icon_id != g_current_pwr_icon || wcscmp(new_tip, g_pwr_nid.szTip) != 0)
    {
        g_current_pwr_icon = new_icon_id;
        if (g_pwr_nid.hIcon) DestroyIcon(g_pwr_nid.hIcon);
        g_pwr_nid.hIcon = LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(new_icon_id));
        lstrcpynW(g_pwr_nid.szTip, new_tip, 128);

        Shell_NotifyIconW(NIM_MODIFY, &g_pwr_nid);
    }
}

static void show_power_context_menu(HWND hwnd, POINT pt)
{
    static struct wex_power_scheme schemes[WEX_POWER_SCHEMES_MAX];   /* the shell's thread only */
    HMENU hMenu = CreatePopupMenu();
    UINT cmd, i, count, active;
    if (!hMenu) return;

    AppendMenuW(hMenu, MF_STRING, IDM_PWR_PROPERTIES, L"&Adjust Power Properties");
    /* the page is there only on a computer with a battery */
    AppendMenuW(hMenu, g_pwr_status.has_battery ? MF_STRING : MF_STRING | MF_GRAYED, IDM_PWR_OPEN_METER,
                L"&Open Power Meter");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);

    /* the schemes of powercfg.cpl, the user's own ones included */
    count = wex_power_read_schemes(schemes, ARRAY_SIZE(schemes));
    active = wex_power_get_active();
    for (i = 0; i < count; i++)
        AppendMenuW(hMenu, schemes[i].id == active ? MF_STRING | MF_CHECKED : MF_STRING, IDM_PWR_SCHEME_BASE + i,
                    schemes[i].name);

    SetMenuDefaultItem(hMenu, IDM_PWR_PROPERTIES, FALSE);

    SetForegroundWindow(hwnd);
    cmd = TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                         pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(hMenu);

    if (cmd == IDM_PWR_PROPERTIES)
        ShellExecuteW(NULL, L"open", L"control.exe", L"powercfg.cpl", NULL, SW_SHOWNORMAL);
    else if (cmd == IDM_PWR_OPEN_METER)
        ShellExecuteW(NULL, L"open", L"control.exe", L"powercfg.cpl,,1", NULL, SW_SHOWNORMAL);
    else if (cmd >= IDM_PWR_SCHEME_BASE && cmd < IDM_PWR_SCHEME_BASE + count)
    {
        if (!wex_power_set_active(schemes[cmd - IDM_PWR_SCHEME_BASE].id)) powerpolicy_apply();
    }
}

static LRESULT CALLBACK PowerTrayWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_CREATE:
        g_power_watch = !WexHostSubscribe(hwnd, WM_POWERTRAY_CHANGED, WEX_HOST_CHANGE_POWER | WEX_HOST_CHANGE_SLEEP);
        update_pwr_tray_icon_and_tooltip(hwnd);
        powerpolicy_start(hwnd, IDT_POWERPOLICY);
        return 0;

    case WM_POWERTRAY_CHANGED:
        /* the sleep first: the computer waits only a few seconds for the lock */
        powerpolicy_sleep_changed();
        update_pwr_tray_icon_and_tooltip(hwnd);
        return 0;

    case WEX_WM_POWER_APPLY:   /* powercfg.cpl changed something */
        powerpolicy_apply();
        update_pwr_tray_icon_and_tooltip(hwnd);
        return 0;

    case WM_TIMER:
        if (wparam == IDT_POWERTRAY_TIMER) update_pwr_tray_icon_and_tooltip(hwnd);
        else if (wparam == IDT_POWERPOLICY) powerpolicy_timer();
        return 0;

    case WM_POWERTRAY_NOTIFY:
    {
        POINT pt;
        GetCursorPos(&pt);

        switch (LOWORD(lparam))
        {
        case WM_LBUTTONDBLCLK:
            ShellExecuteW(NULL, L"open", L"control.exe", L"powercfg.cpl", NULL, SW_SHOWNORMAL);
            break;

        case WM_RBUTTONUP:
            show_power_context_menu(hwnd, pt);
            break;
        }
        return 0;
    }

    case WM_DESTROY:
        powerpolicy_stop();
        WexHostUnsubscribe(hwnd);
        g_power_watch = FALSE;
        KillTimer(hwnd, IDT_POWERTRAY_TIMER);
        if (g_icon_added)
        {
            Shell_NotifyIconW(NIM_DELETE, &g_pwr_nid);
            if (g_pwr_nid.hIcon)
            {
                DestroyIcon(g_pwr_nid.hIcon);
                g_pwr_nid.hIcon = NULL;
            }
            g_icon_added = FALSE;
        }
        g_hwnd_powertray = NULL;
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

BOOL powertray_init(HWND hwnd_tray)
{
    WNDCLASSEXW wc;
    HINSTANCE hInst;

    if (g_hwnd_powertray) return TRUE;

    memset(&wc, 0, sizeof(wc));
    hInst = stobject_module();

    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = PowerTrayWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = WEX_POWER_TRAY_CLASS;

    RegisterClassExW(&wc);

    g_hwnd_powertray = CreateWindowExW(0, WEX_POWER_TRAY_CLASS, L"Power Tray Window",
                                       WS_OVERLAPPED, 0, 0, 0, 0,
                                       NULL, NULL, hInst, NULL);

    TRACE("PowerTray initialized with hwnd %p\n", g_hwnd_powertray);
    return (g_hwnd_powertray != NULL);
}

void powertray_shutdown(void)
{
    if (g_hwnd_powertray)
    {
        DestroyWindow(g_hwnd_powertray);
        g_hwnd_powertray = NULL;
    }
}

void powertray_update(void)
{
    if (g_hwnd_powertray)
    {
        update_pwr_tray_icon_and_tooltip(g_hwnd_powertray);
    }
}
