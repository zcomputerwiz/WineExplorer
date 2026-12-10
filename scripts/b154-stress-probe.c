/*
 * b154-stress-probe: a layered window with a system backdrop, one thread calling UpdateLayeredWindow and one
 * SetWindowRgn on it (B154: x11drv's X_GetProperty on a window that is gone ends the process with BadWindow)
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

/* ARGUMENTS: the seconds to run (default 20), then "nobackdrop" to leave the system backdrop out. Prints "rounds N" every second and "done" at the end; a process that
 * ends earlier (the X error) never prints "done".
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -mwindows -o b154-stress-probe.exe b154-stress-probe.c
 *        -luser32 -lgdi32 -ldwmapi */

#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

static HWND hwnd;
static volatile LONG stop, rounds_layered, rounds_region;

static DWORD WINAPI layered_thread( void *arg )
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 200, -150, 1, 32, BI_RGB } };
    HDC screen = GetDC( NULL ), mem = CreateCompatibleDC( screen );
    void *bits;
    HBITMAP bitmap = CreateDIBSection( screen, &bmi, DIB_RGB_COLORS, &bits, NULL, 0 );
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 200, AC_SRC_ALPHA };
    SIZE size = { 200, 150 };
    POINT zero = { 0, 0 };

    SelectObject( mem, bitmap );
    while (!stop)
    {
        DWORD i;
        for (i = 0; i < 200 * 150; i++) ((DWORD *)bits)[i] = 0xc0000000 | (i * 7 + rounds_layered);
        UpdateLayeredWindow( hwnd, screen, NULL, &size, mem, &zero, 0, &blend, ULW_ALPHA );
        InterlockedIncrement( &rounds_layered );
    }
    return 0;
}

static DWORD WINAPI region_thread( void *arg )
{
    while (!stop)
    {
        HRGN rgn = (rounds_region & 1) ? CreateRectRgn( 10, 10, 190, 140 ) : NULL;
        SetWindowRgn( hwnd, rgn, TRUE );
        InterlockedIncrement( &rounds_region );
    }
    return 0;
}

int WINAPI wWinMain( HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show )
{
    WNDCLASSW wc = { 0 };
    MSG msg;
    DWORD backdrop = 3, deadline, last = 0;
    HANDLE threads[2];
    int seconds = cmdline && *cmdline ? _wtoi( cmdline ) : 20;
    BOOL use_backdrop = !(cmdline && wcsstr( cmdline, L"nobackdrop" ));

    wc.lpfnWndProc   = DefWindowProcW;
    wc.hInstance     = inst;
    wc.hbrBackground = (HBRUSH)GetStockObject( BLACK_BRUSH );
    wc.lpszClassName = L"B154Stress";
    RegisterClassW( &wc );
    hwnd = CreateWindowExW( WS_EX_LAYERED, wc.lpszClassName, L"b154", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            100, 100, 200, 150, NULL, NULL, inst, NULL );
    if (use_backdrop) DwmSetWindowAttribute( hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop) );
    threads[0] = CreateThread( NULL, 0, layered_thread, NULL, 0, NULL );
    threads[1] = CreateThread( NULL, 0, region_thread, NULL, 0, NULL );
    deadline = GetTickCount() + seconds * 1000;
    while (GetTickCount() < deadline)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 20 );
        if (GetTickCount() - last >= 1000)
        {
            last = GetTickCount();
            printf( "rounds %ld %ld\n", rounds_layered, rounds_region );
            fflush( stdout );
        }
    }
    stop = 1;
    WaitForMultipleObjects( 2, threads, TRUE, 5000 );
    printf( "done\n" );
    return 0;
}
