/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * A service that takes long to answer the service manager, for scripts/service-slow-check.sh:
 *   service-slow-probe.exe start NAME SECONDS   makes the service NAME, whose program waits SECONDS before it calls
 *                                               StartServiceCtrlDispatcher, starts it and deletes it again
 *   service-slow-probe.exe service SECONDS      the service's program
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static SERVICE_STATUS_HANDLE handle;
static HANDLE stop;

static void report( DWORD state )
{
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, state, state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP : 0 };
    SetServiceStatus( handle, &status );
}

static void WINAPI control( DWORD code )
{
    if (code == SERVICE_CONTROL_STOP) SetEvent( stop );
}

static void WINAPI service_main( DWORD argc, char **argv )
{
    stop = CreateEventW( NULL, TRUE, FALSE, NULL );
    handle = RegisterServiceCtrlHandlerA( argv[0], control );
    report( SERVICE_RUNNING );
    WaitForSingleObject( stop, INFINITE );
    report( SERVICE_STOPPED );
}

int main( int argc, char **argv )
{
    SERVICE_TABLE_ENTRYA table[] = { { (char *)"", service_main }, { NULL, NULL } };
    char path[MAX_PATH], command[MAX_PATH + 64];
    SC_HANDLE manager, service;
    SERVICE_STATUS status;
    DWORD start, err = 0;

    if (argc == 3 && !strcmp( argv[1], "service" ))
    {
        Sleep( 1000 * atoi( argv[2] ) );
        return !StartServiceCtrlDispatcherA( table );
    }
    if (argc != 4) return 2;
    GetModuleFileNameA( NULL, path, sizeof(path) );
    snprintf( command, sizeof(command), "\"%s\" service %s", path, argv[3] );
    manager = OpenSCManagerA( NULL, NULL, SC_MANAGER_ALL_ACCESS );
    service = CreateServiceA( manager, argv[2], argv[2], SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                              SERVICE_ERROR_NORMAL, command, NULL, NULL, NULL, NULL, NULL );
    if (!service)
    {
        printf( "no service: error %lu\n", GetLastError() );
        return 1;
    }
    start = GetTickCount();
    if (!StartServiceA( service, 0, NULL )) err = GetLastError();
    printf( "%s: error %lu after %lu ms\n", argv[2], err, GetTickCount() - start );
    ControlService( service, SERVICE_CONTROL_STOP, &status );
    DeleteService( service );
    return 0;
}
