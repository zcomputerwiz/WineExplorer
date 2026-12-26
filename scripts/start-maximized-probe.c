/*
 * A window that starts maximized, as programs do that keep their window's place (BINT-115): made hidden, given its place
 * with SetWindowPlacement, then restored, maximized again and restored again. On every monitor, in seven ways:
 *   placement: SetWindowPlacement with SW_SHOWMAXIMIZED        show: SetWindowPos, then ShowWindow( SW_SHOWMAXIMIZED )
 *   minimized: SetWindowPlacement with SW_SHOWMINIMIZED and WPF_RESTORETOMAXIMIZED, then restored to maximized
 *   visible: shown normally on the first monitor, then as "placement"    corner: as "placement", its place is the work area's corner
 *   at once: visible on the first monitor and minimized, its place set to this one, then to maximized and to normal without a pause
 *   twice: visible and maximized on the first monitor, restored, and at once as "placement"
 * "by itself": a visible window made maximized there and normal again with its style and place, without a pause;
 * "across": its corner is on the monitor at the left; shown and maximized before it has painted;
 * and "edge": a normal window shown with its left part off the left of the leftmost monitor.
 * "moved": a maximized window moved to this monitor and back (BINT-118); for the lines "look N" the script takes a picture;
 * "place": a maximized window given a place on this monitor stays where it is and is restored to that place.
 * After each step a line "PASS" or "FAIL" with the window's place and the one expected.
 *
 * Usage: start-maximized-probe.exe [milliseconds after each step, default 700]
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -o start-maximized-probe.exe start-maximized-probe.c -luser32 -lgdi32
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static MONITORINFO monitors[8];
static int count;
static DWORD delay = 700;

static BOOL CALLBACK add_monitor( HMONITOR monitor, HDC hdc, RECT *rect, LPARAM lparam )
{
    monitors[count].cbSize = sizeof(monitors[0]);
    GetMonitorInfoW( monitor, &monitors[count] );
    return ++count < 8;
}

static void pump(void)
{
    DWORD end = GetTickCount() + delay;
    MSG msg;

    for (; (int)(end - GetTickCount()) > 0; Sleep( 10 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
}

/* a maximized window covers the work area and may have its frame outside; its size is that of its own monitor */
static void check_maximized( HWND hwnd, const char *what, const MONITORINFO *mi )
{
    RECT rect, want = mi->rcWork, client;
    BOOL ok;

    pump();
    GetWindowRect( hwnd, &rect );
    client = rect;
    InflateRect( &client, -GetSystemMetrics( SM_CXSIZEFRAME ) * 2, -GetSystemMetrics( SM_CYSIZEFRAME ) * 2 );
    ok = IsZoomed( hwnd ) && rect.left <= want.left && rect.top <= want.top && rect.right >= want.right && rect.bottom >= want.bottom &&
         client.left >= want.left && client.right <= want.right && client.bottom <= want.bottom;
    printf( "%s %s: maximized %ld,%ld-%ld,%ld, work area %ld,%ld-%ld,%ld\n", ok ? "PASS" : "FAIL", what, rect.left, rect.top,
            rect.right, rect.bottom, want.left, want.top, want.right, want.bottom );
}

static void check_normal( HWND hwnd, const char *what, const RECT *want )
{
    RECT rect;

    pump();
    GetWindowRect( hwnd, &rect );
    printf( "%s %s: %ld,%ld-%ld,%ld, expected %ld,%ld-%ld,%ld\n", !IsZoomed( hwnd ) && EqualRect( &rect, want ) ? "PASS" : "FAIL", what,
            rect.left, rect.top, rect.right, rect.bottom, want->left, want->top, want->right, want->bottom );
}

static int moved, strayed;
static const RECT *home;   /* where the window has to stay from now on */

