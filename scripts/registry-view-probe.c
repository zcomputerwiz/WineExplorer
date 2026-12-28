/* WineExplorer Desktop Environment - registry views of names relative to a key (B415)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
/*
 * A key opened in one registry view, and names relative to it with no flag, KEY_WOW64_32KEY and KEY_WOW64_64KEY. The
 * probe's own key BASE exists in both views; "where" says in each key which view it is in. It runs on Windows, too.
 *
 *   probe setup ROOT BASE          makes the keys (ROOT: hklm or hkcu; BASE: a key below a redirected one)
 *   probe table ROOT BASE          one line for each view of the parent (p) and flag of the name (f):
 *                                  open: "where" of the key opened; o64, o32: errors for keys that only one view has;
 *                                  real: whether its real name is below Wow6432Node; deep: a key below it, opened
 *                                  without a flag; dup, dupa: a duplicate, with the same access and with KEY_READ;
 *                                  push, pull: a duplicate in another process; enum: its subkeys; create, delete, tree:
 *                                  the views in which a new key appeared, and in which RegDeleteKeyEx and (without a
 *                                  flag only) RegDeleteTree removed one
 *   probe read ROOT BASE           its part that only reads
 *   probe write ROOT BASE          the same with keys opened for writing: a 32-bit program without elevation gets
 *                                  virtual keys for these below HKLM\Software
 *   probe refused ROOT BASE        a program that may only read the keys: what it gets for opening one for writing, making
 *                                  one, setting a value, and deleting one, with and without what is below it; closed:
 *                                  reading the key Closed (the caller may have closed it in one view)
 *   probe store ROOT BASE          BASE: a key that everybody may read and only an administrator may write (Software). A
 *                                  new key in it, named WexB415-<p>-<f>: whether it was made, in which of the user's
 *                                  virtual stores it is (plain, wow: below Wow6432Node), and which views read it. The
 *                                  first line has this process's virtualization flags; with "on" as a further argument
 *                                  it first turns virtualization on for itself, as Task Manager does for a program
 *   probe impersonate hklm Software  a new key as above, made and opened while the thread impersonates its own process, and by
 *                                  the process itself
 *   probe hold ROOT BASE FILE      open and deep, again after FILE exists (session 0 was restarted meanwhile)
 *   probe clean ROOT BASE          removes the keys
 *   probe xget                     the other process of push and pull
 *
 * Build: x86_64-w64-mingw32-gcc / i686-w64-mingw32-gcc -municode -o probe.exe registry-view-probe.c -ladvapi32 -lntdll */

#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <string.h>

NTSYSAPI NTSTATUS NTAPI NtQueryKey( HANDLE, int, void *, ULONG, ULONG * );

static const REGSAM flags[] = { 0, KEY_WOW64_32KEY, KEY_WOW64_64KEY };
static const char * const names[] = { "none", "32", "64" };
static HKEY root;
static WCHAR base[256];

static HKEY open_abs( const WCHAR *sub, REGSAM view, REGSAM access )
{
    WCHAR path[512];
    HKEY key = NULL;

    _snwprintf( path, ARRAYSIZE(path) - 1, sub ? L"%s\\%s" : L"%s", base, sub );
    path[ARRAYSIZE(path) - 1] = 0;
    if (RegOpenKeyExW( root, path, 0, access | view, &key )) return NULL;
    return key;
}

static LSTATUS make( const WCHAR *sub, REGSAM view )
{
    const WCHAR *where = view == KEY_WOW64_64KEY ? L"64" : L"32";
    WCHAR path[512];
    LSTATUS ret;
    HKEY key;

    _snwprintf( path, ARRAYSIZE(path) - 1, sub ? L"%s\\%s" : L"%s", base, sub );
    path[ARRAYSIZE(path) - 1] = 0;
    if ((ret = RegCreateKeyExW( root, path, 0, NULL, 0, KEY_ALL_ACCESS | view, NULL, &key, NULL ))) return ret;
    ret = RegSetValueExW( key, L"where", 0, REG_SZ, (const BYTE *)where, 3 * sizeof(WCHAR) );
    RegCloseKey( key );
    return ret;
}

