/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The app-service broker: the system role behind Windows.ApplicationModel.AppService (docs/uwp/APP_SERVICES.md §2,
 * protocol in wine/appservice_broker.h). One per user and session, started on demand by the client module, never in
 * session 0; it ends after BROKER_IDLE_MS without a client.
 *
 * This file: the process, the pipe and who the callers are. The opens, the providers and the relay are in relay.c,
 * the catalog lookup in catalog.c.
 *
 *  - The broker runs with an ordinary token only (not an AppContainer, not restricted, medium integrity or above):
 *    the client module starts it through an ordinary-token starter, never with its own CreateProcess (§2).
 *  - The pipe is APPSERVICE_PIPE_PREFIX, the user's SID, "-" and the session. Its descriptor gives the user and
 *    AppContainers (ALL APPLICATION PACKAGES) read and write but never FILE_CREATE_PIPE_INSTANCE, with a low mandatory
 *    label so that AppContainer processes can write. One broker per user and session: the Wine server lets only the
 *    creator add instances to a pipe nobody else may create instances of, so a second broker's create fails and it
 *    exits; FILE_FLAG_FIRST_PIPE_INSTANCE adds Windows' own refusal (B252). Clients check the server with
 *    wex_pipe_server_is once per connection, before they send anything.
 *  - A caller is the client's token the Wine server recorded when the pipe was opened, read by impersonation, cross-
 *    checked against the client process's token (identify_caller): user and session must be the broker's, package
 *    and application the same in both. Its package and application never come from a message.
 *  - The relay's limits on connections and waiting opens are per process, added up over all of a process's pipes
 *    (struct process), and at most BROKER_MAX_CLIENTS pipes are served at once (a client over that waits for a pipe
 *    instance, ERROR_PIPE_BUSY): C2. So that one process cannot hold those slots with pipes that never speak, a pipe
 *    counts against its client process from connect on (BROKER_PIPES_PER_PROCESS, by the process id the server
 *    recorded, the one identify_caller reads too) and must send its first message within
 *    BROKER_FIRST_MESSAGE_MS: D1. A sender's share is per sender group (G2): a packaged client's package family,
 *    a desktop program's process; a family has at most BROKER_PIPES_PER_GROUP identified pipes, all its processes
 *    together (relay_client_identified).
 *  - Nothing a message carries is logged beyond names and sizes.
 */

#include "broker.h"

#include <sddl.h>

#include "wine/debug.h"
#include "wine/wex_pipe.h"

WINE_DEFAULT_DEBUG_CHANNEL(appsvcbroker);

static SID *own_sid;
static DWORD own_session;
static LONG active_clients;
static HANDLE client_slots;     /* semaphore: BROKER_MAX_CLIENTS pipe instances and client threads (C2) */

static SID *token_user_sid( HANDLE token )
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
struct identity
{
    DWORD session;
    BOOL  user_ok;      /* the broker's own user */
    BOOL  packaged;
    WCHAR full_name[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR family[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR app_id[WEX_RECORD_APP_ID_MAX + 1];
};

/* The token's package context: TRUE with the names filled or a desktop program (packaged FALSE); FALSE when the query
 * fails otherwise or answers something malformed, which refuses the caller. */
static BOOL read_package( HANDLE token, struct identity *id )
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

static BOOL read_identity( HANDLE token, struct identity *id )
{
    DWORD len;
    SID *sid;

    memset( id, 0, sizeof(*id) );
    id->session = ~0u;
    if (!(sid = token_user_sid( token ))) return FALSE;
    id->user_ok = EqualSid( sid, own_sid );
    free( sid );
    if (!GetTokenInformation( token, TokenSessionId, &id->session, sizeof(id->session), &len )) return FALSE;
    return read_package( token, id );
}

/* The client's token as the Wine server recorded it when the pipe was opened (B147: bound to the connection, kept
 * after the client ends), through impersonation. NULL when the client opened anonymously or impersonation fails. */
static HANDLE client_token( HANDLE pipe )
{
    HANDLE token = NULL;

    if (!ImpersonateNamedPipeClient( pipe )) return NULL;
    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token )) token = NULL;
    if (!RevertToSelf())
    {
        /* never go on as the client */
        ERR( "RevertToSelf failed: %lu\n", GetLastError() );
        ExitProcess( 1 );
    }
    return token;
}

