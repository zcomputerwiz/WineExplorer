/*
 * WineExplorer Desktop Environment - shell policy precedence probe (B89)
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

/* B89 probe: how SHRestricted combines the machine's and the user's Policies\Explorer values.
 * HKLM and HKCU are redirected (RegOverridePredefKey) to volatile keys under HKCU\Software\WexShPolProbe, so no real
 * policy is read or written. One case per process (SHRestricted caches).
 * Usage: shpol_probe CASE   (A..O)  Output: one line (O: two).
 * Windows 11 (2026-12-02), NoRun / NoDrives / NoDesktop:
 *   A 1/0/0  B 1/0/0  C 0/0/0  D 1/0/0  E 0/1/0  F 1/0/0  G 0/0/0  H 0/0/0
 *   I 0/3/0  J 49/0/0  K 0/0/0  L 1/0/0  M 0/0/0  N 48/0/0  O 1, and still 1 after the value changed (cached)
 * So: the machine's value when it exists, else the user's; any type, read raw into four bytes (shorter: padded with
 * zeros); longer than four bytes counts as absent. */
#include <windows.h>
#include <shlobj.h>
#include <stdio.h>

#define POL L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer"

static HKEY root_key( const WCHAR *name, BOOL with_pol, HKEY *pol )
{
    HKEY k;
    WCHAR path[256];
    swprintf( path, 256, L"Software\\WexShPolProbe\\%ls", name );
    RegCreateKeyExW( HKEY_CURRENT_USER, path, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &k, NULL );
    *pol = NULL;
    if (with_pol) RegCreateKeyExW( k, POL, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, pol, NULL );
    return k;
}

static void set( HKEY k, const WCHAR *name, DWORD v )
{
    if (k) RegSetValueExW( k, name, 0, REG_DWORD, (BYTE *)&v, sizeof(v) );
}

int wmain( int argc, WCHAR **argv )
{
    typedef DWORD (WINAPI *shr_fn)(RESTRICTIONS);
    HMODULE shell32 = LoadLibraryW( L"shell32.dll" );
    shr_fn shr = (shr_fn)GetProcAddress( shell32, "SHRestricted" );
    HKEY lm, cu, lmp, cup;
    WCHAR c = argc > 1 ? argv[1][0] : 'A';
    DWORD run, drives, desk;

    RegDeleteTreeW( HKEY_CURRENT_USER, L"Software\\WexShPolProbe" );
    lm = root_key( L"LM", c != 'A', &lmp );
    cu = root_key( L"CU", TRUE, &cup );
    switch (c)
    {
    case 'A': set( cup, L"NoRun", 1 ); break;                                   /* no machine key */
    case 'B': set( cup, L"NoRun", 1 ); break;                                   /* machine key, no value */
    case 'C': set( lmp, L"NoRun", 0 ); set( cup, L"NoRun", 1 ); break;
    case 'D': set( lmp, L"NoRun", 1 ); set( cup, L"NoRun", 0 ); break;
    case 'E': set( lmp, L"NoDrives", 1 ); set( cup, L"NoDrives", 4 ); break;
    case 'F': set( lmp, L"NoRun", 1 ); break;
    case 'G': break;
    case 'H': set( lmp, L"NoDesktop", 0 ); set( cup, L"NoDesktop", 1 ); break;
    case 'I': { DWORD v = 3; RegSetValueExW( lmp, L"NoDrives", 0, REG_BINARY, (BYTE *)&v, 4 ); break; }
    case 'J': RegSetValueExW( lmp, L"NoRun", 0, REG_SZ, (BYTE *)L"1", 4 ); set( cup, L"NoRun", 1 ); break;
    case 'K': { WORD w = 0; RegSetValueExW( lmp, L"NoRun", 0, REG_BINARY, (BYTE *)&w, 2 ); set( cup, L"NoRun", 1 ); break; }
    case 'L': { DWORD v[2] = { 0, 0 }; RegSetValueExW( lmp, L"NoRun", 0, REG_BINARY, (BYTE *)v, 8 ); set( cup, L"NoRun", 1 ); break; }
    case 'M': { DWORD v[2] = { 1, 0 }; RegSetValueExW( lmp, L"NoRun", 0, REG_BINARY, (BYTE *)v, 8 ); break; }
    case 'O': set( cup, L"NoRun", 1 ); break;
    case 'N': RegSetValueExW( lmp, L"NoRun", 0, REG_SZ, (BYTE *)L"0", 4 ); set( cup, L"NoRun", 1 ); break;
    }
    RegOverridePredefKey( HKEY_LOCAL_MACHINE, lm );
    RegOverridePredefKey( HKEY_CURRENT_USER, cu );
    run = shr( REST_NORUN );
    if (c == 'O')  /* read again after a change in the same process: does SHRestricted cache? */
    {
        DWORD again, zero = 0;
        RegSetValueExW( cup, L"NoRun", 0, REG_DWORD, (BYTE *)&zero, sizeof(zero) );
        again = shr( REST_NORUN );
        printf( "case O: first NoRun=%lu, after the user's value changed to 0: %lu\n", run, again );
    }
    drives = shr( REST_NODRIVES );
    desk = shr( REST_NODESKTOP );
    RegOverridePredefKey( HKEY_LOCAL_MACHINE, NULL );
    RegOverridePredefKey( HKEY_CURRENT_USER, NULL );
    printf( "case %lc: NoRun=%lu NoDrives=%lu NoDesktop=%lu\n", c, run, drives, desk );
    if (lmp) RegCloseKey( lmp );
    RegCloseKey( cup ); RegCloseKey( lm ); RegCloseKey( cu );
    RegDeleteTreeW( HKEY_CURRENT_USER, L"Software\\WexShPolProbe" );
    return 0;
}
