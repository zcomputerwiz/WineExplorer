/*
 * Which rights the owner of a file or directory gets whatever its DACL says (implicit owner rights, OWNER RIGHTS ACEs)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * Usage: probe-owner-rights.exe <existing writable directory>
 *        probe-owner-rights.exe lock <new file>       makes a file with full access for SYSTEM only
 *        probe-owner-rights.exe open <existing file>  the single opens, as the caller
 * Each case makes a file, sets its DACL through a handle opened before, opens it by name with single rights, and
 * removes it. Nothing outside the given directory is changed.
 */
#include <windows.h>
#include <winternl.h>
#include <aclapi.h>
#include <sddl.h>
#include <stdio.h>

typedef NTSTATUS (NTAPI *open_fn)( HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, IO_STATUS_BLOCK *, ULONG, ULONG );
typedef BOOLEAN (NTAPI *path_fn)( const WCHAR *, UNICODE_STRING *, WCHAR **, void * );
typedef NTSTATUS (NTAPI *query_fn)( HANDLE, int, void *, ULONG, ULONG * );

static open_fn pNtOpenFile;
static path_fn pRtlDosPathNameToNtPathName_U;
static query_fn pNtQueryObject;

static const struct { const char *name; ACCESS_MASK access; } rights[] =
{
    { "RC", READ_CONTROL },
    { "WDAC", WRITE_DAC },
    { "RC|WDAC", READ_CONTROL | WRITE_DAC },
    { "RC|SYNC", READ_CONTROL | SYNCHRONIZE },
    { "SYNC", SYNCHRONIZE },
    { "READ_ATTR", FILE_READ_ATTRIBUTES },
    { "RC|READ_ATTR", READ_CONTROL | FILE_READ_ATTRIBUTES },
    { "READ_DATA", FILE_READ_DATA },
    { "WRITE_DATA", FILE_WRITE_DATA },
    { "RC|READ_DATA", READ_CONTROL | FILE_READ_DATA },
    { "WRITE_OWNER", WRITE_OWNER },
    { "DELETE", DELETE },
    { "MAX", MAXIMUM_ALLOWED },
    { "RC|MAX", READ_CONTROL | MAXIMUM_ALLOWED },
};

static NTSTATUS nt_open( const WCHAR *path, ACCESS_MASK access, HANDLE *h )
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attr;
    IO_STATUS_BLOCK io;

    *h = NULL;
    if (!pRtlDosPathNameToNtPathName_U( path, &name, NULL, NULL )) return 0xc0000033;
    InitializeObjectAttributes( &attr, &name, OBJ_CASE_INSENSITIVE, 0, NULL );
    return pNtOpenFile( h, access, &attr, &io, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0 );
}

static void opens( const char *who, const WCHAR *path, HANDLE token )
{
    unsigned int i;
    HANDLE h;

    printf( "  as %s:", who );
    if (token && !ImpersonateLoggedOnUser( token )) { printf( " cannot impersonate, error %lu\n", GetLastError() ); return; }
    for (i = 0; i < sizeof(rights) / sizeof(rights[0]); i++)
    {
        NTSTATUS status = nt_open( path, rights[i].access, &h );

        if (status) printf( " %s=%lx", rights[i].name, status );
        else
        {
            ULONG info[14] = { 0 }, len;
            pNtQueryObject( h, 0, info, sizeof(info), &len );
            printf( " %s=ok(%lx)", rights[i].name, info[1] );
            CloseHandle( h );
        }
    }
    h = CreateFileW( path, READ_CONTROL, 7, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );
    printf( " CreateFile(RC)=%lu", h == INVALID_HANDLE_VALUE ? GetLastError() : 0 );
    if (h != INVALID_HANDLE_VALUE) CloseHandle( h );
    h = CreateFileW( path, READ_CONTROL, 7, NULL, OPEN_ALWAYS, FILE_FLAG_BACKUP_SEMANTICS, NULL );
    printf( " CreateFile(RC,OPEN_ALWAYS)=%lu", h == INVALID_HANDLE_VALUE ? GetLastError() : 0 );
    if (h != INVALID_HANDLE_VALUE) CloseHandle( h );
    if (token) RevertToSelf();
    printf( "\n" );
}

