/*
 * WineExplorer Desktop Environment - Windows probe for BXSRV-12 (docs/DPAPI_SECRETS.md, section 8): what
 * CryptProtectData and CryptUnprotectData give across users, scopes, integrity levels, AppContainer and impersonation.
 * Build: x86_64-w64-mingw32-gcc -O1 -Wall -o dpapiprobe.exe bxsrv12-dpapi-probe.c -lcrypt32 -ladvapi32 -luserenv
 *        -lsecur32 -lnetapi32
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
 * version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
 * warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program; if not, write to the Free
 * Software Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 * Limits: every blob is made by this probe from a fixed test string, in its own folder
 * (C:\ProgramData\WexDpapiProbe); it reads no other blob, master key or credential store, and prints only return
 * values, error codes and flags (never blob bytes or keys). The service it installs has a unique name and is deleted
 * at the end; "cleanup" removes the folder.
 *
 * Usage (each step one job; A and B are two local accounts, A an administrator):
 *   dpapiprobe.exe setup            as A: makes the folder (users, Low and AppContainers may write), copies the exe
 *   dpapiprobe.exe as-a             as A, medium: measurements 1-3, 5 (A's side), output as-a.txt
 *   dpapiprobe.exe as-b             as B, medium: measurements 1-2 (B's side), output as-b.txt
 *   dpapiprobe.exe svc-run B-NAME   as A, elevated: installs and runs the SYSTEM service (measurements 2, 4, 6) with
 *                                   B-NAME (not logged on) for the S4U case, connects as A at three impersonation
 *                                   levels, deletes the service; output svc.txt
 *   dpapiprobe.exe cleanup          as A: deletes the folder
 *   dpapiprobe.exe child STEPS...   one process's steps, output to stdout: p:NAME (protect, user scope), pm:NAME
 *                                   (machine scope), u:NAME (unprotect), uv:NAME (with VERIFY_PROTECTION); used for
 *                                   the throwaway account T in measurements 7-10
 *   dpapiprobe.exe chpw             as T: T changes its own password from WEX_PW_OLD to WEX_PW_NEW (environment,
 *                                   never printed)
 * Internal: svc, client LEVEL.
 */

#define _WIN32_WINNT 0x0A00
#define SECURITY_WIN32
#include <windows.h>
#include <sddl.h>
#include <userenv.h>
#include <wincrypt.h>
#include <ntsecapi.h>
#include <lm.h>
#include <stdio.h>
#include <string.h>

#define DIR_W        L"C:\\ProgramData\\WexDpapiProbe"
#define PIPE_W       L"\\\\.\\pipe\\WexDpapiProbe"
#define TEST_DATA    "WexDpapiProbe test data"
#ifndef CRYPTPROTECT_VERIFY_PROTECTION
#define CRYPTPROTECT_VERIFY_PROTECTION 0x40
#endif
#ifndef CRYPT_I_NEW_PROTECTION_REQUIRED
#define CRYPT_I_NEW_PROTECTION_REQUIRED 0x00091012
#endif

static FILE *out;
static WCHAR exe_copy[MAX_PATH];

static void path_of( const char *name, WCHAR *path )
{
    swprintf( path, MAX_PATH, DIR_W L"\\%hs.bin", name );
}

static void who(void)
{
    HANDLE token;
    BYTE buf[512];
    DWORD len, ac = 0;
    char *s;

    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ) &&
        !OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return;
    if (GetTokenInformation( token, TokenUser, buf, sizeof(buf), &len ) &&
        ConvertSidToStringSidA( ((TOKEN_USER *)buf)->User.Sid, &s )) { fprintf( out, "  user=%s", s ); LocalFree( s ); }
    if (GetTokenInformation( token, TokenIntegrityLevel, buf, sizeof(buf), &len ) &&
        ConvertSidToStringSidA( ((TOKEN_MANDATORY_LABEL *)buf)->Label.Sid, &s )) { fprintf( out, " il=%s", s ); LocalFree( s ); }
    if (GetTokenInformation( token, TokenIsAppContainer, &ac, sizeof(ac), &len )) fprintf( out, " appcontainer=%lu", ac );
    fprintf( out, "\n" );
    CloseHandle( token );
}