/* the primary token of the pipe's client process (by the process id the server recorded), or NULL */
static HANDLE client_process_token( HANDLE pipe, ULONG *pid )
{
    HANDLE process, token = NULL;

    *pid = 0;
    if (!GetNamedPipeClientProcessId( pipe, pid ) || !*pid) return NULL;
    /* the query right, not only the limited one: with elevation enforced WineExplorer's server gives a process's
     * token only to a handle with PROCESS_QUERY_INFORMATION (server/token.c, open_token) */
    if (!(process = OpenProcess( PROCESS_QUERY_INFORMATION, FALSE, *pid ))) return NULL;
    if (!OpenProcessToken( process, TOKEN_QUERY, &token )) token = NULL;
    CloseHandle( process );
    return token;
}

/* Who opened the pipe (§2). The identity is the client's token the server recorded at open, read by impersonation.
 * Two server rules bind it: a thread token is always an impersonation token (B257: a primary token is refused, as on
 * Windows), so the recorded token is never a primary token whose pending package an image check could settle later,
 * and a pending package context never reaches an impersonation duplicate (B254). The client process's own token,
 * found by the recorded process id, is the cross-check, as defence in depth: user, session, package full name and
 * application id must be the same in both. (Before B257 it was the guard against a pending package on a primary
 * token used as the thread token to open the pipe and then settled by CreateProcessAsUser of the package's image;
 * brokertest's token_swap case.) A process id that was reused can only make the two differ, so a race refuses the
 * caller and never gives it another identity. Nothing the client says about itself counts. FALSE refuses the
 * caller. */
static BOOL identify_caller( HANDLE pipe, struct client *client )
{
    struct identity bound, process;
    HANDLE token;
    ULONG pid;
    BOOL ok;

    if (!(token = client_token( pipe )))
    {
        WARN( "the client's token cannot be read (anonymous open?): refused\n" );
        return FALSE;
    }
    ok = read_identity( token, &bound );
    CloseHandle( token );
    if (!ok || !bound.user_ok || bound.session != own_session)
    {
        WARN( "a caller of another user or session (session %lu, own %lu): refused\n", bound.session, own_session );
        return FALSE;
    }
    if (!(token = client_process_token( pipe, &pid )))
    {
        WARN( "pid %#lx: the process token cannot be read: refused\n", pid );
        return FALSE;
    }
    ok = read_identity( token, &process );
    CloseHandle( token );
    if (!ok || !process.user_ok || process.session != bound.session || process.packaged != bound.packaged ||
        (bound.packaged && (wcscmp( process.full_name, bound.full_name ) || wcscmp( process.app_id, bound.app_id ))))
    {
        WARN( "pid %#lx: the process's token does not match the connection's: refused\n", pid );
        return FALSE;
    }
    /* the process the client was counted against at connect (D1) */
    if (pid != client->pid)
    {
        WARN( "pid %#lx: not the process that connected (%#lx): refused\n", pid, client->pid );
        return FALSE;
    }
    client->packaged = bound.packaged;
    if (bound.packaged)
    {
        wcscpy( client->full_name, bound.full_name );
        wcscpy( client->family, bound.family );
        wcscpy( client->app_id, bound.app_id );
    }
    return TRUE;
}

static BOOL valid_header( const struct appservice_header *hdr, DWORD size )
{
    return size >= sizeof(*hdr) && hdr->magic == APPSERVICE_MAGIC && hdr->version == APPSERVICE_VERSION &&
           hdr->size == size && !hdr->reserved;
}