static void by_name( const WCHAR *path )
{
    PSECURITY_DESCRIPTOR sd = NULL;
    WCHAR *str = NULL;
    DWORD err;

    err = GetNamedSecurityInfoW( (WCHAR *)path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                 NULL, NULL, NULL, NULL, &sd );
    printf( "  GetNamedSecurityInfo=%lu", err );
    if (!err && ConvertSecurityDescriptorToStringSecurityDescriptorW( sd, SDDL_REVISION_1, OWNER_SECURITY_INFORMATION |
                                                                      DACL_SECURITY_INFORMATION, &str, NULL ))
    {
        /* only the DACL: the owner's SID is an account's */
        WCHAR *dacl = wcsstr( str, L"D:" );
        printf( " %ls", dacl ? dacl : L"(no DACL)" );
        LocalFree( str );
    }
    if (sd) LocalFree( sd );
    err = SetNamedSecurityInfoW( (WCHAR *)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                 NULL, NULL, NULL, NULL );
    printf( " SetNamedSecurityInfo=%lu", err );
    {
        HANDLE h;
        NTSTATUS status = nt_open( path, FILE_READ_DATA, &h );
        printf( " then READ_DATA=%lx\n", status );
        if (h) CloseHandle( h );
    }
}

static void test( const WCHAR *dir, const char *what, const WCHAR *sddl, const WCHAR *user, int is_dir,
                  HANDLE not_owner, HANDLE low )
{
    static int count;
    WCHAR path[MAX_PATH], text[1024], *pos;
    PSECURITY_DESCRIPTOR sd;
    int empty_mask = !!wcsstr( sddl, L";0x0;" );
    HANDLE h;

    swprintf( path, MAX_PATH, L"%ls\\owner-%lu-%d", dir, GetCurrentProcessId(), ++count );
    if (is_dir) CreateDirectoryW( path, NULL );
    else CloseHandle( CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL ));
    h = CreateFileW( path, READ_CONTROL | WRITE_DAC | DELETE, 7, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );
    if (h == INVALID_HANDLE_VALUE) { printf( "%s: cannot make it, error %lu\n", what, GetLastError() ); return; }

    /* @ stands for the user */
    for (pos = text; *sddl; sddl++)
        if (*sddl == '@') { wcscpy( pos, user ); pos += wcslen( user ); }
        else *pos++ = *sddl;
    *pos = 0;
    /* an empty mask is put in by hand: Wine's SDDL parser refuses it */
    if (empty_mask) wcsstr( text, L";0x0;" )[3] = '1';
    printf( "%s%s:\n", is_dir ? "directory, " : "", what );
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( text, SDDL_REVISION_1, &sd, NULL ))
        printf( "  bad SDDL, error %lu\n", GetLastError() );
    else
    {
        if (empty_mask)
        {
            BOOL present, defaulted;
            ACCESS_ALLOWED_ACE *ace;
            ACL *dacl;

            if (GetSecurityDescriptorDacl( sd, &present, &dacl, &defaulted ) && present && GetAce( dacl, 0, (void **)&ace ) &&
                ace->Mask == 1) ace->Mask = 0;
            else printf( "  no empty mask\n" );
        }
        if (!SetKernelObjectSecurity( h, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd ))
            printf( "  cannot set, error %lu\n", GetLastError() );
        LocalFree( sd );
        opens( "owner", path, NULL );
        if (not_owner) opens( "deny-only owner", path, not_owner );
        if (low) opens( "low integrity", path, low );
        by_name( path );
    }
    {
        FILE_DISPOSITION_INFO info = { TRUE };
        if (!SetFileInformationByHandle( h, FileDispositionInfo, &info, sizeof(info) ))
            printf( "  not removed, error %lu\n", GetLastError() );
    }
    CloseHandle( h );
}

static int lock( const WCHAR *path )
{
    HANDLE h = CreateFileW( path, GENERIC_WRITE | WRITE_DAC, 0, NULL, CREATE_NEW, 0, NULL );
    PSECURITY_DESCRIPTOR sd;
    BOOL ok;

    if (h == INVALID_HANDLE_VALUE) { printf( "lock=FAIL create error %lu\n", GetLastError() ); return 1; }
    ConvertStringSecurityDescriptorToSecurityDescriptorW( L"D:P(A;;FA;;;SY)", SDDL_REVISION_1, &sd, NULL );
    ok = SetKernelObjectSecurity( h, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd );
    printf( "lock=%s error %lu\n", ok ? "PASS" : "FAIL", ok ? 0 : GetLastError() );
    CloseHandle( h );
    return !ok;
}

