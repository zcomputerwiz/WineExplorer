/*
 * eventvwr.exe - opens the Event Viewer console (eventvwr.msc) in mmc.exe, as on Windows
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

#include <stdarg.h>
#include <stdio.h>

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <shellapi.h>

#include "resource.h"

static int fail( HINSTANCE instance, UINT id, const WCHAR *name )
{
    WCHAR title[64], format[256], text[600];

    LoadStringW( instance, IDS_TITLE, title, ARRAY_SIZE(title) );
    LoadStringW( instance, id, format, ARRAY_SIZE(format) );
    _snwprintf( text, ARRAY_SIZE(text), format, name );
    text[ARRAY_SIZE(text) - 1] = 0;
    MessageBoxW( NULL, text, title, MB_OK | MB_ICONERROR );
    return 1;
}

int WINAPI wWinMain( HINSTANCE instance, HINSTANCE previous, WCHAR *cmdline, int show )
{
    WCHAR dir[MAX_PATH], program[MAX_PATH + 16], console[MAX_PATH + 32], **argv;
    UINT n;
    int argc;

    /* on Windows an argument is the name of another computer */
    if ((argv = CommandLineToArgvW( GetCommandLineW(), &argc )))
    {
        if (argc > 1 && argv[1][0] != '/')
        {
            int ret = fail( instance, IDS_REMOTE, argv[1] );
            LocalFree( argv );
            return ret;
        }
        LocalFree( argv );
    }
    /* the files of the system folder, not whatever the current directory has under those names */
    n = GetSystemDirectoryW( dir, ARRAY_SIZE(dir) );
    if (!n || n >= ARRAY_SIZE(dir)) return 1;
    swprintf( program, ARRAY_SIZE(program), L"%ls\\mmc.exe", dir );
    swprintf( console, ARRAY_SIZE(console), L"\"%ls\\eventvwr.msc\"", dir );
    if ((INT_PTR)ShellExecuteW( NULL, L"open", program, console, NULL, show ) <= 32)
        return fail( instance, IDS_CANNOT_OPEN, L"" );
    return 0;
}
