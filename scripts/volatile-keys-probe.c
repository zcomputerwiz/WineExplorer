/*
 * Probe: volatile registry keys over a restart of session 0 (B360). Runs on Windows too.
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
 */

/* volatile-keys-probe MODE HIVE [FILE|KEY]     HIVE: user (HKEY_CURRENT_USER), machine (HKEY_LOCAL_MACHINE), users
 *   make    Software\WexVol (an ordinary key) with volatile keys in it: values of several kinds, a class, a descriptor,
 *           a key without values, a link, and one below a volatile key
 *   check   they are there and as they were made
 *   gone    none of them is there, and Software\WexVol itself still is
 *   hold    make, then wait until FILE exists, then read and write through the handles opened before
 *   remove  Software\WexVol goes
 *   wait    until FILE exists, so that the session goes on
 *   mark    make the volatile key KEY of the hive; marked: is it there
 *   fill    the same, with 8 values of 1 MB in it, and as many in a key below it: more than session 0 keeps for a user
 * make, check and remove pass on Windows, one after the other in one logon session. */

#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <stdio.h>

static int failures;
static HKEY root;
static WCHAR target[300];  /* the link's, absolute */

static void check( BOOL ok, const char *what, DWORD got )
{
    if (ok) printf( "ok %s\n", what );
    else
    {
        printf( "FAIL %s (got %lu)\n", what, got );
        failures++;
    }
    fflush( stdout );
}

static const WCHAR multi[] = L"ab\0c\0";
static BYTE big[5000];
static const WCHAR odd_name[] = L"a [name] \"with\" signs\\\x263a";
/* the owner is not named: only an administrator's program may name another than its user */
static const WCHAR sddl[] = L"D:P(A;;KA;;;SY)(A;;KA;;;BA)(A;;KA;;;WD)(D;;KW;;;AN)";

static LSTATUS make_key( HKEY parent, const WCHAR *name, const WCHAR *class, DWORD options, SECURITY_ATTRIBUTES *sa, HKEY *key )
{
    DWORD disposition = 0;
    LSTATUS err = RegCreateKeyExW( parent, name, 0, (WCHAR *)class, options, KEY_ALL_ACCESS, sa, key, &disposition );

    if (!err && disposition != REG_CREATED_NEW_KEY)
    {
        RegCloseKey( *key );
        return ERROR_ALREADY_EXISTS;
    }
    return err;
}

static void make( HKEY *held )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    DWORD number = 0x12345678;
    HKEY top, key, sub;
    LSTATUS err;
    unsigned int i;

    for (i = 0; i < sizeof(big); i++) big[i] = i * 7;
    err = RegCreateKeyExW( root, L"Software\\WexVol", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &top, NULL );
    check( !err, "make the ordinary key", err );
    if (err) return;
    err = make_key( top, L"values", L"a class", REG_OPTION_VOLATILE, NULL, &key );
    check( !err, "make values", err );
    if (!err)
    {
        err = RegSetValueExW( key, NULL, 0, REG_SZ, (const BYTE *)L"default", sizeof(L"default") );
        if (!err) err = RegSetValueExW( key, L"number", 0, REG_DWORD, (const BYTE *)&number, sizeof(number) );
        if (!err) err = RegSetValueExW( key, L"multi", 0, REG_MULTI_SZ, (const BYTE *)multi, sizeof(multi) );
        if (!err) err = RegSetValueExW( key, L"big", 0, REG_BINARY, big, sizeof(big) );
        if (!err) err = RegSetValueExW( key, L"empty", 0, REG_NONE, NULL, 0 );
        if (!err) err = RegSetValueExW( key, odd_name, 0, REG_EXPAND_SZ, (const BYTE *)L"%TEMP%\\\n", sizeof(L"%TEMP%\\\n") );
        check( !err, "set the values", err );
        err = make_key( key, L"below", NULL, REG_OPTION_VOLATILE, NULL, &sub );
        check( !err, "make values\\below", err );
        if (!err)
        {
            RegSetValueExW( sub, L"v", 0, REG_SZ, (const BYTE *)L"x", sizeof(L"x") );
            RegCloseKey( sub );
        }
        if (held) *held = key;
        else RegCloseKey( key );
    }
    ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL );
    err = make_key( top, L"secured", NULL, REG_OPTION_VOLATILE, &sa, &key );
    check( !err, "make secured", err );
    if (!err) RegCloseKey( key );
    LocalFree( sa.lpSecurityDescriptor );
    err = make_key( top, L"link", NULL, REG_OPTION_VOLATILE | REG_OPTION_CREATE_LINK, NULL, &key );
    check( !err, "make link", err );
    if (!err)
    {
        err = RegSetValueExW( key, L"SymbolicLinkValue", 0, REG_LINK, (const BYTE *)target, wcslen( target ) * sizeof(WCHAR) );
        check( !err, "point the link", err );
        RegCloseKey( key );
    }
    /* the ordinary key is looked for after a session 0 that was killed, which saves nothing any more */
    err = RegFlushKey( top );
    check( !err, "save the ordinary key", err );
    RegCloseKey( top );
}

