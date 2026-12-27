/*
 * WineExplorer Desktop Environment - appmenu.c
 *
 * Copyright 2026 WineExplorer contributors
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/* The Start menu entries of packaged applications. "wexappx menu" makes them agree with the packages that are installed; an
 * installation for this user runs it by itself. The shell runs it for what others did: a package for every user, one that came or
 * went while nobody was logged on, another language, UWP compatibility switched on or off. Everything is on a thread of its own,
 * which begins when the desktop stands; a run that hangs is ended and holds up nothing. */

#include <windows.h>
#include <shlobj.h>
#include <stdio.h>
#include <wchar.h>

#include "wine/debug.h"
#include "wine/wex_appx_record.h"
#include "appmenu.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexshell);

#define START_MS    4000        /* the desktop and the taskbar come first */
#define SETTLE_MS   1000        /* an installation writes more than one file */
#define RUN_MS      120000
#define SHELL_KEY   L"Software\\WineExplorer\\Shell"

static BOOL compatibility_enabled(void)
{
    DWORD value = 0, size = sizeof(value);

    return !RegGetValueW( HKEY_CURRENT_USER, SHELL_KEY, L"UwpCompatibility", RRF_RT_REG_DWORD, NULL, &value, &size ) && value == 1;
}

/* are there entries that may have to go? */
static BOOL have_list(void)
{
    WCHAR path[MAX_PATH];

    if (FAILED(SHGetFolderPathW( NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, path )) || wcslen( path ) + 32 > MAX_PATH)
        return FALSE;
    wcscat( path, L"\\WineExplorer\\AppMenu\\list" );
    return GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES;
}

static void run_menu(void)
{
    STARTUPINFOW startup = { sizeof(startup) };
    PROCESS_INFORMATION process;
    WCHAR path[MAX_PATH], command[MAX_PATH + 16];
    DWORD code = 0;

    if (!GetSystemDirectoryW( path, MAX_PATH - 16 )) return;
    wcscat( path, L"\\wexappx.exe" );
    swprintf( command, ARRAY_SIZE(command), L"\"%s\" menu", path );
    if (!CreateProcessW( path, command, NULL, NULL, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, NULL, NULL,
                         &startup, &process ))
    {
        WARN( "cannot start %s, error %lu\n", debugstr_w( command ), GetLastError() );
        return;
    }
    if (WaitForSingleObject( process.hProcess, RUN_MS ) != WAIT_OBJECT_0)
    {
        WARN( "%s hangs: ended\n", debugstr_w( command ) );
        TerminateProcess( process.hProcess, 1 );
    }
    else if (GetExitCodeProcess( process.hProcess, &code ) && code) WARN( "%s failed, %lu\n", debugstr_w( command ), code );
    CloseHandle( process.hThread );
    CloseHandle( process.hProcess );
}

static HANDLE watch_catalog( BOOL machine )
{
    const WCHAR *config;
    WCHAR path[MAX_PATH];

    if (machine) wcscpy( path, WEX_RECORD_MACHINE_CATALOG );
    else
    {
        /* the user's is in the prefix, as wexappx has it */
        config = _wgetenv( L"WINECONFIGDIR" );
        if (!config || wcsncmp( config, L"\\??\\", 4 ) || wcslen( config ) + 16 > ARRAY_SIZE(path)) return INVALID_HANDLE_VALUE;
        swprintf( path, ARRAY_SIZE(path), L"\\\\?\\%s\\appx-catalog", config + 4 );
    }
    return FindFirstChangeNotificationW( path, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME );
}

static DWORD WINAPI app_menu_thread( void *arg )
{
    HANDLE catalogs[2] = { INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE }, event;
    BOOL enabled, was_enabled, notify;
    HKEY key = NULL;
    int i;

    SetThreadDescription( GetCurrentThread(), L"wexshell_app_menu" );
    if (!(event = CreateEventW( NULL, FALSE, FALSE, NULL ))) return 0;
    RegCreateKeyExW( HKEY_CURRENT_USER, SHELL_KEY, 0, NULL, 0, KEY_NOTIFY, NULL, &key, NULL );
    Sleep( START_MS );

    /* watched from before the first run, so that nothing is missed after it */
    notify = key && !RegNotifyChangeKeyValue( key, FALSE, REG_NOTIFY_CHANGE_LAST_SET, event, TRUE );
    for (i = 0; i < 2; i++) catalogs[i] = watch_catalog( i );
    was_enabled = compatibility_enabled();
    if (was_enabled || have_list()) run_menu();

    for (;;)
    {
        HANDLE handles[3];
        BOOL changed = FALSE;
        DWORD count = 0, ret;

        /* The user's catalog is made by the first installation, which sees to the menu by itself. */
        for (i = 0; i < 2; i++)
        {
            if (catalogs[i] == INVALID_HANDLE_VALUE) catalogs[i] = watch_catalog( i );
            if (catalogs[i] != INVALID_HANDLE_VALUE) handles[count++] = catalogs[i];
        }
        if (notify) handles[count++] = event;
        if (!count) break;

        ret = WaitForMultipleObjects( count, handles, FALSE, INFINITE );
        if (ret >= WAIT_OBJECT_0 + count) break;
        if (handles[ret - WAIT_OBJECT_0] == event)
            /* asked for again before the value is read */
            notify = !RegNotifyChangeKeyValue( key, FALSE, REG_NOTIFY_CHANGE_LAST_SET, event, TRUE );
        else
        {
            Sleep( SETTLE_MS );
            for (i = 0; i < 2; i++)
            {
                if (catalogs[i] != handles[ret - WAIT_OBJECT_0]) continue;
                if (FindNextChangeNotification( catalogs[i] )) continue;
                FindCloseChangeNotification( catalogs[i] );
                catalogs[i] = INVALID_HANDLE_VALUE;
            }
            changed = TRUE;
        }
        enabled = compatibility_enabled();
        if ((changed && enabled) || enabled != was_enabled) run_menu();
        was_enabled = enabled;
    }

    for (i = 0; i < 2; i++) if (catalogs[i] != INVALID_HANDLE_VALUE) FindCloseChangeNotification( catalogs[i] );
    if (key) RegCloseKey( key );
    CloseHandle( event );
    return 0;
}

void app_menu_start(void)
{
    HANDLE thread = CreateThread( NULL, 0, app_menu_thread, NULL, 0, NULL );

    if (thread) CloseHandle( thread );
}
