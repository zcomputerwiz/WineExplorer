/*
 * white-flash-probe: is a window white for a moment while its size changes?
 *
 * Copyright 2026 WineExplorer contributors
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

/* white-flash-probe.exe: a dark blue window with round corners (a window region) and one without are made larger and smaller 60 times;
 * the program takes 30 ms to paint, as a real one can. Another thread looks at a pixel of the screen in their middle, which is
 * dark blue all the time. Prints how often it was white, and PASS or FAIL.
 * Build: x86_64-w64-mingw32-gcc -municode -o white-flash-probe.exe white-flash-probe.c -lgdi32 -luser32 */

#include <windows.h>
#include <stdio.h>

static volatile LONG running, seen, white;

static DWORD WINAPI look( void *arg )
{
    HDC hdc = GetDC( NULL );

    while (running)
    {
        COLORREF c = GetPixel( hdc, 300, 260 );
        seen++;
        if (c == RGB(255,255,255)) white++;
    }
    ReleaseDC( NULL, hdc );
    return 0;
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HBRUSH brush = CreateSolidBrush( RGB(0,0,90) );
        HDC hdc;
        RECT rect;

        Sleep( 30 );
        hdc = BeginPaint( hwnd, &ps );
        GetClientRect( hwnd, &rect );
        FillRect( hdc, &rect, brush );
        EndPaint( hwnd, &ps );
        DeleteObject( brush );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 2 );
    } while ((LONG)(end - GetTickCount()) > 0);
}

static int test( const char *what, BOOL round )
{
    HWND hwnd = CreateWindowExW( WS_EX_TOPMOST, L"WhiteFlash", L"WhiteFlash", WS_POPUP, 100, 100, 400, 320, NULL, NULL, NULL, NULL );
    HANDLE thread;
    int i;

    if (round) SetWindowRgn( hwnd, CreateRoundRectRgn( 0, 0, 401, 321, 16, 16 ), FALSE );
    ShowWindow( hwnd, SW_SHOWNA );
    pump( 1000 );
    seen = white = 0;
    running = 1;
    thread = CreateThread( NULL, 0, look, NULL, 0, NULL );
    for (i = 0; i < 60; i++)
    {
        int cx = 400 + i % 4 * 150, cy = 320 + i % 4 * 90;   /* each time a surface of another size */

        if (round) SetWindowRgn( hwnd, CreateRoundRectRgn( 0, 0, cx + 1, cy + 1, 16, 16 ), FALSE );
        SetWindowPos( hwnd, NULL, 0, 0, cx, cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE );
        pump( 20 );
    }
    running = 0;
    WaitForSingleObject( thread, INFINITE );
    DestroyWindow( hwnd );
    printf( "%s %s: %ld of %ld looks were white\n", white ? "FAIL" : "PASS", what, white, seen );
    fflush( stdout );
    return white != 0;
}

int wmain( void )
{
    WNDCLASSW wc = { 0 };
    int bad;

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = proc;
    wc.hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW );
    wc.lpszClassName = L"WhiteFlash";
    RegisterClassW( &wc );
    bad = test( "a window without a region", FALSE );
    bad |= test( "a window with round corners", TRUE );
    return bad;
}
