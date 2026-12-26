/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The token broker: the system role behind Windows.Security.Authentication.Web.Core (docs/WAM_BROKER_PLAN.md,
 * docs/WAM_BROKER_DESIGN.md). One per user and session, started by the client module on demand; it ends after
 * TOKENBROKER_IDLE_MS without a client.
 *
 * This file: the process, the pipe and the protocol (wine/tokenbroker.h, step 1 of the plan). The providers, the
 * cache and the sign-in (steps 2 to 4) are in provider.c, cache.c, oauth.c, signin.c and webview.c.
 *
 *  - The pipe is TOKENBROKER_PIPE_PREFIX and the user's SID; its descriptor admits that user only and withholds
 *    FILE_CREATE_PIPE_INSTANCE (only the broker, as the creator, adds instances), the first instance is created with
 *    FILE_FLAG_FIRST_PIPE_INSTANCE (a second broker of the user ends at once, saying so), and every client's token
 *    user must be the broker's own: impersonation gives the token the client opened the pipe with (B147), and the
 *    client's process is opened once at connect and held for the connection (B255).
 *  - Callers with a restricted token, below medium integrity or in an AppContainer are refused with an error.
 *  - Elevated callers are served too. The broker itself never runs elevated: its sign-in window shows web pages, and
 *    the user's limited programs could not check it. (Without enforced elevation there is no difference: all of an
 *    administrator's programs have the same rights, and the desktop's own token says elevated.)
 *  - Never in session 0: tokens are the user's, never the machine's.
 *  - Nothing secret is logged, also not at trace level.
 */

#include "broker.h"

#include <sddl.h>

#include "wine/debug.h"
#include "wine/pipe.h"
#include "wine/wex_pipe.h"

WINE_DEFAULT_DEBUG_CHANNEL(tokenbroker);

#define TOKENBROKER_IDLE_MS (10 * 60 * 1000)

BOOL CDECL __wine_elevation_enforced(void);  /* ntdll */

static SID *own_sid;
static LONG active_clients;

/* What a caller's token allows: CALLER_OK, CALLER_OTHER_USER (the connection is dropped), or a refusal that every
 * request of the connection is answered with (a restricted token, an integrity level below medium, an AppContainer:
 * sandboxed code that must not get the user's tokens). */
C_ASSERT( WEX_PIPE_FSCTL_OPENER_TOKEN == FSCTL_WINE_PIPE_GET_CLIENT_TOKEN );

enum caller_check
{
    CALLER_OK,
    CALLER_OTHER_USER,
    CALLER_RESTRICTED,
    CALLER_LOW_INTEGRITY,
    CALLER_APPCONTAINER,
};

static enum caller_check check_token( HANDLE token )
{
    char buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    TOKEN_MANDATORY_LABEL *label = (TOKEN_MANDATORY_LABEL *)buffer;
    DWORD len, app_container = 0, rid;
    BOOL same;
    SID *sid;

    if (!(sid = token_user_sid( token ))) return CALLER_OTHER_USER;
    same = EqualSid( sid, own_sid );
    free( sid );
    if (!same) return CALLER_OTHER_USER;
    if (IsTokenRestricted( token )) return CALLER_RESTRICTED;
    /* an integrity level that cannot be read counts as low: the check fails closed */
    if (!GetTokenInformation( token, TokenIntegrityLevel, buffer, sizeof(buffer), &len ) ||
        !*GetSidSubAuthorityCount( label->Label.Sid ))
        return CALLER_LOW_INTEGRITY;
    rid = *GetSidSubAuthority( label->Label.Sid, *GetSidSubAuthorityCount( label->Label.Sid ) - 1 );
    if (rid < SECURITY_MANDATORY_MEDIUM_RID) return CALLER_LOW_INTEGRITY;
    if (GetTokenInformation( token, TokenIsAppContainer, &app_container, sizeof(app_container), &len ) &&
        app_container)
        return CALLER_APPCONTAINER;
    return CALLER_OK;
}

