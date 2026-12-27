/*
 * msisys_probe: the test side of msi's SYSTEM custom action host (docs/MSI_NOIMPERSONATE_SYSTEM.md)
 *
 * Built twice:
 *   - as a DLL (-DMSISYS_DLL), a custom action: its export Facts writes, to the path in CustomActionData, the token it
 *     runs with and what msi lets it see (the facts below);
 *   - as an EXE: "msisys_probe gate ARCH FLAGS" sends WexMsiServer's request itself and prints the service's answer
 *     (gate=STATUS), and when it is 0 whether the host started (host=ready).
 *
 * Copyright 2026 WineExplorer contributors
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <windows.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef MSISYS_DLL

#include <msi.h>
#include <msiquery.h>

extern IMAGE_DOS_HEADER __ImageBase;

static void token_facts( FILE *out )
{
    BYTE buf[4096];
    DWORD len, value, session = 0;
    HANDLE token;
    char *str;

    ProcessIdToSessionId( GetCurrentProcessId(), &session );
    fprintf( out, "session=%lu\nbits=%u\n", session, (unsigned)sizeof(void *) * 8 );
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return;
    if (GetTokenInformation( token, TokenUser, buf, sizeof(buf), &len ) &&
            ConvertSidToStringSidA( ((TOKEN_USER *)buf)->User.Sid, &str ))
    {
        fprintf( out, "user=%s\n", str );
        LocalFree( str );
    }
    if (GetTokenInformation( token, TokenElevationType, &value, sizeof(value), &len ))
        fprintf( out, "elevation=%lu\n", value );
    if (GetTokenInformation( token, TokenElevation, &value, sizeof(value), &len ))
        fprintf( out, "elevated=%lu\n", value );   /* TokenIsElevated */
    if (GetTokenInformation( token, TokenIntegrityLevel, buf, sizeof(buf), &len ))
    {
        SID *sid = ((TOKEN_MANDATORY_LABEL *)buf)->Label.Sid;
        fprintf( out, "integrity=%lu\n", sid->SubAuthority[sid->SubAuthorityCount - 1] );
    }
    CloseHandle( token );
}

static void property( FILE *out, MSIHANDLE h, const char *name )
{
    char value[512];
    DWORD size = sizeof(value);
    UINT r = MsiGetPropertyA( h, name, value, &size );

    fprintf( out, "prop_%s=%s\nprop_%s_status=%u\n", name, r ? "" : value, name, r );
}

/* exported undecorated (-Wl,--kill-at): msi asks for "Facts" */
__declspec(dllexport) UINT WINAPI Facts( MSIHANDLE h )
{
    char path[MAX_PATH], module[MAX_PATH], flag[MAX_PATH], *wait;
    DWORD size = sizeof(path);
    MSIHANDLE db, rec;
    FILE *out;
    int i;

    if (MsiGetPropertyA( h, "CustomActionData", path, &size ) || !path[0]) return ERROR_INSTALL_FAILURE;
    /* "OUT|WAITDIR": hold while the test looks at the running host (its folder's mode) or ends it: WAITDIR\waiting
     * says we run, WAITDIR\go lets us go on (120 s at most) */
    if ((wait = strchr( path, '|' )))
    {
        *wait++ = 0;
        snprintf( flag, sizeof(flag), "%s\\waiting", wait );
        if ((out = fopen( flag, "w" ))) fclose( out );
        snprintf( flag, sizeof(flag), "%s\\go", wait );
        for (i = 0; i < 1200 && GetFileAttributesA( flag ) == INVALID_FILE_ATTRIBUTES; i++) Sleep( 100 );
    }
    if (!(out = fopen( path, "w" ))) return ERROR_INSTALL_FAILURE;
#ifdef MSISYS_SWAPPED
    fprintf( out, "swapped=1\n" );   /* the DLL that a program of the user put in the place of the package's */
#endif
    token_facts( out );
    GetModuleFileNameA( (HMODULE)&__ImageBase, module, sizeof(module) );  /* where the host wrote us */
    fprintf( out, "module=%s\n", module );
    property( out, h, "ProductCode" );
    property( out, h, "ProductName" );       /* not a deferred action's: empty in the SYSTEM host */
    property( out, h, "UserSID" );
    db = MsiGetActiveDatabase( h );          /* 0 for a deferred action */
    fprintf( out, "activedb=%s\n", db ? "handle" : "0" );
    if (db) MsiCloseHandle( db );
    fprintf( out, "setprop=%u\n", MsiSetPropertyA( h, "WexMsisysProbe", "1" ) );
    fprintf( out, "mode_scheduled=%d\n", MsiGetMode( h, MSIRUNMODE_SCHEDULED ) );
    rec = MsiCreateRecord( 1 );
    MsiRecordSetStringA( rec, 0, "msisys probe: [1]" );
    MsiRecordSetStringA( rec, 1, path );
    fprintf( out, "message=%d\n", MsiProcessMessage( h, INSTALLMESSAGE_INFO, rec ) );
    MsiCloseHandle( rec );
    fprintf( out, "done=1\n" );
    fclose( out );
    return ERROR_SUCCESS;
}

