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
 *   locked DIR                B292: descriptors that leave the owner without read or write, given at the create and set
 *                             later, read back through the open handle; "locked=PASS" when all are as given. Leaves
 *                             locked-*.tmp in DIR, locked as last set
 *   clearro PATH              B292: set and clear the file's read-only attribute, query its security, check that the
 *                             attribute is still clear, and delete it; "clearro=PASS"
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

/* the ACEs of two DACLs are the same: count, types, masks and SIDs */
static BOOL same_aces( const ACL *a, const ACL *b )
{
    WORD i;

    if (!a || !b || a->AceCount != b->AceCount) return FALSE;
    for (i = 0; i < a->AceCount; i++)
    {
        ACCESS_ALLOWED_ACE *x, *y;

        if (!GetAce( (ACL *)a, i, (void **)&x ) || !GetAce( (ACL *)b, i, (void **)&y )) return FALSE;
        if (x->Header.AceType != y->Header.AceType || x->Mask != y->Mask || !EqualSid( &x->SidStart, &y->SidStart ))
            return FALSE;
    }
    return TRUE;
}

static int locked_failures;

static void locked_check( const WCHAR *what, HANDLE h, const ACL *given )
{
    char buffer[2048];
    SECURITY_DESCRIPTOR *sd = (SECURITY_DESCRIPTOR *)buffer;
    BOOL present = FALSE, defaulted, ok;
    PACL dacl = NULL;
    DWORD size;

    ok = GetKernelObjectSecurity( h, DACL_SECURITY_INFORMATION, sd, sizeof(buffer), &size );
    if (!ok) wprintf( L"ROW %ls | GetKernelObjectSecurity error %lu\n", what, GetLastError() );
    else
    {
        GetSecurityDescriptorDacl( sd, &present, &dacl, &defaulted );
        ok = present && same_aces( dacl, given );
        wprintf( L"ROW %ls | %d ACEs read back, %u given, %ls\n", what, present && dacl ? dacl->AceCount : -1,
                 given->AceCount, ok ? L"same" : L"DIFFERENT" );
    }
    if (!ok) locked_failures++;
}

static void locked_set( const WCHAR *what, HANDLE h, ACL *acl )
{
    SECURITY_DESCRIPTOR sd;

    InitializeSecurityDescriptor( &sd, SECURITY_DESCRIPTOR_REVISION );
    SetSecurityDescriptorDacl( &sd, TRUE, acl, FALSE );
    if (!SetKernelObjectSecurity( h, DACL_SECURITY_INFORMATION, &sd ))
    {
        wprintf( L"ROW %ls | SetKernelObjectSecurity error %lu\n", what, GetLastError() );
        locked_failures++;
        return;
    }
    locked_check( what, h, acl );
}

static HANDLE locked_open( const WCHAR *what, const WCHAR *dir, const WCHAR *name, ACL *acl, BOOL is_dir )
{
    SECURITY_DESCRIPTOR sd;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), &sd, FALSE };
    WCHAR path[MAX_PATH];
    HANDLE h;

    InitializeSecurityDescriptor( &sd, SECURITY_DESCRIPTOR_REVISION );
    SetSecurityDescriptorDacl( &sd, TRUE, acl, FALSE );
    swprintf( path, ARRAYSIZE(path), L"%ls\\locked-%ls.tmp", dir, name );
    if (is_dir) CreateDirectoryW( path, NULL );
    h = CreateFileW( path, is_dir ? FILE_LIST_DIRECTORY | READ_CONTROL | WRITE_DAC : GENERIC_READ | GENERIC_WRITE | WRITE_DAC,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, acl ? &sa : NULL,
                     is_dir ? OPEN_EXISTING : CREATE_NEW, is_dir ? FILE_FLAG_BACKUP_SEMANTICS : FILE_ATTRIBUTE_NORMAL, NULL );
    if (h == INVALID_HANDLE_VALUE)
    {
        wprintf( L"ROW %ls | create error %lu\n", what, GetLastError() );
        locked_failures++;
    }
    return h;
}

