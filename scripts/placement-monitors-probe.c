/*
 * GetWindowPlacement and SetWindowPlacement with several monitors (B385): what a normal, maximized and minimized window on
 * each monitor answers, and where a second window goes that is given the answer, as programs do that keep their place.
 *
 * Usage: placement-monitors-probe.exe LOG [BARS [MARK]]
 *   BARS: a string of bars this program registers for its own time (SHAppBarMessage), so that the work area does not begin
 *     where the monitor does: "p" at the left of the primary monitor (50 wide), "P" at its top (40 high), "s" and "S" the same
 *     on the first other monitor. "-" for none. Where the shell gives a bar no room (BINT-113), the program sets the work area
 *     itself and puts it back.
 *   Lines: "monitor", "wrote" (a window and its answer), "read" (the second window after SetWindowPlacement, and after
 *     SW_RESTORE), "same" or "differs" whether it is where the first one was.
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -o placement-monitors-probe.exe placement-monitors-probe.c -lshell32 -luser32
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

static FILE *out;
static RECT monitors[8], works[8];
static int count;

static BOOL CALLBACK add_monitor( HMONITOR monitor, HDC hdc, RECT *rect, LPARAM lparam )
{
    MONITORINFO info = { sizeof(info) };
    int i = count;

    GetMonitorInfoW( monitor, &info );
    if (count == 8) return FALSE;
    if (info.dwFlags & MONITORINFOF_PRIMARY)   /* the primary one is number 0 */
    {
        memmove( monitors + 1, monitors, count * sizeof(RECT) );
        memmove( works + 1, works, count * sizeof(RECT) );
        i = 0;
    }
    monitors[i] = info.rcMonitor;
    works[i] = info.rcWork;
    count++;
    return TRUE;
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    for (; (int)(end - GetTickCount()) > 0; Sleep( 5 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
}

static HWND create( const WCHAR *title, DWORD ex_style, int x, int y )
{
    static BOOL done;
    WNDCLASSW wc = { .lpfnWndProc = DefWindowProcW, .lpszClassName = L"placement-monitors", .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1) };

    if (!done) RegisterClassW( &wc );
    done = TRUE;
    return CreateWindowExW( ex_style, L"placement-monitors", title, WS_OVERLAPPEDWINDOW, x, y, 400, 300, 0, 0, 0, 0 );
}

static const char *rect_text( RECT r )
{
    static char text[8][64];
    static int i;

    i = (i + 1) % 8;
    sprintf( text[i], "%ld,%ld-%ld,%ld", r.left, r.top, r.right, r.bottom );
    return text[i];
}

static void put( const char *what, HWND hwnd )
{
    WINDOWPLACEMENT wp = { sizeof(wp) };
    RECT rect;

    GetWindowPlacement( hwnd, &wp );
    GetWindowRect( hwnd, &rect );
    fprintf( out, "  %s: show %u flags %x normal %s min %ld,%ld max %ld,%ld, window %s\n", what, wp.showCmd, wp.flags,
             rect_text( wp.rcNormalPosition ), wp.ptMinPosition.x, wp.ptMinPosition.y, wp.ptMaxPosition.x, wp.ptMaxPosition.y, rect_text( rect ));
}

static HWND bar( int monitor, UINT edge )
{
    APPBARDATA data = { sizeof(data) };
    HWND hwnd = CreateWindowExW( WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"Static", L"bar", WS_POPUP, 0, 0, 10, 10, 0, 0, 0, 0 );

    data.hWnd = hwnd;
    data.uCallbackMessage = WM_APP;
    SHAppBarMessage( ABM_NEW, &data );
    data.uEdge = edge;
    data.rc = monitors[monitor];
    if (edge == ABE_LEFT) data.rc.right = data.rc.left + 50;
    else data.rc.bottom = data.rc.top + 40;
    SHAppBarMessage( ABM_QUERYPOS, &data );
    if (edge == ABE_LEFT) data.rc.right = data.rc.left + 50;
    else data.rc.bottom = data.rc.top + 40;
    SHAppBarMessage( ABM_SETPOS, &data );
    SetWindowPos( hwnd, 0, data.rc.left, data.rc.top, data.rc.right - data.rc.left, data.rc.bottom - data.rc.top, SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW );
    pump( 500 );
    return hwnd;
}

static void test( int monitor, int kind, DWORD ex_style, int dx, int dy )
{
    static const char *const names[] = { "normal", "maximized", "minimized", "minimized from maximized" };
    RECT first, restored, second;
    WINDOWPLACEMENT wp = { sizeof(wp) };
    HWND hwnd = create( L"first", ex_style, monitors[monitor].left + dx, monitors[monitor].top + dy ), other;

    ShowWindow( hwnd, SW_SHOWNORMAL );
    if (kind == 1 || kind == 3) ShowWindow( hwnd, SW_SHOWMAXIMIZED );
    if (kind >= 2) ShowWindow( hwnd, SW_SHOWMINIMIZED );
    pump( 400 );
    fprintf( out, "wrote monitor %d, %s%s, at %d,%d of it\n", monitor, names[kind], ex_style & WS_EX_TOOLWINDOW ? ", tool window" : "", dx, dy );
    put( "first", hwnd );
    GetWindowRect( hwnd, &first );
    GetWindowPlacement( hwnd, &wp );
    ShowWindow( hwnd, SW_RESTORE );
    if (kind == 3) ShowWindow( hwnd, SW_RESTORE );
    pump( 400 );
    GetWindowRect( hwnd, &restored );
    DestroyWindow( hwnd );
    pump( 100 );

    other = create( L"second", ex_style, 100, 100 );
    SetWindowPlacement( other, &wp );
    pump( 400 );
    put( "read", other );
    GetWindowRect( other, &second );
    if (kind < 2) fprintf( out, "  %s: the second window %s, the first %s\n", EqualRect( &first, &second ) ? "same" : "differs", rect_text( second ), rect_text( first ));
    if (kind)
    {
        ShowWindow( other, SW_RESTORE );
        if (kind == 3)
        {
            pump( 400 );
            put( "read, restored once", other );
            ShowWindow( other, SW_RESTORE );
        }
        pump( 400 );
        GetWindowRect( other, &second );
        fprintf( out, "  %s: restored, the second window %s, the first %s\n", EqualRect( &restored, &second ) ? "same" : "differs",
                 rect_text( second ), rect_text( restored ));
    }
    DestroyWindow( other );
    pump( 100 );
}

