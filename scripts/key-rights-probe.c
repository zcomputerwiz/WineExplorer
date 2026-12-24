/*
 * Probe: which rights the registry asks for, and who may own an object. The same program runs on Windows (as an
 * ordinary user) and in scripts/test_sysrun_server.sh; every expectation was measured on Windows 11 on 2026-12-24.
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
 *   rename    the rights NtRenameKey asks for: on the parent, the key and its subkeys
 *   create    owner and DACL of a new key that inherits nothing
 *   links     the right to make a link, and where a link in a user's hive may lead
 *   owners    an ordinary token cannot make somebody else the owner of a key, file, pipe, section or process
 *   impersonate    the registry checks the thread's token, not the process's
 *   leave-links    (suite only) leave HKCU\Software\WexKeyRightsLinks with a value "Stays" and two links, "own" to
 *             itself and "machine" to HKLM\Software\WexLinkTarget; prints sid=<the user's SID>
 *   owners-admin   an elevated one can name Administrators, and anybody with SeRestorePrivilege
 *   take <service> <how>   (suite only) try to give a service a descriptor that lets everybody start it, by a subkey
 *             "Security" that is made (create), made and given to Administrators (owner), renamed (rename) or a link to
 *             another service's (link); prints what each step returned, and judges nothing: the service manager does
 * A second argument to any other mode names a file for the output (an elevated program has no console here).
 * All but leave-links and take use a volatile key of their own below HKCU\Software, a temporary file and this process, and remove
 * what they made. Prints "ok ..." / "FAIL ..." lines and "<mode>=PASS" or "<mode>=FAIL".
 */
#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xc0000022)
#endif
#define RENAME_RIGHTS (DELETE | KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS | KEY_NOTIFY)

static NTSTATUS (NTAPI *pNtRenameKey)( HANDLE, UNICODE_STRING * );
static NTSTATUS (NTAPI *pNtDeleteKey)( HANDLE );
static int failures;
static WCHAR me[128], root_name[64];
static HKEY root;

static void check( int ok, const char *what, const char *detail, unsigned long got )
{
    printf( ok ? "ok %s %s (%lx)\n" : "FAIL %s %s (got %lx)\n", what, detail, got );
    if (!ok) failures++;
}

static HKEY make_key( HKEY parent, const WCHAR *name )
{
    HKEY key = 0;
    LSTATUS err = RegCreateKeyExW( parent, name, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &key, NULL );

    if (err) check( 0, "make a key", "", err );
    return key;
}

static HKEY open_key( HKEY parent, const WCHAR *name, REGSAM access, LSTATUS *err )
{
    HKEY key = 0;
    LSTATUS ret = RegOpenKeyExW( parent, name, 0, access, &key );

    if (err) *err = ret;
    return ret ? 0 : key;
}

/* set the DACL of a key, by a handle with WRITE_DAC (the owner always gets one): this mask for me and nobody else */
static void set_rights( HKEY parent, const WCHAR *name, DWORD mask )
{
    PSECURITY_DESCRIPTOR sd;
    WCHAR sddl[256];
    LSTATUS err = 1;
    HKEY key;

    swprintf( sddl, 256, L"D:P(A;;0x%lx;;;%ls)", mask, me );
    if ((key = open_key( parent, name, WRITE_DAC, &err )))
    {
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sd, NULL ))
        {
            err = RegSetKeySecurity( key, DACL_SECURITY_INFORMATION, sd );
            LocalFree( sd );
        }
        RegCloseKey( key );
    }
    if (err) check( 0, "set the DACL of a key", "", err );
}

static void wipe( HKEY key )
{
    WCHAR name[256];
    DWORD size;
    HKEY sub;

    for (;;)
    {
        size = 256;
        if (RegEnumKeyExW( key, 0, name, &size, NULL, NULL, NULL, NULL )) return;
        if (RegOpenKeyExW( key, name, REG_OPTION_OPEN_LINK, WRITE_DAC, &sub )) return;
        RegCloseKey( sub );
        {
            /* a link too: its own DACL */
            PSECURITY_DESCRIPTOR sd;
            WCHAR sddl[256];

            swprintf( sddl, 256, L"D:P(A;;KA;;;%ls)", me );
            RegOpenKeyExW( key, name, REG_OPTION_OPEN_LINK, WRITE_DAC, &sub );
            if (ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sd, NULL ))
            {
                RegSetKeySecurity( sub, DACL_SECURITY_INFORMATION, sd );
                LocalFree( sd );
            }
            RegCloseKey( sub );
        }
        if (RegOpenKeyExW( key, name, REG_OPTION_OPEN_LINK, KEY_ALL_ACCESS, &sub )) return;
        wipe( sub );
        if (pNtDeleteKey( sub )) { RegCloseKey( sub ); return; }
        RegCloseKey( sub );
    }
}