static BOOL value_is( HKEY key, const WCHAR *name, DWORD type, const void *data, DWORD len )
{
    static BYTE buffer[sizeof(big) + 16];
    DWORD got_type = 0xdead, size = sizeof(buffer);

    return !RegQueryValueExW( key, name, NULL, &got_type, buffer, &size ) && got_type == type && size == len &&
           !memcmp( buffer, data, len );
}

static void check_values( HKEY key )
{
    static const DWORD number = 0x12345678;
    WCHAR class[32] = {0};
    DWORD len = 32, subkeys = 0, values = 0;
    LSTATUS err;
    unsigned int i;

    for (i = 0; i < sizeof(big); i++) big[i] = i * 7;
    check( value_is( key, NULL, REG_SZ, L"default", sizeof(L"default") ), "the default value", 0 );
    check( value_is( key, L"number", REG_DWORD, &number, sizeof(number) ), "number", 0 );
    check( value_is( key, L"multi", REG_MULTI_SZ, multi, sizeof(multi) ), "multi", 0 );
    check( value_is( key, L"big", REG_BINARY, big, sizeof(big) ), "big", 0 );
    check( value_is( key, L"empty", REG_NONE, NULL, 0 ), "empty", 0 );
    check( value_is( key, odd_name, REG_EXPAND_SZ, L"%TEMP%\\\n", sizeof(L"%TEMP%\\\n") ), "the value with an odd name", 0 );
    err = RegQueryInfoKeyW( key, class, &len, NULL, &subkeys, NULL, NULL, &values, NULL, NULL, NULL, NULL );
    check( !err && !wcscmp( class, L"a class" ), "the class", err );
    check( subkeys == 1 && values == 6, "one key and six values", values );
}

