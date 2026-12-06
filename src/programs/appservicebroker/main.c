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
 *  - The pipe is APPSERVICE_PIPE_PREFIX, the user's SID, "-" and the session. Its descriptor admits the user and
 *    AppContainers (ALL APPLICATION PACKAGES, read and write but never a new pipe instance), with a low mandatory
 *    label so that AppContainer processes can write. One broker per user and session: a named mutex only the user
 *    may open (Wine ignores FILE_FLAG_FIRST_PIPE_INSTANCE, which the first instance still asks for).
 *  - A caller is the pipe's client process as the Wine server recorded it (GetNamedPipeClientProcessId): its token's user
 *    and session must be the broker's, and the token must still be the process's own. Its package and application
 *    come from that token (TokenWinePackage), never from a message.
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

/* the caller's package context: TRUE with the names filled, or FALSE for a desktop program */
static BOOL read_package( HANDLE token, struct client *client )
{
    WINE_TOKEN_PACKAGE_INFORMATION *info;
    const WCHAR *str;
    ULONG size = 0;
    NTSTATUS status;
    BOOL ret = FALSE;

    status = NtQueryInformationToken( token, TokenWinePackage, NULL, 0, &size );
    if (status != STATUS_BUFFER_TOO_SMALL || !size || !(info = malloc( size ))) return FALSE;
    if (!NtQueryInformationToken( token, TokenWinePackage, info, size, &size ) &&
        info->full_name_len && info->full_name_len / sizeof(WCHAR) <= WEX_RECORD_FULL_NAME_MAX &&
        info->family_name_len && info->family_name_len / sizeof(WCHAR) <= WEX_RECORD_FULL_NAME_MAX &&
        info->app_id_len && info->app_id_len / sizeof(WCHAR) <= WEX_RECORD_APP_ID_MAX &&
        (SIZE_T)info->full_name_len + info->family_name_len + info->app_id_len <=
            size - offsetof( WINE_TOKEN_PACKAGE_INFORMATION, data ))
    {
        str = info->data;
        memcpy( client->full_name, str, info->full_name_len );
        client->full_name[info->full_name_len / sizeof(WCHAR)] = 0;
        str += info->full_name_len / sizeof(WCHAR);
        memcpy( client->family, str, info->family_name_len );
        client->family[info->family_name_len / sizeof(WCHAR)] = 0;
        str += info->family_name_len / sizeof(WCHAR);
        memcpy( client->app_id, str, info->app_id_len );
        client->app_id[info->app_id_len / sizeof(WCHAR)] = 0;
        ret = TRUE;
    }
    free( info );
    return ret;
}

/* Who opened the pipe: the client process the Wine server recorded for the connection (fixed for its life), and
 * that process's primary token, as the token broker does. NtQueryWexPipeCallerBindingEx would be stronger, but the
 * server answers it for session 0's system role only. Nothing the client says about itself counts. FALSE refuses
 * the caller. */
static BOOL identify_caller( HANDLE pipe, struct client *client )
{
    DWORD session = ~0u, len;
    HANDLE process, token;
    ULONG pid = 0;
    BOOL ok = FALSE;
    SID *sid;

    if (!GetNamedPipeClientProcessId( pipe, &pid ) || !pid) return FALSE;
    /* the query right, not only the limited one: with elevation enforced WineExplorer's server gives a process's
     * token only to a handle with PROCESS_QUERY_INFORMATION (server/token.c, open_token) */
    if (!(process = OpenProcess( PROCESS_QUERY_INFORMATION, FALSE, pid ))) return FALSE;
    if (!OpenProcessToken( process, TOKEN_QUERY, &token ))
    {
        CloseHandle( process );
        return FALSE;
    }
    CloseHandle( process );
    if ((sid = token_user_sid( token )))
    {
        ok = EqualSid( sid, own_sid ) &&
             GetTokenInformation( token, TokenSessionId, &session, sizeof(session), &len ) &&
             session == own_session;
        free( sid );
    }
    if (ok)
    {
        client->pid = pid;
        client->packaged = read_package( token, client );
    }
    else WARN( "pid %#lx refused (session %lu, own %lu)\n", pid, session, own_session );
    CloseHandle( token );
    return ok;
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

    /* a message larger than APPSERVICE_PIPE_MESSAGE (ERROR_MORE_DATA) ends the client */
    while (!wex_pipe_io( pipe, FALSE, buffer, APPSERVICE_PIPE_MESSAGE, &size, event, INFINITE ))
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

/* the single-instance mutex, or NULL when another broker of this user and session holds it */
static HANDLE create_guard( const WCHAR *name, const WCHAR *sddl )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    HANDLE mutex;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL ))
        return NULL;
    mutex = CreateMutexW( &sa, FALSE, name );
    LocalFree( sa.lpSecurityDescriptor );
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle( mutex );
        mutex = NULL;
    }
    if (!mutex) TRACE( "another broker serves this user and session: this one exits\n" );
    return mutex;
}

int __cdecl wmain( int argc, WCHAR *argv[] )
{
    WCHAR name[256], sddl[384], *sid_string;
    OVERLAPPED ov = {0};
    HANDLE token, pipe, thread, instance;
    DWORD wait;
    BOOL first = TRUE;

    if (!ProcessIdToSessionId( GetCurrentProcessId(), &own_session ) || !own_session)
    {
        ERR( "the app-service broker does not run in session 0\n" );
        return 1;
    }
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return 1;
    own_sid = token_user_sid( token );
    CloseHandle( token );
    if (!own_sid || !ConvertSidToStringSidW( own_sid, &sid_string )) return 1;
    /* One broker per user and session. Wine does not implement FILE_FLAG_FIRST_PIPE_INSTANCE (a second
     * CreateNamedPipe only adds an instance), so a named mutex the user alone may open is the guard; the pipe flag
     * stays for Windows-like behaviour once Wine has it. The mutex lives as long as this process. */
    swprintf( name, ARRAY_SIZE(name), L"Local\\WexAppServiceBroker-%s-%lu", sid_string, own_session );
    swprintf( sddl, ARRAY_SIZE(sddl), L"D:P(A;;GA;;;%s)", sid_string );
    if (!(instance = create_guard( name, sddl )))
    {
        LocalFree( sid_string );
        return 0;
    }
    swprintf( name, ARRAY_SIZE(name), L"%s%s-%lu", APPSERVICE_PIPE_PREFIX, sid_string, own_session );
    /* the user: full control; AppContainers: read, write data and attributes, never FILE_CREATE_PIPE_INSTANCE
     * (0x12018b); a low label, so that AppContainer processes may write */
    swprintf( sddl, ARRAY_SIZE(sddl), L"D:P(A;;GA;;;%s)(A;;0x12018b;;;AC)S:(ML;;NW;;;LW)", sid_string );
    LocalFree( sid_string );
    if (!(ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL ))) return 1;
    /* AppContainer clients check the server with wex_pipe_server_is */
    wex_pipe_grant_appcontainers();
    if (!(thread = CreateThread( NULL, 0, timer_thread, NULL, 0, NULL ))) return 1;
    CloseHandle( thread );

    for (;;)
    {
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
                    continue;
                }
            }
            else if (GetLastError() != ERROR_PIPE_CONNECTED)
            {
                CloseHandle( pipe );
                continue;
            }
        }
        InterlockedIncrement( &active_clients );
        if (!(thread = CreateThread( NULL, 0, client_thread, pipe, 0, NULL )))
        {
            InterlockedDecrement( &active_clients );
            DisconnectNamedPipe( pipe );
            CloseHandle( pipe );
            continue;
        }
        CloseHandle( thread );
    }
}
