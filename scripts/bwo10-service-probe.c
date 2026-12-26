/*
 * WineExplorer Desktop Environment - BWO-10 launch-protected service probe
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* BWO-10: a service started protected by the service manager (SERVICE_CONFIG_LAUNCH_PROTECTED). Prints one
 * "ROW <case> | <result>" line per check.
 * Usage: bwo10svc.exe install NAME LEVEL [ACCOUNT]  create NAME (own process, demand start, ACCOUNT, default
 *                                                   NT AUTHORITY\NetworkService) running this probe, with an
 *                                                   unrestricted service SID and LaunchProtected LEVEL
 *        bwo10svc.exe start NAME                    start it; the protection, user and service SID of its process
 *                                                   and what an unprotected caller may open on it
 *        bwo10svc.exe crash NAME                    ask the service to exit at once; the status the manager reports
 *        bwo10svc.exe stop NAME | delete NAME
 *        bwo10svc.exe grant NAME                    let Authenticated Users query and change the service's config
 *        bwo10svc.exe set NAME LEVEL                ChangeServiceConfig2 SERVICE_CONFIG_LAUNCH_PROTECTED, and as a
 *                                                   control SERVICE_CONFIG_DELAYED_AUTO_START_INFO (0)
 *        bwo10svc.exe svc                           the service itself
 *        bwo10svc.exe medium MODE ARGS...           the same program in MODE with a copy of its token at Medium integrity
 * A mode may be followed by "--out FILE", for a program that has no console (an elevated one).
 * Own test program (MinGW, 64- and 32-bit), lab only: the shipped server refuses every protection level. */
#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SERVICE_CONFIG_LAUNCH_PROTECTED
#define SERVICE_CONFIG_LAUNCH_PROTECTED 12
#endif
/* SERVICE_LAUNCH_PROTECTED_INFO, which not every MinGW has */
typedef struct { DWORD dwLaunchProtected; } launch_protected_info;
#ifndef SERVICE_CONFIG_SERVICE_SID_INFO
#define SERVICE_CONFIG_SERVICE_SID_INFO 5
#endif
#define CONTROL_CRASH 200
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

typedef NTSTATUS (WINAPI *qip_fn)( HANDLE, ULONG, void *, ULONG, ULONG * );

static SERVICE_STATUS_HANDLE status_handle;
static SERVICE_STATUS status;
static HANDLE stop_event;