static int locked( const WCHAR *dir )
{
    char user_buf[256], bufs[4][256];
    TOKEN_USER *user = (TOKEN_USER *)user_buf;
    ACL *empty = (ACL *)bufs[0], *deny = (ACL *)bufs[1], *nowrite = (ACL *)bufs[2], *allow = (ACL *)bufs[3];
    HANDLE token, h;
    DWORD size;
    int i;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ) ||
        !GetTokenInformation( token, TokenUser, user, sizeof(user_buf), &size )) return 1;
    CloseHandle( token );
    for (i = 0; i < 4; i++) InitializeAcl( (ACL *)bufs[i], sizeof(bufs[i]), ACL_REVISION );
    AddAccessDeniedAce( deny, ACL_REVISION, FILE_ALL_ACCESS, user->User.Sid );
    AddAccessDeniedAce( nowrite, ACL_REVISION, FILE_WRITE_DATA | FILE_APPEND_DATA, user->User.Sid );
    AddAccessAllowedAce( nowrite, ACL_REVISION, FILE_ALL_ACCESS, user->User.Sid );
    AddAccessAllowedAce( allow, ACL_REVISION, FILE_ALL_ACCESS, user->User.Sid );

    if ((h = locked_open( L"create empty", dir, L"create-empty", empty, FALSE )) != INVALID_HANDLE_VALUE)
    {
        locked_check( L"create empty", h, empty );
        CloseHandle( h );
    }
    if ((h = locked_open( L"create deny", dir, L"create-deny", deny, FALSE )) != INVALID_HANDLE_VALUE)
    {
        locked_check( L"create deny", h, deny );
        CloseHandle( h );
    }
    if ((h = locked_open( L"create no-write", dir, L"create-nowrite", nowrite, FALSE )) != INVALID_HANDLE_VALUE)
    {
        locked_check( L"create no-write", h, nowrite );
        CloseHandle( h );
    }
    for (i = 0; i < 2; i++)
    {
        if ((h = locked_open( i ? L"directory" : L"file", dir, i ? L"set-dir" : L"set-file", NULL, i )) == INVALID_HANDLE_VALUE)
            continue;
        locked_set( i ? L"directory set empty" : L"file set empty", h, empty );
        locked_set( i ? L"directory set deny, locked before" : L"file set deny, locked before", h, deny );
        locked_set( i ? L"directory set empty, locked before" : L"file set empty, locked before", h, empty );
        locked_set( i ? L"directory set allow" : L"file set allow", h, allow );
        locked_set( i ? L"directory set no-write" : L"file set no-write", h, nowrite );
        locked_set( i ? L"directory set deny" : L"file set deny", h, deny );
        CloseHandle( h );
    }
    wprintf( L"locked=%ls\n", locked_failures ? L"FAIL" : L"PASS" );
    return !!locked_failures;
}

static int clearro( const WCHAR *path )
{
    DWORD attr;
    BOOL ok;

    if (!SetFileAttributesW( path, FILE_ATTRIBUTE_READONLY ) || !SetFileAttributesW( path, FILE_ATTRIBUTE_NORMAL ))
        wprintf( L"ROW clearro | SetFileAttributes error %lu\n", GetLastError() );
    show( L"clearro", path );
    attr = GetFileAttributesW( path );
    wprintf( L"ROW clearro | attributes after the query %#lx\n", attr );
    ok = DeleteFileW( path );
    wprintf( L"ROW clearro | delete %d error %lu\n", ok, ok ? 0 : GetLastError() );
    ok = ok && attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_READONLY);
    wprintf( L"clearro=%ls\n", ok ? L"PASS" : L"FAIL" );
    return !ok;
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
    if (!wcscmp( argv[1], L"locked" )) return locked( argv[2] );
    if (!wcscmp( argv[1], L"clearro" )) return clearro( argv[2] );
    if (!wcscmp( argv[1], L"burst" ) && argc >= 4) return burst( argv[2], wcstoul( argv[3], NULL, 10 ) );
    wprintf( L"usage: see the source\n" );
    return 2;
}
