/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* appbar-room-probe.c: what a docked bar (SHAppBarMessage) does to the work area, to other bars and to a maximized window (BINT-113).
 * Prints one line a step, for comparing Windows with Wine. "unaware" as argument: as a program that knows nothing of the DPI. "auto": only the taskbar's own hiding, on and off again.
 * "hung": another program's maximized window takes no messages for ten seconds, and a bar docks meanwhile.
 * Its bars are gone at the end. x86_64-w64-mingw32-gcc -municode -O2 -o appbar-room-probe.exe appbar-room-probe.c -lshell32 -luser32 -lgdi32 */
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

#define CALLBACK_MSG (WM_APP + 5)
#ifndef ABM_SETSTATE
#define ABM_SETSTATE 10
#endif

static HWND bars[2], maximized;
static HMONITOR monitors[8];
static int monitor_count;
static char events[4096];

static void event( const char *format, ... )
{
    size_t length = strlen( events );
    va_list args;
    va_start( args, format );
    vsnprintf( events + length, sizeof(events) - length, format, args );
    va_end( args );
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    const char *name = hwnd == bars[0] ? "A" : hwnd == bars[1] ? "B" : "M";

    if (msg == CALLBACK_MSG) event( " %s:abn%d(%d)", name, (int)wp, (int)lp );
    if (msg == WM_SETTINGCHANGE) event( " %s:setting%#x", name, (int)wp );
    if (msg == WM_SIZE && hwnd == maximized && maximized) event( " M:size%dx%d", LOWORD(lp), HIWORD(lp) );
    if (msg == WM_DISPLAYCHANGE) event( " %s:display", name );
    if (msg == WM_TIMER) { KillTimer( hwnd, wp ); Sleep( 10000 ); return 0; }   /* "hangs" */
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    while ((int)(end - GetTickCount()) > 0)
    {
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 50, QS_ALLINPUT );
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    }
}

static BOOL CALLBACK add_monitor( HMONITOR monitor, HDC hdc, RECT *rect, LPARAM lp )
{
    if (monitor_count < 8) monitors[monitor_count++] = monitor;
    return TRUE;
}

static void report( const char *step )
{
    MONITORINFO info = { sizeof(info) };
    RECT rect;
    int i;

    pump( 700 );
    printf( "%s: work", step );
    for (i = 0; i < monitor_count; i++)
    {
        GetMonitorInfoW( monitors[i], &info );
        printf( " %ld,%ld,%ld,%ld", info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom );
    }
    GetWindowRect( maximized, &rect );
    printf( "; maximized %ld,%ld,%ld,%ld; events%s\n", rect.left, rect.top, rect.right, rect.bottom, events[0] ? events : " none" );
    events[0] = 0;
    fflush( stdout );
}

static UINT_PTR bar( const char *step, DWORD msg, HWND hwnd, UINT edge, int left, int top, int right, int bottom )
{
    APPBARDATA data = { sizeof(data) };
    UINT_PTR ret;

    data.hWnd = hwnd;
    data.uCallbackMessage = CALLBACK_MSG;
    data.uEdge = edge;
    SetRect( &data.rc, left, top, right, bottom );
    ret = SHAppBarMessage( msg, &data );
    printf( "%s: ret %d, edge %u, rect %ld,%ld,%ld,%ld\n", step, (int)ret, data.uEdge, data.rc.left, data.rc.top, data.rc.right, data.rc.bottom );
    if (msg == ABM_SETPOS && ret && hwnd)
        SetWindowPos( hwnd, 0, data.rc.left, data.rc.top, data.rc.right - data.rc.left, data.rc.bottom - data.rc.top, SWP_NOZORDER | SWP_NOACTIVATE );
    return ret;
}

static UINT_PTR hiding( const char *step, DWORD msg, HWND hwnd, UINT edge, LPARAM lp )
{
    APPBARDATA data = { sizeof(data) };
    UINT_PTR ret;

    data.hWnd = hwnd;
    data.uEdge = edge;
    data.lParam = lp;
    ret = SHAppBarMessage( msg, &data );
    if (msg == ABM_GETAUTOHIDEBAR)
        printf( "%s: edge %u: %s\n", step, edge, !ret ? "none" : (HWND)ret == bars[0] ? "A" : (HWND)ret == bars[1] ? "B" :
                (HWND)ret == FindWindowW( L"Shell_TrayWnd", NULL ) ? "the taskbar" : "another window" );
    else printf( "%s: ret %d\n", step, (int)ret );
    return ret;
}