/* protects the test string, user or machine scope, into NAME.bin */
static void prot( const char *name, BOOL machine )
{
    DATA_BLOB in = { sizeof(TEST_DATA), (BYTE *)TEST_DATA }, blob = { 0 };
    WCHAR path[MAX_PATH];
    HANDLE file;
    DWORD done, err = 0;
    BOOL ok;

    ok = CryptProtectData( &in, L"wex", NULL, NULL, NULL,
                           CRYPTPROTECT_UI_FORBIDDEN | (machine ? CRYPTPROTECT_LOCAL_MACHINE : 0), &blob );
    if (!ok) err = GetLastError();
    fprintf( out, "prot %s scope=%s: %s err=%lu (0x%08lx)\n", name, machine ? "machine" : "user", ok ? "ok" : "FAILED",
             err, err );
    if (!ok) return;
    path_of( name, path );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) fprintf( out, "  write %s: error %lu\n", name, GetLastError() );
    else { WriteFile( file, blob.pbData, blob.cbData, &done, NULL ); CloseHandle( file ); }
    LocalFree( blob.pbData );
}

/* unprotects NAME.bin (made by this probe); VERIFY adds CRYPTPROTECT_VERIFY_PROTECTION */
static void unprot( const char *name, BOOL verify )
{
    BYTE data[4096];
    DATA_BLOB in, plain = { 0 };
    WCHAR path[MAX_PATH];
    HANDLE file;
    DWORD got = 0, err;
    BOOL ok;

    path_of( name, path );
    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) { fprintf( out, "unprot %s: no blob (open error %lu)\n", name, GetLastError() ); return; }
    ReadFile( file, data, sizeof(data), &got, NULL );
    CloseHandle( file );
    in.cbData = got;
    in.pbData = data;
    SetLastError( 0xdeadbeef );
    ok = CryptUnprotectData( &in, NULL, NULL, NULL, NULL,
                             CRYPTPROTECT_UI_FORBIDDEN | (verify ? CRYPTPROTECT_VERIFY_PROTECTION : 0), &plain );
    err = GetLastError();
    fprintf( out, "unprot %s%s: %s err=%lu (0x%08lx)%s", name, verify ? " verify" : "", ok ? "ok" : "FAILED", err, err,
             verify && ok && err == CRYPT_I_NEW_PROTECTION_REQUIRED ? " NEW_PROTECTION_REQUIRED" : "" );
    if (ok) fprintf( out, " match=%d", plain.cbData == sizeof(TEST_DATA) && !memcmp( plain.pbData, TEST_DATA, plain.cbData ) );
    fprintf( out, "\n" );
    if (ok) { SecureZeroMemory( plain.pbData, plain.cbData ); LocalFree( plain.pbData ); }
}

/* runs "exe child CMDS" (a list of prot/unprot steps) with a token or AppContainer attributes; output into out */
static void run_child( const char *what, HANDLE token, LPPROC_THREAD_ATTRIBUTE_LIST attrs, const char *cmds )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOEXW si;
    PROCESS_INFORMATION pi;
    HANDLE rd, wr;
    WCHAR cmd[1024];
    char data[4096];
    DWORD got;
    BOOL ok;

    fprintf( out, "== %s\n", what );
    fflush( out );
    if (!CreatePipe( &rd, &wr, &sa, 0 )) { fprintf( out, "pipe error %lu\n", GetLastError() ); return; }
    SetHandleInformation( rd, HANDLE_FLAG_INHERIT, 0 );
    memset( &si, 0, sizeof(si) );
    si.StartupInfo.cb = attrs ? sizeof(si) : sizeof(si.StartupInfo);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = wr;
    si.lpAttributeList = attrs;
    swprintf( cmd, ARRAYSIZE(cmd), L"\"%ls\" child %hs", exe_copy, cmds );
    if (token)
        ok = CreateProcessAsUserW( token, exe_copy, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si.StartupInfo, &pi );
    else
        ok = CreateProcessW( exe_copy, cmd, NULL, NULL, TRUE, attrs ? EXTENDED_STARTUPINFO_PRESENT : 0, NULL, NULL,
                             &si.StartupInfo, &pi );
    CloseHandle( wr );
    if (!ok) { fprintf( out, "create error %lu\n", GetLastError() ); CloseHandle( rd ); return; }
    while (ReadFile( rd, data, sizeof(data), &got, NULL ) && got) fwrite( data, 1, got, out );
    WaitForSingleObject( pi.hProcess, 60000 );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
    CloseHandle( rd );
}

