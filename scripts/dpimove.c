/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * dpimove: what a top-level window does when it is moved between monitors of different DPI, on Windows and on Wine. Run on both
 * and compare the logs (docs/WINDOWS_MONITOR_DPI.md); with scripts/wexbuild-root/wayland-placement-cases.sh CASE=dpimove.
 * Build: x86_64-w64-mingw32-gcc -municode -mwindows -O1 -o dpimove.exe scripts/dpimove.c -luser32
 *
 *   dpimove AWARENESS APPLY LOG
 *     AWARENESS  pmv2 | pmv1 | system | unaware
 *     APPLY      1: WM_DPICHANGED applies the suggested rectangle with SetWindowPos; 0: DefWindowProc only
 *     LOG        output file
 * It needs two monitors (the second to the right of the first, any scales). One step every 1.2 s; every step logs the window's
 * outer rectangle, client rectangle and DPI before the action, and every message that changes them. Steps: move to monitor 2
 * with and without a size, back, straddling positions, maximize on monitor 1 and move the maximized window to monitor 2, restore. */
#define UNICODE
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static FILE *lf; static HWND win; static int apply, step; static DWORD t0;
static RECT mon[2]; static int nmon;
#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ((DPI_AWARENESS_CONTEXT)-4)
#endif

static void L( const char *fmt, ... )
{
    va_list ap; va_start( ap, fmt );
    fprintf( lf, "%5lu ", GetTickCount() - t0 ); vfprintf( lf, fmt, ap ); fprintf( lf, "\n" ); fflush( lf );
    va_end( ap );
}
static void state( const char *what )
{
    RECT r, c; POINT o = {0,0}; WINDOWPLACEMENT wp = { sizeof(wp) };
    GetWindowRect( win, &r ); GetClientRect( win, &c ); ClientToScreen( win, &o ); GetWindowPlacement( win, &wp );
    L( "%-34s win (%ld,%ld)-(%ld,%ld) %ldx%ld client %ldx%ld at (%ld,%ld) dpi %u %s normal (%ld,%ld)-(%ld,%ld)", what, r.left, r.top, r.right,
       r.bottom, r.right - r.left, r.bottom - r.top, c.right, c.bottom, o.x, o.y, GetDpiForWindow( win ),
       IsZoomed( win ) ? "maximized" : "normal", wp.rcNormalPosition.left, wp.rcNormalPosition.top, wp.rcNormalPosition.right,
       wp.rcNormalPosition.bottom );
}
static BOOL CALLBACK enum_mon( HMONITOR h, HDC dc, RECT *r, LPARAM lp )
{
    if (nmon < 2) mon[nmon++] = *r;
    return TRUE;
}
static void move( int x, int y, int w, int h )
{
    UINT f = SWP_NOZORDER | SWP_NOACTIVATE | (w ? 0 : SWP_NOSIZE);
    L( "ACTION SetWindowPos(%d,%d,%d,%d)%s", x, y, w, h, w ? "" : " NOSIZE" );
    SetWindowPos( win, NULL, x, y, w, h, f );
}