static NTSTATUS rename_key( HKEY key, const WCHAR *name )
{
    UNICODE_STRING str;

    RtlInitUnicodeString( &str, name );
    return pNtRenameKey( key, &str );
}

/* p\a\s: rename a to b with these rights in the DACLs of p, a and s; the handle was opened before with handle_access */
static NTSTATUS try_rename( DWORD handle_access, DWORD parent_rights, DWORD key_rights, DWORD sub_rights )
{
    NTSTATUS status;
    HKEY p = make_key( root, L"p" ), a = make_key( p, L"a" ), s = make_key( a, L"s" );

    RegCloseKey( s );
    set_rights( a, L"s", sub_rights );
    RegCloseKey( a );
    a = open_key( p, L"a", handle_access, NULL );
    set_rights( p, L"a", key_rights );
    set_rights( root, L"p", parent_rights );
    status = rename_key( a, L"b" );
    RegCloseKey( a );
    RegCloseKey( p );
    wipe( root );
    return status;
}

static void test_rename(void)
{
    static const struct { const char *what; DWORD handle, parent, key, sub; NTSTATUS expect; } tests[] =
    {
        { "with all rights", KEY_ALL_ACCESS, KEY_ALL_ACCESS, KEY_ALL_ACCESS, KEY_ALL_ACCESS, 0 },
        { "with a KEY_WRITE handle", KEY_WRITE, KEY_ALL_ACCESS, KEY_ALL_ACCESS, KEY_ALL_ACCESS, 0 },
        { "with a KEY_SET_VALUE handle", KEY_SET_VALUE, KEY_ALL_ACCESS, KEY_ALL_ACCESS, KEY_ALL_ACCESS, STATUS_ACCESS_DENIED },
        { "with a KEY_READ|DELETE handle", KEY_READ | DELETE, KEY_ALL_ACCESS, KEY_ALL_ACCESS, KEY_ALL_ACCESS, STATUS_ACCESS_DENIED },
        { "parent gives KEY_CREATE_SUB_KEY alone", KEY_ALL_ACCESS, KEY_CREATE_SUB_KEY, KEY_ALL_ACCESS, KEY_ALL_ACCESS, 0 },
        { "parent gives all but KEY_CREATE_SUB_KEY", KEY_ALL_ACCESS, KEY_ALL_ACCESS & ~KEY_CREATE_SUB_KEY, KEY_ALL_ACCESS, KEY_ALL_ACCESS, STATUS_ACCESS_DENIED },
        { "parent gives KEY_READ", KEY_ALL_ACCESS, KEY_READ, KEY_ALL_ACCESS, KEY_ALL_ACCESS, STATUS_ACCESS_DENIED },
        { "key gives just what is needed", KEY_WRITE, KEY_ALL_ACCESS, RENAME_RIGHTS, KEY_ALL_ACCESS, 0 },
        { "key without DELETE", KEY_WRITE, KEY_ALL_ACCESS, KEY_READ | KEY_WRITE, KEY_ALL_ACCESS, STATUS_ACCESS_DENIED },
        { "key without KEY_QUERY_VALUE", KEY_WRITE, KEY_ALL_ACCESS, RENAME_RIGHTS & ~KEY_QUERY_VALUE, KEY_ALL_ACCESS, STATUS_ACCESS_DENIED },
        { "key without KEY_ENUMERATE_SUB_KEYS", KEY_WRITE, KEY_ALL_ACCESS, RENAME_RIGHTS & ~KEY_ENUMERATE_SUB_KEYS, KEY_ALL_ACCESS, STATUS_ACCESS_DENIED },
        { "key without KEY_NOTIFY", KEY_WRITE, KEY_ALL_ACCESS, RENAME_RIGHTS & ~KEY_NOTIFY, KEY_ALL_ACCESS, STATUS_ACCESS_DENIED },
        { "subkey gives just what is needed", KEY_WRITE, KEY_ALL_ACCESS, KEY_ALL_ACCESS, RENAME_RIGHTS, 0 },
        { "subkey without DELETE", KEY_WRITE, KEY_ALL_ACCESS, KEY_ALL_ACCESS, KEY_READ | KEY_WRITE, STATUS_ACCESS_DENIED },
    };
    unsigned int i;

    for (i = 0; i < sizeof(tests) / sizeof(tests[0]); i++)
    {
        NTSTATUS status = try_rename( tests[i].handle, tests[i].parent, tests[i].key, tests[i].sub );
        check( status == tests[i].expect, "rename", tests[i].what, status );
    }
}

