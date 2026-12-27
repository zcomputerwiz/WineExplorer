/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/*
 * shell-dpi-probe.c: helper of scripts/wexbuild-root/x11-shell-dpi.sh, DPI aware per monitor.
 *   wait          waits up to 30 s for the taskbar
 *   dpi           the DPI of the system
 *   rect CLASS    the place of a window of the shell, as "left top width height", or "none"; CLASS is a top-level window or a
 *                 child of the taskbar
 */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <stdio.h>
#include <wchar.h>

struct search { const WCHAR *name; HWND found; };

static BOOL CALLBACK find(HWND hwnd, LPARAM arg)
{
    struct search *search = (struct search *)arg;
    WCHAR name[64];

    if (IsWindowVisible(hwnd) && GetClassNameW(hwnd, name, ARRAYSIZE(name)) && !_wcsicmp(name, search->name)) search->found = hwnd;
    return !search->found;
}

int wmain(int argc, WCHAR **argv)
{
    struct search search = { argc > 2 ? argv[2] : L"" };
    RECT rect;
    int i;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc < 2) return 2;
    if (!wcscmp(argv[1], L"wait"))
    {
        for (i = 0; i < 120; i++, Sleep(250))
        {
            HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);
            if (tray && IsWindowVisible(tray)) return 0;
        }
        return 1;
    }
    if (!wcscmp(argv[1], L"dpi")) { printf("%u\n", GetDpiForSystem()); return 0; }
    EnumWindows(find, (LPARAM)&search);
    if (!search.found) EnumChildWindows(FindWindowW(L"Shell_TrayWnd", NULL), find, (LPARAM)&search);
    if (!search.found || !GetWindowRect(search.found, &rect)) { printf("none\n"); return 1; }
    printf("%ld %ld %ld %ld\n", rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
    return 0;
}
