/*
 * A window that x11-two-monitors.sh drives: it reads one command a line from a file and answers in another.
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <stdio.h>

static POINT click = { -99999, -99999 };

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_DESTROY) PostQuitMessage( 0 );
    if (msg == WM_LBUTTONDOWN)
    {
        click.x = (short)LOWORD( lp );
        click.y = (short)HIWORD( lp );
        ClientToScreen( hwnd, &click );
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void put_rect( FILE *f, const char *name, const RECT *r )
{
    fprintf( f, "%s %ld,%ld,%ld,%ld\n", name, r->left, r->top, r->right, r->bottom );
}

static BOOL CALLBACK put_monitor( HMONITOR monitor, HDC dc, RECT *rect, LPARAM lp )
{
    MONITORINFO info = { sizeof(info) };

    GetMonitorInfoW( monitor, &info );
    put_rect( (FILE *)lp, info.dwFlags & MONITORINFOF_PRIMARY ? "primary" : "monitor", &info.rcMonitor );
    put_rect( (FILE *)lp, info.dwFlags & MONITORINFOF_PRIMARY ? "primarywork" : "monitorwork", &info.rcWork );
    return TRUE;
}

static void report( HWND hwnd, const WCHAR *path )
{
    FILE *f = _wfopen( path, L"w" );
    HWND tray = FindWindowW( L"Shell_TrayWnd", NULL ), view = FindWindowW( L"SHELLDLL_DefView", NULL );
    DEVMODEW mode = { .dmSize = sizeof(mode) };
    DISPLAY_DEVICEW device = { sizeof(device) };
    RECT rect;
    int i;

    if (!f) return;
    GetWindowRect( hwnd, &rect );
    put_rect( f, "window", &rect );
    fprintf( f, "zoomed %d\nclick %ld,%ld\nmonitors %d\n", !!IsZoomed( hwnd ), click.x, click.y, GetSystemMetrics( SM_CMONITORS ));
    fprintf( f, "virtual %d,%d,%d,%d\n", GetSystemMetrics( SM_XVIRTUALSCREEN ), GetSystemMetrics( SM_YVIRTUALSCREEN ),
             GetSystemMetrics( SM_CXVIRTUALSCREEN ), GetSystemMetrics( SM_CYVIRTUALSCREEN ));
    EnumDisplayMonitors( NULL, NULL, put_monitor, (LPARAM)f );
    if (GetWindowRect( tray, &rect )) put_rect( f, "tray", &rect );
    if (GetWindowRect( view, &rect )) put_rect( f, "view", &rect );
    for (i = 0; EnumDisplayDevicesW( NULL, i, &device, 0 ); i++)
        if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) &&
            EnumDisplaySettingsW( device.DeviceName, ENUM_CURRENT_SETTINGS, &mode ))
            fprintf( f, "mode%d %lux%lu,%ld,%ld\n", i + 1, mode.dmPelsWidth, mode.dmPelsHeight,
                     mode.dmPosition.x, mode.dmPosition.y );
    fclose( f );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW cls = { .lpfnWndProc = proc, .hInstance = GetModuleHandleW( NULL ), .lpszClassName = L"two_monitors",
                      .hbrBackground = CreateSolidBrush( RGB( 255, 0, 255 )), .hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW ) };
    WCHAR temp[MAX_PATH];
    HWND hwnd;
    MSG msg;

    if (argc != 3) return 2;
    RegisterClassW( &cls );
    hwnd = CreateWindowExW( 0, cls.lpszClassName, L"Two monitors", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 400, 300,
                            NULL, NULL, cls.hInstance, NULL );
    for (;;)
    {
        DWORD end = GetTickCount() + 100;
        char line[100] = "";
        FILE *f;
        int x, y, w, h;

        while ((int)(end - GetTickCount()) > 0)
        {
            MsgWaitForMultipleObjects( 0, NULL, FALSE, 20, QS_ALLINPUT );
            while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
            {
                if (msg.message == WM_QUIT) return 0;
                TranslateMessage( &msg );
                DispatchMessageW( &msg );
            }
        }
        if (!(f = _wfopen( argv[1], L"r" ))) continue;
        if (!fgets( line, sizeof(line), f )) line[0] = 0;
        fclose( f );
        DeleteFileW( argv[1] );
        if (sscanf( line, "move %d %d %d %d", &x, &y, &w, &h ) == 4) SetWindowPos( hwnd, HWND_TOP, x, y, w, h, 0 );
        else if (!strncmp( line, "max", 3 )) ShowWindow( hwnd, SW_MAXIMIZE );
        else if (!strncmp( line, "normal", 6 ))
        {
            if (GetWindowLongW( hwnd, GWL_STYLE ) & WS_POPUP) SetWindowLongW( hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE );
            ShowWindow( hwnd, SW_SHOWNORMAL );
        }
        else if (!strncmp( line, "full", 4 ))
        {
            MONITORINFO info = { sizeof(info) };
            GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST ), &info );
            SetWindowLongW( hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE );
            SetWindowPos( hwnd, HWND_TOP, info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
                          info.rcMonitor.bottom - info.rcMonitor.top, SWP_FRAMECHANGED );
        }
        else if (!strncmp( line, "report", 6 ))
        {
            swprintf( temp, MAX_PATH, L"%ls.tmp", argv[2] );
            report( hwnd, temp );
            MoveFileExW( temp, argv[2], MOVEFILE_REPLACE_EXISTING );
        }
        else if (!strncmp( line, "quit", 4 )) return 0;
    }
}
