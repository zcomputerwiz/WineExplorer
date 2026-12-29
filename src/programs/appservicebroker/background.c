/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The app-service broker: providers started for an open (docs/uwp/APP_SERVICES.md §4).
 *
 *  - An open whose service has no hosting process starts the package's host application (twinapi.appcore's
 *    WexActivateForAppService: the activation manager's own path, so the process gets the package's token and none of
 *    the broker's handles). One start at a time per service target; the opens wait for its HOST (relay.c).
 *  - The started process learns that it was started for an open only here: its HOSTED carries
 *    APPSERVICE_HOSTED_BACKGROUND when its process id is one the broker started (the broker holds the process handle,
 *    so the id is not reused meanwhile). The environment marker of the start only makes it ask.
 *  - Idle (the stand-in for Windows' suspension): a started process with no connection gets BROKER_GRACE_MS; an open
 *    during the grace goes to it (it raises Resuming). After the grace, one state change under the broker's lock takes
 *    it out of the providers and ends it; an open from then on waits for the end and starts a fresh process.
 *  - A started process that shows a window at idle was launched by the user meanwhile: it is never ended.
 *  - A start that fails, or a started process that ends without HOST, answers the waiting opens AppUnavailable at
 *    once (no second start for them); a started process that does not HOST within BROKER_OPEN_WAIT_MS is ended
 *    (unless it shows a window).
 */

#include "broker.h"

#include "winuser.h"
#include "appmodel.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appsvcbroker);

enum start_state
{
    START_LAUNCHING,    /* the starter thread is creating the process */
    START_STARTING,     /* created, no HOST yet */
    START_RUNNING,      /* hosting */
    START_GRACE,        /* hosting, no connection since deadline - BROKER_GRACE_MS */
    START_ENDING,       /* out of the providers, terminated: waiting for the exit */
};

struct started
{
    struct list           entry;
    struct service_target target;
    enum start_state      state;
    HANDLE                process;
    ULONG                 pid;
    DWORD                 deadline;
    BOOL                  hosted;     /* it sent HOST: a start that never does is not tried again for the same opens */
};

static struct list started_list = LIST_INIT( started_list );   /* broker_cs */

typedef HRESULT (WINAPI *activate_func)( const WCHAR *aumid, const WCHAR *arguments, HANDLE *process );

static activate_func get_activate(void)
{
    static activate_func activate;
    HMODULE module;

    if (!activate && (module = LoadLibraryW( L"twinapi.appcore.dll" )))
        activate = (activate_func)GetProcAddress( module, "WexActivateForAppService" );
    return activate;
}

/* "Name_Version_Arch_ResourceId_PublisherId" -> "Name_PublisherId!AppId" */
static BOOL make_aumid( const struct service_target *target, WCHAR *aumid, size_t size )
{
    const WCHAR *first = wcschr( target->full_name, '_' ), *last = wcsrchr( target->full_name, '_' );
    size_t name_len;

    if (!first || first == last) return FALSE;
    name_len = first - target->full_name;
    if (name_len + wcslen( last ) + 1 + wcslen( target->host_app ) + 1 > size) return FALSE;
    memcpy( aumid, target->full_name, name_len * sizeof(WCHAR) );
    wcscpy( aumid + name_len, last );
    wcscat( aumid, L"!" );
    wcscat( aumid, target->host_app );
    return TRUE;
}

/* the command line of a start (measured: "-ServerName:<AppId>.AppX<32 lowercase letters and digits>.mca"; the
 * 32 characters are the broker's own here, a fresh value per start) */
static void make_arguments( const WCHAR *app_id, WCHAR *args, size_t size )
{
    static const char chars[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    /* per call: starter threads run at once; the value only has to differ between starts, it guards nothing */
    ULONG seed = GetTickCount() ^ GetCurrentThreadId() ^ (ULONG)(ULONG_PTR)args;
    WCHAR id[33];
    int i;

    for (i = 0; i < 32; i++) id[i] = chars[RtlRandomEx( &seed ) % (ARRAY_SIZE(chars) - 1)];
    id[32] = 0;
    swprintf( args, size, L"-ServerName:%s.AppX%s.mca", app_id, id );
}

static void remove_started( struct started *start )
{
    list_remove( &start->entry );
    if (start->process) CloseHandle( start->process );
    free( start );
}

/* the starter (a threadpool thread, outside the lock: the process creation waits on other processes) */
static DWORD WINAPI start_proc( void *arg )
{
    struct started *start = arg;
    WCHAR aumid[WEX_RECORD_FULL_NAME_MAX + WEX_RECORD_APP_ID_MAX + 2];
    WCHAR args[WEX_RECORD_APP_ID_MAX + 64];
    HANDLE process = NULL;
    activate_func activate;
    HRESULT hr = E_FAIL;

    if (!make_aumid( &start->target, aumid, ARRAY_SIZE(aumid) )) hr = E_INVALIDARG;
    else if ((activate = get_activate()))
    {
        make_arguments( start->target.host_app, args, ARRAY_SIZE(args) );
        hr = activate( aumid, args, &process );
    }

    EnterCriticalSection( &broker_cs );
    if (FAILED(hr))
    {
        UINT32 len = 0;

        WARN( "cannot start %s for its app services: %#lx\n", debugstr_w( aumid ), hr );
        /* a broker that a packaged process started itself (no session starter) runs with that package's identity,
         * and a token with a package gets no other one */
        if (GetCurrentPackageFullName( &len, NULL ) != APPMODEL_ERROR_NO_PACKAGE)
            ERR( "the broker runs with a package identity: it cannot start providers (no session starter)\n" );
        relay_answer_opens( &start->target, APPSERVICE_STATUS_APP_UNAVAILABLE );
        remove_started( start );
    }
    else
    {
        start->process = process;
        start->pid = GetProcessId( process );
        start->state = START_STARTING;
        start->deadline = GetTickCount() + BROKER_OPEN_WAIT_MS;
        TRACE( "started %s for its app services: pid %lu\n", debugstr_w( aumid ), start->pid );
    }
    LeaveCriticalSection( &broker_cs );
    return 0;
}

static struct started *find_started( const struct service_target *target )
{
    struct started *start;

    LIST_FOR_EACH_ENTRY( start, &started_list, struct started, entry )
        if (!wcsicmp( start->target.full_name, target->full_name ) && !wcsicmp( start->target.host_app, target->host_app ))
            return start;
    return NULL;
}

/* broker_cs held: an open found no hosting process for target. FALSE: nothing can be started (the open fails). */
BOOL background_request( const struct service_target *target )
{
    struct started *start;

    /* starting already, or ending: the opens wait for its HOST, or for its exit and a fresh start */
    if (find_started( target )) return TRUE;
    if (!(start = calloc( 1, sizeof(*start) ))) return FALSE;
    start->target = *target;
    start->state = START_LAUNCHING;
    list_add_tail( &started_list, &start->entry );
    timer_start();
    if (!QueueUserWorkItem( start_proc, start, WT_EXECUTEDEFAULT ))
    {
        remove_started( start );
        return FALSE;
    }
    return TRUE;
}

/* broker_cs held: the broker is ending the process pid (idle, or no HOST in time). Termination is asynchronous: a
 * pipe it connects after TerminateProcess returned must not become a provider (relay_retire marked only the pipes
 * that existed then), so its HOST is refused. */
BOOL background_pid_ending( ULONG pid )
{
    struct started *start;

    LIST_FOR_EACH_ENTRY( start, &started_list, struct started, entry )
        if (start->state == START_ENDING && start->pid == pid) return TRUE;
    return FALSE;
}

/* broker_cs held: the HOSTED flags for a hosting process (APPSERVICE_HOSTED_BACKGROUND: the broker started it) */
UINT32 background_hosted_flags( ULONG pid )
{
    struct started *start;

    LIST_FOR_EACH_ENTRY( start, &started_list, struct started, entry )
    {
        if (start->state == START_LAUNCHING || start->state == START_ENDING || start->pid != pid) continue;
        if (start->state == START_STARTING) start->state = START_RUNNING;
        start->hosted = TRUE;
        return APPSERVICE_HOSTED_BACKGROUND;
    }
    return 0;
}

struct window_search
{
    ULONG pid;
    BOOL found;
};

static BOOL CALLBACK window_proc( HWND hwnd, LPARAM lparam )
{
    struct window_search *search = (struct window_search *)lparam;
    DWORD pid;

    if (!IsWindowVisible( hwnd ) || !GetWindowThreadProcessId( hwnd, &pid ) || pid != search->pid) return TRUE;
    search->found = TRUE;
    return FALSE;
}

/* a process with a visible top-level window is the user's: judged at idle, never ended */
static BOOL shows_window( ULONG pid )
{
    struct window_search search = { pid, FALSE };

    EnumWindows( window_proc, (LPARAM)&search );
    return search.found;
}

/* broker_cs held. A provider in use has no deadline: its end closes its connections (close_connection) */
BOOL background_needs_timer(void)
{
    struct started *start;

    LIST_FOR_EACH_ENTRY( start, &started_list, struct started, entry )
        if (start->state != START_RUNNING || !relay_connections_of( start->pid )) return TRUE;
    return FALSE;
}

/* broker_cs held, from relay_timer */
void background_timer( DWORD now )
{
    struct started *start, *next;
    struct service_target target;

    LIST_FOR_EACH_ENTRY_SAFE( start, next, &started_list, struct started, entry )
    {
        if (start->state == START_LAUNCHING) continue;
        if (!WaitForSingleObject( start->process, 0 ))
        {
            BOOL hosted = start->hosted;

            TRACE( "pid %lu ended\n", start->pid );
            target = start->target;
            remove_started( start );
            if (relay_has_host( &target )) continue;
            /* opens that came while it was ending start a fresh process; a process that ended without hosting is
             * not started again for them (a host that fails at start-up would be started in a loop) */
            if (!hosted) relay_answer_opens( &target, APPSERVICE_STATUS_APP_UNAVAILABLE );
            else if (relay_opens_waiting( &target ) && !background_request( &target ))
                relay_answer_opens( &target, APPSERVICE_STATUS_APP_UNAVAILABLE );
            continue;
        }
        switch (start->state)
        {
        case START_STARTING:
            if ((LONG)(now - start->deadline) < 0) break;
            if (shows_window( start->pid ))
            {
                WARN( "pid %lu did not host but shows a window: left to the user\n", start->pid );
                remove_started( start );
                break;
            }
            WARN( "pid %lu did not host within %u ms: ended\n", start->pid, BROKER_OPEN_WAIT_MS );
            TerminateProcess( start->process, 1 );
            start->state = START_ENDING;
            break;
        case START_RUNNING:
            if (relay_connections_of( start->pid )) break;
            start->state = START_GRACE;
            start->deadline = now + BROKER_GRACE_MS;
            break;
        case START_GRACE:
            if (relay_connections_of( start->pid ))
            {
                start->state = START_RUNNING;
                break;
            }
            if ((LONG)(now - start->deadline) < 0) break;
            if (shows_window( start->pid ))
            {
                TRACE( "pid %lu shows a window: the user's now\n", start->pid );
                remove_started( start );
                break;
            }
            /* one state change: no open reaches it from here on */
            relay_retire( start->pid );
            TerminateProcess( start->process, 0 );
            start->state = START_ENDING;
            TRACE( "pid %lu idle: ended\n", start->pid );
            break;
        default:
            break;
        }
    }
}