/* an action that fails: the install rolls back */
__declspec(dllexport) UINT WINAPI Fail( MSIHANDLE h )
{
    return ERROR_INSTALL_FAILURE;
}

/* an action that starts a program with inheritable handles, as some installers' helpers do, and leaves it running */
__declspec(dllexport) UINT WINAPI Inherit( MSIHANDLE h )
{
    char cmd[] = "C:\\windows\\system32\\ping.exe -n 100 127.0.0.1";
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    if (!CreateProcessA( NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi )) return ERROR_INSTALL_FAILURE;
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    return ERROR_SUCCESS;
}

BOOL WINAPI DllMain( HINSTANCE inst, DWORD reason, void *reserved )
{
    return TRUE;
}

#else  /* the EXE */

#include <shellapi.h>
#include <aclapi.h>
#include "wine/wex_msisys.h"

static BOOL read_full( HANDLE h, void *buffer, DWORD size )
{
    BYTE *p = buffer;
    DWORD got;

    while (size)
    {
        if (!ReadFile( h, p, size, &got, NULL ) || !got) return FALSE;
        p += got;
        size -= got;
    }
    return TRUE;
}

/* the host must end the connection on an action's name of LEN characters that is too long for its audit:
 * name=ended, name=taken (a DONE came back) or name=error */
static void long_name( HANDLE pipe, int len )
{
    DWORD size = sizeof(struct wex_msisys_run) + 2 + (len + 1) * sizeof(WCHAR), done;
    struct wex_msisys_frame frame = { WEX_MSISYS_RUN, 0, size }, chunk = { WEX_MSISYS_CHUNK, 0, 4 }, reply;
    struct wex_msisys_run run = { { 0 }, WEX_MSISYS_KIND_EXE, 0, 2, (len + 1) * sizeof(WCHAR), 4 };
    BYTE *msg = calloc( 1, size );
    WCHAR *name = (WCHAR *)(msg + sizeof(run) + 2);
    int i;

    memcpy( msg, &run, sizeof(run) );   /* an EXE without arguments, whose 4 bytes are no program */
    for (i = 0; i < len; i++) name[i] = 'A';
    if (!WriteFile( pipe, &frame, sizeof(frame), &done, NULL ) || !WriteFile( pipe, msg, size, &done, NULL ))
        printf( "name=error:%lu\n", GetLastError() );
    else
    {
        if (WriteFile( pipe, &chunk, sizeof(chunk), &done, NULL )) WriteFile( pipe, "none", 4, &done, NULL );
        printf( "name=%s\n", read_full( pipe, &reply, sizeof(reply) ) && reply.type == WEX_MSISYS_DONE ? "taken" : "ended" );
    }
    free( msg );
}

static int gate( int arch, int flags, int name_len )
{
    struct wex_msisys_request request = { WEX_MSISYS_MAGIC, WEX_MSISYS_VERSION, arch, flags };
    struct wex_msisys_frame frame;
    struct wex_msisys_ready ready;
    UINT32 status;
    DWORD done;
    HANDLE pipe;

    lstrcpyW( request.product, L"{00000000-0000-0000-0000-000000000000}" );
    lstrcpyW( request.package, L"msisys_probe" );
    pipe = CreateFileW( WEX_MSISYS_PIPE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                        SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL );
    if (pipe == INVALID_HANDLE_VALUE)
    {
        printf( "gate=open-failed:%lu\n", GetLastError() );
        return 1;
    }
    if (!WriteFile( pipe, &request, sizeof(request), &done, NULL ) || !read_full( pipe, &status, sizeof(status) ))
    {
        printf( "gate=no-answer:%lu\n", GetLastError() );
        return 1;
    }
    printf( "gate=%u\n", status );
    if (!status)
    {
        if (read_full( pipe, &frame, sizeof(frame) ) && frame.type == WEX_MSISYS_READY &&
                frame.size == sizeof(ready) && read_full( pipe, &ready, sizeof(ready) ))
        {
            printf( "host=ready\nhost_pid=%u\n", ready.pid );
            if (name_len) long_name( pipe, name_len );
        }
        else printf( "host=none:%lu\n", GetLastError() );
    }
    CloseHandle( pipe );  /* the host's connection ends: it removes its folder and exits */
    return 0;
}

