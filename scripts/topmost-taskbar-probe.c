/*
 * topmost-taskbar-probe: topmost windows and the taskbar are one stack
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

/* topmost-taskbar-probe.exe: with the shell running, puts windows over the taskbar and reads the screen: of the taskbar and the
 * topmost windows the one raised last is in front (BINT-66). Prints PASS or FAIL lines.
 * Build: x86_64-w64-mingw32-gcc -municode -o topmost-taskbar-probe.exe topmost-taskbar-probe.c -lgdi32 -luser32 */

#include <windows.h>
#include <stdio.h>

#define TASKBAR 0xffffffee   /* none of the test's own colours */

static int bad;
static RECT bar;

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 10 );
    }
}

static HWND make( const WCHAR *name, COLORREF color, int dx, DWORD ex_style )
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = DefWindowProcW;
    wc.hbrBackground = CreateSolidBrush( color );
    wc.hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW );
    wc.lpszClassName = name;
    RegisterClassW( &wc );
    return CreateWindowExW( ex_style | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, name, name, WS_POPUP | WS_VISIBLE,
                            (bar.left + bar.right) / 2 + dx, bar.top - 60, 200, 60 + bar.bottom - bar.top - 4, NULL, NULL, NULL, NULL );
}

static void place( HWND hwnd, HWND after )
{
    SetWindowPos( hwnd, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
}

/* the colour at DX from the middle of the taskbar */
static void see( const char *what, int dx, COLORREF expect )
{
    HDC hdc = GetDC( NULL );
    COLORREF got;
    BOOL ok;

    pump( 1000 );
    got = GetPixel( hdc, (bar.left + bar.right) / 2 + dx, (bar.top + bar.bottom) / 2 );
    ReleaseDC( NULL, hdc );
    ok = expect == TASKBAR ? got != RGB(255,0,255) && got != RGB(0,255,0) && got != CLR_INVALID : got == expect;
    if (!ok) bad = 1;
    printf( "%s %s (%06lx)\n", ok ? "PASS" : "FAIL", what, got );
    fflush( stdout );
}

int wmain( void )
{
    const COLORREF magenta = RGB(255,0,255), green = RGB(0,255,0), taskbar = TASKBAR;
    HWND tray = FindWindowW( L"Shell_TrayWnd", NULL ), first, second, normal;

    if (!tray || !GetWindowRect( tray, &bar )) { printf( "FAIL no taskbar\n" ); return 1; }
    normal = make( L"ProbeNormal", green, 250, 0 );
    see( "a normal window is behind the taskbar", 300, taskbar );
    first = make( L"ProbeFirst", magenta, 0, WS_EX_TOPMOST );
    see( "a new topmost window is in front of it", 50, magenta );
    second = make( L"ProbeSecond", green, 100, WS_EX_TOPMOST );
    see( "a second one in front of the first", 150, green );
    see( "which stays in front of the taskbar", 50, magenta );
    place( tray, HWND_TOPMOST );
    see( "the taskbar raised is in front of the first", 50, taskbar );
    see( "and of the second", 150, taskbar );
    place( first, HWND_TOPMOST );
    see( "the first raised is in front of the taskbar", 50, magenta );
    see( "and the second behind it", 250, taskbar );
    place( first, second );
    see( "the first put behind the second is behind the taskbar", 50, taskbar );
    place( second, HWND_TOPMOST );
    place( first, HWND_TOPMOST );
    place( first, HWND_NOTOPMOST );
    see( "no longer topmost, it is behind the taskbar", 50, taskbar );
    see( "and the second still in front", 250, green );
    place( normal, HWND_TOP );
    DestroyWindow( second );
    see( "a normal window raised stays behind it", 300, taskbar );
    see( "and the taskbar is there when the topmost window is gone", 250, taskbar );
    DestroyWindow( normal );
    DestroyWindow( first );
    return bad;
}
