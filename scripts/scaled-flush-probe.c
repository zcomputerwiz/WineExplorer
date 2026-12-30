/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * scaled-flush-probe SECONDS [LOG]: a window whose picture is scaled for the screen (a display mode smaller than the
 * monitor's) while the mode goes from one to another and other threads draw into the window and flush it. Each mode gives
 * the window's scaled surface another target; a flush that still used the old one faulted and left its locks taken, so the
 * program stood still for good (BGFX-36: the shell's desktop, in about one of six runs of dxgi's test).
 * Prints how often the mode was changed and PASS, or FAIL when a thread has not come on for ten seconds.
 *
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -mwindows -o scaled-flush-probe.exe scaled-flush-probe.c -lgdi32 -luser32 */
#include <windows.h>
#include <stdio.h>

#define DRAWERS 3

static HWND window;
static volatile LONG steps[DRAWERS + 1], done;

static DWORD WINAPI drawer( void *arg )
{
    LONG_PTR n = (LONG_PTR)arg;
    MSG msg;

    while (!done)
    {
        HDC dc = GetDC( window );
        RECT rect = { 10 * n, 0, 600, 440 };
        HBRUSH brush = CreateSolidBrush( RGB( 80 * n, steps[n] & 255, 40 ) );

        FillRect( dc, &rect, brush );
        DeleteObject( brush );
        ReleaseDC( window, dc );
        PeekMessageW( &msg, 0, 0, 0, PM_NOREMOVE );   /* an idle thread flushes the window surfaces */
        InterlockedIncrement( &steps[n] );
    }
    return 0;
}

static DWORD WINAPI watcher( void *arg )
{
    FILE *log = arg;
    LONG last[DRAWERS + 1] = { 0 };
    int i, still[DRAWERS + 1] = { 0 };

    while (!done)
    {
        Sleep( 500 );
        for (i = 0; i <= DRAWERS; i++)
        {
            still[i] = steps[i] == last[i] ? still[i] + 1 : 0;
            last[i] = steps[i];
            if (still[i] < 20 || done) continue;
            fprintf( log, "FAIL thread %d stands still after %ld changes of the mode\n", i, (long)steps[0] );
            fclose( log );
            ChangeDisplaySettingsW( NULL, 0 );
            TerminateProcess( GetCurrentProcess(), 1 );
        }
    }
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    DWORD end, seconds = argc > 1 ? _wtoi( argv[1] ) : 20;
    FILE *log = argc > 2 ? _wfopen( argv[2], L"w" ) : stdout;
    static const SIZE sizes[] = { { 640, 480 }, { 800, 600 }, { 1024, 768 } };
    DEVMODEW mode = { .dmSize = sizeof(mode), .dmPelsWidth = 640, .dmPelsHeight = 480, .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT };
    HANDLE threads[DRAWERS];
    LONG_PTR i;
    MSG msg;

    if (!log) return 2;
    if (ChangeDisplaySettingsW( &mode, CDS_FULLSCREEN ))
    {
        fprintf( log, "SKIP the display mode cannot be changed\n" );
        return 0;
    }
    window = CreateWindowExW( 0, L"static", L"scaled flush", WS_POPUP | WS_VISIBLE, 0, 0, 600, 440, 0, 0, 0, 0 );
    for (i = 0; i < DRAWERS; i++) threads[i] = CreateThread( NULL, 0, drawer, (void *)(i + 1), 0, NULL );
    CloseHandle( CreateThread( NULL, 0, watcher, log, 0, NULL ) );
    end = GetTickCount() + seconds * 1000;
    while ((int)(end - GetTickCount()) > 0)
    {
        mode.dmPelsWidth = sizes[steps[0] % ARRAYSIZE(sizes)].cx;
        mode.dmPelsHeight = sizes[steps[0] % ARRAYSIZE(sizes)].cy;
        ChangeDisplaySettingsW( &mode, CDS_FULLSCREEN );
        SetWindowPos( window, 0, 0, 0, 600, 440, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED );
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        InterlockedIncrement( &steps[0] );
    }
    done = 1;
    WaitForMultipleObjects( DRAWERS, threads, TRUE, 5000 );
    ChangeDisplaySettingsW( NULL, 0 );
    fprintf( log, "PASS %ld changes of the mode, %ld drawings\n", (long)steps[0], (long)(steps[1] + steps[2] + steps[3]) );
    fclose( log );
    return 0;
}