/* the owner of a kernel object as a string, to be freed with LocalFree */
static WCHAR *get_owner( HANDLE handle )
{
    BYTE buffer[1024];
    WCHAR *str = NULL;
    BOOL defaulted;
    DWORD size;
    PSID owner;

    if (GetKernelObjectSecurity( handle, OWNER_SECURITY_INFORMATION, (PSECURITY_DESCRIPTOR)buffer, sizeof(buffer), &size ) &&
        GetSecurityDescriptorOwner( (PSECURITY_DESCRIPTOR)buffer, &owner, &defaulted ) && owner)
        ConvertSidToStringSidW( owner, &str );
    return str;
}

static void test_create(void)
{
    HKEY p = make_key( root, L"p" ), n, again;
    PSECURITY_DESCRIPTOR sd;
    BYTE buffer[1024];
    WCHAR sddl[256], *str, *owner;
    DWORD size = sizeof(buffer);
    LSTATUS err;
    char detail[600];

    /* a DACL of its own that passes nothing on, and that others may read by */
    swprintf( sddl, 256, L"D:P(A;;KA;;;%ls)(A;;KR;;;WD)", me );
    ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sd, NULL );
    err = RegSetKeySecurity( p, DACL_SECURITY_INFORMATION, sd );
    LocalFree( sd );
    check( !err, "create", "the parent's DACL is set", err );

    n = make_key( p, L"n" );
    owner = get_owner( n );
    sprintf( detail, "the creator owns it: %ls", owner ? owner : L"?" );
    check( owner && !wcscmp( owner, me ), "create", detail, 0 );
    LocalFree( owner );
    err = RegGetKeySecurity( n, DACL_SECURITY_INFORMATION, (PSECURITY_DESCRIPTOR)buffer, &size );
    str = NULL;
    if (!err) ConvertSecurityDescriptorToStringSecurityDescriptorW( (PSECURITY_DESCRIPTOR)buffer, SDDL_REVISION_1,
                                                                    DACL_SECURITY_INFORMATION, &str, NULL );
    sprintf( detail, "the DACL gives SYSTEM and Administrators access, others none: %ls", str ? str : L"?" );
    check( str && wcsstr( str, L"KA;;;SY)" ) && wcsstr( str, L"KA;;;BA)" ) && !wcsstr( str, L";WD)" ) &&
           !wcsstr( str, L";BU)" ) && !wcsstr( str, L";AU)" ), "create", detail, err );
    LocalFree( str );
    again = open_key( p, L"n", KEY_ALL_ACCESS, &err );
    check( again != 0, "create", "the creator has full access", err );
    if (again) RegCloseKey( again );
    RegCloseKey( n );
    RegCloseKey( p );
}

static LSTATUS make_link( HKEY parent, const WCHAR *name, const WCHAR *target )
{
    HKEY key = 0;
    LSTATUS err = RegCreateKeyExW( parent, name, 0, NULL, REG_OPTION_VOLATILE | REG_OPTION_CREATE_LINK, KEY_ALL_ACCESS,
                                   NULL, &key, NULL );

    if (!err) err = RegSetValueExW( key, L"SymbolicLinkValue", 0, REG_LINK, (const BYTE *)target,
                                    wcslen( target ) * sizeof(WCHAR) );
    if (key) RegCloseKey( key );
    return err;
}

static int leave_links(void)
{
    WCHAR path[300];
    HKEY key = make_key( HKEY_CURRENT_USER, L"Software\\WexKeyRightsLinks" );
    LSTATUS err;

    err = RegSetValueExW( key, L"Stays", 0, REG_SZ, (const BYTE *)L"mine", sizeof(L"mine") );
    swprintf( path, 300, L"\\REGISTRY\\USER\\%ls\\Software\\WexKeyRightsLinks", me );
    if (!err) err = make_link( key, L"own", path );
    if (!err) err = make_link( key, L"machine", L"\\REGISTRY\\MACHINE\\Software\\WexLinkTarget" );
    RegCloseKey( key );
    printf( "sid=%ls\nerror=%lu\n", me, err );
    return err != 0;
}