static void check_all(void)
{
    WCHAR *text = NULL, *want = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    HKEY top, key, sub;
    LSTATUS err;
    BYTE buffer[1024];
    DWORD size;

    err = RegOpenKeyExW( root, L"Software\\WexVol", 0, KEY_ALL_ACCESS, &top );
    check( !err, "the ordinary key", err );
    if (err) return;
    err = RegOpenKeyExW( top, L"values", 0, KEY_ALL_ACCESS, &key );
    check( !err, "values", err );
    if (!err)
    {
        check_values( key );
        err = RegOpenKeyExW( key, L"below", 0, KEY_READ, &sub );
        check( !err && value_is( sub, L"v", REG_SZ, L"x", sizeof(L"x") ), "values\\below", err );
        if (!err) RegCloseKey( sub );
        /* still volatile: an ordinary key cannot be made in it */
        err = RegCreateKeyExW( key, L"ordinary", 0, NULL, 0, KEY_READ, NULL, &sub, NULL );
        check( err == ERROR_CHILD_MUST_BE_VOLATILE, "values is volatile", err );
        if (!err) RegCloseKey( sub );
        RegCloseKey( key );
    }
    err = RegOpenKeyExW( top, L"secured", 0, KEY_READ, &key );
    check( !err, "secured", err );
    if (!err)
    {
        size = sizeof(buffer);
        err = RegGetKeySecurity( key, DACL_SECURITY_INFORMATION, buffer, &size );
        check( !err, "read its descriptor", err );
        if (!err && ConvertSecurityDescriptorToStringSecurityDescriptorW( buffer, SDDL_REVISION_1, DACL_SECURITY_INFORMATION,
                                                                          &text, NULL ) &&
            ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sd, NULL ) &&
            ConvertSecurityDescriptorToStringSecurityDescriptorW( sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &want, NULL ))
        {
            check( !wcscmp( text, want ), "its descriptor is the one it was made with", 0 );
            if (wcscmp( text, want )) printf( "  %ls, not %ls\n", text, want );
        }
        else check( FALSE, "compare the descriptors", GetLastError() );
        RegCloseKey( key );
    }
    err = RegOpenKeyExW( top, L"link", 0, KEY_READ, &key );
    check( !err && value_is( key, L"v", REG_SZ, L"x", sizeof(L"x") ), "the link leads to values\\below", err );
    if (!err) RegCloseKey( key );
    err = RegOpenKeyExW( top, L"link", REG_OPTION_OPEN_LINK, KEY_READ, &key );
    check( !err && value_is( key, L"SymbolicLinkValue", REG_LINK, target, wcslen( target ) * sizeof(WCHAR) ), "the link itself", err );
    if (!err) RegCloseKey( key );
    RegCloseKey( top );
}

static void check_gone(void)
{
    static const WCHAR * const names[] = { L"values", L"secured", L"link" };
    HKEY top, key;
    LSTATUS err;
    unsigned int i;
    char what[64];

    err = RegOpenKeyExW( root, L"Software\\WexVol", 0, KEY_ALL_ACCESS, &top );
    check( !err, "the ordinary key", err );
    if (err) return;
    for (i = 0; i < 3; i++)
    {
        err = RegOpenKeyExW( top, names[i], REG_OPTION_OPEN_LINK, KEY_READ, &key );
        sprintf( what, "%ls is gone", names[i] );
        check( err == ERROR_FILE_NOT_FOUND, what, err );
        if (!err) RegCloseKey( key );
    }
    RegCloseKey( top );
}