static void taskbar( const char *step )
{
    APPBARDATA data = { sizeof(data) };
    UINT_PTR ret, state = SHAppBarMessage( ABM_GETSTATE, &data );
    RECT rect = { 0 };

    ret = SHAppBarMessage( ABM_GETTASKBARPOS, &data );
    GetWindowRect( FindWindowW( L"Shell_TrayWnd", NULL ), &rect );
    printf( "%s: state %d; place ret %d, edge %u, rect %ld,%ld,%ld,%ld, window %s; Shell_TrayWnd is at %ld,%ld,%ld,%ld\n", step, (int)state, (int)ret,
            data.uEdge, data.rc.left, data.rc.top, data.rc.right, data.rc.bottom, data.hWnd ? "given" : "none", rect.left, rect.top, rect.right, rect.bottom );
}

/* Whether the taskbar takes messages, and how long a question to the shell takes. A thread that waits in SendMessage still
 * answers what is sent to it, but takes nothing that is posted, as clicks and repaints are. WM_SETREDRAW is posted because
 * another process can see that it was taken: it only turns WS_VISIBLE off and on, nothing is painted or hidden. */
static void answers( const char *step )
{
    APPBARDATA data = { sizeof(data) };
    HWND bar = FindWindowW( L"Shell_TrayWnd", NULL );
    DWORD_PTR result;
    DWORD start = GetTickCount(), tray, question, posted;
    BOOL ok = SendMessageTimeoutW( bar, WM_NULL, 0, 0, SMTO_NORMAL, 3000, &result ) != 0, taken;

    tray = GetTickCount() - start;
    start = GetTickCount();
    if (ok) SHAppBarMessage( ABM_GETTASKBARPOS, &data );   /* waits without a limit */
    question = GetTickCount() - start;
    start = GetTickCount();
    PostMessageW( bar, WM_SETREDRAW, FALSE, 0 );
    do
    {
        pump( 10 );
        taken = !(GetWindowLongW( bar, GWL_STYLE ) & WS_VISIBLE);
        posted = GetTickCount() - start;
    } while (!taken && posted < 3000);
    PostMessageW( bar, WM_SETREDRAW, TRUE, 0 );
    printf( "%s: the taskbar answers %d, %lu ms; a question %lu ms; what is posted %d, %lu ms\n", step, ok, tray, question,
            taken, posted );
}

static BOOL start_self( const WCHAR *argument, PROCESS_INFORMATION *pi )
{
    WCHAR path[MAX_PATH], line[MAX_PATH + 20];
    STARTUPINFOW si = { sizeof(si) };

    GetModuleFileNameW( NULL, path, MAX_PATH );
    wsprintfW( line, L"\"%s\" %s", path, argument );
    fflush( stdout );
    return CreateProcessW( path, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, pi );
}

