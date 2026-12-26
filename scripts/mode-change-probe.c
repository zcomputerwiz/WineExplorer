/*
 * What windows do when the mode of the only monitor changes
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * mode-change-probe.exe [WIDTH HEIGHT [fullscreen | crash | save]]: some windows, one of them active in turn, and their rectangles
 * before, in the mode WIDTH x HEIGHT (default 1024x768) and in the first mode again. Another process changes the mode;
 * "fullscreen": with CDS_FULLSCREEN; "crash": the same, and it is ended without a way back; "save": with
 * CDS_UPDATEREGISTRY, both ways. NOMIN in the environment: no minimized windows; AWARE: SetProcessDPIAware first.
 * Windows 11 (build 26300, VirtualBox, 1024x768 to 800x600 and back, 2026-12-23), three sets with a restart before each and another order
 * in each, 24 runs at 100%, each with a full-screen window in front and with the normal one. DPI awareness, CDS_UPDATEREGISTRY,
 * minimized windows, the order and which window is in front made no difference; CDS_FULLSCREEN did in every one:
 *   without it (17 runs): the windows that cover the monitor, the maximized ones, and the popup 1 pixel larger all
 *   round get the new monitor's (work area's) size at once, one WM_SIZE each, and the same on the way back; the one
 *   with a caption gets it with its frame outside (-8 -8 808 608). The popup over the work area keeps its size. The
 *   normal window is moved so that it stays reachable, and is where it was after the way back.
 *   with CDS_FULLSCREEN (7 runs): no window is moved or resized, each gets WM_DISPLAYCHANGE only.
 *   Both ways the taskbar and the work area follow the new mode.
 * One earlier run without the flag moved nothing. It was made while the guest had several CPUs and kept freezing, and
 * has not been seen again; its cause is not known.
 * Build: x86_64-w64-mingw32-gcc -o mode-change-probe.exe mode-change-probe.c -luser32
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static struct { const char *name; DWORD style, ex; HWND hwnd; int sizes, displays; } wins[] =
{
    { "popup over the monitor", WS_POPUP },
    { "the same, topmost", WS_POPUP, WS_EX_TOPMOST },
    { "caption, over the monitor", WS_OVERLAPPEDWINDOW },
    { "popup, 1 larger all round", WS_POPUP },
    { "popup over the work area", WS_POPUP },
    { "maximized", WS_OVERLAPPEDWINDOW | WS_MAXIMIZE },
    { "maximized popup", WS_POPUP | WS_MAXIMIZE },
    { "normal, lower right", WS_OVERLAPPEDWINDOW },
    { "minimized", WS_OVERLAPPEDWINDOW },
    { "minimized from maximized", WS_OVERLAPPEDWINDOW | WS_MAXIMIZE },
};
#define COUNT ((int)(sizeof(wins) / sizeof(wins[0])))

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    int i;
    for (i = 0; i < COUNT; i++) if (wins[i].hwnd == hwnd)
    {
        if (msg == WM_SIZE) wins[i].sizes++;
        if (msg == WM_DISPLAYCHANGE) wins[i].displays++;
    }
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

static void show( const char *when )
{
    RECT work, bar = {0};
    int i;
    SystemParametersInfoA( SPI_GETWORKAREA, 0, &work, 0 );
    GetWindowRect( FindWindowA( "Shell_TrayWnd", NULL ), &bar );
    printf( "%s: screen %d x %d, work area %ld %ld %ld %ld, taskbar %ld %ld %ld %ld\n", when, GetSystemMetrics( SM_CXSCREEN ),
            GetSystemMetrics( SM_CYSCREEN ), work.left, work.top, work.right, work.bottom, bar.left, bar.top, bar.right, bar.bottom );
    for (i = 0; i < COUNT; i++)
    {
        WINDOWPLACEMENT wp = { sizeof(wp) };
        RECT r;
        if (!GetWindowRect( wins[i].hwnd, &r )) continue;
        if (i >= 8 && GetWindowPlacement( wins[i].hwnd, &wp ))   /* where it goes when it is restored */
            printf( "  (placement: show %u flags %u normal %ld %ld %ld %ld)\n", wp.showCmd, wp.flags, wp.rcNormalPosition.left,
                    wp.rcNormalPosition.top, wp.rcNormalPosition.right, wp.rcNormalPosition.bottom );
        printf( "  %-26s %ld %ld %ld %ld, WM_SIZE %d, WM_DISPLAYCHANGE %d%s\n", wins[i].name, r.left, r.top, r.right, r.bottom,
                wins[i].sizes, wins[i].displays, GetForegroundWindow() == wins[i].hwnd ? ", foreground" : "" );
        wins[i].sizes = wins[i].displays = 0;
    }
    fflush( stdout );
}

