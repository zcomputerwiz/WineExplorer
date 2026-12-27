/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * What StartService does while another service starts, and in a service that is itself starting. For Windows and for Wine
 * (scripts/service-start-order-check.sh). Its services are named WexProbe...; no other service is touched.
 *
 *   service-start-order-probe.exe run       as an administrator: installs its services, runs the cases, prints for each
 *                                           StartService its error and time, and removes the services again (1 to 6 minutes)
 *   ... clean                               removes what an interrupted "run" left behind
 *   ... install NAME demand|auto|delayed|restart MODE SECONDS [OTHER]      ... start NAME      ... disable NAME      ... remove NAME
 *                                           ("restart": on demand, and again after a failure, without a delay)
 *   ... delete NAME                         only marks it for delete, in whatever state     ... state NAME
 *   ... notify NAME                         waits up to 20 seconds until a stopped service is reported as stopped again
 *   ... service MODE SECONDS [OTHER]        the services' program
 * MODE, what the service does in its start:
 *   dispatcher   waits SECONDS before StartServiceCtrlDispatcher
 *   main         waits SECONDS in ServiceMain before its first SetServiceStatus
 *   pending      reports SERVICE_START_PENDING, waits SECONDS, reports SERVICE_RUNNING
 *   nested-dispatcher, nested-main, nested-pending, nested-running      starts the service OTHER at that place, in the
 *                same thread (nested-running: after SERVICE_RUNNING), and writes the result to service-start-order.txt
 *                beside the program
 *   helper-dispatcher, helper-main, helper-pending      the same, but a program of its own starts OTHER, and it waits for that
 *                program (a minute and a half at most)
 *   named        as dispatcher, notes its begin, and says if the service that it runs is not OTHER
 *   exit         ends SECONDS after ServiceMain begins, without a word to the service manager
 *   wrapped      a program that it starts with an environment without Wine's variable is the service
 *   thief        takes the name of the latest service's pipe from Wine's registry, orphan has only no name in its
 *                environment: neither may become a service, when a service manager did not start it
 *   child        SECONDS after SERVICE_RUNNING, starts itself as "orphan", with its own environment
 *   launch       starts "service-start-order-probe.exe OTHER... note" and does not wait for it
 * For the check in Wine: ... wait SECONDS; ... second (runs a second services.exe and says how long it stayed)
 *
 * Build: x86_64-w64-mingw32-gcc -O2 -o service-start-order-probe.exe service-start-order-probe.c -ladvapi32
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static const char *mode, *other = "";
static DWORD seconds, program_start;
static SERVICE_STATUS_HANDLE status_handle;
static HANDLE stop_event;
static char program[MAX_PATH], results[MAX_PATH];

static void note( const char *format, ... )
{
    char line[512];
    va_list args;
    DWORD written;
    HANDLE file;

    va_start( args, format );
    vsnprintf( line, sizeof(line) - 2, format, args );
    va_end( args );
    strcat( line, "\r\n" );
    file = CreateFileA( results, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return;
    WriteFile( file, line, strlen( line ), &written, NULL );
    CloseHandle( file );
}

/* the error of StartService, and how long it took */
static DWORD start_service( const char *name, DWORD *ms )
{
    SC_HANDLE manager = OpenSCManagerA( NULL, NULL, SC_MANAGER_CONNECT );
    SC_HANDLE service = OpenServiceA( manager, name, SERVICE_START );
    DWORD start = GetTickCount(), err = 0;

    if (!service || !StartServiceA( service, 0, NULL )) err = GetLastError();
    *ms = GetTickCount() - start;
    CloseServiceHandle( service );
    CloseServiceHandle( manager );
    return err;
}

/* ---- the services' program */

static void report( DWORD state )
{
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, state, state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP : 0 };

    if (state == SERVICE_START_PENDING) status.dwWaitHint = 60000;
    SetServiceStatus( status_handle, &status );
}