/* The pipe's client process, opened once when the connection is taken and held for it (B255): a held handle keeps
 * the process object, so its PID cannot be given to another process while the connection lasts, and a process created
 * after the connection was seen (a PID reused between the client's exit and this open) is refused. Only a
 * connection-bound query closes the rest of that window (B256). The limited query right is enough to read a process's
 * token (server/token.c, open_token), and the only one the broker gets on an elevated process. */
static HANDLE open_client( HANDLE pipe, const FILETIME *connected )
{
    FILETIME created, exited, kernel, user;
    ULONG pid = 0;
    HANDLE process;

    if (!GetNamedPipeClientProcessId( pipe, &pid ) || !pid ||
        !(process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid )))
        return NULL;
    if (!GetProcessTimes( process, &created, &exited, &kernel, &user ) || CompareFileTime( &created, connected ) > 0)
    {
        WARN( "the pipe's client process %lu was created after the connection: refused\n", pid );
        CloseHandle( process );
        return NULL;
    }
    return process;
}

/* the integrity level of a token, 0 when it cannot be read */
static DWORD token_integrity( HANDLE token )
{
    char buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    TOKEN_MANDATORY_LABEL *label = (TOKEN_MANDATORY_LABEL *)buffer;
    DWORD len;

    if (!GetTokenInformation( token, TokenIntegrityLevel, buffer, sizeof(buffer), &len ) ||
        !*GetSidSubAuthorityCount( label->Label.Sid ))
        return 0;
    return *GetSidSubAuthority( label->Label.Sid, *GetSidSubAuthorityCount( label->Label.Sid ) - 1 );
}

/* The caller at the other end of the pipe. Its process's primary token is checked, and the token impersonation gives:
 * since B147 the client's own token, recorded when it opened the pipe (its thread's, possibly impersonating someone
 * else), bound to the connection. Both must pass. The primary token of an elevated process is closed to the broker, as
 * to all of the user's limited processes. Any process can close its own, too: so the Wine server is asked for the token
 * the pipe was opened with, which the client can neither close nor change by who writes into the pipe later. It takes the
 * primary token's place, and both must be elevated ones. */
static enum caller_check check_caller( HANDLE pipe, HANDLE process )
{
    enum caller_check ret;
    BOOL closed = FALSE;
    HANDLE token;

    if (!process) return CALLER_OTHER_USER;
    if (OpenProcessToken( process, TOKEN_QUERY, &token ))
    {
        ret = check_token( token );
        CloseHandle( token );
        if (ret != CALLER_OK) return ret;
    }
    else if (GetLastError() == ERROR_ACCESS_DENIED)
    {
        closed = TRUE;
        if (!(token = wex_pipe_opener_token( pipe ))) return CALLER_OTHER_USER;
        ret = check_token( token );
        if (ret == CALLER_OK && token_integrity( token ) < SECURITY_MANDATORY_HIGH_RID) ret = CALLER_OTHER_USER;
        CloseHandle( token );
        if (ret != CALLER_OK) return ret;
    }
    else return CALLER_OTHER_USER;

    if (!ImpersonateNamedPipeClient( pipe )) return CALLER_OTHER_USER;
    if (OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ))
    {
        ret = check_token( token );
        if (ret == CALLER_OK && closed && token_integrity( token ) < SECURITY_MANDATORY_HIGH_RID) ret = CALLER_OTHER_USER;
        CloseHandle( token );
    }
    else ret = CALLER_OTHER_USER;
    RevertToSelf();
    return ret;
}

/* the answer to every request of a caller that is refused */
static void refuse( const struct request *req, enum caller_check check, struct reply *reply )
{
    static const WCHAR *messages[] =
    {
        NULL, NULL,
        L"Wine's token broker does not serve programs with a restricted token.",
        L"Wine's token broker does not serve programs below medium integrity.",
        L"Wine's token broker does not serve AppContainer programs.",
    };

    reply_failure( reply, req->kind, E_ACCESSDENIED, messages[check] );
}