static HWND create( const WCHAR *title, DWORD style, DWORD ex_style )
{
    return CreateWindowExW( ex_style, L"AppbarRoomProbe", title, style, 100, 100, 300, 200, 0, 0, GetModuleHandleW( NULL ), NULL );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW class = { 0 };
    MONITORINFO info = { sizeof(info) };
    int l, t, r, b, i;

    if (argc < 2 || lstrcmpW( argv[1], L"unaware" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    class.lpfnWndProc = proc;
    class.hInstance = GetModuleHandleW( NULL );
    class.hbrBackground = (HBRUSH)(COLOR_HIGHLIGHT + 1);
    class.lpszClassName = L"AppbarRoomProbe";
    RegisterClassW( &class );
    EnumDisplayMonitors( 0, NULL, add_monitor, 0 );
    GetMonitorInfoW( monitors[0], &info );
    l = info.rcMonitor.left; t = info.rcMonitor.top; r = info.rcMonitor.right; b = info.rcMonitor.bottom;

    if (argc > 1 && !lstrcmpW( argv[1], L"dies" ))   /* the child: docks a bar and ends without taking it away */
    {
        bars[0] = create( L"dying bar", WS_POPUP | WS_VISIBLE, WS_EX_TOOLWINDOW );
        bar( "  child new", ABM_NEW, bars[0], 0, 0, 0, 0, 0 );
        bar( "  child set", ABM_SETPOS, bars[0], ABE_TOP, l, t, r, t + 50 );
        fflush( stdout );
        pump( 4000 );
        if (argc > 2) DestroyWindow( bars[0] );
        if (argc > 2) pump( 4000 );
        TerminateProcess( GetCurrentProcess(), 0 );
    }

    if (argc > 1 && !lstrcmpW( argv[1], L"hangs" ))   /* the other child: maximized, and takes no messages for ten seconds */
    {
        HWND hwnd = create( L"hangs", WS_OVERLAPPEDWINDOW, 0 );
        ShowWindow( hwnd, SW_SHOWMAXIMIZED );
        SetTimer( hwnd, 1, 1500, NULL );
        pump( 13000 );
        return 0;
    }

    for (i = 0; i < monitor_count; i++)
    {
        GetMonitorInfoW( monitors[i], &info );
        printf( "monitor %d: %ld,%ld,%ld,%ld%s\n", i, info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right, info.rcMonitor.bottom,
                info.dwFlags & MONITORINFOF_PRIMARY ? " primary" : "" );
    }
    maximized = create( L"maximized", WS_OVERLAPPEDWINDOW, 0 );
    ShowWindow( maximized, SW_SHOW );
    pump( 700 );
    ShowWindow( maximized, SW_SHOWMAXIMIZED );
    bars[0] = create( L"bar A", WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST );
    bars[1] = create( L"bar B", WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST );
    ShowWindow( bars[0], SW_SHOWNOACTIVATE );
    ShowWindow( bars[1], SW_SHOWNOACTIVATE );
    pump( 500 ); events[0] = 0;
    report( "1 start" ); taskbar( "1 taskbar" );
    if (argc > 1 && !lstrcmpW( argv[1], L"auto" )) goto hide;
    if (argc > 1 && !lstrcmpW( argv[1], L"hung" ))
    {
        PROCESS_INFORMATION pi;
        if (!start_self( L"hangs", &pi )) return 1;
        pump( 3000 ); events[0] = 0;
        bar( "29 new A", ABM_NEW, bars[0], 0, 0, 0, 0, 0 );
        bar( "29 set A top 40", ABM_SETPOS, bars[0], ABE_TOP, l, t, r, t + 40 ); report( "29" ); answers( "29 meanwhile" );
        bar( "30 set A top 60", ABM_SETPOS, bars[0], ABE_TOP, l, t, r, t + 60 );
        bar( "30 set A top 50", ABM_SETPOS, bars[0], ABE_TOP, l, t, r, t + 50 ); report( "30" ); answers( "30 meanwhile" );
        printf( "30 it still hangs: %d\n", WaitForSingleObject( pi.hProcess, 0 ) == WAIT_TIMEOUT );
        while (MsgWaitForMultipleObjects( 1, &pi.hProcess, FALSE, 15000, QS_ALLINPUT ) == 1) pump( 10 );
        pump( 1000 ); report( "31" );
        bar( "32 remove A", ABM_REMOVE, bars[0], 0, 0, 0, 0, 0 ); report( "32" );
        goto hide;
    }
    for (i = 0; i < 4; i++) hiding( "1 hidden bar", ABM_GETAUTOHIDEBAR, 0, i, 0 );

    bar( "2 set without new", ABM_SETPOS, bars[0], ABE_TOP, l, t, r, t + 40 ); report( "2" );
    bar( "3 new A", ABM_NEW, bars[0], 0, 0, 0, 0, 0 ); bar( "3 new A again", ABM_NEW, bars[0], 0, 0, 0, 0, 0 ); report( "3" );
    bar( "4 ask A top 40", ABM_QUERYPOS, bars[0], ABE_TOP, l, t, r, t + 40 ); report( "4" );
    bar( "5 set A top 40", ABM_SETPOS, bars[0], ABE_TOP, l, t, r, t + 40 ); report( "5" );
    bar( "6 same again", ABM_SETPOS, bars[0], ABE_TOP, l, t, r, t + 40 ); report( "6" );
    bar( "7 new B", ABM_NEW, bars[1], 0, 0, 0, 0, 0 );
    bar( "7 ask B top 30", ABM_QUERYPOS, bars[1], ABE_TOP, l, t, r, t + 30 );
    bar( "7 set B top 30", ABM_SETPOS, bars[1], ABE_TOP, l, t, r, t + 30 ); report( "7" );
    bar( "8 set A top 60", ABM_SETPOS, bars[0], ABE_TOP, l, t, r, t + 60 ); report( "8" );
    bar( "9 ask B left 80", ABM_QUERYPOS, bars[1], ABE_LEFT, l, t, l + 80, b );
    bar( "9 set B left 80", ABM_SETPOS, bars[1], ABE_LEFT, l, t, l + 80, b ); report( "9" );
    bar( "10 ask A left 50, after B", ABM_QUERYPOS, bars[0], ABE_LEFT, l, t, l + 50, b );
    bar( "11 ask A bottom 40", ABM_QUERYPOS, bars[0], ABE_BOTTOM, l, b - 40, r, b );
    bar( "11 set A bottom 40", ABM_SETPOS, bars[0], ABE_BOTTOM, l, b - 40, r, b ); report( "11" );
    bar( "12 set A top, 100 from the edge", ABM_SETPOS, bars[0], ABE_TOP, l, t + 100, r, t + 140 ); report( "12" );
    bar( "13 set A top, half as wide", ABM_SETPOS, bars[0], ABE_TOP, l, t, (l + r) / 2, t + 40 ); report( "13" );
    ShowWindow( bars[0], SW_HIDE ); report( "14 A hidden" );
    ShowWindow( bars[0], SW_SHOWNOACTIVATE ); report( "14 A shown" );
    SetWindowPos( bars[0], 0, l + 200, t + 200, 100, 100, SWP_NOZORDER | SWP_NOACTIVATE ); report( "15 A's window elsewhere" );
    bar( "16 window moved", ABM_WINDOWPOSCHANGED, bars[0], 0, 0, 0, 0, 0 ); bar( "16 activate", ABM_ACTIVATE, bars[0], 0, 0, 0, 0, 0 ); report( "16" );
    bar( "17 set A top empty", ABM_SETPOS, bars[0], ABE_TOP, l, t, r, t ); report( "17" );
    bar( "18 set A edge 7", ABM_SETPOS, bars[0], 7, l, t, r, t + 40 ); report( "18" );
    for (i = 1; i < monitor_count; i++)
    {
        GetMonitorInfoW( monitors[i], &info );
        bar( "19 set A top 40 on the other monitor", ABM_SETPOS, bars[0], ABE_TOP, info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right, info.rcMonitor.top + 40 );
        report( "19" );
    }
    bar( "20 remove A", ABM_REMOVE, bars[0], 0, 0, 0, 0, 0 ); report( "20" );
    bar( "20 remove A again", ABM_REMOVE, bars[0], 0, 0, 0, 0, 0 );
    bar( "21 remove B", ABM_REMOVE, bars[1], 0, 0, 0, 0, 0 ); report( "21" );

    bar( "22 new A", ABM_NEW, bars[0], 0, 0, 0, 0, 0 ); bar( "22 new B", ABM_NEW, bars[1], 0, 0, 0, 0, 0 );
    hiding( "22 A hides left", ABM_SETAUTOHIDEBAR, bars[0], ABE_LEFT, TRUE );
    hiding( "22 B hides left", ABM_SETAUTOHIDEBAR, bars[1], ABE_LEFT, TRUE );
    hiding( "22 B hides bottom", ABM_SETAUTOHIDEBAR, bars[1], ABE_BOTTOM, TRUE );
    for (i = 0; i < 4; i++) hiding( "22 hidden bar", ABM_GETAUTOHIDEBAR, 0, i, 0 );
    hiding( "22 B gives up", ABM_SETAUTOHIDEBAR, bars[1], ABE_BOTTOM, FALSE );   /* Windows keeps it for a window that is gone */
    hiding( "23 B gives up A's", ABM_SETAUTOHIDEBAR, bars[1], ABE_LEFT, FALSE ); hiding( "23 hidden bar", ABM_GETAUTOHIDEBAR, 0, ABE_LEFT, 0 );
    hiding( "23 A gives up", ABM_SETAUTOHIDEBAR, bars[0], ABE_LEFT, FALSE ); hiding( "23 hidden bar", ABM_GETAUTOHIDEBAR, 0, ABE_LEFT, 0 );
    hiding( "24 A hides left", ABM_SETAUTOHIDEBAR, bars[0], ABE_LEFT, TRUE );
    bar( "24 remove A", ABM_REMOVE, bars[0], 0, 0, 0, 0, 0 ); hiding( "24 hidden bar", ABM_GETAUTOHIDEBAR, 0, ABE_LEFT, 0 );
    hiding( "24 A hides without new", ABM_SETAUTOHIDEBAR, bars[0], ABE_RIGHT, TRUE ); hiding( "24 hidden bar", ABM_GETAUTOHIDEBAR, 0, ABE_RIGHT, 0 );
    hiding( "24 A gives up", ABM_SETAUTOHIDEBAR, bars[0], ABE_RIGHT, FALSE );
    bar( "24 remove B", ABM_REMOVE, bars[1], 0, 0, 0, 0, 0 ); report( "24" );

    for (i = 0; i < 2; i++)
    {
        WCHAR path[MAX_PATH], line[MAX_PATH + 20];
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        GetModuleFileNameW( NULL, path, MAX_PATH );
        wsprintfW( line, L"\"%s\" dies%s", path, i ? L" destroyed" : L"" );
        fflush( stdout );
        if (!CreateProcessW( path, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi )) { printf( "no child\n" ); break; }
        pump( 1500 );
        report( i ? "26 the child's bar" : "25 the child's bar" );
        if (i) { pump( 3000 ); report( "26 its window destroyed" ); }
        while (MsgWaitForMultipleObjects( 1, &pi.hProcess, FALSE, 10000, QS_ALLINPUT ) == 1) pump( 10 );
        report( i ? "26 the child gone" : "25 the child gone" );
        pump( 3000 );
        report( i ? "26 three seconds later" : "25 three seconds later" );
        bar( "  new A", ABM_NEW, bars[0], 0, 0, 0, 0, 0 ); report( "  after a new bar" );
        bar( "  ask A top 40", ABM_QUERYPOS, bars[0], ABE_TOP, l, t, r, t + 40 ); report( "  after a question" );
        bar( "  set A top 40", ABM_SETPOS, bars[0], ABE_TOP, l, t, r, t + 40 ); report( "  after a set" );
        bar( "  remove A", ABM_REMOVE, bars[0], 0, 0, 0, 0, 0 ); report( "  after the removal" );
    }

hide:
    if (argc > 1 && !lstrcmpW( argv[1], L"auto" ))
    {
        APPBARDATA data = { sizeof(data) };
        UINT_PTR old = SHAppBarMessage( ABM_GETSTATE, &data );
        data.hWnd = FindWindowW( L"Shell_TrayWnd", NULL );
        data.lParam = ABS_AUTOHIDE;
        printf( "27 taskbar hides: ret %d\n", (int)SHAppBarMessage( ABM_SETSTATE, &data ) ); pump( 2000 );
        report( "27" ); taskbar( "27 taskbar" ); hiding( "27 hidden bar", ABM_GETAUTOHIDEBAR, 0, ABE_BOTTOM, 0 );
        data.lParam = old;
        printf( "28 as before: ret %d\n", (int)SHAppBarMessage( ABM_SETSTATE, &data ) ); pump( 2000 );
        report( "28" ); taskbar( "28 taskbar" );
    }
    DestroyWindow( bars[0] ); DestroyWindow( bars[1] ); DestroyWindow( maximized );
    printf( "end\n" );
    return 0;
}
