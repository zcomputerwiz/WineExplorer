/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * sys-colors-probe.c: the system's colours as programs get them (GetSysColor), one per line as in the registry, in small letters.
 * The registry alone does not tell: SetSysColors keeps its values in a second key, which goes before the permanent one.
 * With a number: waits that many seconds and writes "window text link" as RRGGBB at the start and at each WM_SYSCOLORCHANGE.
 * x86_64-w64-mingw32-gcc -O2 -o sys-colors-probe.exe sys-colors-probe.c -luser32
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static void print_three(void)
{
    static const int index[] = { COLOR_WINDOW, COLOR_WINDOWTEXT, COLOR_HOTLIGHT };
    int i;

    for (i = 0; i < 3; i++)
    {
        DWORD color = GetSysColor(index[i]);
        printf("%02x%02x%02x%c", GetRValue(color), GetGValue(color), GetBValue(color), i < 2 ? ' ' : '\n');
    }
    fflush(stdout);
}

static LRESULT CALLBACK watch_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_SYSCOLORCHANGE) print_three();
    if (msg == WM_TIMER) PostQuitMessage(0);
    return DefWindowProcA(hwnd, msg, wparam, lparam);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; int index; } colors[] =
    {
        { "activeborder", COLOR_ACTIVEBORDER }, { "activetitle", COLOR_ACTIVECAPTION }, { "appworkspace", COLOR_APPWORKSPACE },
        { "background", COLOR_BACKGROUND }, { "buttondkshadow", COLOR_3DDKSHADOW }, { "buttonface", COLOR_BTNFACE },
        { "buttonhilight", COLOR_BTNHIGHLIGHT }, { "buttonlight", COLOR_3DLIGHT }, { "buttonshadow", COLOR_BTNSHADOW },
        { "buttontext", COLOR_BTNTEXT }, { "gradientactivetitle", COLOR_GRADIENTACTIVECAPTION },
        { "gradientinactivetitle", COLOR_GRADIENTINACTIVECAPTION }, { "graytext", COLOR_GRAYTEXT }, { "hilight", COLOR_HIGHLIGHT },
        { "hilighttext", COLOR_HIGHLIGHTTEXT }, { "hottrackingcolor", COLOR_HOTLIGHT }, { "inactiveborder", COLOR_INACTIVEBORDER },
        { "inactivetitle", COLOR_INACTIVECAPTION }, { "inactivetitletext", COLOR_INACTIVECAPTIONTEXT }, { "infotext", COLOR_INFOTEXT },
        { "infowindow", COLOR_INFOBK }, { "menu", COLOR_MENU }, { "menubar", COLOR_MENUBAR }, { "menuhilight", COLOR_MENUHILIGHT },
        { "menutext", COLOR_MENUTEXT }, { "scrollbar", COLOR_SCROLLBAR }, { "titletext", COLOR_CAPTIONTEXT },
        { "window", COLOR_WINDOW }, { "windowframe", COLOR_WINDOWFRAME }, { "windowtext", COLOR_WINDOWTEXT },
    };
    unsigned int i;

    if (argc > 1)
    {
        WNDCLASSA cls = { 0 };
        HWND hwnd;
        MSG msg;

        cls.lpfnWndProc = watch_proc;
        cls.lpszClassName = "SysColorsProbe";
        RegisterClassA(&cls);
        hwnd = CreateWindowA(cls.lpszClassName, "colors", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, 0, 0, 0, NULL);
        SetTimer(hwnd, 1, atoi(argv[1]) * 1000, NULL);
        print_three();
        while (GetMessageA(&msg, 0, 0, 0)) DispatchMessageA(&msg);
        return 0;
    }
    for (i = 0; i < sizeof(colors) / sizeof(colors[0]); i++)
    {
        DWORD color = GetSysColor(colors[i].index);
        printf("%s=%u %u %u\n", colors[i].name, GetRValue(color), GetGValue(color), GetBValue(color));
    }
    return 0;
}
