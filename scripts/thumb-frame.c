/*
 * thumb-frame: a live thumbnail of a window with a frame, in a window with a frame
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

/* thumb-frame.exe LOG MODE SECONDS: a window with a caption and a magenta client, and a teal window with a caption that shows
 * its live thumbnail in 20,20-220,140 of the client. MODE: live, half (opacity 128) or minimized (the source is).
 * LOG gets "client X Y" (the teal client's corner on the screen) when the thumbnail is there.
 * Build: x86_64-w64-mingw32-gcc -municode -o thumb-frame.exe thumb-frame.c -lgdi32 -luser32 -ldwmapi */

#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>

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

static HWND make( const WCHAR *name, COLORREF color, int x, int y, int cx, int cy )
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = DefWindowProcW;
    wc.hbrBackground = CreateSolidBrush( color );
    wc.hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW );
    wc.lpszClassName = name;
    RegisterClassW( &wc );
    return CreateWindowExW( 0, name, name, WS_OVERLAPPEDWINDOW | WS_VISIBLE, x, y, cx, cy, NULL, NULL, NULL, NULL );
}

int wmain( int argc, WCHAR **argv )
{
    DWM_THUMBNAIL_PROPERTIES props = { DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY };
    HTHUMBNAIL thumb = NULL;
    HWND source, dest;
    POINT pt = { 0, 0 };
    HRESULT hr;
    FILE *log;

    if (argc < 4 || !(log = _wfopen( argv[1], L"w" ))) return 2;
    source = make( L"ThumbSource", RGB(255, 0, 255), 40, 40, 300, 180 );
    pump( 1500 );
    dest = make( L"ThumbDest", RGB(0, 160, 160), 400, 250, 400, 260 );
    pump( 500 );
    SetRect( &props.rcDestination, 20, 20, 220, 140 );
    props.opacity = wcscmp( argv[2], L"half" ) ? 255 : 128;
    props.fVisible = TRUE;
    hr = DwmRegisterThumbnail( dest, source, &thumb );
    if (SUCCEEDED(hr)) hr = DwmUpdateThumbnailProperties( thumb, &props );
    if (!wcscmp( argv[2], L"minimized" ))
    {
        pump( 1500 );
        ShowWindow( source, SW_MINIMIZE );
        SetForegroundWindow( dest );
    }
    pump( 2500 );
    ClientToScreen( dest, &pt );
    if (FAILED(hr)) fprintf( log, "failed %08lx\n", hr );
    else fprintf( log, "client %ld %ld\n", pt.x, pt.y );
    fclose( log );
    pump( _wtoi( argv[3] ) * 1000 );
    return 0;
}
