/*
 * Stored file descriptors probe (docs/STORED_FILE_DESCRIPTORS.md, BWO-1): create, read back, set, and time creates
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
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/*
 * Prints "ROW <label> | <result>" lines.
 *   mkdir PATH DACL-SDDL      CreateDirectoryW with an explicit descriptor, then show
 *   mkdir PATH -              CreateDirectoryW without a descriptor, then show
 *   mkfile PATH               a file without a descriptor, then show
 *   show PATH                 owner, control and ACEs read back (GetNamedSecurityInfoW)
 *   setdacl PATH DACL-SDDL [protected|unprotected]
 *                             SetNamedSecurityInfoW(DACL, with PROTECTED_/UNPROTECTED_DACL_SECURITY_INFORMATION if
 *                             given), then show
 *   rm PATH                   RemoveDirectoryW, else DeleteFileW
 *   burst DIR N               create N new files without a descriptor in DIR, time them, delete them
 * Build: x86_64-w64-mingw32-gcc / i686-w64-mingw32-gcc -O2 -municode probe-stored-sd.c -ladvapi32
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static void show( const WCHAR *label, const WCHAR *path )
{
    PSECURITY_DESCRIPTOR sd = NULL;
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    PSID owner = NULL;
    PACL dacl = NULL;
    DWORD err, revision, i;
    WCHAR *s;

    err = GetNamedSecurityInfoW( path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                 &owner, NULL, &dacl, NULL, &sd );
    if (err) { wprintf( L"ROW %ls | GetNamedSecurityInfo error %lu\n", label, err ); return; }
    GetSecurityDescriptorControl( sd, &control, &revision );
    if (owner && ConvertSidToStringSidW( owner, &s )) { wprintf( L"ROW %ls: owner %ls\n", label, s ); LocalFree( s ); }
    wprintf( L"ROW %ls: control %#x (protected %d)\n", label, control, !!(control & SE_DACL_PROTECTED) );
    for (i = 0; dacl && i < dacl->AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *ace;

        if (!GetAce( dacl, i, (void **)&ace )) continue;
        s = NULL;
        ConvertSidToStringSidW( &ace->SidStart, &s );
        wprintf( L"ROW %ls: ace %lu type %u flags %#04x mask %#010lx sid %ls\n", label, i, ace->Header.AceType,
                 ace->Header.AceFlags, ace->Mask, s ? s : L"?" );
        LocalFree( s );
    }
    LocalFree( sd );
}

static PSECURITY_DESCRIPTOR sd_from_dacl( const WCHAR *dacl )
{
    PSECURITY_DESCRIPTOR sd = NULL;
    WCHAR full[2048];

    swprintf( full, ARRAYSIZE(full), L"D:%ls", dacl );
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( full, SDDL_REVISION_1, &sd, NULL ))
        wprintf( L"ROW sddl | error %lu\n", GetLastError() );
    return sd;
}

static int burst( const WCHAR *dir, unsigned int n )
{
    LARGE_INTEGER freq, start, end;
    WCHAR path[MAX_PATH];
    unsigned int i, made = 0;

    QueryPerformanceFrequency( &freq );
    QueryPerformanceCounter( &start );
    for (i = 0; i < n; i++)
    {
        HANDLE h;

        swprintf( path, ARRAYSIZE(path), L"%ls\\burst-%u.tmp", dir, i );
        h = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
        if (h == INVALID_HANDLE_VALUE) break;
        CloseHandle( h );
        made++;
    }
    QueryPerformanceCounter( &end );
    wprintf( L"ROW burst | files %u of %u, %.1f us per create, total %.1f ms\n", made, n,
             made ? (end.QuadPart - start.QuadPart) * 1e6 / freq.QuadPart / made : 0.0,
             (end.QuadPart - start.QuadPart) * 1e3 / freq.QuadPart );
    for (i = 0; i < made; i++)
    {
        swprintf( path, ARRAYSIZE(path), L"%ls\\burst-%u.tmp", dir, i );
        DeleteFileW( path );
    }
    return made == n ? 0 : 1;
}

int wmain( int argc, WCHAR **argv )
{
    setvbuf( stdout, NULL, _IONBF, 0 );
    if (argc < 3) { wprintf( L"usage: see the source\n" ); return 2; }

    if (!wcscmp( argv[1], L"mkdir" ) && argc >= 4)
    {
        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
        BOOL ok;

        if (wcscmp( argv[3], L"-" ) && !(sa.lpSecurityDescriptor = sd_from_dacl( argv[3] ))) return 1;
        ok = CreateDirectoryW( argv[2], sa.lpSecurityDescriptor ? &sa : NULL );
        wprintf( L"ROW mkdir | %d error %lu\n", ok, ok ? 0 : GetLastError() );
        LocalFree( sa.lpSecurityDescriptor );
        if (ok) show( L"mkdir", argv[2] );
        return !ok;
    }
    if (!wcscmp( argv[1], L"mkfile" ))
    {
        HANDLE h = CreateFileW( argv[2], GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );

        wprintf( L"ROW mkfile | %d error %lu\n", h != INVALID_HANDLE_VALUE, h != INVALID_HANDLE_VALUE ? 0 : GetLastError() );
        if (h == INVALID_HANDLE_VALUE) return 1;
        CloseHandle( h );
        show( L"mkfile", argv[2] );
        return 0;
    }
    if (!wcscmp( argv[1], L"show" ))
    {
        show( L"show", argv[2] );
        return 0;
    }
    if (!wcscmp( argv[1], L"setdacl" ) && argc >= 4)
    {
        PSECURITY_DESCRIPTOR sd = sd_from_dacl( argv[3] );
        BOOL present, defaulted;
        PACL dacl = NULL;
        SECURITY_INFORMATION info;
        DWORD err;

        if (!sd) return 1;
        GetSecurityDescriptorDacl( sd, &present, &dacl, &defaulted );
        info = DACL_SECURITY_INFORMATION;
        if (argc >= 5 && !wcscmp( argv[4], L"protected" )) info |= PROTECTED_DACL_SECURITY_INFORMATION;
        if (argc >= 5 && !wcscmp( argv[4], L"unprotected" )) info |= UNPROTECTED_DACL_SECURITY_INFORMATION;
        err = SetNamedSecurityInfoW( argv[2], SE_FILE_OBJECT, info, NULL, NULL, dacl, NULL );
        wprintf( L"ROW setdacl | error %lu\n", err );
        LocalFree( sd );
        show( L"setdacl", argv[2] );
        return !!err;
    }
    if (!wcscmp( argv[1], L"rm" ))
    {
        BOOL ok = RemoveDirectoryW( argv[2] ) || DeleteFileW( argv[2] );

        wprintf( L"ROW rm | %d error %lu\n", ok, ok ? 0 : GetLastError() );
        return !ok;
    }
    if (!wcscmp( argv[1], L"burst" ) && argc >= 4) return burst( argv[2], wcstoul( argv[3], NULL, 10 ) );
    wprintf( L"usage: see the source\n" );
    return 2;
}