static DWORD WINAPI handler( DWORD control, DWORD type, void *data, void *context )
{
    switch (control)
    {
    case SERVICE_CONTROL_STOP:
        status.dwCurrentState = SERVICE_STOP_PENDING;
        SetServiceStatus( status_handle, &status );
        SetEvent( stop_event );
        return NO_ERROR;
    case CONTROL_CRASH:
        ExitProcess( 3 );
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static void WINAPI service_main( DWORD argc, char **argv )
{
    stop_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    status_handle = RegisterServiceCtrlHandlerExA( argv[0], handler, NULL );
    if (!status_handle) return;
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = SERVICE_RUNNING;
    status.dwControlsAccepted = SERVICE_ACCEPT_STOP;
    SetServiceStatus( status_handle, &status );
    WaitForSingleObject( stop_event, INFINITE );
    status.dwCurrentState = SERVICE_STOPPED;
    status.dwControlsAccepted = 0;
    SetServiceStatus( status_handle, &status );
}

/* "<label> | ok 0" or "<label> | error N": the error is read before anything else can change it */
static void row_result( const char *label, BOOL ok )
{
    DWORD err = GetLastError();

    printf( "%s | %s %lu\n", label, ok ? "ok" : "error", ok ? 0 : err );
}

static SC_HANDLE open_service( const char *name, DWORD access )
{
    SC_HANDLE scm = OpenSCManagerA( NULL, NULL, SC_MANAGER_CONNECT ), svc;

    if (!scm)
    {
        printf( "ROW open-scm | error %lu\n", GetLastError() );
        return NULL;
    }
    svc = OpenServiceA( scm, name, access );
    if (!svc) printf( "ROW open-service 0x%lx | error %lu\n", access, GetLastError() );
    CloseServiceHandle( scm );
    return svc;
}

static DWORD wait_state( SC_HANDLE svc, DWORD state, int seconds, SERVICE_STATUS_PROCESS *ssp )
{
    DWORD needed;
    int i;

    for (i = 0; i < seconds * 4; i++)
    {
        if (!QueryServiceStatusEx( svc, SC_STATUS_PROCESS_INFO, (BYTE *)ssp, sizeof(*ssp), &needed )) return 0;
        if (ssp->dwCurrentState == state) return 1;
        Sleep( 250 );
    }
    return 0;
}

static void print_admin(void)
{
    BYTE sid[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(sid);
    BOOL member = FALSE;

    CreateWellKnownSid( WinBuiltinAdministratorsSid, NULL, sid, &size );
    CheckTokenMembership( NULL, sid, &member );
    printf( "ROW caller-administrators | %s\n", member ? "member" : "not a member" );
}

static int do_install( const char *name, DWORD level, const char *account )
{
    SC_HANDLE scm = OpenSCManagerA( NULL, NULL, SC_MANAGER_CREATE_SERVICE ), svc;
    SERVICE_SID_INFO sid_info = { SERVICE_SID_TYPE_UNRESTRICTED };
    launch_protected_info lp = { level };
    char path[MAX_PATH + 8], cmd[MAX_PATH + 16];
    DWORD needed = 0;

    if (!scm)
    {
        printf( "ROW open-scm-create | error %lu\n", GetLastError() );
        return 1;
    }
    GetModuleFileNameA( NULL, path, MAX_PATH );
    snprintf( cmd, sizeof(cmd), "\"%s\" svc", path );
    svc = CreateServiceA( scm, name, name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                          SERVICE_ERROR_NORMAL, cmd, NULL, NULL, NULL, account, "" );
    printf( "ROW create %s | %s %lu\n", account, svc ? "ok" : "error", svc ? 0 : GetLastError() );
    CloseServiceHandle( scm );
    if (!svc) return 1;
    SetLastError( 0 );
    row_result( "ROW sid-type unrestricted", ChangeServiceConfig2A( svc, SERVICE_CONFIG_SERVICE_SID_INFO, &sid_info ) );
    SetLastError( 0 );
    printf( "ROW launch-protected %lu", level );
    row_result( "", ChangeServiceConfig2A( svc, SERVICE_CONFIG_LAUNCH_PROTECTED, &lp ) );
    lp.dwLaunchProtected = 0xdead;
    if (QueryServiceConfig2A( svc, SERVICE_CONFIG_LAUNCH_PROTECTED, (BYTE *)&lp, sizeof(lp), &needed ))
        printf( "ROW launch-protected query | %lu (needed %lu)\n", lp.dwLaunchProtected, needed );
    else
        printf( "ROW launch-protected query | error %lu\n", GetLastError() );
    CloseServiceHandle( svc );
    return 0;
}

static void print_process( DWORD pid )
{
    static const DWORD rights[] = { PROCESS_TERMINATE, PROCESS_VM_READ, PROCESS_SET_QUOTA, PROCESS_QUERY_INFORMATION,
                                    PROCESS_QUERY_LIMITED_INFORMATION, SYNCHRONIZE };
    qip_fn qip = (qip_fn)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtQueryInformationProcess" );
    HANDLE process, token;
    BYTE buf[4096];
    DWORD size, i;
    BYTE prot = 0xff;
    NTSTATUS st;
    char *str;

    if (!(process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid )))
    {
        printf( "ROW open query-limited | error %lu\n", GetLastError() );
        return;
    }
    st = qip( process, 61 /* ProcessProtectionInformation */, &prot, sizeof(prot), NULL );
    printf( "ROW protection | status 0x%08lx byte 0x%02x\n", st, prot );
    if (OpenProcessToken( process, TOKEN_QUERY, &token ))
    {
        if (GetTokenInformation( token, TokenUser, buf, sizeof(buf), &size ) &&
            ConvertSidToStringSidA( ((TOKEN_USER *)buf)->User.Sid, &str ))
        {
            printf( "ROW token user | %s\n", str );
            LocalFree( str );
        }
        if (GetTokenInformation( token, TokenGroups, buf, sizeof(buf), &size ))
        {
            TOKEN_GROUPS *groups = (TOKEN_GROUPS *)buf;
            int found = 0;

            for (i = 0; i < groups->GroupCount; i++)
            {
                if (!ConvertSidToStringSidA( groups->Groups[i].Sid, &str )) continue;
                if (!strncmp( str, "S-1-5-80-", 9 ))
                {
                    printf( "ROW token service sid | %s attrs 0x%lx\n", str, groups->Groups[i].Attributes );
                    found = 1;
                }
                LocalFree( str );
            }
            if (!found) printf( "ROW token service sid | none\n" );
        }
        CloseHandle( token );
    }
    else printf( "ROW token open | error %lu\n", GetLastError() );
    CloseHandle( process );
    for (i = 0; i < ARRAY_SIZE(rights); i++)
    {
        HANDLE h = OpenProcess( rights[i], FALSE, pid );
        printf( "ROW open 0x%lx | %s %lu\n", rights[i], h ? "ok" : "error", h ? 0 : GetLastError() );
        if (h) CloseHandle( h );
    }
}

static int do_start( const char *name )
{
    SC_HANDLE svc = open_service( name, SERVICE_START | SERVICE_QUERY_STATUS );
    SERVICE_STATUS_PROCESS ssp;

    if (!svc) return 1;
    if (!StartServiceA( svc, 0, NULL )) printf( "ROW start | error %lu\n", GetLastError() );
    else printf( "ROW start | ok\n" );
    if (wait_state( svc, SERVICE_RUNNING, 30, &ssp ))
    {
        printf( "ROW running | pid %04lx\n", ssp.dwProcessId );
        print_process( ssp.dwProcessId );
    }
    else printf( "ROW running | no (state %lu exit %lu)\n", ssp.dwCurrentState, ssp.dwWin32ExitCode );
    CloseServiceHandle( svc );
    return 0;
}

static int do_crash( const char *name )
{
    SC_HANDLE svc = open_service( name, SERVICE_USER_DEFINED_CONTROL | SERVICE_QUERY_STATUS );
    SERVICE_STATUS_PROCESS ssp;
    SERVICE_STATUS st;

    if (!svc) return 1;
    if (!ControlService( svc, CONTROL_CRASH, &st )) printf( "ROW crash control | error %lu\n", GetLastError() );
    if (wait_state( svc, SERVICE_STOPPED, 30, &ssp ))
        printf( "ROW stopped after exit | exit code %lu\n", ssp.dwWin32ExitCode );
    else
        printf( "ROW stopped after exit | no (state %lu)\n", ssp.dwCurrentState );
    CloseServiceHandle( svc );
    return 0;
}

static int do_stop( const char *name )
{
    SC_HANDLE svc = open_service( name, SERVICE_STOP | SERVICE_QUERY_STATUS );
    SERVICE_STATUS_PROCESS ssp;
    SERVICE_STATUS st;

    if (!svc) return 1;
    if (!ControlService( svc, SERVICE_CONTROL_STOP, &st )) printf( "ROW stop | error %lu\n", GetLastError() );
    printf( "ROW stopped | %s\n", wait_state( svc, SERVICE_STOPPED, 30, &ssp ) ? "yes" : "no" );
    CloseServiceHandle( svc );
    return 0;
}

static int do_delete( const char *name )
{
    SC_HANDLE svc = open_service( name, DELETE );

    if (!svc) return 1;
    row_result( "ROW delete", DeleteService( svc ) );
    CloseServiceHandle( svc );
    return 0;
}

static int do_grant( const char *name )
{
    SC_HANDLE svc = open_service( name, READ_CONTROL | WRITE_DAC );
    PSECURITY_DESCRIPTOR sd;

    if (!svc) return 1;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(
            "D:(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;CCDCLCRC;;;AU)",
            SDDL_REVISION_1, &sd, NULL))
    {
        printf( "ROW grant sddl | error %lu\n", GetLastError() );
        return 1;
    }
    row_result( "ROW grant", SetServiceObjectSecurity( svc, DACL_SECURITY_INFORMATION, sd ) );
    LocalFree( sd );
    CloseServiceHandle( svc );
    return 0;
}

static int do_set( const char *name, DWORD level )
{
    SC_HANDLE svc;
    launch_protected_info lp = { level };
    SERVICE_DELAYED_AUTO_START_INFO delayed = { FALSE };

    print_admin();
    if (!(svc = open_service( name, SERVICE_CHANGE_CONFIG | SERVICE_QUERY_CONFIG ))) return 1;
    printf( "ROW open change-config | ok\n" );
    SetLastError( 0 );
    printf( "ROW set launch-protected %lu", level );
    row_result( "", ChangeServiceConfig2A( svc, SERVICE_CONFIG_LAUNCH_PROTECTED, &lp ) );
    SetLastError( 0 );
    row_result( "ROW set delayed-autostart 0",
                ChangeServiceConfig2A( svc, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, &delayed ) );
    CloseServiceHandle( svc );
    return 0;
}

/* an elevated administrator's token whose integrity was lowered still has Administrators enabled */
static int do_medium( int argc, char **argv )
{
    SID_IDENTIFIER_AUTHORITY authority = SECURITY_MANDATORY_LABEL_AUTHORITY;
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    TOKEN_MANDATORY_LABEL label = { { NULL, SE_GROUP_INTEGRITY } };
    HANDLE token, copy;
    char path[MAX_PATH], cmd[2048];
    DWORD code = 1;
    int i;

    AllocateAndInitializeSid( &authority, 1, SECURITY_MANDATORY_MEDIUM_RID, 0, 0, 0, 0, 0, 0, 0, &label.Label.Sid );
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &token ) ||
        !DuplicateTokenEx( token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &copy ) ||
        !SetTokenInformation( copy, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( label.Label.Sid ) ))
    {
        printf( "ROW medium token | error %lu\n", GetLastError() );
        return 1;
    }
    GetModuleFileNameA( NULL, path, MAX_PATH );
    snprintf( cmd, sizeof(cmd), "\"%s\"", path );
    for (i = 2; i < argc; i++) snprintf( cmd + strlen(cmd), sizeof(cmd) - strlen(cmd), " \"%s\"", argv[i] );
    if (!CreateProcessAsUserA( copy, path, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        printf( "ROW medium start | error %lu\n", GetLastError() );
        return 1;
    }
    WaitForSingleObject( pi.hProcess, 60000 );
    GetExitCodeProcess( pi.hProcess, &code );
    return code;
}

