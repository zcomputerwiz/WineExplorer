/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of the License, or (at your option) any later version.
 *
 * taskbar-icon-probe.c: the taskbar shows the icon that a window has, not that of its program (BGFX-28). The windows have icons of
 * one colour, and the colour is looked for on the screen, in the taskbar.
 * taskbar-icon-probe.exe: an icon of the window, the same one changed, taken away, and an icon of the class.
 * taskbar-icon-probe.exe look RRGGBB: is that colour in the taskbar (for the window of another program)? Waits up to 10 seconds.
 * Build: x86_64-w64-mingw32-gcc -municode -o taskbar-icon-probe.exe taskbar-icon-probe.c -lgdi32 -luser32
 */
#include <windows.h>
#include <stdio.h>

static int failed;

static HICON solid_icon( COLORREF color, int size )
{
    BITMAPINFO info = { { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB } };
    ICONINFO icon = { TRUE };
    DWORD *bits;
    HICON ret;
    int i;

    icon.hbmColor = CreateDIBSection( NULL, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 );
    for (i = 0; i < size * size; i++) bits[i] = 0xff000000 | GetRValue( color ) << 16 | GetGValue( color ) << 8 | GetBValue( color );
    icon.hbmMask = CreateBitmap( size, size, 1, 1, NULL );
    ret = CreateIconIndirect( &icon );
    DeleteObject( icon.hbmColor );
    DeleteObject( icon.hbmMask );
    return ret;
}

/* how many pixels of the taskbar have the colour */
static int count_color( COLORREF color )
{
    RECT r;
    HWND tray = FindWindowW( L"Shell_TrayWnd", NULL );
    HDC screen = GetDC( NULL ), dc = CreateCompatibleDC( screen );
    BITMAPINFO info = { { sizeof(BITMAPINFOHEADER) } };
    DWORD *bits, want = GetRValue( color ) << 16 | GetGValue( color ) << 8 | GetBValue( color );
    HBITMAP bitmap;
    int i, n = 0, w, h;

    GetWindowRect( tray, &r );
    w = r.right - r.left;
    h = r.bottom - r.top;
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    if ((bitmap = CreateDIBSection( NULL, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 )))
    {
        HGDIOBJ old = SelectObject( dc, bitmap );
        BitBlt( dc, 0, 0, w, h, screen, r.left, r.top, SRCCOPY );
        GdiFlush();
        for (i = 0; i < w * h; i++) if ((bits[i] & 0xffffff) == want) n++;
        SelectObject( dc, old );
        DeleteObject( bitmap );
    }
    DeleteDC( dc );
    ReleaseDC( NULL, screen );
    return n;
}

static void wait_color( COLORREF color, BOOL there, const char *what )
{
    DWORD start = GetTickCount();
    int n;
    MSG msg;

    do
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 100 );
        n = count_color( color );
    } while ((n >= 100) != there && GetTickCount() - start < 10000);
    printf( "%s %s (%d pixels, %lu ms)\n", (n >= 100) == there ? "PASS" : "FAIL", what, n, GetTickCount() - start );
    if ((n >= 100) != there) failed = 1;
}

int wmain( int argc, WCHAR **argv )
{
    const COLORREF red = RGB( 254, 1, 2 ), green = RGB( 1, 253, 3 ), yellow = RGB( 252, 251, 1 );
    WNDCLASSEXW wc = { sizeof(wc), 0, DefWindowProcW };
    HWND hwnd;

    SetProcessDPIAware();
    if (argc == 3 && !wcscmp( argv[1], L"look" ))
    {
        DWORD c = wcstoul( argv[2], NULL, 16 );
        wait_color( RGB( c >> 16 & 255, c >> 8 & 255, c & 255 ), TRUE, "the icon of the other program" );
        return failed;
    }
    wc.hInstance = GetModuleHandleW( NULL );
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"icon probe";
    RegisterClassExW( &wc );
    wc.lpszClassName = L"icon probe, class";
    wc.hIcon = solid_icon( yellow, 32 );
    wc.hIconSm = solid_icon( yellow, 16 );
    RegisterClassExW( &wc );

    hwnd = CreateWindowW( L"icon probe", L"icon probe", WS_OVERLAPPEDWINDOW, 200, 100, 300, 200, NULL, NULL, wc.hInstance, NULL );
    SendMessageW( hwnd, WM_SETICON, ICON_BIG, (LPARAM)solid_icon( red, 32 ) );
    SendMessageW( hwnd, WM_SETICON, ICON_SMALL, (LPARAM)solid_icon( red, 16 ) );
    ShowWindow( hwnd, SW_SHOW );
    wait_color( red, TRUE, "the icon of the window" );
    SendMessageW( hwnd, WM_SETICON, ICON_BIG, (LPARAM)solid_icon( green, 32 ) );
    SendMessageW( hwnd, WM_SETICON, ICON_SMALL, (LPARAM)solid_icon( green, 16 ) );
    wait_color( green, TRUE, "another icon for the same window" );
    wait_color( red, FALSE, "the first one is gone" );
    DestroyWindow( hwnd );
    wait_color( green, FALSE, "the button is gone" );
    hwnd = CreateWindowW( L"icon probe, class", L"icon probe, class", WS_OVERLAPPEDWINDOW, 200, 100, 300, 200, NULL, NULL, wc.hInstance, NULL );
    ShowWindow( hwnd, SW_SHOW );
    wait_color( yellow, TRUE, "the icon of the class" );
    return failed;
}
