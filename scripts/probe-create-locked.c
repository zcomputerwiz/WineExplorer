/*
 * Creating a file or folder with a descriptor that gives its creator nothing (BXSRV-4)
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
 * Usage: probe-create-locked DIRECTORY [keep]
 * For each descriptor: creates a folder and a file with NtCreateFile and a folder with CreateDirectoryW, and prints the status
 * and whether the entry exists afterwards. Then the same creates over a folder that exists with an empty DACL. DIRECTORY must exist. "keep" leaves the entries behind.
 */

#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <stdio.h>

static const struct { const char *name; const WCHAR *sddl; } cases[] =
{
    { "no descriptor",       NULL },
    { "full to the owner",   L"D:P(A;OICI;FA;;;@)" },
    { "empty DACL",          L"D:P" },
    { "deny all to Everyone", L"D:P(D;;FA;;;WD)" },
    { "Guests only",         L"D:P(A;;FA;;;BG)" },
    { "owner may add only",  L"D:P(A;;0x1000a6;;;@)" },
    { "for files below only", L"D:P(A;OIIO;FA;;;@)" },
};

static WCHAR me[200];

static PSECURITY_DESCRIPTOR make_sd( const WCHAR *sddl )
{
    WCHAR text[1000], *out = text;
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

static NTSTATUS nt_file( const WCHAR *name, PSECURITY_DESCRIPTOR sd, ACCESS_MASK access, ULONG disposition, ULONG options,
                         HANDLE *handle, ULONG_PTR *info )
{
    WCHAR full[MAX_PATH + 8];
    UNICODE_STRING str;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    lstrcpyW( full, L"\\??\\" );
    lstrcatW( full, name );
    RtlInitUnicodeString( &str, full );
    InitializeObjectAttributes( &attr, &str, OBJ_CASE_INSENSITIVE, 0, sd );
    *handle = 0;
    io.Information = 99;
    status = NtCreateFile( handle, access, &attr, &io, NULL, 0, 7, disposition, options, NULL, 0 );
    *info = io.Information;
    return status;
}

static void finish( const WCHAR *path, int dir, int keep )
{
    PSECURITY_DESCRIPTOR sd;
    HANDLE handle;
    ULONG_PTR info;

    printf( ", %s\n", GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES ? "exists" : "does not exist" );
    if (keep) return;
    if (!nt_file( path, NULL, WRITE_DAC, FILE_OPEN, 0, &handle, &info ))
    {
        sd = make_sd( L"D:P(A;;FA;;;@)" );
        SetKernelObjectSecurity( handle, DACL_SECURITY_INFORMATION, sd );
        LocalFree( sd );
        CloseHandle( handle );
    }
    if (dir) RemoveDirectoryW( path );
    else DeleteFileW( path );
    if (GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES) printf( "    not removed\n" );
}

int wmain( int argc, WCHAR **argv )
{
    BYTE buffer[256];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    WCHAR *str, path[MAX_PATH];
    HANDLE token, handle;
    PSECURITY_DESCRIPTOR sd;
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    ULONG_PTR info;
    NTSTATUS status;
    DWORD size;
    unsigned int i, j;

    if (argc < 2) return 2;
    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token );
    GetTokenInformation( token, TokenUser, user, sizeof(buffer), &size );
    ConvertSidToStringSidW( user->User.Sid, &str );
    lstrcpyW( me, str );

    for (i = 0; i < ARRAYSIZE(cases); i++)
    {
        static const struct { const char *name; ULONG disposition, options; } ways[] =
        {
            { "folder, FILE_CREATE",  FILE_CREATE,  FILE_DIRECTORY_FILE },
            { "folder, FILE_OPEN_IF", FILE_OPEN_IF, FILE_DIRECTORY_FILE },
            { "file, FILE_CREATE",    FILE_CREATE,  FILE_NON_DIRECTORY_FILE },
        };

        printf( "%s:\n", cases[i].name );
        sd = cases[i].sddl ? make_sd( cases[i].sddl ) : NULL;
        for (j = 0; j < ARRAYSIZE(ways); j++)
        {
            wsprintfW( path, L"%s\\c%u-%u", argv[1], i, j );
            status = nt_file( path, sd, FILE_READ_ATTRIBUTES | SYNCHRONIZE, ways[j].disposition,
                              ways[j].options | FILE_SYNCHRONOUS_IO_NONALERT, &handle, &info );
            printf( "  %s: %#lx", ways[j].name, (unsigned long)status );
            if (!status) { printf( " info %u", (unsigned int)info ); CloseHandle( handle ); }
            finish( path, !!(ways[j].options & FILE_DIRECTORY_FILE), argc > 2 );
        }
        wsprintfW( path, L"%s\\c%u-d", argv[1], i );
        sa.lpSecurityDescriptor = sd;
        if (CreateDirectoryW( path, &sa )) printf( "  CreateDirectoryW: ok" );
        else printf( "  CreateDirectoryW: error %lu", GetLastError() );
        finish( path, 1, argc > 2 );
        LocalFree( sd );
    }

    printf( "a folder that exists with an empty DACL:\n" );
    wsprintfW( path, L"%s\\existing", argv[1] );
    CreateDirectoryW( path, NULL );
    sd = make_sd( L"D:P" );
    if (!nt_file( path, NULL, WRITE_DAC, FILE_OPEN, FILE_DIRECTORY_FILE, &handle, &info ))
    {
        SetKernelObjectSecurity( handle, DACL_SECURITY_INFORMATION, sd );
        CloseHandle( handle );
    }
    for (j = 0; j < 2; j++)
    {
        status = nt_file( path, sd, FILE_LIST_DIRECTORY | SYNCHRONIZE, j ? FILE_OPEN_IF : FILE_CREATE,
                          FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, &handle, &info );
        printf( "  %s: %#lx\n", j ? "FILE_OPEN_IF" : "FILE_CREATE", (unsigned long)status );
        if (!status) CloseHandle( handle );
    }
    LocalFree( sd );
    printf( "  afterwards" );
    finish( path, 1, argc > 2 );
    return 0;
}