static LRESULT CALLBACK proc( HWND h, UINT m, WPARAM wp, LPARAM lp )
{
    switch (m)
    {
    case WM_DPICHANGED:
    {
        RECT *s = (RECT *)lp;
        L( "WM_DPICHANGED dpi %u,%u suggested (%ld,%ld)-(%ld,%ld) %ldx%ld", LOWORD( wp ), HIWORD( wp ), s->left, s->top, s->right, s->bottom,
           s->right - s->left, s->bottom - s->top );
        if (apply) SetWindowPos( h, NULL, s->left, s->top, s->right - s->left, s->bottom - s->top, SWP_NOZORDER | SWP_NOACTIVATE );
        return 0;
    }
    case WM_GETDPISCALEDSIZE:
        L( "WM_GETDPISCALEDSIZE dpi %u size %ldx%ld", (UINT)wp, ((SIZE *)lp)->cx, ((SIZE *)lp)->cy );
        break;
    case WM_WINDOWPOSCHANGING:
    {
        WINDOWPOS *p = (WINDOWPOS *)lp;
        L( "WM_WINDOWPOSCHANGING (%d,%d) %dx%d flags %#x", p->x, p->y, p->cx, p->cy, p->flags );
        break;
    }
    case WM_WINDOWPOSCHANGED:
    {
        WINDOWPOS *p = (WINDOWPOS *)lp;
        L( "WM_WINDOWPOSCHANGED (%d,%d) %dx%d flags %#x", p->x, p->y, p->cx, p->cy, p->flags );
        break;
    }
    case WM_TIMER:
    {
        int w = 500, hgt = 400, m2 = mon[1].left, y = mon[0].top + 100;
        switch (step++)
        {
        case 0: state( "start" ); move( mon[0].left + 100, y, w, hgt ); break;
        case 1: state( "on monitor 1" ); move( m2 + 100, y, 0, 0 ); break;
        case 2: state( "to monitor 2, NOSIZE" ); move( mon[0].left + 100, y, 0, 0 ); break;
        case 3: state( "back on monitor 1, NOSIZE" ); move( m2 + 100, y, w, hgt ); break;
        case 4: state( "to monitor 2, 500x400" ); move( mon[0].left + 100, y, w, hgt ); break;
        case 5: state( "back on monitor 1, 500x400" ); move( m2 - 250, y, 0, 0 ); break;
        case 6: state( "straddle half and half" ); move( m2 - 100, y, 0, 0 ); break;
        case 7: state( "mostly on monitor 2 (100 px left)" ); move( m2 - 400, y, 0, 0 ); break;
        case 8: state( "mostly on monitor 1 (400 px left)" ); move( mon[0].left + 100, y, 0, 0 ); break;
        case 9: state( "back on monitor 1" ); L( "ACTION ShowWindow(SW_MAXIMIZE)" ); ShowWindow( h, SW_MAXIMIZE ); break;
        case 10: state( "maximized on monitor 1" ); move( m2 + 50, y, 0, 0 ); break;
        case 11: state( "maximized window moved to monitor 2" ); L( "ACTION ShowWindow(SW_RESTORE)" ); ShowWindow( h, SW_RESTORE ); break;
        case 12: state( "restored" ); move( mon[0].left + 100, y, 0, 0 ); break;
        case 13: state( "restored, back on monitor 1" ); L( "DONE" ); KillTimer( h, 1 ); PostQuitMessage( 0 ); break;
        }
        return 0;
    }
    case WM_DESTROY: PostQuitMessage( 0 ); return 0;
    }
    return DefWindowProcW( h, m, wp, lp );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = {0}; MSG msg; int i;
    if (argc < 4) { printf( "usage: dpimove pmv2|pmv1|system|unaware APPLY LOG\n" ); return 2; }
    apply = _wtoi( argv[2] );
    lf = _wfopen( argv[3], L"w" );
    if (!wcscmp( argv[1], L"pmv2" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    else if (!wcscmp( argv[1], L"pmv1" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE );
    else if (!wcscmp( argv[1], L"system" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_SYSTEM_AWARE );
    else SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_UNAWARE );
    t0 = GetTickCount();
    EnumDisplayMonitors( NULL, NULL, enum_mon, 0 );
    if (nmon < 2) { L( "needs two monitors, found %d", nmon ); return 3; }
    if (mon[1].left < mon[0].left) { RECT t = mon[0]; mon[0] = mon[1]; mon[1] = t; }
    for (i = 0; i < 2; i++) L( "monitor %d (%ld,%ld)-(%ld,%ld) dpi-awareness %s apply %d", i + 1, mon[i].left, mon[i].top, mon[i].right, mon[i].bottom,
                               (const char *)(argv[1] ? "set" : ""), apply );
    wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW( NULL ); wc.lpszClassName = L"dpimove"; wc.hCursor = LoadCursorW( NULL, IDC_ARROW );
    RegisterClassW( &wc );
    win = CreateWindowExW( 0, L"dpimove", L"dpimove", WS_OVERLAPPEDWINDOW | WS_VISIBLE, mon[0].left + 100, mon[0].top + 100, 500, 400,
                           NULL, NULL, wc.hInstance, NULL );
    SetTimer( win, 1, 1200, NULL );
    while (GetMessageW( &msg, NULL, 0, 0 )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
    fclose( lf );
    return 0;
}