static DWORD WINAPI client_thread( void *arg )
{
    struct client *client;
    HANDLE pipe = arg, event;
    BOOL identified = FALSE;
    BYTE *buffer;
    DWORD size;

    client = calloc( 1, sizeof(*client) );
    buffer = malloc( APPSERVICE_PIPE_MESSAGE );
    event = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (!client || !buffer || !event) goto done;
    client->pipe = pipe;
    list_init( &client->queue );
    if (!(client->wake = CreateEventW( NULL, FALSE, FALSE, NULL )) ||
        !(client->stop = CreateEventW( NULL, TRUE, FALSE, NULL )))
        goto done;
    if (!(client->writer = CreateThread( NULL, 0, writer_thread, client, 0, NULL ))) goto done;
    EnterCriticalSection( &broker_cs );
    list_add_tail( &clients, &client->entry );
    LeaveCriticalSection( &broker_cs );

    /* D1: the pipe counts against its client process (the id the server recorded at connect) before it may send
     * anything, so one process's silent pipes hold at most BROKER_PIPES_PER_PROCESS of the BROKER_MAX_CLIENTS slots;
     * a process over that gets its pipe closed at once */
    if (!GetNamedPipeClientProcessId( pipe, &client->pid ) || !client->pid || !relay_client_attach( client ))
        goto gone;

    /* a message larger than APPSERVICE_PIPE_MESSAGE (ERROR_MORE_DATA) ends the client; so does its stop event, set
     * when the relay ends it (a queue over its cap, R3), and a first message that does not come within
     * BROKER_FIRST_MESSAGE_MS (ERROR_TIMEOUT, D1) */
    while (!wex_pipe_io_until( pipe, FALSE, buffer, APPSERVICE_PIPE_MESSAGE, &size, event,
                               identified ? INFINITE : BROKER_FIRST_MESSAGE_MS, client->stop ) &&
           !client->overflowed)
    {
        const struct appservice_header *hdr = (const struct appservice_header *)buffer;

        /* the opener is known once the server has seen it write */
        if (!identified)
        {
            if (!identify_caller( pipe, client ))
            {
                WARN( "a caller of another user or session was refused\n" );
                break;
            }
            /* G2: its sender group; a family over its identified pipes is refused here */
            if (!relay_client_identified( client )) break;
            identified = TRUE;
            TRACE( "pid %lu: %s\n", client->pid, client->packaged ?
                   wine_dbg_sprintf( "%s!%s", debugstr_w( client->family ), debugstr_w( client->app_id ) ) :
                   "desktop program" );
        }
        if (!valid_header( hdr, size ))
        {
            WARN( "pid %lu sent a malformed message\n", client->pid );
            break;
        }
        relay_client_message( client, hdr, buffer + sizeof(*hdr), size - sizeof(*hdr) );
    }
gone:
    EnterCriticalSection( &broker_cs );
    list_remove( &client->entry );
    LeaveCriticalSection( &broker_cs );
    relay_client_gone( client );
    WaitForSingleObject( client->writer, INFINITE );

done:
    if (client)
    {
        if (client->writer) CloseHandle( client->writer );
        if (client->wake) CloseHandle( client->wake );
        if (client->stop) CloseHandle( client->stop );
        free( client );
    }
    if (event) CloseHandle( event );
    free( buffer );
    DisconnectNamedPipe( pipe );
    CloseHandle( pipe );
    InterlockedDecrement( &active_clients );
    ReleaseSemaphore( client_slots, 1, NULL );
    return 0;
}

static DWORD WINAPI timer_thread( void *arg )
{
    for (;;)
    {
        Sleep( 500 );
        relay_timer();
    }
    return 0;
}

