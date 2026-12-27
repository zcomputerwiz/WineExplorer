/*
 * WineExplorer Desktop Environment - wexcaller.h
 *
 * Who is at the other end of a pipe, for a server that runs as the user and has clients in AppContainers (the app-service
 * broker, the shell's notifications): user, session, package and application, from the token the Wine server recorded
 * when the pipe was opened, never from a message. The transport is wine/wex_pipe.h. Static inline: the users live in
 * different modules. Users import advapi32 and ntdll, and include ntstatus.h with WIN32_NO_STATUS before windef.h.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#ifndef __WEX_CALLER_H
#define __WEX_CALLER_H

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "ntstatus.h"
#ifndef WIN32_NO_STATUS
#define WIN32_NO_STATUS
#endif
#include "windef.h"
#include "winbase.h"
#include "winternl.h"

#include "wine/wex_appx_record.h"
#include "wine/wex_pipe.h"

/* the user of a token, to be freed with free() */
static inline SID *wex_caller_token_sid( HANDLE token )
{
    char buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    DWORD len;
    SID *sid;

    if (!GetTokenInformation( token, TokenUser, buffer, sizeof(buffer), &len )) return NULL;
    len = GetLengthSid( user->User.Sid );
    if ((sid = malloc( len ))) CopySid( len, sid, user->User.Sid );
    return sid;
}

/* what a token says about its owner */
struct wex_caller
{
    ULONG pid;          /* the pipe's client process, as the Wine server recorded it */
    DWORD session;
    BOOL  user_ok;      /* the user the server serves */
    BOOL  packaged;
    BOOL  ordinary;     /* not in a container, not restricted, integrity medium or above */
    BOOL  elevated;     /* TokenIsElevated of the token bound to the connection */
    WCHAR full_name[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR family[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR app_id[WEX_RECORD_APP_ID_MAX + 1];
};

/* The token's package context: TRUE with the names filled or a desktop program (packaged FALSE); FALSE when the query
 * fails otherwise or answers something malformed, which refuses the caller. */
static inline BOOL wex_caller_read_package( HANDLE token, struct wex_caller *id )
{
    WINE_TOKEN_PACKAGE_INFORMATION *info;
    const WCHAR *str;
    ULONG size = 0;
    NTSTATUS status;
    BOOL ret = FALSE;

    id->packaged = FALSE;
    status = NtQueryInformationToken( token, TokenWinePackage, NULL, 0, &size );
    if (status == STATUS_NOT_FOUND) return TRUE;   /* no package: a desktop program */
    if (status != STATUS_BUFFER_TOO_SMALL || !size || !(info = malloc( size ))) return FALSE;
    if (!NtQueryInformationToken( token, TokenWinePackage, info, size, &size ) &&
        info->full_name_len && info->full_name_len / sizeof(WCHAR) <= WEX_RECORD_FULL_NAME_MAX &&
        info->family_name_len && info->family_name_len / sizeof(WCHAR) <= WEX_RECORD_FULL_NAME_MAX &&
        info->app_id_len && info->app_id_len / sizeof(WCHAR) <= WEX_RECORD_APP_ID_MAX &&
        (SIZE_T)info->full_name_len + info->family_name_len + info->app_id_len <=
            size - offsetof( WINE_TOKEN_PACKAGE_INFORMATION, data ))
    {
        str = info->data;
        memcpy( id->full_name, str, info->full_name_len );
        id->full_name[info->full_name_len / sizeof(WCHAR)] = 0;
        str += info->full_name_len / sizeof(WCHAR);
        memcpy( id->family, str, info->family_name_len );
        id->family[info->family_name_len / sizeof(WCHAR)] = 0;
        str += info->family_name_len / sizeof(WCHAR);
        memcpy( id->app_id, str, info->app_id_len );
        id->app_id[info->app_id_len / sizeof(WCHAR)] = 0;
        id->packaged = TRUE;
        ret = TRUE;
    }
    free( info );
    return ret;
}

static inline BOOL wex_caller_read_identity( HANDLE token, PSID user, struct wex_caller *id )
{
    TOKEN_ELEVATION elevation;
    DWORD len;
    SID *sid;

    memset( id, 0, sizeof(*id) );
    id->session = ~0u;
    if (!(sid = wex_caller_token_sid( token ))) return FALSE;
    id->user_ok = EqualSid( sid, user );
    free( sid );
    if (!GetTokenInformation( token, TokenSessionId, &id->session, sizeof(id->session), &len )) return FALSE;
    if (!GetTokenInformation( token, TokenElevation, &elevation, sizeof(elevation), &len )) return FALSE;
    id->elevated = elevation.TokenIsElevated != 0;
    id->ordinary = wex_token_is_ordinary( token );
    return wex_caller_read_package( token, id );
}

/* The client's token as impersonation gives it (B147: bound to the connection, kept after the client ends): the one of who
 * wrote last, or, for a client that asked for static tracking, as it was when the pipe was opened. Who opened the pipe is
 * wine/wex_pipe.h's wex_pipe_opener_token. NULL when the client opened anonymously or impersonation fails. */
static inline HANDLE wex_caller_bound_token( HANDLE pipe )
{
    HANDLE token = NULL;

    if (!ImpersonateNamedPipeClient( pipe )) return NULL;
    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token )) token = NULL;
    wex_revert_to_self();
    return token;
}