static void drop( const WCHAR *sub, REGSAM view )
{
    HKEY key = open_abs( NULL, view, KEY_ALL_ACCESS );
    WCHAR path[64];

    if (!key) return;
    _snwprintf( path, ARRAYSIZE(path) - 1, L"%s\\Sub", sub );
    path[ARRAYSIZE(path) - 1] = 0;
    RegDeleteKeyExW( key, path, view, 0 );
    RegDeleteKeyExW( key, sub, view, 0 );
    RegCloseKey( key );
}

/* the views that have a key: "64", "32", "both" or "-" */
static const char *views( const WCHAR *sub )
{
    HKEY k64 = open_abs( sub, KEY_WOW64_64KEY, KEY_READ ), k32 = open_abs( sub, KEY_WOW64_32KEY, KEY_READ );

    if (k64) RegCloseKey( k64 );
    if (k32) RegCloseKey( k32 );
    return k64 ? (k32 ? "both" : "64") : (k32 ? "32" : "-");
}

/* "where" of a key, or the error */
static const char *where( HKEY key )
{
    static char buffers[8][32];
    static int next;
    char *buffer = buffers[next++ % 8];
    DWORD size = 31, type;
    LSTATUS ret;

    memset( buffer, 0, 32 );
    if ((ret = RegQueryValueExA( key, "where", NULL, &type, (BYTE *)buffer, &size ))) sprintf( buffer, "e%ld", ret );
    return buffer;
}

static const char *where_below( HKEY key, const WCHAR *name, REGSAM access )
{
    static char error[32];
    const char *ret;
    LSTATUS status;
    HKEY sub;

    if ((status = RegOpenKeyExW( key, name, 0, access, &sub )))
    {
        sprintf( error, "e%ld", status );
        return error;
    }
    ret = where( sub );
    RegCloseKey( sub );
    return ret;
}

static const char *real_name( HKEY key )
{
    ULONG buffer[512], size, i;
    WCHAR *name = (WCHAR *)(buffer + 1);

    memset( buffer, 0, sizeof(buffer) );
    if (NtQueryKey( key, 3 /* KeyNameInformation */, buffer, sizeof(buffer) - sizeof(WCHAR), &size )) return "error";
    for (i = 0; name[i]; i++) if (!_wcsnicmp( name + i, L"\\Wow6432Node", 12 )) return "wow";
    return "plain";
}

static const char *subkeys( HKEY key )
{
    static char list[256];
    char name[64];
    DWORD i, size;

    list[0] = 0;
    for (i = 0; size = sizeof(name), !RegEnumKeyExA( key, i, name, &size, NULL, NULL, NULL, NULL ); i++)
    {
        if (strlen( list ) + size + 2 > sizeof(list)) break;
        if (i) strcat( list, "," );
        strcat( list, name );
    }
    return list[0] ? list : "-";
}

