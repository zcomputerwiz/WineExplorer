/*
 * SHFileOperationW as an ordinary program calls it, and its windows (section c7_fileop of scripts/test_sysrun_server.sh)
 *
 *   fileop_probe FUNC FLAGS CLICK TO FROM...    FUNC copy, move, delete or rename; TO "-" for delete; FLAGS hexadecimal
 *
 * CLICK is the button pressed in the first window that opens: ok, cancel or none. Prints "window=TITLE|TEXT" for each window of this
 * process and "ret=N aborted=N".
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
#include <wchar.h>

static const WCHAR *click;
static HWND seen[16];
static int count;
static BOOL other;

static BOOL CALLBACK find_window( HWND hwnd, LPARAM lparam )
{
    WCHAR text[600] = L"", title[200] = L"", cls[40] = L"";
    HWND child = NULL;
    DWORD pid;
    int i;

    GetWindowThreadProcessId( hwnd, &pid );
    GetClassNameW( hwnd, cls, ARRAYSIZE(cls) );
    /* the progress window of wexfileop.exe */
    if (pid != GetCurrentProcessId() && !other && IsWindowVisible( hwnd ) && !wcscmp( cls, L"#32770" ) &&
        GetWindowTextW( hwnd, title, ARRAYSIZE(title) ) && !wcscmp( title, L"Copying..." ))
    {
        other = TRUE;
        printf( "other=%ls\n", title );
        fflush( stdout );
    }
    if (pid != GetCurrentProcessId() || !IsWindowVisible( hwnd ) || wcscmp( cls, L"#32770" )) return TRUE;
    for (i = 0; i < count; i++) if (seen[i] == hwnd) return TRUE;
    if (count == ARRAYSIZE(seen)) return TRUE;
    seen[count++] = hwnd;
    GetWindowTextW( hwnd, title, ARRAYSIZE(title) );
    while ((child = FindWindowExW( hwnd, child, L"Static", NULL ))) if (GetWindowTextW( child, text, ARRAYSIZE(text) ) > 1) break;
    for (i = 0; text[i]; i++) if (text[i] == '\r' || text[i] == '\n') text[i] = ' ';
    printf( "window=%ls|%ls\n", title, text );
    fflush( stdout );
    PostMessageW( hwnd, WM_COMMAND, !wcscmp( click, L"ok" ) && count == 1 ? IDOK : IDCANCEL, 0 );
    return TRUE;
}

static DWORD WINAPI watch( void *arg )
{
    for (;;)
    {
        Sleep( 300 );
        EnumWindows( find_window, 0 );
    }
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    static WCHAR from[32768], to[MAX_PATH + 1];
    SHFILEOPSTRUCTW op = {0};
    WCHAR *p = from;
    int i, ret;

    if (argc < 6) return 2;
    op.wFunc = !wcscmp( argv[1], L"copy" ) ? FO_COPY : !wcscmp( argv[1], L"move" ) ? FO_MOVE : !wcscmp( argv[1], L"delete" ) ? FO_DELETE : FO_RENAME;
    op.fFlags = wcstoul( argv[2], NULL, 16 );
    click = argv[3];
    if (wcscmp( argv[4], L"-" )) lstrcpynW( to, argv[4], MAX_PATH );
    for (i = 5; i < argc; i++)
    {
        lstrcpyW( p, argv[i] );
        p += lstrlenW( p ) + 1;
    }
    op.pFrom = from;
    op.pTo = to[0] ? to : NULL;
    CloseHandle( CreateThread( NULL, 0, watch, NULL, 0, NULL ) );
    ret = SHFileOperationW( &op );
    printf( "ret=%d aborted=%d\n", ret, op.fAnyOperationsAborted );
    return 0;
}
