/*
 * Window placement flag probe (B144).
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Build with: gcc -Wall b144-window-placement-probe.c -o b144.exe -luser32
 * Run in an interactive Windows test session.
 */

#include <windows.h>
#include <stdio.h>

static void report(HWND hwnd, const char *step)
{
    WINDOWPLACEMENT wp = {sizeof(wp)};

    if (GetWindowPlacement(hwnd, &wp))
        printf("%s: showCmd=%u flags=%#x min=%d max=%d\n", step, wp.showCmd, wp.flags,
               IsIconic(hwnd), IsZoomed(hwnd));
    else
        printf("%s: GetWindowPlacement failed: %lu\n", step, GetLastError());
}

int main(void)
{
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"B144", WS_OVERLAPPEDWINDOW,
                               80, 90, 320, 240, NULL, NULL, GetModuleHandleW(NULL), NULL);
    WINDOWPLACEMENT wp = {sizeof(wp)};

    if (!hwnd)
    {
        fprintf(stderr, "CreateWindowEx failed: %lu\n", GetLastError());
        return 1;
    }
    ShowWindow(hwnd, SW_SHOWNORMAL);
    report(hwnd, "normal");
    ShowWindow(hwnd, SW_MAXIMIZE);
    report(hwnd, "normal -> maximized");
    ShowWindow(hwnd, SW_MINIMIZE);
    report(hwnd, "maximized -> minimized");
    ShowWindow(hwnd, SW_RESTORE);
    report(hwnd, "minimized from max -> restored");
    ShowWindow(hwnd, SW_RESTORE);
    report(hwnd, "maximized -> restored");
    ShowWindow(hwnd, SW_MINIMIZE);
    report(hwnd, "normal -> minimized");
    ShowWindow(hwnd, SW_MAXIMIZE);
    report(hwnd, "minimized from normal -> explicitly maximized");
    ShowWindow(hwnd, SW_SHOWNORMAL);
    report(hwnd, "explicitly maximized -> shownormal");
    if (!GetWindowPlacement(hwnd, &wp))
    {
        fprintf(stderr, "GetWindowPlacement failed: %lu\n", GetLastError());
        DestroyWindow(hwnd);
        return 1;
    }
    wp.flags = WPF_RESTORETOMAXIMIZED;
    wp.showCmd = SW_SHOWMINIMIZED;
    if (!SetWindowPlacement(hwnd, &wp))
        fprintf(stderr, "SetWindowPlacement failed: %lu\n", GetLastError());
    report(hwnd, "SetWindowPlacement(SW_SHOWMINIMIZED, WPF_RESTORETOMAXIMIZED)");
    ShowWindow(hwnd, SW_RESTORE);
    report(hwnd, "restored after SetWindowPlacement");
    DestroyWindow(hwnd);
    return 0;
}
