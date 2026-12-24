/*
 * Does a program with unsaved work outlive an update? (installer/tests/update-in-use.sh)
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 *
 * update-witness LOG      LOG is a Unix path
 *
 * Starts Notepad, puts text in it that is not saved, and writes a line to LOG every 3 seconds, until Notepad has gone:
 *   HH:MM:SS notepad=PID text=1|0 modified=1|0
 * and "HH:MM:SS notepad=PID ended" at that. When the whole session ends, the lines just stop.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

static const WCHAR text[] = L"This text has not been saved. The update must not lose it.";
static HWND main_window, edit;
static DWORD notepad;

static BOOL CALLBACK find_main( HWND hwnd, LPARAM lparam )
{
    DWORD pid;

    GetWindowThreadProcessId( hwnd, &pid );
    if (pid != notepad || GetWindow( hwnd, GW_OWNER )) return TRUE;
    main_window = hwnd;
    return FALSE;
}

static BOOL CALLBACK find_edit( HWND hwnd, LPARAM lparam )
{
    WCHAR name[64];

    if (!GetClassNameW( hwnd, name, ARRAYSIZE(name) )) return TRUE;
    if (wcsicmp( name, L"Edit" ) && wcsnicmp( name, L"RichEdit", 8 )) return TRUE;
    edit = hwnd;
    return FALSE;
}

static void line( const char *path, const char *what )
{
    char buffer[200];
    SYSTEMTIME now;
    HANDLE file;
    DWORD n;

    GetSystemTime( &now );
    n = snprintf( buffer, sizeof(buffer), "%02u:%02u:%02u notepad=%lu %s\n", now.wHour, now.wMinute, now.wSecond, notepad, what );
    file = CreateFileA( path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return;
    WriteFile( file, buffer, n, &n, NULL );
    CloseHandle( file );
}

int main( int argc, char **argv )
{
    WCHAR command[] = L"notepad.exe", now[200];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char path[MAX_PATH], what[60], *p;
    DWORD_PTR length, modified;
    int i;

    if (argc != 2) return 2;
    snprintf( path, sizeof(path), "Z:%s", argv[1] );
    for (p = path; *p; p++) if (*p == '/') *p = '\\';
    if (!CreateProcessW( NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        line( path, "not started" );
        return 1;
    }
    notepad = pi.dwProcessId;
    for (i = 0; i < 60 && !edit; i++)
    {
        Sleep( 500 );
        EnumWindows( find_main, 0 );
        if (main_window) EnumChildWindows( main_window, find_edit, 0 );
    }
    if (!edit)
    {
        line( path, main_window ? "no text field" : "no window" );
        return 1;
    }
    SendMessageW( edit, WM_SETTEXT, 0, (LPARAM)text );
    SendMessageW( edit, EM_SETMODIFY, TRUE, 0 );
    while (WaitForSingleObject( pi.hProcess, 3000 ) == WAIT_TIMEOUT)
    {
        now[0] = 0;
        length = modified = 0;
        if (!SendMessageTimeoutW( edit, WM_GETTEXT, ARRAYSIZE(now), (LPARAM)now, SMTO_ABORTIFHUNG, 5000, &length ) ||
            !SendMessageTimeoutW( edit, EM_GETMODIFY, 0, 0, SMTO_ABORTIFHUNG, 5000, &modified ))
        {
            line( path, "does not answer" );
            continue;
        }
        snprintf( what, sizeof(what), "text=%d modified=%d", !wcscmp( now, text ), !!modified );
        line( path, what );
    }
    line( path, "ended" );
    return 0;
}
