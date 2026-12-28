/*
 * Stored descriptors, step 3 (docs/STORED_FILE_DESCRIPTORS.md): the cost of creates for ordinary programs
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
 * lab measurement for step 3 of docs/STORED_FILE_DESCRIPTORS.md: N creates (CreateFile CREATE_NEW, close) in DIR by an
 * ordinary program, then N deletes; prints the milliseconds of each */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

int wmain( int argc, WCHAR **argv )
{
    LARGE_INTEGER freq, t0, t1, t2;
    WCHAR path[MAX_PATH];
    int i, n = argc > 2 ? _wtoi( argv[2] ) : 10000;
    HANDLE file;

    if (argc < 2) return 1;
    CreateDirectoryW( argv[1], NULL );
    QueryPerformanceFrequency( &freq );
    QueryPerformanceCounter( &t0 );
    for (i = 0; i < n; i++)
    {
        swprintf( path, MAX_PATH, L"%ls\\f%05d.txt", argv[1], i );
        file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL );
        if (file == INVALID_HANDLE_VALUE) { printf( "create %d failed %lu\n", i, GetLastError() ); return 1; }
        CloseHandle( file );
    }
    QueryPerformanceCounter( &t1 );
    for (i = 0; i < n; i++)
    {
        swprintf( path, MAX_PATH, L"%ls\\f%05d.txt", argv[1], i );
        DeleteFileW( path );
    }
    QueryPerformanceCounter( &t2 );
    printf( "creates %.0f ms, deletes %.0f ms\n", (t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart,
            (t2.QuadPart - t1.QuadPart) * 1000.0 / freq.QuadPart );
    return 0;
}