static LRESULT CALLBACK window_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    RECT rect;

    if (msg == WM_WINDOWPOSCHANGED)
    {
        moved++;
        if (home && GetWindowRect( hwnd, &rect ) && !EqualRect( &rect, home )) strayed++;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static HWND make_window(void)
{
    return CreateWindowExW( 0, L"start-maximized", L"start-maximized", WS_OVERLAPPEDWINDOW, 60, 60, 300, 200, 0, 0, 0, 0 );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = { .lpfnWndProc = window_proc, .lpszClassName = L"start-maximized", .hbrBackground = CreateSolidBrush( RGB(200,0,0) ) };
    static const char *ways[] = { "placement", "show", "minimized", "visible", "corner", "at once", "twice" };
    WINDOWPLACEMENT wp;
    RECT normal, first, max;
    POINT corner;
    char what[64];
    int i, n, way;
    HWND hwnd;

    if (argc > 1) delay = _wtoi( argv[1] );
    setvbuf( stdout, NULL, _IONBF, 0 );
    SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    RegisterClassW( &wc );
    EnumDisplayMonitors( 0, NULL, add_monitor, 0 );
    first = monitors[0].rcMonitor;
    for (i = 0; i < count; i++)
    {
        const MONITORINFO *mi = &monitors[i];

        if (mi->rcMonitor.left < first.left) first = mi->rcMonitor;
        for (way = 0; way < 7; way++)
        {
            SetRect( &normal, mi->rcWork.left + 150, mi->rcWork.top + 120, mi->rcWork.left + 550, mi->rcWork.top + 420 );
            if (way == 4) OffsetRect( &normal, -150, -120 );
            hwnd = make_window();
            if (way == 3 || way >= 5)
            {
                ShowWindow( hwnd, SW_SHOWNORMAL );
                pump();
            }
            if (way == 6)   /* the compositor still waits for the window's restored size when it is maximized elsewhere */
            {
                ShowWindow( hwnd, SW_MAXIMIZE );
                pump();
                ShowWindow( hwnd, SW_RESTORE );
            }
            if (way == 5)
            {
                ShowWindow( hwnd, SW_MINIMIZE );
                pump();
            }
            memset( &wp, 0, sizeof(wp) );
            wp.length = sizeof(wp);
            wp.rcNormalPosition = normal;
            OffsetRect( &wp.rcNormalPosition, mi->rcMonitor.left - mi->rcWork.left, mi->rcMonitor.top - mi->rcWork.top );
            wp.showCmd = way == 2 || way == 5 ? SW_SHOWMINIMIZED : SW_SHOWMAXIMIZED;
            if (way == 2 || way == 5) wp.flags = WPF_RESTORETOMAXIMIZED;
            if (way == 1)
            {
                SetWindowPos( hwnd, 0, normal.left, normal.top, 400, 300, SWP_NOZORDER | SWP_NOACTIVATE );
                ShowWindow( hwnd, SW_SHOWMAXIMIZED );
            }
            else SetWindowPlacement( hwnd, &wp );
            if (way == 2 || way == 5)
            {
                pump();
                moved = 0;
                ShowWindow( hwnd, SW_RESTORE );
            }
            sprintf( what, "monitor %d, %s, first", i, ways[way] );
            if (way != 5) check_maximized( hwnd, what, mi );   /* else restored before anybody has seen it maximized */
            ShowWindow( hwnd, SW_RESTORE );
            sprintf( what, "monitor %d, %s, restored", i, ways[way] );
            check_normal( hwnd, what, &normal );
            if (way == 5)
            {
                int before = moved;
                pump();
                printf( "%s monitor %d, %s, at rest: %d moves, %d until then\n", moved == before ? "PASS" : "FAIL", i, ways[way],
                        moved - before, before );
            }
            ShowWindow( hwnd, SW_MAXIMIZE );
            sprintf( what, "monitor %d, %s, again", i, ways[way] );
            check_maximized( hwnd, what, mi );
            ShowWindow( hwnd, SW_RESTORE );
            sprintf( what, "monitor %d, %s, restored again", i, ways[way] );
            check_normal( hwnd, what, &normal );
            DestroyWindow( hwnd );
            pump();
        }
        if (i)
        {
            /* A program that maximizes its visible window on this monitor by itself, style and place in one step, and takes it
             * back at once: the compositor's answer to the first comes when the window is back on the first monitor. */
            hwnd = make_window();
            GetWindowRect( hwnd, &normal );
            ShowWindow( hwnd, SW_SHOWNORMAL );
            pump();
            printf( "busy\n" );   /* the script stops the compositor for two seconds now, as if it was busy */
            Sleep( 700 );
            SetWindowLongW( hwnd, GWL_STYLE, GetWindowLongW( hwnd, GWL_STYLE ) | WS_MAXIMIZE );
            SetWindowPos( hwnd, 0, mi->rcWork.left, mi->rcWork.top, mi->rcWork.right - mi->rcWork.left,
                          mi->rcWork.bottom - mi->rcWork.top, SWP_NOZORDER | SWP_FRAMECHANGED );
            SetWindowLongW( hwnd, GWL_STYLE, GetWindowLongW( hwnd, GWL_STYLE ) & ~WS_MAXIMIZE );
            SetWindowPos( hwnd, 0, normal.left, normal.top, 300, 200, SWP_NOZORDER | SWP_FRAMECHANGED );
            home = &normal;
            strayed = 0;
            for (n = 0; n < 4; n++) pump();
            sprintf( what, "monitor %d, by itself, back", i );
            check_normal( hwnd, what, &normal );
            home = NULL;
            printf( "%s monitor %d, by itself, stays: %d times elsewhere\n", strayed ? "FAIL" : "PASS", i, strayed );
            DestroyWindow( hwnd );
            pump();
        }
        if (i)
        {
            hwnd = make_window();
            GetWindowRect( hwnd, &normal );
            ShowWindow( hwnd, SW_SHOWMAXIMIZED );
            pump();
            GetWindowRect( hwnd, &max );
            SetWindowPos( hwnd, 0, mi->rcWork.left + max.left - monitors[0].rcWork.left, mi->rcWork.top + max.top - monitors[0].rcWork.top,
                          mi->rcWork.right - mi->rcWork.left + max.right - max.left - monitors[0].rcWork.right + monitors[0].rcWork.left,
                          mi->rcWork.bottom - mi->rcWork.top + max.bottom - max.top - monitors[0].rcWork.bottom + monitors[0].rcWork.top,
                          SWP_NOZORDER | SWP_NOACTIVATE );
            sprintf( what, "monitor %d, moved, there", i );
            check_maximized( hwnd, what, mi );
            printf( "look %d\n", i );
            for (n = 0; n < 4; n++) pump();
            SetWindowPos( hwnd, 0, max.left, max.top, max.right - max.left, max.bottom - max.top, SWP_NOZORDER | SWP_NOACTIVATE );
            sprintf( what, "monitor %d, moved, back", i );
            check_maximized( hwnd, what, &monitors[0] );
            printf( "look 0\n" );
            for (n = 0; n < 4; n++) pump();

            memset( &wp, 0, sizeof(wp) );   /* the maximized position is 0,0 then, which is not where the window is */
            wp.length = sizeof(wp);
            wp.showCmd = SW_SHOWMAXIMIZED;
            SetRect( &wp.rcNormalPosition, mi->rcWork.left + 150, mi->rcWork.top + 120, mi->rcWork.left + 550, mi->rcWork.top + 420 );
            SetWindowPlacement( hwnd, &wp );
            pump();
            GetWindowRect( hwnd, &normal );
            printf( "%s monitor %d, place, stays: %ld,%ld-%ld,%ld, expected %ld,%ld-%ld,%ld\n", EqualRect( &normal, &max ) ? "PASS" : "FAIL", i,
                    normal.left, normal.top, normal.right, normal.bottom, max.left, max.top, max.right, max.bottom );
            ShowWindow( hwnd, SW_RESTORE );
            sprintf( what, "monitor %d, place, restored", i );
            normal = wp.rcNormalPosition;
            OffsetRect( &normal, mi->rcWork.left - mi->rcMonitor.left, mi->rcWork.top - mi->rcMonitor.top );
            check_normal( hwnd, what, &normal );
            DestroyWindow( hwnd );
            pump();
        }
        /* Its corner on the monitor at the left, most of it on this one; shown and maximized before it has painted. */
        SetRect( &normal, mi->rcMonitor.left - 100, mi->rcWork.top + 120, mi->rcMonitor.left + 300, mi->rcWork.top + 420 );
        corner.x = normal.left;
        corner.y = normal.top;
        if (!MonitorFromPoint( corner, MONITOR_DEFAULTTONULL )) continue;
        hwnd = make_window();
        SetWindowPos( hwnd, 0, normal.left, normal.top, 400, 300, SWP_NOZORDER | SWP_NOACTIVATE );
        ShowWindow( hwnd, SW_SHOWNORMAL );
        ShowWindow( hwnd, SW_MAXIMIZE );
        sprintf( what, "monitor %d, across, first", i );
        check_maximized( hwnd, what, mi );
        ShowWindow( hwnd, SW_RESTORE );
        sprintf( what, "monitor %d, across, restored", i );
        check_normal( hwnd, what, &normal );
        DestroyWindow( hwnd );
        pump();
    }
    SetRect( &normal, first.left - 200, first.top + 150, first.left + 200, first.top + 450 );
    hwnd = make_window();
    SetWindowPos( hwnd, 0, normal.left, normal.top, 400, 300, SWP_NOZORDER | SWP_SHOWWINDOW );
    check_normal( hwnd, "edge", &normal );
    DestroyWindow( hwnd );
    printf( "end\n" );
    return 0;
}
