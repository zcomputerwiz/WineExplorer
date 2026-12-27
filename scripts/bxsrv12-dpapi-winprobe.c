/*
 * WineExplorer Desktop Environment - Windows probe for BXSRV-12 (docs/DPAPI_SECRETS.md, section 8): what
 * CryptProtectData and CryptUnprotectData give across users, scopes, integrity levels, AppContainer and impersonation.
 * Build (reproducible: no PE time stamp, so the same toolchain gives the same bytes):
 *   x86_64-w64-mingw32-gcc -O1 -Wall -Wl,--no-insert-timestamp -o dpapiprobe.exe dpapiprobe.c -lcrypt32 -ladvapi32
 *   -luserenv -lsecur32 -lnetapi32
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
 *   dpapiprobe.exe setup            as A: makes the shared folder (users, Low and AppContainers may add files and
 *                                   change only their own), copies the exe there for the Low and AppContainer children
 *   dpapiprobe.exe as-a             as A, medium: measurements 1-3, 5 (A's side), output as-a.txt
 *   dpapiprobe.exe as-b             as B, medium: measurements 1-2 (B's side), output as-b.txt
 *   dpapiprobe.exe svc-run B-NAME   as A, elevated, from the staged copy (never the shared folder): copies itself into
 *                                   a new administrators-only folder and runs from there a uniquely named LocalSystem
 *                                   service (measurements 2, 4, 6) with B-NAME (not logged on, for the S4U case) and a
 *                                   random pipe name as start arguments; connects as A at three impersonation levels
 *                                   to that service's process only; waits for it to end; prints the service's output;
 *                                   deletes the service and its folder. Each connection waits at most 30 s; a stop
 *                                   request ends the service
 *   dpapiprobe.exe cleanup          as A, elevated: deletes the shared folder
 *   dpapiprobe.exe child STEPS...   one process's steps, output to stdout: p:NAME (protect, user scope), pm:NAME
 *                                   (machine scope), u:NAME (unprotect), uv:NAME (with VERIFY_PROTECTION); used for
 *                                   the throwaway account T in measurements 7-10
 *   dpapiprobe.exe chpw             as T: T changes its own password from WEX_PW_OLD to WEX_PW_NEW (environment,
 *                                   never printed)
 *   dpapiprobe.exe setpw T          as A, elevated: resets T's password to WEX_PW_NEW (NetUserSetInfo 1003)
 *   dpapiprobe.exe setpw-blank T    as A, elevated: sets T's password to blank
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

    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ))
    {
        /* impersonating, but the token cannot be opened (anonymous): never fall back to the process's token */
        if (GetLastError() != ERROR_NO_TOKEN) { fprintf( out, "  thread token not openable (error %lu)\n", GetLastError() ); return; }
        if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return;
    }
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

/* reads NAME.bin (made by this probe, at most SIZE bytes) from the shared folder */
static BOOL load_blob( const char *name, BYTE *data, DWORD size, DWORD *got )
{
    WCHAR path[MAX_PATH];
    HANDLE file;

    *got = 0;
    path_of( name, path );
    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) { fprintf( out, "unprot %s: no blob (open error %lu)\n", name, GetLastError() ); return FALSE; }
    ReadFile( file, data, size, got, NULL );
    CloseHandle( file );
    return TRUE;
}