int wmain( int argc, WCHAR **argv )
{
    static const struct { const char *what; const WCHAR *sddl; } cases[] =
    {
        { "empty DACL", L"D:P" },
        { "deny all to the owner", L"D:P(D;;FA;;;@)" },
        { "deny all to Everyone", L"D:P(D;;FA;;;WD)" },
        { "deny all to Everyone, then full to the owner", L"D:P(D;;FA;;;WD)(A;;FA;;;@)" },
        { "full to SYSTEM only", L"D:P(A;;FA;;;SY)" },
        { "OWNER RIGHTS allow RC", L"D:P(A;;RC;;;OW)" },
        { "OWNER RIGHTS allow WDAC", L"D:P(A;;WD;;;OW)" },
        { "OWNER RIGHTS allow RC and WDAC", L"D:P(A;;RCWD;;;OW)" },
        { "OWNER RIGHTS allow read data only", L"D:P(A;;0x1;;;OW)" },
        { "OWNER RIGHTS allow nothing", L"D:P(A;;0x0;;;OW)" },
        { "OWNER RIGHTS deny WDAC", L"D:P(D;;WD;;;OW)" },
        { "OWNER RIGHTS deny RC and WDAC", L"D:P(D;;RCWD;;;OW)" },
        { "OWNER RIGHTS deny read data", L"D:P(D;;0x1;;;OW)" },
        { "OWNER RIGHTS deny RC and WDAC, full to the owner", L"D:P(D;;RCWD;;;OW)(A;;FA;;;@)" },
        { "full to the owner, then OWNER RIGHTS deny RC and WDAC", L"D:P(A;;FA;;;@)(D;;RCWD;;;OW)" },
        { "OWNER RIGHTS allow read data, full to the owner", L"D:P(A;;0x1;;;OW)(A;;FA;;;@)" },
        { "OWNER RIGHTS inherit-only allow nothing", L"D:P(A;OICIIO;0x0;;;OW)" },
        { "Everyone allow RC only", L"D:P(A;;RC;;;WD)" },
        { "owner write data only", L"D:P(A;;0x2;;;@)" },
    };
    char buffer[256], owner_buffer[256];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    TOKEN_OWNER *owner = (TOKEN_OWNER *)owner_buffer;
    SID_AND_ATTRIBUTES deny[2] = { { NULL } };
    BOOL other_owner;
    HANDLE token, not_owner = NULL, low = NULL;
    WCHAR *sid;
    DWORD size;
    unsigned int i;

    setvbuf( stdout, NULL, _IONBF, 0 );
    if (argc < 2) { printf( "usage: probe-owner-rights <directory>\n" ); return 2; }
    pNtOpenFile = (open_fn)GetProcAddress( GetModuleHandleA( "ntdll" ), "NtOpenFile" );
    pNtQueryObject = (query_fn)GetProcAddress( GetModuleHandleA( "ntdll" ), "NtQueryObject" );
    pRtlDosPathNameToNtPathName_U = (path_fn)GetProcAddress( GetModuleHandleA( "ntdll" ), "RtlDosPathNameToNtPathName_U" );
    if (argc >= 3 && !wcscmp( argv[1], L"lock" )) return lock( argv[2] );
    if (argc >= 3 && !wcscmp( argv[1], L"open" )) { opens( "caller", argv[2], NULL ); return 0; }
    OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &token );
    GetTokenInformation( token, TokenUser, user, sizeof(buffer), &size );
    ConvertSidToStringSidW( user->User.Sid, &sid );
    printf( "%d-bit probe\n", (int)sizeof(void *) * 8 );

    /* the same user with the owner of its files for deny only: the file's owner is somebody the opener is not. That owner
     * is not the user itself for LocalSystem or an elevated administrator */
    GetTokenInformation( token, TokenOwner, owner, sizeof(owner_buffer), &size );
    other_owner = !EqualSid( owner->Owner, user->User.Sid );
    if (other_owner) printf( "the token's owner is not the user\n" );
    deny[0].Sid = user->User.Sid;
    deny[1].Sid = owner->Owner;
    if (!CreateRestrictedToken( token, 0, 1 + other_owner, deny, 0, NULL, 0, NULL, &not_owner ))
        printf( "no deny-only token, error %lu\n", GetLastError() );
    if (DuplicateTokenEx( token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &low ))
    {
        TOKEN_MANDATORY_LABEL label = { { NULL, SE_GROUP_INTEGRITY } };
        ConvertStringSidToSidW( L"S-1-16-4096", &label.Label.Sid );
        if (!SetTokenInformation( low, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( label.Label.Sid ) ))
            printf( "no low integrity token, error %lu\n", GetLastError() );
    }
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        test( argv[1], cases[i].what, cases[i].sddl, sid, 0, not_owner, low );
    test( argv[1], "empty DACL", L"D:P", sid, 1, not_owner, low );
    test( argv[1], "deny all to the owner", L"D:P(D;;FA;;;@)", sid, 1, not_owner, low );
    test( argv[1], "OWNER RIGHTS deny RC and WDAC", L"D:P(D;;RCWD;;;OW)", sid, 1, not_owner, low );
    printf( "done\n" );
    return 0;
}
