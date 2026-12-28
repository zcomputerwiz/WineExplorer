/*
 * Which page Task Manager shows and which control has the focus
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Prints "PAGE CLASS SEEN": the number of the page from 0, the class of the control with the focus, "seen" or "hidden". "none" without a window.
 * Build: x86_64-w64-mingw32-gcc -municode -O2 -o taskmgr-pages-probe.exe taskmgr-pages-probe.c -luser32 (and with i686-w64-mingw32-gcc).
 */
#include <stdio.h>
#include <windows.h>
#include <commctrl.h>

static BOOL CALLBACK find(HWND hwnd, LPARAM lparam)
{
    HWND tab = FindWindowExW(hwnd, NULL, L"SysTabControl32", NULL);

    if (!tab || !IsWindowVisible(hwnd)) return TRUE;
    *(HWND *)lparam = tab;
    return FALSE;
}

int wmain(void)
{
    GUITHREADINFO info = { sizeof(info) };
    WCHAR class[64] = L"nothing";
    HWND tab = NULL;

    EnumWindows(find, (LPARAM)&tab);
    if (!tab)
    {
        printf("none\n");
        return 1;
    }
    GetGUIThreadInfo(GetWindowThreadProcessId(tab, NULL), &info);
    if (info.hwndFocus) GetClassNameW(info.hwndFocus, class, ARRAYSIZE(class));
    printf("%d %ls %s\n", (int)SendMessageW(tab, TCM_GETCURSEL, 0, 0), class, IsWindowVisible(info.hwndFocus) ? "seen" : "hidden");
    return 0;
}