int __cdecl wmain( int argc, WCHAR *argv[] )
{
    WCHAR name[256], sddl[384], *sid_string;
    OVERLAPPED ov = {0};
    HANDLE token, pipe, thread;
    DWORD wait;
    BOOL first = TRUE;

    if (!ProcessIdToSessionId( GetCurrentProcessId(), &own_session ) || !own_session)
    {
        ERR( "the app-service broker does not run in session 0\n" );
        return 1;
    }
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return 1;
    /* started with an AppContainer, restricted or low token (by a sandboxed client's own CreateProcess, say), the
     * broker would serve with that token; elevated, it would serve the user's programs with an administrator's: it
     * does not run at all. The same rule as the client end's before it starts the broker. */
    if (!wex_token_is_ordinary_unelevated( token ))
    {
        ERR( "the app-service broker runs with an ordinary, unelevated token only\n" );
        CloseHandle( token );
        return 1;
    }
    own_sid = token_user_sid( token );
    CloseHandle( token );
    if (!own_sid || !ConvertSidToStringSidW( own_sid, &sid_string )) return 1;
    swprintf( name, ARRAY_SIZE(name), L"%s%s-%lu", APPSERVICE_PIPE_PREFIX, sid_string, own_session );
    /* The user and AppContainers: read, write data and attributes, never FILE_CREATE_PIPE_INSTANCE (0x12018b). The
     * Wine server lets the creator add instances to such a pipe and refuses every other process, so this descriptor
     * is the one-broker guard: a second broker's create fails below. The OWNER RIGHTS ACE takes the owner's implicit
     * READ_CONTROL and WRITE_DAC away, so that no process of the user can open the pipe and grant itself the right.
     * A low label, so that AppContainer processes may write. */
    swprintf( sddl, ARRAY_SIZE(sddl), L"D:P(A;;0x12018b;;;OW)(A;;0x12018b;;;%s)(A;;0x12018b;;;AC)S:(ML;;NW;;;LW)",
              sid_string );
    LocalFree( sid_string );
    if (!(ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL ))) return 1;
    /* AppContainer clients check the server with wex_pipe_server_is */
    wex_pipe_grant_appcontainers();
    if (!(client_slots = CreateSemaphoreW( NULL, BROKER_MAX_CLIENTS, BROKER_MAX_CLIENTS, NULL ))) return 1;
    if (!(thread = CreateThread( NULL, 0, timer_thread, NULL, 0, NULL ))) return 1;
    CloseHandle( thread );

    for (;;)
    {
        /* a pipe instance only with a free slot: the clients' threads and pipes are bounded (C2); every client
         * holds its slot until its thread ends, so while none is free the broker is not idle */
        while (WaitForSingleObject( client_slots, BROKER_IDLE_MS ) == WAIT_TIMEOUT) continue;
        if ((pipe = wex_pipe_create( name, sddl, first, APPSERVICE_PIPE_MESSAGE )) == INVALID_HANDLE_VALUE)
        {
            if (first)
            {
                ERR( "the pipe %s is held by another process (error %lu): this broker exits\n",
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
                while ((wait = WaitForSingleObject( ov.hEvent, BROKER_IDLE_MS )) == WAIT_TIMEOUT)
                    if (!active_clients) return 0;
                if (wait != WAIT_OBJECT_0)
                {
                    CloseHandle( pipe );
                    ReleaseSemaphore( client_slots, 1, NULL );
                    continue;
                }
            }
            else if (GetLastError() != ERROR_PIPE_CONNECTED)
            {
                CloseHandle( pipe );
                ReleaseSemaphore( client_slots, 1, NULL );
                continue;
            }
        }
        InterlockedIncrement( &active_clients );
        if (!(thread = CreateThread( NULL, 0, client_thread, pipe, 0, NULL )))
        {
            InterlockedDecrement( &active_clients );
            DisconnectNamedPipe( pipe );
            CloseHandle( pipe );
            ReleaseSemaphore( client_slots, 1, NULL );
            continue;
        }
        CloseHandle( thread );
    }
}