/* unprotects a blob in memory; VERIFY adds CRYPTPROTECT_VERIFY_PROTECTION */
static void unprot_data( const char *name, BYTE *data, DWORD len, BOOL verify )
{
    DATA_BLOB in = { len, data }, plain = { 0 };
    DWORD err;
    BOOL ok;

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

/* unprotects NAME.bin (made by this probe) */
static void unprot( const char *name, BOOL verify )
{
    BYTE data[4096];
    DWORD got;

    if (load_blob( name, data, sizeof(data), &got )) unprot_data( name, data, got, verify );
}

/* protects the test string in user scope and unprotects it again, in memory only (no file under impersonation) */
static void roundtrip( const char *name )
{
    DATA_BLOB in = { sizeof(TEST_DATA), (BYTE *)TEST_DATA }, blob = { 0 };
    DWORD err = 0;
    BOOL ok;

    ok = CryptProtectData( &in, L"wex", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &blob );
    if (!ok) err = GetLastError();
    fprintf( out, "prot %s scope=user (memory): %s err=%lu (0x%08lx)\n", name, ok ? "ok" : "FAILED", err, err );
    if (!ok) return;
    unprot_data( name, blob.pbData, blob.cbData, FALSE );
    LocalFree( blob.pbData );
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

static BOOL open_out( const WCHAR *dir, const WCHAR *name )
{
    WCHAR path[MAX_PATH];

    swprintf( path, MAX_PATH, L"%ls\\%ls", dir, name );
    swprintf( exe_copy, MAX_PATH, DIR_W L"\\dpapiprobe.exe" );
    return (out = _wfopen( path, L"w" )) != NULL;
}

/* the shared folder: authenticated users and AppContainers may list it and add files (no subfolders, no deleting or
 * renaming others' files), read every file and change only the files they created; SYSTEM and administrators full;
 * low integrity may write. The SYSTEM service never runs from here (svc-run, R1) */
static int do_setup(void)
{
    static const WCHAR sddl[] = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;;0x1200ab;;;AU)(A;;0x1200ab;;;AC)"
                                L"(A;OIIO;FA;;;CO)(A;OIIO;FRFX;;;AU)(A;OIIO;FRFX;;;AC)S:(ML;OICI;NW;;;LW)";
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
    if (!open_out( DIR_W, L"as-a.txt" )) return 1;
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
    if (!open_out( DIR_W, L"as-b.txt" )) return 1;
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
static SERVICE_STATUS svc_status = { SERVICE_WIN32_OWN_PROCESS, SERVICE_RUNNING, SERVICE_ACCEPT_STOP, 0, 0, 0, 0 };
static HANDLE stop_event;
static WCHAR svc_dir[MAX_PATH];

static const char *level_name( SECURITY_IMPERSONATION_LEVEL l )
{
    return l == SecurityAnonymous ? "anonymous" : l == SecurityIdentification ? "identification" :
           l == SecurityImpersonation ? "impersonation" : l == SecurityDelegation ? "delegation" : "?";
}

/* prints the impersonation level of the thread's token; SID (optional) receives the token's user */
static void print_level( char *sid, size_t sid_len )
{
    HANDLE token;
    SECURITY_IMPERSONATION_LEVEL level = 0;
    BYTE buf[512];
    DWORD len, err;
    char *s;

    if (sid) sid[0] = 0;
    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ))
    {
        err = GetLastError();
        if (err == ERROR_CANT_OPEN_ANONYMOUS) fprintf( out, "  level=anonymous (token not openable)\n" );
        else fprintf( out, "  thread token error %lu\n", err );
        return;
    }
    if (GetTokenInformation( token, TokenImpersonationLevel, &level, sizeof(level), &len ))
        fprintf( out, "  level=%s\n", level_name( level ) );
    if (sid && GetTokenInformation( token, TokenUser, buf, sizeof(buf), &len ) &&
        ConvertSidToStringSidA( ((TOKEN_USER *)buf)->User.Sid, &s ))
    {
        snprintf( sid, sid_len, "%s", s );
        LocalFree( s );
    }
    CloseHandle( token );
}

/* whether HKEY_USERS\<SID> is loaded (open only, nothing read); called as SYSTEM, not impersonating */
static void hive_state( const char *label, const char *sid )
{
    HKEY key;
    LONG r;

    if (!sid || !sid[0]) { fprintf( out, "  hive of %s: SID unknown\n", label ); return; }
    r = RegOpenKeyExA( HKEY_USERS, sid, 0, KEY_QUERY_VALUE, &key );
    if (!r) { fprintf( out, "  hive of %s (%s): loaded\n", label, sid ); RegCloseKey( key ); }
    else fprintf( out, "  hive of %s (%s): not loaded (error %ld)\n", label, sid, r );
}

/* completes an overlapped pipe operation whose call returned OK: TRUE once it is done, FALSE after 30 s or a stop */
static BOOL finish_io( HANDLE pipe, OVERLAPPED *ov, BOOL ok, DWORD *got )
{
    HANDLE waits[2] = { ov->hEvent, stop_event };
    DWORD dummy, err;

    if (!got) got = &dummy;
    if (ok) return GetOverlappedResult( pipe, ov, got, FALSE );
    err = GetLastError();
    if (err == ERROR_PIPE_CONNECTED) return TRUE;
    if (err != ERROR_IO_PENDING) return FALSE;
    if (WaitForMultipleObjects( 2, waits, FALSE, 30000 ) == WAIT_OBJECT_0)
        return GetOverlappedResult( pipe, ov, got, FALSE );
    CancelIoEx( pipe, ov );
    GetOverlappedResult( pipe, ov, got, TRUE );
    SetLastError( WAIT_TIMEOUT );
    return FALSE;
}

