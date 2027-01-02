/*
 * WineExplorer app-service broker: activations of view applications (docs/uwp/DESIGN_PROTOCOL_ACTIVATION.md)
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

/*
 * ACTIVATE (wine/appservice_broker.h): a program opens a link with a packaged view application.
 *
 *  - Who asks comes from the pipe (identify_caller). Only an ordinary program of the user is served: this broker is one itself and can
 *    protect nothing above it, and a container or a restricted program must not reach an application through it.
 *  - The broker starts the application, not the caller: a packaged caller's token cannot get another package. It keeps the handle of
 *    the process it started, so the process id that LISTEN is compared with cannot be used again.
 *  - A request is given to one process, once: the running process of the application that listens, or the one started for it.
 *    Requests that come while the application starts wait for that process.
 *  - What the request carries is checked for its form only and never logged; links carry sign-in codes.
 */

#include "broker.h"

#include "winerror.h"

#include "wine/debug.h"
#include "wine/wex_activation.h"
#include "wine/wex_link.h"

WINE_DEFAULT_DEBUG_CHANNEL(appsvcbroker);

#define ACTIVATION_REQUESTS_MAX     16      /* at once, all callers; APPSERVICE_LAUNCHES_MAX of each caller process */
#define ACTIVATION_RECEIVE_MS       10000   /* a request is sent whole within this */
#define ACTIVATION_START_MS         60000   /* the application asks for it within this after it was started */
#define ACTIVATION_ANSWER_MS        30000   /* the application takes it within this after it was sent */

struct app_start
{
    struct list entry;
    WCHAR       aumid[APPSERVICE_ACTIVATION_ID_MAX + 1];
    HANDLE      process;        /* NULL while it is being created */
    ULONG       pid;
};

struct activation
{
    struct list    entry;
    struct client *caller;      /* NULL once it is gone: the answer is dropped */
    ULONG          caller_pid;
    UINT32         request_id;
    WCHAR          family[WEX_RECORD_FULL_NAME_MAX + 1];        /* the caller's package, empty for a desktop program */
    UINT32         id;          /* toward the application */
    BYTE          *data;        /* struct appservice_activation and the strings; its bytes count in total_queued */
    UINT32         total, got;
    BOOL           complete;
    WCHAR          aumid[APPSERVICE_ACTIVATION_ID_MAX + 1];
    struct client *target;      /* the application it was sent to */
    ULONG          pid;
    struct app_start *start;    /* the start it waits for */
    DWORD          deadline;
};

static struct list activations = LIST_INIT( activations );   /* broker_cs */
static struct list starts = LIST_INIT( starts );             /* broker_cs */
static UINT32 next_activation = 1;

static void free_activation( struct activation *activation )
{
    list_remove( &activation->entry );
    total_queued -= activation->total;
    free( activation->data );
    free( activation );
}

/* the answer to the caller, and the end of the request */
static void finish( struct activation *activation, HRESULT hr )
{
    TRACE( "activation %u of %s for pid %lu: %#lx\n", activation->id, debugstr_w( activation->aumid ), activation->caller_pid, hr );
    if (activation->caller)
        relay_send( activation->caller, APPSERVICE_ACTIVATED, 0, activation->request_id, hr, 0, SUCCEEDED(hr) ? activation->pid : 0,
                    NULL, 0 );
    free_activation( activation );
}

static BOOL is_application( const struct client *client, const WCHAR *aumid )
{
    size_t len = wcslen( client->family );

    return !wcsnicmp( aumid, client->family, len ) && aumid[len] == '!' && !wcsicmp( aumid + len + 1, client->app_id );
}

