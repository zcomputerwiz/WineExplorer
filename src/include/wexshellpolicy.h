/*
 * The restrictions of Group Policy that the shell programs read: the values under
 * Software\Microsoft\Windows\CurrentVersion\Policies\Explorer, in the user's hive and in the machine's
 * (docs/GROUP_POLICY.md, "Shell restrictions")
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
 * Read at the moment of use, not cached: a policy refresh changes what applies while the shell runs. Header only.
 */

#ifndef __WEXSHELLPOLICY_H
#define __WEXSHELLPOLICY_H

#include <windows.h>

#define WEX_EXPLORER_POLICY_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer"

/* The value NAME of Policies\Explorer as shell32's SHRestricted reads it (measured on Windows 11, B89): the
 * machine's when it exists (0 included), else the user's, else 0. Any type, read raw into four bytes (a shorter
 * value is padded with zeros, a REG_SZ "1" is 0x31); a longer value counts as absent. */
static inline DWORD wex_shell_policy_dword( const WCHAR *name )
{
    const HKEY roots[2] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };
    unsigned int i;

    for (i = 0; i < 2; i++)
    {
        DWORD value = 0, size = sizeof(value);
        LSTATUS ret;
        HKEY key;

        if (RegOpenKeyExW( roots[i], WEX_EXPLORER_POLICY_KEY, 0, KEY_QUERY_VALUE, &key )) continue;
        ret = RegQueryValueExW( key, name, NULL, NULL, (BYTE *)&value, &size );
        RegCloseKey( key );
        if (!ret) return value;
    }
    return 0;
}

/* TRUE when the value NAME of Policies\Explorer resolves to a non-zero DWORD */
static inline BOOL wex_shell_restricted( const WCHAR *name )
{
    return wex_shell_policy_dword( name ) != 0;
}

#endif
