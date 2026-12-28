/*
 * wexpower: keeps the computer awake while a service asks for it
 *
 * A service of session 0, with the name of the one that does this on Windows. A backup or an installation that runs as a
 * service calls SetThreadExecutionState or PowerSetRequest, and the wineserver of session 0 knows it; the shell of the user,
 * which sends the computer to sleep, asks its own server. logind knows all sessions: this service holds its "idle" lock
 * as long as somebody in session 0 asks, and logind takes the lock back when this process ends, however that happens.
 * The shell does the same for the programs of its session (src/dlls/stobject/powerpolicy.c).
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <stdarg.h>
#include <stdio.h>

#include <windef.h>
#include <winbase.h>
#include <winsvc.h>
#include <wexhost.h>

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexpower);

#define SERVICE_NAME L"Power"
#define PAUSE        1000     /* ms; some programs ask again and again */
#define RETRY       30000     /* logind did not answer */
#define ONE_CALL   120000     /* a call without ES_CONTINUOUS starts the idle time again. The shells look for the lock every
                               * half minute while nobody uses the computer, and give the full time from then. */

static SERVICE_STATUS_HANDLE status_handle;
static HANDLE stop_event;

static void set_state( DWORD state, DWORD err )
{
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, state };

    if (state == SERVICE_RUNNING) status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    status.dwWin32ExitCode = err;
    SetServiceStatus( status_handle, &status );
}

static DWORD WINAPI handler( DWORD control, DWORD type, void *data, void *context )
{
    switch (control)
    {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        set_state( SERVICE_STOP_PENDING, NO_ERROR );
        SetEvent( stop_event );
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static DWORD run( void )
{
    WEX_EXECUTION_STATE state;
    ULONGLONG now, until = 0;
    DWORD err, wait, calls;
    HANDLE events[2];
    BOOL held = FALSE, hold;

    if ((err = WexExecutionStateGet( &state, &events[1] ))) return err;
    events[0] = stop_event;
    calls = state.system_count;
    do
    {
        now = GetTickCount64();
        if (state.system_count != calls) until = now + ONE_CALL;
        calls = state.system_count;
        /* not ES_DISPLAY_REQUIRED: session 0 has no display */
        hold = (state.state & (ES_SYSTEM_REQUIRED | ES_AWAYMODE_REQUIRED)) || now < until;
        wait = hold && now < until ? until - now : INFINITE;
        if (hold != held)
        {
            if ((err = WexIdleInhibit( hold ))) { WARN( "no lock, error %lu\n", err ); wait = min( wait, RETRY ); }
            else held = hold;
            TRACE( "state %#lx, lock %d\n", state.state, held );
        }
        if (WaitForSingleObject( stop_event, PAUSE ) == WAIT_OBJECT_0) break;
        if (WaitForMultipleObjects( 2, events, FALSE, wait ) == WAIT_OBJECT_0) break;
    }
    while (!(err = WexExecutionStateGet( &state, NULL )));
    if (held) WexIdleInhibit( FALSE );
    CloseHandle( events[1] );
    return err;
}

static void WINAPI service_main( DWORD argc, WCHAR **argv )
{
    if (!(status_handle = RegisterServiceCtrlHandlerExW( SERVICE_NAME, handler, NULL ))) return;
    set_state( SERVICE_RUNNING, NO_ERROR );
    set_state( SERVICE_STOPPED, run() );
}

int __cdecl wmain( int argc, WCHAR **argv )
{
    static const SERVICE_TABLE_ENTRYW table[] = { { (WCHAR *)SERVICE_NAME, service_main }, { NULL, NULL } };

    stop_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (StartServiceCtrlDispatcherW( table )) return 0;
    fprintf( stderr, "wexpower: a service of the system, started by the service manager\n" );
    return 1;
}