/* the child: STEPS are "p:NAME", "pm:NAME" (machine), "u:NAME", "uv:NAME" */
static int do_child( int argc, char **argv )
{
    int i;

    out = stdout;
    who();
    for (i = 2; i < argc; i++)
    {
        if (!strncmp( argv[i], "p:", 2 )) prot( argv[i] + 2, FALSE );
        else if (!strncmp( argv[i], "pm:", 3 )) prot( argv[i] + 3, TRUE );
        else if (!strncmp( argv[i], "u:", 2 )) unprot( argv[i] + 2, FALSE );
        else if (!strncmp( argv[i], "uv:", 3 )) unprot( argv[i] + 3, TRUE );
    }
    fflush( stdout );
    return 0;
}

static void low_and_appcontainer( const char *low_cmds, const char *ac_cmds )
{
    HANDLE token, low;
    PSID low_sid = NULL, ac_sid = NULL;
    TOKEN_MANDATORY_LABEL tml;
    SECURITY_CAPABILITIES caps;
    LPPROC_THREAD_ATTRIBUTE_LIST attrs;
    SIZE_T size = 0;
    HRESULT hr;

    if (OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &token ) &&
        DuplicateTokenEx( token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &low ) &&
        ConvertStringSidToSidW( L"S-1-16-4096", &low_sid ))
    {
        tml.Label.Attributes = SE_GROUP_INTEGRITY;
        tml.Label.Sid = low_sid;
        if (SetTokenInformation( low, TokenIntegrityLevel, &tml, sizeof(tml) + GetLengthSid( low_sid ) ))
            run_child( "low integrity", low, NULL, low_cmds );
        else fprintf( out, "== low integrity\nset integrity error %lu\n", GetLastError() );
        CloseHandle( low );
        CloseHandle( token );
        LocalFree( low_sid );
    }
    else fprintf( out, "== low integrity\ntoken error %lu\n", GetLastError() );

    hr = CreateAppContainerProfile( L"WexDpapiProbe", L"WexDpapiProbe", L"BXSRV-12 probe", NULL, 0, &ac_sid );
    if (hr == HRESULT_FROM_WIN32( ERROR_ALREADY_EXISTS ))
        hr = DeriveAppContainerSidFromAppContainerName( L"WexDpapiProbe", &ac_sid );
    if (FAILED( hr )) { fprintf( out, "== appcontainer\nprofile error 0x%08lx\n", (unsigned long)hr ); return; }
    memset( &caps, 0, sizeof(caps) );
    caps.AppContainerSid = ac_sid;
    InitializeProcThreadAttributeList( NULL, 1, 0, &size );
    attrs = HeapAlloc( GetProcessHeap(), 0, size );
    if (InitializeProcThreadAttributeList( attrs, 1, 0, &size ) &&
        UpdateProcThreadAttribute( attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps, sizeof(caps), NULL, NULL ))
        run_child( "appcontainer (no capabilities)", NULL, attrs, ac_cmds );
    else fprintf( out, "== appcontainer\nattribute error %lu\n", GetLastError() );
    DeleteProcThreadAttributeList( attrs );
    HeapFree( GetProcessHeap(), 0, attrs );
    FreeSid( ac_sid );
    DeleteAppContainerProfile( L"WexDpapiProbe" );
}

