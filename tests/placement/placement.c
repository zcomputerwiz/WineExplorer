/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * placement.exe [arrange]: what GetWindowPlacement and SetWindowPlacement count from, on several monitors. "arrange" puts the other monitors to the right and to the
 * left of the first one (1024x768 each). A strip at the left (50) and at the top (30) of a monitor is reserved as a taskbar does it. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>

static MONITORINFOEXA monitors[8];
static int count;
static HWND bars[16];
static int bar_count;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    return DefWindowProcA( hwnd, msg, wp, lp );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageA( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
        Sleep( 10 );
    }
}

static const char *str( const RECT *r )
{
    static char buf[8][64];
    static int n;
    n = (n + 1) % 8;
    sprintf( buf[n], "(%ld,%ld)-(%ld,%ld)", r->left, r->top, r->right, r->bottom );
    return buf[n];
}

static BOOL CALLBACK monitor_proc( HMONITOR monitor, HDC hdc, RECT *rect, LPARAM lp )
{
    monitors[count].cbSize = sizeof(monitors[0]);
    if (count < 8 && GetMonitorInfoA( monitor, (MONITORINFO *)&monitors[count] )) count++;
    return TRUE;
}

static void list( const char *text )
{
    int i;
    count = 0;
    EnumDisplayMonitors( 0, NULL, monitor_proc, 0 );
    for (i = 0; i < count; i++)
        printf( "%s: monitor %d %s%s, work %s\n", text, i, str( &monitors[i].rcMonitor ), (monitors[i].dwFlags & MONITORINFOF_PRIMARY) ? " primary" : "", str( &monitors[i].rcWork ) );
}

