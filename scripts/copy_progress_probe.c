/*
 * SHFileOperationW with many files: its progress window, and what is where after a cancel (docs/STOCK_CHANGES.md, OS-214)
 *
 *   copy_progress_probe DIR OTHER FILES CASE    DIR and OTHER on different drives, made and emptied by the caller
 *
 * CASE copy, move, delete or full (one file that is larger than OTHER has room for). Prints the windows of this process, the result, and
 * how many of the files are complete in each place. A move that is cancelled must leave every file complete in one of the two.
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

#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

#define SIZE 100000

static HWND owner;
static DWORD start;
static int closing, painted, disabled_seen;

static LRESULT CALLBACK owner_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_PAINT) painted++;
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static BOOL CALLBACK window( HWND hwnd, LPARAM param )
{
    static HWND last;
    WCHAR title[100];
    DWORD pid;

    GetWindowThreadProcessId( hwnd, &pid );
    if (pid != GetCurrentProcessId() || !IsWindowVisible( hwnd ) || hwnd == owner || hwnd == last) return TRUE;
    last = hwnd;
    GetWindowTextW( hwnd, title, 100 );
    printf( "window after %s: %ls, owned %d, owner enabled %d\n", GetTickCount() - start < 900 ? "less than 0.9 s" : "about a second",
            title, GetWindow( hwnd, GW_OWNER ) == owner, IsWindowEnabled( owner ) );
    if (!IsWindowEnabled( owner )) disabled_seen = 1;
    InvalidateRect( owner, NULL, TRUE );
    painted = 0;
    Sleep( 400 );
    printf( "the owner was painted meanwhile: %d\n", painted > 0 );
    if (closing) PostMessageW( hwnd, WM_COMMAND, IDCANCEL, 0 );
    fflush( stdout );
    return FALSE;
}

static DWORD WINAPI watch( void *arg )
{
    for (;;)
    {
        Sleep( 30 );
        if (start) EnumWindows( window, 0 );
    }
}

static void name_of( WCHAR *path, const WCHAR *dir, int i ) { swprintf( path, MAX_PATH, L"%ls\\d%d\\f%d.bin", dir, i % 7, i ); }

static int count( const WCHAR *dir, int files, char *there )
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    WCHAR path[MAX_PATH];
    int i, n = 0;

    for (i = 0; i < files; i++)
    {
        name_of( path, dir, i );
        if (GetFileAttributesExW( path, GetFileExInfoStandard, &a ) && a.nFileSizeLow == SIZE) { there[i] = 1; n++; }
        else if (GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES) printf( "NOT COMPLETE: %ls\n", path );
    }
    return n;
}

int wmain( int argc, WCHAR **argv )
{
    static char data[SIZE];
    WCHAR from[MAX_PATH + 1] = {0}, to[MAX_PATH + 1] = {0}, path[MAX_PATH];
    WNDCLASSW wc = {0};
    SHFILEOPSTRUCTW op = {0};
    int i, files, ret, a, b, lost = 0;
    char *there;
    HANDLE file;
    DWORD n;

    if (argc < 5) return 2;
    files = _wtoi( argv[3] );
    there = calloc( files, 1 );
    swprintf( from, MAX_PATH, L"%ls\\tree", argv[1] );
    swprintf( to, MAX_PATH, L"%ls\\tree", argv[2] );
    CreateDirectoryW( from, NULL );
    for (i = 0; i < 7; i++) { swprintf( path, MAX_PATH, L"%ls\\d%d", from, i ); CreateDirectoryW( path, NULL ); }
    for (i = 0; i < files; i++)
    {
        name_of( path, from, i );
        file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
        WriteFile( file, data, SIZE, &n, NULL );
        CloseHandle( file );
    }

    wc.lpfnWndProc = owner_proc; wc.lpszClassName = L"copy_progress_probe"; wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW( &wc );
    owner = CreateWindowW( wc.lpszClassName, L"owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 400, 300, 0, 0, 0, 0 );
    UpdateWindow( owner );
    CloseHandle( CreateThread( NULL, 0, watch, NULL, 0, NULL ) );

    op.hwnd = owner;
    op.wFunc = !wcscmp( argv[4], L"delete" ) ? FO_DELETE : !wcscmp( argv[4], L"copy" ) ? FO_COPY : FO_MOVE;
    op.pFrom = from;
    op.pTo = op.wFunc == FO_DELETE ? NULL : to;
    op.fFlags = FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR;
    closing = wcscmp( argv[4], L"full" );
    if (!closing) op.fFlags |= FOF_NOERRORUI | FOF_SILENT;
    printf( "%d of %d files made, error %lu\n", count( from, files, there ), files, GetLastError() );
    memset( there, 0, files );
    start = GetTickCount();
    ret = SHFileOperationW( &op );
    printf( "it took %lu ms\n", GetTickCount() - start );
    a = count( from, files, there );
    b = op.wFunc == FO_DELETE ? 0 : count( to, files, there );
    for (i = 0; i < files; i++) lost += !there[i];
    printf( "ret=%#x aborted=%d; complete in the source %s, in the target %s, in neither %s\n", ret, op.fAnyOperationsAborted,
            a == files ? "all" : a ? "some" : "none", b == files ? "all" : b ? "some" : "none", lost == files ? "all" : lost ? "some" : "none" );
    printf( "the owner is enabled %d\n", IsWindowEnabled( owner ) );
    return 0;
}
