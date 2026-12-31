/*
 * WineExplorer Desktop Environment - Volume System Tray Applet Implementation
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Implements the authentic Windows XP / Server 2003 system tray volume monitor,
 * featuring dynamic speaker / mute icons, master volume tooltips, left-click
 * popup slider, double-click mixer launch, and right-click audio properties menu.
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
#include <wextray.h>

#include "wine/debug.h"
#include "resource.h"
#include "audio_backend.h"
#include "trayvol_dialog.h"
#include "volumetray.h"

#include "module.h"
#include "wexres.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define WM_VOLUMETRAY_NOTIFY (WM_APP + 210)
#define WM_VOLUMETRAY_CHANGED (WM_APP + 211)
#define IDT_VOLUMETRAY_RETRY 101
#define VOLUMETRAY_CLASS_NAME L"Volume Tray Window"
/* bits of Applets\SysTray "Services" as on Windows: 1 power, 2 unplug or eject hardware, 4 volume */
#define STSERVICE_VOLUME 0x00000004

static HWND g_hwnd_volumetray = NULL;
static struct wex_tray_icon g_vol_tray;
static AUDIO_STATUS_INFO g_audio_status;
static int g_current_vol_icon = 0;

static BOOL is_volume_icon_enabled(void)
{
    DWORD services = STSERVICE_VOLUME;
    DWORD size = sizeof(services);

    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Applets\\SysTray",
                     L"Services", RRF_RT_REG_DWORD, NULL, &services, &size))
        return TRUE;
    return (services & STSERVICE_VOLUME) != 0;
}

static void update_vol_tray_icon_and_tooltip(HWND hwnd)
{
    int new_icon_id;
    HICON old;
    WCHAR new_tip[128] = {0};

    if (!is_volume_icon_enabled())
    {
        wex_tray_hide(&g_vol_tray);
        return;
    }

    audio_backend_get_status(&g_audio_status);

    if (!g_audio_status.available)
    {
        /* No audio device: Windows shows no volume icon at all */
        wex_tray_hide(&g_vol_tray);
        return;
    }

    if (g_audio_status.is_muted)
    {
        new_icon_id = IDI_MUTE;
        lstrcpyW(new_tip, L"Volume (muted)");
    }
    else
    {
        new_icon_id = IDI_VOLUME;
        wsprintfW(new_tip, L"Volume: %d%%", g_audio_status.volume_percent);
    }

    if (!g_vol_tray.added || new_icon_id != g_current_vol_icon || wcscmp(new_tip, g_vol_tray.nid.szTip) != 0)
    {
        g_current_vol_icon = new_icon_id;
        old = g_vol_tray.nid.hIcon;
        g_vol_tray.nid.hIcon = wexres_small_icon(new_icon_id);
        lstrcpynW(g_vol_tray.nid.szTip, new_tip, 128);
        wex_tray_show(&g_vol_tray);
        if (old) DestroyIcon(old);
    }
}

static void show_volume_context_menu(HWND hwnd, POINT pt)
{
    HMENU hMenu = CreatePopupMenu();
    UINT cmd;

    if (!hMenu) return;

    AppendMenuW(hMenu, MF_STRING, IDM_VOL_OPEN_MIXER, L"&Open Volume Control");
    AppendMenuW(hMenu, MF_STRING, IDM_VOL_AUDIO_PROPS, L"&Adjust Audio Properties");

    SetMenuDefaultItem(hMenu, IDM_VOL_OPEN_MIXER, FALSE);

    SetForegroundWindow(hwnd);
    cmd = TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                         pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(hMenu);

    switch (cmd)
    {
    case IDM_VOL_OPEN_MIXER:
        ShellExecuteW(NULL, L"open", L"sndvol32.exe", NULL, NULL, SW_SHOWNORMAL);
        break;

    case IDM_VOL_AUDIO_PROPS:
        ShellExecuteW(NULL, L"open", L"control.exe", L"mmsys.cpl", NULL, SW_SHOWNORMAL);
        break;
    }
}

