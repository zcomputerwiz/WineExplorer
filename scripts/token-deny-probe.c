/*
 * Probe: a program whose token has its own user for denial only (CreateRestrictedToken with the user in SidsToDisable),
 * and what that user may still open: registry keys, a named pipe, a named event.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 *
 * Usage: probe.exe <mode>
 *   keys HKCU|HKLM      make volatile keys of its own below Software\WexTokenDeny, open them itself, then start itself with
 *                       the restricted token (keys-child) for the same opens; removes the keys. "keys=PASS" or "keys=FAIL"
 *   keys-child ROOT SID (started by keys)
 *   run MODE ARGS...    start itself in MODE with the restricted token; its output and exit code are the child's
 *   child MODE ARGS...  the same with its own token as it is
 *   exec PROGRAM ARG    (suite only) start another program with the restricted token
 *   serve-pipe NAME SDDL SECONDS     serve \\.\pipe\lrpc\NAME; prints "serving"
 *   open-pipe NAME      open it for reading and writing: "pipe=ERROR"
 *   serve-event NAME SDDL SECONDS    make the event Global\NAME; prints "serving"
 *   open-event NAME     open it for EVENT_MODIFY_STATE: "event=ERROR"
 *   serve-key PATH SDDL SECONDS      make the volatile key PATH (HKLM\... or HKU\...); prints "serving", removes it at the end
 *   open-key PATH       open it for reading: "key=ERROR"
 *   own-pipe NAME, own-key PATH      open it for READ_CONTROL and WRITE_DAC, the rights of an owner: as open-pipe and open-key
 *   package SID MODE ARGS...         MODE while the thread has an AppContainer token of its own user that names the package SID
 *                       and the capability S-1-15-3-1 (NtCreateLowBoxToken: any program may name any package)
 * The keys mode is the same on Windows, for an ordinary user with HKCU.
 */
#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static int failures;

static void check( int ok, const char *who, const char *what, unsigned long got )
{
    printf( "%s %s: %s (error %lu)\n", ok ? "ok" : "FAIL", who, what, got );
    fflush( stdout );
    if (!ok) failures++;
}

static BOOL my_sid( WCHAR *str, unsigned int count )
{
    char buffer[256];
    HANDLE token;
    DWORD size;
    WCHAR *sid;
    BOOL ret = FALSE;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    if (GetTokenInformation( token, TokenUser, buffer, sizeof(buffer), &size ) &&
        ConvertSidToStringSidW( ((TOKEN_USER *)buffer)->User.Sid, &sid ))
    {
        ret = lstrlenW( sid ) < count;
        if (ret) lstrcpyW( str, sid );
        LocalFree( sid );
    }
    CloseHandle( token );
    return ret;
}

/* is the user of this program's token for denial only? By the pseudo handle: the token's own DACL may be closed to it */
static BOOL user_is_deny_only( void )
{
    char buffer[256];
    DWORD size;

    if (!GetTokenInformation( (HANDLE)(LONG_PTR)-4, TokenUser, buffer, sizeof(buffer), &size )) return FALSE;
    return (((TOKEN_USER *)buffer)->User.Attributes & SE_GROUP_USE_FOR_DENY_ONLY) != 0;
}

/* start PROGRAM (NULL: this one) with ARGS and a copy of the token, RESTRICTED: one whose user is for denial only; its exit
 * code, or -1 */
