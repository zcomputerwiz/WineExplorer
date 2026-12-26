/*
 * App-service broker: full-trust processes (FullTrustProcessLauncher, docs/uwp/APP_SERVICES.md §5)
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*
 * LAUNCH (wine/appservice_broker.h): a packaged caller starts the full-trust process of an application of its own
 * package. Who the caller is (package, application) comes from its token through identify_caller, never from the
 * message, which names only the target application (of that same package) and the parameter group. The record of the
 * package names the executable and the group's parameters; the parameters go into the command line as the record
 * has them, after "/InvokerPRAID: <the caller's application id>" (measured). Each launch runs on a threadpool thread
 * outside the lock; one caller process has at most APPSERVICE_LAUNCHES_MAX in flight. A full-trust process is the
 * application's own: the broker does not watch it after the start.
 */

#include "broker.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appsvcbroker);

struct launch
{
    struct list     entry;
    struct client  *client;         /* NULL once the client is gone: the answer is dropped */
    ULONG           pid;            /* the caller process, for the in-flight cap */
    UINT32          request_id;
    WCHAR           full_name[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR           family[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR           invoker[WEX_RECORD_APP_ID_MAX + 1];
    WCHAR           app[WEX_RECORD_APP_ID_MAX + 1];     /* the target, as the caller wrote it */
    WCHAR           group[APPSERVICE_GROUP_MAX + 1];
};

static struct list launch_list = LIST_INIT( launch_list );   /* broker_cs */

typedef HRESULT (WINAPI *fulltrust_func)( const WCHAR *aumid, const WCHAR *group, const WCHAR *arguments,
                                          HANDLE *process );

static fulltrust_func get_fulltrust(void)
{
    static fulltrust_func func;
    HMODULE module;

    if (!func && (module = LoadLibraryW( L"twinapi.appcore.dll" )))
        func = (fulltrust_func)GetProcAddress( module, "WexActivateFullTrust" );
    return func;
}

static DWORD WINAPI launch_proc( void *arg )
{
    struct launch *launch = arg;
    WCHAR aumid[WEX_RECORD_FULL_NAME_MAX + WEX_RECORD_APP_ID_MAX + 2], record_app[WEX_RECORD_APP_ID_MAX + 1];
    WCHAR *parameters = NULL, *args = NULL;
    fulltrust_func fulltrust;
    HRESULT hr;

    /* the session starter's broker (wex-appservice-start) */
    {
        static LONG told;

        if (GetEnvironmentVariableW( L"WEX_NO_SCREEN", NULL, 0 ) && !InterlockedExchange( &told, 1 ))
            WARN( "started by the session starter: under X11 the windows of full-trust processes will not be seen\n" );
    }
    hr = catalog_find_fulltrust( launch->full_name, launch->app, wcslen( launch->app ), launch->group,
                                 wcslen( launch->group ), record_app, &parameters );
    if (SUCCEEDED(hr))
    {
        size_t len = wcslen( launch->invoker ) + wcslen( parameters ) + 32;

        /* the target application id as the caller wrote it (Windows gives the process that casing); the server
         * matches it ignoring case against the record, whose own line names the executable */
        swprintf( aumid, ARRAY_SIZE(aumid), L"%s!%s", launch->family, launch->app );
        if (!(args = malloc( len * sizeof(WCHAR) ))) hr = E_OUTOFMEMORY;
        else
        {
            swprintf( args, len, parameters[0] ? L"/InvokerPRAID: %s %s" : L"/InvokerPRAID: %s", launch->invoker,
                      parameters );
            if (!(fulltrust = get_fulltrust())) hr = E_NOTIMPL;
            else hr = fulltrust( aumid, launch->group, args, NULL );
        }
    }
    TRACE( "full-trust launch of %s group %s for %s: %#lx\n", debugstr_w( launch->app ), debugstr_w( launch->group ),
           debugstr_w( launch->invoker ), hr );
    free( args );
    free( parameters );

    EnterCriticalSection( &broker_cs );
    if (launch->client)
        relay_send( launch->client, APPSERVICE_LAUNCHED, 0, launch->request_id, hr, 0, 0, NULL, 0 );
    list_remove( &launch->entry );
    LeaveCriticalSection( &broker_cs );
    free( launch );
    return 0;
}

/* broker_cs held: a LAUNCH from client */
void launch_request( struct client *client, const struct appservice_header *hdr, const BYTE *payload, UINT32 len )
{
    const WCHAR *str = (const WCHAR *)payload;
    struct launch *launch, *other;
    UINT32 app_len, group_len, i;
    unsigned int in_flight = 0;
    HRESULT hr = E_INVALIDARG;

    if (client->elevated)
    {
        WARN( "pid %lu is elevated: its full-trust launch refused\n", client->pid );
        hr = E_ACCESSDENIED;
        goto fail;
    }
    if (!client->packaged)
    {
        WARN( "pid %lu: a full-trust launch from a desktop program refused\n", client->pid );
        hr = E_ACCESSDENIED;
        goto fail;
    }
    if ((len & 1) || hdr->total > len || (hdr->total & 1)) goto fail;
    app_len = hdr->total / sizeof(WCHAR);
    group_len = (len - hdr->total) / sizeof(WCHAR);
    if (app_len > WEX_RECORD_APP_ID_MAX || group_len > APPSERVICE_GROUP_MAX) goto fail;
    for (i = 0; i < app_len + group_len; i++) if (!str[i]) goto fail;   /* a NUL would cut a name short */

    LIST_FOR_EACH_ENTRY( other, &launch_list, struct launch, entry ) if (other->pid == client->pid) in_flight++;
    if (in_flight >= APPSERVICE_LAUNCHES_MAX)
    {
        WARN( "pid %lu: %u full-trust launches in flight, refused\n", client->pid, in_flight );
        hr = E_ACCESSDENIED;
        goto fail;
    }

    if (!(launch = calloc( 1, sizeof(*launch) )))
    {
        hr = E_OUTOFMEMORY;
        goto fail;
    }
    launch->client = client;
    launch->pid = client->pid;
    launch->request_id = hdr->request_id;
    wcscpy( launch->full_name, client->full_name );
    wcscpy( launch->family, client->family );
    wcscpy( launch->invoker, client->app_id );
    if (app_len) memcpy( launch->app, str, app_len * sizeof(WCHAR) );
    else wcscpy( launch->app, client->app_id );
    if (group_len) memcpy( launch->group, str + app_len, group_len * sizeof(WCHAR) );
    list_add_tail( &launch_list, &launch->entry );
    if (QueueUserWorkItem( launch_proc, launch, WT_EXECUTEDEFAULT )) return;
    list_remove( &launch->entry );
    free( launch );
    hr = E_OUTOFMEMORY;
fail:
    relay_send( client, APPSERVICE_LAUNCHED, 0, hdr->request_id, hr, 0, 0, NULL, 0 );
}

/* broker_cs held: the client is gone; its launches go on, their answers are dropped */
void launch_client_gone( struct client *client )
{
    struct launch *launch;

    LIST_FOR_EACH_ENTRY( launch, &launch_list, struct launch, entry )
        if (launch->client == client) launch->client = NULL;
}
