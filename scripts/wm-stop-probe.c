/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * wm-stop-probe.c: starts and stops wexhost's window manager on Wayland three times, as the shell does at its start and end.
 * A stop that takes longer than two seconds, or never returns, is a FAIL (BGFX-57). Run by wexbuild-root/wayland-wm-stop.sh. */
#include <windows.h>
#include <stdio.h>
#include "wexhost.h"

static void CALLBACK event( const WEX_WM_EVENT *e, void *context )
{
}

static DWORD CALLBACK watchdog( void *arg )
{
    Sleep( 10000 );
    printf( "FAIL the window manager does not stop\n" );
    fflush( stdout );
    TerminateProcess( GetCurrentProcess(), 1 );
    return 0;
}

int main( void )
{
    DWORD start, err, took, i;

    CreateThread( NULL, 0, watchdog, NULL, 0, NULL );
    for (i = 0; i < 3; i++)
    {
        if ((err = WexWmStartEx( WEX_WM_BACKEND_WAYLAND, 0, event, NULL )))
        {
            printf( "FAIL the window manager does not start, error %lu\n", err );
            return 1;
        }
        Sleep( 500 );   /* the reader waits for the compositor */
        start = GetTickCount();
        WexWmStop();
        took = GetTickCount() - start;
        if (took > 2000)
        {
            printf( "FAIL stop %lu took %lu ms\n", i + 1, took );
            return 1;
        }
        printf( "stop %lu: %lu ms\n", i + 1, took );
    }
    printf( "PASS\n" );
    return 0;
}
