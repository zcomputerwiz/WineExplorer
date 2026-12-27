/*
 * Window placement flag probe (B144).
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Build with: gcc -Wall b144-window-placement-probe.c -o b144.exe -luser32
 * Run in an interactive Windows test session.
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>

static void report(HWND hwnd, const char *step)
{
    WINDOWPLACEMENT wp = {sizeof(wp)};

    if (GetWindowPlacement(hwnd, &wp))
        printf("%s: showCmd=%u flags=%#x min=%d max=%d\n", step, wp.showCmd, wp.flags,
               IsIconic(hwnd), IsZoomed(hwnd));
    else
        printf("%s: GetWindowPlacement failed: %lu\n", step, GetLastError());
}

static int compare_show_normal(void)
{
    static const UINT direct[] =
    {
        SW_SHOWNORMAL, SW_MINIMIZE, SW_MAXIMIZE, SW_SHOWNORMAL,
    };
    static const UINT after_restore[] =
    {
        SW_SHOWNORMAL, SW_MINIMIZE, SW_MAXIMIZE, SW_MINIMIZE,
        SW_RESTORE, SW_RESTORE, SW_MAXIMIZE, SW_SHOW, SW_SHOWNORMAL,
    };
    static const DWORD styles[] =
    {
        WS_OVERLAPPEDWINDOW,
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPSIBLINGS,
    };
    unsigned int i, j, k;

    for (i = 0; i < sizeof(styles) / sizeof(styles[0]); ++i)
    {
        for (j = 0; j < 2; ++j)
        {
            const UINT *commands = j ? after_restore : direct;
            unsigned int count = j ? sizeof(after_restore) / sizeof(after_restore[0])
                                   : sizeof(direct) / sizeof(direct[0]);
            HWND hwnd = CreateWindowExW(0, L"STATIC", L"B144", styles[i], 80, 90, 320, 240,
                                       NULL, NULL, GetModuleHandleW(NULL), NULL);
            if (!hwnd)
            {
                fprintf(stderr, "CreateWindowEx failed: %lu\n", GetLastError());
                return 1;
            }
            printf("style=%#lx sequence=%s\n", styles[i], j ? "after restore and show" : "from minimized");
            for (k = 0; k < count; ++k)
            {
                char label[32];
                ShowWindow(hwnd, commands[k]);
                snprintf(label, sizeof(label), "step %u (command %u)", k, commands[k]);
                report(hwnd, label);
            }
            DestroyWindow(hwnd);
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    WINDOWPLACEMENT wp = {sizeof(wp)};
    HWND hwnd;

    if (argc == 2 && !strcmp(argv[1], "--shownormal")) return compare_show_normal();
    hwnd = CreateWindowExW(0, L"STATIC", L"B144", WS_OVERLAPPEDWINDOW,
                          80, 90, 320, 240, NULL, NULL, GetModuleHandleW(NULL), NULL);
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