static void at( const char *place )
{
    char nested[64];
    DWORD err, ms;

    if (!strcmp( mode, place )) Sleep( 1000 * seconds );
    snprintf( nested, sizeof(nested), "helper-%s", place );
    if (!strcmp( mode, nested ))
    {
        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        char command[2 * MAX_PATH];

        note( "%s: the helper begins", mode );
        snprintf( command, sizeof(command), "\"%s\" start %s now", program, other );
        ms = GetTickCount();
        if (!CreateProcessA( NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return;
        err = WaitForSingleObject( pi.hProcess, 90000 );
        note( "%s: the service goes on after %lu ms%s", mode, GetTickCount() - ms, err ? ", the helper has not ended" : "" );
        return;
    }
    snprintf( nested, sizeof(nested), "nested-%s", place );
    if (strcmp( mode, nested )) return;
    note( "%s: StartService(%s) begins", mode, other );
    err = start_service( other, &ms );
    note( "%s: StartService(%s): error %lu after %lu ms", mode, other, err, ms );
}

static void WINAPI control( DWORD code )
{
    if (code == SERVICE_CONTROL_STOP) SetEvent( stop_event );
}

static void WINAPI service_main( DWORD argc, char **argv )
{
    if (!strcmp( mode, "named" )) note( "%s runs%s", other, strcmp( argv[0], other ) ? " as another service" : "" );
    if (!strcmp( mode, "thief" ) || !strcmp( mode, "orphan" )) note( "%s runs as another service: %s", other, argv[0] );
    if (!strcmp( mode, "exit" ))
    {
        note( "exit" );
        Sleep( 1000 * seconds );
        ExitProcess( 3 );
    }
    stop_event = CreateEventA( NULL, TRUE, FALSE, NULL );
    status_handle = RegisterServiceCtrlHandlerA( argv[0], control );
    at( "main" );
    report( SERVICE_START_PENDING );
    at( "pending" );
    report( SERVICE_RUNNING );
    at( "running" );
    if (!strcmp( mode, "child" ))
    {
        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        char command[2 * MAX_PATH];

        Sleep( 1000 * seconds );
        snprintf( command, sizeof(command), "\"%s\" service orphan 0 child", program );
        CreateProcessA( NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
    }
    WaitForSingleObject( stop_event, INFINITE );
    report( SERVICE_STOPPED );
}

static int service_program( void )
{
    SERVICE_TABLE_ENTRYA table[] = { { (char *)"", service_main }, { NULL, NULL } };

    if (!strcmp( mode, "launch" ))
    {
        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        char command[2 * MAX_PATH];

        snprintf( command, sizeof(command), "\"%s\" %s %s note", program, strcmp( other, "second" ) ? "start" : "", other );
        CreateProcessA( NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
    }
    if (!strcmp( mode, "wrapped" ))
    {
        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        char command[2 * MAX_PATH];

        SetEnvironmentVariableA( "WINESERVICEPIPE", NULL );
        snprintf( command, sizeof(command), "\"%s\" service dispatcher 0", program );
        if (!CreateProcessA( NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return 1;
        WaitForSingleObject( pi.hProcess, INFINITE );
        return 0;
    }
    if (!strcmp( mode, "thief" ) || !strcmp( mode, "orphan" ))
    {
        char name[64];
        DWORD number = 0, size = sizeof(number), start = GetTickCount(), err;

        if (GetEnvironmentVariableA( "WINESERVICEPIPE", name, sizeof(name) )) note( "%s has the name of a pipe: %s", other, name );
        RegGetValueA( HKEY_LOCAL_MACHINE, "System\\CurrentControlSet\\Control\\ServiceCurrent", NULL, RRF_RT_REG_DWORD, NULL, &number, &size );
        snprintf( name, sizeof(name), "\\\\.\\pipe\\net\\NtControlPipe%lu", number );
        if (!strcmp( mode, "thief" )) SetEnvironmentVariableA( "WINESERVICEPIPE", name );
        err = StartServiceCtrlDispatcherA( table ) ? 0 : GetLastError();
        note( "%s: error %lu after %lu ms", other, err, GetTickCount() - start );
        return 0;
    }
    if (!strcmp( mode, "named" ))
    {
        note( "%s begins", other );
        Sleep( 1000 * seconds );
    }
    at( "dispatcher" );
    return !StartServiceCtrlDispatcherA( table );
}

/* ---- the program that uses them */

static DWORD install( const char *name, const char *type, const char *how, const char *secs, const char *what )
{
    SC_HANDLE manager = OpenSCManagerA( NULL, NULL, SC_MANAGER_ALL_ACCESS ), service;
    SERVICE_DELAYED_AUTO_START_INFO delayed = { TRUE };
    SC_ACTION again = { SC_ACTION_RESTART, 0 };
    SERVICE_FAILURE_ACTIONSA failure = { INFINITE, NULL, NULL, 1, &again };
    BOOL demand = !strcmp( type, "demand" ) || !strcmp( type, "restart" );
    char command[2 * MAX_PATH];
    DWORD err = 0;

    snprintf( command, sizeof(command), "\"%s\" service %s %s %s", program, how, secs, what );
    service = CreateServiceA( manager, name, name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                              demand ? SERVICE_DEMAND_START : SERVICE_AUTO_START,
                              SERVICE_ERROR_NORMAL, command, NULL, NULL, NULL, NULL, NULL );
    if (!service) err = GetLastError();
    else if (!strcmp( type, "delayed" ) &&
             !ChangeServiceConfig2A( service, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &delayed )) err = GetLastError();
    else if (!strcmp( type, "restart" ) &&
             !ChangeServiceConfig2A( service, SERVICE_CONFIG_FAILURE_ACTIONS, &failure )) err = GetLastError();
    if (err) printf( "%s: not installed, error %lu\n", name, err );
    CloseServiceHandle( service );
    CloseServiceHandle( manager );
    return err;
}

static DWORD service_state( SC_HANDLE service )
{
    SERVICE_STATUS status = { 0 };
    QueryServiceStatus( service, &status );
    return status.dwCurrentState;
}

static void remove_service( const char *name )
{
    SC_HANDLE manager = OpenSCManagerA( NULL, NULL, SC_MANAGER_CONNECT );
    SC_HANDLE service = OpenServiceA( manager, name, SERVICE_ALL_ACCESS );
    SERVICE_STATUS status;
    int i;

    if (service)
    {
        for (i = 0; i < 120 && service_state( service ) == SERVICE_START_PENDING; i++) Sleep( 500 );
        ControlService( service, SERVICE_CONTROL_STOP, &status );
        for (i = 0; i < 40 && service_state( service ) != SERVICE_STOPPED; i++) Sleep( 250 );
        if (!DeleteService( service )) printf( "%s: not removed, error %lu\n", name, GetLastError() );
        CloseServiceHandle( service );
    }
    CloseServiceHandle( manager );
}

static DWORD disable( const char *name )
{
    SC_HANDLE manager = OpenSCManagerA( NULL, NULL, SC_MANAGER_CONNECT );
    SC_HANDLE service = OpenServiceA( manager, name, SERVICE_CHANGE_CONFIG );
    DWORD err = 0;

    if (!ChangeServiceConfigA( service, SERVICE_NO_CHANGE, SERVICE_DISABLED, SERVICE_NO_CHANGE,
                               NULL, NULL, NULL, NULL, NULL, NULL, NULL )) err = GetLastError();
    CloseServiceHandle( service );
    CloseServiceHandle( manager );
    return err;
}

static int show_state( const char *name )
{
    SC_HANDLE manager = OpenSCManagerA( NULL, NULL, SC_MANAGER_CONNECT );
    SC_HANDLE service = OpenServiceA( manager, name, SERVICE_QUERY_STATUS );
    SERVICE_STATUS_PROCESS status = { 0 };
    DWORD size, err = service ? 0 : GetLastError();

    QueryServiceStatusEx( service, SC_STATUS_PROCESS_INFO, (BYTE *)&status, sizeof(status), &size );
    printf( "%s: state %lu exit %lu process %lu open %lu\n", name, status.dwCurrentState, status.dwWin32ExitCode, status.dwProcessId, err );
    return 0;
}

static void CALLBACK notified( void *arg )
{
    SERVICE_NOTIFYW *notify = arg;
    *(BOOL *)notify->pContext = TRUE;
}

static int notify_stopped( const char *name )
{
    SC_HANDLE manager = OpenSCManagerA( NULL, NULL, SC_MANAGER_CONNECT );
    SC_HANDLE service = OpenServiceA( manager, name, SERVICE_QUERY_STATUS );
    SERVICE_NOTIFYW notify = { SERVICE_NOTIFY_STATUS_CHANGE, notified };
    DWORD i, start, err = 0;
    BOOL done;

    notify.pContext = &done;
    for (i = 0; i < 2 && !err; i++)   /* the first time for the state that it has now */
    {
        done = FALSE;
        start = GetTickCount();
        err = NotifyServiceStatusChangeW( service, SERVICE_NOTIFY_STOPPED, &notify );
        while (!err && !done && GetTickCount() - start < 20000) SleepEx( 500, TRUE );
        if (!err && !done) err = ERROR_TIMEOUT;
    }
    printf( "Notify%s: error %lu after %lu ms\n", name, err, GetTickCount() - start );
    ExitProcess( 0 );
}

static int delete_service( const char *name )
{
    SC_HANDLE manager = OpenSCManagerA( NULL, NULL, SC_MANAGER_CONNECT );
    SC_HANDLE service = OpenServiceA( manager, name, DELETE );

    if (DeleteService( service )) return 0;
    printf( "%s: not deleted, error %lu\n", name, GetLastError() );
    return 1;
}

static void print_results( void )
{
    char line[512];
    FILE *file = fopen( results, "r" );

    while (file && fgets( line, sizeof(line), file )) printf( "    in the service: %s", line );
    if (file) fclose( file );
}

static DWORD WINAPI start_thread( void *name )
{
    DWORD err, ms;

    err = start_service( name, &ms );
    printf( "    StartService(%s): error %lu after %lu ms\n", (char *)name, err, ms );
    return 0;
}

/* third: WexProbeC is started from here a second later */
static void nested_case( const char *how, BOOL third )
{
    SC_HANDLE manager, service;
    HANDLE thread;
    int i;

    printf( "WexProbeA starts WexProbeB, %s%s\n", how, third ? "; WexProbeC is started from here after 1 s" : "" );
    DeleteFileA( results );
    if (!install( "WexProbeB", "demand", "dispatcher", "0", "" ) && !install( "WexProbeA", "demand", how, "0", "WexProbeB" ) &&
        (!third || !install( "WexProbeC", "demand", "dispatcher", "0", "" )))
    {
        thread = CreateThread( NULL, 0, start_thread, (void *)"WexProbeA", 0, NULL );
        if (third)
        {
            Sleep( 1000 );
            start_thread( (void *)"WexProbeC" );
        }
        WaitForSingleObject( thread, INFINITE );
        manager = OpenSCManagerA( NULL, NULL, SC_MANAGER_CONNECT );
        service = OpenServiceA( manager, "WexProbeA", SERVICE_QUERY_STATUS );
        for (i = 0; i < 140 && service_state( service ) == SERVICE_START_PENDING; i++) Sleep( 500 );
        Sleep( third ? 5000 : 1000 );   /* (a helper whose service has failed goes on by itself) */
        printf( "    WexProbeA is in state %lu (4: running, 1: stopped)\n", service_state( service ) );
        CloseServiceHandle( service );
        service = OpenServiceA( manager, "WexProbeB", SERVICE_QUERY_STATUS );
        printf( "    WexProbeB is in state %lu\n", service_state( service ) );
        CloseServiceHandle( service );
        CloseServiceHandle( manager );
        print_results();
    }
    remove_service( "WexProbeA" );
    remove_service( "WexProbeB" );
    if (third) remove_service( "WexProbeC" );
}

static void meanwhile_case( const char *how )
{
    HANDLE thread;

    printf( "WexProbeA takes 10 s, mode %s; after 1 s WexProbeB is started from another thread\n", how );
    if (!install( "WexProbeB", "demand", "dispatcher", "0", "" ) && !install( "WexProbeA", "demand", how, "10", "" ))
    {
        thread = CreateThread( NULL, 0, start_thread, (void *)"WexProbeA", 0, NULL );
        Sleep( 1000 );
        start_thread( (void *)"WexProbeB" );
        WaitForSingleObject( thread, INFINITE );
    }
    remove_service( "WexProbeA" );
    remove_service( "WexProbeB" );
}

int main( int argc, char **argv )
{
    OSVERSIONINFOW version = { sizeof(version) };
    DWORD err, ms;
    char *p;

    program_start = GetTickCount();
    setvbuf( stdout, NULL, _IONBF, 0 );
    GetModuleFileNameA( NULL, program, sizeof(program) );
    strcpy( results, program );
    if ((p = strrchr( results, '\\' ))) strcpy( p + 1, "service-start-order.txt" );

    if (argc >= 4 && !strcmp( argv[1], "service" ))
    {
        mode = argv[2];
        seconds = atoi( argv[3] );
        if (argc > 4) other = argv[4];
        return service_program();
    }
    if (argc >= 6 && !strcmp( argv[1], "install" ))
        return !!install( argv[2], argv[3], argv[4], argv[5], argc > 6 ? argv[6] : "" );
    if (argc >= 3 && !strcmp( argv[1], "start" ))
    {
        if (argc > 3 && !strcmp( argv[3], "note" )) Sleep( 2000 );  /* (the next service of the list is being started by then) */
        err = start_service( argv[2], &ms );
        printf( "%s: error %lu after %lu ms\n", argv[2], err, ms );
        if (argc > 3) note( "%s: error %lu after %lu ms", argv[2], err, ms );
        return 0;
    }
    if (argc == 3 && !strcmp( argv[1], "wait" )) { Sleep( 1000 * atoi( argv[2] ) ); return 0; }
    if (argc >= 2 && !strcmp( argv[1], "second" ))
    {
        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        char command[64];

        /* (always the 64-bit one) */
        sprintf( command, "C:\\windows\\%s\\services.exe", sizeof(void *) == 8 ? "system32" : "sysnative" );
        if (!CreateProcessA( NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return 1;
        WaitForSingleObject( pi.hProcess, INFINITE );
        note( "second: error 0 after %lu ms", GetTickCount() - program_start );
        return 0;
    }
    if (argc == 3 && !strcmp( argv[1], "disable" )) return !!disable( argv[2] );
    if (argc == 3 && !strcmp( argv[1], "state" )) return show_state( argv[2] );
    if (argc == 3 && !strcmp( argv[1], "notify" )) return notify_stopped( argv[2] );
    if (argc == 3 && !strcmp( argv[1], "delete" )) return delete_service( argv[2] );
    if (argc == 3 && !strcmp( argv[1], "remove" )) { remove_service( argv[2] ); return 0; }
    if (argc == 2 && (!strcmp( argv[1], "run" ) || !strcmp( argv[1], "clean" )))
    {
        remove_service( "WexProbeA" );
        remove_service( "WexProbeB" );
        remove_service( "WexProbeC" );
        if (!strcmp( argv[1], "clean" )) return 0;
        /* (not GetVersionEx, which tells a program without a manifest Windows 8) */
        ((LONG (WINAPI *)(OSVERSIONINFOW *))(void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "RtlGetVersion" ))( &version );
        printf( "Windows %lu.%lu.%lu, %u bit\n", version.dwMajorVersion, version.dwMinorVersion, version.dwBuildNumber,
                (unsigned int)(8 * sizeof(void *)) );
        nested_case( "nested-dispatcher", FALSE );
        nested_case( "nested-main", FALSE );
        nested_case( "nested-pending", FALSE );
        nested_case( "nested-running", FALSE );
        nested_case( "helper-dispatcher", TRUE );
        nested_case( "helper-main", TRUE );
        nested_case( "helper-pending", TRUE );
        meanwhile_case( "dispatcher" );
        meanwhile_case( "main" );
        meanwhile_case( "pending" );
        printf( "done after %lu s\n", (GetTickCount() - program_start) / 1000 );
        return 0;
    }
    fprintf( stderr, "usage: service-start-order-probe run | clean (as an administrator)\n" );
    return 2;
}