static BOOL open_out( const WCHAR *name )
{
    WCHAR path[MAX_PATH];

    swprintf( path, MAX_PATH, DIR_W L"\\%ls", name );
    swprintf( exe_copy, MAX_PATH, DIR_W L"\\dpapiprobe.exe" );
    return (out = _wfopen( path, L"w" )) != NULL;
}

/* the folder: SYSTEM, administrators, authenticated users and all AppContainers may write; low integrity may write */
static int do_setup(void)
{
    static const WCHAR sddl[] = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;AU)(A;OICI;FA;;;AC)S:(ML;OICI;NW;;;LW)";
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    WCHAR exe[MAX_PATH];

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL ))
    { printf( "sddl error %lu\n", GetLastError() ); return 1; }
    if (!CreateDirectoryW( DIR_W, &sa )) { printf( "mkdir error %lu\n", GetLastError() ); return 1; }
    LocalFree( sa.lpSecurityDescriptor );
    GetModuleFileNameW( NULL, exe, MAX_PATH );
    swprintf( exe_copy, MAX_PATH, DIR_W L"\\dpapiprobe.exe" );
    if (!CopyFileW( exe, exe_copy, TRUE )) { printf( "copy error %lu\n", GetLastError() ); return 1; }
    printf( "setup ok\n" );
    return 0;
}

static int do_as_a(void)
{
    if (!open_out( L"as-a.txt" )) return 1;
    fprintf( out, "== A medium\n" );
    who();
    prot( "a_user", FALSE );
    prot( "a_mach", TRUE );
    unprot( "a_user", TRUE );                      /* 5: a fresh blob with VERIFY_PROTECTION */
    unprot( "a_mach", TRUE );
    fflush( out );
    /* 3: user scope from Low and AppContainer, both ways; 2: their view of A's machine blob */
    low_and_appcontainer( "p:a_low u:a_user u:a_mach pm:a_low_mach", "p:a_ac u:a_user u:a_mach pm:a_ac_mach" );
    fprintf( out, "== A medium again\n" );
    unprot( "a_low", FALSE );
    unprot( "a_ac", FALSE );
    unprot( "a_low_mach", FALSE );
    unprot( "a_ac_mach", FALSE );
    fprintf( out, "done\n" );
    fclose( out );
    return 0;
}

static int do_as_b(void)
{
    if (!open_out( L"as-b.txt" )) return 1;
    fprintf( out, "== B medium\n" );
    who();
    unprot( "a_user", FALSE );                     /* 1 */
    unprot( "a_mach", FALSE );                     /* 2 */
    unprot( "a_low_mach", FALSE );
    unprot( "a_ac_mach", FALSE );
    fflush( out );
    low_and_appcontainer( "u:a_user u:a_mach", "u:a_user u:a_mach" );
    fprintf( out, "done\n" );
    fclose( out );
    return 0;
}

/* --- the SYSTEM service --- */

static SERVICE_STATUS_HANDLE svc_handle;
static SERVICE_STATUS svc_status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_RUNNING, 0, 0, 0, 0, 0 };
static char b_name[64];

static const char *level_name( SECURITY_IMPERSONATION_LEVEL l )
{
    return l == SecurityAnonymous ? "anonymous" : l == SecurityIdentification ? "identification" :
           l == SecurityImpersonation ? "impersonation" : l == SecurityDelegation ? "delegation" : "?";
}

/* one client connection: impersonate it, protect and unprotect in user scope */
static void serve_one( HANDLE pipe, const char *label )
{
    char byte = 0, tag[64];
    DWORD got;
    HANDLE token;
    SECURITY_IMPERSONATION_LEVEL level = 0;
    DWORD len;

    fprintf( out, "== pipe client (%s)\n", label );
    if (!ConnectNamedPipe( pipe, NULL ) && GetLastError() != ERROR_PIPE_CONNECTED)
    { fprintf( out, "connect error %lu\n", GetLastError() ); return; }
    ReadFile( pipe, &byte, 1, &got, NULL );        /* the client's byte: impersonation needs a read first */
    if (!ImpersonateNamedPipeClient( pipe )) fprintf( out, "impersonate error %lu\n", GetLastError() );
    else
    {
        if (OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ))
        {
            GetTokenInformation( token, TokenImpersonationLevel, &level, sizeof(level), &len );
            fprintf( out, "  level=%s\n", level_name( level ) );
            CloseHandle( token );
        }
        else fprintf( out, "  thread token error %lu\n", GetLastError() );
        who();
        snprintf( tag, sizeof(tag), "svc_imp_%s", label );
        prot( tag, FALSE );
        unprot( tag, FALSE );
        unprot( "a_user", FALSE );
        RevertToSelf();
    }
    WriteFile( pipe, &byte, 1, &got, NULL );
    FlushFileBuffers( pipe );
    DisconnectNamedPipe( pipe );
}