/* "where" as another process reads it through a duplicate that this one gives it, or that it takes */
static const char *in_child( HKEY key, BOOL push )
{
    static char results[2][32];
    char *result = results[push];
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR self[MAX_PATH], cmd[MAX_PATH + 16];
    HANDLE in_read, in_write, out_read, out_write, copy = key;
    DWORD size, total = 0;
    char line[64];

    strcpy( result, "failed" );
    GetModuleFileNameW( NULL, self, MAX_PATH );
    _snwprintf( cmd, ARRAYSIZE(cmd) - 1, L"\"%s\" xget", self );
    cmd[ARRAYSIZE(cmd) - 1] = 0;
    if (!CreatePipe( &in_read, &in_write, &sa, 0 ) || !CreatePipe( &out_read, &out_write, &sa, 0 )) return result;
    SetHandleInformation( in_write, HANDLE_FLAG_INHERIT, 0 );
    SetHandleInformation( out_read, HANDLE_FLAG_INHERIT, 0 );
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_read;
    si.hStdOutput = si.hStdError = out_write;
    if (!CreateProcessW( self, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi )) return result;
    CloseHandle( in_read );
    CloseHandle( out_write );
    if (push && !DuplicateHandle( GetCurrentProcess(), key, pi.hProcess, &copy, 0, FALSE, DUPLICATE_SAME_ACCESS ))
    {
        sprintf( result, "dup-e%lu", GetLastError() );
        TerminateProcess( pi.hProcess, 1 );
    }
    else
    {
        sprintf( line, "%lx %lx\n", push ? 0ul : GetCurrentProcessId(), (unsigned long)(ULONG_PTR)copy );
        WriteFile( in_write, line, strlen( line ), &size, NULL );
        while (total < 31 && ReadFile( out_read, result + total, 31 - total, &size, NULL ) && size) total += size;
        result[total] = 0;
    }
    CloseHandle( in_write );
    CloseHandle( out_read );
    if (WaitForSingleObject( pi.hProcess, 30000 )) strcpy( result, "timeout" );
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    return result;
}

static int xget(void)
{
    unsigned long pid = 0, value = 0;
    HANDLE copy, process;
    char line[64];
    DWORD got = 0;

    if (!ReadFile( GetStdHandle( STD_INPUT_HANDLE ), line, sizeof(line) - 1, &got, NULL ) || !got) return 1;
    line[got] = 0;
    if (sscanf( line, "%lx %lx", &pid, &value ) != 2) return 1;
    copy = (HANDLE)(ULONG_PTR)value;
    if (pid && (!(process = OpenProcess( PROCESS_DUP_HANDLE, FALSE, pid )) ||
                !DuplicateHandle( process, copy, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS )))
    {
        printf( "take-e%lu", GetLastError() );
        return 1;
    }
    printf( "%s", where( copy ) );
    return 0;
}

static void read_part( HKEY parent, int f, REGSAM access )
{
    HKEY key, copy;
    LSTATUS ret;

    if (access == KEY_READ) ret = RegOpenKeyExW( parent, L"Both", 0, access | flags[f], &key );
    else ret = RegCreateKeyExW( parent, L"Both", 0, NULL, 0, access | flags[f], NULL, &key, NULL );
    if (ret)
    {
        printf( " open=e%ld", ret );
        return;
    }
    printf( " open=%s real=%s deep=%s", where( key ), real_name( key ), where_below( key, L"Deep", KEY_READ ) );
    if (DuplicateHandle( GetCurrentProcess(), key, GetCurrentProcess(), (HANDLE *)&copy, 0, FALSE, DUPLICATE_SAME_ACCESS ))
    {
        printf( " dup=%s", where_below( copy, L"Deep", KEY_READ ) );
        RegCloseKey( copy );
    }
    else printf( " dup=e%lu", GetLastError() );
    if (DuplicateHandle( GetCurrentProcess(), key, GetCurrentProcess(), (HANDLE *)&copy, KEY_READ, FALSE, 0 ))
    {
        printf( " dupa=%s", where_below( copy, L"Deep", KEY_READ ) );
        RegCloseKey( copy );
    }
    else printf( " dupa=e%lu", GetLastError() );
    printf( " push=%s", in_child( key, TRUE ) );
    printf( " pull=%s", in_child( key, FALSE ) );
    printf( " enum=%s", subkeys( key ) );
    RegCloseKey( key );
}