/* a client that connects and sends nothing: the service must drop it after its deadline (silent=dropped:MS) */
static int silent( void )
{
    DWORD start = GetTickCount(), got;
    BYTE byte;
    HANDLE pipe;

    pipe = CreateFileW( WEX_MSISYS_PIPE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                        SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL );
    if (pipe == INVALID_HANDLE_VALUE)
    {
        printf( "silent=open-failed:%lu\n", GetLastError() );
        return 1;
    }
    if (ReadFile( pipe, &byte, 1, &got, NULL )) printf( "silent=answered\n" );
    else printf( "silent=dropped:%lu\nsilent_error=%lu\n", GetTickCount() - start, GetLastError() );
    CloseHandle( pipe );
    return 0;
}

/* a process that is not the service makes an instance of the service's pipe, to take its clients: the error to PATH */
static int squat( const char *path )
{
    HANDLE pipe = CreateNamedPipeW( WEX_MSISYS_PIPE_LOCAL, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT,
                                    PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, NULL );
    DWORD err = pipe == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    FILE *out = fopen( path, "w" );

    if (!out) return 1;
    fprintf( out, "squat=%lu\n", err );
    fclose( out );
    return 0;
}

/* what an action in the SYSTEM host can start through the shell (Edge Update's /handoff does this, B108):
 * shexec=ok:EXITCODE or shexec=fail:ERROR, and the process's context, to OUT */
static int shexec( const char *image, const char *args, const char *path )
{
    SHELLEXECUTEINFOA sei = { sizeof(sei) };
    DWORD code = 0, session = 0;
    char desk[256] = "";
    FILE *out;

    if (!(out = fopen( path, "w" ))) return 1;
    ProcessIdToSessionId( GetCurrentProcessId(), &session );
    GetUserObjectInformationA( GetThreadDesktop( GetCurrentThreadId() ), UOI_NAME, desk, sizeof(desk), NULL );
    fprintf( out, "session=%lu\ndesktop=%s\nbits=%u\n", session, desk, (unsigned)sizeof(void *) * 8 );
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = image;
    sei.lpParameters = args;
    sei.nShow = SW_HIDE;
    SetLastError( 0 );
    if (ShellExecuteExA( &sei ))
    {
        if (sei.hProcess)
        {
            WaitForSingleObject( sei.hProcess, 30000 );
            GetExitCodeProcess( sei.hProcess, &code );
            CloseHandle( sei.hProcess );
        }
        fprintf( out, "shexec=ok:%lu\n", code );
    }
    else fprintf( out, "shexec=fail:%lu\nhinst=%Iu\n", GetLastError(), (ULONG_PTR)sei.hInstApp );
    fclose( out );
    return 0;
}

static DWORD try_open( const char *path, DWORD access )
{
    HANDLE h = CreateFileA( path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );

    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    CloseHandle( h );
    return 0;
}

/* what this process may do to a file: the error of each try, 0 for allowed. SPARE, a file of ours, is renamed over it */
static int tamper( const char *path, const char *spare )
{
    printf( "read=%lu", try_open( path, GENERIC_READ ) );
    printf( " write=%lu", try_open( path, GENERIC_WRITE ) );
    printf( " delete=%lu", try_open( path, DELETE ) );
    printf( " setdacl=%lu", SetNamedSecurityInfoA( (char *)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL ) );
    printf( " write-again=%lu", try_open( path, GENERIC_WRITE ) );
    printf( " rename=%lu\n", MoveFileExA( spare, path, MOVEFILE_REPLACE_EXISTING ) ? 0 : GetLastError() );
    return 0;
}

/* Two real services for the names of the service manager's control pipes. "svcnames OUT", in a low account, makes the names that the next
 * services would get and waits for a client: "client=none", or the client's SID and what the maker may do as it. "svcplain OUT" runs and
 * says which name it was given. */
static const char *svc_out;
static BOOL svc_names;
static SERVICE_STATUS_HANDLE svc_handle;

