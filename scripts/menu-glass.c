/*
 * menu-glass: a window with a menu bar and scroll bars over a green one, for the holes in a glass frame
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

/* menu-glass.exe SECONDS [late]: the window is 400x260 at 400,200, the green one reaches 100 px further on each side. With "late"
 * the menu bar and the scroll bars are taken away after the window has been shown, and given back two seconds later.
 * Build: x86_64-w64-mingw32-gcc -municode -o menu-glass.exe menu-glass.c -lgdi32 -luser32 */

#include <windows.h>

static void pump( DWORD end )
{
    MSG msg;

    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 20 );
    }
}

int wmain( int argc, WCHAR **argv )
{
    DWORD end = GetTickCount() + (argc > 1 ? _wtoi( argv[1] ) : 20) * 1000;
    HMENU menu = CreateMenu();
    WNDCLASSW wc = { 0 };
    HWND hwnd;

    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"MenuGlassBack";
    wc.hbrBackground = CreateSolidBrush( RGB(0, 255, 0) );
    RegisterClassW( &wc );
    CreateWindowExW( 0, wc.lpszClassName, L"back", WS_POPUP | WS_VISIBLE, 300, 100, 600, 460, NULL, NULL, NULL, NULL );
    wc.lpszClassName = L"MenuGlass";
    wc.hbrBackground = GetStockObject( WHITE_BRUSH );
    RegisterClassW( &wc );
    AppendMenuW( menu, MF_STRING, 1, L"HHHHHH" );
    AppendMenuW( menu, MF_STRING, 2, L"Edit" );
    hwnd = CreateWindowExW( 0, wc.lpszClassName, L"Menu glass", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_HSCROLL | WS_VSCROLL,
                            400, 200, 400, 260, NULL, menu, NULL, NULL );
    SetScrollRange( hwnd, SB_VERT, 0, 100, TRUE );
    SetScrollRange( hwnd, SB_HORZ, 0, 100, TRUE );
    if (argc > 2)
    {
        pump( GetTickCount() + 2000 );
        SetMenu( hwnd, NULL );
        ShowScrollBar( hwnd, SB_BOTH, FALSE );
        pump( GetTickCount() + 2000 );
        SetMenu( hwnd, menu );
        ShowScrollBar( hwnd, SB_BOTH, TRUE );
    }
    pump( end );
    return 0;
}
