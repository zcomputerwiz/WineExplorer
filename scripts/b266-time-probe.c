/*
 * B266 probe: message times against GetTickCount after the process's first X event was handled late.
 *
 * winex11's EVENT_x11_time_to_win32_time learns its X-to-Win32 clock offset from the first X event of a process.
 * If that event is handled 10 s or more after it happened (the shell at boot), the old code never corrected the
 * offset: every later message time ran ahead of GetTickCount by the lateness.
 *
 * The probe shows a window, does not pump messages for LATE seconds (default 20), then pumps for 12 s and
 * prints, for each mouse message, "msg ID time=GetMessageTime tick=GetTickCount skew=time-tick". A click made
 * while it sleeps is the late first event (scripts/b266-time-probe.sh does both clicks). With the fix the later
 * messages' skew is near 0; without it, near +LATE seconds.
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * x86_64-w64-mingw32-gcc -O2 -o b266-time-probe.exe b266-time-probe.c -luser32
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_MOUSEMOVE)
    {
        LONG t = GetMessageTime();
        DWORD tick = GetTickCount();
        if (msg != WM_MOUSEMOVE)
            printf( "msg 0x%04x time=%lu tick=%lu skew=%ld ms\n", msg, (unsigned long)t, (unsigned long)tick,
                    (long)((DWORD)t - tick) );
    }
    return DefWindowProcA( hwnd, msg, wp, lp );
}

int main( int argc, char **argv )
{
    int late = argc > 1 ? atoi( argv[1] ) : 20;
    WNDCLASSA wc = { 0 };
    HWND hwnd;
    MSG msg;
    DWORD end;

    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA( NULL );
    wc.lpszClassName = "b266probe";
    wc.hCursor = LoadCursorA( NULL, (LPCSTR)IDC_ARROW );
    RegisterClassA( &wc );
    hwnd = CreateWindowA( "b266probe", "b266", WS_POPUP | WS_VISIBLE, 100, 100, 200, 200, NULL, NULL, wc.hInstance, NULL );
    /* one pump so the window is mapped, then nothing for LATE seconds */
    while (PeekMessageA( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
    printf( "ready, not pumping for %d s\n", late );
    fflush( stdout );
    Sleep( late * 1000 );
    printf( "pumping\n" );
    fflush( stdout );
    end = GetTickCount() + 12000;
    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageA( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
        Sleep( 10 );
    }
    printf( "done\n" );
    return 0;
}
