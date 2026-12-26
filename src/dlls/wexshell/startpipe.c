/*
 * WineExplorer Desktop Environment - startpipe.c
 * What the shell starts for other programs of its user: the app-service broker, the token broker, and applications for
 * elevated programs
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

/* The protocol and its reasons are in wine/wex_shell_start.h.
 *
 * Who may ask is decided per request, after the caller is known (wex_caller_identify, the user and session of the shell):
 *   - the app-service broker: every program, a container's and an elevated one too. No parameter comes with it.
 *   - the token broker: every program, elevated or not, that is neither in a container nor restricted: it serves no others.
 *     No parameter either.
 *   - an application: an elevated program that is neither in a container nor restricted, nobody else. An ordinary program
 *     activates by itself; the arguments go from the higher to the lower one, never the other way.
 * Nothing here runs on the taskbar's thread, and nothing waits for it: each connection has a thread, carries one request
 * and one answer and ends. */

#define COBJMACROS
#include <windows.h>
#include <winternl.h>
#include <shobjidl.h>

#include "wine/debug.h"
#include "wine/list.h"
#include "wine/wex_appx_record.h"
#include "wine/wex_pipe.h"
#include "wine/wex_shell_start.h"
#include "wexcaller.h"
#include "startpipe.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexstart);

#define CLIENTS_MAX             16      /* connections at once ... */
#define CLIENTS_PER_PROCESS     6       /* ... of one process ... */
#define ACTIVATIONS_PER_PROCESS 4       /* ... of them, applications being started */
#define REQUEST_MS              3000    /* a program that connects says what it wants, and reads its answer */
#define BROKER_PAUSE_MS         2000    /* starts of the broker, as the session starter has it */
#define RETRY_MS                10000   /* the pipe's name is taken: look again */
#define NO_SCREEN_MS            1500    /* a broker without a screen ends */

struct start_client
{
    struct list entry;          /* in clients */
    HANDLE pipe;
    HANDLE process;             /* held as long as the connection */
    HANDLE event;
    ULONG pid;
    BOOL activates;
};

static CRITICAL_SECTION clients_cs, broker_start_cs;
static struct list clients = LIST_INIT( clients );
static HANDLE client_slots;
static SID *own_sid;
static DWORD own_session;

/* A broker of the session starter, which has no screen, ends (wine/wex_shell_start.h). The event goes with it. Any program can hold
 * an event of that name, and a broker may hang: the wait is much shorter than the client's, and there is none any more once it was in
 * vain, until the event has been gone. In broker_start_cs. */
static void end_broker_without_screen(void)
{
    static BOOL in_vain;
    DWORD start = GetTickCount();
    HANDLE event;

    while ((event = OpenEventW( EVENT_MODIFY_STATE, FALSE, WEX_SHELL_START_NO_SCREEN_EVENT )))
    {
        SetEvent( event );
        CloseHandle( event );
        if (in_vain) return;
        if (GetTickCount() - start >= NO_SCREEN_MS)
        {
            WARN( "an app-service broker without a screen does not end, or another program has its event\n" );
            in_vain = TRUE;
            return;
        }
        Sleep( 20 );
    }
    in_vain = FALSE;
}

/* the brokers the shell starts: a fixed list, never a name from a program. In broker_start_cs. */
static struct broker
{
    const WCHAR *image;     /* in system32 */
    HANDLE process;
    DWORD started;          /* when, or 0 */
} app_service_broker = { L"appservicebroker.exe" }, token_broker = { L"tokenbroker.exe" };

