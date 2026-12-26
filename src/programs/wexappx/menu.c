/*
 * WineExplorer package registration command (wexappx.exe): the Start menu entries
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

/*
 * "wexappx menu" makes the user's Start menu agree with the packages that are installed, for the user and for every user.
 * It can be run at any time and as often as one likes; an interrupted run is made good by the next.
 *
 * An entry is a shortcut in the user's own Programs folder: explorer.exe shell:AppsFolder\ID. Which ones are ours is in a
 * list, %LOCALAPPDATA%\WineExplorer\AppMenu\list, one line for each application:
 *
 *   STATE <tab> VERSION <tab> LANGUAGE <tab> ID <tab> NAME OF THE SHORTCUT
 *
 *   shown   the shortcut is there
 *   gone    the user has moved, renamed or deleted it; it does not come back until the package is removed
 *   off     taken away because UWP compatibility is off
 *
 * A file is only changed or deleted if it is on the list and still starts that application.
 */

#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include "menu.h"

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif

#define LIST_HEADER   L"WEXMENU 1\n"
#define LIST_MAX      (4 * 1024 * 1024)
#define ENTRIES_MAX   4096
#define NAME_MAX_LEN  100       /* of a shortcut, without the number and .lnk */

enum entry_state { ENTRY_SHOWN, ENTRY_GONE, ENTRY_OFF };
static const WCHAR *const state_names[] = { L"shown", L"gone", L"off" };

struct menu_entry
{
    enum entry_state state;
    WCHAR version[24];
    WCHAR language[LOCALE_NAME_MAX_LENGTH];
    WCHAR id[APP_MODEL_ID_MAX + 1];
    WCHAR link[NAME_MAX_LEN + 16];      /* the file's name in the Programs folder */
    BOOL  keep;                         /* its application is installed */
};

static struct menu_entry *entries;
static unsigned int entry_count;
static WCHAR data_dir[MAX_PATH], programs_dir[MAX_PATH];
static WCHAR *list_text;             /* as it was read */

static BOOL get_folders(void)
{
    if (FAILED(SHGetFolderPathW( NULL, CSIDL_LOCAL_APPDATA, NULL, SHGFP_TYPE_CURRENT, data_dir )) ||
        FAILED(SHGetFolderPathW( NULL, CSIDL_PROGRAMS | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, programs_dir )))
        return FALSE;
    if (wcslen( data_dir ) + 32 > ARRAY_SIZE(data_dir)) return FALSE;
    wcscat( data_dir, L"\\WineExplorer" );
    CreateDirectoryW( data_dir, NULL );
    wcscat( data_dir, L"\\AppMenu" );
    CreateDirectoryW( data_dir, NULL );
    return GetFileAttributesW( data_dir ) != INVALID_FILE_ATTRIBUTES;
}

/* ---- the list ---- */

static BOOL parse_entry( WCHAR *line, struct menu_entry *entry )
{
    WCHAR *fields[5];
    unsigned int i;

    memset( entry, 0, sizeof(*entry) );
    for (i = 0; i < ARRAY_SIZE(fields); i++)
    {
        if (!line) return FALSE;
        fields[i] = line;
        if ((line = wcschr( line, '\t' ))) *line++ = 0;
    }
    if (line) return FALSE;
    for (i = 0; i < ARRAY_SIZE(state_names); i++) if (!wcscmp( fields[0], state_names[i] )) break;
    if (i == ARRAY_SIZE(state_names)) return FALSE;
    entry->state = i;
    if (wcslen( fields[1] ) >= ARRAY_SIZE(entry->version) || wcslen( fields[2] ) >= ARRAY_SIZE(entry->language) ||
        wcslen( fields[3] ) >= ARRAY_SIZE(entry->id) || wcslen( fields[4] ) >= ARRAY_SIZE(entry->link))
        return FALSE;
    /* a name, never a path */
    if (!fields[4][0] || wcspbrk( fields[4], L"\\/:" )) return FALSE;
    wcscpy( entry->version, fields[1] );
    wcscpy( entry->language, fields[2] );
    wcscpy( entry->id, fields[3] );
    wcscpy( entry->link, fields[4] );
    return TRUE;
}