static LONG set_mode( int w, int h, DWORD flags )
{
    DEVMODEA dm = { .dmSize = sizeof(dm) };
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
    dm.dmPelsWidth = w;
    dm.dmPelsHeight = h;
    return ChangeDisplaySettingsExA( NULL, &dm, 0, flags, NULL );
}

int main( int argc, char **argv )
{
    WNDCLASSA cls = { .lpfnWndProc = proc, .hInstance = GetModuleHandleA( 0 ), .lpszClassName = "mode change probe",
                      .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1) };
    int w = argc > 2 ? atoi( argv[1] ) : 1024, h = argc > 2 ? atoi( argv[2] ) : 768, front, i;
    BOOL crash = argc > 3 && !strcmp( argv[3], "crash" ), full = crash || (argc > 3 && !strcmp( argv[3], "fullscreen" ));
    BOOL aware = getenv( "AWARE" ) && SetProcessDPIAware();
    int sw = GetSystemMetrics( SM_CXSCREEN ), sh = GetSystemMetrics( SM_CYSCREEN );
    RECT work;

    if (argc > 4)   /* the other process: the new mode, and the old one 6 seconds later */
    {
        BOOL save = !strcmp( argv[3], "save" );
        printf( "change %ld\n", set_mode( w, h, full ? CDS_FULLSCREEN : save ? CDS_UPDATEREGISTRY : 0 ));
        fflush( stdout );
        Sleep( 6000 );
        if (crash) TerminateProcess( GetCurrentProcess(), 1 );
        printf( "back %ld\n", save ? set_mode( sw, sh, CDS_UPDATEREGISTRY ) : ChangeDisplaySettingsExA( NULL, NULL, 0, 0, NULL ));
        return 0;
    }
    printf( "##### %s, %s, %s, %lu s after the start of Windows\n", argc > 3 ? argv[3] : "normal", aware ? "DPI aware" : "not DPI aware",
            getenv( "NOMIN" ) ? "none minimized" : "two minimized", GetTickCount() / 1000 );
    RegisterClassA( &cls );
    SystemParametersInfoA( SPI_GETWORKAREA, 0, &work, 0 );
    for (i = 0; i < COUNT; i++)
    {
        int x = 0, y = 0, cx = sw, cy = sh;
        if (i == 3) { x = y = -1; cx += 2; cy += 2; }
        if (i == 4) { x = work.left; y = work.top; cx = work.right - x; cy = work.bottom - y; }
        if (i == 5 || i == 6) { x = y = 50; cx = 400; cy = 300; }
        if (i == 8) { cx = 400; cy = 300; x = work.right - 440; y = work.bottom - 340; }
        if (i == 9) { x = y = 50; cx = 400; cy = 300; }
        if (i == 7) { cx = 400; cy = 300; x = work.right - 420; y = work.bottom - 320; }
        wins[i].hwnd = CreateWindowExA( wins[i].ex, cls.lpszClassName, wins[i].name, wins[i].style | WS_VISIBLE, x, y, cx, cy,
                                        0, 0, cls.hInstance, NULL );
    }
    for (i = 8; i < COUNT; i++)
        if (getenv( "NOMIN" )) DestroyWindow( wins[i].hwnd );
        else ShowWindow( wins[i].hwnd, SW_MINIMIZE );
    for (front = 0; front < 8; front += 7)   /* a full-screen window in front, then the normal one */
    {
        char cmd[MAX_PATH + 64];
        STARTUPINFOA si = { .cb = sizeof(si) };
        PROCESS_INFORMATION pi;

        SetForegroundWindow( wins[front].hwnd );
        SetWindowPos( wins[front].hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE );
        pump( 1000 );
        printf( "=== \"%s\" in front\n", wins[front].name );
        show( "before" );
        GetModuleFileNameA( NULL, cmd + 1, MAX_PATH );
        cmd[0] = '"';
        sprintf( cmd + strlen( cmd ), "\" %d %d %s child", w, h, argc > 3 ? argv[3] : "normal" );
        if (!CreateProcessA( NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi )) return 1;
        pump( 4500 );
        show( "in the new mode" );
        while (WaitForSingleObject( pi.hProcess, 0 )) pump( 100 );
        pump( 3000 );
        show( "in the first mode again" );
    }
    return 0;
}