static void test_links(void)
{
    static const struct { const char *what; DWORD rights; int allowed; } tests[] =
    {
        { "parent gives all", KEY_ALL_ACCESS, 1 },
        { "parent gives KEY_CREATE_LINK and KEY_CREATE_SUB_KEY", KEY_CREATE_LINK | KEY_CREATE_SUB_KEY, 1 },
        { "parent gives all but KEY_CREATE_LINK", KEY_ALL_ACCESS & ~KEY_CREATE_LINK, 0 },
        { "parent gives KEY_READ|KEY_WRITE", KEY_READ | KEY_WRITE, 0 },
        { "parent gives all but KEY_CREATE_SUB_KEY", KEY_ALL_ACCESS & ~KEY_CREATE_SUB_KEY, 0 },
    };
    WCHAR path[300];
    unsigned int i;
    LSTATUS err;
    HKEY key, t;

    for (i = 0; i < sizeof(tests) / sizeof(tests[0]); i++)
    {
        RegCloseKey( make_key( root, L"p" ));
        set_rights( root, L"p", tests[i].rights );
        swprintf( path, 300, L"\\REGISTRY\\USER\\%ls\\%ls", me, root_name );
        err = make_link( root, L"p\\l", path );
        check( (err == 0) == tests[i].allowed, "make a link:", tests[i].what, err );
        set_rights( root, L"p", KEY_ALL_ACCESS );
        key = 0;
        err = RegOpenKeyExW( root, L"p\\l", REG_OPTION_OPEN_LINK, KEY_READ, &key );
        check( (err == 0) == tests[i].allowed, "the link is there:", tests[i].what, err );
        if (key) RegCloseKey( key );
        wipe( root );
    }

    t = make_key( root, L"target" );
    RegCloseKey( t );
    swprintf( path, 300, L"\\REGISTRY\\USER\\%ls\\%ls\\target", me, root_name );
    make_link( root, L"own", path );
    swprintf( path, 300, L"\\REGISTRY\\USER\\%ls_Classes", me );
    make_link( root, L"classes", path );
    make_link( root, L"machine", L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft" );
    make_link( root, L"other", L"\\REGISTRY\\USER\\.DEFAULT\\Software" );
    make_link( root, L"users", L"\\REGISTRY\\USER" );

    key = open_key( root, L"own", KEY_READ, &err );
    check( key != 0, "a link in the user's hive leads", "into the same hive", err );
    if (key) RegCloseKey( key );
    key = open_key( root, L"classes", KEY_READ, &err );
    check( key != 0, "a link in the user's hive leads", "to the user's classes", err );
    if (key) RegCloseKey( key );
    key = open_key( HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft", KEY_READ, &err );
    check( key != 0, "without a link it opens:", "the machine's key", err );
    if (key) RegCloseKey( key );
    key = open_key( root, L"machine", KEY_READ, &err );
    check( !key && err == ERROR_ACCESS_DENIED, "a link in the user's hive does not lead", "to the machine's keys", err );
    if (key) RegCloseKey( key );
    key = open_key( root, L"machine\\Windows", KEY_READ, &err );
    check( !key && err == ERROR_ACCESS_DENIED, "a link in the user's hive does not lead", "below the machine's keys", err );
    if (key) RegCloseKey( key );
    key = open_key( root, L"other", KEY_READ, &err );
    check( !key && err == ERROR_ACCESS_DENIED, "a link in the user's hive does not lead", "to another user's hive", err );
    if (key) RegCloseKey( key );
    key = open_key( root, L"users", KEY_READ, &err );
    check( !key && err == ERROR_ACCESS_DENIED, "a link in the user's hive does not lead", "to the key of all users", err );
    if (key) RegCloseKey( key );
}

static BOOL set_owner( HANDLE handle, const WCHAR *who )
{
    PSECURITY_DESCRIPTOR sd;
    WCHAR sddl[160];
    DWORD err;
    BOOL ret;

    swprintf( sddl, 160, L"O:%ls", who );
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sd, NULL )) return FALSE;
    ret = SetKernelObjectSecurity( handle, OWNER_SECURITY_INFORMATION, sd );
    err = GetLastError();
    LocalFree( sd );
    SetLastError( err );
    return ret;
}

