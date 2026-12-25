/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * test-blank-call [undo]: wexhost's WexPasswordProtectBlank with the password of the first input line, for test-pam.sh
 * test-blank-call as SID [undo]: the same in a process with a token of that account, as in a program that another administrator elevated
 *                                (the token is made here: only where elevation is not enforced)
 *
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <stdio.h>
#include <string.h>

static int run_as( const char *sid, BOOL undo )
{
    NTSTATUS (WINAPI *create)( HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, TOKEN_TYPE, LUID *, LARGE_INTEGER *, TOKEN_USER *, TOKEN_GROUPS *,
                               TOKEN_PRIVILEGES *, TOKEN_OWNER *, TOKEN_PRIMARY_GROUP *, TOKEN_DEFAULT_DACL *, TOKEN_SOURCE * );
    static BYTE groups[8192], privs[4096], primary[256];
    char path[MAX_PATH], cmd[MAX_PATH + 256];
    OBJECT_ATTRIBUTES attr = { sizeof(attr) };
    STARTUPINFOA si = { sizeof(si) };
    TOKEN_SOURCE source = { "wexpt" };
    TOKEN_DEFAULT_DACL dacl = { NULL };
    LARGE_INTEGER never;
    PROCESS_INFORMATION pi;
    TOKEN_STATISTICS stats;
    TOKEN_USER user;
    TOKEN_OWNER owner;
    HANDLE own, token;
    NTSTATUS status;
    DWORD size, code = 1;

    create = (void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtCreateToken" );
    memset( &user, 0, sizeof(user) );
    if (!create || !ConvertStringSidToSidA( sid, &user.User.Sid ) || !OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &own ) ||
        !GetTokenInformation( own, TokenGroups, groups, sizeof(groups), &size ) || !GetTokenInformation( own, TokenPrivileges, privs, sizeof(privs), &size ) ||
        !GetTokenInformation( own, TokenPrimaryGroup, primary, sizeof(primary), &size ) || !GetTokenInformation( own, TokenStatistics, &stats, sizeof(stats), &size ))
    {
        printf( "no token parts %lu\n", GetLastError() );
        return 1;
    }
    owner.Owner = user.User.Sid;
    never.QuadPart = 0x7fffffffffffffffll;
    status = create( &token, TOKEN_ALL_ACCESS, &attr, TokenPrimary, &stats.AuthenticationId, &never, &user, (TOKEN_GROUPS *)groups, (TOKEN_PRIVILEGES *)privs,
                     &owner, (TOKEN_PRIMARY_GROUP *)primary, &dacl, &source );
    if (status) { printf( "no token 0x%lx\n", (unsigned long)status ); return 1; }
    GetModuleFileNameA( NULL, path, sizeof(path) );
    snprintf( cmd, sizeof(cmd), "\"%s\" is %s%s", path, sid, undo ? " undo" : "" );
    if (!CreateProcessAsUserA( token, path, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi )) { printf( "no process %lu\n", GetLastError() ); return 1; }
    WaitForSingleObject( pi.hProcess, INFINITE );
    GetExitCodeProcess( pi.hProcess, &code );
    return code;
}

/* the control: this process has that account's token */
static BOOL token_is( const char *sid )
{
    BYTE buf[256];
    HANDLE token;
    DWORD size;
    char *own;

    return OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ) && GetTokenInformation( token, TokenUser, buf, sizeof(buf), &size ) &&
           ConvertSidToStringSidA( ((TOKEN_USER *)buf)->User.Sid, &own ) && !strcmp( own, sid );
}

int main( int argc, char **argv )
{
    DWORD (WINAPI *protect_blank)( HWND, const char *, BOOL );
    char password[256] = "";
    BOOL undo = argc > 1 && !strcmp( argv[argc - 1], "undo" );
    HMODULE module;

    if (argc > 2 && !strcmp( argv[1], "as" )) return run_as( argv[2], undo );
    if (argc > 2 && !token_is( argv[2] )) { printf( "another token\n" ); return 1; }
    module = LoadLibraryA( "wexhost.dll" );
    if (!module || !(protect_blank = (void *)GetProcAddress( module, "WexPasswordProtectBlank" ))) { printf( "no call\n" ); return 1; }
    if (!fgets( password, sizeof(password), stdin )) return 2;
    password[strcspn( password, "\r\n" )] = 0;
    printf( "err=%lu\n", protect_blank( NULL, password, undo ) );
    SecureZeroMemory( password, sizeof(password) );
    return 0;
}