static BOOL stopping(void)
{
    return WaitForSingleObject( stop_event, 0 ) == WAIT_OBJECT_0;
}

/* one client connection: impersonate it, protect and unprotect in memory, unprotect A's user blob from memory */
static void serve_one( HANDLE pipe, const char *label, BYTE *a_user, DWORD a_user_len )
{
    OVERLAPPED ov;
    char byte = 0, tag[64], sid[128];
    DWORD got = 0;

    fprintf( out, "== pipe client (%s)\n", label );
    memset( &ov, 0, sizeof(ov) );
    if (!(ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL ))) { fprintf( out, "event error %lu\n", GetLastError() ); return; }
    if (!finish_io( pipe, &ov, ConnectNamedPipe( pipe, &ov ), NULL ))
    {
        fprintf( out, "connect error %lu\n", GetLastError() );
        CloseHandle( ov.hEvent );
        return;
    }
    /* the client's byte: impersonation needs a read first */
    if (!finish_io( pipe, &ov, ReadFile( pipe, &byte, 1, NULL, &ov ), &got ) || got != 1)
        fprintf( out, "read error %lu\n", GetLastError() );
    else if (!ImpersonateNamedPipeClient( pipe )) fprintf( out, "impersonate error %lu\n", GetLastError() );
    else
    {
        print_level( sid, sizeof(sid) );
        who();
        snprintf( tag, sizeof(tag), "svc_imp_%s", label );
        roundtrip( tag );
        if (a_user) unprot_data( "a_user (from memory)", a_user, a_user_len, FALSE );
        RevertToSelf();
        hive_state( "the client", sid );            /* M2: whether A's profile is loaded */
        finish_io( pipe, &ov, WriteFile( pipe, &byte, 1, NULL, &ov ), &got );
        FlushFileBuffers( pipe );
    }
    DisconnectNamedPipe( pipe );
    CloseHandle( ov.hEvent );
}

/* 4: a token of B, who is not logged on (S4U: no password), impersonated */
static void s4u_b( const WCHAR *name )
{
    struct { MSV1_0_LOGON_SUBMIT_TYPE type; ULONG flags; UNICODE_STRING upn, domain; WCHAR buf[160]; } logon;
    WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1], domain_name[256];
    DWORD clen = ARRAYSIZE(computer), pkg, sid_size = SECURITY_MAX_SID_SIZE, dlen = ARRAYSIZE(domain_name);
    BYTE sid_buf[SECURITY_MAX_SID_SIZE];
    SID_NAME_USE use;
    HANDLE lsa, token = NULL;
    LSA_STRING origin = { 8, 9, (char *)"WexProbe" }, pkg_name;
    TOKEN_SOURCE source = { "WexProbe", { 0, 0 } };
    void *profile = NULL;
    ULONG profile_len;
    LUID luid;
    QUOTA_LIMITS limits;
    NTSTATUS st, sub;
    LSA_OPERATIONAL_MODE mode;
    char pkg_str[] = MSV1_0_PACKAGE_NAME, sid[128] = "";
    char *s;

    fprintf( out, "== S4U token of B (not logged on)\n" );
    if (!name || !name[0] || wcslen( name ) >= 64) { fprintf( out, "no B name\n" ); return; }
    /* R4: is B's hive loaded before the logon? */
    if (LookupAccountNameW( NULL, name, sid_buf, &sid_size, domain_name, &dlen, &use ) &&
        ConvertSidToStringSidA( sid_buf, &s ))
    {
        snprintf( sid, sizeof(sid), "%s", s );
        LocalFree( s );
    }
    else fprintf( out, "  lookup of B error %lu\n", GetLastError() );
    hive_state( "B before the logon", sid );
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
    print_level( NULL, 0 );                         /* R4: impersonation, or identification (then = measurement 6) */
    who();
    roundtrip( "svc_s4u_b" );
    RevertToSelf();
    hive_state( "B after the S4U logon", sid );
done:
    if (token) CloseHandle( token );
    LsaDeregisterLogonProcess( lsa );
}