static void remove_all(void)
{
    LONG (WINAPI *pNtDeleteKey)(HANDLE) = (void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtDeleteKey" );
    HKEY key;
    LSTATUS err;

    if (!RegOpenKeyExW( root, L"Software\\WexVol\\link", REG_OPTION_OPEN_LINK, DELETE, &key ))
    {
        pNtDeleteKey( key );
        RegCloseKey( key );
    }
    RegDeleteKeyW( root, L"Software\\WexVol\\values\\below" );
    RegDeleteKeyW( root, L"Software\\WexVol\\values" );
    RegDeleteKeyW( root, L"Software\\WexVol\\secured" );
    err = RegDeleteKeyW( root, L"Software\\WexVol" );
    check( !err || err == ERROR_FILE_NOT_FOUND, "remove", err );
}

static BOOL wait_for( const WCHAR *file )
{
    int i;

    printf( "waiting\n" );
    fflush( stdout );
    for (i = 0; i < 9000 && GetFileAttributesW( file ) == INVALID_FILE_ATTRIBUTES; i++) Sleep( 100 );
    return i < 9000;
}

static void mark( const WCHAR *name )
{
    HKEY key;
    LSTATUS err = RegCreateKeyExW( root, name, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &key, NULL );

    check( !err, "make the key", err );
    if (!err) RegCloseKey( key );
}

static void fill( const WCHAR *name )
{
    static BYTE data[1024 * 1024];
    HKEY key, below = 0;
    WCHAR value[8];
    LSTATUS err;
    int i;

    memset( data, 0xa5, sizeof(data) );
    err = RegCreateKeyExW( root, name, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &key, NULL );
    if (!err) err = RegCreateKeyExW( key, L"below", 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &below, NULL );
    check( !err, "make the keys", err );
    if (err) return;
    for (i = 0; i < 16 && !err; i++)
    {
        swprintf( value, 8, L"%d", i );
        err = RegSetValueExW( i < 8 ? key : below, value, 0, REG_BINARY, data, sizeof(data) );
    }
    check( !err, "16 values of 1 MB", err );
    RegCloseKey( below );
    RegCloseKey( key );
}

static void marked( const WCHAR *name )
{
    HKEY key;
    LSTATUS err = RegOpenKeyExW( root, name, 0, KEY_READ, &key );

    printf( "there=%ld\n", err );
    check( !err, "the key", err );
    if (!err) RegCloseKey( key );
}

static void hold( const WCHAR *file )
{
    HKEY key = 0;
    LSTATUS err;

    make( &key );
    if (!key) return;
    check( wait_for( file ), "told to go on", 0 );
    check_values( key );
    err = RegSetValueExW( key, L"after", 0, REG_SZ, (const BYTE *)L"y", sizeof(L"y") );
    check( !err, "write through the handle", err );
    err = RegDeleteValueW( key, L"after" );
    check( !err, "delete through the handle", err );
    RegCloseKey( key );
}

int wmain( int argc, WCHAR **argv )
{
    if (argc < 3 || (wcscmp( argv[2], L"user" ) && wcscmp( argv[2], L"machine" ) && wcscmp( argv[2], L"users" )))
    {
        printf( "usage: volatile-keys-probe make|check|gone|hold|remove|wait|mark|marked|fill user|machine|users [FILE|KEY]\n" );
        return 2;
    }
    if (!wcscmp( argv[2], L"users" )) root = HKEY_USERS;
    else if (!wcscmp( argv[2], L"machine" ))
    {
        root = HKEY_LOCAL_MACHINE;
        wcscpy( target, L"\\Registry\\Machine\\Software\\WexVol\\values\\below" );
    }
    else
    {
        BYTE buffer[256];
        DWORD size = sizeof(buffer);
        HANDLE token;
        WCHAR *sid;

        root = HKEY_CURRENT_USER;
        if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ) ||
            !GetTokenInformation( token, TokenUser, buffer, size, &size ) ||
            !ConvertSidToStringSidW( ((TOKEN_USER *)buffer)->User.Sid, &sid )) return 3;
        printf( "sid=%ls\n", sid );
        swprintf( target, 300, L"\\Registry\\User\\%ls\\Software\\WexVol\\values\\below", sid );
    }
    if (!wcscmp( argv[1], L"make" )) make( NULL );
    else if (!wcscmp( argv[1], L"check" )) check_all();
    else if (!wcscmp( argv[1], L"gone" )) check_gone();
    else if (!wcscmp( argv[1], L"remove" )) remove_all();
    else if (!wcscmp( argv[1], L"hold" ) && argc > 3) hold( argv[3] );
    else if (!wcscmp( argv[1], L"wait" ) && argc > 3) check( wait_for( argv[3] ), "told to go on", 0 );
    else if (!wcscmp( argv[1], L"mark" ) && argc > 3) mark( argv[3] );
    else if (!wcscmp( argv[1], L"marked" ) && argc > 3) marked( argv[3] );
    else if (!wcscmp( argv[1], L"fill" ) && argc > 3) fill( argv[3] );
    else return 2;
    printf( "%ls=%s\n", argv[1], failures ? "FAIL" : "PASS" );
    return failures != 0;
}
