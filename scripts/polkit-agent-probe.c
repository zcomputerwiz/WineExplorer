/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * wexhost's polkit agent, for scripts/polkit-agent-check.sh: polkit-agent-probe.exe wait SECONDS | lost SECONDS | stop
 *   wait   starts the agent, says how long that took, waits for a password request and cancels it
 *   lost   leaves the first request open and waits until it is withdrawn, then does the same with the next one
 *   stop   starts the agent and stops it at once, while it may still be registering
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "wexhost.h"

static HANDLE got, gone;
static WEX_AGENT_EVENT request, withdrawn;

static void CALLBACK on_event( const WEX_AGENT_EVENT *event, void *context )
{
    if (event->type == WEX_EVENT_CANCEL && !strcmp( event->cookie, request.cookie )) SetEvent( gone );
    if (event->type != WEX_EVENT_BEGIN) return;
    if (!strcmp( event->action_id, "org.example.withdrawn" ))
    {
        withdrawn = *event;
        return;
    }
    request = *event;
    SetEvent( got );
}

int main( int argc, char **argv )
{
    DWORD start = GetTickCount(), err;

    if (argc < 2) return 2;
    got = CreateEventW( NULL, FALSE, FALSE, NULL );
    gone = CreateEventW( NULL, FALSE, FALSE, NULL );
    err = WexAgentStart( on_event, NULL );
    printf( "start: error %lu after %lu ms\n", err, GetTickCount() - start );
    fflush( stdout );
    if (!strcmp( argv[1], "lost" ))
    {
        err = WaitForSingleObject( got, 1000 * atoi( argv[2] ) );
        printf( "first request: %s\n", err ? "none" : request.action_id );
        fflush( stdout );
        err = WaitForSingleObject( gone, 1000 * atoi( argv[2] ) );
        printf( "its window: %s\n", err ? "stays" : "closes" );
        fflush( stdout );
    }
    if (strcmp( argv[1], "stop" ))
    {
        if (WaitForSingleObject( got, 1000 * atoi( argv[2] ) )) printf( "request: none\n" );
        else
        {
            printf( "request: %s for %s after %lu ms\n", request.action_id, request.identities[0], GetTickCount() - start );
            if (withdrawn.cookie[0])
                printf( "withdrawn: error %lu\n", WexAgentRespond( withdrawn.cookie, "", "", TRUE ) );
            start = GetTickCount();
            err = WexAgentRespond( request.cookie, "", "", TRUE );
            printf( "answer: error %lu after %lu ms\n", err, GetTickCount() - start );
        }
        fflush( stdout );
    }
    start = GetTickCount();
    WexAgentStop();
    printf( "stop: after %lu ms\n", GetTickCount() - start );
    return 0;
}
