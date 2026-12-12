/*
 * probe-spp-registry.c: which activation-state registry keys exist, with their value names, value types and SDDL
 * (WO-C, docs/WO_RPC_CALL_ATTRIBUTES_AND_CREATION_DESCRIPTORS.md). Read-only: it opens keys with KEY_READ (and
 * READ_CONTROL for the descriptor) and never reads value data, since some values hold product keys.
 * Run the same executable on the Windows host and in a Wine guest; compare the rows.
 *
 * Usage: probe-spp-registry.exe
 *
 * Copyright (C) the WineExplorer authors.
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any
 * later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
 * warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#include <stdio.h>
#include <wchar.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

static const WCHAR *type_name( DWORD t )
{
    switch (t)
    {
    case REG_NONE: return L"REG_NONE";
    case REG_SZ: return L"REG_SZ";
    case REG_EXPAND_SZ: return L"REG_EXPAND_SZ";
    case REG_BINARY: return L"REG_BINARY";
    case REG_DWORD: return L"REG_DWORD";
    case REG_MULTI_SZ: return L"REG_MULTI_SZ";
    case REG_QWORD: return L"REG_QWORD";
    default: return L"REG_other";
    }
}

static void walk( HKEY root, const WCHAR *rootname, const WCHAR *path, REGSAM wow )
{
    HKEY key;
    LSTATUS st;
    DWORD i, nsub = 0, nval = 0, maxsub = 0, maxval = 0, sdlen = 0;
    WCHAR name[512];

    st = RegOpenKeyExW( root, path, 0, KEY_READ | wow, &key );
    if (st == ERROR_FILE_NOT_FOUND) { wprintf( L"KEY %ls\\%ls : ABSENT\n", rootname, path ); return; }
    if (st) { wprintf( L"KEY %ls\\%ls : open error %ld\n", rootname, path, st ); return; }
    RegQueryInfoKeyW( key, NULL, NULL, NULL, &nsub, &maxsub, NULL, &nval, &maxval, NULL, &sdlen, NULL );
    wprintf( L"KEY %ls\\%ls (subkeys %lu, values %lu)\n", rootname, path, nsub, nval );
    {
        DWORD len = sdlen ? sdlen : 4096;
        PSECURITY_DESCRIPTOR sd = LocalAlloc( 0, len );
        WCHAR *s = NULL;
        st = RegGetKeySecurity( key, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                DACL_SECURITY_INFORMATION, sd, &len );
        if (!st && ConvertSecurityDescriptorToStringSecurityDescriptorW( sd, SDDL_REVISION_1,
                OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &s, NULL ))
        {
            wprintf( L"  SDDL %ls\n", s );
            LocalFree( s );
        }
        else wprintf( L"  SDDL ? error %ld\n", st );
        LocalFree( sd );
    }
    for (i = 0; i < nval; i++)
    {
        DWORD nlen = ARRAY_SIZE(name), type = 0;
        /* no data buffer: only the name and the type */
        if (RegEnumValueW( key, i, name, &nlen, NULL, &type, NULL, NULL )) continue;
        wprintf( L"  VALUE %ls : %ls\n", nlen ? name : L"(default)", type_name( type ) );
    }
    for (i = 0; i < nsub; i++)
    {
        DWORD nlen = ARRAY_SIZE(name);
        WCHAR sub[1024];
        if (RegEnumKeyExW( key, i, name, &nlen, NULL, NULL, NULL, NULL )) continue;
        swprintf( sub, ARRAY_SIZE(sub), L"%ls\\%ls", path, name );
        walk( root, rootname, sub, wow );
    }
    RegCloseKey( key );
}

int wmain( void )
{
    static const WCHAR *paths[] =
    {
        /* the parents, for what a created key would inherit */
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
        L"SYSTEM",
    };
    OSVERSIONINFOW v = { sizeof(v) };
    BOOL wow = FALSE;
    unsigned int i;

    IsWow64Process( GetCurrentProcess(), &wow );
    GetVersionExW( &v );
    wprintf( L"# probe-spp-registry %d-bit%ls, version %lu.%lu.%lu\n", (int)sizeof(void *) * 8,
             wow ? L" (WoW64)" : L"", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber );
    for (i = 0; i < ARRAY_SIZE(paths); i++)
    {
        HKEY key;
        DWORD len = 4096;
        PSECURITY_DESCRIPTOR sd = LocalAlloc( 0, len );
        WCHAR *s;
        if (!RegOpenKeyExW( HKEY_LOCAL_MACHINE, paths[i], 0, READ_CONTROL | KEY_WOW64_64KEY, &key ))
        {
            if (!RegGetKeySecurity( key, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                    DACL_SECURITY_INFORMATION, sd, &len ) &&
                ConvertSecurityDescriptorToStringSecurityDescriptorW( sd, SDDL_REVISION_1,
                    OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &s, NULL ))
            {
                wprintf( L"PARENT HKLM\\%ls SDDL %ls\n", paths[i], s );
                LocalFree( s );
            }
            RegCloseKey( key );
        }
        else wprintf( L"PARENT HKLM\\%ls : open error\n", paths[i] );
        LocalFree( sd );
    }
    walk( HKEY_LOCAL_MACHINE, L"HKLM", L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\SoftwareProtectionPlatform",
          KEY_WOW64_64KEY );
    if (sizeof(void *) == 4 || wow)
        walk( HKEY_LOCAL_MACHINE, L"HKLM(32)", L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\SoftwareProtectionPlatform",
              KEY_WOW64_32KEY );
    walk( HKEY_LOCAL_MACHINE, L"HKLM", L"SYSTEM\\WPA", KEY_WOW64_64KEY );
    return 0;
}