static void write_part( HKEY parent, int f )
{
    LSTATUS ret;
    HKEY key;

    if ((ret = RegCreateKeyExW( parent, L"New", 0, NULL, 0, KEY_ALL_ACCESS | flags[f], NULL, &key, NULL )))
        printf( " create=e%ld", ret );
    else
    {
        RegCloseKey( key );
        printf( " create=%s", views( L"New" ) );
    }
    drop( L"New", KEY_WOW64_64KEY );
    drop( L"New", KEY_WOW64_32KEY );

    make( L"Gone", KEY_WOW64_64KEY );
    make( L"Gone", KEY_WOW64_32KEY );
    ret = RegDeleteKeyExW( parent, L"Gone", flags[f], 0 );
    /* the view that has lost it is the one that does not have it any more */
    printf( " delete=" );
    if (ret) printf( "e%ld", ret );
    else
    {
        const char *left = views( L"Gone" );
        printf( "%s", !strcmp( left, "64" ) ? "32" : !strcmp( left, "32" ) ? "64" : left );
    }
    drop( L"Gone", KEY_WOW64_64KEY );
    drop( L"Gone", KEY_WOW64_32KEY );

    if (f) return;
    make( L"Tree\\Sub", KEY_WOW64_64KEY );
    make( L"Tree\\Sub", KEY_WOW64_32KEY );
    ret = RegDeleteTreeW( parent, L"Tree" );
    printf( " tree=" );
    if (ret) printf( "e%ld", ret );
    else
    {
        const char *left = views( L"Tree" );
        printf( "%s", !strcmp( left, "64" ) ? "32" : !strcmp( left, "32" ) ? "64" : left );
    }
    drop( L"Tree", KEY_WOW64_64KEY );
    drop( L"Tree", KEY_WOW64_32KEY );
}

static void refused_part( HKEY parent, int f )
{
    LSTATUS ret;
    HKEY key;

    ret = RegOpenKeyExW( parent, L"Both", 0, KEY_SET_VALUE | flags[f], &key );
    printf( " write=e%ld", ret );
    if (!ret) RegCloseKey( key );
    ret = RegCreateKeyExW( parent, L"New", 0, NULL, 0, KEY_READ | flags[f], NULL, &key, NULL );
    printf( " create=e%ld", ret );
    if (!ret) RegCloseKey( key );
    if ((ret = RegOpenKeyExW( parent, L"Both", 0, KEY_READ | flags[f], &key ))) printf( " open=e%ld", ret );
    else
    {
        printf( " set=e%ld", RegSetValueExW( key, L"new", 0, REG_SZ, (const BYTE *)L"x", 2 * sizeof(WCHAR) ));
        printf( " below=e%ld", RegCreateKeyExW( key, L"New", 0, NULL, 0, KEY_READ, NULL, &key, NULL ));
        RegCloseKey( key );
    }
    printf( " delete=e%ld", RegDeleteKeyExW( parent, L"Both\\Deep", flags[f], 0 ));
    printf( " closed=%s", where_below( parent, L"Closed", KEY_READ | flags[f] ) );
    if (!f) printf( " tree=e%ld", RegDeleteTreeW( parent, L"Both" ));
}

/* the user's store of a name: below Machine\Software (plain), below its Wow6432Node (wow), both or neither */
static const char *in_store( const WCHAR *name, BOOL remove )
{
    static const WCHAR store[] = L"Software\\Classes\\VirtualStore\\Machine\\Software";
    WCHAR path[256];
    BOOL found[2];
    HKEY key;
    int i;

    for (i = 0; i < 2; i++)
    {
        _snwprintf( path, ARRAYSIZE(path) - 1, L"%s%s\\%s", store, i ? L"\\Wow6432Node" : L"", name );
        path[ARRAYSIZE(path) - 1] = 0;
        found[i] = !RegOpenKeyExW( HKEY_CURRENT_USER, path, 0, KEY_READ | KEY_WOW64_64KEY, &key );
        if (!found[i]) continue;
        RegCloseKey( key );
        if (remove) RegDeleteKeyExW( HKEY_CURRENT_USER, path, KEY_WOW64_64KEY, 0 );
    }
    return found[0] ? (found[1] ? "both" : "plain") : (found[1] ? "wow" : "-");
}

