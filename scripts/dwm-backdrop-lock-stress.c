/*
 * dwm-backdrop-lock-stress: the lock order of window_surface_flush against apply_window_pos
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

/* dwm-backdrop-lock-stress [SECONDS]: a layered window with a system backdrop (so that the surface has the DWM backdrop
 * properties and window_surface_flush applies them), one thread flushing its surface (UpdateLayeredWindow) and one moving
 * and re-shaping the window (SetWindowRgn: the user lock, then the surface lock in update_surface_region).
 * Before the backdrop read moved ahead of the surface lock, the first took the surface lock and then the user lock
 * (get_window_rects), and the two could deadlock (Notepad's start stalled that way about once in four runs). The main
 * thread pumps messages and watches both counters: no progress of either for 5 s is a deadlock (exit 1, "DEADLOCK"). When
 * the deadlock holds the user lock the watching thread blocks as well and prints nothing: the caller's timeout is then the
 * verdict (exit status 124 of timeout(1)).
 * Build: x86_64-w64-mingw32-gcc -municode -mwindows -O2 -o dwm-backdrop-lock-stress.exe dwm-backdrop-lock-stress.c
 *        -luser32 -lgdi32 -ldwmapi */

#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

static volatile LONG flushes, moves, stop;
static HWND hwnd;
static HDC memdc;

static DWORD WINAPI flush_thread( void *arg )
{
    SIZE size = { 300, 200 };
    POINT zero = { 0, 0 };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };

    while (!stop)
    {
        UpdateLayeredWindow( hwnd, NULL, NULL, &size, memdc, &zero, 0, &blend, ULW_ALPHA );
        InterlockedIncrement( &flushes );
    }
    return 0;
}

static DWORD WINAPI move_thread( void *arg )
{
    int i = 0;

    while (!stop)
    {
        HRGN rgn = CreateRectRgn( 0, 0, 300 - (i % 7), 200 - (i % 5) );
        SetWindowRgn( hwnd, rgn, TRUE );
        InterlockedIncrement( &moves );
        i++;
        Sleep( 5 );   /* a faster churn, and moving the window too, drew X errors (BadWindow) from the X11 driver */
    }
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    MARGINS margins = { -1, -1, -1, -1 };
    DWORD backdrop = 2, end, last_progress, wait;
    LONG last_flushes = 0, last_moves = 0;
    WNDCLASSW wc = { 0 };
    BITMAPINFO info = { { sizeof(BITMAPINFOHEADER), 300, -200, 1, 32, BI_RGB } };
    HANDLE threads[2];
    void *bits;
    HBITMAP bitmap;
    MSG msg;
    int seconds = argc > 1 ? _wtoi( argv[1] ) : 15;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW( NULL );
    wc.lpszClassName = L"DwmBackdropLockStress";
    RegisterClassW( &wc );
    hwnd = CreateWindowExW( WS_EX_LAYERED, wc.lpszClassName, L"stress", WS_POPUP, 100, 100, 300, 200, NULL, NULL,
                            wc.hInstance, NULL );
    DwmExtendFrameIntoClientArea( hwnd, &margins );
    DwmSetWindowAttribute( hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop) );
    memdc = CreateCompatibleDC( NULL );
    bitmap = CreateDIBSection( memdc, &info, DIB_RGB_COLORS, &bits, NULL, 0 );
    SelectObject( memdc, bitmap );
    memset( bits, 0, 300 * 200 * 4 );   /* black: the backdrop colours it where it applies */
    ShowWindow( hwnd, SW_SHOWNA );

    threads[0] = CreateThread( NULL, 0, flush_thread, NULL, 0, NULL );
    threads[1] = CreateThread( NULL, 0, move_thread, NULL, 0, NULL );
    end = GetTickCount() + seconds * 1000;
    last_progress = GetTickCount();
    while (GetTickCount() < end)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        if (flushes != last_flushes || moves != last_moves)
        {
            last_flushes = flushes;
            last_moves = moves;
            last_progress = GetTickCount();
        }
        else if (GetTickCount() - last_progress > 5000)
        {
            printf( "DEADLOCK: no progress for 5 s (flushes %ld, moves %ld)\n", flushes, moves );
            fflush( stdout );
            ExitProcess( 1 );
        }
        Sleep( 2 );
    }
    stop = 1;
    /* the threads send messages to this one (SetWindowPos, SetWindowRgn): keep pumping while they finish */
    for (end = GetTickCount() + 5000; GetTickCount() < end;)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        wait = WaitForMultipleObjects( 2, threads, TRUE, 5 );
        if (wait != WAIT_TIMEOUT) break;
    }
    if (wait == WAIT_TIMEOUT)
    {
        printf( "DEADLOCK: the threads did not finish (flushes %ld, moves %ld)\n", flushes, moves );
        fflush( stdout );
        ExitProcess( 1 );
    }
    printf( "PASS: %ld flushes and %ld moves in %d s, no stall\n", flushes, moves, seconds );
    return 0;
}