/* to the application: the request as it came, with the caller's family in the place of the application's id */
static void deliver( struct activation *activation, struct client *target )
{
    const UINT32 chunk = APPSERVICE_PIPE_MESSAGE - sizeof(struct appservice_header);
    const struct appservice_activation *in = (const struct appservice_activation *)activation->data;
    struct appservice_activation *out;
    UINT32 family_len = wcslen( activation->family ), size, sent, n;
    BYTE *data;

    activation->start = NULL;
    /* An activation counts as control data, and relay_send ends a client with too much of that: one that does not read would lose
     * its app services for the links that others open. The rule of the opens (relay.c). */
    if (target->queued_control > BROKER_OPEN_WATERMARK)
    {
        WARN( "pid %lu does not take what is sent to it: activation %u refused\n", target->pid, activation->id );
        finish( activation, HRESULT_FROM_WIN32( ERROR_BUSY ) );
        return;
    }
    size = sizeof(*out) + (family_len + in->text_len) * sizeof(WCHAR);
    if (!(data = malloc( size )))
    {
        finish( activation, E_OUTOFMEMORY );
        return;
    }
    out = (struct appservice_activation *)data;
    *out = *in;
    out->id_len = family_len;
    memcpy( out + 1, activation->family, family_len * sizeof(WCHAR) );
    memcpy( (WCHAR *)(out + 1) + family_len, (const WCHAR *)(in + 1) + in->id_len, in->text_len * sizeof(WCHAR) );
    for (sent = 0; sent < size; sent += n)
    {
        n = min( size - sent, chunk );
        if (!relay_send( target, APPSERVICE_ACTIVATION, 0, activation->id, 0,
                         (sent ? 0 : APPSERVICE_FLAG_FIRST) | (sent + n == size ? APPSERVICE_FLAG_LAST : 0), size, data + sent, n ))
            break;
    }
    free( data );
    if (sent < size)
    {
        finish( activation, E_APPLICATION_ACTIVATION_EXEC_FAILURE );
        return;
    }
    activation->target = target;
    activation->pid = target->pid;
    activation->deadline = GetTickCount() + ACTIVATION_ANSWER_MS;
}

static void remove_start( struct app_start *start )
{
    list_remove( &start->entry );
    if (start->process) CloseHandle( start->process );
    free( start );
}

static void fail_start( struct app_start *start, HRESULT hr )
{
    struct activation *activation, *next;

    LIST_FOR_EACH_ENTRY_SAFE( activation, next, &activations, struct activation, entry )
        if (activation->start == start) finish( activation, hr );
    remove_start( start );
}

/* a process that listens: the requests that wait for it when it is the one that was started for them */
static void answer_listen( struct client *client )
{
    struct activation *activation, *next;
    struct app_start *start;
    UINT32 request_id = client->listen_request;

    LIST_FOR_EACH_ENTRY( start, &starts, struct app_start, entry )
    {
        if (!is_application( client, start->aumid )) continue;
        /* it may be the process that is being created and is faster than its starter */
        if (!start->process) return;
        if (start->pid != client->pid) break;
        client->listen_request = 0;
        client->listening = TRUE;
        relay_send( client, APPSERVICE_LISTENING, 0, request_id, 0, APPSERVICE_LISTENING_STARTED, 0, NULL, 0 );
        LIST_FOR_EACH_ENTRY_SAFE( activation, next, &activations, struct activation, entry )
            if (activation->start == start) deliver( activation, client );
        remove_start( start );
        return;
    }
    client->listen_request = 0;
    client->listening = TRUE;
    relay_send( client, APPSERVICE_LISTENING, 0, request_id, 0, 0, 0, NULL, 0 );
}

static PFN_WexActivateForActivation get_activate(void)
{
    static PFN_WexActivateForActivation activate;
    HMODULE module;

    if (!activate && (module = LoadLibraryW( L"twinapi.appcore.dll" )))
        activate = (PFN_WexActivateForActivation)GetProcAddress( module, "WexActivateForActivation" );
    return activate;
}

/* a threadpool thread, outside the lock */
static DWORD WINAPI start_proc( void *arg )
{
    struct app_start *start = arg;
    PFN_WexActivateForActivation activate = get_activate();
    struct client *client;
    HANDLE process = NULL;
    HRESULT hr;

    hr = activate ? activate( start->aumid, &process ) : E_NOTIMPL;
    EnterCriticalSection( &broker_cs );
    if (FAILED(hr)) fail_start( start, hr );
    else
    {
        struct activation *activation;

        start->process = process;
        start->pid = GetProcessId( process );
        TRACE( "started %s for an activation: pid %lu\n", debugstr_w( start->aumid ), start->pid );
        LIST_FOR_EACH_ENTRY( activation, &activations, struct activation, entry )
            if (activation->start == start) activation->deadline = GetTickCount() + ACTIVATION_START_MS;
    }
    /* those that asked meanwhile */
    LIST_FOR_EACH_ENTRY( client, &clients, struct client, entry )
        if (client->listen_request && !client->ending) answer_listen( client );
    LeaveCriticalSection( &broker_cs );
    return 0;
}

