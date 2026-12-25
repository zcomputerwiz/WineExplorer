/*
 * Windows without a frame that draw themselves once, for wayland-frameless-windows.sh (BINT-114): over a green window
 *   blue: shown and active, then no longer active         yellow: shown without being activated
 *   red: UpdateLayeredWindow first, then shown            cyan: active, hidden, and shown again without being activated
 * Each is 100 x 100 at (40, 40), (200, 40), (360, 40) and (520, 40). Then a window with a frame gets the front.
 * Stages, each printed when it is there and kept for 4 seconds: "front"; "moved": the blue one is at (40, 160);
 * "alone": the green window is hidden. A line "focus PASS" or "focus FAIL" says whether a window that was shown without
 * being activated left the active window alone.
 *
 * Usage: frameless-windows-probe.exe
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -o frameless-windows-probe.exe frameless-windows-probe.c -lgdi32 -luser32
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <stdio.h>

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    for (; (int)(end - GetTickCount()) > 0; Sleep( 10 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
}

static HWND window( const WCHAR *name, COLORREF color, DWORD style, DWORD ex_style, int x, int y, int width, int height )
{
    WNDCLASSW wc = { .lpfnWndProc = DefWindowProcW, .lpszClassName = name, .hbrBackground = CreateSolidBrush( color ) };

    RegisterClassW( &wc );
    return CreateWindowExW( ex_style, name, name, style, x, y, width, height, 0, 0, 0, 0 );
}

static void set_picture( HWND hwnd, DWORD color )
{
    BITMAPINFO info = { .bmiHeader = { sizeof(info.bmiHeader), 100, -100, 1, 32, BI_RGB } };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    POINT origin = { 0, 0 };
    SIZE size = { 100, 100 };
    HDC hdc = CreateCompatibleDC( 0 );
    DWORD *bits;
    HBITMAP bitmap = CreateDIBSection( 0, &info, DIB_RGB_COLORS, (void **)&bits, 0, 0 );
    int i;

    for (i = 0; i < 100 * 100; i++) bits[i] = color;
    SelectObject( hdc, bitmap );
    UpdateLayeredWindow( hwnd, 0, NULL, &size, hdc, &origin, 0, &blend, ULW_ALPHA );
    DeleteDC( hdc );
    DeleteObject( bitmap );
}

static void check_active( const char *name, HWND expected )
{
    HWND active = GetForegroundWindow();

    printf( "focus %s: after %s: %p, expected %p\n", active == expected ? "PASS" : "FAIL", name, active, expected );
    fflush( stdout );
}

static void stage( const char *name )
{
    pump( 1500 );
    printf( "%s\n", name );
    fflush( stdout );
    pump( 4000 );
}

int wmain( void )
{
    HWND back, blue, red, yellow, cyan, front, other;

    SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    back = window( L"back", RGB( 0, 128, 0 ), WS_POPUP | WS_VISIBLE, WS_EX_TOOLWINDOW, 0, 0, 700, 500 );
    pump( 500 );
    blue = window( L"blue", RGB( 0, 0, 255 ), WS_POPUP | WS_VISIBLE, 0, 40, 40, 100, 100 );
    pump( 500 );
    red = window( L"red", 0, WS_POPUP, WS_EX_LAYERED, 200, 40, 100, 100 );
    set_picture( red, 0xffff0000 );
    pump( 200 );
    ShowWindow( red, SW_SHOWNA );
    pump( 500 );
    check_active( "a window with a picture", blue );
    yellow = window( L"yellow", RGB( 255, 255, 0 ), WS_POPUP, 0, 360, 40, 100, 100 );
    ShowWindow( yellow, SW_SHOWNA );
    pump( 500 );
    check_active( "a plain window", blue );
    cyan = window( L"cyan", RGB( 0, 255, 255 ), WS_POPUP | WS_VISIBLE, 0, 520, 40, 100, 100 );
    pump( 500 );
    ShowWindow( cyan, SW_HIDE );
    pump( 500 );
    other = GetForegroundWindow();
    ShowWindow( cyan, SW_SHOWNA );
    pump( 500 );
    check_active( "a window that was active before", other );
    front = window( L"front", RGB( 255, 255, 255 ), WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 200, 250, 300, 150 );
    SetForegroundWindow( front );
    stage( "front" );
    check_active( "the window with a frame", front );
    SetWindowPos( blue, 0, 40, 160, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
    stage( "moved" );
    ShowWindow( back, SW_HIDE );
    stage( "alone" );
    check_active( "the window behind was hidden", front );
    printf( "end\n" );
    return 0;
}
