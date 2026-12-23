/*
 * A magenta window for x11-fullscreen-shape.sh (BINT-73). After three seconds it changes, by its argument:
 *   full      drops its caption and covers the screen, as games do
 *   region    has a region of 150x200 and is made larger; the region stays
 *   colorkey  has a green, transparent right half and is made larger; the half stays transparent
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>

static BOOL colorkey;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        RECT rect;
        HBRUSH magenta = CreateSolidBrush( RGB( 255, 0, 255 )), green = CreateSolidBrush( RGB( 0, 255, 0 ));

        BeginPaint( hwnd, &ps );
        GetClientRect( hwnd, &rect );
        FillRect( ps.hdc, &rect, magenta );
        rect.left = rect.right / 2;
        if (colorkey) FillRect( ps.hdc, &rect, green );
        EndPaint( hwnd, &ps );
        DeleteObject( magenta );
        DeleteObject( green );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW cls = { .style = CS_HREDRAW | CS_VREDRAW, .lpfnWndProc = proc, .hInstance = GetModuleHandleW( NULL ),
                      .lpszClassName = L"fullscreen_shape", .hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW ) };
    BOOL full, region;
    HWND hwnd;
    MSG msg;

    if (argc != 2) return 2;
    full = !lstrcmpW( argv[1], L"full" );
    region = !lstrcmpW( argv[1], L"region" );
    colorkey = !lstrcmpW( argv[1], L"colorkey" );
    RegisterClassW( &cls );
    hwnd = CreateWindowExW( colorkey ? WS_EX_LAYERED : 0, cls.lpszClassName, L"Fullscreen shape",
                            full ? WS_OVERLAPPEDWINDOW : WS_POPUP, 200, 200, 300, 200, NULL, NULL, cls.hInstance, NULL );
    if (colorkey) SetLayeredWindowAttributes( hwnd, RGB( 0, 255, 0 ), 0, LWA_COLORKEY );
    if (region) SetWindowRgn( hwnd, CreateRectRgn( 0, 0, 150, 200 ), TRUE );
    ShowWindow( hwnd, SW_SHOW );
    SetTimer( hwnd, 1, 3000, NULL );
    while (GetMessageW( &msg, NULL, 0, 0 ))
    {
        if (msg.message == WM_TIMER && msg.hwnd == hwnd && msg.wParam == 1)
        {
            KillTimer( hwnd, 1 );
            if (full)
            {
                SetWindowLongW( hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE );
                SetWindowPos( hwnd, HWND_TOP, 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ),
                              SWP_FRAMECHANGED );
            }
            else SetWindowPos( hwnd, HWND_TOP, 200, 200, 600, 400, 0 );
            SetTimer( hwnd, 2, 8000, NULL );
        }
        else if (msg.message == WM_TIMER && msg.hwnd == hwnd && msg.wParam == 2) return 0;
        DispatchMessageW( &msg );
    }
    return 0;
}