/* a placement as a file could have it: which monitor is it taken for? */
static void set( const char *what, int x, int y, UINT show )
{
    WINDOWPLACEMENT wp = { sizeof(wp), 0, show, { -1, -1 }, { -1, -1 }, { x, y, x + 400, y + 300 } };
    HWND hwnd = create( L"set", 0, 100, 100 );

    SetWindowPlacement( hwnd, &wp );
    pump( 300 );
    fprintf( out, "set %s: normal %s, show %u\n", what, rect_text( wp.rcNormalPosition ), show );
    put( "is", hwnd );
    DestroyWindow( hwnd );
}

int wmain( int argc, WCHAR **argv )
{
    HWND bars[8];
    const WCHAR *p;
    int i, j, nbars = 0;
    RECT before[8], start[8];
    BOOL own[8] = {0};

    if (argc < 2 || !(out = _wfopen( argv[1], L"w" ))) return 1;
    SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    EnumDisplayMonitors( 0, NULL, add_monitor, 0 );
    memcpy( start, works, sizeof(start) );
    for (p = argc > 2 ? argv[2] : L"-"; *p && nbars < 8; p++)
    {
        if (*p == '-' || ((*p | 32) == 's' && count < 2)) continue;
        bars[nbars++] = bar( (*p | 32) == 's', *p >= 'a' ? ABE_LEFT : ABE_TOP );
    }
    pump( 1000 );
    count = 0;
    EnumDisplayMonitors( 0, NULL, add_monitor, 0 );
    memcpy( before, works, sizeof(before) );
    for (p = argc > 2 ? argv[2] : L"-"; *p; p++)
    {
        i = (*p | 32) == 's';
        if (*p == '-' || i >= count) continue;
        if (*p >= 'a' ? works[i].left != monitors[i].left : works[i].top != monitors[i].top) continue;
        if (*p >= 'a') works[i].left += 50;
        else works[i].top += 40;
        SystemParametersInfoW( SPI_SETWORKAREA, 0, &works[i], SPIF_SENDCHANGE );
        own[i] = TRUE;
    }
    pump( 500 );
    count = 0;
    EnumDisplayMonitors( 0, NULL, add_monitor, 0 );
    fprintf( out, "bars %ls\n", argc > 2 ? argv[2] : L"-" );
    for (i = 0; i < count; i++) fprintf( out, "monitor %d: %s work %s\n", i, rect_text( monitors[i] ), rect_text( works[i] ));
    for (i = 0; i < count; i++) if (own[i]) fprintf( out, "the shell gave the bar on monitor %d no room, this program did\n", i );
    for (i = 0; i < count; i++)
    {
        for (j = 0; j < 4; j++) test( i, j, 0, 200, 150 );
        test( i, 0, WS_EX_TOOLWINDOW, 200, 150 );
        test( i, 1, WS_EX_TOOLWINDOW, 200, 150 );
        test( i, 0, 0, 0, 0 );                                                               /* in the corner, under a bar */
        test( i, 1, 0, -180, 60 );                                                           /* a part on the left */
        test( i, 1, 0, monitors[i].right - monitors[i].left - 210, 60 );                     /* a part on the right */
        test( i, 0, 0, monitors[i].right - monitors[i].left - 210, 60 );
    }
    for (i = 0; i < count; i++)
    {
        set( "in the monitor", monitors[i].left + 300, monitors[i].top + 200, SW_SHOWNORMAL );
        set( "in the monitor", monitors[i].left + 300, monitors[i].top + 200, SW_SHOWMAXIMIZED );
        set( "just before its left edge", monitors[i].left - 215, monitors[i].top + 200, SW_SHOWNORMAL );
        set( "far outside", monitors[i].left + 300, monitors[i].bottom + 3000, SW_SHOWNORMAL );
    }
    for (i = 0; i < nbars; i++)
    {
        APPBARDATA data = { sizeof(data) };
        data.hWnd = bars[i];
        SHAppBarMessage( ABM_REMOVE, &data );
        DestroyWindow( bars[i] );
    }
    for (i = 0; i < count; i++) if (own[i]) SystemParametersInfoW( SPI_SETWORKAREA, 0, &before[i], SPIF_SENDCHANGE );
    pump( 1000 );
    count = 0;
    EnumDisplayMonitors( 0, NULL, add_monitor, 0 );
    for (i = 0; i < count; i++) fprintf( out, "without the bars, monitor %d: work %s, at the start %s\n", i, rect_text( works[i] ), rect_text( start[i] ));
    fprintf( out, "done\n" );
    fclose( out );
    return 0;
}