static void arrange(void)
{
    static const POINT places[] = { { 1024, 0 }, { -1024, 0 }, { 2048, 0 } };
    DISPLAY_DEVICEA dev = { sizeof(dev) };
    int i, n = 0;
    LONG ret;

    ret = SetDisplayConfig( 0, NULL, 0, NULL, SDC_APPLY | SDC_TOPOLOGY_EXTEND );
    printf( "extend %ld\n", ret );
    pump( 5000 );
    for (i = 0; EnumDisplayDevicesA( NULL, i, &dev, 0 ); i++)
    {
        DEVMODEA mode = { 0 };
        printf( "%s '%s' state %#lx\n", dev.DeviceName, dev.DeviceString, dev.StateFlags );
        if (!(dev.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        mode.dmSize = sizeof(mode);
        mode.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT;
        mode.dmPelsWidth = 1024;
        mode.dmPelsHeight = 768;
        if (!(dev.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) && n < 3) { mode.dmPosition.x = places[n].x; mode.dmPosition.y = places[n++].y; }
        ret = ChangeDisplaySettingsExA( dev.DeviceName, &mode, 0, CDS_UPDATEREGISTRY | CDS_NORESET, NULL );
        printf( "  to (%ld,%ld): %ld\n", mode.dmPosition.x, mode.dmPosition.y, ret );
    }
    ret = ChangeDisplaySettingsExA( NULL, NULL, 0, 0, NULL );
    printf( "applied %ld\n", ret );
    pump( 5000 );
}

static void reserve( const RECT *monitor, UINT edge, int size )
{
    APPBARDATA data = { sizeof(data) };
    HWND hwnd = CreateWindowExA( WS_EX_TOOLWINDOW, "placement", "bar", WS_POPUP, monitor->left, monitor->top, 10, 10, 0, 0, 0, 0 );

    data.hWnd = hwnd;
    data.uCallbackMessage = WM_USER;
    if (!SHAppBarMessage( ABM_NEW, &data )) printf( "no bar\n" );
    data.uEdge = edge;
    data.rc = *monitor;
    if (edge == ABE_LEFT) data.rc.right = data.rc.left + size;
    else data.rc.bottom = data.rc.top + size;
    SHAppBarMessage( ABM_QUERYPOS, &data );
    if (edge == ABE_LEFT) data.rc.right = data.rc.left + size;
    else data.rc.bottom = data.rc.top + size;
    SHAppBarMessage( ABM_SETPOS, &data );
    MoveWindow( hwnd, data.rc.left, data.rc.top, data.rc.right - data.rc.left, data.rc.bottom - data.rc.top, TRUE );
    bars[bar_count++] = hwnd;
    pump( 1000 );
}

static void release_bars(void)
{
    while (bar_count)
    {
        APPBARDATA data = { sizeof(data) };
        data.hWnd = bars[--bar_count];
        SHAppBarMessage( ABM_REMOVE, &data );
        DestroyWindow( data.hWnd );
    }
    pump( 1000 );
}

static void show( const char *text, HWND hwnd )
{
    WINDOWPLACEMENT p = { sizeof(p) };
    RECT r;
    GetWindowRect( hwnd, &r );
    GetWindowPlacement( hwnd, &p );
    printf( "  %-28s window %s, show %u, normal %s, min (%ld,%ld), max (%ld,%ld)\n", text, str( &r ), p.showCmd, str( &p.rcNormalPosition ),
            p.ptMinPosition.x, p.ptMinPosition.y, p.ptMaxPosition.x, p.ptMaxPosition.y );
}

static void test( const char *text )
{
    int i;

    list( text );
    for (i = 0; i < count; i++)
    {
        const RECT *m = &monitors[i].rcMonitor;
        WINDOWPLACEMENT p = { sizeof(p) }, q;
        HWND hwnd = CreateWindowExA( 0, "placement", "window", WS_OVERLAPPEDWINDOW | WS_VISIBLE, m->left + 200, m->top + 150, 400, 300, 0, 0, 0, 0 );

        printf( " on monitor %d\n", i );
        pump( 300 );
        show( "normal", hwnd );
        GetWindowPlacement( hwnd, &p );
        SetWindowPos( hwnd, 0, monitors[0].rcMonitor.left + 300, monitors[0].rcMonitor.top + 300, 0, 0, SWP_NOSIZE | SWP_NOZORDER );
        SetWindowPlacement( hwnd, &p ); pump( 300 );
        show( "moved away and set again", hwnd );
        ShowWindow( hwnd, SW_MAXIMIZE ); pump( 500 );
        show( "maximized", hwnd );
        GetWindowPlacement( hwnd, &q );
        ShowWindow( hwnd, SW_MINIMIZE ); pump( 500 );
        show( "minimized", hwnd );
        ShowWindow( hwnd, SW_RESTORE ); pump( 500 );
        ShowWindow( hwnd, SW_RESTORE ); pump( 500 );
        show( "restored", hwnd );
        SetWindowPlacement( hwnd, &q ); pump( 500 );
        show( "maximized one set again", hwnd );
        ShowWindow( hwnd, SW_RESTORE ); pump( 500 );
        SetRect( &p.rcNormalPosition, m->left + 100, m->top + 120, m->left + 500, m->top + 420 );
        SetWindowPlacement( hwnd, &p ); pump( 300 );
        show( "set to monitor + (100,120)", hwnd );
        DestroyWindow( hwnd );
        hwnd = CreateWindowExA( WS_EX_TOOLWINDOW, "placement", "tool", WS_OVERLAPPEDWINDOW | WS_VISIBLE, m->left + 200, m->top + 150, 400, 300, 0, 0, 0, 0 );
        pump( 300 );
        show( "tool window", hwnd );
        DestroyWindow( hwnd );
    }
    fflush( stdout );
}

int main( int argc, char **argv )
{
    WNDCLASSA cls = { 0 };
    int i, n;

    SetProcessDPIAware();
    cls.lpfnWndProc = proc;
    cls.lpszClassName = "placement";
    cls.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassA( &cls );
    if (argc > 1 && !strcmp( argv[1], "arrange" )) arrange();
    test( "as it is" );
    n = count;
    for (i = 0; i < n; i++)
    {
        reserve( &monitors[i].rcMonitor, ABE_LEFT, 50 );
        reserve( &monitors[i].rcMonitor, ABE_TOP, 30 );
        test( i ? "strips, one more monitor" : "strips on monitor 0" );
    }
    release_bars();
    return 0;
}
