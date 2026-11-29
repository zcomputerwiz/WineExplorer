/*
 * dwm-acrylic-bench-probe: an Acrylic window of a given size with something animating behind it
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/* dwm-acrylic-bench-probe WIDTH HEIGHT SECONDS: the cost of the Acrylic backdrop per frame. A window behind (the size of
 * the Acrylic one, at the same place) is repainted with a changing colour about every 16 ms, so the compositor has to
 * redo the Acrylic window's backdrop each frame; the Acrylic window (the whole client area is the backdrop, frame extended
 * with margins -1, DWMSBT_TRANSIENTWINDOW) is on top at (0,0). The compositor's own trace (WINEDEBUG=+wexhost) gives the
 * time of the backdrop pass; the driver (scripts/wexbuild-root/acrylic-bench.sh) reads it and the process's CPU time.
 * Build: x86_64-w64-mingw32-gcc -municode -mwindows -o dwm-acrylic-bench-probe.exe dwm-acrylic-bench-probe.c
 *        -luser32 -lgdi32 -ldwmapi */

#include <windows.h>
#include <dwmapi.h>
#include <stdlib.h>
#include <wchar.h>

#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

static LRESULT CALLBACK back_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint( hwnd, &ps );
        DWORD t = GetTickCount() / 16;
        HBRUSH brush = CreateSolidBrush( RGB( (t * 5) & 255, (t * 3) & 255, (t * 7) & 255 ) );
        RECT rc;
        GetClientRect( hwnd, &rc );
        FillRect( dc, &rc, brush );
        DeleteObject( brush );
        EndPaint( hwnd, &ps );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

int WINAPI wWinMain( HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show )
{
    MARGINS margins = { -1, -1, -1, -1 };
    WNDCLASSW back = { 0 }, front = { 0 };
    int width = 1920, height = 1080, seconds = 20;
    DWORD backdrop = 3, deadline, next = 0;
    HWND back_window, acrylic;
    MSG msg;

    if (cmdline && *cmdline) swscanf( cmdline, L"%d %d %d", &width, &height, &seconds );
    back.lpfnWndProc = back_proc;
    back.hInstance = inst;
    back.lpszClassName = L"DwmAcrylicBenchBack";
    RegisterClassW( &back );
    front.lpfnWndProc = DefWindowProcW;
    front.hInstance = inst;
    front.hbrBackground = (HBRUSH)GetStockObject( BLACK_BRUSH );
    front.lpszClassName = L"DwmAcrylicBenchFront";
    RegisterClassW( &front );

    back_window = CreateWindowExW( 0, back.lpszClassName, L"behind", WS_POPUP | WS_VISIBLE, 0, 0, width, height,
                                   NULL, NULL, inst, NULL );
    acrylic = CreateWindowExW( 0, front.lpszClassName, L"acrylic", WS_OVERLAPPEDWINDOW, 0, 0, width, height,
                               NULL, NULL, inst, NULL );
    DwmExtendFrameIntoClientArea( acrylic, &margins );
    DwmSetWindowAttribute( acrylic, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop) );
    ShowWindow( acrylic, SW_SHOWNORMAL );
    UpdateWindow( acrylic );
    deadline = GetTickCount() + seconds * 1000;
    while (GetTickCount() < deadline)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        if (GetTickCount() >= next)
        {
            next = GetTickCount() + 16;
            InvalidateRect( back_window, NULL, FALSE );
        }
        Sleep( 4 );
    }
    return 0;
}