/* an owner that the token may not give is refused when it is the present one, too: my event, as ANONYMOUS LOGON */
static void test_unchanged_owner(void)
{
    BOOL anonymous, same, own;
    DWORD err_same, err_own;
    HANDLE event;
    WCHAR name[64], *owner;

    swprintf( name, 64, L"WexKeyRightsEvent%lu", GetCurrentProcessId() );
    event = CreateEventW( NULL, TRUE, FALSE, name );
    anonymous = ImpersonateAnonymousToken( GetCurrentThread() );
    check( anonymous, "impersonate", "ANONYMOUS LOGON", GetLastError() );
    if (anonymous)
    {
        same = set_owner( event, me );
        err_same = GetLastError();
        own = set_owner( event, L"AN" );
        err_own = GetLastError();
        RevertToSelf();
        check( !same && err_same == ERROR_INVALID_OWNER, "refused, the owner of", "an event: the present one, not the token's own",
               same ? 0 : err_same );
        check( own, "set the owner of", "an event: the token's own SID", own ? 0 : err_own );
        owner = get_owner( event );
        check( owner && !wcscmp( owner, L"S-1-5-7" ), "the owner of", "the event is ANONYMOUS LOGON now", 0 );
        LocalFree( owner );
    }
    CloseHandle( event );
}

/* a new key whose descriptor names SYSTEM as owner */
static void test_create_owned( BOOL allowed )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    WCHAR *owner;
    LSTATUS err;
    HKEY key;

    ConvertStringSecurityDescriptorToSecurityDescriptorW( L"O:SYD:(A;;KA;;;WD)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL );
    err = RegCreateKeyExW( root, L"owned", 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, &sa, &key, NULL );
    if (allowed)
    {
        check( !err, "create", "a key that SYSTEM owns, with SeRestorePrivilege", err );
        if (!err)
        {
            owner = get_owner( key );
            check( owner && !wcscmp( owner, L"S-1-5-18" ), "the owner of", "the new key is SYSTEM", 0 );
            LocalFree( owner );
        }
    }
    else check( err == ERROR_INVALID_OWNER, "refused, create", "a key that SYSTEM owns", err );
    if (!err)
    {
        pNtDeleteKey( key );
        RegCloseKey( key );
    }
    LocalFree( sa.lpSecurityDescriptor );
}

static BOOL enable_restore(void)
{
    TOKEN_PRIVILEGES tp = { 1 };
    HANDLE token;
    BOOL ret;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token )) return FALSE;
    LookupPrivilegeValueW( NULL, L"SeRestorePrivilege", &tp.Privileges[0].Luid );
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    ret = AdjustTokenPrivileges( token, FALSE, &tp, 0, NULL, NULL ) && !GetLastError();
    CloseHandle( token );
    return ret;
}

/* the thread takes a copy of the process's token without its privileges and with one group or user for denial only */
static BOOL impersonate_without( const WCHAR *name )
{
    HANDLE token, restricted, copy;
    SID_AND_ATTRIBUTES disable = { 0 };
    BOOL ret = FALSE;

    if (!ConvertStringSidToSidW( name, &disable.Sid )) return FALSE;
    if (OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &token ))
    {
        if (CreateRestrictedToken( token, DISABLE_MAX_PRIVILEGE, 1, &disable, 0, NULL, 0, NULL, &restricted ))
        {
            if (DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &copy ))
            {
                ret = SetThreadToken( NULL, copy );
                CloseHandle( copy );
            }
            CloseHandle( restricted );
        }
        CloseHandle( token );
    }
    LocalFree( disable.Sid );
    return ret;
}

