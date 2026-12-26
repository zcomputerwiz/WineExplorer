/*
 * WineExplorer Desktop Environment - wexcaller.h
 *
 * Who is at the other end of a pipe, for a server that runs as the user (the app-service broker, the token broker, the shell's
 * start and notification pipes): user, session, package and application, from the token the Wine server recorded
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
    enum wex_token_kind kind;
    BOOL  packaged;
    BOOL  ordinary;     /* kind is WEX_KIND_ORDINARY: not in a container, not restricted, integrity medium or above */
    BOOL  elevated;     /* TokenIsElevated */
    BOOL  high;         /* integrity high or above. Elevated programs have it, and where elevation is off the others, too */
    WCHAR full_name[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR family[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR app_id[WEX_RECORD_APP_ID_MAX + 1];
};

/* why a caller is refused; 0 when it is not */
enum wex_caller_refusal
{
    WEX_REFUSED_NOT,
    WEX_REFUSED_OTHER,      /* another user or session */
    WEX_REFUSED_MISMATCH,   /* who opened the pipe, who wrote and the process are not the same */
    WEX_REFUSED_UNREADABLE, /* a token cannot be had, or a query about it failed */
};

/* for the server's log */
static inline const char *wex_caller_refusal_text( enum wex_caller_refusal refusal )
{
    switch (refusal)
    {
    case WEX_REFUSED_NOT: return "not refused";
    case WEX_REFUSED_OTHER: return "a caller of another user or session";
    case WEX_REFUSED_MISMATCH: return "the tokens of who opened the pipe, who wrote and the process do not agree";
    case WEX_REFUSED_UNREADABLE: break;
    }
    return "the caller's process or one of its tokens cannot be read";
}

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

/* what TOKEN says, for a server of USER and SESSION */
static inline enum wex_caller_refusal wex_caller_read_identity( HANDLE token, PSID user, DWORD session, struct wex_caller *id )
{
    TOKEN_ELEVATION elevation;
    DWORD len, rid;
    BOOL same;
    SID *sid;

    memset( id, 0, sizeof(*id) );
    id->session = ~0u;
    if (!(sid = wex_caller_token_sid( token ))) return WEX_REFUSED_UNREADABLE;
    same = EqualSid( sid, user );
    free( sid );
    if (!GetTokenInformation( token, TokenSessionId, &id->session, sizeof(id->session), &len )) return WEX_REFUSED_UNREADABLE;
    if (!same || id->session != session) return WEX_REFUSED_OTHER;
    if (!GetTokenInformation( token, TokenElevation, &elevation, sizeof(elevation), &len ) || !wex_token_integrity( token, &rid ))
        return WEX_REFUSED_UNREADABLE;
    id->elevated = elevation.TokenIsElevated != 0;
    id->high = rid >= SECURITY_MANDATORY_HIGH_RID;
    id->kind = wex_token_kind( token );
    id->ordinary = id->kind == WEX_KIND_ORDINARY;
    if (id->kind == WEX_KIND_UNREADABLE || !wex_caller_read_package( token, id )) return WEX_REFUSED_UNREADABLE;
    return WEX_REFUSED_NOT;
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

/* a connection for the thread that serves it (which frees this), with the time at which the server saw it; NULL without memory */
struct wex_caller_pipe
{
    HANDLE   pipe;
    FILETIME connected;
};

static inline struct wex_caller_pipe *wex_caller_connected( HANDLE pipe )
{
    struct wex_caller_pipe *connection;

    if (!(connection = malloc( sizeof(*connection) ))) return NULL;
    connection->pipe = pipe;
    GetSystemTimeAsFileTime( &connection->connected );
    return connection;
}

/* The pipe's client process, which the server opens once, before it reads anything, and holds as long as the connection (B255): a held
 * handle keeps the process object, so its id cannot go to another process meanwhile, and one that was created after the connection
 * was seen (an id used again between the client's end and this) is refused. The limited right is enough to read a process's token
 * (server/token.c, open_token), and the only one an ordinary server gets on an elevated process. NULL refuses the client. */
static inline HANDLE wex_caller_open_process( const struct wex_caller_pipe *connection, ULONG *pid )
{
    FILETIME created, exited, kernel, user;
    HANDLE process;

    *pid = 0;
    if (!GetNamedPipeClientProcessId( connection->pipe, pid ) || !*pid) return NULL;
    if (!(process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, *pid ))) return NULL;
    if (GetProcessTimes( process, &created, &exited, &kernel, &user ) && CompareFileTime( &created, &connection->connected ) <= 0)
        return process;
    CloseHandle( process );
    return NULL;
}

/* are two tokens one caller's? The integrity of a sandbox may differ from its process's (a thread of it writes): kind tells */
static inline BOOL wex_caller_same( const struct wex_caller *a, const struct wex_caller *b )
{
    if (a->elevated != b->elevated || a->packaged != b->packaged) return FALSE;
    if (a->elevated && a->ordinary && b->ordinary && a->high != b->high) return FALSE;
    return !a->packaged || (!wcscmp( a->full_name, b->full_name ) && !wcscmp( a->app_id, b->app_id ));
}

/* Who is at the other end of PIPE, whose client process is PROCESS (wex_caller_open_process); to be called for each request, after it was read.
 * docs/SHARED_CHECKS.md, W5.
 *
 * The identity is the token that opened the pipe, which the Wine server recorded: the client can neither close nor change it, and no process
 * id that is used again touches it. The other two are cross-checks, and both have to agree with it (user, session, package and
 * application, elevation): the token of who wrote last, and the client process's own. A pipe that one program opened and another one
 * writes into is refused where they differ. (Two server rules keep a pending package out of all three: a thread token is always an
 * impersonation token (B257), and a pending package context never reaches a duplicate for impersonation (B254); brokertest's
 * token_swap case.) A client that opens with a quality of service and without dynamic tracking, as wex_pipe_connect does, is seen as it
 * was at the open, whoever writes: for such a pipe the second token says nothing new.
 *
 * Nothing the client says about itself counts. What is not 0 refuses the caller. CALLER->kind is the first of the three that is not an
 * ordinary one, also when the caller is refused; a server that takes no sandboxed program looks at it.
 *
 * ELEVATED_CLIENTS: an elevated program's process token admits SYSTEM and Administrators only while elevation is enforced, as on
 * Windows, so an ordinary server cannot read it. Any program can close its own, too. A server that serves elevated programs says so:
 * then that token may be missing, for this one reason, when the other two are of high integrity and nothing narrows them. Such a caller, and
 * every elevated one, is a program without a package: who passes for elevated only loses it. */
static inline enum wex_caller_refusal wex_caller_identify( HANDLE pipe, HANDLE process, PSID user, DWORD session, BOOL elevated_clients,
                                                           struct wex_caller *caller )
{
    enum wex_caller_refusal refusal;
    struct wex_caller opener, writer, own;
    BOOL same, closed = FALSE;
    HANDLE token;

    memset( caller, 0, sizeof(*caller) );
    caller->session = ~0u;
    if (!process || !(token = wex_pipe_opener_token( pipe ))) return WEX_REFUSED_UNREADABLE;
    refusal = wex_caller_read_identity( token, user, session, &opener );
    CloseHandle( token );
    *caller = opener;
    caller->pid = GetProcessId( process );
    if (refusal) return refusal;

    if (!(token = wex_caller_bound_token( pipe ))) return WEX_REFUSED_UNREADABLE;
    refusal = wex_caller_read_identity( token, user, session, &writer );
    CloseHandle( token );
    if (refusal) return refusal;
    same = wex_caller_same( &opener, &writer );
    if (caller->ordinary) caller->kind = writer.kind;

    if (OpenProcessToken( process, TOKEN_QUERY, &token ))
    {
        refusal = wex_caller_read_identity( token, user, session, &own );
        CloseHandle( token );
        if (refusal) return refusal;
        if (!wex_caller_same( &opener, &own )) same = FALSE;
        if (caller->kind == WEX_KIND_ORDINARY) caller->kind = own.kind;
    }
    else
    {
        closed = TRUE;
        if (GetLastError() != ERROR_ACCESS_DENIED || !elevated_clients || !opener.high || !writer.high ||
            caller->kind != WEX_KIND_ORDINARY)
            refusal = WEX_REFUSED_UNREADABLE;
    }
    caller->ordinary = caller->kind == WEX_KIND_ORDINARY;
    if (!same) return WEX_REFUSED_MISMATCH;
    if (refusal) return refusal;
    if (closed || (elevated_clients && caller->elevated && caller->ordinary))
    {
        caller->packaged = FALSE;
        caller->full_name[0] = caller->family[0] = caller->app_id[0] = 0;
    }
    return WEX_REFUSED_NOT;
}

#endif /* __WEX_CALLER_H */