/* the request's fields as NUL-terminated strings, its properties as pairs */
static BOOL parse_request( const char *buffer, DWORD size, struct request *req )
{
    const struct tokenbroker_request *msg = (const struct tokenbroker_request *)buffer;
    DWORD offset = sizeof(*msg);
    const WCHAR *p, *end, *key;
    unsigned int i, j, n;

    memset( req, 0, sizeof(*req) );
    if (size < sizeof(msg->hdr) || msg->hdr.magic != TOKENBROKER_MAGIC || msg->hdr.version != TOKENBROKER_VERSION ||
        msg->hdr.size != size)
        return FALSE;
    req->kind = msg->hdr.kind;
    if (req->kind == TOKENBROKER_HELLO) return TRUE;
    if (size < sizeof(*msg)) return FALSE;
    req->prompt = msg->prompt_type;
    req->window = msg->window;
    for (i = 0; i < TOKENBROKER_FIELD_COUNT; i++)
    {
        if (msg->field_len[i] % sizeof(WCHAR) || msg->field_len[i] > size - offset) return FALSE;
        p = (const WCHAR *)(buffer + offset);
        n = msg->field_len[i] / sizeof(WCHAR);
        offset += msg->field_len[i];
        if (i == TOKENBROKER_FIELD_PROPERTIES)
        {
            /* "key\0value\0...": count, then copy */
            unsigned int count = 0;
            for (j = 0; j < n; j++) if (!p[j]) count++;
            if (count % 2 || (n && p[n - 1])) return FALSE;
            req->prop_count = count / 2;
            if (req->prop_count && (!(req->prop_key = calloc( req->prop_count, sizeof(WCHAR *) )) ||
                                    !(req->prop_value = calloc( req->prop_count, sizeof(WCHAR *) ))))
                return FALSE;
            end = p + n;
            for (j = 0; j < req->prop_count; j++)
            {
                key = p;
                p += wcslen( p ) + 1;
                if (!(req->prop_key[j] = strdupW( key )) || !(req->prop_value[j] = strdupW( p ))) return FALSE;
                p += wcslen( p ) + 1;
                if (p > end) return FALSE;
            }
            if (!(req->field[i] = strdupW( L"" ))) return FALSE;
            continue;
        }
        for (j = 0; j < n; j++) if (!p[j]) return FALSE;
        if (!(req->field[i] = strndupW( p, n ))) return FALSE;
    }
    return offset == size;
}

static void free_request( struct request *req )
{
    unsigned int i;

    for (i = 0; i < TOKENBROKER_FIELD_COUNT; i++) free( req->field[i] );
    free( req->program_path );
    for (i = 0; i < req->prop_count; i++)
    {
        if (req->prop_key) free( req->prop_key[i] );
        if (req->prop_value) free( req->prop_value[i] );
    }
    free( req->prop_key );
    free( req->prop_value );
    memset( req, 0, sizeof(*req) );
}

static void free_reply( struct reply *reply )
{
    unsigned int i;

    for (i = 0; i < TOKENBROKER_REPLY_COUNT; i++)
    {
        if (reply->field[i].data) SecureZeroMemory( reply->field[i].data, reply->field[i].len * sizeof(WCHAR) );
        text_free( &reply->field[i] );
    }
}

/* the reply message for the request (FALSE when it does not fit) */
static BOOL build_reply( const struct tokenbroker_request *msg, const struct reply *reply, char *out, DWORD *size )
{
    struct tokenbroker_reply *hdr = (struct tokenbroker_reply *)out;
    DWORD offset = sizeof(*hdr);
    unsigned int i;

    memset( hdr, 0, sizeof(*hdr) );
    hdr->hdr.magic = TOKENBROKER_MAGIC;
    hdr->hdr.version = TOKENBROKER_VERSION;
    hdr->hdr.kind = msg->hdr.kind;
    hdr->hdr.request_id = msg->hdr.request_id;
    hdr->status = reply->status;
    hdr->error_code = reply->code;
    for (i = 0; i < TOKENBROKER_REPLY_COUNT; i++)
    {
        hdr->field_len[i] = reply->field[i].len * sizeof(WCHAR);
        if (hdr->field_len[i] > TOKENBROKER_MAX_MESSAGE - offset) return FALSE;
        if (hdr->field_len[i]) memcpy( out + offset, reply->field[i].data, hdr->field_len[i] );
        offset += hdr->field_len[i];
    }
    hdr->hdr.size = offset;
    *size = offset;
    return TRUE;
}

