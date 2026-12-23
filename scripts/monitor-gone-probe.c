/*
 * What Windows does with windows when their monitor goes, comes back or moves (BINT-65). Needs two monitors in the layout
 * "extend"; run it on the user's desktop. It makes a normal, a maximized, a borderless full-screen and a minimized window on the
 * second monitor and one normal window at its lower right corner, then detaches that monitor, attaches it again, and puts it on
 * the other side. The first layout is restored at the end. Usage: monitor-gone-probe OUTPUT.TXT
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <stdio.h>

static FILE *out;
static HWND win[5];
static const char *names[5] = { "normal", "corner", "maximized", "fullscreen", "minimized" };

static BOOL CALLBACK put_monitor( HMONITOR monitor, HDC dc, RECT *rect, LPARAM lp )
{
    MONITORINFOEXW info;
    info.cbSize = sizeof(info);
    GetMonitorInfoW( monitor, (MONITORINFO *)&info );
    fprintf( out, "  %ls %ld,%ld-%ld,%ld work %ld,%ld-%ld,%ld\n", info.szDevice, info.rcMonitor.left, info.rcMonitor.top,
             info.rcMonitor.right, info.rcMonitor.bottom, info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom );
    return TRUE;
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

static void put( const char *when )
{
    int i;
    pump( 5000 );
    fprintf( out, "%s\n", when );
    EnumDisplayMonitors( NULL, NULL, put_monitor, 0 );
    for (i = 0; i < 5; i++)
    {
        WINDOWPLACEMENT place = { sizeof(place) };
        RECT r;
        GetWindowRect( win[i], &r );
        GetWindowPlacement( win[i], &place );
        fprintf( out, "  %-10s %ld,%ld-%ld,%ld zoomed %d iconic %d restores to %ld,%ld-%ld,%ld (workspace)\n", names[i], r.left, r.top,
                 r.right, r.bottom, !!IsZoomed( win[i] ), !!IsIconic( win[i] ), place.rcNormalPosition.left,
                 place.rcNormalPosition.top, place.rcNormalPosition.right, place.rcNormalPosition.bottom );
    }
    fflush( out );
}

static LONG set( const WCHAR *device, DEVMODEW *mode )
{
    LONG ret = ChangeDisplaySettingsExW( device, mode, NULL, CDS_UPDATEREGISTRY | CDS_NORESET, NULL );
    if (!ret) ret = ChangeDisplaySettingsExW( NULL, NULL, NULL, 0, NULL );
    fprintf( out, "change: %ld\n", ret );
    return ret;
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW cls = { .lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW( NULL ), .lpszClassName = L"monitor_gone",
                      .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1) };
    DEVMODEW second = { .dmSize = sizeof(second) }, mode;
    DISPLAY_DEVICEW device = { sizeof(device) };
    int i, x, y, w, h;

    if (argc != 2 || !(out = _wfopen( argv[1], L"w" ))) return 2;
    SetProcessDPIAware();
    for (i = 0; EnumDisplayDevicesW( NULL, i, &device, 0 ); i++)
        if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) && !(device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)) break;
    if (!EnumDisplaySettingsW( device.DeviceName, ENUM_CURRENT_SETTINGS, &second ) || GetSystemMetrics( SM_CMONITORS ) < 2)
    {
        fprintf( out, "no second monitor\n" );
        return 1;
    }
    x = second.dmPosition.x; y = second.dmPosition.y; w = second.dmPelsWidth; h = second.dmPelsHeight;
    RegisterClassW( &cls );
    for (i = 0; i < 5; i++)
        win[i] = CreateWindowExW( 0, cls.lpszClassName, L"Monitor gone", (i == 3 ? WS_POPUP : WS_OVERLAPPEDWINDOW) | WS_VISIBLE,
                                  i == 3 ? x : i == 1 ? x + w - 320 : x + 60 + 20 * i, i == 3 ? y : i == 1 ? y + h - 260 : y + 60 + 20 * i,
                                  i == 3 ? w : 300, i == 3 ? h : 200, NULL, NULL, cls.hInstance, NULL );
    ShowWindow( win[2], SW_MAXIMIZE );
    ShowWindow( win[4], SW_MINIMIZE );
    put( "start" );

    mode = second;
    mode.dmPelsWidth = mode.dmPelsHeight = 0;
    mode.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT;
    set( device.DeviceName, &mode );
    put( "second monitor detached" );
    set( device.DeviceName, &second );
    put( "attached again" );
    for (i = 0; i < 5; i++) if (i != 3) ShowWindow( win[i], SW_RESTORE );
    for (i = 0; i < 5; i++) if (i != 3) SetWindowPos( win[i], 0, x + 60 + 20 * i, y + 60 + 20 * i, 300, 200, SWP_NOZORDER );
    SetWindowPos( win[3], 0, x, y, w, h, SWP_NOZORDER );
    ShowWindow( win[2], SW_MAXIMIZE );
    ShowWindow( win[4], SW_MINIMIZE );
    put( "placed again" );
    mode = second;
    mode.dmPosition.x = x > 0 ? -w : GetSystemMetrics( SM_CXSCREEN );
    set( device.DeviceName, &mode );
    put( "second monitor on the other side" );
    set( device.DeviceName, &second );
    put( "back" );
    mode = second;
    mode.dmPelsWidth = 1024; mode.dmPelsHeight = 768;
    mode.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT;
    set( device.DeviceName, &mode );
    put( "second monitor 1024x768" );
    ShowWindow( win[2], SW_RESTORE );
    ShowWindow( win[4], SW_RESTORE );
    set( device.DeviceName, &second );
    put( "first layout" );
    fclose( out );
    return 0;
}
