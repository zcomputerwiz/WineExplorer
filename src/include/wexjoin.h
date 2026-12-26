/*
 * wexjoin: the domain join engine's request, as the PE side and the unix side share it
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

#ifndef __WEXJOIN_H
#define __WEXJOIN_H

/* docs/DOMAIN_JOIN.md, "How the API reaches root". The engine (wex-domain-join.sh serve) listens here; only the system
 * group can connect. A request is lines of key=value ended by an empty line, the answer status=N (a Win32 or network
 * error code) and message=TEXT. */
#define WEX_JOIN_SOCKET        "/run/wex-domain-join.sock"
/* the questions any user may ask (NetValidateName, DsGetDcName, nltest /dclist and /sc_query): every local user can
 * connect here, and the engine answers only those (installer/systemd/wex-domain-query.socket) */
#define WEX_JOIN_QUERY_SOCKET  "/run/wex-domain-query.sock"
#define WEX_JOIN_REQUEST_MAX   4096
#define WEX_JOIN_REPLY_MAX     2048
/* a join takes a minute or two (the controller, the account, winbind); the engine's unit runs at most 300 seconds
 * (RuntimeMaxSec) and then has 90 to put a rename back (TimeoutStopSec): the caller waits longer than both, so that
 * the answer it gets is the engine's (installer/systemd/wex-domain-join@.service) */
#define WEX_JOIN_WAIT_SECONDS  420

/* the NETSETUP_ flags of NetJoinDomain and NetUnjoinDomain (lmjoin.h of the Windows SDK; Wine's header lacks them) */
#define WEX_NETSETUP_JOIN_DOMAIN             0x00000001
#define WEX_NETSETUP_ACCT_CREATE             0x00000002
#define WEX_NETSETUP_ACCT_DELETE             0x00000004
#define WEX_NETSETUP_WIN9X_UPGRADE           0x00000010
#define WEX_NETSETUP_DOMAIN_JOIN_IF_JOINED   0x00000020
#define WEX_NETSETUP_JOIN_UNSECURE           0x00000040
#define WEX_NETSETUP_MACHINE_PWD_PASSED      0x00000080
#define WEX_NETSETUP_DEFER_SPN_SET           0x00000100
#define WEX_NETSETUP_JOIN_DC_ACCOUNT         0x00000200
#define WEX_NETSETUP_JOIN_WITH_NEW_NAME      0x00000400
#define WEX_NETSETUP_JOIN_READONLY           0x00000800
#define WEX_NETSETUP_INSTALL_INVOCATION      0x00040000
#define WEX_NETSETUP_IGNORE_UNSUPPORTED_FLAGS 0x10000000

/* the types of NetValidateName */
#define WEX_NETSETUP_NAME_UNKNOWN            0
#define WEX_NETSETUP_NAME_MACHINE            1
#define WEX_NETSETUP_NAME_WORKGROUP          2
#define WEX_NETSETUP_NAME_DOMAIN             3
#define WEX_NETSETUP_NAME_NONEXISTENT_DOMAIN 4
#define WEX_NETSETUP_NAME_DNS_MACHINE        5

/* the operations of WexJoinSecureChannel: their answer is WexJoinLastMessage's text */
#define WEX_JOIN_OP_VERIFY   1    /* netdom verify, nltest /sc_verify */
#define WEX_JOIN_OP_RESET    2    /* netdom reset, nltest /sc_reset */
#define WEX_JOIN_OP_DCLIST   3    /* the controllers DNS lists, separated by spaces */
#define WEX_JOIN_OP_DSGETDC  4    /* name=value fields separated by "||" */
#define WEX_JOIN_OP_SCQUERY  5    /* dc= and status= separated by "||" */
/* whether this process may change the membership: the join's status, asked on the change socket, so it needs the same
 * rights as a join (ERROR_ACCESS_DENIED for a process that is not an elevated administrator's). The dialogs ask it
 * before the password, since the questions themselves (NetValidateName) are open to every user. */
#define WEX_JOIN_OP_CANCHANGE 6

#if !defined(WINE_UNIX_LIB) && defined(WINAPI)

#include <winreg.h>

/* netapi32's join functions (forwarded to wexjoin.dll): Wine's lmjoin.h declares only NetGetJoinInformation */
DWORD WINAPI NetJoinDomain( const WCHAR *server, const WCHAR *domain, const WCHAR *ou, const WCHAR *account,
                            const WCHAR *password, DWORD flags );
