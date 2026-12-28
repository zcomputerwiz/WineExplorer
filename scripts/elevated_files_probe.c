/*
 * Files that elevated programs make in the machine root (docs/ELEVATED_FILE_OWNERSHIP.md, BXSRV-25): what the maker and
 * what others may do with them. Used by section c7_owner of scripts/test_sysrun_server.sh.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
 * version. It is distributed WITHOUT ANY WARRANTY; see the GNU General Public License for more details.
 *
 *   install DIR OWN        as an installer: files, folders and descriptors below DIR, and a file OWN of the user's own
 *   use DIR                an elevated program later, also another administrator's: everything on what install made
 *   attribs DIR            an elevated program: read-only files that get or lose hidden and system, one file for each way (B429)
 *   attack DIR             a limited program: everything it must not be able to do
 *   shared DIR NAME OTHER  a user in the folder that install opened to Users: makes NAME, changes OTHER
 *   adds DIR               a user in a folder where Users may only add: makes a file there
 *   replaces DIR           the same user or another one: every way to replace or remove the installer's file there
 *   junction DIR           an elevated program: makes DIR\link a junction, asks for it, and takes it back, twice
 *   read_always DIR NAME   opens a file for reading that would be made if it were not there
 *   clean DIR NAME         an elevated uninstall in a sticky folder: opens and removes a user's file
 *   many DIR N             makes N files
 *   move FROM TO           moves a file
 *   who FILE               writes which build it is (LABEL, given to the compiler), its user and session: also as a service
 * One line "NAME=ERROR" for each step, 0 is done.
 */
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <stdio.h>

#ifndef LABEL
#define LABEL "original"
#endif

static char dir[MAX_PATH];

static const char *in( const char *name )
{
    static char path[4][MAX_PATH];
    static int i;

    i = (i + 1) % 4;
    snprintf( path[i], MAX_PATH, "%s\\%s", dir, name );
    return path[i];
}

static void say( const char *name, BOOL ok )
{
    printf( "%s=%lu\n", name, ok ? 0 : GetLastError() );
}

static BOOL opened( HANDLE h )
{
    if (h == INVALID_HANDLE_VALUE) return FALSE;  /* closing it would succeed: it is the current process's handle */
    CloseHandle( h );
    return TRUE;
}

static BOOL put( const char *path, const char *text, DWORD disposition, const char *sddl )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    DWORD n, err;
    HANDLE h;
    BOOL ok;

    if (sddl && !ConvertStringSecurityDescriptorToSecurityDescriptorA( sddl, 1, &sa.lpSecurityDescriptor, NULL )) return FALSE;
    h = CreateFileA( path, GENERIC_WRITE, FILE_SHARE_READ, sddl ? &sa : NULL, disposition, 0, NULL );
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    SetFilePointer( h, 0, NULL, FILE_END );
    ok = WriteFile( h, text, strlen( text ), &n, NULL );
    err = GetLastError();
    CloseHandle( h );
    SetLastError( err );
    return ok;
}

static BOOL folder( const char *path, const char *sddl )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };

    if (sddl && !ConvertStringSecurityDescriptorToSecurityDescriptorA( sddl, 1, &sa.lpSecurityDescriptor, NULL )) return FALSE;
    return CreateDirectoryA( path, sddl ? &sa : NULL );
}

static BOOL set_dacl( const char *path, const char *sddl )
{
    PSECURITY_DESCRIPTOR sd;
    BOOL present, defaulted;
    DWORD err;
    PACL dacl;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA( sddl, 1, &sd, NULL )) return FALSE;
    GetSecurityDescriptorDacl( sd, &present, &dacl, &defaulted );
    err = SetNamedSecurityInfoA( (char *)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                 NULL, NULL, dacl, NULL );
    SetLastError( err );
    return !err;
}

static BOOL set_time( const char *path, DWORD access, FILETIME *ft )
{
    HANDLE h = CreateFileA( path, access, 7, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL );
    DWORD err;
    BOOL ok;

    if (h == INVALID_HANDLE_VALUE) return FALSE;
    ok = SetFileTime( h, NULL, NULL, ft );
    err = GetLastError();
    CloseHandle( h );
    SetLastError( err );
    return ok;
}