static void virtualization( BOOL on )
{
    DWORD allowed = 9, enabled = 9, size, one = 1, error = 0;
    HANDLE token;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | (on ? TOKEN_ADJUST_DEFAULT : 0), &token )) return;
    if (on && !SetTokenInformation( token, TokenVirtualizationEnabled, &one, sizeof(one) )) error = GetLastError();
    GetTokenInformation( token, TokenVirtualizationAllowed, &allowed, sizeof(allowed), &size );
    GetTokenInformation( token, TokenVirtualizationEnabled, &enabled, sizeof(enabled), &size );
    CloseHandle( token );
    printf( "virtualization allowed=%lu enabled=%lu error=%lu\n", allowed, enabled, error );
}

static void store_part( HKEY parent, int p, int f )
{
    static const WCHAR * const wide[] = { L"none", L"32", L"64" };
    WCHAR name[64];
    LSTATUS ret;
    HKEY key;

    _snwprintf( name, ARRAYSIZE(name) - 1, L"WexB415-%s-%s", wide[p], wide[f] );
    name[ARRAYSIZE(name) - 1] = 0;
    if (strcmp( in_store( name, FALSE ), "-" ))
    {
        printf( " there-already" );
        return;
    }
    if ((ret = RegCreateKeyExW( parent, name, 0, NULL, 0, KEY_ALL_ACCESS | flags[f], NULL, &key, NULL )))
    {
        printf( " create=e%ld store=%s", ret, in_store( name, TRUE ) );
        return;
    }
    ret = RegSetValueExW( key, L"where", 0, REG_SZ, (const BYTE *)L"store", 6 * sizeof(WCHAR) );
    printf( " create=ok set=e%ld real=%s", ret, real_name( key ) );
    RegCloseKey( key );
    printf( " store=%s", in_store( name, FALSE ) );
    printf( " again=%s", where_below( parent, name, KEY_READ | flags[f] ) );
    printf( " by32=%s", where( open_abs( name, KEY_WOW64_32KEY, KEY_READ ) ) );
    printf( " by64=%s", where( open_abs( name, KEY_WOW64_64KEY, KEY_READ ) ) );
    in_store( name, TRUE );
    printf( " left=%s", in_store( name, FALSE ) );
}

static void impersonate_part(void)
{
    static const WCHAR name[] = L"WexB415-imp";
    LSTATUS made, opened;
    HKEY parent = open_abs( NULL, 0, KEY_READ ), key;
    int i;

    for (i = 0; i < 3; i++)
    {
        if (i != 1 && !ImpersonateSelf( SecurityImpersonation )) printf( "ImpersonateSelf: e%lu\n", GetLastError() );
        made = RegCreateKeyExW( parent, name, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL );
        if (!made) RegCloseKey( key );
        opened = RegOpenKeyExW( parent, name, 0, KEY_READ, &key );
        if (!opened) RegCloseKey( key );
        RevertToSelf();
        printf( "%s create=", i == 1 ? "itself" : "impersonating" );
        if (made) printf( "e%ld", made ); else printf( "ok" );
        printf( " open=" );
        if (opened) printf( "e%ld", opened ); else printf( "ok" );
        printf( " store=%s\n", in_store( name, FALSE ) );
    }
    in_store( name, TRUE );
    printf( "left=%s\n", in_store( name, FALSE ) );
    RegCloseKey( parent );
}

static void clean(void)
{
    static const WCHAR * const subs[] = { L"Both\\Deep", L"Both", L"Closed", L"Only64", L"Only32", L"New", L"Gone", L"Tree" };
    int v, i;

    for (v = 1; v < 3; v++)
    {
        HKEY key;
        WCHAR *last, parent[256];

        for (i = 0; i < ARRAYSIZE(subs); i++) drop( subs[i], flags[v] );
        lstrcpyW( parent, base );
        if (!(last = wcsrchr( parent, '\\' ))) continue;
        *last++ = 0;
        if (RegOpenKeyExW( root, parent, 0, KEY_READ | flags[v], &key )) continue;
        RegDeleteKeyExW( key, last, flags[v], 0 );
        RegCloseKey( key );
    }
}

