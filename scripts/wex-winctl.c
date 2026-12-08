/*
 * wex-winctl: show, move and report a top-level window by its title, for headless placement tests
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

/* wex-winctl monitors                 one line per monitor: left top right bottom (virtual-screen pixels)
 * wex-winctl TITLE state              window and client rectangles, and min/max/normal; exit 1 if there is none
 * wex-winctl TITLE max | restore      ShowWindow(SW_MAXIMIZE / SW_RESTORE)
 * wex-winctl TITLE smax | srestore    PostMessage(WM_SYSCOMMAND, SC_MAXIMIZE / SC_RESTORE): what the caption buttons send
 * wex-winctl TITLE move X Y           SetWindowPos to X,Y (window rectangle, size kept)
 * wex-winctl TITLE grow DX DY         SetWindowPos larger by DX,DY at the same top left
 * wex-winctl TITLE place X Y DX DY    SetWindowPos to X,Y and larger by DX,DY at once
 * Build: x86_64-w64-mingw32-gcc -municode -O2 -o wex-winctl.exe scripts/wex-winctl.c -luser32 */

#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdio.h>

static BOOL CALLBACK monitor_proc( HMONITOR mon, HDC hdc, RECT *rect, LPARAM lp )
{
    printf( "%ld %ld %ld %ld\n", rect->left, rect->top, rect->right, rect->bottom );
    return TRUE;
}

int wmain( int argc, WCHAR **argv )
{
    RECT win, client;
    POINT origin = {0, 0};
    HWND hwnd;

    /* physical pixels, as the screenshots are */
    SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    if (argc >= 2 && !wcscmp( argv[1], L"monitors" ))
    {
        EnumDisplayMonitors( NULL, NULL, monitor_proc, 0 );
        return 0;
    }
    if (argc >= 2 && !wcscmp( argv[1], L"tray" ))
    {
        /* how long the taskbar's thread takes to answer (KNOWN_BUGS B209 F1: it must not wait for a hung program) */
        HWND tray = FindWindowW( L"Shell_TrayWnd", NULL );
        DWORD start = GetTickCount();
        DWORD_PTR result;
        BOOL ok;
        if (!tray) { printf( "tray none\n" ); return 1; }
        ok = !!SendMessageTimeoutW( tray, WM_NULL, 0, 0, SMTO_NORMAL, 5000, &result );
        printf( "tray %s %lu ms\n", ok ? "answered" : "timeout", GetTickCount() - start );
        return ok ? 0 : 1;
    }
    if (argc < 3)
    {
        fprintf( stderr, "usage: wex-winctl monitors | TITLE state | TITLE max | TITLE restore | TITLE min | TITLE move X Y"
                 " | TITLE grow DX DY | TITLE place X Y DX DY\n" );
        return 2;
    }
    if (!(hwnd = FindWindowW( NULL, argv[1] ))) { printf( "none\n" ); return 1; }

    if (!wcscmp( argv[2], L"max" )) ShowWindow( hwnd, SW_MAXIMIZE );
    else if (!wcscmp( argv[2], L"restore" )) ShowWindow( hwnd, SW_RESTORE );
    else if (!wcscmp( argv[2], L"min" )) ShowWindow( hwnd, SW_MINIMIZE );
    else if (!wcscmp( argv[2], L"smax" )) PostMessageW( hwnd, WM_SYSCOMMAND, SC_MAXIMIZE, 0 );
    else if (!wcscmp( argv[2], L"srestore" )) PostMessageW( hwnd, WM_SYSCOMMAND, SC_RESTORE, 0 );
    else if (!wcscmp( argv[2], L"move" ) && argc >= 5)
        SetWindowPos( hwnd, NULL, _wtoi( argv[3] ), _wtoi( argv[4] ), 0, 0,
                      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
    else if (!wcscmp( argv[2], L"grow" ) && argc >= 5)
    {
        /* a program's own resize by DX, DY pixels at the same top left (RESNAP: the intent and the untagged answer) */
        GetWindowRect( hwnd, &win );
        SetWindowPos( hwnd, NULL, 0, 0, win.right - win.left + _wtoi( argv[3] ), win.bottom - win.top + _wtoi( argv[4] ),
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE );
    }
    else if (!wcscmp( argv[2], L"place" ) && argc >= 7)
    {
        /* a move to X,Y and a resize by DX, DY in one SetWindowPos (RESNAP review G1: a stale size at the new place) */
        GetWindowRect( hwnd, &win );
        SetWindowPos( hwnd, NULL, _wtoi( argv[3] ), _wtoi( argv[4] ), win.right - win.left + _wtoi( argv[5] ),
                      win.bottom - win.top + _wtoi( argv[6] ), SWP_NOZORDER | SWP_NOACTIVATE );
    }
    else if (wcscmp( argv[2], L"state" )) { fprintf( stderr, "unknown command\n" ); return 2; }

    GetWindowRect( hwnd, &win );
    GetClientRect( hwnd, &client );
    ClientToScreen( hwnd, &origin );
    printf( "window %ld %ld %ld %ld client %ld %ld %ld %ld %s\n", win.left, win.top, win.right, win.bottom,
            origin.x, origin.y, origin.x + client.right, origin.y + client.bottom,
            IsIconic( hwnd ) ? "min" : IsZoomed( hwnd ) ? "max" : "normal" );
    return 0;
}
