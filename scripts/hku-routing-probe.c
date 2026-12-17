/*
 * Names below HKEY_USERS with session 0 (docs/REGISTRY_HKU_ROUTING.md): the cases reg.exe cannot make
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA
 *
 *   probe late MS NAME     opens HKCU and HKCU\Software\NAME, sets "before" there, prints ready, waits MS ms; then sets
 *                          "child" through a new open below HKCU and "again" through an open of the old key with an empty
 *                          name; prints late=<the error of each step>
 *   probe hive NAME FILE   loads the registry file FILE as HKU\NAME, writes, reads, unloads; prints hive=<each error>
 *   probe latency MS       for MS ms, how long calls to this process's own server take: calls=, max_ms=, total over
 *                          100 ms as slow_ms=
 *   probe dacl NAME...     the DACL of each HKU\NAME: dacl NAME=<SDDL>
 */

#include <windows.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>

static LSTATUS set_value( HKEY key, const WCHAR *name )
{
    return RegSetValueExW( key, name, 0, REG_SZ, (const BYTE *)L"set", sizeof(L"set") );
}

static int late( DWORD ms, const WCHAR *name )
{
    LSTATUS before, child, again;
    WCHAR path[128];
    HKEY old, key;

    _snwprintf( path, ARRAYSIZE(path), L"Software\\%ls", name );
    before = RegCreateKeyExW( HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &old, NULL );
    if (!before) before = set_value( old, L"before" );
    printf( "ready %ld\n", before );
    fflush( stdout );
    Sleep( ms );
    if (!(child = RegCreateKeyExW( HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL )))
    {
        child = set_value( key, L"child" );
        RegCloseKey( key );
    }
    if (!(again = RegOpenKeyExW( old, L"", 0, KEY_ALL_ACCESS, &key )))
    {
        again = set_value( key, L"again" );
        RegCloseKey( key );
    }
    printf( "late=%ld,%ld\n", child, again );
    return 0;
}

static int hive( const WCHAR *name, const WCHAR *file )
{
    LSTATUS load, write = -1, read = -1, unload;
    TOKEN_PRIVILEGES priv = { 1 };
    WCHAR path[256], value[16] = {0};
    DWORD size = sizeof(value);
    HANDLE token;
    HKEY key;

    priv.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (OpenProcessToken( GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token ))
    {
        LookupPrivilegeValueW( NULL, L"SeRestorePrivilege", &priv.Privileges[0].Luid );
        AdjustTokenPrivileges( token, FALSE, &priv, 0, NULL, NULL );
        LookupPrivilegeValueW( NULL, L"SeBackupPrivilege", &priv.Privileges[0].Luid );
        AdjustTokenPrivileges( token, FALSE, &priv, 0, NULL, NULL );
        CloseHandle( token );
    }
    load = RegLoadKeyW( HKEY_USERS, name, file );
    _snwprintf( path, ARRAYSIZE(path), L"%ls\\Software\\WexLoaded", name );
    if (!load && !(write = RegCreateKeyExW( HKEY_USERS, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL )))
    {
        write = set_value( key, L"v" );
        RegCloseKey( key );
    }
    if (!write && !(read = RegOpenKeyExW( HKEY_USERS, path, 0, KEY_READ, &key )))
    {
        read = RegQueryValueExW( key, L"v", NULL, NULL, (BYTE *)value, &size );
        if (!read && lstrcmpW( value, L"set" )) read = -2;
        RegCloseKey( key );
    }
    unload = RegUnLoadKeyW( HKEY_USERS, name );
    printf( "hive=%ld,%ld,%ld,%ld after=%ld\n", load, write, read, unload,
            RegOpenKeyExW( HKEY_USERS, path, 0, KEY_READ, &key ));
    return 0;
}

static int latency( DWORD ms )
{
    DWORD start = GetTickCount(), now = start, calls = 0, max = 0, slow = 0;

    while (now - start < ms)
    {
        DWORD before = GetTickCount();
        HANDLE mutex = CreateMutexW( NULL, FALSE, NULL );

        CloseHandle( mutex );
        now = GetTickCount();
        calls++;
        if (now - before > max) max = now - before;
        if (now - before > 100) slow += now - before;
        Sleep( 10 );
    }
    printf( "calls=%lu max_ms=%lu slow_ms=%lu\n", calls, max, slow );
    return 0;
}

static int dacl( const WCHAR *name )
{
    char buffer[4096];
    DWORD size = sizeof(buffer);
    WCHAR *sddl;
    LSTATUS ret;
    HKEY key;

    if (!(ret = RegOpenKeyExW( HKEY_USERS, name, 0, READ_CONTROL, &key )))
    {
        ret = RegGetKeySecurity( key, DACL_SECURITY_INFORMATION, buffer, &size );
        RegCloseKey( key );
    }
    if (!ret && !ConvertSecurityDescriptorToStringSecurityDescriptorW( buffer, SDDL_REVISION_1,
                                                                      DACL_SECURITY_INFORMATION, &sddl, NULL ))
        ret = GetLastError();
    if (ret) printf( "dacl %ls=error%ld\n", name, ret );
    else
    {
        printf( "dacl %ls=%ls\n", name, sddl );
        LocalFree( sddl );
    }
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    if (argc == 4 && !lstrcmpW( argv[1], L"late" )) return late( _wtoi( argv[2] ), argv[3] );
    if (argc == 4 && !lstrcmpW( argv[1], L"hive" )) return hive( argv[2], argv[3] );
    if (argc == 3 && !lstrcmpW( argv[1], L"latency" )) return latency( _wtoi( argv[2] ));
    if (argc >= 3 && !lstrcmpW( argv[1], L"dacl" ))
    {
        int i;

        for (i = 2; i < argc; i++) dacl( argv[i] );
        return 0;
    }
    fprintf( stderr, "usage: late MS NAME | hive NAME FILE | latency MS | dacl NAME...\n" );
    return 2;
}