int main( int argc, char **argv )
{
    if (argc >= 3 && !strcmp( argv[1], "medium" )) return do_medium( argc, argv );
    if (argc >= 4 && !strcmp( argv[argc - 2], "--out" ))
    {
        if (!freopen( argv[argc - 1], "w", stdout )) return 1;
        argc -= 2;
    }
    setvbuf( stdout, NULL, _IONBF, 0 );
    if (argc >= 2 && !strcmp( argv[1], "svc" ))
    {
        SERVICE_TABLE_ENTRYA table[] = { { (char *)"", service_main }, { NULL, NULL } };
        return StartServiceCtrlDispatcherA( table ) ? 0 : 2;
    }
    if (argc >= 4 && !strcmp( argv[1], "install" ))
        return do_install( argv[2], strtoul( argv[3], NULL, 0 ), argc >= 5 ? argv[4] : "NT AUTHORITY\\NetworkService" );
    if (argc >= 3 && !strcmp( argv[1], "start" )) return do_start( argv[2] );
    if (argc >= 3 && !strcmp( argv[1], "crash" )) return do_crash( argv[2] );
    if (argc >= 3 && !strcmp( argv[1], "stop" )) return do_stop( argv[2] );
    if (argc >= 3 && !strcmp( argv[1], "delete" )) return do_delete( argv[2] );
    if (argc >= 3 && !strcmp( argv[1], "grant" )) return do_grant( argv[2] );
    if (argc >= 4 && !strcmp( argv[1], "set" )) return do_set( argv[2], strtoul( argv[3], NULL, 0 ) );
    fprintf( stderr, "usage: see the source\n" );
    return 1;
}