/* 4: a token of B, who is not logged on (S4U: no password, profile not loaded), impersonated */
static void s4u_b(void)
{
    struct { MSV1_0_LOGON_SUBMIT_TYPE type; ULONG flags; UNICODE_STRING upn, domain; WCHAR buf[160]; } logon;
    WCHAR name[64], computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD clen = ARRAYSIZE(computer), pkg;
    HANDLE lsa, token = NULL;
    LSA_STRING origin = { 8, 9, (char *)"WexProbe" }, pkg_name;
    TOKEN_SOURCE source = { "WexProbe", { 0, 0 } };
    void *profile = NULL;
    ULONG profile_len;
    LUID luid;
    QUOTA_LIMITS limits;
    NTSTATUS st, sub;
    LSA_OPERATIONAL_MODE mode;
    char pkg_str[] = MSV1_0_PACKAGE_NAME;

    fprintf( out, "== S4U token of B (not logged on)\n" );
    if (!b_name[0]) { fprintf( out, "no B name\n" ); return; }
    MultiByteToWideChar( CP_ACP, 0, b_name, -1, name, ARRAYSIZE(name) );
    GetComputerNameW( computer, &clen );
    memset( &logon, 0, sizeof(logon) );
    logon.type = MsV1_0S4ULogon;
    wcscpy( logon.buf, name );
    wcscpy( logon.buf + wcslen( name ) + 1, computer );
    logon.upn.Length = logon.upn.MaximumLength = wcslen( name ) * sizeof(WCHAR);
    logon.domain.Length = logon.domain.MaximumLength = wcslen( computer ) * sizeof(WCHAR);
    /* LsaLogonUser takes absolute pointers within the submit buffer */
    logon.upn.Buffer = logon.buf;
    logon.domain.Buffer = logon.buf + wcslen( name ) + 1;
    pkg_name.Buffer = pkg_str;
    pkg_name.Length = pkg_name.MaximumLength = strlen( pkg_str );
    if ((st = LsaRegisterLogonProcess( &origin, &lsa, &mode ))) { fprintf( out, "register error 0x%08lx\n", st ); return; }
    if ((st = LsaLookupAuthenticationPackage( lsa, &pkg_name, &pkg ))) { fprintf( out, "package error 0x%08lx\n", st ); goto done; }
    AllocateLocallyUniqueId( &source.SourceIdentifier );
    st = LsaLogonUser( lsa, &origin, Network, pkg, &logon, sizeof(logon), NULL, &source, &profile, &profile_len, &luid,
                       &token, &limits, &sub );
    if (st) { fprintf( out, "S4U logon error 0x%08lx sub 0x%08lx\n", st, sub ); goto done; }
    if (profile) LsaFreeReturnBuffer( profile );
    if (!ImpersonateLoggedOnUser( token )) { fprintf( out, "impersonate error %lu\n", GetLastError() ); goto done; }
    who();
    prot( "svc_s4u_b", FALSE );
    unprot( "svc_s4u_b", FALSE );
    RevertToSelf();
done:
    if (token) CloseHandle( token );
    LsaDeregisterLogonProcess( lsa );
}

static void WINAPI svc_ctrl( DWORD code ) { (void)code; }

