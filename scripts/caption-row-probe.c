/*
 * caption-row-probe.c: is the title bar of a maximized window the same from the left to the right (BINT-132)?
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * caption-row-probe.exe OUT.txt [PICTURE.bmp [TOOL.bmp]]. A window without text, icon and buttons, active and inactive, as a normal and
 * as a tool window. For each row of its title bar: how many places have another colour than the place left of them, inside
 * the monitor. A picture with corners that is stretched over the whole width has some; a plain one has none. TOOL.bmp: a restored tool window with a title, for looking at.
 */
#include <windows.h>
#include <stdio.h>

static FILE *out;

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 10 );
    }
}

static void save( const WCHAR *name, const BITMAPINFO *info, const void *bits, DWORD size )
{
    BITMAPFILEHEADER head = { 0x4d42, sizeof(head) + sizeof(BITMAPINFOHEADER) + size, 0, 0, sizeof(head) + sizeof(BITMAPINFOHEADER) };
    HANDLE file = CreateFileW( name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, 0 );
    DWORD written;

    WriteFile( file, &head, sizeof(head), &written, NULL );
    WriteFile( file, &info->bmiHeader, sizeof(BITMAPINFOHEADER), &written, NULL );
    WriteFile( file, bits, size, &written, NULL );
    CloseHandle( file );
}

static int measure( const char *what, DWORD ex_style, BOOL active, const WCHAR *picture )
{
    HWND hwnd = CreateWindowExW( ex_style, L"caption row probe", L"", WS_CAPTION | WS_THICKFRAME, 50, 50, 300, 200, 0, 0, 0, NULL );
    HWND other = CreateWindowExW( WS_EX_TOPMOST, L"caption row probe", L"", WS_POPUP, 100, 300, 40, 40, 0, 0, 0, NULL );
    BITMAPINFO info = { { sizeof(BITMAPINFOHEADER) } };
    MONITORINFO mon = { sizeof(mon) };
    int x, y, left, top, width, height, places = 0, rows = 0;
    HDC hdc, mem;
    HBITMAP bitmap;
    DWORD *bits;
    RECT rect, client;
    HRGN region = CreateRectRgn( 0, 0, 0, 0 );
    int type;

    ShowWindow( hwnd, SW_SHOWMAXIMIZED );
    SetForegroundWindow( hwnd );
    if (!active)
    {
        ShowWindow( other, SW_SHOW );
        SetForegroundWindow( other );
    }
    pump( 700 );
    GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTOPRIMARY ), &mon );
    GetWindowRect( hwnd, &rect );
    GetClientRect( hwnd, &client );
    MapWindowPoints( hwnd, 0, (POINT *)&client, 2 );
    left = max( 0, mon.rcMonitor.left - rect.left );
    top = max( 0, mon.rcMonitor.top - rect.top );
    width = min( rect.right, mon.rcMonitor.right ) - rect.left - left;
    height = client.top - rect.top - top;

    fprintf( out, "%s: window (%ld,%ld)-(%ld,%ld), client (%ld,%ld)-(%ld,%ld), style %lx\n", what, rect.left, rect.top, rect.right,
             rect.bottom, client.left, client.top, client.right, client.bottom, GetWindowLongW( hwnd, GWL_STYLE ) );
    fflush( out );
    if (width <= 0 || height <= 0)
    {
        fprintf( out, "%s: no title bar, FAIL\n", what );
        return 1;
    }
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    hdc = GetWindowDC( hwnd );
    mem = CreateCompatibleDC( hdc );
    bitmap = CreateDIBSection( mem, &info, DIB_RGB_COLORS, (void **)&bits, 0, 0 );
    SelectObject( mem, bitmap );
    BitBlt( mem, 0, 0, width, height, hdc, left, top, SRCCOPY );
    GdiFlush();
    for (y = 0; y < height; y++)
    {
        int before = places;
        for (x = 1; x < width; x++) if ((bits[y * width + x] ^ bits[y * width + x - 1]) & 0xffffff) places++;
        rows += places != before;
    }
    type = GetWindowRgn( hwnd, region );
    fprintf( out, "%s: %s, title bar %dx%d, first colour %06lx last %06lx, region %d, %d changes of colour in %d rows\n", what,
             (GetForegroundWindow() == hwnd) == active ? "as wanted" : "NOT as wanted", width, height, bits[0] & 0xffffff,
             bits[(height - 1) * width] & 0xffffff, type, places, rows );
    fflush( out );
    if (picture) save( picture, &info, bits, width * height * 4 );
    DestroyWindow( other );
    DestroyWindow( hwnd );
    pump( 100 );
    return places;
}

static void picture_of_tool_window( const WCHAR *name )
{
    HWND hwnd = CreateWindowExW( WS_EX_TOOLWINDOW, L"caption row probe", L"A tool window", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                 60, 60, 300, 150, 0, 0, 0, NULL );
    BITMAPINFO info = { { sizeof(BITMAPINFOHEADER), 300, -150, 1, 32 } };
    HDC hdc, mem;
    HBITMAP bitmap;
    void *bits;

    SetForegroundWindow( hwnd );
    pump( 700 );
    hdc = GetWindowDC( hwnd );
    mem = CreateCompatibleDC( hdc );
    bitmap = CreateDIBSection( mem, &info, DIB_RGB_COLORS, &bits, 0, 0 );
    SelectObject( mem, bitmap );
    BitBlt( mem, 0, 0, 300, 150, hdc, 0, 0, SRCCOPY );
    GdiFlush();
    save( name, &info, bits, 300 * 150 * 4 );
    DestroyWindow( hwnd );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW class = { 0, DefWindowProcW, 0, 0, 0, 0, LoadCursorW( 0, (WCHAR *)IDC_ARROW ), (HBRUSH)(COLOR_WINDOW + 1), NULL, L"caption row probe" };
    int bad = 0;

    if (argc < 2 || !(out = _wfopen( argv[1], L"w" ))) return 2;
    SetProcessDPIAware();
    RegisterClassW( &class );
    bad += measure( "active", 0, TRUE, argc > 2 ? argv[2] : NULL );
    bad += measure( "inactive", 0, FALSE, NULL );
    bad += measure( "tool window, active", WS_EX_TOOLWINDOW, TRUE, NULL );
    bad += measure( "tool window, inactive", WS_EX_TOOLWINDOW, FALSE, NULL );
    if (argc > 3) picture_of_tool_window( argv[3] );
    fprintf( out, "%s\n", bad ? "FAIL" : "PASS" );
    fclose( out );
    return bad != 0;
}