static void svc_line( const char *format, ... )
{
    FILE *out = fopen( svc_out, "a" );
    va_list args;

    if (!out) return;
    va_start( args, format );
    vfprintf( out, format, args );
    va_end( args );
    fclose( out );
}

static void svc_state( DWORD state )
{
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, state };

    SetServiceStatus( svc_handle, &status );
}

static void WINAPI svc_control( DWORD control )
{
}

static DWORD svc_current_name(void)
{
    DWORD value = 0, len = sizeof(value);

    RegGetValueA( HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\ServiceCurrent", NULL, RRF_RT_REG_DWORD, NULL, &value, &len );
    return value;
}

static void svc_make_names(void)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    HANDLE pipes[3], events[3];
    OVERLAPPED ov[3] = {{0}};
    DWORD value = svc_current_name(), len, i, made = 0, got;
    char name[64], *str;
    BYTE buf[256];

    ConvertStringSecurityDescriptorToSecurityDescriptorA( "D:(A;;GA;;;SY)(A;;GA;;;LS)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL );
    for (i = 0; i < 3; i++)
    {
        sprintf( name, "\\\\.\\pipe\\net\\NtControlPipe%lu", value + 1 + i );
        pipes[i] = CreateNamedPipeA( name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_WAIT, 10, 256, 256, 10000, &sa );
        if (pipes[i] != INVALID_HANDLE_VALUE) made++;
        events[i] = ov[i].hEvent = CreateEventW( NULL, TRUE, FALSE, NULL );
        if (!ConnectNamedPipe( pipes[i], &ov[i] ) && GetLastError() == ERROR_PIPE_CONNECTED) SetEvent( events[i] );
    }
    svc_line( "made=%lu first=%lu\n", made, value + 1 );
    got = WaitForMultipleObjects( 3, events, FALSE, 15000 );
    if (got >= 3) svc_line( "client=none\n" );
    else
    {
        SECURITY_IMPERSONATION_LEVEL level = 0;
        HANDLE token = NULL;

        strcpy( name, "?" );   /* (no read before: a service that has connected waits for its start message and writes nothing) */
        if (ImpersonateNamedPipeClient( pipes[got] ) && OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ))
        {
            if (GetTokenInformation( token, TokenUser, buf, sizeof(buf), &len ) && ConvertSidToStringSidA( ((TOKEN_USER *)buf)->User.Sid, &str ))
                lstrcpynA( name, str, sizeof(name) );
            GetTokenInformation( token, TokenImpersonationLevel, &level, sizeof(level), &len );
        }
        RevertToSelf();
        svc_line( "client=%s level=%u\n", name, level );
    }
}

static void WINAPI svc_main( DWORD argc, char **argv )
{
    svc_handle = RegisterServiceCtrlHandlerA( "", svc_control );
    svc_state( SERVICE_RUNNING );
    if (svc_names) svc_make_names();
    else svc_line( "plain=running current=%lu\n", svc_current_name() );
    svc_state( SERVICE_STOPPED );
}

static int svc( const char *path, BOOL names )
{
    SERVICE_TABLE_ENTRYA table[] = { { (char *)"", svc_main }, { NULL, NULL } };

    svc_out = path;
    svc_names = names;
    return StartServiceCtrlDispatcherA( table ) ? 0 : 1;
}

int main( int argc, char **argv )
{
    if (argc == 4 && !strcmp( argv[1], "gate" )) return gate( atoi( argv[2] ), atoi( argv[3] ), 0 );
    if (argc == 5 && !strcmp( argv[1], "gate" )) return gate( atoi( argv[2] ), atoi( argv[3] ), atoi( argv[4] ) );
    if (argc == 4 && !strcmp( argv[1], "tamper" )) return tamper( argv[2], argv[3] );
    if (argc == 2 && !strcmp( argv[1], "silent" )) return silent();
    if (argc == 3 && !strcmp( argv[1], "squat" )) return squat( argv[2] );
    if (argc == 3 && !strcmp( argv[1], "svcnames" )) return svc( argv[2], TRUE );
    if (argc == 3 && !strcmp( argv[1], "svcplain" )) return svc( argv[2], FALSE );
    if (argc == 5 && !strcmp( argv[1], "shexec" )) return shexec( argv[2], argv[3], argv[4] );
    fprintf( stderr, "usage: msisys_probe gate ARCH FLAGS [NAME-LENGTH] | silent | squat OUT | svcnames OUT | svcplain OUT | tamper FILE SPARE | shexec IMAGE ARGS OUT\n" );
    return 2;
}

#endif