static int run_program( const WCHAR *program, const WCHAR *args, BOOL restricted )
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    SID_AND_ATTRIBUTES disable = { 0 };
    HANDLE token, copy;
    WCHAR path[MAX_PATH], cmdline[2048], sid[128];
    DWORD code = -1;
    BOOL ret;

    if (!my_sid( sid, 128 ) || !ConvertStringSidToSidW( sid, &disable.Sid )) return -1;
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &token )) return -1;
    if (!CreateRestrictedToken( token, 0, restricted, &disable, 0, NULL, 0, NULL, &copy ))
    {
        printf( "FAIL no copy of the token (error %lu)\n", GetLastError() );
        return -1;
    }
    if (program) lstrcpynW( path, program, MAX_PATH );
    else GetModuleFileNameW( NULL, path, MAX_PATH );
    swprintf( cmdline, 2048, L"\"%ls\" %ls", path, args );
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle( STD_INPUT_HANDLE );
    si.hStdOutput = GetStdHandle( STD_OUTPUT_HANDLE );
    si.hStdError = GetStdHandle( STD_ERROR_HANDLE );
    SetHandleInformation( si.hStdOutput, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT );
    fflush( stdout );
    ret = CreateProcessAsUserW( copy, path, cmdline, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi );
    if (!ret) printf( "FAIL the program does not start (error %lu)\n", GetLastError() );
    else
    {
        if (WaitForSingleObject( pi.hProcess, 60000 )) printf( "FAIL the program does not end\n" );
        else GetExitCodeProcess( pi.hProcess, &code );
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
    }
    fflush( stdout );
    CloseHandle( copy );
    CloseHandle( token );
    LocalFree( disable.Sid );
    return code;
}

/* the keys: a name, its DACL (%ls: the user), and what the user and the restricted program may do with it */
static const struct
{
    const WCHAR *name;
    const WCHAR *sddl;
    REGSAM access;
    LSTATUS user, restricted;
    const char *what;
}
tests[] =
{
    { L"user",  L"D:P(A;;KA;;;%ls)", KEY_READ, 0, ERROR_ACCESS_DENIED, "a key for the user only" },
    { L"all",   L"D:P(A;;KR;;;WD)(A;;KA;;;%ls)", KEY_READ, 0, 0, "a key that everybody may read" },
    { L"all",   L"D:P(A;;KR;;;WD)(A;;KA;;;%ls)", KEY_SET_VALUE, 0, ERROR_ACCESS_DENIED, "writing to that key, which only the user may" },
    { L"deny",  L"D:P(D;;KR;;;%ls)(A;;KR;;;WD)", KEY_READ, ERROR_ACCESS_DENIED, ERROR_ACCESS_DENIED, "a key denied to the user" },
    { L"owner", L"D:P(A;;0x1;;;WD)", KEY_QUERY_VALUE, 0, 0, "a value of a key that the user owns" },
    { L"owner", L"D:P(A;;0x1;;;WD)", READ_CONTROL, 0, ERROR_ACCESS_DENIED, "the owner's right to read its descriptor" },
    { L"owner", L"D:P(A;;0x1;;;WD)", WRITE_DAC, 0, ERROR_ACCESS_DENIED, "the owner's right to change its DACL" },
};

static void open_keys( HKEY root, const char *who, BOOL restricted )
{
    unsigned int i;

    for (i = 0; i < ARRAYSIZE(tests); i++)
    {
        LSTATUS err, want = restricted ? tests[i].restricted : tests[i].user;
        HKEY key;

        if (!(err = RegOpenKeyExW( root, tests[i].name, 0, tests[i].access, &key ))) RegCloseKey( key );
        check( err == want, who, tests[i].what, err );
    }
}

static int mode_keys( const WCHAR *root_name )
{
    BOOL machine = !lstrcmpiW( root_name, L"HKLM" );
    WCHAR sid[128], args[256];
    HKEY root, key;
    unsigned int i;
    LSTATUS err;

    if (!my_sid( sid, 128 )) return 1;
    printf( "user=%ls\n", sid );
    if ((err = RegCreateKeyExW( machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, L"Software\\WexTokenDeny", 0, NULL,
                                REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &root, NULL )))
    {
        check( 0, "the user", "make Software\\WexTokenDeny", err );
        return 1;
    }
    for (i = 0; i < ARRAYSIZE(tests); i++)
    {
        SECURITY_ATTRIBUTES sa = { sizeof(sa) };
        WCHAR sddl[256], full[300];

        if (i && !lstrcmpW( tests[i].name, tests[i - 1].name )) continue;
        swprintf( sddl, 256, tests[i].sddl, sid );
        swprintf( full, 300, L"O:%ls%ls", sid, sddl );
        ConvertStringSecurityDescriptorToSecurityDescriptorW( full, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL );
        err = RegCreateKeyExW( root, tests[i].name, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, &sa, &key, NULL );
        LocalFree( sa.lpSecurityDescriptor );
        if (err) check( 0, "the user", "make a key", err );
        else RegCloseKey( key );
    }
    open_keys( root, "the user", FALSE );
    swprintf( args, 256, L"keys-child %ls %ls", root_name, sid );
    if (run_program( NULL, args, TRUE )) failures++;

    /* they are volatile and ours: the owner gives itself the right to delete them */
    for (i = 0; i < ARRAYSIZE(tests); i++)
    {
        PSECURITY_DESCRIPTOR sd;
        WCHAR sddl[200];

        if (RegOpenKeyExW( root, tests[i].name, 0, WRITE_DAC, &key )) continue;
        swprintf( sddl, 200, L"D:P(A;;KA;;;%ls)", sid );
        ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sd, NULL );
        RegSetKeySecurity( key, DACL_SECURITY_INFORMATION, sd );
        LocalFree( sd );
        RegCloseKey( key );
        RegDeleteKeyW( root, tests[i].name );
    }
    RegCloseKey( root );
    err = RegDeleteKeyW( machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, L"Software\\WexTokenDeny" );
    check( !err, "the user", "remove the keys", err );
    return failures;
}

