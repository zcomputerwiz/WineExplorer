/*
 * mouse-leave-probe.c: how long WM_MOUSELEAVE takes (BGFX-80). Two windows beside each other: "track" (100,100 to 300,300) asks for
 * WM_MOUSELEAVE at each move of the mouse as a button does that lights up, "other" (400,100 to 600,300) belongs to another process.
 * Prints the time of day in seconds when a move and when the leave message comes; the pointer is moved from outside (wex-vpointer.c
 * prints the same clock). Ends after 20 seconds.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
#include <windows.h>
#include <stdio.h>

static double clock_now(void)
{
    ULARGE_INTEGER t;
    FILETIME ft;

    GetSystemTimePreciseAsFileTime( &ft );
    t.LowPart = ft.dwLowDateTime;
    t.HighPart = ft.dwHighDateTime;
    return (t.QuadPart - 116444736000000000ull) / 1e7;
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };

    if (GetWindowLongPtrW( hwnd, GWLP_USERDATA )) return DefWindowProcW( hwnd, msg, wp, lp );
    if (msg == WM_MOUSEMOVE) { printf( "%.3f move\n", clock_now() ); TrackMouseEvent( &track ); }
    if (msg == WM_MOUSELEAVE) printf( "%.3f leave\n", clock_now() );
    fflush( stdout );
    return DefWindowProcW( hwnd, msg, wp, lp );
}

int main( int argc, char **argv )
{
    WNDCLASSW wc = { 0, proc, 0, 0, GetModuleHandleW( NULL ), 0, LoadCursorW( 0, (WCHAR *)IDC_ARROW ), (HBRUSH)(COLOR_BTNFACE + 1), NULL, L"mouse leave" };
    DWORD end = GetTickCount() + 20000;
    char cmd[MAX_PATH + 16], name[MAX_PATH];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HWND hwnd;
    MSG msg;

    RegisterClassW( &wc );
    hwnd = CreateWindowExW( WS_EX_TOPMOST, wc.lpszClassName, argc > 1 ? L"other" : L"track", WS_POPUP, argc > 1 ? 400 : 100, 100, 200, 200, 0, 0, wc.hInstance, NULL );
    SetWindowLongPtrW( hwnd, GWLP_USERDATA, argc > 1 );
    ShowWindow( hwnd, SW_SHOWNOACTIVATE );
    GetModuleFileNameA( NULL, name, sizeof(name) );
    sprintf( cmd, "\"%s\" other", name );
    if (argc == 1 && CreateProcessA( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) { Sleep( 1500 ); printf( "ready\n" ); fflush( stdout ); }
    while ((LONG)(end - GetTickCount()) > 0)
    {
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 100, QS_ALLINPUT );
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    }
    return 0;
}
