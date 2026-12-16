/*
 * What a new file or folder inherits from a folder its creator may add to but not list (BXSRV-3)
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
 *
 * Usage: probe-inherit-unreadable DIRECTORY [keep | unix UNIXDIRECTORY [keep]]
 *        probe-inherit-unreadable children UNIXDIRECTORY   (Wine only: a file and a folder in an existing folder)
 * Makes folders in DIRECTORY with the descriptors below (ME is the user), creates a file and a folder in each by name and
 * relative to a handle of the folder, and prints the status and the DACL of each. Output is the same on Windows and Wine
 * where they agree. "keep" leaves the folders behind, for a look at the modes.
 * "unix" (Wine only) creates the children by name as \??\unix\UNIXDIRECTORY\..., the Unix path of DIRECTORY with
 * backslashes: ntdll does not search the folder for another spelling of such a name.
 */

#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <stdio.h>

static WCHAR me[200];

static const struct
{
    const char *name;
    const WCHAR *sddl;     /* @ is the user */
}
parents[] =
{
    /* 0x1000a6: add file, add folder, traverse, read attributes, synchronize */
    { "full control (control case)",         L"D:P(A;;FA;;;@)(A;OICIIO;FA;;;@)(A;OICIIO;FA;;;BA)" },
    { "no list",                             L"D:P(A;;0x1000a6;;;@)(A;OICIIO;FA;;;@)(A;OICIIO;FA;;;BA)" },
    { "no list, Everyone gets read",         L"D:P(A;;0x1000a6;;;@)(A;OICIIO;FA;;;@)(A;OICIIO;FR;;;WD)" },
    { "no list, nothing for Everyone else",  L"D:P(A;;0x1000a6;;;@)(A;OICIIO;FA;;;@)" },
    { "no list, files only",                 L"D:P(A;;0x1000a6;;;@)(A;OIIO;FA;;;@)" },
    { "no list, nothing to inherit",         L"D:P(A;;0x1000a6;;;@)" },
    { "list denied",                         L"D:P(D;;0x1;;;@)(A;;0x1000a7;;;@)(A;OICIIO;FA;;;@)" },
    { "no list, no READ_CONTROL",            L"D:P(A;;WD;;;OW)(A;;0x1000a6;;;@)(A;OICIIO;FA;;;@)" },
    { "no list, no traverse",                L"D:P(A;;0x100086;;;@)(A;OICIIO;FA;;;@)" },
    { "full control, files only (control)",  L"D:P(A;;FA;;;@)(A;OIIO;FA;;;@)" },
};

static PSECURITY_DESCRIPTOR make_sd( const WCHAR *sddl )
{
    WCHAR text[2000], *out = text;
    PSECURITY_DESCRIPTOR sd = NULL;

    for (; *sddl; sddl++)
    {
        if (*sddl == '@') { lstrcpyW( out, me ); out += lstrlenW( out ); }
        else *out++ = *sddl;
    }
    *out = 0;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( text, SDDL_REVISION_1, &sd, NULL ))
        printf( "  bad SDDL, error %lu\n", GetLastError() );
    return sd;
}

static NTSTATUS nt_create( HANDLE root, const WCHAR *name, ACCESS_MASK access, ULONG disposition, ULONG options, HANDLE *handle )
{
    UNICODE_STRING str;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    WCHAR full[MAX_PATH + 8];

    if (root) lstrcpyW( full, name );
    else { lstrcpyW( full, L"\\??\\" ); lstrcatW( full, name ); }
    RtlInitUnicodeString( &str, full );
    InitializeObjectAttributes( &attr, &str, OBJ_CASE_INSENSITIVE, root, NULL );
    *handle = 0;
    return NtCreateFile( handle, access, &attr, &io, NULL, 0, 7, disposition, options, NULL, 0 );
}

static void print_dacl( HANDLE handle )
{
    BYTE buffer[2048];
    PSECURITY_DESCRIPTOR sd = buffer;
    SECURITY_DESCRIPTOR_CONTROL control;
    WCHAR *text, *p;
    DWORD size, rev;

    if (!GetKernelObjectSecurity( handle, DACL_SECURITY_INFORMATION, sd, sizeof(buffer), &size ))
    {
        printf( " no descriptor, error %lu\n", GetLastError() );
        return;
    }
    GetSecurityDescriptorControl( sd, &control, &rev );
    ConvertSecurityDescriptorToStringSecurityDescriptorW( sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, NULL );
    printf( " control %#x ", control );
    for (p = text; *p; p++)
    {
        if (!wcsncmp( p, me, lstrlenW( me ) )) { printf( "ME" ); p += lstrlenW( me ) - 1; }
        else if (!wcscmp( me, L"S-1-5-18" ) && !wcsncmp( p, L";SY)", 4 )) { printf( ";ME)" ); p += 3; }
        else putchar( *p );
    }
    putchar( '\n' );
    LocalFree( text );
}

