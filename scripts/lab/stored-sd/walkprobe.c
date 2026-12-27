/*
 * Stored descriptors, step 3 (docs/STORED_FILE_DESCRIPTORS.md): files without one, judged by their folder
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
 * lab probe for step 3 of docs/STORED_FILE_DESCRIPTORS.md: files without a stored descriptor are judged by their folder
 * for a confined token. "setup DIR" makes DIR with a DACL that gives the user all and Everyone modify, inherited;
 * "check FILE" opens FILE for writing with a token restricted to Everyone and prints the result. */
#include <windows.h>
#include <stdio.h>

static HANDLE everyone_token(void)
{
    SID_IDENTIFIER_AUTHORITY world = { SECURITY_WORLD_SID_AUTHORITY };
    SID_AND_ATTRIBUTES restricting;
    HANDLE process, restricted, imp = NULL;
    PSID everyone;

    OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &process );
    AllocateAndInitializeSid( &world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone );
    restricting.Sid = everyone;
    restricting.Attributes = 0;
    if (CreateRestrictedToken( process, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 1, &restricting, &restricted ))
        DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &imp );
    return imp;
}

int wmain( int argc, WCHAR **argv )
{
    if (argc == 3 && !wcscmp( argv[1], L"setup" ))
    {
        SID_IDENTIFIER_AUTHORITY world = { SECURITY_WORLD_SID_AUTHORITY };
        BYTE user_buf[256], acl_buf[256];
        TOKEN_USER *user = (TOKEN_USER *)user_buf;
        ACL *acl = (ACL *)acl_buf;
        SECURITY_DESCRIPTOR sd;
        SECURITY_ATTRIBUTES sa = { sizeof(sa), &sd, FALSE };
        HANDLE process;
        PSID everyone;
        DWORD len;

        OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &process );
        GetTokenInformation( process, TokenUser, user_buf, sizeof(user_buf), &len );
        AllocateAndInitializeSid( &world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone );
        InitializeAcl( acl, sizeof(acl_buf), ACL_REVISION );
        AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE, FILE_ALL_ACCESS, user->User.Sid );
        AddAccessAllowedAceEx( acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                               FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE, everyone );
        InitializeSecurityDescriptor( &sd, SECURITY_DESCRIPTOR_REVISION );
        SetSecurityDescriptorDacl( &sd, TRUE, acl, FALSE );
        printf( "setup %s\n", CreateDirectoryW( argv[2], &sa ) ? "ok" : "failed" );
        return 0;
    }
    if (argc == 3 && !wcscmp( argv[1], L"check" ))
    {
        HANDLE token = everyone_token(), file;

        if (!token || !SetThreadToken( NULL, token ))
        {
            printf( "no restricted token\n" );
            return 1;
        }
        file = CreateFileW( argv[2], GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
        if (file == INVALID_HANDLE_VALUE) printf( "write refused, error %lu\n", GetLastError() );
        else
        {
            printf( "write granted\n" );
            CloseHandle( file );
        }
        SetThreadToken( NULL, NULL );
        return 0;
    }
    printf( "usage: setup DIR | check FILE\n" );
    return 1;
}
