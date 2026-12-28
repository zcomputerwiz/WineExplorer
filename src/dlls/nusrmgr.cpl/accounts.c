/*
 * User Accounts: the accounts of this computer and the changes to them
 *
 * The list is the logon screen's (WexUsersList), without the accounts it hides, so that both show the same people. Changes go
 * the way of Computer Management: netapi32, whose accounts service in session 0 decides who may do what and keeps the last
 * administrator (docs/LOCAL_USERS_DESIGN.md); deleting an account's files uses netapi32's private WexNetUserDel. netapi32 has
 * no call for a picture: that goes to AccountsService through wexhost, and polkit asks for an administrator for another user's.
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <lm.h>

#include "wexhost.h"
#include "wexlogon.h"
#include "wexres.h"
#include "wexsafemode.h"
#include "wexusername.h"
#include "nusrmgr.h"
#include "resource.h"

/* not in Wine's lmaccess.h (netapi32 exports it since the accounts service) */
NET_API_STATUS WINAPI NetUserSetInfo( LPCWSTR servername, LPCWSTR username, DWORD level, LPBYTE buf, LPDWORD parm_err );

static int __cdecl compare_accounts( const void *a, const void *b )
{
    const struct account *x = a, *y = b;
    int order = CompareStringW( LOCALE_USER_DEFAULT, NORM_IGNORECASE, x->display, -1, y->display, -1 ) - CSTR_EQUAL;

    return order ? order : lstrcmpiW( x->name, y->name );
}

static void fill_account( struct account *account, const WEX_ACCOUNT *info, BOOL own )
{
    lstrcpynA( account->id, info->name, sizeof(account->id) );
    MultiByteToWideChar( CP_UTF8, 0, info->name, -1, account->name, ARRAY_SIZE(account->name) );
    if (!info->real_name[0] ||
        !MultiByteToWideChar( CP_UTF8, 0, info->real_name, -1, account->display, ARRAY_SIZE(account->display) ))
        lstrcpyW( account->display, account->name );
    account->admin = info->admin;
    account->blank = info->blank;
    account->logged_on = info->logged_on;
    account->own = own;
    account->picture = wexres_unix_account_picture( info->icon_file, PICTURE_SIZE );
    if (!account->picture) account->picture = picture_default( 0, PICTURE_SIZE );
}

DWORD accounts_load( struct account **accounts, unsigned int *count )
{
    WEX_ACCOUNT own, info;
    struct account *list;
    char *buffer = NULL, *line, *next;
    DWORD err, needed = 0, size = 4096;
    unsigned int n = 0, lines = 1;
    BOOL safe = wex_safe_mode();

    *accounts = NULL;
    *count = 0;
    if ((err = WexAccountGet( NULL, &own ))) return err;
    for (;;)
    {
        free( buffer );
        if (!(buffer = malloc( size ))) return ERROR_NOT_ENOUGH_MEMORY;
        err = WexUsersList( buffer, size, &needed );
        if (err != ERROR_MORE_DATA || needed <= size) break;
        size = needed;
    }
    if (err) { free( buffer ); return err; }

    for (line = buffer; *line; line++) if (*line == '\n') lines++;
    if (!(list = calloc( lines + 1, sizeof(*list) ))) { free( buffer ); return ERROR_NOT_ENOUGH_MEMORY; }
    fill_account( &list[n++], &own, TRUE );
    for (line = buffer; *line; line = next)
    {
        /* the logon name is the first field; the rest comes with what the list does not have */
        next = strchr( line, '\n' );
        if (next) *next++ = 0;
        else next = line + strlen( line );
        line[strcspn( line, "\t" )] = 0;
        if (!*line || !strcmp( line, own.name ) || wex_account_hidden( line, safe )) continue;
        if (!WexAccountGet( line, &info )) fill_account( &list[n++], &info, FALSE );
    }
    free( buffer );
    qsort( list, n, sizeof(*list), compare_accounts );
    *accounts = list;
    *count = n;
    return ERROR_SUCCESS;
}

void accounts_free( struct account *accounts, unsigned int count )
{
    unsigned int i;

    for (i = 0; i < count; i++) DeleteObject( accounts[i].picture );
    free( accounts );
}

/* TRUE when this process may change accounts: the group Administrators is enabled in its token, which it is not in a program
 * that an administrator started without elevation */
BOOL accounts_have_rights( void )
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    BOOL member = FALSE;
    PSID admins;

    if (!AllocateAndInitializeSid( &nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins ))
        return FALSE;
    if (!CheckTokenMembership( NULL, admins, &member )) member = FALSE;
    FreeSid( admins );
    return member;
}

/* what the accounts helper takes as a logon name: small letters, digits, - and _, and a letter or _ first */
BOOL account_name_valid( const WCHAR *name )
{
    unsigned int len = lstrlenW( name );

    return len && len <= LOGON_NAME_MAX && ((*name >= 'a' && *name <= 'z') || *name == '_') &&
           wcsspn( name, L"abcdefghijklmnopqrstuvwxyz0123456789-_" ) == len;
}

struct account_list { const struct account *accounts; unsigned int count; };