/* A list that cannot be read is as good as none: the shortcuts it named are found again by what they start. */
static BOOL load_list(void)
{
    WCHAR path[MAX_PATH], *text, *line, *next;
    DWORD size, read = 0;
    HANDLE file;

    if (!(entries = calloc( ENTRIES_MAX, sizeof(*entries) ))) return FALSE;
    swprintf( path, ARRAY_SIZE(path), L"%s\\list", data_dir );
    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    size = GetFileSize( file, NULL );
    if (size > LIST_MAX || size % sizeof(WCHAR) || !(text = calloc( 1, size + sizeof(WCHAR) )))
    {
        CloseHandle( file );
        return size > LIST_MAX || size % sizeof(WCHAR);
    }
    if (!ReadFile( file, text, size, &read, NULL )) read = 0;
    CloseHandle( file );
    text[read / sizeof(WCHAR)] = 0;
    list_text = wcsdup( text );
    if (!wcsncmp( text, LIST_HEADER, wcslen( LIST_HEADER ) ))
    {
        for (line = text + wcslen( LIST_HEADER ); *line && entry_count < ENTRIES_MAX; line = next)
        {
            if ((next = wcschr( line, '\n' ))) *next++ = 0;
            else break;     /* cut off */
            if (parse_entry( line, &entries[entry_count] )) entry_count++;
        }
    }
    free( text );
    return TRUE;
}

static BOOL save_list(void)
{
    WCHAR path[MAX_PATH], temp[MAX_PATH], *text, *end;
    size_t length = wcslen( LIST_HEADER ) + 1;
    DWORD written, size;
    unsigned int i;
    HANDLE file;
    BOOL ret;

    for (i = 0; i < entry_count; i++)
        length += wcslen( state_names[entries[i].state] ) + wcslen( entries[i].version ) + wcslen( entries[i].language ) +
                  wcslen( entries[i].id ) + wcslen( entries[i].link ) + 5;
    if (!(text = malloc( length * sizeof(WCHAR) ))) return FALSE;
    end = text + swprintf( text, length, L"%s", LIST_HEADER );
    for (i = 0; i < entry_count; i++)
    {
        const struct menu_entry *entry = &entries[i];

        if (entry->id[0]) end += swprintf( end, text + length - end, L"%s\t%s\t%s\t%s\t%s\n", state_names[entry->state],
                                           entry->version, entry->language, entry->id, entry->link );
    }
    if (list_text && !wcscmp( list_text, text ))
    {
        free( text );
        return TRUE;
    }

    swprintf( path, ARRAY_SIZE(path), L"%s\\list", data_dir );
    swprintf( temp, ARRAY_SIZE(temp), L"%s\\list.new", data_dir );
    file = CreateFileW( temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE)
    {
        free( text );
        return FALSE;
    }
    size = (end - text) * sizeof(WCHAR);
    ret = WriteFile( file, text, size, &written, NULL ) && written == size && FlushFileBuffers( file );
    CloseHandle( file );
    free( text );
    if (ret) ret = MoveFileExW( temp, path, MOVEFILE_REPLACE_EXISTING );
    if (!ret) DeleteFileW( temp );
    return ret;
}

/* ---- shortcuts ---- */

static void link_path( const WCHAR *link, WCHAR path[MAX_PATH] )
{
    if (swprintf( path, MAX_PATH, L"%s\\%s", programs_dir, link ) < 0) path[0] = 0;
}

/* does this shortcut start this application? */
static BOOL link_starts( const WCHAR *path, const WCHAR *id )
{
    WCHAR arguments[INFOTIPSIZE], expect[INFOTIPSIZE];
    IPersistFile *file;
    IShellLinkW *link;
    BOOL ret = FALSE;

    if (!path[0] || GetFileAttributesW( path ) == INVALID_FILE_ATTRIBUTES) return FALSE;
    if (FAILED(CoCreateInstance( &CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link ))) return FALSE;
    if (SUCCEEDED(IShellLinkW_QueryInterface( link, &IID_IPersistFile, (void **)&file )))
    {
        swprintf( expect, ARRAY_SIZE(expect), L"shell:AppsFolder\\%s", id );
        arguments[0] = 0;
        ret = SUCCEEDED(IPersistFile_Load( file, path, STGM_READ )) &&
              SUCCEEDED(IShellLinkW_GetArguments( link, arguments, ARRAY_SIZE(arguments) )) &&
              !wcsicmp( arguments, expect );
        IPersistFile_Release( file );
    }
    IShellLinkW_Release( link );
    return ret;
}