/* a key that only the user may open is closed to a thread whose token has the user for denial only */
static void test_impersonate(void)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    WCHAR sddl[200];
    LSTATUS err;
    HKEY key, key2;

    swprintf( sddl, 200, L"D:P(A;;KA;;;%ls)", me );
    ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL );
    err = RegCreateKeyExW( root, L"imp", 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, &sa, &key, NULL );
    LocalFree( sa.lpSecurityDescriptor );
    check( !err, "create", "a key for the user only", err );
    if (err) return;
    err = RegOpenKeyExW( root, L"imp", 0, KEY_READ, &key2 );
    check( !err, "open", "the key as the process", err );
    if (!err) RegCloseKey( key2 );
    check( impersonate_without( me ), "impersonate", "a token with the user for denial only", GetLastError() );
    err = RegOpenKeyExW( root, L"imp", 0, KEY_READ, &key2 );
    if (!err) RegCloseKey( key2 );
    RevertToSelf();
    check( err == ERROR_ACCESS_DENIED, "refused, open", "the key while impersonating", err );
    pNtDeleteKey( key );
    RegCloseKey( key );
}

/* a program with a Low copy of this process's token: it may change the owner of the key, but not to SYSTEM (an elevated
 * token's SeRestorePrivilege cannot be enabled at Low) */
static void test_low_owner(void)
{
    TOKEN_MANDATORY_LABEL label = { { NULL, SE_GROUP_INTEGRITY } };
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    PROCESS_INFORMATION pi = { 0 };
    STARTUPINFOW si = { sizeof(si) };
    WCHAR exe[MAX_PATH], cmd[MAX_PATH + 120];
    HANDLE token, copy = 0;
    DWORD code = ~0u;
    LSTATUS err;
    HKEY key;
    BOOL ret;

    ConvertStringSecurityDescriptorToSecurityDescriptorW( L"D:P(A;;KA;;;WD)S:(ML;;NW;;;LW)", SDDL_REVISION_1,
                                                          &sa.lpSecurityDescriptor, NULL );
    err = RegCreateKeyExW( root, L"low", 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, &sa, &key, NULL );
    LocalFree( sa.lpSecurityDescriptor );
    check( !err, "create", "a key with the label Low", err );
    if (err) return;
    ConvertStringSidToSidW( L"S-1-16-4096", &label.Label.Sid );
    ret = OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &token ) &&
          DuplicateTokenEx( token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &copy ) &&
          SetTokenInformation( copy, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( label.Label.Sid ) );
    check( ret, "make", "a Low copy of the token", ret ? 0 : GetLastError() );
    GetModuleFileNameW( NULL, exe, MAX_PATH );
    swprintf( cmd, MAX_PATH + 120, L"\"%ls\" low-owner %ls\\low", exe, root_name );
    ret = CreateProcessAsUserW( copy, exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi );
    check( ret, "start", "a program with it", ret ? 0 : GetLastError() );
    if (ret)
    {
        WaitForSingleObject( pi.hProcess, 60000 );
        GetExitCodeProcess( pi.hProcess, &code );
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
        /* its answers for its own SID and for SYSTEM */
        check( LOWORD(code) == 0, "at Low, set the owner of", "a key: one's own SID", LOWORD(code) );
        check( HIWORD(code) == ERROR_INVALID_OWNER, "refused at Low, the owner of", "a key: SYSTEM", HIWORD(code) );
    }
    CloseHandle( copy );
    CloseHandle( token );
    LocalFree( label.Label.Sid );
    pNtDeleteKey( key );
    RegCloseKey( key );
}

/* the program of test_low_owner */
static int low_owner( const char *path )
{
    DWORD own, system;
    WCHAR name[100];
    LSTATUS err;
    HKEY key;

    swprintf( name, 100, L"%hs", path );
    if ((err = RegOpenKeyExW( HKEY_CURRENT_USER, name, 0, WRITE_OWNER, &key ))) return MAKELONG( err, err );
    own = set_owner( key, me ) ? 0 : GetLastError();
    system = set_owner( key, L"SY" ) ? 0 : GetLastError();
    RegCloseKey( key );
    return MAKELONG( own, system );
}

