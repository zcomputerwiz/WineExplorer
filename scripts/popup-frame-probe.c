/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors
 *
 * popup-frame-probe.c: which windows get a shadow or a border from DWM (BGFX-18). Each kind of window stands on a white window of the
 * probe's own for half a second; the screen is read on a line from 12 pixels left of it to 3 pixels within it, and below its bottom.
 * x86_64-w64-mingw32-gcc -O2 -o popup-frame-probe.exe popup-frame-probe.c -lgdi32 -luser32 -ldwmapi */
#define COBJMACROS
#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 5 );
    }
}

/* mid grey, opaque; the outer 10 pixels transparent, as a menu with a shadow of its own has them */
static void set_layered( HWND hwnd, int cx, int cy )
{
    BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB}};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC hdc = CreateCompatibleDC( 0 );
    POINT src = {0, 0};
    SIZE size = {cx, cy};
    HBITMAP bitmap;
    DWORD *bits;
    int x, y;

    bitmap = CreateDIBSection( hdc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 );
    SelectObject( hdc, bitmap );
    for (y = 0; y < cy; y++)
        for (x = 0; x < cx; x++)
            bits[y * cx + x] = x >= 10 && y >= 10 && x < cx - 10 && y < cy - 10 ? 0xff808080 : 0;
    if (!UpdateLayeredWindow( hwnd, 0, NULL, &size, hdc, &src, 0, &blend, ULW_ALPHA )) printf( "UpdateLayeredWindow %lu\n", GetLastError() );
    DeleteDC( hdc );
    DeleteObject( bitmap );
}

int main( void )
{
    static const struct { const char *name; DWORD style, ex; int margin; BOOL policy; int layered; /* 1 a picture, 2 attributes */ } tests[] =
    {
        {"popup", WS_POPUP},
        {"popup, sheet of glass", WS_POPUP, 0, -1},
        {"popup, margin 1", WS_POPUP, 0, 1},
        {"popup, sheet, policy enabled", WS_POPUP, 0, -1, TRUE},
        {"popup with a sizing border, sheet", WS_POPUP | WS_THICKFRAME, 0, -1},
        {"captioned", WS_POPUP | WS_CAPTION, 0},
        {"layered popup", WS_POPUP, WS_EX_LAYERED, 0, FALSE, TRUE},
        {"layered popup, sheet", WS_POPUP, WS_EX_LAYERED, -1, FALSE, TRUE},
        {"layered popup, margin 1", WS_POPUP, WS_EX_LAYERED, 1, FALSE, TRUE},
        {"layered popup, sheet, policy enabled", WS_POPUP, WS_EX_LAYERED, -1, TRUE, TRUE},
        {"layered captioned, sheet", WS_POPUP | WS_CAPTION, WS_EX_LAYERED, -1, FALSE, TRUE},
        {"layered popup, alpha 255, sheet", WS_POPUP, WS_EX_LAYERED, -1, FALSE, 2},
        {"layered captioned, alpha 255", WS_POPUP | WS_CAPTION, WS_EX_LAYERED, 0, FALSE, 2},
    };
    HWND white, hwnd;
    unsigned int i;
    HDC screen;
    int x;

    SetProcessDPIAware();
    white = CreateWindowExW( WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"static", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT, 200, 200, 400, 300, 0, 0, 0, NULL );
    pump( 300 );
    screen = GetDC( 0 );
    for (i = 0; i < ARRAYSIZE(tests); i++)
    {
        MARGINS margins = {tests[i].margin, tests[i].margin, tests[i].margin, tests[i].margin};
        DWORD policy = DWMNCRP_ENABLED;
        RECT r;

        hwnd = CreateWindowExW( tests[i].ex | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"static", L"", tests[i].style | SS_GRAYRECT,
                                300, 270, 200, 150, 0, 0, 0, NULL );
        if (tests[i].policy) DwmSetWindowAttribute( hwnd, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy) );
        if (tests[i].margin) DwmExtendFrameIntoClientArea( hwnd, &margins );
        if (tests[i].layered == 1) set_layered( hwnd, 200, 150 );
        else if (tests[i].layered) SetLayeredWindowAttributes( hwnd, 0, 255, LWA_ALPHA );
        ShowWindow( hwnd, SW_SHOWNOACTIVATE );
        pump( 500 );
        GetWindowRect( hwnd, &r );
        printf( "%-38s left:", tests[i].name );
        for (x = -12; x < 3; x++) printf( " %02x", GetRValue( GetPixel( screen, r.left + x, (r.top + r.bottom) / 2 ) ) );
        printf( "  below:" );
        for (x = -2; x < 12; x++) printf( " %02x", GetRValue( GetPixel( screen, (r.left + r.right) / 2, r.bottom + x ) ) );
        printf( "\n" );
        DestroyWindow( hwnd );
        pump( 250 );
    }
    ReleaseDC( 0, screen );
    DestroyWindow( white );
    return 0;
}
