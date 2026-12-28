/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * A program that leaves a mark when it is started: C:\started.txt gets a line with the folder it was started in. Used by
 * wexbuild-root/x11-desktop-click.sh. Build with -municode -mwindows.
 */
#include <windows.h>
#include <stdio.h>

int WINAPI wWinMain( HINSTANCE instance, HINSTANCE prev, WCHAR *cmdline, int show )
{
    WCHAR dir[MAX_PATH];
    FILE *file = _wfopen( L"C:\\started.txt", L"a" );

    if (!file) return 1;
    if (!GetCurrentDirectoryW( MAX_PATH, dir )) dir[0] = 0;
    fwprintf( file, L"%ls\n", dir );
    fclose( file );
    return 0;
}