static void dispatch_activation( struct activation *activation )
{
    struct app_start *start;
    struct client *client;

    LIST_FOR_EACH_ENTRY( client, &clients, struct client, entry )
    {
        if (!client->listening || client->ending || client->overflowed || client->retired) continue;
        if (!is_application( client, activation->aumid )) continue;
        deliver( activation, client );
        return;
    }
    LIST_FOR_EACH_ENTRY( start, &starts, struct app_start, entry )
    {
        if (wcsicmp( start->aumid, activation->aumid )) continue;
        activation->start = start;
        activation->deadline = GetTickCount() + ACTIVATION_START_MS;
        return;
    }
    if (!(start = calloc( 1, sizeof(*start) )))
    {
        finish( activation, E_OUTOFMEMORY );
        return;
    }
    wcscpy( start->aumid, activation->aumid );
    list_add_tail( &starts, &start->entry );
    activation->start = start;
    activation->deadline = GetTickCount() + ACTIVATION_START_MS;
    if (!QueueUserWorkItem( start_proc, start, WT_EXECUTEDEFAULT )) fail_start( start, E_OUTOFMEMORY );
}

/* the form of a whole request */
static HRESULT check_request( struct activation *activation )
{
    const struct appservice_activation *request = (const struct appservice_activation *)activation->data;
    const WCHAR *id = (const WCHAR *)(request + 1);
    UINT32 i;

    if (request->kind != APPSERVICE_ACTIVATION_PROTOCOL || request->reserved) return E_INVALIDARG;
    if (!request->id_len || request->id_len > APPSERVICE_ACTIVATION_ID_MAX || request->text_len > WEX_LINK_MAX) return E_INVALIDARG;
    if (activation->total != sizeof(*request) + (request->id_len + request->text_len) * sizeof(WCHAR)) return E_INVALIDARG;
    for (i = 0; i < request->id_len; i++) if (!id[i]) return E_INVALIDARG;
    if (!wex_link_scheme( id + request->id_len, request->text_len )) return E_INVALIDARG;
    memcpy( activation->aumid, id, request->id_len * sizeof(WCHAR) );
    activation->aumid[request->id_len] = 0;
    return S_OK;
}

/* broker_cs held: a chunk of an ACTIVATE from client. A refused request is answered at its first chunk; the rest of it is passed over. */
void activation_request( struct client *client, const struct appservice_header *hdr, const BYTE *payload, UINT32 len )
{
    struct activation *activation, *found = NULL;
    unsigned int count = 0, own = 0;
    HRESULT hr;

    if (hdr->flags & APPSERVICE_FLAG_FIRST)
    {
        if (client->elevated || !client->ordinary)
        {
            WARN( "pid %lu is %s: its activation refused\n", client->pid, client->elevated ? "elevated" : "no ordinary program" );
            hr = E_ACCESSDENIED;
            goto refuse;
        }
        hr = HRESULT_FROM_WIN32( ERROR_BUSY );
        LIST_FOR_EACH_ENTRY( activation, &activations, struct activation, entry )
        {
            if (activation->caller_pid == client->pid) own++;
            count++;
        }
        /* the shell opens links for others: one that waits for its application must not keep the next one out */
        if (own >= APPSERVICE_LAUNCHES_MAX || count >= ACTIVATION_REQUESTS_MAX) goto refuse;
        hr = E_INVALIDARG;
        if (hdr->total < sizeof(struct appservice_activation) || hdr->total > APPSERVICE_ACTIVATION_MAX) goto refuse;
        hr = E_OUTOFMEMORY;
        if (total_queued + hdr->total > BROKER_TOTAL_QUEUED || !(activation = calloc( 1, sizeof(*activation) ))) goto refuse;
        if (!(activation->data = malloc( hdr->total )))
        {
            free( activation );
            goto refuse;
        }
        activation->total = hdr->total;
        total_queued += activation->total;
        activation->caller = client;
        activation->caller_pid = client->pid;
        activation->request_id = hdr->request_id;
        if (client->packaged) wcscpy( activation->family, client->family );
        activation->id = next_activation++;
        if (!next_activation) next_activation = 1;
        activation->deadline = GetTickCount() + ACTIVATION_RECEIVE_MS;
        list_add_tail( &activations, &activation->entry );
        timer_start();
        found = activation;
    }
    else
    {
        LIST_FOR_EACH_ENTRY( activation, &activations, struct activation, entry )
            if (activation->caller == client && !activation->complete && activation->request_id == hdr->request_id) found = activation;
        if (!found) return;
    }
    if (len > found->total - found->got)
    {
        finish( found, E_INVALIDARG );
        return;
    }
    memcpy( found->data + found->got, payload, len );
    found->got += len;
    if (!(hdr->flags & APPSERVICE_FLAG_LAST)) return;
    if (found->got != found->total || FAILED(check_request( found )))
    {
        finish( found, E_INVALIDARG );
        return;
    }
    found->complete = TRUE;
    dispatch_activation( found );
    return;

refuse:
    relay_send( client, APPSERVICE_ACTIVATED, 0, hdr->request_id, hr, 0, 0, NULL, 0 );
}