/* the primary token of the pipe's client process (by the process id the server recorded), or NULL */
static inline HANDLE wex_caller_process_token( HANDLE pipe, ULONG *pid )
{
    HANDLE process, token = NULL;

    *pid = 0;
    if (!GetNamedPipeClientProcessId( pipe, pid ) || !*pid) return NULL;
    /* Reading a token needs only the limited right (server/token.c, open_token). It is the token's own descriptor that
     * decides: with elevation enforced an elevated process's token admits SYSTEM and Administrators only, as on
     * Windows, so an ordinary server gets NULL for an elevated client, whatever right it opens the process with. */
    if (!(process = OpenProcess( PROCESS_QUERY_INFORMATION, FALSE, *pid ))) return NULL;
    if (!OpenProcessToken( process, TOKEN_QUERY, &token )) token = NULL;
    CloseHandle( process );
    return token;
}

/* Who opened the pipe. The identity is the client's token the server recorded at open, read by impersonation.
 * Two server rules bind it: a thread token is always an impersonation token (B257: a primary token is refused, as on
 * Windows), so the recorded token is never a primary token whose pending package an image check could settle later,
 * and a pending package context never reaches an impersonation duplicate (B254). The client process's own token,
 * found by the recorded process id, is the cross-check, as defence in depth: user, session, package full name and
 * application id must be the same in both. (Before B257 it was the guard against a pending package on a primary
 * token used as the thread token to open the pipe and then settled by CreateProcessAsUser of the package's image;
 * brokertest's token_swap case.) A process id that was reused can only make the two differ, so a race refuses the
 * caller and never gives it another identity. Nothing the client says about itself counts. FALSE refuses the
 * caller; *why says which check did, for the server's log.
 * ELEVATED_CLIENTS: an ordinary server cannot read the process token of an elevated client while elevation is
 * enforced. A server that serves such clients says so: a caller whose recorded token is elevated (and in no container,
 * not restricted, of medium integrity or above) is then taken by that token alone, always as a program without a
 * package. The recorded token is the identity already; who passes for elevated only loses the package. Without
 * ELEVATED_CLIENTS nothing changes: the cross-check has to pass. */
static inline BOOL wex_caller_identify( HANDLE pipe, PSID user, DWORD session, BOOL elevated_clients,
                                        struct wex_caller *caller, const char **why )
{
    struct wex_caller process;
    HANDLE token;
    ULONG pid = 0;
    BOOL ok;

    memset( caller, 0, sizeof(*caller) );
    if (!(token = wex_caller_bound_token( pipe )))
    {
        *why = "the client's token cannot be read (anonymous open?)";
        return FALSE;
    }
    ok = wex_caller_read_identity( token, user, caller );
    CloseHandle( token );
    if (!ok || !caller->user_ok || caller->session != session)
    {
        *why = "a caller of another user or session";
        return FALSE;
    }
    if (elevated_clients && caller->elevated && caller->ordinary)
    {
        if (!GetNamedPipeClientProcessId( pipe, &caller->pid ) || !caller->pid)
        {
            *why = "the client's process is not known";
            return FALSE;
        }
        caller->packaged = FALSE;
        caller->full_name[0] = caller->family[0] = caller->app_id[0] = 0;
        *why = NULL;
        return TRUE;
    }
    token = wex_caller_process_token( pipe, &pid );
    caller->pid = pid;
    if (!token)
    {
        *why = "the process token cannot be read";
        return FALSE;
    }
    ok = wex_caller_read_identity( token, user, &process );
    CloseHandle( token );
    if (!process.ordinary) caller->ordinary = FALSE;
    if (!ok || !process.user_ok || process.session != caller->session || process.packaged != caller->packaged ||
        (caller->packaged && (wcscmp( process.full_name, caller->full_name ) || wcscmp( process.app_id, caller->app_id ))))
    {
        *why = "the process's token does not match the connection's";
        return FALSE;
    }
    *why = NULL;
    return TRUE;
}

#endif /* __WEX_CALLER_H */
