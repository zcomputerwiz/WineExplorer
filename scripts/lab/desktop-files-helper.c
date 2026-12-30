/*
 * What desktop-files-cases.sh asks about windows and the clipboard:
 * place TITLE X Y W H | title TEXT | close TITLE | list | clip | fg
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
#include <shellapi.h>
#include <stdio.h>
#include <wchar.h>

static WCHAR **args;
static int found;

static BOOL CALLBACK each( HWND hwnd, LPARAM mode )
{
    WCHAR text[300], cls[80];
    RECT r;

    if (!IsWindowVisible( hwnd )) return TRUE;
    GetWindowTextW( hwnd, text, 300 );
    GetClassNameW( hwnd, cls, 80 );
    GetWindowRect( hwnd, &r );
    if (mode == 'l') printf( "%ls '%ls' %ld,%ld-%ld,%ld\n", cls, text, r.left, r.top, r.right, r.bottom );
    else if (wcsstr( text, args[2] ))
    {
        found++;
        if (mode == 'p')
        {
            SetWindowPos( hwnd, HWND_TOP, _wtoi( args[3] ), _wtoi( args[4] ), _wtoi( args[5] ), _wtoi( args[6] ), 0 );
            SetForegroundWindow( hwnd );
        }
        if (mode == 'c') PostMessageW( hwnd, WM_CLOSE, 0, 0 );
        if (mode == 't')
        {
            HWND child = NULL;
            printf( "'%ls'", text );
            while ((child = FindWindowExW( hwnd, child, L"Static", NULL )))
                if (GetWindowTextW( child, text, 300 )) printf( " [%ls]", text );
            printf( "\n" );
        }
    }
    return TRUE;
}

int wmain( int argc, WCHAR **argv )
{
    args = argv;
    if (!wcscmp( argv[1], L"clip" ))
    {
        HDROP drop;
        WCHAR path[MAX_PATH];
        UINT i;

        if (OpenClipboard( NULL ) && (drop = GetClipboardData( CF_HDROP )))
            for (i = 0; i < DragQueryFileW( drop, ~0u, NULL, 0 ); i++) if (DragQueryFileW( drop, i, path, MAX_PATH )) printf( "%ls\n", path );
        CloseClipboard();
        return 0;
    }
    if (!wcscmp( argv[1], L"fg" ))
    {
        GUITHREADINFO info = { sizeof(info) };
        HWND fg = GetForegroundWindow();
        WCHAR a[200] = L"", b[80] = L"", c[80] = L"";

        GetWindowTextW( fg, a, 200 );
        GetClassNameW( fg, b, 80 );
        GetGUIThreadInfo( GetWindowThreadProcessId( fg, NULL ), &info );
        GetClassNameW( info.hwndFocus, c, 80 );
        printf( "foreground %p %ls '%ls', its focus %p %ls, active %p\n", fg, b, a, info.hwndFocus, c, info.hwndActive );
        return 0;
    }
    EnumWindows( each, argv[1][0] );
    return !found;
}