/* broker_cs held: a LISTEN from client */
void activation_listen( struct client *client, const struct appservice_header *hdr )
{
    if (client->elevated || !client->ordinary || !client->packaged || client->retired || background_pid_ending( client->pid ))
    {
        WARN( "pid %lu may not take activations\n", client->pid );
        relay_send( client, APPSERVICE_LISTENING, 0, hdr->request_id, E_ACCESSDENIED, 0, 0, NULL, 0 );
        return;
    }
    if (!hdr->request_id || client->listen_request) return;     /* the client end does neither */
    client->listen_request = hdr->request_id;
    answer_listen( client );
}

/* broker_cs held: the application has taken an activation, or could not */
void activation_done( struct client *client, const struct appservice_header *hdr )
{
    struct activation *activation;

    LIST_FOR_EACH_ENTRY( activation, &activations, struct activation, entry )
    {
        if (activation->target != client || activation->id != hdr->request_id) continue;
        finish( activation, hdr->status );
        return;
    }
}

/* broker_cs held */
void activation_client_gone( struct client *client )
{
    struct activation *activation, *next;

    LIST_FOR_EACH_ENTRY_SAFE( activation, next, &activations, struct activation, entry )
    {
        if (activation->caller == client) activation->caller = NULL;
        if (activation->target == client) finish( activation, E_APPLICATION_ACTIVATION_EXEC_FAILURE );
        else if (!activation->caller && !activation->complete) free_activation( activation );
    }
    client->listening = FALSE;
    client->listen_request = 0;
}

/* broker_cs held. An activation has a deadline at every step, and its application's start is looked at as well */
BOOL activation_needs_timer(void)
{
    return !list_empty( &activations ) || !list_empty( &starts );
}

/* broker_cs held, from relay_timer */
void activation_timer( DWORD now )
{
    struct activation *activation, *next;
    struct app_start *start, *next_start;
    BOOL waited;

    LIST_FOR_EACH_ENTRY_SAFE( activation, next, &activations, struct activation, entry )
    {
        if (activation->start && !activation->start->process) continue;     /* its starter answers */
        if ((LONG)(now - activation->deadline) >= 0) finish( activation, E_APPLICATION_ACTIVATION_TIMED_OUT );
    }
    LIST_FOR_EACH_ENTRY_SAFE( start, next_start, &starts, struct app_start, entry )
    {
        if (!start->process) continue;
        if (!WaitForSingleObject( start->process, 0 ))
        {
            TRACE( "pid %lu ended before it asked for its activation\n", start->pid );
            fail_start( start, E_APPLICATION_ACTIVATION_EXEC_FAILURE );
            continue;
        }
        waited = FALSE;
        LIST_FOR_EACH_ENTRY( activation, &activations, struct activation, entry ) if (activation->start == start) waited = TRUE;
        if (!waited) remove_start( start );     /* too late now: a launch like any other */
    }
}