static LRESULT CALLBACK VolumeTrayWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (wex_tray_again(&g_vol_tray, msg, wparam))
    {
        wex_tray_show(&g_vol_tray);
        return 0;
    }

    switch (msg)
    {
    case WM_CREATE:
    {
        wex_tray_init(&g_vol_tray, hwnd, 1002, WM_VOLUMETRAY_NOTIFY, IDT_VOLUMETRAY_RETRY);

        /* the first notification comes when the sound server answers, also when it starts after the shell */
        if (WexHostSubscribe(hwnd, WM_VOLUMETRAY_CHANGED, WEX_HOST_CHANGE_AUDIO))
            WARN("no notification of volume changes\n");
        update_vol_tray_icon_and_tooltip(hwnd);
        return 0;
    }

    case WM_VOLUMETRAY_CHANGED:
    {
        MSG next;

        /* a dragged slider sends many: one look for all that wait */
        while (PeekMessageW(&next, hwnd, WM_VOLUMETRAY_CHANGED, WM_VOLUMETRAY_CHANGED, PM_REMOVE))
        {
            if (next.message != WM_QUIT) continue;   /* comes through every filter */
            PostQuitMessage((int)next.wParam);
            return 0;
        }
        update_vol_tray_icon_and_tooltip(hwnd);
        trayvol_refresh();
        return 0;
    }

    case WM_APPCOMMAND:   /* from the taskbar: the volume keys, in steps of Windows 10 */
        switch (GET_APPCOMMAND_LPARAM(lparam))
        {
        case APPCOMMAND_VOLUME_MUTE:
            audio_backend_get_status(&g_audio_status);
            if (g_audio_status.available) audio_backend_set_mute(!g_audio_status.is_muted);
            return TRUE;

        case APPCOMMAND_VOLUME_UP:
            audio_backend_step_volume(2);
            audio_backend_set_mute(FALSE);
            return TRUE;

        case APPCOMMAND_VOLUME_DOWN:
            audio_backend_step_volume(-2);
            return TRUE;
        }
        break;

    case WM_SETTINGCHANGE:
        /* Follow mmsys.cpl "Place volume icon in the taskbar" changes immediately */
        if (!lparam || !wcsicmp((const WCHAR *)lparam, L"Applets\\SysTray"))
            update_vol_tray_icon_and_tooltip(hwnd);
        return 0;

    case WM_VOLUMETRAY_NOTIFY:
    {
        static DWORD last_dblclk;
        POINT pt;
        GetCursorPos(&pt);

        switch (LOWORD(lparam))
        {
        case WM_LBUTTONUP:
            /* a click opens the slider on release (the press would deactivate it again); not after a double click */
            if (GetTickCount() - last_dblclk > 500) trayvol_toggle(hwnd, pt);
            break;

        case WM_LBUTTONDBLCLK:
            last_dblclk = GetTickCount();
            trayvol_dismiss();
            ShellExecuteW(NULL, L"open", L"sndvol32.exe", NULL, NULL, SW_SHOWNORMAL);
            break;

        case WM_RBUTTONUP:
            trayvol_dismiss();
            show_volume_context_menu(hwnd, pt);
            break;

        case WM_MOUSEWHEEL:
        {
            short delta = (short)HIWORD(wparam);
            int step = (delta > 0) ? 5 : -5;
            audio_backend_step_volume(step);
            update_vol_tray_icon_and_tooltip(hwnd);
            break;
        }
        }
        return 0;
    }

    case WM_DESTROY:
        WexHostUnsubscribe(hwnd);
        trayvol_dismiss();
        wex_tray_hide(&g_vol_tray);
        g_hwnd_volumetray = NULL;
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

BOOL volumetray_init(HWND hwnd_tray)
{
    WNDCLASSEXW wc = {0};
    HINSTANCE hInst = stobject_module();

    if (g_hwnd_volumetray) return TRUE;

    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = VolumeTrayWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = VOLUMETRAY_CLASS_NAME;

    RegisterClassExW(&wc);

    g_hwnd_volumetray = CreateWindowExW(0, VOLUMETRAY_CLASS_NAME, L"Volume Tray Window",
                                        WS_OVERLAPPED, 0, 0, 0, 0,
                                        NULL, NULL, hInst, NULL);

    TRACE("VolumeTray initialized with hwnd %p\n", g_hwnd_volumetray);
    return (g_hwnd_volumetray != NULL);
}

void volumetray_shutdown(void)
{
    if (g_hwnd_volumetray)
    {
        DestroyWindow(g_hwnd_volumetray);
        g_hwnd_volumetray = NULL;
    }
}

void volumetray_update(void)
{
    if (g_hwnd_volumetray)
    {
        update_vol_tray_icon_and_tooltip(g_hwnd_volumetray);
    }
}
