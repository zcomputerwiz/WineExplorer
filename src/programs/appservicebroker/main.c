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
 *  - A caller is the client's token the Wine server recorded when the pipe was opened, cross-checked at each message
 *    against the token of who wrote it and the client process's own (identify_caller, wexcaller.h): user and session must
 *    be the broker's, package and application the same in all. They never come from a message. An elevated caller is
 *    a program without a package: it may open services, no more.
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
#include "wine/wex_shell_start.h"
#include "wexcaller.h"

WINE_DEFAULT_DEBUG_CHANNEL(appsvcbroker);

static SID *own_sid;
static DWORD own_session;
static LONG active_clients;
static HANDLE client_slots;     /* semaphore: BROKER_MAX_CLIENTS pipe instances and client threads (C2) */

/* Who opened the pipe (§2): wex_caller_identify, for the broker's own user and session. IDENTIFIED: it was before, this is
 * a later message. FALSE refuses the caller. */
static BOOL identify_caller( HANDLE pipe, HANDLE process, struct client *client, BOOL identified )
{
    enum wex_caller_refusal refusal;
    struct wex_caller caller;

    if ((refusal = wex_caller_identify( pipe, process, own_sid, own_session, TRUE, &caller )))
    {
        WARN( "pid %#lx, session %lu (own %lu): %s: refused\n", caller.pid, caller.session, own_session,
              wex_caller_refusal_text( refusal ) );
        return FALSE;
    }
    if (identified)
    {
        /* the opener's identity stays; who writes now may be narrowed, and an elevated or closed token takes the package away */
        if (caller.elevated == client->elevated && caller.packaged == client->packaged && caller.kind == client->kind) return TRUE;
        WARN( "pid %#lx: not the caller that it was: refused\n", caller.pid );
        return FALSE;
    }
    client->ordinary = caller.ordinary;
    client->elevated = caller.elevated;
    client->kind = caller.kind;
    client->packaged = caller.packaged;
    if (caller.packaged)
    {
        wcscpy( client->full_name, caller.full_name );
        wcscpy( client->family, caller.family );
        wcscpy( client->app_id, caller.app_id );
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
    struct wex_caller_pipe *connection = arg;
    struct client *client;
    HANDLE pipe = connection->pipe, process = NULL, event;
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
    if (!(process = wex_caller_open_process( connection, &client->pid )) || !relay_client_attach( client )) goto gone;

    /* a message larger than APPSERVICE_PIPE_MESSAGE (ERROR_MORE_DATA) ends the client; so does its stop event, set
     * when the relay ends it (a queue over its cap, R3), and a first message that does not come within
     * BROKER_FIRST_MESSAGE_MS (ERROR_TIMEOUT, D1) */
    while (!wex_pipe_io_until( pipe, FALSE, buffer, APPSERVICE_PIPE_MESSAGE, &size, event,
                               identified ? INFINITE : BROKER_FIRST_MESSAGE_MS, client->stop ) &&
           !client->overflowed)
    {
        const struct appservice_header *hdr = (const struct appservice_header *)buffer;

        /* who writes is known once the message was read, and may be another one each time */
        if (!identify_caller( pipe, process, client, identified )) break;
        if (!identified)
        {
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
    if (process) CloseHandle( process );
    free( buffer );
    free( connection );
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
        if (!relay_timer()) WaitForSingleObject( timer_wake, INFINITE );
    }
    return 0;
}

/* the shell is there now: it starts a broker that has its screen (wine/wex_shell_start.h) */
static DWORD WINAPI no_screen_thread( void *arg )
{
    WaitForSingleObject( arg, INFINITE );
    TRACE( "this broker has no screen and the shell has come: it ends\n" );
    ExitProcess( 0 );
}

/* A broker of the session starter. FALSE when the shell has started another one, or has one. */
static BOOL serve_without_screen(void)
{
    HANDLE event, thread;
    BOOL found;
    HRESULT hr;

    if (!(event = CreateEventW( NULL, TRUE, FALSE, WEX_SHELL_START_NO_SCREEN_EVENT ))) return TRUE;
    if (!(thread = CreateThread( NULL, 0, no_screen_thread, event, 0, NULL ))) return TRUE;
    CloseHandle( thread );
    hr = wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, 10000, NULL, &found );
    TRACE( "shell %d, %#lx\n", found, hr );
    return !found || FAILED(hr);
}

/* No client for BROKER_IDLE_MS: TRUE when the broker may end. A client may have opened the pipe while the wait timed out
 * (B433): the pending connect is cancelled, and if it had completed first, that client is served (FALSE; ov's event is
 * set). A client opening in the moment between this check and the end finds the pipe closed, as one that comes after
 * the end; the client module then starts a new broker at its next open. */
static BOOL idle_end( HANDLE pipe, OVERLAPPED *ov )
{
    DWORD size;

    CancelIoEx( pipe, ov );
    if (GetOverlappedResult( pipe, ov, &size, TRUE ) || GetLastError() != ERROR_OPERATION_ABORTED)
    {
        TRACE( "a client came as the idle time ended: it is served\n" );
        return FALSE;
    }
    TRACE( "no client for %d ms: the broker ends\n", BROKER_IDLE_MS );
    CloseHandle( pipe );
    return TRUE;
}

int __cdecl wmain( int argc, WCHAR *argv[] )
{
    WCHAR name[256], sddl[384], *sid_string;
    OVERLAPPED ov = {0};
    struct wex_caller_pipe *connection;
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
    own_sid = wex_caller_token_sid( token );
    CloseHandle( token );
    if (!own_sid || !ConvertSidToStringSidW( own_sid, &sid_string )) return 1;
    if (GetEnvironmentVariableW( L"WEX_NO_SCREEN", NULL, 0 ) && !serve_without_screen()) return 0;
    swprintf( name, ARRAY_SIZE(name), L"%s%s-%lu", APPSERVICE_PIPE_PREFIX, sid_string, own_session );
    /* The Wine server lets the creator add instances to such a pipe and refuses every other process, so this descriptor
     * is the one-broker guard: a second broker's create fails below. */
    if (!wex_pipe_user_sddl( sid_string, TRUE, sddl, ARRAY_SIZE(sddl) )) return 1;
    LocalFree( sid_string );
    if (!(ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL ))) return 1;
    /* AppContainer clients check the server with wex_pipe_server_is */
    wex_pipe_grant_appcontainers();
    if (!(client_slots = CreateSemaphoreW( NULL, BROKER_MAX_CLIENTS, BROKER_MAX_CLIENTS, NULL ))) return 1;
    if (!(timer_wake = CreateEventW( NULL, FALSE, FALSE, NULL ))) return 1;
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
                    if (!active_clients && idle_end( pipe, &ov )) return 0;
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
        if (!(connection = wex_caller_connected( pipe )) || !(thread = CreateThread( NULL, 0, client_thread, connection, 0, NULL )))
        {
            free( connection );
            InterlockedDecrement( &active_clients );
            DisconnectNamedPipe( pipe );
            CloseHandle( pipe );
            ReleaseSemaphore( client_slots, 1, NULL );
            continue;
        }
        CloseHandle( thread );
    }
}
