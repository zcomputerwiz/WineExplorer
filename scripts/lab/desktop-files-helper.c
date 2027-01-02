/*
 * What desktop-files-cases.sh asks about windows and the clipboard:
 * place TITLE X Y W H | title TEXT | close TITLE | list | clip | fg | wall FLAGS RRGGBB X Y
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

/* sets a picture of one colour with these SPIF_ flags, says what is on the screen then, and takes the picture away */
static int wall( UINT flags, COLORREF rgb, int x, int y )
{
    BYTE data[sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + 8 * 8 * 4] = { 0 };
    BITMAPFILEHEADER *file = (BITMAPFILEHEADER *)data;
    BITMAPINFOHEADER *info = (BITMAPINFOHEADER *)(file + 1);
    WCHAR path[MAX_PATH], before[MAX_PATH] = L"";
    COLORREF seen = CLR_INVALID;
    DWORD i, written;
    HANDLE out;
    HDC hdc;

    SystemParametersInfoW( SPI_GETDESKWALLPAPER, MAX_PATH, before, 0 );
    file->bfType = 0x4d42; file->bfSize = sizeof(data); file->bfOffBits = sizeof(*file) + sizeof(*info);
    info->biSize = sizeof(*info); info->biWidth = info->biHeight = 8; info->biPlanes = 1; info->biBitCount = 32;
    for (i = 0; i < 64; i++) ((DWORD *)(info + 1))[i] = rgb;
    GetTempPathW( MAX_PATH, path ); wsprintfW( path + wcslen( path ), L"wall%u.bmp", flags );
    out = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0 );
    WriteFile( out, data, sizeof(data), &written, NULL ); CloseHandle( out );
    SystemParametersInfoW( SPI_SETDESKWALLPAPER, 0, path, flags );
    for (i = 0; i < 20 && seen != rgb; i++)
    {
        Sleep( 100 );
        hdc = GetDC( 0 ); seen = GetPixel( hdc, x, y ); ReleaseDC( 0, hdc );
        seen = RGB( GetBValue(seen), GetGValue(seen), GetRValue(seen) );
    }
    SystemParametersInfoW( SPI_SETDESKWALLPAPER, 0, before, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE );
    DeleteFileW( path );
    printf( "%s %06lx\n", seen == rgb ? "shown" : "not shown:", seen );
    return seen != rgb;
}

int wmain( int argc, WCHAR **argv )
{
    args = argv;
    if (!wcscmp( argv[1], L"wall" )) return wall( _wtoi( argv[2] ), wcstoul( argv[3], NULL, 16 ), _wtoi( argv[4] ), _wtoi( argv[5] ) );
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