static void WINAPI svc_main( DWORD argc, WCHAR **argv )
{
    static const char *labels[] = { "impersonation", "identification", "anonymous" };
    WCHAR args_path[MAX_PATH];
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    HANDLE pipe, f;
    DWORD got = 0;
    int i;

    svc_handle = RegisterServiceCtrlHandlerW( L"", svc_ctrl );
    SetServiceStatus( svc_handle, &svc_status );
    if (open_out( L"svc.txt" ))
    {
        fprintf( out, "== SYSTEM, no impersonation\n" );
        who();
        unprot( "a_mach", FALSE );                 /* 2: SYSTEM and A's machine blob */
        unprot( "a_user", FALSE );                 /* SYSTEM and A's user blob */
        prot( "svc_system", FALSE );
        unprot( "svc_system", FALSE );
        fflush( out );
        swprintf( args_path, MAX_PATH, DIR_W L"\\svc-args.txt" );
        if ((f = CreateFileW( args_path, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL )) != INVALID_HANDLE_VALUE)
        {
            ReadFile( f, b_name, sizeof(b_name) - 1, &got, NULL );
            b_name[got] = 0;
            b_name[strcspn( b_name, "\r\n" )] = 0;
            CloseHandle( f );
        }
        /* 6: authenticated users may connect */
        ConvertStringSecurityDescriptorToSecurityDescriptorW( L"D:(A;;GA;;;SY)(A;;GRGW;;;AU)", SDDL_REVISION_1,
                                                              &sa.lpSecurityDescriptor, NULL );
        pipe = CreateNamedPipeW( PIPE_W, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 64, 64, 0, &sa );
        if (pipe == INVALID_HANDLE_VALUE) fprintf( out, "pipe error %lu\n", GetLastError() );
        else
        {
            for (i = 0; i < 3; i++) { serve_one( pipe, labels[i] ); fflush( out ); }
            CloseHandle( pipe );
        }
        s4u_b();
        fprintf( out, "done\n" );
        fclose( out );
    }
    svc_status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus( svc_handle, &svc_status );
}

static void client( const char *level )
{
    DWORD sqos = SECURITY_SQOS_PRESENT | (!strcmp( level, "identification" ) ? SECURITY_IDENTIFICATION :
                                          !strcmp( level, "anonymous" ) ? SECURITY_ANONYMOUS : SECURITY_IMPERSONATION);
    HANDLE pipe = INVALID_HANDLE_VALUE;
    char byte = 1;
    DWORD got;
    int i;

    for (i = 0; i < 100 && pipe == INVALID_HANDLE_VALUE; i++)
    {
        pipe = CreateFileW( PIPE_W, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, sqos, NULL );
        if (pipe == INVALID_HANDLE_VALUE) { WaitNamedPipeW( PIPE_W, 200 ); Sleep( 100 ); }
    }
    if (pipe == INVALID_HANDLE_VALUE) { printf( "client %s: open error %lu\n", level, GetLastError() ); return; }
    WriteFile( pipe, &byte, 1, &got, NULL );
    ReadFile( pipe, &byte, 1, &got, NULL );        /* the service's answer: it is done with this connection */
    CloseHandle( pipe );
    printf( "client %s: done\n", level );
}