/* what else is in a shortcut that is there already (a key combination, say) stays */
static BOOL write_link( const struct menu_app *app, const WCHAR *path, const WCHAR *icon )
{
    WCHAR explorer[MAX_PATH], arguments[INFOTIPSIZE], executable[MAX_PATH];
    IPersistFile *file;
    IShellLinkW *link;
    HRESULT hr;

    if (!GetWindowsDirectoryW( explorer, MAX_PATH - 16 )) return FALSE;
    wcscat( explorer, L"\\explorer.exe" );
    swprintf( arguments, ARRAY_SIZE(arguments), L"shell:AppsFolder\\%s", app->id );
    /* without a usable logo the icon of the program */
    if (!icon[0] && swprintf( executable, ARRAY_SIZE(executable), L"%s\\%s", app->root, app->executable ) > 0) icon = executable;

    if (FAILED(CoCreateInstance( &CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link ))) return FALSE;
    if (SUCCEEDED(hr = IShellLinkW_QueryInterface( link, &IID_IPersistFile, (void **)&file )))
    {
        if (GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES) IPersistFile_Load( file, path, STGM_READ );
        if (SUCCEEDED(hr = IShellLinkW_SetPath( link, explorer )) &&
            SUCCEEDED(hr = IShellLinkW_SetArguments( link, arguments )) &&
            SUCCEEDED(hr = IShellLinkW_SetIconLocation( link, icon, 0 )))
            hr = IPersistFile_Save( file, path, TRUE );
        IPersistFile_Release( file );
    }
    IShellLinkW_Release( link );
    return SUCCEEDED(hr);
}

/* ---- names ---- */

/* The name of the application in the user's language. The reader is windows.applicationmodel's, which the shell asks as well. */
static void get_display_name( const struct menu_app *app, WCHAR *name, UINT32 max )
{
    static HRESULT (WINAPI *names)( const WCHAR *, const WCHAR *, WCHAR *, UINT32 );
    HMODULE module;

    name[0] = 0;
    if (!names && (module = LoadLibraryExW( L"windows.applicationmodel.dll", 0, LOAD_LIBRARY_SEARCH_SYSTEM32 )))
        names = (void *)GetProcAddress( module, "WexApplicationName" );
    if (!names || FAILED(names( app->full_name, app->app_id, name, max ))) name[0] = 0;
}

static BOOL is_device_name( const WCHAR *name )
{
    static const WCHAR *const devices[] = { L"CON", L"PRN", L"AUX", L"NUL", L"COM", L"LPT", L"CONIN$", L"CONOUT$" };
    size_t len = wcscspn( name, L". " );
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(devices); i++)
    {
        size_t length = wcslen( devices[i] );

        if (wcsnicmp( name, devices[i], length )) continue;
        if (len == length) return TRUE;
        if ((i == 4 || i == 5) && len == length + 1 && name[length] >= '0' && name[length] <= '9') return TRUE;
    }
    return FALSE;
}

/* A name a package chose, as the name of a file: no character that a file cannot have, none that is not seen or that
 * turns the direction of the text (a name must not look like another), no spaces or dots at the ends. */