static HRESULT start_broker( struct broker *broker )
{
    PROCESS_INFORMATION pi;
    STARTUPINFOW si = { sizeof(si) };
    WCHAR dir[MAX_PATH], path[MAX_PATH];
    HRESULT hr = S_OK;
    UINT len;

    if (!(len = GetSystemDirectoryW( dir, ARRAY_SIZE(dir) )) || len + 24 > ARRAY_SIZE(path)) return E_FAIL;
    swprintf( path, ARRAY_SIZE(path), L"%s\\%s", dir, broker->image );

    EnterCriticalSection( &broker_start_cs );
    if (broker == &app_service_broker) end_broker_without_screen();
    if (broker->process && WaitForSingleObject( broker->process, 0 ) != WAIT_TIMEOUT)
    {
        CloseHandle( broker->process );
        broker->process = NULL;
    }
    /* One that was started a moment ago counts as running, also when it has ended already: another broker serves the pipe. */
    if (!broker->process && (!broker->started || GetTickCount() - broker->started >= BROKER_PAUSE_MS))
    {
        /* the shell's environment, no arguments, no handles */
        if (CreateProcessW( path, NULL, NULL, NULL, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, NULL, dir, &si, &pi ))
        {
            TRACE( "%s is pid %lu\n", debugstr_w( broker->image ), pi.dwProcessId );
            CloseHandle( pi.hThread );
            broker->process = pi.hProcess;
            if (!(broker->started = GetTickCount())) broker->started = 1;
        }
        else
        {
            hr = HRESULT_FROM_WIN32( GetLastError() );
            WARN( "cannot start %s: %#lx\n", debugstr_w( broker->image ), hr );
        }
    }
    LeaveCriticalSection( &broker_start_cs );
    return hr;
}

/* Family!ApplicationId, by the grammar of the package records */
static BOOL valid_application( const WCHAR *id, UINT len )
{
    struct wex_record_field app;
    UINT i;

    for (i = 0; i < len && id[i] != '!'; i++) if (!wex_record_name_char( id[i] ) && id[i] != '_') return FALSE;
    if (!i || i + 1 >= len) return FALSE;
    app.str = id + i + 1;
    app.len = len - i - 1;
    return wex_record_valid_app_id( &app );
}

/* at most ACTIVATIONS_PER_PROCESS of a process at once */
static BOOL activation_begins( struct start_client *client )
{
    struct start_client *other;
    UINT count = 0;

    EnterCriticalSection( &clients_cs );
    LIST_FOR_EACH_ENTRY( other, &clients, struct start_client, entry )
        if (other->pid == client->pid && other->activates) count++;
    client->activates = count < ACTIVATIONS_PER_PROCESS;
    LeaveCriticalSection( &clients_cs );
    return client->activates;
}