static bool name_taken( const char *name, void *context )
{
    const struct account_list *list = context;
    WCHAR wide[LOGON_NAME_MAX + 1];
    unsigned int i;

    MultiByteToWideChar( CP_UTF8, 0, name, -1, wide, ARRAY_SIZE(wide) );
    for (i = 0; i < list->count; i++) if (!lstrcmpW( list->accounts[i].name, wide )) return TRUE;
    return wex_system_name_taken( name );
}

/* a logon name made from the full name, as the first run makes it, which none of the accounts has; the helper takes none that
 * begins with a digit, so digits before a letter are left out */
void account_suggest_name( const WCHAR *full, const struct account *accounts, unsigned int count, WCHAR *name )
{
    struct account_list list = { accounts, count };
    char typed[1024], out[WEX_ACCOUNT_CHARS + 1];

    if (!WideCharToMultiByte( CP_UTF8, WC_ERR_INVALID_CHARS, full, -1, typed, sizeof(typed), NULL, NULL )) typed[0] = 0;
    wex_make_account_name( typed, name_taken, &list, out );
    if (out[0] >= '0' && out[0] <= '9')
        wex_make_account_name( typed + strcspn( typed, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ" ), name_taken, &list, out );
    MultiByteToWideChar( CP_UTF8, 0, out, -1, name, LOGON_NAME_MAX + 1 );
}

DWORD account_set_admin( const WCHAR *name, BOOL admin )
{
    WCHAR member[MAX_COMPUTERNAME_LENGTH + 1 + 64 + 1];
    LOCALGROUP_MEMBERS_INFO_3 info = { member };
    DWORD len = MAX_COMPUTERNAME_LENGTH + 1;

    if (!GetComputerNameW( member, &len )) return GetLastError();
    swprintf( member + len, ARRAY_SIZE(member) - len, L"\\%s", name );
    return admin ? NetLocalGroupAddMembers( NULL, L"Administrators", 3, (BYTE *)&info, 1 )
                 : NetLocalGroupDelMembers( NULL, L"Administrators", 3, (BYTE *)&info, 1 );
}

/* a limited account. password empty: none, which works at the logon screen only (docs/BLANK_PASSWORDS.md) */
DWORD account_create( const WCHAR *name, const WCHAR *full, const WCHAR *password )
{
    USER_INFO_2 info = {0};

    info.usri2_name = (WCHAR *)name;
    info.usri2_password = (WCHAR *)password;
    info.usri2_priv = USER_PRIV_USER;
    info.usri2_flags = UF_SCRIPT | UF_NORMAL_ACCOUNT;
    info.usri2_full_name = (WCHAR *)full;
    return NetUserAdd( NULL, 2, (BYTE *)&info, NULL );
}

DWORD account_set_full_name( const struct account *account, const WCHAR *full )
{
    USER_INFO_1011 info = { (WCHAR *)full };

    return NetUserSetInfo( NULL, account->name, 1011, (BYTE *)&info, NULL );
}

DWORD account_set_password( const struct account *account, const WCHAR *password )
{
    USER_INFO_1003 info = { (WCHAR *)password };

    return NetUserSetInfo( NULL, account->name, 1003, (BYTE *)&info, NULL );
}

DWORD account_delete( HWND owner, const struct account *account, BOOL delete_files )
{
    (void)owner;
    if (delete_files)
    {
        NET_API_STATUS (WINAPI *pWexNetUserDel)( LPCWSTR, LPCWSTR, BOOL );
        HMODULE netapi = GetModuleHandleW( L"netapi32.dll" );

        pWexNetUserDel = netapi ? (void *)GetProcAddress( netapi, "WexNetUserDel" ) : NULL;
        if (!pWexNetUserDel) return ERROR_NOT_SUPPORTED;
        return pWexNetUserDel( NULL, account->name, TRUE );
    }
    return NetUserDel( NULL, account->name );
}

const WCHAR *account_error_text( DWORD err )
{
    static WCHAR system[400];
    UINT id = 0;

    switch (err)
    {
    case NERR_UserExists: id = IDS_ERR_EXISTS; break;
    case NERR_BadUsername: case ERROR_INVALID_PARAMETER: id = IDS_ERR_BAD_NAME; break;
    case NERR_PasswordTooShort: id = IDS_ERR_PASSWORD_SHORT; break;
    case NERR_UserNotFound: case ERROR_NO_SUCH_USER: id = IDS_ERR_NOT_FOUND; break;
    case NERR_LastAdmin: id = IDS_ERR_LAST_ADMIN; break;
    case ERROR_SHARING_VIOLATION: id = IDS_ERR_LOGGED_ON; break;
    case ERROR_ACCESS_DENIED: id = IDS_ERR_DENIED; break;
    case ERROR_BUSY: id = IDS_ERR_BUSY; break;
    case RPC_S_SERVER_UNAVAILABLE: case ERROR_NOT_SUPPORTED: id = IDS_ERR_UNREACHABLE; break;
    case RPC_S_CALL_FAILED: id = IDS_ERR_UNCERTAIN; break;
    }
    if (id) return get_string( id );
    system[0] = 0;
    FormatMessageW( FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, err, 0, system, ARRAY_SIZE(system), NULL );
    if (!system[0]) swprintf( system, ARRAY_SIZE(system), L"%lu", err );
    return system;
}