static void test_owners( BOOL admin )
{
    static const char *kinds[] = { "a key", "a file", "a pipe", "a section", "a process" };
    HANDLE handles[5];
    WCHAR dir[MAX_PATH], file[MAX_PATH], pipe[80];
    char detail[100];
    unsigned int i;
    BOOL ret;

    GetTempPathW( MAX_PATH, dir );
    GetTempFileNameW( dir, L"own", 0, file );
    swprintf( pipe, 80, L"\\\\.\\pipe\\WexKeyRights%lu", GetCurrentProcessId() );
    handles[0] = make_key( root, L"o" );
    handles[1] = CreateFileW( file, GENERIC_ALL | WRITE_OWNER | READ_CONTROL, 0, NULL, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, NULL );
    handles[2] = CreateNamedPipeW( pipe, PIPE_ACCESS_DUPLEX | WRITE_OWNER | WRITE_DAC, 0, 1, 64, 64, 0, NULL );
    handles[3] = CreateFileMappingW( INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 4096, L"WexKeyRights" );
    handles[4] = OpenProcess( PROCESS_ALL_ACCESS, FALSE, GetCurrentProcessId() );
    for (i = 0; i < 5; i++)
    {
        check( handles[i] && handles[i] != INVALID_HANDLE_VALUE, "owner of", kinds[i], GetLastError() );
        sprintf( detail, "%s: one's own SID", kinds[i] );
        ret = set_owner( handles[i], me );
        check( ret, "set the owner of", detail, ret ? 0 : GetLastError() );
        sprintf( detail, "%s: SYSTEM", kinds[i] );
        ret = set_owner( handles[i], L"SY" );
        /* session 0 does not see which privileges a program enables after its first use of the registry, so holding
         * SeRestorePrivilege is enough for a key there (STOCK_CHANGES, BXSRV-41) */
        if (ret && admin && !i && GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "wine_get_version" ))
            printf( "known difference: SYSTEM becomes the owner of a key before SeRestorePrivilege is enabled\n" );
        else
            check( !ret && GetLastError() == ERROR_INVALID_OWNER, "refused, the owner of", detail, ret ? 0 : GetLastError() );
        sprintf( detail, "%s: Administrators", kinds[i] );
        ret = set_owner( handles[i], L"BA" );
        if (admin) check( ret, "set the owner of", detail, ret ? 0 : GetLastError() );
        else check( !ret && GetLastError() == ERROR_INVALID_OWNER, "refused, the owner of", detail, ret ? 0 : GetLastError() );
        if (admin)
        {
            WCHAR *owner = get_owner( handles[i] );

            sprintf( detail, "%s is Administrators now", kinds[i] );
            check( owner && !wcscmp( owner, L"S-1-5-32-544" ), "the owner of", detail, 0 );
            LocalFree( owner );
        }
    }
    if (admin)
    {
        check( enable_restore(), "enable", "SeRestorePrivilege", GetLastError() );
        for (i = 0; i < 5; i++)
        {
            if (i == 1) continue;  /* a file's owner is a Unix account here: not this rule */
            sprintf( detail, "%s: SYSTEM, with SeRestorePrivilege", kinds[i] );
            ret = set_owner( handles[i], L"SY" );
            check( ret, "set the owner of", detail, ret ? 0 : GetLastError() );
        }
        test_create_owned( TRUE );
        /* the privilege is on in the process, and the thread's token does not have it */
        check( impersonate_without( L"BA" ), "impersonate", "a token without privileges and Administrators", GetLastError() );
        for (i = 0; i < 5; i++)
        {
            sprintf( detail, "%s: SYSTEM, while impersonating a limited token", kinds[i] );
            ret = set_owner( handles[i], L"SY" );
            /* B335: session 0 knows a program of a user's session by its process's token only */
            if (ret && !i && GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "wine_get_version" ))
                printf( "known difference (B335): %s\n", detail );
            else
                check( !ret && GetLastError() == ERROR_INVALID_OWNER, "refused, the owner of", detail, ret ? 0 : GetLastError() );
        }
        RevertToSelf();
    }
    else test_create_owned( FALSE );
    test_low_owner();
    RegCloseKey( handles[0] );
    for (i = 1; i < 5; i++) CloseHandle( handles[i] );
    if (!admin) test_unchanged_owner();
}

static const WCHAR services[] = L"System\\CurrentControlSet\\Services\\";