static void WINAPI svc_ctrl( DWORD code )
{
    if (code != SERVICE_CONTROL_STOP) return;
    svc_status.dwCurrentState = SERVICE_STOP_PENDING;
    svc_status.dwWaitHint = 35000;
    SetServiceStatus( svc_handle, &svc_status );
    SetEvent( stop_event );
}

/* argv: service name, B's account name, the pipe's name (both chosen by svc-run) */
static void WINAPI svc_main( DWORD argc, WCHAR **argv )
{
    static const char *labels[] = { "impersonation", "identification", "anonymous" };
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    BYTE a_user[4096];
    DWORD a_user_len = 0;
    HANDLE pipe;
    WCHAR *slash;
    int i;

    stop_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    svc_handle = RegisterServiceCtrlHandlerW( L"", svc_ctrl );
    SetServiceStatus( svc_handle, &svc_status );
    /* R1: output only into the service's own folder (administrators and SYSTEM only), next to this exe */
    GetModuleFileNameW( NULL, svc_dir, MAX_PATH );
    if ((slash = wcsrchr( svc_dir, '\\' ))) *slash = 0;
    if (stop_event && argc == 3 && wcslen( argv[1] ) < 64 && wcslen( argv[2] ) < 96 &&
        !wcsncmp( argv[2], L"\\\\.\\pipe\\WexDpapiProbe-", 23 ) && open_out( svc_dir, L"svc.txt" ))
    {
        fprintf( out, "== SYSTEM, no impersonation\n" );
        who();
        unprot( "a_mach", FALSE );                 /* 2: SYSTEM and A's machine blob (shared folder, read only) */
        unprot( "a_user", FALSE );                 /* SYSTEM and A's user blob */
        roundtrip( "svc_system" );
        if (!load_blob( "a_user", a_user, sizeof(a_user), &a_user_len )) a_user_len = 0;
        fflush( out );
        /* 6: only SYSTEM and administrators (the client is A, elevated); first instance, random name (R2) */
        ConvertStringSecurityDescriptorToSecurityDescriptorW( L"D:P(A;;GA;;;SY)(A;;GRGW;;;BA)", SDDL_REVISION_1,
                                                              &sa.lpSecurityDescriptor, NULL );
        pipe = CreateNamedPipeW( argv[2], PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
                                 PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 64, 64, 0, &sa );
        if (pipe == INVALID_HANDLE_VALUE) fprintf( out, "pipe error %lu\n", GetLastError() );
        else
        {
            for (i = 0; i < 3 && !stopping(); i++)
            {
                serve_one( pipe, labels[i], a_user_len ? a_user : NULL, a_user_len );
                fflush( out );
            }
            CloseHandle( pipe );
        }
        LocalFree( sa.lpSecurityDescriptor );
        SecureZeroMemory( a_user, sizeof(a_user) );
        if (!stopping()) s4u_b( argv[1] );
        fprintf( out, "%s\n", stopping() ? "stopped" : "done" );
        fclose( out );
    }
    svc_status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus( svc_handle, &svc_status );
}

static void client( const char *level, const WCHAR *pipe_name, DWORD svc_pid )
{
    DWORD sqos = SECURITY_SQOS_PRESENT | (!strcmp( level, "identification" ) ? SECURITY_IDENTIFICATION :
                                          !strcmp( level, "anonymous" ) ? SECURITY_ANONYMOUS : SECURITY_IMPERSONATION);
    HANDLE pipe = INVALID_HANDLE_VALUE;
    char byte = 1;
    DWORD got, pid = 0;
    int i;

    for (i = 0; i < 100 && pipe == INVALID_HANDLE_VALUE; i++)
    {
        pipe = CreateFileW( pipe_name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, sqos, NULL );
        if (pipe == INVALID_HANDLE_VALUE) { WaitNamedPipeW( pipe_name, 200 ); Sleep( 100 ); }
    }
    if (pipe == INVALID_HANDLE_VALUE) { printf( "client %s: open error %lu\n", level, GetLastError() ); return; }
    /* R2: write nothing unless the server is the service's process */
    if (!GetNamedPipeServerProcessId( pipe, &pid ) || pid != svc_pid)
    {
        printf( "client %s: pipe server pid %lu is not the service's %lu: not used\n", level, pid, svc_pid );
        CloseHandle( pipe );
        return;
    }
    WriteFile( pipe, &byte, 1, &got, NULL );
    ReadFile( pipe, &byte, 1, &got, NULL );        /* the service's answer: it is done with this connection */
    CloseHandle( pipe );
    printf( "client %s: done\n", level );
}

