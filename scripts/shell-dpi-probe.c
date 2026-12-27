/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/*
 * shell-dpi-probe.c: helper of scripts/wexbuild-root/x11-shell-dpi.sh, DPI aware per monitor.
 *   wait          waits up to 30 s for the taskbar
 *   dpi           the DPI of the system
 *   rect CLASS    the place of a window of the shell, as "left top width height", or "none"; CLASS is a top-level window or a
 *                 child of the taskbar
 * Of the visible dialog whose title contains TITLE and that has the control ID (waits up to 15 s for it):
 *   text TITLE ID      its text, or "hidden"
 *   press TITLE ID     clicks a button
 *   choose TITLE ID N  selects the entry N of a list, as the mouse does
 *   type TITLE ID TEXT writes into the edit field of a list
 *   enter TITLE ID     presses Enter in the edit field of a list
 *   gone TITLE         waits up to 15 s until there is no such dialog
 */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <stdio.h>
#include <wchar.h>

struct search { const WCHAR *name; HWND found; int id; };

static BOOL CALLBACK find(HWND hwnd, LPARAM arg)
{
    struct search *search = (struct search *)arg;
    WCHAR name[64];

    if (IsWindowVisible(hwnd) && GetClassNameW(hwnd, name, ARRAYSIZE(name)) && !_wcsicmp(name, search->name)) search->found = hwnd;
    return !search->found;
}

static HWND find_control(HWND parent, int id);

static BOOL CALLBACK find_dialog(HWND hwnd, LPARAM arg)
{
    struct search *search = (struct search *)arg;
    WCHAR text[200];

    if (IsWindowVisible(hwnd) && GetClassNameW(hwnd, text, ARRAYSIZE(text)) && !wcscmp(text, L"#32770") &&
        GetWindowTextW(hwnd, text, ARRAYSIZE(text)) && wcsstr(text, search->name) &&
        (!search->id || find_control(hwnd, search->id))) search->found = hwnd;
    return !search->found;
}

static HWND find_control(HWND parent, int id)
{
    HWND hwnd = GetDlgItem(parent, id), child;

    for (child = GetWindow(parent, GW_CHILD); !hwnd && child; child = GetWindow(child, GW_HWNDNEXT))
        if (IsWindowVisible(child) && GetDlgItem(child, id)) hwnd = GetDlgItem(child, id);   /* a page of a property sheet */
    return hwnd;
}

static int dialog(int argc, WCHAR **argv)
{
    HWND control = NULL;
    WCHAR text[300];
    int i, id = argc > 3 ? _wtoi(argv[3]) : 0;

    for (i = 0; i < 60; i++, Sleep(250))
    {
        struct search search = { argv[2], NULL, id };

        EnumWindows(find_dialog, (LPARAM)&search);
        if (!wcscmp(argv[1], L"gone")) { if (!search.found) return 0; }
        else if (search.found && (control = find_control(search.found, id))) break;
    }
    if (!control) { printf("no dialog\n"); return 1; }
    if (!wcscmp(argv[1], L"text"))
    {
        SendMessageW(control, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text);
        printf("%ls\n", IsWindowVisible(control) ? text : L"hidden");
    }
    else if (!wcscmp(argv[1], L"press")) PostMessageW(control, BM_CLICK, 0, 0);
    else if (!wcscmp(argv[1], L"choose") && argc > 4)
    {
        SendMessageW(control, CB_SETCURSEL, _wtoi(argv[4]), 0);
        SendMessageW(GetParent(control), WM_COMMAND, MAKEWPARAM(id, CBN_SELENDOK), (LPARAM)control);
        SendMessageW(GetParent(control), WM_COMMAND, MAKEWPARAM(id, CBN_SELCHANGE), (LPARAM)control);
    }
    else if (!wcscmp(argv[1], L"type") && argc > 4)
    {
        SendMessageW(control, WM_SETTEXT, 0, (LPARAM)argv[4]);
        SendMessageW(GetParent(control), WM_COMMAND, MAKEWPARAM(id, CBN_EDITCHANGE), (LPARAM)control);
    }
    else if (!wcscmp(argv[1], L"enter"))
    {
        HWND edit = FindWindowExW(control, NULL, L"Edit", NULL);
        PostMessageW(GetParent(control), WM_NEXTDLGCTL, (WPARAM)control, TRUE);
        PostMessageW(edit, WM_KEYDOWN, VK_RETURN, 0x001c0001);
        PostMessageW(edit, WM_KEYUP, VK_RETURN, 0xc01c0001);
    }
    else return 2;
    return 0;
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
    if (argc > 2 && wcscmp(argv[1], L"rect")) return dialog(argc, argv);
    EnumWindows(find, (LPARAM)&search);
    if (!search.found) EnumChildWindows(FindWindowW(L"Shell_TrayWnd", NULL), find, (LPARAM)&search);
    if (!search.found || !GetWindowRect(search.found, &rect)) { printf("none\n"); return 1; }
    printf("%ld %ld %ld %ld\n", rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
    return 0;
}