static void print_owner( const char *name, const char *path )
{
    PSECURITY_DESCRIPTOR sd;
    char *str = NULL;
    PSID owner;

    if (!GetNamedSecurityInfoA( (char *)path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, NULL, NULL, NULL, &sd ))
        ConvertSidToStringSidA( owner, &str );
    printf( "owner_%s=%s\n", name, str ? str : "?" );
}

/* times and attributes, and whether they are there afterwards; a time alone leaves the attributes (B429) */
static void attributes( const char *tag, const char *path )
{
    static const struct { const char *name; DWORD set, want; } steps[] =
    {
        { "readonly", FILE_ATTRIBUTE_READONLY, FILE_ATTRIBUTE_READONLY },
        /* from read-only, and from none: two ways in the server */
        { "readonly_system", FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM, FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM },
        { "readonly_only", FILE_ATTRIBUTE_READONLY, FILE_ATTRIBUTE_READONLY },
        { "normal", FILE_ATTRIBUTE_NORMAL, 0 },
        { "readonly_hidden", FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN, FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN },
        { "hidden", FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM },
        { "normal_again", FILE_ATTRIBUTE_NORMAL, 0 },
    };
    const DWORD mask = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
    FILETIME ft = { 0x12345680, 0x01c00000 };
    WIN32_FILE_ATTRIBUTE_DATA data;
    char name[64];
    unsigned int i;

    snprintf( name, sizeof(name), "%s_time", tag );
    say( name, set_time( path, FILE_WRITE_ATTRIBUTES, &ft ));
    if (GetFileAttributesExA( path, GetFileExInfoStandard, &data ))
        printf( "%s_time_kept=%d\n", tag, CompareFileTime( &data.ftLastWriteTime, &ft ) != 0 );
    for (i = 0; i < ARRAYSIZE(steps); i++)
    {
        snprintf( name, sizeof(name), "%s_%s", tag, steps[i].name );
        if (!SetFileAttributesA( path, steps[i].set )) say( name, FALSE );
        else printf( "%s=%s\n", name, (GetFileAttributesA( path ) & mask) == steps[i].want ? "0" : "not kept" );

        ft.dwLowDateTime += 20000000;
        snprintf( name, sizeof(name), "%s_%s_time", tag, steps[i].name );
        if (!set_time( path, FILE_WRITE_ATTRIBUTES, &ft )) say( name, FALSE );
        else if (!GetFileAttributesExA( path, GetFileExInfoStandard, &data )) say( name, FALSE );
        else printf( "%s=%s\n", name, (data.dwFileAttributes & mask) != steps[i].want ? "attributes not kept" :
                     CompareFileTime( &data.ftLastWriteTime, &ft ) ? "time not kept" : "0" );
    }
}

/* a file made with these attributes, which then gets others, unless SET is 0, and a time: ends with WANT */
static void attribs_file( const char *name, DWORD create, DWORD set, DWORD want )
{
    const DWORD mask = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
    FILETIME ft = { 0x12345680, 0x01c00000 };
    char path[MAX_PATH];

    snprintf( path, sizeof(path), "%s\\at_%s.txt", dir, name );
    if (!opened( CreateFileA( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, create, NULL ))) say( name, FALSE );
    else if ((GetFileAttributesA( path ) & mask) != (create & mask)) printf( "%s=not made with %#lx\n", name, create );
    else if (set && !SetFileAttributesA( path, set )) say( name, FALSE );
    else if ((GetFileAttributesA( path ) & mask) != want) printf( "%s=has %#lx\n", name, GetFileAttributesA( path ));
    else if (!set_time( path, FILE_WRITE_ATTRIBUTES, &ft )) say( name, FALSE );
    else printf( "%s=%s\n", name, (GetFileAttributesA( path ) & mask) == want ? "0" : "lost by the time" );
}

/* a read-only and hidden file is overwritten: refused, as on Windows, or it has the new attributes */
static void attribs_over( const char *name )
{
    const DWORD mask = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
    char path[MAX_PATH];

    snprintf( path, sizeof(path), "%s\\at_%s.txt", dir, name );
    if (!opened( CreateFileA( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN, NULL ))) say( name, FALSE );
    else if (opened( CreateFileA( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL )))
        printf( "%s=%s\n", name, (GetFileAttributesA( path ) & mask) ? "the old attributes are left" : "0" );
    else if (GetLastError() != ERROR_ACCESS_DENIED) say( name, FALSE );
    else printf( "%s=%s\n", name, (GetFileAttributesA( path ) & mask) == (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN) ? "0" : "refused and changed" );
}

