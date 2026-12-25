/*
 * mouse-resize-probe: a window that says where it is, for tests that drag its edges with the mouse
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

/* mouse-resize-probe SECONDS [limit]: a window of 400x300 at 400,250 with a blue client area. Prints a line
 * "window L T R B client L T R B" whenever its place or size has changed, and "enter" and "exit" for WM_ENTERSIZEMOVE and
 * WM_EXITSIZEMOVE, "active 1" and "active 0" for WM_ACTIVATE, "key" for WM_CHAR. limit: WM_GETMINMAXINFO allows 300x200 to 500x400.
 * Build: x86_64-w64-mingw32-gcc -municode -o mouse-resize-probe.exe mouse-resize-probe.c -lgdi32 -luser32 */

#include <windows.h>
#include <stdio.h>
#include <wchar.h>

static BOOL limit;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    switch (msg)
    {
    case WM_GETMINMAXINFO:
        if (limit)
        {
            MINMAXINFO *info = (MINMAXINFO *)lparam;
            info->ptMinTrackSize.x = 300;
            info->ptMinTrackSize.y = 200;
            info->ptMaxTrackSize.x = 500;
            info->ptMaxTrackSize.y = 400;
        }
        return 0;
    case WM_ENTERSIZEMOVE: printf( "enter\n" ); break;
    case WM_EXITSIZEMOVE: printf( "exit\n" ); break;
    case WM_ACTIVATE: printf( "active %d\n", LOWORD(wparam) != WA_INACTIVE ); break;
    case WM_CHAR: printf( "key\n" ); break;
    }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = { .style = CS_HREDRAW | CS_VREDRAW, .lpfnWndProc = proc, .lpszClassName = L"mouse-resize-probe" };
    RECT last = {0}, last_client = {0};
    DWORD end = GetTickCount() + (argc > 1 ? _wtoi( argv[1] ) : 60) * 1000;
    HWND hwnd;
    MSG msg;

    setvbuf( stdout, NULL, _IONBF, 0 );
    limit = argc > 2 && !wcscmp( argv[2], L"limit" );
    wc.hInstance = GetModuleHandleW( NULL );
    wc.hCursor = LoadCursorW( NULL, (const WCHAR *)IDC_ARROW );
    wc.hbrBackground = CreateSolidBrush( RGB( 0, 0, 255 ));
    RegisterClassW( &wc );
    hwnd = CreateWindowW( wc.lpszClassName, L"Resize", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 400, 250, 400, 300, 0, 0, wc.hInstance, 0 );
    SetForegroundWindow( hwnd );
    while ((int)(end - GetTickCount()) > 0 && IsWindow( hwnd ))
    {
        RECT rect, client;

        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
        GetWindowRect( hwnd, &rect );
        GetClientRect( hwnd, &client );
        MapWindowPoints( hwnd, 0, (POINT *)&client, 2 );
        if (!EqualRect( &rect, &last ) || !EqualRect( &client, &last_client ))
        {
            printf( "window %ld %ld %ld %ld client %ld %ld %ld %ld\n", rect.left, rect.top, rect.right, rect.bottom,
                    client.left, client.top, client.right, client.bottom );
            last = rect;
            last_client = client;
        }
        Sleep( 10 );
    }
    return 0;
}