static HRESULT start_application( const WCHAR *text, UINT id_len, UINT len, UINT32 *pid )
{
    IApplicationActivationManager *manager;
    WCHAR *id, *arguments;
    DWORD process = 0;
    HRESULT hr;
    UINT i;

    for (i = 0; i < len; i++) if (!text[i]) return E_INVALIDARG;    /* it would cut a text short */
    if (id_len > WEX_SHELL_START_ID_MAX || !valid_application( text, id_len )) return E_INVALIDARG;
    if (!(id = malloc( (len + 2) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    memcpy( id, text, id_len * sizeof(WCHAR) );
    id[id_len] = 0;
    arguments = id + id_len + 1;
    memcpy( arguments, text + id_len, (len - id_len) * sizeof(WCHAR) );
    arguments[len - id_len] = 0;

    if (SUCCEEDED(hr = CoInitializeEx( NULL, COINIT_MULTITHREADED )))
    {
        hr = CoCreateInstance( &CLSID_ApplicationActivationManager, NULL, CLSCTX_INPROC_SERVER,
                               &IID_IApplicationActivationManager, (void **)&manager );
        if (SUCCEEDED(hr))
        {
            hr = IApplicationActivationManager_ActivateApplication( manager, id, arguments[0] ? arguments : NULL, AO_NONE, &process );
            IApplicationActivationManager_Release( manager );
        }
        CoUninitialize();
    }
    TRACE( "%s for an elevated program: %#lx, pid %lu\n", debugstr_w( id ), hr, process );
    free( id );
    if (SUCCEEDED(hr)) *pid = process;
    return hr;
}

/* FALSE: malformed, no answer */
static BOOL handle_request( struct start_client *client, const struct wex_caller *caller,
                            const struct wex_shell_start_request *request, DWORD size, struct wex_shell_start_answer *answer )
{
    UINT len;

    if (size < sizeof(*request) || request->magic != WEX_SHELL_START_MAGIC || request->version != WEX_SHELL_START_VERSION ||
        request->size != size || ((size - sizeof(*request)) & 1)) return FALSE;
    len = (size - sizeof(*request)) / sizeof(WCHAR);
    if (request->id_len > len) return FALSE;

    answer->magic = WEX_SHELL_START_MAGIC;
    answer->version = WEX_SHELL_START_VERSION;
    answer->kind = request->kind;
    answer->size = sizeof(*answer);
    answer->pid = 0;
    switch (request->kind)
    {
    case WEX_SHELL_START_BROKER:
        answer->hr = len ? E_INVALIDARG : start_broker( &app_service_broker );
        return TRUE;
    case WEX_SHELL_START_TOKEN_BROKER:
        if (caller->ordinary) answer->hr = len ? E_INVALIDARG : start_broker( &token_broker );
        else
        {
            WARN( "pid %lu is in a container or restricted: no token broker for it\n", client->pid );
            answer->hr = E_ACCESSDENIED;
        }
        return TRUE;
    case WEX_SHELL_START_APPLICATION:
        if (!caller->elevated || !caller->ordinary)
        {
            WARN( "pid %lu is no elevated program: it activates by itself\n", client->pid );
            answer->hr = E_ACCESSDENIED;
        }
        else if (!activation_begins( client ))
        {
            WARN( "pid %lu has %u applications being started already\n", client->pid, ACTIVATIONS_PER_PROCESS );
            answer->hr = E_ACCESSDENIED;
        }
        else answer->hr = start_application( (const WCHAR *)(request + 1), request->id_len, len, &answer->pid );
        return TRUE;
    }
    return FALSE;
}

static void client_serve( struct start_client *client )
{
    struct wex_shell_start_answer answer;
    enum wex_caller_refusal refusal;
    struct wex_caller caller;
    BYTE *buffer;
    DWORD size;

    if (!(buffer = malloc( WEX_SHELL_START_MESSAGE ))) return;
    /* the opener is known once the server has seen it write; a message over the buffer (ERROR_MORE_DATA) ends it, too */
    if (!wex_pipe_io( client->pipe, FALSE, buffer, WEX_SHELL_START_MESSAGE, &size, client->event, REQUEST_MS ))
    {
        if ((refusal = wex_caller_identify( client->pipe, client->process, own_sid, own_session, TRUE, &caller )))
            WARN( "pid %lu: refused: %s\n", client->pid, wex_caller_refusal_text( refusal ) );
        else if (!handle_request( client, &caller, (const struct wex_shell_start_request *)buffer, size, &answer ))
            WARN( "pid %lu sent a malformed message\n", client->pid );
        /* then the program closes its end; until then, not for ever, the answer has to stay in the pipe */
        else if (!wex_pipe_io( client->pipe, TRUE, &answer, sizeof(answer), &size, client->event, REQUEST_MS ))
            wex_pipe_io( client->pipe, FALSE, buffer, WEX_SHELL_START_MESSAGE, &size, client->event, REQUEST_MS );
    }
    free( buffer );
}

/* in the list, unless its process has enough connections already */
static BOOL client_attach( struct start_client *client )
{
    struct start_client *other;
    UINT count = 0;

    EnterCriticalSection( &clients_cs );
    LIST_FOR_EACH_ENTRY( other, &clients, struct start_client, entry ) if (other->pid == client->pid) count++;
    if (count < CLIENTS_PER_PROCESS) list_add_tail( &clients, &client->entry );
    LeaveCriticalSection( &clients_cs );
    if (count >= CLIENTS_PER_PROCESS) WARN( "pid %lu has %u connections already\n", client->pid, count );
    return count < CLIENTS_PER_PROCESS;
}

static DWORD WINAPI client_thread( void *arg )
{
    struct wex_caller_pipe *connection = arg;
    struct start_client client = { .pipe = connection->pipe };

    SetThreadDescription( GetCurrentThread(), L"wex_start_client" );
    client.process = wex_caller_open_process( connection, &client.pid );
    free( connection );
    if ((client.event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        if (client.process && client_attach( &client ))
        {
            client_serve( &client );
            EnterCriticalSection( &clients_cs );
            list_remove( &client.entry );
            LeaveCriticalSection( &clients_cs );
        }
        CloseHandle( client.event );
    }
    if (client.process) CloseHandle( client.process );
    DisconnectNamedPipe( client.pipe );
    CloseHandle( client.pipe );
    ReleaseSemaphore( client_slots, 1, NULL );
    return 0;
}

/* Waits for programs. An instance of the pipe exists at every moment, so that nobody else can take the name: the next one
 * is made before the connected one is given away (as toastpipe.c). */
static DWORD WINAPI listen_thread( void *arg )
{
    WCHAR name[256], sddl[384], *sid;
    HANDLE pipe = INVALID_HANDLE_VALUE, connected, thread;
    struct wex_caller_pipe *connection;
    OVERLAPPED ov = { 0 };
    BOOL told = FALSE, first = TRUE, ok;
    DWORD done;

    SetThreadDescription( GetCurrentThread(), L"wex_start_listen" );
    if (!wex_shell_start_pipe_name( name, ARRAY_SIZE(name) ) || !ConvertSidToStringSidW( own_sid, &sid )) return 1;
    ok = wex_pipe_user_sddl( sid, TRUE, sddl, ARRAY_SIZE(sddl) );
    LocalFree( sid );
    if (!ok || !(ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL ))) return 1;

    for (;;)
    {
        while (pipe == INVALID_HANDLE_VALUE)
        {
            pipe = wex_pipe_create( name, sddl, TRUE, WEX_SHELL_START_MESSAGE );
            if (pipe != INVALID_HANDLE_VALUE) break;
            if (!told) ERR( "the pipe %s cannot be made (error %lu): nothing is started for other programs until it can\n",
                            debugstr_w( name ), GetLastError() );
            told = TRUE;
            Sleep( RETRY_MS );
        }
        /* The pipe is there, so a broker without a screen that starts from now on finds it: now those from before. Nobody waits
         * for it here: a program that connects meanwhile is served right after. */
        if (first)
        {
            EnterCriticalSection( &broker_start_cs );
            end_broker_without_screen();
            LeaveCriticalSection( &broker_start_cs );
            first = FALSE;
        }
        WaitForSingleObject( client_slots, INFINITE );
        ResetEvent( ov.hEvent );
        if (!ConnectNamedPipe( pipe, &ov ) && GetLastError() != ERROR_PIPE_CONNECTED &&
            (GetLastError() != ERROR_IO_PENDING || !GetOverlappedResult( pipe, &ov, &done, TRUE )))
        {
            /* the program is gone again: the same instance waits for the next */
            DisconnectNamedPipe( pipe );
            ReleaseSemaphore( client_slots, 1, NULL );
            continue;
        }
        connected = pipe;
        connection = wex_caller_connected( connected );
        pipe = wex_pipe_create( name, sddl, FALSE, WEX_SHELL_START_MESSAGE );
        if (!connection || !(thread = CreateThread( NULL, 0, client_thread, connection, 0, NULL )))
        {
            free( connection );
            DisconnectNamedPipe( connected );
            CloseHandle( connected );
            ReleaseSemaphore( client_slots, 1, NULL );
        }
        else CloseHandle( thread );
    }
}

/* After toast_pipe_start, which lets programs in containers look at this process (wex_pipe_grant_appcontainers). */
void start_pipe_start(void)
{
    HANDLE token, thread;
    BOOL ordinary;

    if (own_sid) return;
    if (!ProcessIdToSessionId( GetCurrentProcessId(), &own_session ) || !own_session) return;
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return;
    /* An administrator's session in Safe Mode is elevated as a whole: what this shell started would be, too, and its own
     * activation would come back to this pipe. */
    if ((ordinary = wex_token_is_ordinary_unelevated( token ))) own_sid = wex_caller_token_sid( token );
    CloseHandle( token );
    if (!ordinary)
    {
        WARN( "this shell is elevated or restricted: it starts nothing for other programs\n" );
        return;
    }
    if (!own_sid) return;
    if (!(client_slots = CreateSemaphoreW( NULL, CLIENTS_MAX, CLIENTS_MAX, NULL ))) return;
    InitializeCriticalSection( &clients_cs );
    InitializeCriticalSection( &broker_start_cs );
    if ((thread = CreateThread( NULL, 0, listen_thread, NULL, 0, NULL ))) CloseHandle( thread );
}