/* as A elevated, from the staged copy: copies this exe into a new administrators-only folder, runs it there as a
 * uniquely named LocalSystem service with B's name and a random pipe name as start arguments, connects three
 * clients, waits for the service process to end, prints its output, deletes the service and the folder */
static int do_svc_run( const char *b )
{
    static const char *levels[] = { "impersonation", "identification", "anonymous" };
    static const WCHAR svc_sddl[] = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    WCHAR name[64], pipe_name[96], cmd[MAX_PATH + 16], exe[MAX_PATH], svc_exe[MAX_PATH], txt[MAX_PATH], bw[64];
    const WCHAR *args[2] = { bw, pipe_name };
    SERVICE_STATUS_PROCESS ssp;
    SERVICE_STATUS st = { 0 };
    SC_HANDLE scm, svc;
    HANDLE proc = NULL, f;
    ULONG rnd[4];
    DWORD needed, got, svc_pid = 0;
    char buf[4096];
    int i;

    if (!b[0] || strlen( b ) >= ARRAYSIZE(bw)) { printf( "bad B name\n" ); return 2; }
    MultiByteToWideChar( CP_ACP, 0, b, -1, bw, ARRAYSIZE(bw) );
    if (!RtlGenRandom( rnd, sizeof(rnd) )) { printf( "random error\n" ); return 1; }
    swprintf( svc_dir, MAX_PATH, L"C:\\ProgramData\\WexDpapiProbeSvc-%08lx", rnd[0] );
    swprintf( pipe_name, ARRAYSIZE(pipe_name), L"\\\\.\\pipe\\WexDpapiProbe-%08lx%08lx", rnd[1], rnd[2] );
    swprintf( name, ARRAYSIZE(name), L"WexDpapiProbe%08lx", rnd[3] );
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( svc_sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL ))
    { printf( "sddl error %lu\n", GetLastError() ); return 1; }
    /* a new folder only: one that already exists may be someone else's */
    if (!CreateDirectoryW( svc_dir, &sa )) { printf( "svc folder error %lu\n", GetLastError() ); return 1; }
    LocalFree( sa.lpSecurityDescriptor );
    GetModuleFileNameW( NULL, exe, MAX_PATH );
    swprintf( svc_exe, MAX_PATH, L"%ls\\dpapiprobe.exe", svc_dir );
    swprintf( txt, MAX_PATH, L"%ls\\svc.txt", svc_dir );
    if (!CopyFileW( exe, svc_exe, TRUE )) { printf( "copy error %lu\n", GetLastError() ); goto remove_dir; }
    swprintf( cmd, ARRAYSIZE(cmd), L"\"%ls\" svc", svc_exe );
    if (!(scm = OpenSCManagerW( NULL, NULL, SC_MANAGER_CREATE_SERVICE ))) { printf( "scm error %lu\n", GetLastError() ); goto remove_dir; }
    svc = CreateServiceW( scm, name, name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                          SERVICE_ERROR_IGNORE, cmd, NULL, NULL, NULL, NULL, NULL );
    if (!svc) { printf( "create service error %lu\n", GetLastError() ); CloseServiceHandle( scm ); goto remove_dir; }
    printf( "service %ls created\n", name );
    if (!StartServiceW( svc, 2, args )) printf( "start error %lu\n", GetLastError() );
    else
    {
        for (i = 0; i < 150; i++)                   /* the service's process id, for the clients' check (R2) */
        {
            if (QueryServiceStatusEx( svc, SC_STATUS_PROCESS_INFO, (BYTE *)&ssp, sizeof(ssp), &needed ) &&
                ssp.dwProcessId && ssp.dwCurrentState != SERVICE_START_PENDING) { svc_pid = ssp.dwProcessId; break; }
            Sleep( 200 );
        }
        if (svc_pid) proc = OpenProcess( SYNCHRONIZE, FALSE, svc_pid );
        printf( "service pid %lu\n", svc_pid );
        for (i = 0; i < 3 && svc_pid; i++) client( levels[i], pipe_name, svc_pid );
        for (i = 0; i < 600; i++)                  /* up to 120 s: three 30 s connection limits and the S4U case */
        {
            if (QueryServiceStatus( svc, &st ) && st.dwCurrentState == SERVICE_STOPPED) break;
            Sleep( 200 );
        }
        if (st.dwCurrentState != SERVICE_STOPPED)   /* R3: a stop ends it within its 30 s wait */
        {
            printf( "service still running: stop sent\n" );
            ControlService( svc, SERVICE_CONTROL_STOP, &st );
        }
        if (proc)
        {
            printf( "service process %s\n", WaitForSingleObject( proc, 45000 ) == WAIT_OBJECT_0 ? "ended" : "STILL RUNNING" );
            CloseHandle( proc );
        }
    }
    printf( "delete %s\n", DeleteService( svc ) ? "ok" : "FAILED" );
    CloseServiceHandle( svc );
    CloseServiceHandle( scm );
    /* the service's output goes to stdout: nothing is written into the shared folder */
    if ((f = CreateFileW( txt, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL )) != INVALID_HANDLE_VALUE)
    {
        printf( "---- svc.txt\n" );
        while (ReadFile( f, buf, sizeof(buf), &got, NULL ) && got) fwrite( buf, 1, got, stdout );
        printf( "---- end of svc.txt\n" );
        CloseHandle( f );
    }
    else printf( "no svc.txt (error %lu)\n", GetLastError() );
    DeleteFileW( txt );