/* as A elevated: a uniquely named service running this exe as LocalSystem; three clients; the service deleted */
static int do_svc_run( const char *b )
{
    static const char *levels[] = { "impersonation", "identification", "anonymous" };
    WCHAR name[64], cmd[MAX_PATH + 16], args_path[MAX_PATH];
    SC_HANDLE scm, svc;
    SERVICE_STATUS st;
    HANDLE f;
    DWORD done;
    int i;

    swprintf( exe_copy, MAX_PATH, DIR_W L"\\dpapiprobe.exe" );
    swprintf( args_path, MAX_PATH, DIR_W L"\\svc-args.txt" );
    if ((f = CreateFileW( args_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL )) != INVALID_HANDLE_VALUE)
    { WriteFile( f, b, strlen( b ), &done, NULL ); CloseHandle( f ); }
    swprintf( name, ARRAYSIZE(name), L"WexDpapiProbe%08lx", GetTickCount() ^ GetCurrentProcessId() );
    swprintf( cmd, ARRAYSIZE(cmd), L"\"%ls\" svc", exe_copy );
    if (!(scm = OpenSCManagerW( NULL, NULL, SC_MANAGER_CREATE_SERVICE ))) { printf( "scm error %lu\n", GetLastError() ); return 1; }
    svc = CreateServiceW( scm, name, name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                          SERVICE_ERROR_IGNORE, cmd, NULL, NULL, NULL, NULL, NULL );
    if (!svc) { printf( "create service error %lu\n", GetLastError() ); CloseServiceHandle( scm ); return 1; }
    printf( "service %ls created\n", name );
    if (!StartServiceW( svc, 0, NULL )) printf( "start error %lu\n", GetLastError() );
    else
    {
        for (i = 0; i < 3; i++) client( levels[i] );
        for (i = 0; i < 300; i++)
        {
            if (QueryServiceStatus( svc, &st ) && st.dwCurrentState == SERVICE_STOPPED) break;
            Sleep( 200 );
        }
        printf( "service state %lu\n", st.dwCurrentState );
    }
    ControlService( svc, SERVICE_CONTROL_STOP, &st );
    printf( "delete %s\n", DeleteService( svc ) ? "ok" : "FAILED" );
    CloseServiceHandle( svc );
    CloseServiceHandle( scm );
    DeleteFileW( args_path );
    return 0;
}

/* measurement 7: the caller changes its own password (old one known). The passwords come from the environment
 * (WEX_PW_OLD, WEX_PW_NEW, set by the broker's job), are never printed, and are wiped after the call */
static int do_chpw(void)
{
    WCHAR user[256], oldpw[256], newpw[256];
    DWORD n = ARRAYSIZE(user), st;

    if (!GetUserNameW( user, &n ) ||
        !GetEnvironmentVariableW( L"WEX_PW_OLD", oldpw, ARRAYSIZE(oldpw) ) ||
        !GetEnvironmentVariableW( L"WEX_PW_NEW", newpw, ARRAYSIZE(newpw) ))
    { printf( "chpw: missing user or WEX_PW_OLD/WEX_PW_NEW\n" ); return 1; }
    st = NetUserChangePassword( NULL, user, oldpw, newpw );
    SecureZeroMemory( oldpw, sizeof(oldpw) );
    SecureZeroMemory( newpw, sizeof(newpw) );
    printf( "chpw: status %lu\n", st );
    return st != 0;
}

static int do_cleanup(void)
{
    WIN32_FIND_DATAW fd;
    WCHAR path[MAX_PATH];
    HANDLE h = FindFirstFileW( DIR_W L"\\*", &fd );

    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            swprintf( path, MAX_PATH, DIR_W L"\\%ls", fd.cFileName );
            DeleteFileW( path );
        } while (FindNextFileW( h, &fd ));
        FindClose( h );
    }
    printf( "cleanup %s\n", RemoveDirectoryW( DIR_W ) ? "ok" : "FAILED" );
    return 0;
}

int main( int argc, char **argv )
{
    static SERVICE_TABLE_ENTRYW table[] = { { (WCHAR *)L"", svc_main }, { NULL, NULL } };

    if (argc >= 2 && !strcmp( argv[1], "child" )) return do_child( argc, argv );
    if (argc == 2 && !strcmp( argv[1], "svc" )) return !StartServiceCtrlDispatcherW( table );
    if (argc == 2 && !strcmp( argv[1], "setup" )) return do_setup();
    if (argc == 2 && !strcmp( argv[1], "as-a" )) return do_as_a();
    if (argc == 2 && !strcmp( argv[1], "as-b" )) return do_as_b();
    if (argc == 3 && !strcmp( argv[1], "svc-run" )) return do_svc_run( argv[2] );
    if (argc == 2 && !strcmp( argv[1], "cleanup" )) return do_cleanup();
    if (argc == 2 && !strcmp( argv[1], "chpw" )) return do_chpw();
    fprintf( stderr, "usage: dpapiprobe.exe setup|as-a|as-b|svc-run B-NAME|cleanup\n" );
    return 2;
}