static void answer( const struct request *req, struct reply *reply )
{
    if (req->kind == TOKENBROKER_HELLO)
    {
        reply->status = 0;
        return;
    }
    if (req->kind < TOKENBROKER_GET_TOKEN_SILENT || req->kind > TOKENBROKER_SIGN_OUT)
    {
        reply_error( reply, STATUS_PROVIDER_ERROR, E_NOTIMPL, L"Unknown request." );
        return;
    }
    provider_answer( req, reply );
}

/* the executable of the pipe's client process (allocated), or NULL; the process is the one held for the connection */
static WCHAR *client_program( HANDLE process )
{
    WCHAR path[MAX_PATH];
    DWORD len = ARRAY_SIZE(path);

    if (!process || !QueryFullProcessImageNameW( process, 0, path, &len )) return NULL;
    return strdupW( path );
}

struct client
{
    HANDLE   pipe;
    FILETIME connected;  /* when the connection was seen, before the client thread started */
};

static DWORD WINAPI client_thread( void *arg )
{
    struct client *client = arg;
    HANDLE pipe = client->pipe, process;
    struct request req;
    struct reply reply;
    char *buffer, *out;
    DWORD size, done, out_size;
    HANDLE event;
    enum caller_check check = CALLER_OK;
    BOOL checked = FALSE, ok;
    ULONG pid = 0;

    /* a pipe's client process is fixed for the connection: opened now, before anything is read, and held (B255) */
    process = open_client( pipe, &client->connected );
    free( client );
    pid = process ? GetProcessId( process ) : 0;
    buffer = malloc( TOKENBROKER_MAX_MESSAGE );
    out = malloc( TOKENBROKER_MAX_MESSAGE );
    event = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (!buffer || !out || !event) goto done;
    /* a client may stay connected between requests: the read waits as long as it does */
    while (!wex_pipe_io( pipe, FALSE, buffer, TOKENBROKER_MAX_MESSAGE, &size, event, INFINITE ))
    {
        /* the client can be impersonated once something was read from it */
        if (!checked)
        {
            checked = TRUE;
            if ((check = check_caller( pipe, process )) == CALLER_OTHER_USER)
            {
                WARN( "a client of another user was refused\n" );
                break;
            }
            if (check != CALLER_OK) WARN( "a sandboxed client is refused (%u)\n", check );
        }
        if (!parse_request( buffer, size, &req ))
        {
            WARN( "a malformed request was refused\n" );
            free_request( &req );
            break;
        }
        req.client_pid = pid;
        TRACE( "request %u kind %u, prompt type %u, window %#x\n", ((struct tokenbroker_request *)buffer)->hdr.request_id,
               req.kind, req.prompt, req.window );
        if (req.kind == TOKENBROKER_REQUEST_TOKEN) req.program_path = client_program( process );
        memset( &reply, 0, sizeof(reply) );
        if (check != CALLER_OK && req.kind != TOKENBROKER_HELLO) refuse( &req, check, &reply );
        else answer( &req, &reply );
        ok = build_reply( (struct tokenbroker_request *)buffer, &reply, out, &out_size );
        if (!ok)
        {
            /* too large for a message: an error instead */
            free_reply( &reply );
            memset( &reply, 0, sizeof(reply) );
            reply_failure( &reply, req.kind, E_TOO_LARGE, L"The answer is too large." );
            ok = build_reply( (struct tokenbroker_request *)buffer, &reply, out, &out_size );
        }
        free_reply( &reply );
        free_request( &req );
        ok = ok && !wex_pipe_io( pipe, TRUE, out, out_size, &done, event, INFINITE ) && done == out_size;
        SecureZeroMemory( out, out_size );
        if (!ok) break;
    }
done:
    if (process) CloseHandle( process );
    if (event) CloseHandle( event );
    free( buffer );
    free( out );
    DisconnectNamedPipe( pipe );
    CloseHandle( pipe );
    InterlockedDecrement( &active_clients );
    return 0;
}

