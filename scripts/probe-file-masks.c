/*
 * How the masks of a descriptor given to, or inherited by, a file or folder read back (BXSRV-1)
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
 * Usage: probe-file-masks DIRECTORY
 * Makes the folder "masks" in DIRECTORY, which must not be there yet, and everything else inside it; all of it is removed.
 */

#include <windows.h>
#include <sddl.h>
#include <stdio.h>

/* @ is the user, who needs an entry of their own */
static const WCHAR given[] = L"D:P(D;;0x1fffff;;;BG)(A;;GA;;;@)(A;;GR;;;WD)(A;;0x80000002;;;IU)(A;;0x1fffff;;;BO)(A;;0xfffffff;;;PU)"
                             L"(A;OICI;0x1fffff;;;BU)(A;OICIIO;0x1fffff;;;BA)(A;OICIIO;GA;;;SY)";
/* every entry but the user's is inherit-only, so that the folder keeps it as given. CREATOR OWNER's has a mask of its own:
 * of two equal entries that a child inherits Windows keeps one */
static const WCHAR parent[] = L"D:P(D;OICIIO;0x1fffff;;;BG)(A;OICI;GA;;;@)(A;OICIIO;0x1fffff;;;BO)(A;OICIIO;0xfffffff;;;PU)(A;OICIIO;GA;;;SY)"
                              L"(A;OICIIO;GR;;;BU)(A;OICIIO;0x80000002;;;IU)(A;OIIO;0x1fffff;;;NS)(A;CIIO;0x1fffff;;;LS)"
                              L"(A;OICINPIO;0x1fffff;;;BA)(A;OICIIO;0x120fff;;;CO)";

static WCHAR me[200], root[MAX_PATH];

static PSECURITY_DESCRIPTOR make_sd( const WCHAR *in )
{
    WCHAR text[2500], *out = text;
    PSECURITY_DESCRIPTOR ret = NULL;

    for (; *in; in++)
    {
        if (*in == '@') { lstrcpyW( out, me ); out += lstrlenW( out ); }
        else *out++ = *in;
    }
    *out = 0;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( text, SDDL_REVISION_1, &ret, NULL ))
        printf( "bad SDDL, error %lu\n", GetLastError() );
    return ret;
}

static void show( const char *name, HANDLE handle )
{
    BYTE buffer[4096];
    BOOL present, def;
    DWORD size, i;
    ACL *acl;
    ACCESS_ALLOWED_ACE *ace;
    WCHAR *sid;

    printf( "%s:\n", name );
    if (!GetKernelObjectSecurity( handle, DACL_SECURITY_INFORMATION, buffer, sizeof(buffer), &size ))
    {
        printf( "  unreadable, error %lu\n", GetLastError() );
        return;
    }
    GetSecurityDescriptorDacl( buffer, &present, &acl, &def );
    if (!present || !acl) { printf( "  no DACL\n" ); return; }
    for (i = 0; i < acl->AceCount; i++)
    {
        GetAce( acl, i, (void **)&ace );
        ConvertSidToStringSidW( &ace->SidStart, &sid );
        printf( "  %s %02x %08lx %ls\n", ace->Header.AceType ? "deny " : "allow", ace->Header.AceFlags, ace->Mask,
                lstrcmpW( sid, me ) ? sid : L"the user" );
        LocalFree( sid );
    }
}

/* name is made in the folder, with sd or, when that is NULL, with what it inherits */
static void test( const char *what, const WCHAR *folder, const WCHAR *name, BOOL dir, PSECURITY_DESCRIPTOR sd )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), sd };
    WCHAR path[MAX_PATH];
    char text[100];
    HANDLE handle;

    wsprintfW( path, L"%s\\%s", folder, name );
    sprintf( text, "%s, %s", dir ? "folder" : "file", what );
    if (dir && !CreateDirectoryW( path, sd ? &sa : NULL ))
    {
        printf( "%s: not created, error %lu\n", text, GetLastError() );
        return;
    }
    handle = CreateFileW( path, READ_CONTROL | WRITE_DAC | DELETE, 7, sd ? &sa : NULL, dir ? OPEN_EXISTING : CREATE_NEW,
                          dir ? FILE_FLAG_BACKUP_SEMANTICS : 0, 0 );
    if (handle == INVALID_HANDLE_VALUE) printf( "%s: not opened, error %lu\n", text, GetLastError() );
    else
    {
        show( text, handle );
        if (sd)
        {
            sprintf( text, "%s, set later", dir ? "folder" : "file" );
            if (SetKernelObjectSecurity( handle, DACL_SECURITY_INFORMATION, sd )) show( text, handle );
            else printf( "%s: error %lu\n", text, GetLastError() );
        }
        CloseHandle( handle );
    }
    if (dir ? !RemoveDirectoryW( path ) : !DeleteFileW( path )) printf( "%s: not removed, error %lu\n", text, GetLastError() );
}

int wmain( int argc, WCHAR **argv )
{
    BYTE buffer[256];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    PSECURITY_DESCRIPTOR sd;
    HANDLE token;
    WCHAR *str;
    DWORD size;

    if (argc != 2 || lstrlenW( argv[1] ) > 200) { printf( "usage: probe-file-masks DIRECTORY\n" ); return 1; }
    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token );
    GetTokenInformation( token, TokenUser, user, sizeof(buffer), &size );
    ConvertSidToStringSidW( user->User.Sid, &str );
    lstrcpyW( me, str );

    wsprintfW( root, L"%s\\masks", argv[1] );
    if (!(sa.lpSecurityDescriptor = make_sd( parent )) || !(sd = make_sd( given ))) return 1;
    if (!CreateDirectoryW( root, &sa )) { printf( "folder not created, error %lu\n", GetLastError() ); return 1; }
    test( "given at creation", root, L"file", FALSE, sd );
    test( "given at creation", root, L"folder", TRUE, sd );
    test( "inherited", root, L"file", FALSE, NULL );
    test( "inherited", root, L"folder", TRUE, NULL );
    if (!RemoveDirectoryW( root )) printf( "folder not removed, error %lu\n", GetLastError() );
    return 0;
}