static int mode_keys_child( const WCHAR *root_name, const WCHAR *sid )
{
    WCHAR path[300];
    LSTATUS err;
    HKEY root;

    check( user_is_deny_only(), "the restricted program", "its user is for denial only", 0 );
    /* by the full path: HKCU itself may be closed to it. MAXIMUM_ALLOWED needs no right of its own */
    if (!lstrcmpiW( root_name, L"HKLM" )) swprintf( path, 300, L"Software\\WexTokenDeny\\" );
    else swprintf( path, 300, L"%ls\\Software\\WexTokenDeny\\", sid );
    {
        unsigned int i;

        root = !lstrcmpiW( root_name, L"HKLM" ) ? HKEY_LOCAL_MACHINE : HKEY_USERS;
        for (i = 0; i < ARRAYSIZE(tests); i++)
        {
            WCHAR name[340];
            HKEY key;

            swprintf( name, 340, L"%ls%ls", path, tests[i].name );
            if (!(err = RegOpenKeyExW( root, name, 0, tests[i].access, &key ))) RegCloseKey( key );
            check( err == tests[i].restricted, "the restricted program", tests[i].what, err );
        }
    }
    return failures;
}

/* only a program with this privilege switched on may make somebody else the owner of what it makes */
static void allow_any_owner(void)
{
    TOKEN_PRIVILEGES privs = { 1 };
    HANDLE token;

    privs.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueW( NULL, SE_RESTORE_NAME, &privs.Privileges[0].Luid ) ||
        !OpenProcessToken( GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token ))
        return;
    AdjustTokenPrivileges( token, FALSE, &privs, 0, NULL, NULL );
    CloseHandle( token );
}

static int mode_serve( BOOL pipe, const WCHAR *name, const WCHAR *sddl, DWORD seconds )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    WCHAR path[200];
    HANDLE handle;
    DWORD end = GetTickCount() + seconds * 1000;

    allow_any_owner();
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL ))
        return 1;
    if (!pipe)
    {
        swprintf( path, 200, L"Global\\%ls", name );
        if (!(handle = CreateEventW( &sa, TRUE, FALSE, path ))) { printf( "error=%lu\n", GetLastError() ); return 1; }
        printf( "serving\n" );
        fflush( stdout );
        Sleep( seconds * 1000 );
        return 0;
    }
    swprintf( path, 200, L"\\\\.\\pipe\\lrpc\\%ls", name );
    handle = CreateNamedPipeW( path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, &sa );
    if (handle == INVALID_HANDLE_VALUE) { printf( "error=%lu\n", GetLastError() ); return 1; }
    printf( "serving\n" );
    fflush( stdout );
    while ((int)(end - GetTickCount()) > 0)
    {
        if (ConnectNamedPipe( handle, NULL ) || GetLastError() == ERROR_PIPE_CONNECTED) Sleep( 100 );
        DisconnectNamedPipe( handle );
    }
    return 0;
}

