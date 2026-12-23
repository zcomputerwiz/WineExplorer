/*
 * The order of a window's state changes, quickly one after the other, and the state it ends in: maximize, restore,
 * maximize and the like, and the same with full screen by style and size. For a window that draws, and for one that has
 * no frame and never draws (winewayland takes over a state only with a picture, BXAML-73).
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Build: x86_64-w64-mingw32-gcc -O1 -o state-orders.exe state-orders.c -lgdi32
 */
#include <windows.h>
#include <stdio.h>

static BOOL silent;
static int failures;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (silent) switch (msg)
    {
    case WM_NCCALCSIZE: if (wp) return 0; break;
    case WM_NCPAINT: case WM_NCACTIVATE: return 1;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ValidateRect( hwnd, NULL ); return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void run( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        if ((int)(end - GetTickCount()) > 0) MsgWaitForMultipleObjects( 0, NULL, FALSE, 20, QS_ALLINPUT );
    } while ((int)(end - GetTickCount()) > 0);
}

/* M maximize, R restore, F full screen, O full screen off; a digit waits that many tenths of a second, others none */
static void order( const char *steps )
{
    MONITORINFO mi = { sizeof(mi) };
    DWORD style = 0;
    BOOL zoomed = FALSE, full = FALSE, ok;
    RECT old = { 0 }, start, rc;
    const char *s;
    HWND hwnd;

    hwnd = CreateWindowW( L"state_orders", L"state orders", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 150, 500, 400, 0, 0, 0, 0 );
    SetForegroundWindow( hwnd );
    run( 800 );
    /* on a scaled output the new window gets another size than the one asked for, before any order */
    GetWindowRect( hwnd, &start );
    for (s = steps; *s; s++) switch (*s)
    {
    case 'M': ShowWindow( hwnd, SW_MAXIMIZE ); zoomed = TRUE; break;
    case 'R': ShowWindow( hwnd, SW_RESTORE ); zoomed = FALSE; break;
    case 'F':
        style = GetWindowLongW( hwnd, GWL_STYLE );
        GetWindowRect( hwnd, &old );
        GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTOPRIMARY ), &mi );
        SetWindowLongW( hwnd, GWL_STYLE, style & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU) );
        SetWindowPos( hwnd, NULL, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                      mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOZORDER | SWP_FRAMECHANGED );
        full = TRUE;
        break;
    case 'O':
        SetWindowLongW( hwnd, GWL_STYLE, style );
        SetWindowPos( hwnd, NULL, old.left, old.top, old.right - old.left, old.bottom - old.top, SWP_NOZORDER | SWP_FRAMECHANGED );
        full = FALSE;
        break;
    default: run( (*s - '0') * 100 );
    }
    run( 1500 );
    GetWindowRect( hwnd, &rc );
    GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTOPRIMARY ), &mi );
    ok = !!IsZoomed( hwnd ) == zoomed && (full ? EqualRect( &rc, &mi.rcMonitor ) :
         zoomed ? rc.right - rc.left >= mi.rcWork.right - mi.rcWork.left : rc.right - rc.left == start.right - start.left && rc.bottom - rc.top == start.bottom - start.top);
    if (!ok) failures++;
    printf( "%s %s %-9s ends %s%s, %ld,%ld-%ld,%ld, started %ldx%ld\n", ok ? "PASS" : "FAIL", silent ? "never draws" : "draws      ", steps,
            IsZoomed( hwnd ) ? "maximized" : "normal", full ? " (full screen wanted)" : "", rc.left, rc.top, rc.right, rc.bottom,
            start.right - start.left, start.bottom - start.top );
    fflush( stdout );
    DestroyWindow( hwnd );
    run( 200 );
}

int main(void)
{
    static const char *orders[] = { "MRM", "M5RM", "M5R1M", "M5R5M", "M5RMR", "M5R", "FOF", "F5OF", "F5O1F", "F5OFO", "F5O",
                                    "M5R5F5O", "M5RFO", "M5F5O", "M5FO5R" };
    WNDCLASSW wc = { 0 };
    unsigned int i;

    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"state_orders";
    wc.hbrBackground = GetStockObject( GRAY_BRUSH );
    RegisterClassW( &wc );
    for (silent = 0; silent < 2; silent++)
        for (i = 0; i < sizeof(orders) / sizeof(*orders); i++) order( orders[i] );
    printf( "%d failures\n", failures );
    return failures;
}