static BOOL token_is_elevated( HANDLE token )
{
    TOKEN_ELEVATION elevation = { 1 };
    DWORD len;

    /* a token that cannot be asked counts as elevated: then this broker does not serve */
    return !GetTokenInformation( token, TokenElevation, &elevation, sizeof(elevation), &len ) || elevation.TokenIsElevated;
}

int __cdecl wmain( int argc, WCHAR *argv[] )
{
    WCHAR name[256], sddl[256], *sid_string;
    OVERLAPPED ov = {0};
    HANDLE token, pipe, thread;
    struct client *client;
    DWORD session = 0, wait;
    BOOL first = TRUE;

    if (ProcessIdToSessionId( GetCurrentProcessId(), &session ) && !session)
    {
        ERR( "the token broker does not run in session 0\n" );
        return 1;
    }
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return 1;
    own_sid = token_user_sid( token );
    if (!wex_token_is_ordinary( token ))
    {
        ERR( "the token broker does not run with a sandbox's token\n" );
        CloseHandle( token );
        return 1;
    }
    if (__wine_elevation_enforced() && token_is_elevated( token ))
    {
        ERR( "the token broker does not run elevated\n" );
        CloseHandle( token );
        return 1;
    }
    CloseHandle( token );
    if (!own_sid || !ConvertSidToStringSidW( own_sid, &sid_string )) return 1;
    swprintf( name, ARRAY_SIZE(name), L"%s%s", TOKENBROKER_PIPE_PREFIX, sid_string );
    /* the user only, and without FILE_CREATE_PIPE_INSTANCE (B255): read, write and attributes, so another process of
     * the user (a Low one included) cannot add instances and take the broker's callers; this process made the pipe and
     * adds its own instances without the right (server/named_pipe.c, create_named_pipe) */
    swprintf( sddl, ARRAY_SIZE(sddl), L"D:P(A;;0x12018b;;;%s)", sid_string );
    LocalFree( sid_string );
    if (!(ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL ))) return 1;
    cache_load();

    for (;;)
    {
        if ((pipe = wex_pipe_create( name, sddl, first, TOKENBROKER_MAX_MESSAGE )) == INVALID_HANDLE_VALUE)
        {
            /* the first instance could not be ours: another broker of the user has the pipe, or another process
             * took its name; this broker is not the one clients reach */
            if (first)
            {
                ERR( "the token broker's pipe %s is held by another process (error %lu): this broker exits\n",
                     debugstr_w( name ), GetLastError() );
                return 0;
            }
            ERR( "cannot create the pipe: %lu\n", GetLastError() );
            return 1;
        }
        first = FALSE;
        ResetEvent( ov.hEvent );
        if (!ConnectNamedPipe( pipe, &ov ))
        {
            if (GetLastError() == ERROR_IO_PENDING)
            {
                /* idle: no new client for TOKENBROKER_IDLE_MS while none is connected ends the broker */
                while ((wait = WaitForSingleObject( ov.hEvent, TOKENBROKER_IDLE_MS )) == WAIT_TIMEOUT)
                    if (!active_clients) return 0;
                if (wait != WAIT_OBJECT_0)
                {
                    CloseHandle( pipe );
                    continue;
                }
            }
            else if (GetLastError() != ERROR_PIPE_CONNECTED)
            {
                CloseHandle( pipe );
                continue;
            }
        }
        if (!(client = malloc( sizeof(*client) )))
        {
            DisconnectNamedPipe( pipe );
            CloseHandle( pipe );
            continue;
        }
        client->pipe = pipe;
        GetSystemTimeAsFileTime( &client->connected );
        InterlockedIncrement( &active_clients );
        if (!(thread = CreateThread( NULL, 0, client_thread, client, 0, NULL )))
        {
            InterlockedDecrement( &active_clients );
            free( client );
            DisconnectNamedPipe( pipe );
            CloseHandle( pipe );
            continue;
        }
        CloseHandle( thread );
    }
}
