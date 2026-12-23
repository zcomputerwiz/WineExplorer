/*
 * shell-setting: changes a folder option as a program does, with SHGetSetSettings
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

/* shell-setting.exe NAME 0|1 ...: extensions (shown), hidden (files shown), single (click opens), confirm (a deletion).
 * For the lab scripts x11-two-monitors.sh and x11-desktop-click.sh. */

#include <windows.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef SSF_NOCONFIRMRECYCLE
#define SSF_NOCONFIRMRECYCLE 0x8000
#endif

int wmain( int argc, WCHAR **argv )
{
    void (WINAPI *set)( SHELLSTATEW *, DWORD, BOOL ) = (void *)GetProcAddress( LoadLibraryW( L"shell32.dll" ), "SHGetSetSettings" );
    SHELLSTATEW state = { 0 };
    DWORD mask = 0;
    int i;

    if (!set) set = (void *)GetProcAddress( GetModuleHandleW( L"shell32.dll" ), (const char *)68 );
    if (!set || argc < 3 || !(argc & 1)) return 2;
    for (i = 1; i + 1 < argc; i += 2)
    {
        BOOL on = _wtoi( argv[i + 1] );

        if (!wcscmp( argv[i], L"extensions" )) { mask |= SSF_SHOWEXTENSIONS; state.fShowExtensions = on; }
        else if (!wcscmp( argv[i], L"hidden" )) { mask |= SSF_SHOWALLOBJECTS; state.fShowAllObjects = on; }
        else if (!wcscmp( argv[i], L"single" )) { mask |= SSF_DOUBLECLICKINWEBVIEW; state.fDoubleClickInWebView = !on; }
        else if (!wcscmp( argv[i], L"confirm" )) { mask |= SSF_NOCONFIRMRECYCLE; state.fNoConfirmRecycle = !on; }
        else return 2;
    }
    set( &state, mask, TRUE );
    return 0;
}