static const char admins_only[] = "D:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)";
static const char users_modify[] = "D:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)(A;OICI;0x1301bf;;;BU)";
/* as ProgramData's own entry for Users: they add files and folders, also in subfolders, and remove nothing */
static const char users_add[] = "D:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)(A;OICI;0x1200a9;;;BU)(A;CI;0x116;;;BU)";
/* the same for this folder only: a folder made in it stays closed to them */
static const char users_add_here[] = "D:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)(A;OICI;0x1200a9;;;BU)(A;;0x116;;;BU)";
static const char services_only[] = "D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;NS)";
static const char normal[] = "D:P(A;;FA;;;BA)(A;;FA;;;SY)(A;;0x1200a9;;;BU)";

int main( int argc, char **argv )
{
    if (argc < 3) return 2;
    snprintf( dir, sizeof(dir), "%s", argv[2] );
    setvbuf( stdout, NULL, _IONBF, 0 );

    if (!strcmp( argv[1], "install" ) && argc == 4)
    {
        say( "folder", folder( dir, NULL ));
        say( "app", put( in( "app.txt" ), "app", CREATE_NEW, NULL ));
        say( "program", put( in( "prog.exe" ), "MZ", CREATE_NEW, NULL ));
        say( "truncated", put( in( "app.txt" ), "app", CREATE_ALWAYS, NULL ));
        say( "open_always", put( in( "always.txt" ), "x", OPEN_ALWAYS, NULL ));
        say( "read_only_new", opened( CreateFileA( in( "ro.txt" ), GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_READONLY, NULL )));
        say( "locked_folder", folder( in( "locked" ), admins_only ));
        say( "locked_file", put( in( "locked\\key.txt" ), "key", CREATE_NEW, admins_only ));
        say( "locked_later", put( in( "later.txt" ), "key", CREATE_NEW, NULL ) && set_dacl( in( "later.txt" ), admins_only ));
        say( "open_folder", folder( in( "open" ), users_modify ));
        say( "open_file", put( in( "open\\admin.txt" ), "admin", CREATE_NEW, NULL ));
        say( "opened_later", folder( in( "open2" ), NULL ) && set_dacl( in( "open2" ), users_modify ));
        say( "add", folder( in( "add" ), users_add ) && put( in( "add\\prog.exe" ), "MZ", CREATE_NEW, NULL ));
        say( "add_sub", folder( in( "add\\sub" ), NULL ));
        say( "add_later", folder( in( "add2" ), NULL ) && set_dacl( in( "add2" ), users_add ) &&
                          put( in( "add2\\prog.exe" ), "MZ", CREATE_NEW, NULL ));
        say( "add_here", folder( in( "add3" ), users_add_here ) && put( in( "add3\\prog.exe" ), "MZ", CREATE_NEW, NULL ) &&
                         folder( in( "add3\\sub" ), NULL ));
        say( "add_then_modify", folder( in( "add4" ), users_add ) && set_dacl( in( "add4" ), users_modify ));
        say( "services", folder( in( "locked\\services" ), services_only ) && put( in( "locked\\services\\a.txt" ), "a", CREATE_NEW, NULL ));
        say( "own", put( argv[3], "own", CREATE_ALWAYS, NULL ));
        print_owner( "app", in( "app.txt" )); print_owner( "folder", dir ); print_owner( "own", argv[3] );
    }
    else if (!strcmp( argv[1], "use" ))
    {
        attributes( "app", in( "app.txt" )); attributes( "folder", dir );
        say( "write", put( in( "app.txt" ), "+", OPEN_EXISTING, NULL ));
        say( "locked_write", put( in( "locked\\key.txt" ), "+", OPEN_EXISTING, NULL ));
        say( "later_write", put( in( "later.txt" ), "+", OPEN_EXISTING, NULL ));
        say( "locked_dacl", set_dacl( in( "locked\\key.txt" ), normal ) && set_dacl( in( "locked\\key.txt" ), admins_only ));
        say( "rename", MoveFileA( in( "app.txt" ), in( "app2.txt" )) && MoveFileA( in( "app2.txt" ), in( "app.txt" )));
        say( "replace", put( in( "new.txt" ), "new", CREATE_ALWAYS, NULL ) && MoveFileExA( in( "new.txt" ), in( "always.txt" ), MOVEFILE_REPLACE_EXISTING ));
        say( "delete", DeleteFileA( in( "always.txt" )) && put( in( "always.txt" ), "x", CREATE_NEW, NULL ));
        say( "delete_locked", put( in( "locked\\tmp.txt" ), "t", CREATE_NEW, admins_only ) && DeleteFileA( in( "locked\\tmp.txt" )));
    }
    else if (!strcmp( argv[1], "attribs" ))
    {
        const DWORD r = FILE_ATTRIBUTE_READONLY, h = FILE_ATTRIBUTE_HIDDEN, s = FILE_ATTRIBUTE_SYSTEM;

        attribs_file( "new", r | h, 0, r | h );
        attribs_file( "new_system", r | h | s, 0, r | h | s );
        attribs_file( "hide", r, r | h, r | h );
        attribs_file( "show", r | h, r, r );
        attribs_file( "both", FILE_ATTRIBUTE_NORMAL, r | s, r | s );
        attribs_file( "back", r | h, h, h );
        attribs_file( "none", r | h, FILE_ATTRIBUTE_NORMAL, 0 );
        attribs_over( "over" );
    }
    else if (!strcmp( argv[1], "attack" ))
    {
        FILETIME ft = { 0, 0x01c00000 };

        say( "write", put( in( "app.txt" ), "bad", OPEN_EXISTING, NULL ));
        say( "truncate", put( in( "app.txt" ), "bad", CREATE_ALWAYS, NULL ));
        say( "program", put( in( "prog.exe" ), "bad", OPEN_EXISTING, NULL ));
        /* Wine says that the delete is done and finds out when the file is closed (BXSRV-30): what counts is the file */
        if (DeleteFileA( in( "app.txt" )) && GetFileAttributesA( in( "app.txt" )) != INVALID_FILE_ATTRIBUTES)
            SetLastError( ERROR_ACCESS_DENIED ), say( "delete", FALSE );
        else say( "delete", GetFileAttributesA( in( "app.txt" )) == INVALID_FILE_ATTRIBUTES );
        say( "dacl", set_dacl( in( "app.txt" ), users_modify ));
        say( "rename", MoveFileA( in( "app.txt" ), in( "gone.txt" )));
        say( "new_file", put( in( "bad.txt" ), "bad", CREATE_NEW, NULL ));
        say( "new_folder", folder( in( "bad" ), NULL ));
        say( "time", set_time( in( "app.txt" ), FILE_WRITE_ATTRIBUTES, &ft ));
        say( "readonly", SetFileAttributesA( in( "app.txt" ), FILE_ATTRIBUTE_READONLY ));
        say( "folder_time", set_time( dir, FILE_WRITE_ATTRIBUTES, &ft ));
        say( "read_locked", opened( CreateFileA( in( "locked\\key.txt" ), GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL )));
        say( "read_later", opened( CreateFileA( in( "later.txt" ), GENERIC_READ, 7, NULL, OPEN_EXISTING, 0, NULL )));
        say( "folder_rename", MoveFileA( dir, "C:\\Program Files\\gone" ));
    }
    else if (!strcmp( argv[1], "shared" ) && argc == 5)
    {
        say( "make", put( in( argv[3] ), "mine", CREATE_NEW, NULL ));
        say( "change_other", put( in( argv[4] ), "+", OPEN_EXISTING, NULL ));
    }
    else if (!strcmp( argv[1], "adds" ))
        say( "adds", put( in( "user.exe" ), "MZuser", CREATE_ALWAYS, NULL ) && folder( in( "userdir" ), NULL ));
    else if (!strcmp( argv[1], "replaces" ))
    {
        if (DeleteFileA( in( "prog.exe" )) && GetFileAttributesA( in( "prog.exe" )) != INVALID_FILE_ATTRIBUTES)
            SetLastError( ERROR_ACCESS_DENIED ), say( "delete", FALSE );  /* BXSRV-30, as in attack */
        else say( "delete", GetFileAttributesA( in( "prog.exe" )) == INVALID_FILE_ATTRIBUTES );
        say( "rename", MoveFileA( in( "prog.exe" ), in( "gone.exe" )));
        say( "replace", MoveFileExA( in( "user.exe" ), in( "prog.exe" ), MOVEFILE_REPLACE_EXISTING ));
        say( "write", put( in( "prog.exe" ), "bad", OPEN_EXISTING, NULL ));
    }
    else if (!strcmp( argv[1], "junction" ))
    {
        static const WCHAR target[] = L"\\??\\C:\\windows";
        struct { DWORD tag; WORD len, reserved, sub_off, sub_len, print_off, print_len; WCHAR path[64]; } data = { IO_REPARSE_TAG_MOUNT_POINT };
        /* Wine takes only the size of its whole REPARSE_DATA_BUFFER here */
        struct { DWORD tag; WORD len, reserved; BYTE rest[16]; } none = { IO_REPARSE_TAG_MOUNT_POINT };
        char name[32], buf[1024];
        DWORD n;
        HANDLE h;
        int i;

        data.sub_len = sizeof(target) - sizeof(WCHAR);
        data.print_off = sizeof(target);
        memcpy( data.path, target, sizeof(target) );
        data.len = 8 + sizeof(target) + sizeof(WCHAR);
        say( "folder", folder( in( "link" ), NULL ));
        for (i = 1; i <= 2; i++)
        {
            h = CreateFileA( in( "link" ), GENERIC_READ | GENERIC_WRITE, 7, NULL, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL );
            snprintf( name, sizeof(name), "set%d", i );
            say( name, DeviceIoControl( h, FSCTL_SET_REPARSE_POINT, &data, 8 + data.len, NULL, 0, &n, NULL ));
            snprintf( name, sizeof(name), "get%d", i );
            say( name, DeviceIoControl( h, FSCTL_GET_REPARSE_POINT, NULL, 0, buf, sizeof(buf), &n, NULL ));
            snprintf( name, sizeof(name), "delete%d", i );
            say( name, DeviceIoControl( h, FSCTL_DELETE_REPARSE_POINT, &none, sizeof(none), NULL, 0, &n, NULL ));
            CloseHandle( h );
        }
        if (GetFileAttributesA( in( "link" )) & FILE_ATTRIBUTE_REPARSE_POINT) SetLastError( ERROR_ALREADY_EXISTS ), say( "plain_again", FALSE );
        else say( "plain_again", TRUE );
    }
    else if (!strcmp( argv[1], "hardlink" )) say( "hardlink", CreateHardLinkA( in( "ro2.txt" ), in( "ro.txt" ), NULL ));
    else if (!strcmp( argv[1], "read_always" ) && argc == 4)
        say( "read_always", opened( CreateFileA( in( argv[3] ), GENERIC_READ, 7, NULL, OPEN_ALWAYS, 0, NULL )));
    else if (!strcmp( argv[1], "clean" ) && argc == 4)
    {
        say( "open_always", put( in( argv[3] ), "+", OPEN_ALWAYS, NULL ));
        say( "delete", DeleteFileA( in( argv[3] )));
        say( "make", put( in( "admins.txt" ), "x", CREATE_NEW, NULL ));
        say( "delete_own", DeleteFileA( in( "admins.txt" )));
    }
    else if (!strcmp( argv[1], "many" ) && argc == 4)
    {
        int i, n = atoi( argv[3] );
        DWORD start = GetTickCount();
        char name[32];

        for (i = 0; i < n; i++)
        {
            snprintf( name, sizeof(name), "f%d.txt", i );
            if (!put( in( name ), "x", CREATE_NEW, NULL )) break;
        }
        say( "many", i == n );
        printf( "many_ms=%lu\n", GetTickCount() - start );
    }
    else if (!strcmp( argv[1], "move" ) && argc == 4) say( "move", MoveFileA( argv[2], argv[3] ));
    else if (!strcmp( argv[1], "who" ))
    {
        BYTE buf[256];
        DWORD len, session = 0;
        char *sid = NULL;
        HANDLE token;
        FILE *f;

        if (!(f = fopen( argv[2], "w" ))) return 1;
        ProcessIdToSessionId( GetCurrentProcessId(), &session );
        if (OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ) &&
            GetTokenInformation( token, TokenUser, buf, sizeof(buf), &len ))
            ConvertSidToStringSidA( ((TOKEN_USER *)buf)->User.Sid, &sid );
        fprintf( f, "program=%s user=%s session=%lu\n", LABEL, sid ? sid : "?", session );
        fclose( f );
    }
    else return 2;
    return 0;
}
