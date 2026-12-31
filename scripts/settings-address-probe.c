/*
 * settings-address-probe.c ADDRESS...: opens each address as a program does ("ms-settings:printers", BGFX-77), says what
 * ShellExecute answered and which window came to the front, and closes that. Needs the desktop (explorer /shell).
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

int wmain( int argc, WCHAR **argv )
{
    int i, n, failed = 0;

    for (i = 1; i < argc; i++)
    {
        SHELLEXECUTEINFOW info = { sizeof(info), SEE_MASK_FLAG_NO_UI, 0, NULL, argv[i], NULL, NULL, SW_SHOWNORMAL };
        HWND hwnd = 0, old = GetForegroundWindow();
        WCHAR title[128] = L"";
        BOOL ret = ShellExecuteExW( &info );
        DWORD err = ret ? 0 : GetLastError();

        for (n = 0; ret && n < 60; n++)
        {
            Sleep( 100 );
            hwnd = GetForegroundWindow();
            if (hwnd && hwnd != old && GetWindowTextW( hwnd, title, ARRAYSIZE(title) )) break;
        }
        printf( "%s %ls: error %lu, window '%ls'\n", title[0] ? "PASS" : "FAIL", argv[i], err, title );
        fflush( stdout );
        if (!title[0]) failed++;
        else { PostMessageW( hwnd, WM_CLOSE, 0, 0 ); Sleep( 700 ); }
    }
    return failed;
}
