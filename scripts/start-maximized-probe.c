/*
 * A window that starts maximized, as programs do that keep their window's place (BINT-115): made hidden, given its place
 * with SetWindowPlacement, then restored, maximized again and restored again. On every monitor, in five ways:
 *   placement: SetWindowPlacement with SW_SHOWMAXIMIZED        show: SetWindowPos, then ShowWindow( SW_SHOWMAXIMIZED )
 *   minimized: SetWindowPlacement with SW_SHOWMINIMIZED and WPF_RESTORETOMAXIMIZED, then restored to maximized
 *   visible: shown normally on the first monitor, then as "placement"    corner: as "placement", its place is the work area's corner
 * and "edge": a normal window shown with its left part off the left of the leftmost monitor.
 * After each step a line "PASS" or "FAIL" with the window's place and the one expected.
 *
 * Usage: start-maximized-probe.exe [milliseconds after each step, default 700]
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -o start-maximized-probe.exe start-maximized-probe.c -luser32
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

static HWND make_window(void)
{
    return CreateWindowExW( 0, L"start-maximized", L"start-maximized", WS_OVERLAPPEDWINDOW, 60, 60, 300, 200, 0, 0, 0, 0 );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = { .lpfnWndProc = DefWindowProcW, .lpszClassName = L"start-maximized", .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1) };
    static const char *ways[] = { "placement", "show", "minimized", "visible", "corner" };
    WINDOWPLACEMENT wp;
    RECT normal, first;
    char what[64];
    int i, way;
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
        for (way = 0; way < 5; way++)
        {
            SetRect( &normal, mi->rcWork.left + 150, mi->rcWork.top + 120, mi->rcWork.left + 550, mi->rcWork.top + 420 );
            if (way == 4) OffsetRect( &normal, -150, -120 );
            hwnd = make_window();
            if (way == 3)
            {
                ShowWindow( hwnd, SW_SHOWNORMAL );
                pump();
            }
            memset( &wp, 0, sizeof(wp) );
            wp.length = sizeof(wp);
            wp.rcNormalPosition = normal;
            OffsetRect( &wp.rcNormalPosition, mi->rcMonitor.left - mi->rcWork.left, mi->rcMonitor.top - mi->rcWork.top );
            wp.showCmd = way == 2 ? SW_SHOWMINIMIZED : SW_SHOWMAXIMIZED;
            if (way == 2) wp.flags = WPF_RESTORETOMAXIMIZED;
            if (way == 1)
            {
                SetWindowPos( hwnd, 0, normal.left, normal.top, 400, 300, SWP_NOZORDER | SWP_NOACTIVATE );
                ShowWindow( hwnd, SW_SHOWMAXIMIZED );
            }
            else SetWindowPlacement( hwnd, &wp );
            if (way == 2)
            {
                pump();
                ShowWindow( hwnd, SW_RESTORE );
            }
            sprintf( what, "monitor %d, %s, first", i, ways[way] );
            check_maximized( hwnd, what, mi );
            ShowWindow( hwnd, SW_RESTORE );
            sprintf( what, "monitor %d, %s, restored", i, ways[way] );
            check_normal( hwnd, what, &normal );
            ShowWindow( hwnd, SW_MAXIMIZE );
            sprintf( what, "monitor %d, %s, again", i, ways[way] );
            check_maximized( hwnd, what, mi );
            ShowWindow( hwnd, SW_RESTORE );
            sprintf( what, "monitor %d, %s, restored again", i, ways[way] );
            check_normal( hwnd, what, &normal );
            DestroyWindow( hwnd );
            pump();
        }
    }
    SetRect( &normal, first.left - 200, first.top + 150, first.left + 200, first.top + 450 );
    hwnd = make_window();
    SetWindowPos( hwnd, 0, normal.left, normal.top, 400, 300, SWP_NOZORDER | SWP_SHOWWINDOW );
    check_normal( hwnd, "edge", &normal );
    DestroyWindow( hwnd );
    printf( "end\n" );
    return 0;
}