int wmain( int argc, WCHAR **argv )
{
    HKEY held[3][3];
    int p, f, i;
    LSTATUS ret = 0;

    setvbuf( stdout, NULL, _IONBF, 0 );
    if (argc == 2 && !lstrcmpW( argv[1], L"xget" )) return xget();
    if (argc < 4) return 2;
    root = !lstrcmpW( argv[2], L"hklm" ) ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    lstrcpynW( base, argv[3], ARRAYSIZE(base) );

    if (!lstrcmpW( argv[1], L"impersonate" ))
    {
        impersonate_part();
        return 0;
    }
    if (!lstrcmpW( argv[1], L"clean" ))
    {
        clean();
        printf( "clean=%s\n", views( NULL ) );
        return 0;
    }
    if (!lstrcmpW( argv[1], L"setup" ))
    {
        for (f = 1; f < 3 && !ret; f++)
            if (!(ret = make( NULL, flags[f] )) && !(ret = make( L"Both", flags[f] )) &&
                !(ret = make( L"Both\\Deep", flags[f] )) && !(ret = make( L"Closed", flags[f] )))
                ret = make( f == 2 ? L"Only64" : L"Only32", flags[f] );
        printf( "setup=%ld views=%s\n", ret, views( NULL ) );
        return ret != 0;
    }
    if (!lstrcmpW( argv[1], L"hold" ) && argc == 5)
    {
        for (i = 0; i < 2; i++)
        {
            for (p = 0; p < 3; p++)
            {
                HKEY parent = i ? NULL : open_abs( NULL, flags[p], KEY_READ );

                for (f = 0; f < 3; f++)
                {
                    if (!i && RegOpenKeyExW( parent, L"Both", 0, KEY_READ | flags[f], &held[p][f] )) held[p][f] = NULL;
                    printf( "%s p=%s f=%s open=%s deep=%s\n", i ? "again" : "first", names[p], names[f],
                            where( held[p][f] ), where_below( held[p][f], L"Deep", KEY_READ ) );
                }
                if (parent) RegCloseKey( parent );
            }
            if (!i) printf( "held\n" );
            for (p = 0; !i && p < 1200 && GetFileAttributesW( argv[4] ) == INVALID_FILE_ATTRIBUTES; p++) Sleep( 100 );
        }
        return 0;
    }
    if (lstrcmpW( argv[1], L"table" ) && lstrcmpW( argv[1], L"read" ) && lstrcmpW( argv[1], L"write" ) &&
        lstrcmpW( argv[1], L"refused" ) && lstrcmpW( argv[1], L"store" )) return 2;
    if (argv[1][0] == 's') virtualization( argc > 4 && !lstrcmpW( argv[4], L"on" ) );
    for (p = 0; p < 3; p++)
    {
        HKEY parent = open_abs( NULL, flags[p], KEY_READ );

        if (!parent)
        {
            printf( "p=%s no parent\n", names[p] );
            return 1;
        }
        for (f = 0; f < 3; f++)
        {
            printf( "p=%s f=%s", names[p], names[f] );
            if (!lstrcmpW( argv[1], L"refused" ) || argv[1][0] == 's')
            {
                if (argv[1][0] == 's') store_part( parent, p, f );
                else refused_part( parent, f );
                printf( "\n" );
                continue;
            }
            read_part( parent, f, argv[1][0] == 'w' ? KEY_ALL_ACCESS : KEY_READ );
            if (argv[1][0] != 'w')
            {
                printf( " o64=%s", where_below( parent, L"Only64", KEY_READ | flags[f] ) );
                printf( " o32=%s", where_below( parent, L"Only32", KEY_READ | flags[f] ) );
            }
            if (argv[1][0] == 't') write_part( parent, f );
            printf( "\n" );
        }
        RegCloseKey( parent );
    }
    return 0;
}
