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
static BOOL minimize_when_restored;

static void signal_file( const char *what, int n )
{
    char name[32];
    sprintf( name, "%s.%d", what, n );
    CloseHandle( CreateFileA( name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL ) );
}

/* the compositor answers nothing from here to signal_file( "cont", n ): its answers would replace what the driver posted */
static void stop_compositor( int n )
{
    char name[32];
    int i;
    signal_file( "stop", n );
    sprintf( name, "stopped.%d", n );
    for (i = 0; i < 200 && GetFileAttributesA( name ) == INVALID_FILE_ATTRIBUTES; i++) Sleep( 10 );
    if (i == 200) printf( "the compositor was not stopped\n" );
}

static LRESULT WINAPI proc( HWND w, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_SYSCOMMAND && ((wp & 0xfff0) == SC_RESTORE || (wp & 0xfff0) == SC_MAXIMIZE)) commands++;
    if (msg == WM_SIZE && wp == SIZE_MAXIMIZED && minimize_when_restored)
    {
        minimize_when_restored = FALSE;
        stop_compositor( 0 );
        ShowWindow( w, SW_MINIMIZE );
        return 0;
    }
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
#ifdef HALF_TEST
    /* a window rule maximizes the window in one direction when it is mapped; the program is not told */
    {
        hwnd = CreateWindowW( L"fsctl", L"fsctl", WS_OVERLAPPEDWINDOW, 100, 80, 500, 400, 0, 0, wc.hInstance, 0 );
        ShowWindow( hwnd, SW_SHOW ); pump( 800 ); show( "one direction" );
        style = GetWindowLongW( hwnd, GWL_STYLE ); GetWindowRect( hwnd, &r );
        cover( style ); pump( 800 ); show( "  full screen" );
        uncover( style, &r ); pump( 800 ); show( "  left" );
        MoveWindow( hwnd, 60, 50, 420, 330, TRUE ); pump( 800 ); show( "  asks for another place" );
        return 0;
    }
#endif
#ifdef RESTORE_TEST
    /* With the files min.N the program lets foreign-activate.c go on (title "fsctl"). A script in the session stops the
     * compositor when stop.N appears, answers with stopped.N, and continues it when cont.N appears. */
    /* minimized, and activated by the taskbar's side after that */
    {
        for (i = 0; i < 4; i++)
        {
            static const char *names[] = { "normal", "maximized", "full screen", "maximized, minimizes itself at once" };
            hwnd = CreateWindowW( L"fsctl", L"fsctl", WS_OVERLAPPEDWINDOW, 100, 80, 500, 400, 0, 0, wc.hInstance, 0 );
            ShowWindow( hwnd, i & 1 ? SW_MAXIMIZE : SW_SHOW ); SetForegroundWindow( hwnd ); pump( 300 );
            if (i == 2) { cover( GetWindowLongW( hwnd, GWL_STYLE ) ); pump( 300 ); }
            show( names[i] );
            ShowWindow( hwnd, SW_MINIMIZE ); pump( 1000 ); show( "  minimized" );
            minimize_when_restored = i == 3;
            /* now the taskbar's side may go on: it waits for this file */
            signal_file( "min", i );
            pump( 3000 );
            if (i == 3) { show( "  activated, compositor stopped" ); signal_file( "cont", 0 ); pump( 1500 ); }
            show( "  activated by the taskbar" );
            DestroyWindow( hwnd ); pump( 200 );
        }
        hwnd = CreateWindowW( L"fsctl", L"fsctl", WS_OVERLAPPEDWINDOW, 100, 80, 500, 400, 0, 0, wc.hInstance, 0 );
        ShowWindow( hwnd, SW_MAXIMIZE ); pump( 500 ); ShowWindow( hwnd, SW_MINIMIZE ); pump( 500 ); show( "maximized, minimized" );
        stop_compositor( 1 );
        ShowWindow( hwnd, SW_RESTORE ); ShowWindow( hwnd, SW_RESTORE ); pump( 500 ); show( "  restored twice, stopped" );
        signal_file( "cont", 1 ); pump( 1500 ); show( "  restored twice" );
        return 0;
    }
#endif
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
        ShowWindow( hwnd, SW_MINIMIZE ); pump( wait );
        ShowWindow( hwnd, SW_RESTORE ); ShowWindow( hwnd, SW_RESTORE ); pump( wait ); show( "maximized, restored twice" );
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
