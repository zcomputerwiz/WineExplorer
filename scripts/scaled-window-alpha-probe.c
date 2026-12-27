/*
 * Windows of a program that knows nothing of the DPI, for x11-scaled-window.sh: Wine enlarges them itself. All are above
 * a green one: a plain window, one with a glass title of its own, one with a region, one with a picture that has alpha of
 * its own (UpdateLayeredWindow), one with a colour key, one that is half transparent as a whole, a plain one that
 * draws small pieces of itself, and a blue one that is a pixel larger on the screen at 120 DPI than its size alone gives. "aware": the same windows by a program that knows the DPI, so none is enlarged.
 * Writes the milliseconds a full frame of the first window takes to its surface and on, then "ready", and stays SECONDS.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>

static LRESULT CALLBACK window_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    for (; (int)(end - GetTickCount()) > 0; Sleep( 10 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
}

static HWND window( const WCHAR *class, const WCHAR *title, COLORREF color, DWORD style, DWORD ex_style, int x, int y, int w, int h )
{
    WNDCLASSW wc = { .lpfnWndProc = window_proc, .lpszClassName = class, .hbrBackground = CreateSolidBrush( color ) };

    wc.hCursor = LoadCursorW( 0, (WCHAR *)IDC_ARROW );
    RegisterClassW( &wc );
    return CreateWindowExW( ex_style, class, title, style, x, y, w, h, 0, 0, 0, 0 );
}

/* a picture with alpha of its own: the left half half transparent red, the right half nothing */
static void set_picture( HWND hwnd, int width, int height )
{
    BITMAPINFO info = { .bmiHeader = { sizeof(info.bmiHeader), width, -height, 1, 32, BI_RGB } };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    POINT origin = { 0, 0 };
    SIZE size = { width, height };
    HDC hdc = CreateCompatibleDC( 0 );
    DWORD *bits;
    HBITMAP bitmap = CreateDIBSection( 0, &info, DIB_RGB_COLORS, (void **)&bits, 0, 0 );
    int x, y;

    for (y = 0; y < height; y++) for (x = 0; x < width; x++) bits[y * width + x] = x < width / 2 ? 0x80800000 : 0;
    SelectObject( hdc, bitmap );
    if (!UpdateLayeredWindow( hwnd, 0, NULL, &size, hdc, &origin, 0, &blend, ULW_ALPHA )) printf( "no picture: %lu\n", GetLastError() );
    DeleteDC( hdc );
    DeleteObject( bitmap );
}

int wmain( int argc, WCHAR **argv )
{
    int seconds = argc > 1 ? _wtoi( argv[1] ) : 5, i;
    HWND plain, glass, region, picture, key, half, pieces;
    MARGINS margins = { 0, 0, 40, 0 };
    LARGE_INTEGER start, end, freq;
    HDC hdc;
    RECT r;

    if (argc > 2) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    window( L"scaled-back", L"", RGB( 0, 128, 0 ), WS_POPUP | WS_VISIBLE, WS_EX_TOOLWINDOW, 0, 0, 840, 500 );
    pump( 500 );
    plain = window( L"scaled-plain", L"Plain", RGB( 255, 255, 255 ), WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 20, 20, 380, 140 );
    glass = window( L"scaled-glass", L"Glass", RGB( 255, 255, 255 ), WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 420, 20, 380, 140 );
    DwmExtendFrameIntoClientArea( glass, &margins );
    region = window( L"scaled-region", L"", RGB( 0, 0, 255 ), WS_POPUP | WS_VISIBLE, 0, 20, 180, 180, 120 );
    SetWindowRgn( region, CreateRectRgn( 0, 0, 90, 120 ), TRUE );
    picture = window( L"scaled-picture", L"", RGB( 0, 0, 0 ), WS_POPUP, WS_EX_LAYERED, 220, 180, 180, 120 );
    set_picture( picture, 180, 120 );
    ShowWindow( picture, SW_SHOWNA );
    key = window( L"scaled-key", L"", RGB( 255, 0, 255 ), WS_POPUP, WS_EX_LAYERED, 420, 180, 180, 120 );
    SetLayeredWindowAttributes( key, RGB( 255, 0, 255 ), 0, LWA_COLORKEY );
    ShowWindow( key, SW_SHOWNA );
    half = window( L"scaled-half", L"Half", RGB( 255, 255, 255 ), WS_OVERLAPPEDWINDOW, WS_EX_LAYERED, 620, 180, 180, 120 );
    SetLayeredWindowAttributes( half, 0, 128, LWA_ALPHA );
    ShowWindow( half, SW_SHOWNA );
    pieces = window( L"scaled-pieces", L"Pieces", RGB( 255, 255, 255 ), WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 20, 320, 380, 140 );
    window( L"scaled-edge", L"", RGB( 0, 0, 255 ), WS_POPUP | WS_VISIBLE, 0, 441, 341, 101, 81 );
    pump( 1000 );

    hdc = GetDC( key );   /* a black half in the colour key's window */
    SetRect( &r, 0, 0, 90, 120 );
    FillRect( hdc, &r, GetStockObject( BLACK_BRUSH ));
    ReleaseDC( key, hdc );
    SetForegroundWindow( pieces );
    /* a grey field drawn in pieces, each to the screen for itself: no seams */
    hdc = GetDC( pieces );
    for (i = 0; i < 300; i += 13)
    {
        SetRect( &r, i, 10, min( i + 13, 300 ), 70 );
        FillRect( hdc, &r, GetStockObject( GRAY_BRUSH ));
        pump( 30 );
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 0, QS_KEY );
    }
    ReleaseDC( pieces, hdc );

    QueryPerformanceFrequency( &freq );
    QueryPerformanceCounter( &start );
    for (i = 0; i < 200; i++)
    {
        RedrawWindow( plain, NULL, 0, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_UPDATENOW );
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 0, QS_KEY );   /* the surface goes out */
    }
    QueryPerformanceCounter( &end );
    printf( "frame %.3f ms\n", (end.QuadPart - start.QuadPart) * 1000.0 / freq.QuadPart / 200 );
    printf( "dpi %u\nalpha %d %d %d %d\n", GetDpiForWindow( plain ), GetPropW( plain, L"__wine_dwm_alpha" ) != 0,
            GetPropW( region, L"__wine_dwm_alpha" ) != 0, GetPropW( picture, L"__wine_dwm_alpha" ) != 0,
            GetPropW( half, L"__wine_dwm_alpha" ) != 0 );
    pump( 1000 );
    printf( "ready\n" );
    fflush( stdout );
    pump( seconds * 1000 );
    return 0;
}