DWORD WINAPI NetUnjoinDomain( const WCHAR *server, const WCHAR *account, const WCHAR *password, DWORD flags );
DWORD WINAPI NetValidateName( const WCHAR *server, const WCHAR *name, const WCHAR *account, const WCHAR *password,
                              DWORD type );
DWORD WINAPI NetRenameMachineInDomain( const WCHAR *server, const WCHAR *new_name, const WCHAR *account,
                                       const WCHAR *password, DWORD flags );

/* The domain that this computer is a member of, as session 0's services record it: its flat (NetBIOS) name and, when dns is not
 * NULL, its DNS name (empty when it is not known). FALSE outside a domain. Our keys below HKLM\Software are in the 64-bit view
 * only, whatever program asks. */
static inline BOOL wex_joined_domain( WCHAR *flat, DWORD flat_chars, WCHAR *dns, DWORD dns_chars )
{
    static const WCHAR key[] = L"Software\\WineExplorer\\Domain";
    DWORD size = dns_chars * sizeof(WCHAR);

    if (dns && RegGetValueW( HKEY_LOCAL_MACHINE, key, L"Name", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, NULL, dns, &size )) dns[0] = 0;
    size = flat_chars * sizeof(WCHAR);
    if (RegGetValueW( HKEY_LOCAL_MACHINE, key, L"FlatName", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, NULL, flat, &size )) flat[0] = 0;
    return flat[0] != 0;
}

/* the computer named on a command line (none, NAME or \\NAME) is this one */
static inline BOOL wex_is_this_computer( const WCHAR *computer )
{
    WCHAR name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = sizeof(name) / sizeof(name[0]);

    if (!computer || !computer[0]) return TRUE;
    while (*computer == '\\') computer++;
    return GetComputerNameW( name, &size ) && !_wcsicmp( computer, name );
}

/* wexjoin's own exports, for the tools and the dialogs: wexjoin.dll is loaded when asked for, so that a program that
 * only shows the membership does not need it */
static inline DWORD wex_join_secure_channel( DWORD op )
{
    HMODULE module = LoadLibraryW( L"wexjoin.dll" );
    DWORD (WINAPI *channel)( DWORD ) = module ? (void *)GetProcAddress( module, "WexJoinSecureChannel" ) : NULL;

    return channel ? channel( op ) : ERROR_NOT_SUPPORTED;
}

/* The engine's message (WexJoinLastMessage): items separated by "||". A change's message is lines of text (verify,
 * reset, the notes of a join or a leave); a question's are fields name=value (DSGETDC, SCQUERY) or names (DCLIST, one
 * controller each). A failure's message is one item, the reason. wex_join_item gives the item at *p and moves *p past
 * it; FALSE at the end. */
static inline BOOL wex_join_item( const WCHAR **p, WCHAR *item, DWORD chars )
{
    const WCHAR *end;
    size_t len;

    if (!*p || !**p || !chars) return FALSE;
    end = wcsstr( *p, L"||" );
    len = end ? (size_t)(end - *p) : wcslen( *p );
    if (len >= chars) len = chars - 1;
    memcpy( item, *p, len * sizeof(WCHAR) );
    item[len] = 0;
    *p = end ? end + 2 : *p + wcslen( *p );
    return TRUE;
}

/* the value of the field name=value in a message (FALSE, and an empty value, when there is none) */
static inline BOOL wex_join_field( const WCHAR *message, const WCHAR *name, WCHAR *value, DWORD chars )
{
    WCHAR item[512];
    size_t n = wcslen( name );

    if (chars) value[0] = 0;
    while (wex_join_item( &message, item, sizeof(item) / sizeof(item[0]) ))
        if (!wcsncmp( item, name, n ) && item[n] == '=')
        {
            lstrcpynW( value, item + n + 1, chars );
            return TRUE;
        }
    return FALSE;
}

/* the engine's message about the last call (Samba's reason, its own, or an operation's answer); empty when none */
static inline void wex_join_last_message( WCHAR *text, DWORD chars )
{
    HMODULE module = LoadLibraryW( L"wexjoin.dll" );
    DWORD (WINAPI *message)( WCHAR *, DWORD ) = module ? (void *)GetProcAddress( module, "WexJoinLastMessage" ) : NULL;

    if (!chars) return;
    text[0] = 0;
    if (message) message( text, chars );
}

#endif

#endif
