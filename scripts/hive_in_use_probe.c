/*
 * Windows-side probe: what a user's own program may do with the user's loaded hive file and the folder that holds it.
 * Windows refuses every open but one for the attributes with a sharing violation (32), and a rename or a replace of
 * the file; WineExplorer's launcher-started server does the same for the user.reg it serves (server/session0.c,
 * session0_hive_file_in_use). Run on Windows with the path of NTUSER.DAT, under Wine with the prefix's user.reg.
 * Read-only by intent: every write it tries is expected to be refused; a probe that gets through says so and
 * changes nothing (a write handle is closed unused, a rename is moved back).
 *
 * Usage: hive_in_use_probe HIVE-FILE
 * Output: one line per case, "name=OPENED" or "name=error N".
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 */

#include <windows.h>
#include <stdio.h>
#include <wchar.h>

static void try_open( const WCHAR *path, DWORD access, const char *what )
{
    HANDLE h = CreateFileW( path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                            FILE_FLAG_BACKUP_SEMANTICS, NULL );

    if (h == INVALID_HANDLE_VALUE) printf( "%s=error %lu\n", what, GetLastError() );
    else
    {
        printf( "%s=OPENED\n", what );
        CloseHandle( h );
    }
}

int wmain( int argc, WCHAR **argv )
{
    WCHAR dir[MAX_PATH], other[MAX_PATH], moved[MAX_PATH], *slash;
    HANDLE h;

    if (argc < 2) { printf( "usage: hive_in_use_probe HIVE-FILE\n" ); return 2; }
    wcsncpy( dir, argv[1], MAX_PATH - 1 );
    dir[MAX_PATH - 1] = 0;
    if (!(slash = wcsrchr( dir, '\\' ))) return 2;
    *slash = 0;

    try_open( argv[1], FILE_READ_ATTRIBUTES, "attributes" );
    try_open( argv[1], GENERIC_READ, "read" );
    try_open( argv[1], GENERIC_WRITE, "write" );
    try_open( argv[1], DELETE, "delete" );

    /* replace it with another file of the folder */
    swprintf( other, MAX_PATH, L"%ls\\hive-probe.tmp", dir );  /* %ls: wide with MSVC and mingw alike */
    h = CreateFileW( other, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    if (h != INVALID_HANDLE_VALUE) CloseHandle( h );
    else fprintf( stderr, "note: the replacement file %ls could not be made: %lu\n", other, GetLastError() );
    if (MoveFileExW( other, argv[1], MOVEFILE_REPLACE_EXISTING )) printf( "replace=REPLACED\n" );
    else printf( "replace=error %lu\n", GetLastError() );
    DeleteFileW( other );

    /* rename the folder that holds it */
    swprintf( moved, MAX_PATH, L"%ls-hive-probe", dir );
    if (MoveFileExW( dir, moved, 0 ))
    {
        printf( "folder_rename=RENAMED\n" );
        MoveFileExW( moved, dir, 0 );
    }
    else printf( "folder_rename=error %lu\n", GetLastError() );
    return 0;
}