static int take( const char *service, const char *how )
{
    PSECURITY_DESCRIPTOR sd, owner;
    WCHAR path[200];
    NTSTATUS status;
    ULONG size;
    LSTATUS err;
    HKEY key, sub = 0;

    swprintf( path, 200, L"%ls%hs", services, service );
    ConvertStringSecurityDescriptorToSecurityDescriptorW( L"O:SYG:SYD:(A;;0x2019d;;;AU)(A;;0xf01ff;;;BA)(A;;0xf01ff;;;SY)",
                                                          SDDL_REVISION_1, &sd, &size );
    if (!strcmp( how, "create" ) || !strcmp( how, "owner" ))
    {
        err = RegOpenKeyExW( HKEY_LOCAL_MACHINE, path, 0, KEY_CREATE_SUB_KEY, &key );
        printf( "open=%lu\n", err );
        if (err) return 1;
        err = RegCreateKeyExW( key, L"Security", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &sub, NULL );
        printf( "create=%lu\n", err );
        if (err) return 1;
        printf( "value=%lu\n", RegSetValueExW( sub, L"Security", 0, REG_BINARY, sd, size ) );
        if (!strcmp( how, "owner" ))
        {
            ConvertStringSecurityDescriptorToSecurityDescriptorW( L"O:BAD:P(A;;KA;;;BA)(A;;KA;;;SY)", SDDL_REVISION_1, &owner, NULL );
            printf( "owner=%lu\n", RegSetKeySecurity( sub, OWNER_SECURITY_INFORMATION, owner ) );
            printf( "dacl=%lu\n", RegSetKeySecurity( sub, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, owner ) );
        }
        RegCloseKey( sub );
        RegCloseKey( key );
        return 0;
    }
    if (!strcmp( how, "rename" ))
    {
        wcscat( path, L"\\Parameters" );
        err = RegOpenKeyExW( HKEY_LOCAL_MACHINE, path, 0, KEY_READ | KEY_WRITE, &key );
        printf( "open=%lu\n", err );
        if (err) return 1;
        printf( "value=%lu\n", RegSetValueExW( key, L"Security", 0, REG_BINARY, sd, size ) );
        status = rename_key( key, L"Security" );
        printf( "rename=%08lx\n", (unsigned long)status );
        RegCloseKey( key );
        return 0;
    }
    if (!strcmp( how, "link" ))
    {
        err = RegOpenKeyExW( HKEY_LOCAL_MACHINE, path, 0, KEY_CREATE_SUB_KEY, &key );
        printf( "open=%lu\n", err );
        if (err) return 1;
        printf( "link=%lu\n", make_link( key, L"Security", L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\WexSd1Win\\Security" ) );
        RegCloseKey( key );
        return 0;
    }
    return 2;
}

int main( int argc, char **argv )
{
    const char *mode = argc > 1 ? argv[1] : "";
    HMODULE ntdll = GetModuleHandleA( "ntdll.dll" );
    char buffer[256];
    WCHAR *str;
    DWORD size, disposition = 0;
    HANDLE token;

    pNtRenameKey = (void *)GetProcAddress( ntdll, "NtRenameKey" );
    pNtDeleteKey = (void *)GetProcAddress( ntdll, "NtDeleteKey" );
    if (!strcmp( mode, "take" ) && argc > 3) return take( argv[2], argv[3] );
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ) ||
        !GetTokenInformation( token, TokenUser, buffer, sizeof(buffer), &size ) ||
        !ConvertSidToStringSidW( ((TOKEN_USER *)buffer)->User.Sid, &str )) return 2;
    wcscpy( me, str );
    LocalFree( str );
    CloseHandle( token );

    if (!strcmp( mode, "leave-links" )) return leave_links();
    if (!strcmp( mode, "low-owner" ) && argc > 2) return low_owner( argv[2] );
    if (argc > 2 && !freopen( argv[2], "w", stdout )) return 3;

    swprintf( root_name, 64, L"Software\\WexKeyRights%lu", GetCurrentProcessId() );
    if (RegCreateKeyExW( HKEY_CURRENT_USER, root_name, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &root, &disposition ) ||
        disposition != REG_CREATED_NEW_KEY)
    {
        printf( "FAIL no key of its own\n" );
        return 2;
    }

    if (!strcmp( mode, "rename" )) test_rename();
    else if (!strcmp( mode, "create" )) test_create();
    else if (!strcmp( mode, "links" )) test_links();
    else if (!strcmp( mode, "owners" )) test_owners( FALSE );
    else if (!strcmp( mode, "owners-admin" )) test_owners( TRUE );
    else if (!strcmp( mode, "impersonate" )) test_impersonate();
    else { printf( "usage: probe <rename|create|links|owners|owners-admin|impersonate>\n" ); failures++; }

    wipe( root );
    check( !pNtDeleteKey( root ), "clean", "the probe's key is removed", 0 );
    RegCloseKey( root );
    printf( "%s=%s\n", mode, failures ? "FAIL" : "PASS" );
    return failures != 0;
}