static void clean_name( WCHAR *name, const struct menu_app *app )
{
    WCHAR *in = name, *out = name;

    for (; *in && out - name < NAME_MAX_LEN; in++)
    {
        WCHAR ch = *in;

        if (ch < 0x20 || (ch >= 0x7f && ch < 0xa0) || wcschr( L"\\/:*?\"<>|", ch )) ch = ' ';
        if (ch == 0x00ad || (ch >= 0x200b && ch <= 0x200f) || (ch >= 0x2028 && ch <= 0x202e) ||
            (ch >= 0x2060 && ch <= 0x206f) || ch == 0xfeff) continue;
        if (ch == ' ' && (out == name || out[-1] == ' ')) continue;
        *out++ = ch;
    }
    if (out > name && IS_HIGH_SURROGATE( out[-1] )) out--;
    while (out > name && (out[-1] == ' ' || out[-1] == '.')) out--;
    *out = 0;
    if (!name[0] || is_device_name( name ))
    {
        /* the package's own name, without its publisher; plain letters, digits, dots and dashes */
        lstrcpynW( name, app->full_name, NAME_MAX_LEN );
        if ((out = wcschr( name, '_' ))) *out = 0;
    }
}

static BOOL link_is_listed( const WCHAR *link, const struct menu_entry *except )
{
    unsigned int i;

    for (i = 0; i < entry_count; i++)
        if (&entries[i] != except && entries[i].id[0] && entries[i].state != ENTRY_GONE && !wcsicmp( entries[i].link, link ))
            return TRUE;
    return FALSE;
}

/* "Name.lnk", or with a number if there is another file or entry of that name. A shortcut that starts this application
 * already (a run was interrupted, the list lost) is taken as it is. */
static BOOL choose_link( const WCHAR *name, const struct menu_entry *entry, WCHAR link[NAME_MAX_LEN + 16] )
{
    WCHAR path[MAX_PATH];
    unsigned int i;

    for (i = 1; i < 100; i++)
    {
        if (i == 1) swprintf( link, NAME_MAX_LEN + 16, L"%s.lnk", name );
        else swprintf( link, NAME_MAX_LEN + 16, L"%s (%u).lnk", name, i );
        if (link_is_listed( link, entry )) continue;
        link_path( link, path );
        if (!path[0]) return FALSE;
        if (GetFileAttributesW( path ) == INVALID_FILE_ATTRIBUTES || link_starts( path, entry->id )) return TRUE;
    }
    return FALSE;
}

/* ---- agreement ---- */

/* The version is in the name, so that no one shows a picture it has kept of an older one. */
static BOOL icon_path( const struct menu_entry *entry, WCHAR path[MAX_PATH] )
{
    if (swprintf( path, MAX_PATH, L"%s\\%s_%s.ico", data_dir, entry->id, entry->version ) > 0) return TRUE;
    path[0] = 0;
    return FALSE;
}

static void remove_icon( const struct menu_entry *entry )
{
    WCHAR path[MAX_PATH];

    if (icon_path( entry, path )) DeleteFileW( path );
}

static void remove_link( const struct menu_entry *entry )
{
    WCHAR path[MAX_PATH];

    link_path( entry->link, path );
    if (!link_starts( path, entry->id )) return;
    if (DeleteFileW( path )) SHChangeNotify( SHCNE_DELETE, SHCNF_PATHW, path, NULL );
}

static struct menu_entry *find_entry_of( const WCHAR *id )
{
    unsigned int i;

    for (i = 0; i < entry_count; i++) if (!wcsicmp( entries[i].id, id )) return &entries[i];
    return NULL;
}

