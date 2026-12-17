/*
 * What a program does to go full screen and back (its frame off, over the monitor), in plain Win32, to tell the display
 * drivers' and window managers' faults from those of twinapi.appcore's full screen mode. Prints the window after each step;
 * SYSCOMMAND: the driver restored or maximized the window on its own.
 *
 * Build: x86_64-w64-mingw32-gcc -O1 -o fullscreen-control.exe fullscreen-control.c -lgdi32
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#include <windows.h>
#include <stdio.h>

static HWND hwnd;
static int commands;   /* SC_RESTORE and SC_MAXIMIZE that the driver sent since the last line */

static LRESULT WINAPI proc( HWND w, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_SYSCOMMAND && ((wp & 0xfff0) == SC_RESTORE || (wp & 0xfff0) == SC_MAXIMIZE)) commands++;
    return DefWindowProcW( w, msg, wp, lp );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 5 );
    }
}

static void show( const char *what )
{
    RECT r;
    GetWindowRect( hwnd, &r );
    printf( "%-34s %ld,%ld-%ld,%ld style %08lx%s%s%s\n", what, r.left, r.top, r.right, r.bottom,
            GetWindowLongW( hwnd, GWL_STYLE ), IsIconic( hwnd ) ? " iconic" : "", IsZoomed( hwnd ) ? " zoomed" : "", commands ? " SYSCOMMAND" : "" );
    commands = 0;
    fflush( stdout );
}

static void cover( DWORD style )
{
    SetWindowLongW( hwnd, GWL_STYLE, style & ~(WS_CAPTION | WS_THICKFRAME) );
    SetWindowPos( hwnd, 0, 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ),
                  SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED );
}

static void uncover( DWORD style, RECT *r )
{
    SetWindowLongW( hwnd, GWL_STYLE, GetWindowLongW( hwnd, GWL_STYLE ) | (style & (WS_CAPTION | WS_THICKFRAME)) );
    if (IsIconic( hwnd ))
        SetWindowPos( hwnd, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED );
    else
        SetWindowPos( hwnd, 0, r->left, r->top, r->right - r->left, r->bottom - r->top,
                      SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED );
}

int main(void)
{
    WNDCLASSW wc = { 0, proc, 0, 0, GetModuleHandleW( 0 ), 0, 0, (HBRUSH)(COLOR_WINDOW + 1), 0, L"fsctl" };
    DWORD style;
    RECT r;
    int i, wait;

    RegisterClassW( &wc );
    for (i = 0; i < 2; i++)
    {
        wait = i ? 1500 : 250;
        printf( "== %d ms after each step\n", wait );
        hwnd = CreateWindowW( L"fsctl", L"fsctl", WS_OVERLAPPEDWINDOW, 100, 80, 500, 400, 0, 0, wc.hInstance, 0 );
        ShowWindow( hwnd, SW_SHOW ); pump( wait ); show( "normal" );
        ShowWindow( hwnd, SW_MAXIMIZE ); pump( wait ); show( "first: maximized" );
        style = GetWindowLongW( hwnd, GWL_STYLE ); GetWindowRect( hwnd, &r );
        cover( style ); pump( wait ); show( "first: full" );
        uncover( style, &r ); pump( wait ); show( "first: left" );
        MoveWindow( hwnd, 60, 50, 420, 330, TRUE ); pump( wait ); show( "first: moved" );
        ShowWindow( hwnd, SW_RESTORE ); pump( wait ); MoveWindow( hwnd, 100, 80, 500, 400, TRUE ); pump( wait ); show( "normal again" );
        style = GetWindowLongW( hwnd, GWL_STYLE ); GetWindowRect( hwnd, &r );
        cover( style ); pump( wait ); show( "normal: full" );
        ShowWindow( hwnd, SW_MINIMIZE ); pump( wait ); show( "normal: full, minimized" );
        ShowWindow( hwnd, SW_RESTORE ); pump( wait ); show( "normal: full, restored" );
        uncover( style, &r ); pump( wait ); show( "normal: left" );

        ShowWindow( hwnd, SW_MAXIMIZE ); pump( wait ); show( "maximized" );
        ShowWindow( hwnd, SW_MINIMIZE ); pump( wait ); show( "maximized, minimized" );
        ShowWindow( hwnd, SW_RESTORE ); pump( wait ); show( "maximized, restored" );
        ShowWindow( hwnd, SW_MAXIMIZE ); pump( wait ); show( "maximized again" );
        style = GetWindowLongW( hwnd, GWL_STYLE ); GetWindowRect( hwnd, &r );
        cover( style ); pump( wait ); show( "maximized: full" );
        uncover( style, &r ); pump( wait ); show( "maximized: left" );

        ShowWindow( hwnd, SW_MAXIMIZE ); pump( wait ); show( "maximized again" );
        style = GetWindowLongW( hwnd, GWL_STYLE ); GetWindowRect( hwnd, &r );
        cover( style ); pump( wait );
        ShowWindow( hwnd, SW_MINIMIZE ); pump( wait ); show( "maximized: full, minimized" );
        uncover( style, &r ); pump( wait );
        ShowWindow( hwnd, SW_RESTORE ); pump( wait ); show( "maximized: left while minimized" );

        ShowWindow( hwnd, SW_MAXIMIZE ); pump( wait );
        style = GetWindowLongW( hwnd, GWL_STYLE );
        cover( style ); pump( wait );
        SetWindowLongW( hwnd, GWL_STYLE, GetWindowLongW( hwnd, GWL_STYLE ) & ~WS_MAXIMIZE ); pump( wait );
        SetRect( &r, 100, 80, 600, 480 );
        uncover( style, &r ); pump( wait ); show( "maximized: left as normal" );
        DestroyWindow( hwnd ); pump( 200 );
    }
    return 0;
}