/* CreateFile asks for FILE_READ_ATTRIBUTES and SYNCHRONIZE as well, which an owner has no right to */
static DWORD open_exactly( const WCHAR *path, DWORD access, HANDLE *handle )
{
    NTSTATUS (WINAPI *open)( HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, IO_STATUS_BLOCK *, ULONG, ULONG );
    ULONG (WINAPI *to_error)( NTSTATUS );
    OBJECT_ATTRIBUTES attr = { sizeof(attr) };
    UNICODE_STRING name;
    IO_STATUS_BLOCK io;
    WCHAR nt_path[220];

    open = (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtOpenFile" );
    to_error = (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "RtlNtStatusToDosError" );
    swprintf( nt_path, 220, L"\\??\\pipe\\%ls", path + 9 );   /* behind \\.\pipe\ */
    name.Buffer = nt_path;
    name.Length = lstrlenW( nt_path ) * sizeof(WCHAR);
    name.MaximumLength = name.Length + sizeof(WCHAR);
    attr.ObjectName = &name;
    attr.Attributes = OBJ_CASE_INSENSITIVE;
    return to_error( open( handle, access, &attr, &io, FILE_SHARE_READ | FILE_SHARE_WRITE, 0 ));
}

static int mode_open( BOOL pipe, const WCHAR *name, DWORD access )
{
    unsigned int i;
    WCHAR path[200];
    HANDLE handle;
    DWORD err = 0;

    if (pipe)
    {
        swprintf( path, 200, L"\\\\.\\pipe\\lrpc\\%ls", name );
        for (i = 0; i < 50; i++)  /* its one instance may still be with the client before */
        {
            if (access & GENERIC_READ)
            {
                handle = CreateFileW( path, access, 0, NULL, OPEN_EXISTING, 0, NULL );
                err = handle == INVALID_HANDLE_VALUE ? GetLastError() : 0;
            }
            else err = open_exactly( path, access, &handle );
            if (err != ERROR_PIPE_BUSY) break;
            Sleep( 100 );
        }
    }
    else
    {
        swprintf( path, 200, L"Global\\%ls", name );
        if (!(handle = OpenEventW( EVENT_MODIFY_STATE, FALSE, path ))) err = GetLastError();
    }
    if (!err) CloseHandle( handle );
    printf( "%s=%lu denyonly=%d\n", pipe ? "pipe" : "event", err, user_is_deny_only() );
    return 0;
}

/* the root of PATH, and PATH behind it */
static HKEY key_root( const WCHAR **path )
{
    HKEY root = !wcsncmp( *path, L"HKU\\", 4 ) ? HKEY_USERS : HKEY_LOCAL_MACHINE;

    *path = wcschr( *path, '\\' ) + 1;
    return root;
}

static int mode_serve_key( const WCHAR *path, const WCHAR *sddl, DWORD seconds )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    HKEY root = key_root( &path ), key;
    LSTATUS err;

    allow_any_owner();
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL ))
        return 1;
    if ((err = RegCreateKeyExW( root, path, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS | KEY_WOW64_64KEY, &sa, &key, NULL )))
    {
        printf( "error=%lu\n", err );
        return 1;
    }
    printf( "serving\n" );
    fflush( stdout );
    Sleep( seconds * 1000 );
    RegCloseKey( key );
    RegDeleteKeyExW( root, path, KEY_WOW64_64KEY, 0 );
    return 0;
}

static int mode_open_key( const WCHAR *path, REGSAM access )
{
    HKEY root = key_root( &path ), key;
    LSTATUS err = RegOpenKeyExW( root, path, 0, access | KEY_WOW64_64KEY, &key );

    if (!err) RegCloseKey( key );
    printf( "key=%lu\n", err );
    return 0;
}