static BOOL show_app( const struct menu_app *app, const WCHAR *language )
{
    WCHAR name[512], link[NAME_MAX_LEN + 16], path[MAX_PATH], old[MAX_PATH], icon[MAX_PATH];
    struct menu_entry *entry = find_entry_of( app->id ), previous;
    BOOL present, current;

    if (!entry)
    {
        if (entry_count == ENTRIES_MAX) return FALSE;
        entry = &entries[entry_count];
        memset( entry, 0, sizeof(*entry) );
        wcscpy( entry->id, app->id );
        entry->state = ENTRY_OFF;       /* not there yet */
    }
    entry->keep = TRUE;
    if (entry->state == ENTRY_GONE) return TRUE;

    link_path( entry->link, old );
    present = entry->state == ENTRY_SHOWN && link_starts( old, app->id );
    if (entry->state == ENTRY_SHOWN && !present)
    {
        entry->state = ENTRY_GONE;
        remove_icon( entry );
        return TRUE;
    }
    current = !wcscmp( entry->version, app->version );
    if (present && current && !wcscmp( entry->language, language )) return TRUE;

    get_display_name( app, name, ARRAY_SIZE(name) );
    clean_name( name, app );
    if (!choose_link( name, entry, link )) return FALSE;
    link_path( link, path );
    previous = *entry;
    wcscpy( entry->version, app->version );
    if (icon_path( entry, icon ) && GetFileAttributesW( icon ) == INVALID_FILE_ATTRIBUTES && !write_logo_icon( app, icon ))
        icon[0] = 0;
    if (present && wcscmp( entry->link, link ))
    {
        if (!MoveFileExW( old, path, wcsicmp( old, path ) ? 0 : MOVEFILE_REPLACE_EXISTING ))
        {
            *entry = previous;      /* once more at the next run */
            return FALSE;
        }
        SHChangeNotify( SHCNE_RENAMEITEM, SHCNF_PATHW, old, path );
        wcscpy( entry->link, link );
        wcscpy( previous.link, link );
    }
    if (!write_link( app, path, icon ))
    {
        *entry = previous;
        return FALSE;
    }
    if (!current && previous.version[0]) remove_icon( &previous );
    SHChangeNotify( present ? SHCNE_UPDATEITEM : SHCNE_CREATE, SHCNF_PATHW, path, NULL );
    wcscpy( entry->link, link );
    lstrcpynW( entry->language, language, ARRAY_SIZE(entry->language) );
    entry->state = ENTRY_SHOWN;
    if (entry == &entries[entry_count]) entry_count++;
    return TRUE;
}

int update_menu( const struct menu_app *apps, unsigned int count, BOOL enabled )
{
    WCHAR language[LOCALE_NAME_MAX_LENGTH], path[MAX_PATH];
    unsigned int i, j;
    HANDLE mutex;
    DWORD wait;
    int ret = 0;

    if (!GetUserDefaultLocaleName( language, ARRAY_SIZE(language) )) wcscpy( language, L"en-US" );
    if (!get_folders()) return 1;
    /* two runs of a user at a time (an installation, and the shell that saw it) come one after the other */
    mutex = CreateMutexW( NULL, FALSE, L"Local\\WineExplorerAppMenu" );
    wait = mutex ? WaitForSingleObject( mutex, 30000 ) : WAIT_FAILED;
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
    {
        if (mutex) CloseHandle( mutex );
        return 1;
    }
    if (!load_list())
    {
        ret = 1;
        goto done;
    }

    if (!enabled)
    {
        for (i = 0; i < entry_count; i++)
        {
            if (entries[i].state != ENTRY_SHOWN) continue;
            link_path( entries[i].link, path );
            if (link_starts( path, entries[i].id ))
            {
                remove_link( &entries[i] );
                entries[i].state = ENTRY_OFF;
            }
            else entries[i].state = ENTRY_GONE;
        }
    }
    else
    {
        for (i = 0; i < count; i++)
        {
            size_t len;

            if (apps[i].hidden) continue;
            if (!apps[i].unreadable)
            {
                if (!show_app( &apps[i], language )) ret = 1;
                continue;
            }
            /* what cannot be read now is not removed: the entries of that family stay as they are */
            for (j = 0, len = wcslen( apps[i].id ); j < entry_count; j++)
                if (!wcsnicmp( entries[j].id, apps[i].id, len )) entries[j].keep = TRUE;
        }
        for (i = 0; i < entry_count; i++)
        {
            if (entries[i].keep) continue;
            if (entries[i].state == ENTRY_SHOWN) remove_link( &entries[i] );
            remove_icon( &entries[i] );
            entries[i].id[0] = 0;       /* save_list leaves it out */
        }
    }
    if ((entry_count || list_text) && !save_list()) ret = 1;

done:
    free( entries );
    free( list_text );
    entries = NULL;
    list_text = NULL;
    entry_count = 0;
    ReleaseMutex( mutex );
    CloseHandle( mutex );
    return ret;
}
