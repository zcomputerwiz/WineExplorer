/*
 * Windows for x11-remade-order.sh. "order N": N windows, one after the other, that get another X window under the mouse
 * (UpdateLayeredWindow); says how many are below the shell's desktop then. "region", "colorkey" or "alpha": a window with
 * a hole over another one; says which one gets the mouse. A button held down captures it. With "back" or "front" only that
 * one, with a cursor of its own. "held": as "alpha", but a button does not capture the mouse and no click changes the
 * z-order; "slow": the same, and the thread sleeps for a while after the press. "drag": a window that says where it is after it was moved
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static HWND front;
static HWND find_desktop( HWND above );
static HBRUSH key;
static BOOL held, slow;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    const char *name = hwnd == front ? "front" : "back";

    switch (msg)
    {
    case WM_MOUSEMOVE: printf( "move %s\n", name ); break;
    case WM_ERASEBKGND:
        if (hwnd == front && key)
        {
            RECT rect = { 100, 75, 200, 125 };
            DefWindowProcW( hwnd, msg, wp, lp );
            FillRect( (HDC)wp, &rect, key );
            return 1;
        }
        break;
    case WM_MOUSEACTIVATE: if (held) return MA_NOACTIVATE; break;
    case WM_LBUTTONDOWN: printf( "down %s\n", name ); if (!held) SetCapture( hwnd ); if (slow) Sleep( 800 ); return 0;
    case WM_EXITSIZEMOVE:
    {
        RECT rect;
        GetWindowRect( hwnd, &rect );
        printf( "moved %ld,%ld %s\n", rect.left, rect.top, find_desktop( hwnd ) ? "below" : "above" );
        return 0;
    }
    case WM_LBUTTONUP: printf( "up %s\n", name ); ReleaseCapture(); return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 1 );
    }
}

/* the shell's desktop, when it is above this window (or anywhere, for 0) */
static HWND find_desktop( HWND above )
{
    HWND hwnd;
    char name[80];

    for (hwnd = GetTopWindow( 0 ); hwnd && hwnd != above; hwnd = GetWindow( hwnd, GW_HWNDNEXT ))
        if (GetClassNameA( hwnd, name, sizeof(name) ) && !strcmp( name, "SHELLDLL_DefView" )) return hwnd;
    return 0;
}

/* grey, or with transparent pixels in the middle */
static void layer( HWND hwnd, int width, int height, BOOL hole )
{
    BITMAPINFO info = {{ sizeof(info.bmiHeader), width, -height, 1, 32 }};
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    SIZE size = { width, height };
    POINT pos = { 0, 0 };
    HDC dc = CreateCompatibleDC( 0 );
    DWORD *bits;
    HBITMAP bitmap = CreateDIBSection( 0, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 );
    int x, y;

    if (!bitmap) { puts( "no bitmap" ); return; }
    for (y = 0; y < height; y++)
        for (x = 0; x < width; x++)
            bits[y * width + x] = hole && x >= 100 && x < 200 && y >= 75 && y < 125 ? 0 : 0xffc0c0c0;
    SelectObject( dc, bitmap );
    SetWindowLongW( hwnd, GWL_EXSTYLE, GetWindowLongW( hwnd, GWL_EXSTYLE ) | WS_EX_LAYERED );
    if (!UpdateLayeredWindow( hwnd, 0, NULL, &size, dc, &pos, 0, &blend, ULW_ALPHA )) puts( "not layered" );
    DeleteDC( dc );
    DeleteObject( bitmap );
}

int main( int argc, char **argv )
{
    WNDCLASSW wc = { 0, proc };
    HWND hwnd = 0;

    if (argc < 2) return 1;
    slow = !strcmp( argv[1], "slow" );
    held = slow || !strcmp( argv[1], "held" );
    setvbuf( stdout, NULL, _IONBF, 0 );
    wc.lpszClassName = L"remade-order";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW( &wc );
    if (!strcmp( argv[1], "order" ) && argc > 2)
    {
        int i, count = atoi( argv[2] ), before = 0, after = 0, same = 0;
        for (i = 0; i < count; i++)
        {
            HANDLE window;
            if (hwnd) { DestroyWindow( hwnd ); pump( 150 ); }
            hwnd = CreateWindowW( wc.lpszClassName, L"Order", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 200, 600, 300, 0, 0, 0, 0 );
            SetForegroundWindow( hwnd );
            pump( 400 );
            if (find_desktop( hwnd )) before++;
            window = GetPropW( hwnd, L"__wine_x11_whole_window" );
            layer( hwnd, 600, 300, FALSE );
            pump( 400 );
            if (find_desktop( hwnd )) after++;
            if (GetPropW( hwnd, L"__wine_x11_whole_window" ) == window) same++;
        }
        printf( "same %d\nbefore %d\nafter %d\n", same, before, after );
        printf( "windows %Ix %Ix\n", (ULONG_PTR)GetPropW( hwnd, L"__wine_x11_whole_window" ),
                (ULONG_PTR)GetPropW( find_desktop( 0 ), L"__wine_x11_whole_window" ));
        pump( 5000 );
        return 0;
    }
    if (!strcmp( argv[1], "drag" ))
    {
        CreateWindowW( wc.lpszClassName, L"Drag", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 200, 600, 300, 0, 0, 0, 0 );
        pump( 1000 );
        puts( "ready" );
        pump( 8000 );
        return 0;
    }
    if (argc > 2)
    {
        wc.lpszClassName = L"remade-order-cursor";
        wc.hCursor = LoadCursorW( 0, (WCHAR *)(argv[2][0] == 'b' ? IDC_CROSS : IDC_SIZEALL) );
        RegisterClassW( &wc );
    }
    if (argc < 3 || argv[2][0] == 'b') CreateWindowW( wc.lpszClassName, L"Back", WS_POPUP | WS_VISIBLE, 300, 200, 600, 300, 0, 0, 0, 0 );
    if (argc > 2 && argv[2][0] == 'b')
    {
        pump( 1000 );
        puts( "ready" );
        pump( 20000 );
        return 0;
    }
    front = CreateWindowW( wc.lpszClassName, L"Front", WS_POPUP, 400, 250, 300, 200, 0, 0, 0, 0 );
    if (!strcmp( argv[1], "region" ))
    {
        HRGN region = CreateRectRgn( 0, 0, 300, 200 ), hole = CreateRectRgn( 100, 75, 200, 125 );
        CombineRgn( region, region, hole, RGN_DIFF );
        SetWindowRgn( front, region, FALSE );
        DeleteObject( hole );
    }
    else if (!strcmp( argv[1], "colorkey" ))
    {
        key = CreateSolidBrush( RGB( 1, 2, 3 ));
        SetWindowLongW( front, GWL_EXSTYLE, WS_EX_LAYERED );
        SetLayeredWindowAttributes( front, RGB( 1, 2, 3 ), 0, LWA_COLORKEY );
    }
    else layer( front, 300, 200, TRUE );
    ShowWindow( front, SW_SHOW );
    UpdateWindow( front );
    pump( 1000 );
    puts( "ready" );
    pump( 14000 );
    return 0;
}
