/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

/* "Safely Remove Hardware": the icon is there while a disk is that somebody has plugged in. The work is done by the mount manager
 * (IOCTL_STORAGE_EJECT_MEDIA); the texts are those of ReactOS' dll/shellext/stobject/hotplug.cpp, which are Windows'. */

#include <stdio.h>
#include <windows.h>
#include <winioctl.h>
#include <dbt.h>
#include <shellapi.h>
#define WINE_MOUNTMGR_EXTENSIONS
#include <ddk/mountmgr.h>
#include "wine/debug.h"
#include "drivetray.h"
#include "module.h"
#include "resource.h"
#include "wexres.h"
#include "wextray.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define WM_DRIVETRAY_NOTIFY (WM_APP + 230)
#define WM_DRIVETRAY_DONE   (WM_APP + 231)
#define IDT_DRIVETRAY_RETRY 106
#define IDT_DRIVETRAY_LOOK  107

static HWND g_hwnd_drivetray;
static struct wex_tray_icon g_tray;
static BOOL g_balloon;   /* which needs the icon */

static BOOL is_plugged_in(WCHAR letter)
{
    struct mountmgr_drive_operation op = { MOUNTMGR_DRIVE_QUERY };
    WCHAR root[] = L"A:\\";
    HANDLE mountmgr;
    ULONG result = 0;
    DWORD size;

    root[0] = op.letter = letter;
    if (GetDriveTypeW(root) != DRIVE_REMOVABLE && GetDriveTypeW(root) != DRIVE_FIXED) return FALSE;
    if ((mountmgr = CreateFileW(MOUNTMGR_DOS_DEVICE_NAME, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE) return FALSE;
    if (!DeviceIoControl(mountmgr, IOCTL_MOUNTMGR_DRIVE_OPERATION, &op, sizeof(op), &result, sizeof(result), &size, NULL)) result = 0;
    CloseHandle(mountmgr);
    return result && GetVolumeInformationW(root, NULL, 0, NULL, NULL, NULL, NULL, 0);
}

static DWORD get_drives(void)
{
    DWORD drives = GetLogicalDrives(), ret = 0;
    int i;

    for (i = 0; i < 26; i++) if ((drives & (1 << i)) && is_plugged_in('A' + i)) ret |= 1 << i;
    return ret;
}

static void update_icon(void)
{
    if (!get_drives()) wex_tray_hide(&g_tray);
    else if (!g_tray.added)
    {
        g_tray.nid.hIcon = LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(IDI_HOTPLUG));
        lstrcpyW(g_tray.nid.szTip, L"Safely Remove Hardware");
        wex_tray_show(&g_tray);
    }
}

/* Not on the tray's thread: the programs are asked to let go of the disk, this one among them, and what was copied last is written. */
static DWORD CALLBACK eject_thread(void *arg)
{
    WCHAR device[] = L"\\\\.\\A:";
    HANDLE handle;
    DWORD size;
    BOOL ok;

    device[4] = PtrToUlong(arg);
    handle = CreateFileW(device, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok = handle != INVALID_HANDLE_VALUE && DeviceIoControl(handle, IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &size, NULL);
    if (!ok) WARN("%s: %lu\n", debugstr_w(device), GetLastError());
    if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    PostMessageW(g_hwnd_drivetray, WM_DRIVETRAY_DONE, ok, 0);
    return 0;
}

static void show_menu(HWND hwnd)
{
    HMENU menu = CreatePopupMenu();
    DWORD drives = get_drives();
    WCHAR text[128], label[40], root[] = L"A:\\";
    HANDLE thread;
    POINT pt;
    UINT cmd;
    int i;

    for (i = 0; i < 26; i++)
    {
        if (!(drives & (1 << i))) continue;
        root[0] = 'A' + i;
        if (!GetVolumeInformationW(root, label, ARRAY_SIZE(label), NULL, NULL, NULL, NULL, 0) || !label[0]) lstrcpyW(label, L"Drive");
        swprintf(text, ARRAY_SIZE(text), L"Safely remove USB Mass Storage Device - %ls (%c:)", label, root[0]);
        AppendMenuW(menu, MF_STRING, root[0], text);
    }
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(menu);
    if (cmd && (thread = CreateThread(NULL, 0, eject_thread, ULongToPtr(cmd), 0, NULL))) CloseHandle(thread);
}

static LRESULT CALLBACK DriveTrayWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (wex_tray_again(&g_tray, msg, wparam))
    {
        wex_tray_show(&g_tray);
        return 0;
    }

    switch (msg)
    {
    case WM_CREATE:
        wex_tray_init(&g_tray, hwnd, 1005, WM_DRIVETRAY_NOTIFY, IDT_DRIVETRAY_RETRY);
        update_icon();
        return 0;

    case WM_DEVICECHANGE:
        /* the sender waits: look when it has gone on */
        if (wparam == DBT_DEVICEARRIVAL || (wparam == DBT_DEVICEREMOVECOMPLETE && !g_balloon)) SetTimer(hwnd, IDT_DRIVETRAY_LOOK, 200, NULL);
        return TRUE;

    case WM_TIMER:
        if (wparam != IDT_DRIVETRAY_LOOK) break;
        KillTimer(hwnd, IDT_DRIVETRAY_LOOK);
        g_balloon = FALSE;
        update_icon();
        return 0;

    case WM_DRIVETRAY_NOTIFY:
        if (LOWORD(lparam) == WM_LBUTTONUP || LOWORD(lparam) == WM_RBUTTONUP) show_menu(hwnd);
        return 0;

    case WM_DRIVETRAY_DONE:
        if (wparam)
        {
            /* the balloon needs the icon, which goes with it when this was the last disk */
            KillTimer(hwnd, IDT_DRIVETRAY_LOOK);
            wex_tray_balloon(&g_tray, L"Safe To Remove Hardware",
                             L"The 'USB Mass Storage Device' device can now be safely removed from the system.", NIIF_INFO);
            g_balloon = TRUE;
            SetTimer(hwnd, IDT_DRIVETRAY_LOOK, 10000, NULL);
        }
        else MessageBoxW(NULL, L"The device 'Generic volume' cannot be stopped right now. Try stopping the device again later.",
                         L"Problem Ejecting USB Mass Storage Device", MB_OK | MB_ICONEXCLAMATION | MB_SETFOREGROUND);
        return 0;

    case WM_DESTROY:
        wex_tray_hide(&g_tray);
        g_hwnd_drivetray = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

BOOL drivetray_init(void)
{
    WNDCLASSEXW wc = { sizeof(wc) };

    if (g_hwnd_drivetray) return TRUE;
    wc.lpfnWndProc = DriveTrayWndProc;
    wc.hInstance = stobject_module();
    wc.lpszClassName = L"WexDriveTray";
    RegisterClassExW(&wc);
    g_hwnd_drivetray = CreateWindowExW(0, wc.lpszClassName, L"Drive Tray Window", WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    return g_hwnd_drivetray != NULL;
}

void drivetray_shutdown(void)
{
    if (g_hwnd_drivetray) DestroyWindow(g_hwnd_drivetray);
}