static void create_child( const char *how, HANDLE root, const WCHAR *name, int dir )
{
    HANDLE handle;
    NTSTATUS status = nt_create( root, name, READ_CONTROL | DELETE | SYNCHRONIZE, FILE_CREATE,
                                 FILE_SYNCHRONOUS_IO_NONALERT | (dir ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE), &handle );

    printf( "  %s %s: %#lx", dir ? "folder" : "file", how, (unsigned long)status );
    if (status) { putchar( '\n' ); return; }
    print_dacl( handle );
    CloseHandle( handle );
}

int wmain( int argc, WCHAR **argv )
{
    BYTE buffer[256];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    WCHAR *str, dir[MAX_PATH], path[MAX_PATH];
    HANDLE token, root, handle;
    PSECURITY_DESCRIPTOR sd, open_sd;
    NTSTATUS status;
    DWORD size;
    unsigned int i, j;

    if (argc < 2) return 2;
    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token );
    GetTokenInformation( token, TokenUser, user, sizeof(buffer), &size );
    ConvertSidToStringSidW( user->User.Sid, &str );
    lstrcpyW( me, str );
    if (!wcscmp( argv[1], L"children" ) && argc > 2)
    {
        wsprintfW( path, L"unix%s\\file", argv[2] );
        create_child( "by Unix name", 0, path, 0 );
        wsprintfW( path, L"unix%s\\folder", argv[2] );
        create_child( "by Unix name", 0, path, 1 );
        return 0;
    }
    CreateDirectoryW( argv[1], NULL );

    for (i = 0; i < ARRAYSIZE(parents); i++)
    {
        static const WCHAR *children[] = { L"file", L"folder", L"rfile", L"rfolder" };
        HANDLE dac;

        printf( "%s:\n", parents[i].name );
        wsprintfW( dir, L"%s\\p%u", argv[1], i );
        if (!CreateDirectoryW( dir, NULL )) { printf( "  not created, error %lu\n", GetLastError() ); continue; }
        if (!(sd = make_sd( parents[i].sddl ))) continue;
        /* the descriptor is put back through this handle */
        status = nt_create( 0, dir, WRITE_DAC | READ_CONTROL | SYNCHRONIZE, FILE_OPEN, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, &dac );
        if (status) printf( "  WRITE_DAC handle: %#lx\n", (unsigned long)status );
        if (!SetKernelObjectSecurity( dac, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd ))
            printf( "  not set, error %lu\n", GetLastError() );
        LocalFree( sd );

        status = nt_create( 0, dir, FILE_LIST_DIRECTORY | SYNCHRONIZE, FILE_OPEN, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, &handle );
        printf( "  list: %#lx\n", (unsigned long)status );
        if (!status) CloseHandle( handle );

        for (j = 0; j < 2; j++)
        {
            if (argc > 3) wsprintfW( path, L"unix%s\\p%u\\%s", argv[3], i, children[j] );
            else wsprintfW( path, L"%s\\%s", dir, children[j] );
            create_child( argc > 3 ? "by Unix name" : "by name", 0, path, j );
        }
        status = nt_create( 0, dir, FILE_TRAVERSE | SYNCHRONIZE, FILE_OPEN, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, &root );
        printf( "  traverse handle: %#lx\n", (unsigned long)status );
        if (status)
        {
            status = nt_create( 0, dir, READ_CONTROL, FILE_OPEN, 0, &root );
            printf( "  READ_CONTROL handle: %#lx\n", (unsigned long)status );
        }
        if (!status)
        {
            for (j = 0; j < 2; j++) create_child( "by handle", root, children[2 + j], j );
            CloseHandle( root );
        }

        if (argc == 3 || argc == 5) { CloseHandle( dac ); continue; }
        open_sd = make_sd( L"D:P(A;OICI;FA;;;@)" );
        SetKernelObjectSecurity( dac, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, open_sd );
        for (j = 0; j < ARRAYSIZE(children); j++)
        {
            wsprintfW( path, L"%s\\%s", dir, children[j] );
            SetFileSecurityW( path, DACL_SECURITY_INFORMATION, open_sd );
            if (j & 1) RemoveDirectoryW( path );
            else DeleteFileW( path );
        }
        LocalFree( open_sd );
        CloseHandle( dac );
        if (!RemoveDirectoryW( dir )) printf( "  not removed, error %lu\n", GetLastError() );
    }
    RemoveDirectoryW( argv[1] );
    return 0;
}