remove_dir:
    DeleteFileW( svc_exe );
    printf( "svc folder removed: %s\n", RemoveDirectoryW( svc_dir ) ? "ok" : "FAILED" );
    return 0;
}

/* a non-empty password from the job's environment; FALSE when it is missing, empty, or does not fit (then
 * GetEnvironmentVariableW returns the size it needs, ARRAYSIZE or more) */
static BOOL get_pw( const WCHAR *var, WCHAR *buf, DWORD size )
{
    DWORD len = GetEnvironmentVariableW( var, buf, size );

    if (len && len < size) return TRUE;
    SecureZeroMemory( buf, size * sizeof(WCHAR) );
    return FALSE;
}

/* measurement 7: the caller changes its own password (old one known). The passwords come from the environment
 * (WEX_PW_OLD, WEX_PW_NEW, set by the broker's job), are never printed, and are wiped after the call */
static int do_chpw(void)
{
    WCHAR user[256], oldpw[256], newpw[256];
    DWORD n = ARRAYSIZE(user), st;

    if (!GetUserNameW( user, &n ) || !get_pw( L"WEX_PW_OLD", oldpw, ARRAYSIZE(oldpw) ) ||
        !get_pw( L"WEX_PW_NEW", newpw, ARRAYSIZE(newpw) ))
    {
        SecureZeroMemory( oldpw, sizeof(oldpw) );
        printf( "chpw: missing user or WEX_PW_OLD/WEX_PW_NEW\n" );
        return 1;
    }
    st = NetUserChangePassword( NULL, user, oldpw, newpw );
    SecureZeroMemory( oldpw, sizeof(oldpw) );
    SecureZeroMemory( newpw, sizeof(newpw) );
    printf( "chpw: status %lu\n", st );
    return st != 0;
}

/* measurements 8-10: an administrator sets USER's password (a reset: NetUserSetInfo level 1003) from WEX_PW_NEW in
 * the environment, never on a command line, never printed; BLANK sets an empty password (measurement 10: an
 * environment variable cannot be empty) */
static int do_setpw( const char *user_a, BOOL blank )
{
    WCHAR user[64], pw[256] = { 0 };
    USER_INFO_1003 info;
    DWORD st, parm = 0;

    if (!user_a[0] || strlen( user_a ) >= ARRAYSIZE(user)) { printf( "setpw: bad user name\n" ); return 2; }
    MultiByteToWideChar( CP_ACP, 0, user_a, -1, user, ARRAYSIZE(user) );
    if (!blank && !get_pw( L"WEX_PW_NEW", pw, ARRAYSIZE(pw) )) { printf( "setpw: missing WEX_PW_NEW\n" ); return 1; }
    info.usri1003_password = pw;
    st = NetUserSetInfo( NULL, user, 1003, (BYTE *)&info, &parm );
    SecureZeroMemory( pw, sizeof(pw) );
    printf( "setpw: status %lu\n", st );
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
    if (argc == 3 && !strcmp( argv[1], "setpw" )) return do_setpw( argv[2], FALSE );
    if (argc == 3 && !strcmp( argv[1], "setpw-blank" )) return do_setpw( argv[2], TRUE );
    fprintf( stderr, "usage: dpapiprobe.exe setup|as-a|as-b|svc-run B-NAME|cleanup\n" );
    return 2;
}
