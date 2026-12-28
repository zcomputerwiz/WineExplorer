/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * power-requests-probe.c: programs that keep the monitor or the computer awake, for x11-power-requests.sh.
 *   hold BITS SECONDS       SetThreadExecutionState( ES_CONTINUOUS | BITS ), released after the time
 *   request TYPE SECONDS    PowerSetRequest
 *   once BITS COUNT PAUSE   COUNT calls without ES_CONTINUOUS, PAUSE ms apart
 *   service BITS SECONDS    a service of its own (made, started, removed) that holds BITS; "service-once" calls once and stays
 *   account SERVICE         the account (SID) that the running service has
 * i686-w64-mingw32-gcc or x86_64-w64-mingw32-gcc -O2 -o power-requests-probe.exe power-requests-probe.c -ladvapi32
 */
#include <windows.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SERVICE_STATUS_HANDLE status_handle;
static HANDLE stop_event;
static DWORD bits;

static void report( DWORD state )
{
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, state, SERVICE_ACCEPT_STOP };
    SetServiceStatus( status_handle, &status );
}

static void WINAPI control( DWORD code )
{
    if (code == SERVICE_CONTROL_STOP) SetEvent( stop_event );
}

static void WINAPI service_main( DWORD argc, char **argv )
{
    status_handle = RegisterServiceCtrlHandlerA( "wexpowerprobe", control );
    stop_event = CreateEventA( NULL, TRUE, FALSE, NULL );
    SetThreadExecutionState( bits );
    report( SERVICE_RUNNING );
    WaitForSingleObject( stop_event, INFINITE );
    report( SERVICE_STOPPED );
}

static int run_service( DWORD seconds )
{
    char path[MAX_PATH], command[MAX_PATH + 40];
    SERVICE_STATUS status;
    SC_HANDLE manager, service;

    GetModuleFileNameA( NULL, path, sizeof(path) );
    sprintf( command, "\"%s\" run %lu", path, bits );
    manager = OpenSCManagerA( NULL, NULL, SC_MANAGER_ALL_ACCESS );
    service = CreateServiceA( manager, "wexpowerprobe", NULL, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                              SERVICE_DEMAND_START, 0, command, NULL, NULL, NULL, NULL, NULL );
    if (!service || !StartServiceA( service, 0, NULL )) { printf( "no service, error %lu\n", GetLastError() ); return 1; }
    printf( "asking\n" ); fflush( stdout );
    Sleep( seconds * 1000 );
    ControlService( service, SERVICE_CONTROL_STOP, &status );
    DeleteService( service );
    return 0;
}

static int service_account( const char *name )
{
    char buffer[256], *sid;
    SERVICE_STATUS_PROCESS status;
    SC_HANDLE service = OpenServiceA( OpenSCManagerA( NULL, NULL, SC_MANAGER_CONNECT ), name, SERVICE_QUERY_STATUS );
    HANDLE process, token;
    DWORD size;

    if (!QueryServiceStatusEx( service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &size ) ||
        !(process = OpenProcess( PROCESS_QUERY_INFORMATION, FALSE, status.dwProcessId )) ||
        !OpenProcessToken( process, TOKEN_QUERY, &token ) ||
        !GetTokenInformation( token, TokenUser, buffer, sizeof(buffer), &size ) ||
        !ConvertSidToStringSidA( ((TOKEN_USER *)buffer)->User.Sid, &sid ))
    {
        printf( "error %lu\n", GetLastError() );
        return 1;
    }
    printf( "%s\n", sid );
    return 0;
}

int main( int argc, char **argv )
{
    static const SERVICE_TABLE_ENTRYA table[] = { { (char *)"wexpowerprobe", service_main }, { NULL, NULL } };
    REASON_CONTEXT context = { POWER_REQUEST_CONTEXT_VERSION, POWER_REQUEST_CONTEXT_SIMPLE_STRING };
    HANDLE request;
    int i;

    if (argc < 3) return 2;
    if (!strcmp( argv[1], "account" )) return service_account( argv[2] );
    bits = strtoul( argv[2], NULL, 0 );
    if (!strcmp( argv[1], "run" )) return !StartServiceCtrlDispatcherA( table );
    if (!strcmp( argv[1], "service" )) { bits |= ES_CONTINUOUS; return run_service( atoi( argv[3] ) ); }
    if (!strcmp( argv[1], "service-once" )) return run_service( atoi( argv[3] ) );
    if (!strcmp( argv[1], "once" ))
    {
        for (i = 0; i < atoi( argv[3] ); i++) { if (i) Sleep( atoi( argv[4] ) ); SetThreadExecutionState( bits ); }
        return 0;
    }
    if (!strcmp( argv[1], "hold" )) SetThreadExecutionState( ES_CONTINUOUS | bits );
    else if (!strcmp( argv[1], "request" ))
    {
        context.Reason.SimpleReasonString = (WCHAR *)L"x11-power-requests.sh";
        request = PowerCreateRequest( &context );
        if (!PowerSetRequest( request, bits )) { printf( "PowerSetRequest: error %lu\n", GetLastError() ); return 1; }
    }
    printf( "asking\n" ); fflush( stdout );
    Sleep( atoi( argv[3] ) * 1000 );
    return 0;
}