static BOOL be_in_package( const WCHAR *sid )
{
    NTSTATUS (WINAPI *create)( HANDLE *, HANDLE, ACCESS_MASK, OBJECT_ATTRIBUTES *, PSID, ULONG, SID_AND_ATTRIBUTES *, ULONG, HANDLE * );
    SID_AND_ATTRIBUTES cap = { NULL, SE_GROUP_ENABLED };
    HANDLE token, lowbox = NULL, thread_token = NULL;
    NTSTATUS status;
    PSID package;
    BOOL ret;

    create = (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtCreateLowBoxToken" );
    if (!create || !ConvertStringSidToSidW( sid, &package ) || !ConvertStringSidToSidW( L"S-1-15-3-1", &cap.Sid ) ||
        !OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &token ))
    {
        printf( "FAIL no AppContainer tokens here\n" );
        return FALSE;
    }
    if ((status = create( &lowbox, token, TOKEN_ALL_ACCESS, NULL, package, 1, &cap, 0, NULL )))
    {
        printf( "FAIL no AppContainer token (status %08lx)\n", (unsigned long)status );
        return FALSE;
    }
    ret = DuplicateTokenEx( lowbox, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &thread_token ) &&
          SetThreadToken( NULL, thread_token );
    if (!ret) printf( "FAIL the thread does not take the token (error %lu)\n", GetLastError() );
    if (thread_token) CloseHandle( thread_token );
    CloseHandle( lowbox );
    CloseHandle( token );
    LocalFree( cap.Sid );
    LocalFree( package );
    return ret;
}

int wmain( int argc, WCHAR **argv )
{
    const WCHAR *mode = argc > 1 ? argv[1] : L"";
    int ret;

    if (!lstrcmpW( mode, L"package" ) && argc > 3)
    {
        if (!be_in_package( argv[2] )) return 1;
        argv += 2;
        argc -= 2;
        mode = argv[1];
    }
    if (!lstrcmpW( mode, L"keys" ) && argc > 2)
    {
        ret = mode_keys( argv[2] );
        printf( "keys=%s\n", ret ? "FAIL" : "PASS" );
        return !!ret;
    }
    if (!lstrcmpW( mode, L"keys-child" ) && argc > 3) return !!mode_keys_child( argv[2], argv[3] );
    if ((!lstrcmpW( mode, L"run" ) || !lstrcmpW( mode, L"child" )) && argc > 2)
    {
        WCHAR args[1024] = L"";
        int i;

        for (i = 2; i < argc; i++)
        {
            if (lstrlenW( args ) + lstrlenW( argv[i] ) + 4 > 1024) return 2;
            swprintf( args + lstrlenW( args ), 1024 - lstrlenW( args ), L"%ls\"%ls\"", i > 2 ? L" " : L"", argv[i] );
        }
        return run_program( NULL, args, !lstrcmpW( mode, L"run" ) );
    }
    if (!lstrcmpW( mode, L"exec" ) && argc > 3) return run_program( argv[2], argv[3], TRUE );
    if (!lstrcmpW( mode, L"serve-pipe" ) && argc > 4) return mode_serve( TRUE, argv[2], argv[3], _wtoi( argv[4] ) );
    if (!lstrcmpW( mode, L"serve-event" ) && argc > 4) return mode_serve( FALSE, argv[2], argv[3], _wtoi( argv[4] ) );
    if (!lstrcmpW( mode, L"open-pipe" ) && argc > 2) return mode_open( TRUE, argv[2], GENERIC_READ | GENERIC_WRITE );
    if (!lstrcmpW( mode, L"own-pipe" ) && argc > 2) return mode_open( TRUE, argv[2], READ_CONTROL | WRITE_DAC );
    if (!lstrcmpW( mode, L"open-event" ) && argc > 2) return mode_open( FALSE, argv[2], 0 );
    if (!lstrcmpW( mode, L"serve-key" ) && argc > 4 && wcschr( argv[2], '\\' ))
        return mode_serve_key( argv[2], argv[3], _wtoi( argv[4] ) );
    if (!lstrcmpW( mode, L"open-key" ) && argc > 2 && wcschr( argv[2], '\\' )) return mode_open_key( argv[2], KEY_READ );
    if (!lstrcmpW( mode, L"own-key" ) && argc > 2 && wcschr( argv[2], '\\' )) return mode_open_key( argv[2], READ_CONTROL | WRITE_DAC );
    printf( "usage: probe <keys HKCU|HKLM|run MODE...|package SID MODE...|serve-pipe|serve-event|serve-key NAME SDDL SECONDS|"
            "open-pipe|open-event|open-key NAME>\n" );
    return 2;
}
