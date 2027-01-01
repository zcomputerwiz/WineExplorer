/*
 * WineExplorer host services - PE side
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winuser.h>
#include <winreg.h>
#include <sddl.h>
#include <winternl.h>

#include "wexhost_unix.h"
#include "waylandhost.h"
#include "wexhostname.h"
#include "wexsafemode.h"

static BOOL unix_ready;
static HINSTANCE wexhost_instance;
static HANDLE agent_thread, agent_stop_event;
static WEX_AGENT_CALLBACK agent_callback;
static void *agent_context;

DWORD WINAPI WexAppsList( char *buffer, DWORD size, DWORD *needed )
{
    struct apps_list_params params = {0};
    if (needed) *needed = 0;
    if (!buffer && size) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.buffer = (ULONG_PTR)buffer;
    params.size = size;
    WEXHOST_CALL( apps_list, &params );
    if (needed) *needed = params.needed;
    return params.err;
}

DWORD WINAPI WexHardwareList( char *buffer, DWORD size, DWORD *needed )
{
    struct hw_list_params params = {0};
    if (needed) *needed = 0;
    if (!buffer && size) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.buffer = (ULONG_PTR)buffer;
    params.size = size;
    WEXHOST_CALL( hw_list, &params );
    if (needed) *needed = params.needed;
    return params.err;
}

DWORD WINAPI WexReleaseGet( WEX_RELEASE *info )
{
    struct release_get_params params = {0};

    if (!info) return ERROR_INVALID_PARAMETER;
    memset( info, 0, sizeof(*info) );
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( release_get, &params );
    if (!params.err) *info = params.info;
    return params.err;
}

DWORD WINAPI WexIconFile( const char *icon, DWORD size, char *file, DWORD count )
{
    struct icon_file_params params = {0};
    if (!icon || !file || strlen( icon ) >= sizeof(params.icon)) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    strcpy( params.icon, icon );
    params.size = size;
    WEXHOST_CALL( icon_file, &params );
    if (!params.err && strlen( params.file ) >= count) params.err = ERROR_MORE_DATA;
    if (!params.err) strcpy( file, params.file );
    return params.err;
}

DWORD WINAPI WexAppsLaunch( const WCHAR *id )
{
    struct apps_launch_params params = {0};
    int size;
    if (!id || !*id) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    size = WideCharToMultiByte( CP_UTF8, WC_ERR_INVALID_CHARS, id, -1, params.id, sizeof(params.id), NULL, NULL );
    if (!size) return GetLastError();
    WEXHOST_CALL( apps_launch, &params );
    return params.err;
}

DWORD WINAPI WexDisplayGet(WEX_DISPLAY *display)
{
    struct display_get_params params;
    if(!display) return ERROR_INVALID_PARAMETER;
    memset(display,0,sizeof(*display));
    if(!unix_ready) return ERROR_NOT_SUPPORTED;
    memset(&params,0,sizeof(params));
    WEXHOST_CALL(display_get,&params);
    if(!params.err) *display=params.display;
    return params.err;
}

DWORD WINAPI WexDisplaySet(const WEX_DISPLAY_MODE *mode, BOOL persist)
{
    struct display_set_params params;
    if(!unix_ready) return ERROR_NOT_SUPPORTED;
    if(!mode) return ERROR_INVALID_PARAMETER;
    /* Safe Mode runs at 640x480 (docs/SAFE_MODE_WORKORDER.md C3): a mode chosen there lasts for the session, as the
     * basic display driver keeps its own mode on XP, and the user's display profile stays as it was */
    if (persist && wex_safe_mode()) persist = FALSE;
    params.mode=*mode; params.persist=persist;
    WEXHOST_CALL(display_set,&params);
    return params.err;
}

DWORD WINAPI WexDisplaySaveLayout(void)
{
    struct display_save_layout_params params={0};
    if(!unix_ready) return ERROR_NOT_SUPPORTED;
    if(wex_safe_mode()) return ERROR_SUCCESS; /* lasts for the session, as in WexDisplaySet */
    WEXHOST_CALL(display_save_layout,&params);
    return params.err;
}

BOOL WINAPI DllMain( HINSTANCE inst, DWORD reason, void *reserved )
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls( inst );
        wexhost_instance = inst;
        unix_ready = !__wine_init_unix_call();
    }
    return TRUE;
}

struct pumped_call
{
    unsigned int code;
    void *params;
};

static DWORD WINAPI pumped_thread( void *arg )
{
    struct pumped_call *call = arg;
    return __wine_unix_call( __wine_unixlib_handle, call->code, call->params );
}

/* Run a unix call that may block on polkit in a helper thread, keeping the owner's UI alive but inert. */
static void run_pumped( HWND owner, unsigned int code, void *params )
{
    struct pumped_call call = { code, params };
    HANDLE thread = CreateThread( NULL, 0, pumped_thread, &call, 0, NULL );
    MSG msg;

    if (!thread) { __wine_unix_call( __wine_unixlib_handle, code, params ); return; }
    if (owner) EnableWindow( owner, FALSE );
    for (;;)
    {
        DWORD r = MsgWaitForMultipleObjects( 1, &thread, FALSE, INFINITE, QS_PAINT | QS_TIMER | QS_POSTMESSAGE | QS_SENDMESSAGE );
        if (r == WAIT_OBJECT_0) break;
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
        {
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
    }
    if (owner) { EnableWindow( owner, TRUE ); SetForegroundWindow( owner ); }
    CloseHandle( thread );
}

static HANDLE tray_thread;
static WEX_TRAY_CALLBACK tray_callback;
static void *tray_context;
static LONG tray_running;

static DWORD WINAPI tray_events(void *unused)
{
    struct tray_params *params = calloc(1, sizeof(*params));
    if (!params) return ERROR_NOT_ENOUGH_MEMORY;
    while (InterlockedCompareExchange(&tray_running, 1, 1))
    {
        WEXHOST_CALL(tray_next, params);
        if (params->err) break;
        if (params->item.event) tray_callback(&params->item, tray_context);
    }
    free(params);
    return 0;
}

DWORD WINAPI WexTrayStart(WEX_TRAY_CALLBACK callback, void *context)
{
    struct init_params params = {0};
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (!callback) return ERROR_INVALID_PARAMETER;
    if (InterlockedCompareExchange(&tray_running, 1, 0)) return ERROR_ALREADY_EXISTS;
    WEXHOST_CALL(tray_start, &params);
    if (params.err) { InterlockedExchange(&tray_running, 0); return params.err; }
    tray_callback = callback;
    tray_context = context;
    tray_thread = CreateThread(NULL, 0, tray_events, NULL, 0, NULL);
    if (!tray_thread)
    {
        DWORD err = GetLastError();
        InterlockedExchange(&tray_running, 0);
        WEXHOST_CALL(tray_stop, &params);
        return err;
    }
    return 0;
}

DWORD WINAPI WexTrayStop(void)
{
    struct init_params params = {0};
    if (!InterlockedExchange(&tray_running, 0)) return 0;
    WEXHOST_CALL(tray_wake, &params);
    WaitForSingleObject(tray_thread, INFINITE);
    CloseHandle(tray_thread);
    tray_thread = NULL;
    WEXHOST_CALL(tray_stop, &params);
    return params.err;
}

DWORD WINAPI WexTrayAction(DWORD token, DWORD action, INT x, INT y, INT value)
{
    struct tray_action_params params = {token, action, x, y, value};
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    run_pumped(NULL, unix_tray_action, &params);
    return params.err;
}

DWORD WINAPI WexTrayGetMenu(DWORD token, INT root, WEX_TRAY_MENU *menu)
{
    struct tray_menu_params *params;
    DWORD err;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (!menu) return ERROR_INVALID_PARAMETER;
    if (!(params = calloc(1, sizeof(*params)))) return ERROR_NOT_ENOUGH_MEMORY;
    params->token = token;
    params->root = root;
    run_pumped(NULL, unix_tray_menu, params);
    *menu = params->menu;
    err = params->err;
    free(params);
    return err;
}

/* One Wine thread per lease sits in the Unix monitor (it cannot be a pthread there: it must set the event and a
 * foreign thread cannot call the server) and sets the event when the lease broke. */
struct lease_watch { UINT64 lease; HANDLE event, thread; };
static struct lease_watch *lease_watches[64];

static DWORD WINAPI lease_watch_thread( void *arg )
{
    struct lease_watch *w = arg;
    struct lease_monitor_params params = { w->lease };

    WEXHOST_CALL( lease_monitor, &params );
    if (params.broken) SetEvent( w->event );
    return 0;
}

DWORD WINAPI WexLeaseTake( HANDLE file, HANDLE event, UINT64 *lease )
{
    struct lease_take_params params = { (ULONG_PTR)file };
    struct lease_watch *w;

    if (!lease || !event) return ERROR_INVALID_PARAMETER;
    *lease = 0;
    if (!unix_ready) return ERROR_FILE_SYSTEM_LIMITATION;
    WEXHOST_CALL( lease_take, &params );
    if (params.err || !params.lease) return params.err;
    if (!(w = calloc( 1, sizeof(*w) ))) goto fail;
    w->lease = params.lease;
    w->event = event;
    if (!(w->thread = CreateThread( NULL, 0, lease_watch_thread, w, 0, NULL ))) { free( w ); goto fail; }
    lease_watches[params.lease - 1] = w;
    *lease = params.lease;
    return ERROR_SUCCESS;

fail:
    {
        struct lease_release_params rel = { params.lease };
        WEXHOST_CALL( lease_stop, &rel );
        WEXHOST_CALL( lease_release, &rel );
    }
    return ERROR_NOT_ENOUGH_MEMORY;
}

DWORD WINAPI WexLeaseArm( UINT64 lease, DWORD pid )
{
    struct lease_arm_params params = { lease, pid };

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( lease_arm, &params );
    return params.err;
}

DWORD WINAPI WexLeaseRelease( UINT64 lease, BOOL *broken )
{
    struct lease_release_params params = { lease };
    struct lease_watch *w;

    if (broken) *broken = FALSE;
    if (!unix_ready || !lease || lease > ARRAY_SIZE(lease_watches)) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( lease_stop, &params );
    if ((w = InterlockedExchangePointer( (void **)&lease_watches[lease - 1], NULL )))
    {
        WaitForSingleObject( w->thread, INFINITE );
        CloseHandle( w->thread );
        free( w );
    }
    WEXHOST_CALL( lease_release, &params );
    if (broken) *broken = params.broken;
    return params.err;
}

/* Private metadata transport; shipping Unix builds return NOT_SUPPORTED. */
DWORD WINAPI WexE1s6Transport( HANDLE pipe, DWORD operation, void *buffer, DWORD size, UINT64 *channel )
{
    struct e1s6_transport_params params = { (ULONG_PTR)pipe, 0, (ULONG_PTR)buffer, operation, size };
    if (!channel) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.channel = *channel;
    WEXHOST_CALL( e1s6_transport, &params );
    *channel = params.channel;
    return params.err;
}

/* The verifier host's CLOCK_MONOTONIC in nanoseconds; the broker's only clock. */
DWORD WINAPI WexMonotonicNs( UINT64 *now )
{
    struct monotonic_ns_params params = {0};
    if (!now) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( monotonic_ns, &params );
    *now = params.now;
    return params.err;
}

DWORD WINAPI WexPowerCan( DWORD action, DWORD *result )
{
    struct power_can_params params = { action };

    if (!unix_ready || !result) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( power_can, &params );
    *result = params.result;
    return params.err;
}

DWORD WINAPI WexPowerDo( HWND owner, DWORD action )
{
    struct power_do_params params = { action };

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    run_pumped( owner, unix_power_do, &params );
    return params.err;
}

DWORD WINAPI WexBatteryGet( WEX_BATTERY *info )
{
    struct battery_get_params params;

    if (!unix_ready || !info) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( battery_get, &params );
    if (!params.err) *info = params.info;
    return params.err;
}

/* B216: which of COUNT linked sessions (the users' sessions linked to session 0: their servers' pids and accounts'
 * uids) is seat0's active login session; *index gets its position, or ~0 when none is (the greeter, or a session on
 * no seat). The first WEX_CONSOLE_MAX_SESSIONS are looked at. */
DWORD WINAPI WexConsoleSession( const DWORD *pids, const DWORD *uids, DWORD count, DWORD *index )
{
    struct console_session_params params;

    if (!unix_ready || !pids || !uids || !index) return ERROR_NOT_SUPPORTED;
    memset( &params, 0, sizeof(params) );
    params.count = min( count, ARRAY_SIZE(params.pids) );
    memcpy( params.pids, pids, params.count * sizeof(*pids) );
    memcpy( params.uids, uids, params.count * sizeof(*uids) );
    WEXHOST_CALL( console_session, &params );
    if (!params.err) *index = params.index;
    return params.err;
}

DWORD WINAPI WexHostnameGet( WEX_HOSTNAME *info )
{
    struct hostname_get_params params;

    if (!unix_ready || !info) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( hostname_get, &params );
    if (!params.err) *info = params.info;
    return params.err;
}

DWORD WINAPI WexHostnameSet( HWND owner, const char *name, BOOL pretty )
{
    struct hostname_set_params params;

    if (!name || (!pretty && !wex_valid_computer_name( name ))) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    memset( &params, 0, sizeof(params) );
    lstrcpynA( params.name, name, sizeof(params.name) );
    params.pretty = pretty;
    run_pumped( owner, unix_hostname_set, &params );
    return params.err;
}

DWORD WINAPI WexBootGet( WEX_BOOT *info )
{
    struct boot_get_params *params;
    DWORD err;

    if (!unix_ready || !info) return ERROR_NOT_SUPPORTED;
    if (!(params = calloc( 1, sizeof(*params) ))) return ERROR_NOT_ENOUGH_MEMORY;
    WEXHOST_CALL( boot_get, params );
    if (!(err = params->err)) *info = params->info;
    free( params );
    return err;
}

DWORD WINAPI WexBootSet( HWND owner, DWORD menu_timeout, BOOL recovery_enabled, DWORD recovery_timeout,
                         BOOL auto_restart, char *message, DWORD message_size )
{
    struct boot_set_params params;

    if (message && message_size) message[0] = 0;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (menu_timeout > WEX_BOOT_TIMEOUT_MAX || recovery_timeout > WEX_BOOT_TIMEOUT_MAX) return ERROR_INVALID_PARAMETER;
    memset( &params, 0, sizeof(params) );
    params.menu_timeout = menu_timeout;
    params.recovery_enabled = recovery_enabled;
    params.recovery_timeout = recovery_timeout;
    params.auto_restart = auto_restart;
    run_pumped( owner, unix_boot_set, &params );
    if (message && message_size) lstrcpynA( message, params.message, message_size );
    return params.err;
}

DWORD WINAPI WexTimeSyncGet( char *servers, DWORD size )
{
    struct timesync_get_params *params;
    DWORD err;

    if (servers && size) servers[0] = 0;
    if (!unix_ready || !servers || !size) return ERROR_NOT_SUPPORTED;
    if (!(params = calloc( 1, sizeof(*params) ))) return ERROR_NOT_ENOUGH_MEMORY;
    WEXHOST_CALL( timesync_get, params );
    if (!(err = params->err)) lstrcpynA( servers, params->servers, size );
    free( params );
    return err;
}

DWORD WINAPI WexTimeSyncSetServers( HWND owner, const char *servers )
{
    struct timesync_set_params *params;
    DWORD err;

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (!servers) return ERROR_INVALID_PARAMETER;
    if (strlen( servers ) > WEX_TIMESYNC_SERVERS_MAX) return ERROR_FILENAME_EXCED_RANGE;
    if (!(params = calloc( 1, sizeof(*params) ))) return ERROR_NOT_ENOUGH_MEMORY;
    lstrcpynA( params->servers, servers, sizeof(params->servers) );
    run_pumped( owner, unix_timesync_set, params );
    err = params->err;
    free( params );
    return err;
}

DWORD WINAPI WexTimeSyncNow( HWND owner )
{
    struct timesync_now_params params = { 0 };

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    run_pumped( owner, unix_timesync_now, &params );
    return params.err;
}

DWORD WINAPI WexFilesRun( HWND owner, const char *verb, const char *sources, const char *target, BOOL replace,
                          char *message, DWORD message_size )
{
    struct files_run_params params = { 0 };

    if (message && message_size) message[0] = 0;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.sources = (ULONG_PTR)sources;
    params.target = (ULONG_PTR)target;
    params.replace = replace;
    lstrcpynA( params.verb, verb, sizeof(params.verb) );
    run_pumped( owner, unix_files_run, &params );
    if (message && message_size) lstrcpynA( message, params.message, message_size );
    return params.err;
}

/* Ask the session's starter for the app-service broker (windows.applicationmodel, when no broker pipe exists). No
 * argument: the starter runs only system32's appservicebroker.exe, with the session's token, one at a time.
 * ERROR_NOT_SUPPORTED when there is no session bus or no starter there. Blocks up to 10 s; not for a UI thread. */
DWORD WINAPI WexAppServiceStartBroker( void )
{
    struct appsvc_start_params params = { 0 };

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (WINE_UNIX_CALL( unix_appsvc_start, &params )) return ERROR_GEN_FAILURE;
    return params.err;
}

DWORD WINAPI WexBootSetOptions( HWND owner, const char *text, DWORD *generation, char *message, DWORD message_size )
{
    struct boot_set_options_params *params;
    DWORD err;

    if (generation) *generation = 0;
    if (message && message_size) message[0] = 0;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (!text) return ERROR_INVALID_PARAMETER;
    if (strlen( text ) >= WEX_BOOT_OPTIONS_MAX) return ERROR_FILENAME_EXCED_RANGE;
    if (!(params = calloc( 1, sizeof(*params) ))) return ERROR_NOT_ENOUGH_MEMORY;
    lstrcpynA( params->text, text, sizeof(params->text) );
    run_pumped( owner, unix_boot_set_options, params );
    if (generation) *generation = params->generation;
    if (message && message_size) lstrcpynA( message, params->message, message_size );
    err = params->err;
    free( params );
    return err;
}

DWORD WINAPI WexUserGet( WEX_USER *info )
{
    struct user_get_params params;

    if (!unix_ready || !info) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( user_get, &params );
    if (!params.err) *info = params.info;
    return params.err;
}

DWORD WINAPI WexUsersList( char *buffer, DWORD size, DWORD *needed )
{
    struct users_list_params params = {0};
    if (needed) *needed = 0;
    if (!buffer && size) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.buffer = (ULONG_PTR)buffer;
    params.size = size;
    WEXHOST_CALL( users_list, &params );
    if (needed) *needed = params.needed;
    return params.err;
}

DWORD WINAPI WexAccountGet( const char *name, WEX_ACCOUNT *info )
{
    struct account_get_params params;

    if (!info) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    memset( &params, 0, sizeof(params) );
    if (name && strlen( name ) >= sizeof(params.name)) return ERROR_INVALID_PARAMETER;
    if (name) strcpy( params.name, name );
    WEXHOST_CALL( account_get, &params );
    if (!params.err) *info = params.info;
    return params.err;
}

DWORD WINAPI WexAccountSetPicture( HWND owner, const char *name, const char *unix_path )
{
    struct account_set_picture_params params;

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (name && strlen( name ) >= sizeof(params.name)) return ERROR_INVALID_PARAMETER;
    if (!unix_path || strlen( unix_path ) >= sizeof(params.path)) return ERROR_INVALID_PARAMETER;
    memset( &params, 0, sizeof(params) );
    if (name) strcpy( params.name, name );
    strcpy( params.path, unix_path );
    run_pumped( owner, unix_account_set_picture, &params );
    return params.err;
}

DWORD WINAPI WexPasswordChange( HWND owner, const char *old_password, const char *new_password, char *message, DWORD size )
{
    struct password_change_params params;

    if (message && size) message[0] = 0;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (!old_password || strlen( old_password ) >= sizeof(params.old_password)) return ERROR_INVALID_PARAMETER;
    if (new_password && strlen( new_password ) >= sizeof(params.new_password)) return ERROR_INVALID_PARAMETER;
    memset( &params, 0, sizeof(params) );
    strcpy( params.old_password, old_password );
    if (new_password) strcpy( params.new_password, new_password );
    else params.check_only = TRUE;
    run_pumped( owner, unix_password_change, &params );
    SecureZeroMemory( params.old_password, sizeof(params.old_password) );
    SecureZeroMemory( params.new_password, sizeof(params.new_password) );
    if (message && size) lstrcpynA( message, params.message, size );
    return params.err;
}

/* The SID of the account whose Unix user this process runs as, as its protected data has it; empty when nothing is protected. In a program
 * that another administrator elevated the token names that one, and LookupAccountName knows no account but the token's. So the SID comes
 * from the account's own folder, and counts only when it has the account's name: LookupAccountSid asks the accounts map. */
static DWORD own_protected_sid( char *buffer, DWORD size )
{
    struct password_protected_accounts_params params;
    WCHAR name[128], found[128], domain[256];
    DWORD found_size, domain_size;
    char *line, *next;
    WEX_ACCOUNT account;
    SID_NAME_USE use;
    BOOL match;
    PSID sid;

    buffer[0] = 0;
    memset( &params, 0, sizeof(params) );
    params.err = ERROR_GEN_FAILURE;
    WEXHOST_CALL( password_protected_accounts, &params );
    if (params.err || !params.sids[0]) return params.err;
    if (WexAccountGet( NULL, &account ) || !MultiByteToWideChar( CP_UTF8, 0, account.name, -1, name, ARRAY_SIZE(name) )) return ERROR_NO_SUCH_USER;
    for (line = params.sids; (next = strchr( line, '\n' )); line = next + 1)
    {
        *next = 0;
        if (strlen( line ) >= size || !ConvertStringSidToSidA( line, &sid )) continue;
        found_size = ARRAY_SIZE(found);
        domain_size = ARRAY_SIZE(domain);
        match = LookupAccountSidW( NULL, sid, found, &found_size, domain, &domain_size, &use ) && use == SidTypeUser && !wcscmp( found, name );
        LocalFree( sid );
        if (!match) continue;
        strcpy( buffer, line );
        return ERROR_SUCCESS;
    }
    return ERROR_NO_SUCH_USER;
}

DWORD WINAPI WexPasswordProtectBlank( HWND owner, const char *old_password, BOOL undo )
{
    struct password_protect_blank_params params;

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (!old_password || !old_password[0] || strlen( old_password ) >= sizeof(params.password)) return ERROR_INVALID_PARAMETER;
    memset( &params, 0, sizeof(params) );
    if ((params.err = own_protected_sid( params.sid, sizeof(params.sid) )) || !params.sid[0]) return params.err;
    strcpy( params.password, old_password );
    params.undo = !!undo;
    params.err = ERROR_GEN_FAILURE;
    run_pumped( owner, unix_password_protect_blank, &params );
    SecureZeroMemory( params.password, sizeof(params.password) );
    return params.err;
}

static DWORD greeter_call( unsigned int func, const char *text, DWORD *value )
{
    struct greeter_params params = {0};
    NTSTATUS status;

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (text && strlen( text ) >= sizeof(params.text)) return ERROR_INVALID_PARAMETER;
    if (text) strcpy( params.text, text );
    status = WINE_UNIX_CALL( func, &params );
    SecureZeroMemory( params.text, sizeof(params.text) );
    if (status) return ERROR_NOT_SUPPORTED;
    if (value) *value = params.value;
    return params.err;
}

DWORD WINAPI WexGreeterConnect( void ) { return greeter_call( unix_greeter_connect, NULL, NULL ); }
DWORD WINAPI WexGreeterAuthenticate( const char *user, DWORD *sequence ) { return greeter_call( unix_greeter_authenticate, user, sequence ); }
DWORD WINAPI WexGreeterRespond( const char *secret ) { return greeter_call( unix_greeter_respond, secret ? secret : "", NULL ); }
DWORD WINAPI WexGreeterCancel( void ) { return greeter_call( unix_greeter_cancel, NULL, NULL ); }
DWORD WINAPI WexGreeterStartSession( const char *session ) { return greeter_call( unix_greeter_start_session, session, NULL ); }

DWORD WINAPI WexGreeterRead( char *buffer, DWORD size, DWORD timeout )
{
    struct greeter_read_params params = {0};
    if (!buffer || !size) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.buffer = (ULONG_PTR)buffer;
    params.size = size;
    params.timeout = timeout;
    WEXHOST_CALL( greeter_read, &params );
    return params.err;
}

DWORD WINAPI WexLocaleSet( const char *locale, const char *layout )
{
    struct locale_set_params params = {0};
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (locale) lstrcpynA( params.locale, locale, sizeof(params.locale) );
    if (layout) lstrcpynA( params.layout, layout, sizeof(params.layout) );
    WEXHOST_CALL( locale_set, &params );
    return params.err;
}

DWORD WINAPI WexKeyboardSetNow( const char *model, const char *layout, const char *variant, const char *options )
{
    struct keyboard_set_now_params params = {0};
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (!layout || !layout[0]) return ERROR_INVALID_PARAMETER;
    if (model && strlen( model ) >= sizeof(params.model)) return ERROR_INVALID_PARAMETER;
    if (strlen( layout ) >= sizeof(params.layout)) return ERROR_INVALID_PARAMETER;
    if (variant && strlen( variant ) >= sizeof(params.variant)) return ERROR_INVALID_PARAMETER;
    if (options && strlen( options ) >= sizeof(params.options)) return ERROR_INVALID_PARAMETER;
    if (model) strcpy( params.model, model );
    strcpy( params.layout, layout );
    if (variant) strcpy( params.variant, variant );
    if (options) strcpy( params.options, options );
    WEXHOST_CALL( keyboard_set_now, &params );
    return params.err;
}

DWORD WINAPI WexRootPasswordSet( const char *password )
{
    struct root_pass_set_params params = {0};
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (password && strlen( password ) >= sizeof(params.password)) return ERROR_INVALID_PARAMETER;
    if (password) strcpy( params.password, password );
    WEXHOST_CALL( root_pass_set, &params );
    SecureZeroMemory( params.password, sizeof(params.password) );
    return params.err;
}

DWORD WINAPI WexUserCreate( const char *name, const char *real_name, int account_type, const char *password, BOOL begun )
{
    struct user_create_params params = {0};
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (!name || strlen( name ) >= sizeof(params.name)) return ERROR_INVALID_PARAMETER;
    if (password && strlen( password ) >= sizeof(params.password)) return ERROR_INVALID_PARAMETER;
    strcpy( params.name, name );
    if (real_name) lstrcpynA( params.real_name, real_name, sizeof(params.real_name) );
    params.account_type = account_type;
    params.begun = begun;
    if (password) strcpy( params.password, password );
    WEXHOST_CALL( user_create, &params );
    SecureZeroMemory( params.password, sizeof(params.password) );
    return params.err;
}

DWORD WINAPI WexUserSetSession( const char *name, const char *session, BOOL autologin )
{
    struct user_set_session_params params = {0};
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (!name || strlen( name ) >= sizeof(params.name)) return ERROR_INVALID_PARAMETER;
    strcpy( params.name, name );
    if (session) lstrcpynA( params.session, session, sizeof(params.session) );
    params.autologin = autologin;
    WEXHOST_CALL( user_set_session, &params );
    return params.err;
}

DWORD WINAPI WexNetGetStatus( WEX_NET_STATUS *status )
{
    struct net_get_status_params params;

    if (!unix_ready || !status) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( net_get_status, &params );
    if (!params.err) *status = params.status;
    return params.err;
}

DWORD WINAPI WexNetScanWifi( WEX_WIFI_AP *aps, DWORD max, DWORD *count )
{
    struct net_scan_wifi_params params;

    if (!unix_ready || !aps || !count) return ERROR_NOT_SUPPORTED;
    memset( &params, 0, sizeof(params) );
    params.buffer = (ULONG_PTR)aps;
    params.max = max;
    WEXHOST_CALL( net_scan_wifi, &params );
    *count = params.count;
    return params.err;
}

DWORD WINAPI WexNetWifiState( DWORD *state )
{
    struct net_wifi_state_params params = {0};

    if (!state) return ERROR_INVALID_PARAMETER;
    *state = WEX_WIFI_NONE;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( net_wifi_state, &params );
    *state = params.state;
    return params.err;
}

DWORD WINAPI WexNetDisconnect( void )
{
    struct net_disconnect_params params;

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( net_disconnect, &params );
    return params.err;
}

DWORD WINAPI WexNetEnable( void )
{
    struct net_enable_params params;

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( net_enable, &params );
    return params.err;
}

DWORD WINAPI WexNetList( WEX_NET_CONNECTION *list, DWORD max, DWORD *count )
{
    struct net_list_params params = {0};

    if (count) *count = 0;
    if (!list || !count) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.buffer = (ULONG_PTR)list;
    params.max = max;
    WEXHOST_CALL( net_list, &params );
    *count = params.count;
    return params.err;
}

DWORD WINAPI WexNetGetDetails( const char *key, WEX_NET_DETAILS *details )
{
    struct net_get_details_params params = {0};

    if (!key || !details) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.key, key, sizeof(params.key) );
    WEXHOST_CALL( net_get_details, &params );
    if (!params.err) *details = params.details;
    return params.err;
}

DWORD WINAPI WexNetGetIp( const char *key, WEX_NET_IP *ip )
{
    struct net_get_ip_params params = {0};

    if (!key || !ip) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.key, key, sizeof(params.key) );
    WEXHOST_CALL( net_get_ip, &params );
    if (!params.err) *ip = params.ip;
    return params.err;
}

DWORD WINAPI WexNetSetIp( HWND owner, const char *key, const WEX_NET_IP *ip, DWORD which, char *message, DWORD message_size )
{
    struct net_set_ip_params params = {0};

    if (message && message_size) message[0] = 0;
    if (!key || !ip) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.key, key, sizeof(params.key) );
    params.ip = *ip;
    params.which = which;
    run_pumped( owner, unix_net_set_ip, &params );
    if (message && message_size) lstrcpynA( message, params.message, message_size );
    return params.err;
}

DWORD WINAPI WexNetAction( HWND owner, const char *key, DWORD action, DWORD *reason, char *message, DWORD message_size )
{
    struct net_action_params params = {0};

    if (reason) *reason = WEX_NET_FAIL_OTHER;
    if (message && message_size) message[0] = 0;
    if (!key) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.key, key, sizeof(params.key) );
    params.action = action;
    run_pumped( owner, unix_net_action, &params );
    if (reason) *reason = params.reason;
    if (message && message_size) lstrcpynA( message, params.message, message_size );
    return params.err;
}

DWORD WINAPI WexNetRename( HWND owner, const char *key, const char *name, char *message, DWORD message_size )
{
    struct net_rename_params params = {0};

    if (message && message_size) message[0] = 0;
    if (!key || !name || !name[0]) return ERROR_INVALID_PARAMETER;
    if (strlen( name ) >= sizeof(params.name)) return ERROR_FILENAME_EXCED_RANGE;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.key, key, sizeof(params.key) );
    strcpy( params.name, name );
    run_pumped( owner, unix_net_rename, &params );
    if (message && message_size) lstrcpynA( message, params.message, message_size );
    return params.err;
}

DWORD WINAPI WexNetJoinWifi( HWND owner, const char *ssid, const char *passphrase, DWORD flags, DWORD *reason,
                             char *message, DWORD message_size )
{
    struct net_join_wifi_params params = {0};
    DWORD err;

    if (reason) *reason = WEX_NET_FAIL_OTHER;
    if (message && message_size) message[0] = 0;
    if (!ssid || !ssid[0] || strlen( ssid ) >= sizeof(params.ssid)) return ERROR_INVALID_PARAMETER;
    if (passphrase && strlen( passphrase ) >= sizeof(params.passphrase)) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    strcpy( params.ssid, ssid );
    if (passphrase) strcpy( params.passphrase, passphrase );
    params.flags = flags;
    run_pumped( owner, unix_net_join_wifi, &params );
    if (reason) *reason = params.reason;
    if (message && message_size) lstrcpynA( message, params.message, message_size );
    err = params.err;
    SecureZeroMemory( &params, sizeof(params) );
    return err;
}

DWORD WINAPI WexDnsFlush( void )
{
    struct dns_flush_params params = {0};

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( dns_flush, &params );
    return params.err;
}

DWORD WINAPI WexTimedateGet( WEX_TIMEDATE *info )
{
    struct timedate_get_params params;

    if (!unix_ready || !info) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( timedate_get, &params );
    if (!params.err) *info = params.info;
    return params.err;
}

DWORD WINAPI WexTimedateSetTime( HWND owner, INT64 unix_usec_utc, BOOL relative )
{
    struct timedate_set_time_params params = { unix_usec_utc, relative };

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    run_pumped( owner, unix_timedate_set_time, &params );
    return params.err;
}

DWORD WINAPI WexTimedateSetTimezone( HWND owner, const char *iana_name )
{
    struct timedate_set_tz_params params;

    if (!unix_ready || !iana_name) return ERROR_NOT_SUPPORTED;
    memset( &params, 0, sizeof(params) );
    lstrcpynA( params.timezone, iana_name, sizeof(params.timezone) );
    run_pumped( owner, unix_timedate_set_tz, &params );
    return params.err;
}

DWORD WINAPI WexTimedateSetNtp( HWND owner, BOOL enable )
{
    struct timedate_set_ntp_params params = { enable };

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    run_pumped( owner, unix_timedate_set_ntp, &params );
    return params.err;
}

DWORD WINAPI WexTimedateListTimezones( char *buffer, DWORD size, DWORD *needed )
{
    struct timedate_list_tz_params params;

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    memset( &params, 0, sizeof(params) );
    params.buffer = (ULONG_PTR)buffer;
    params.size = size;
    WEXHOST_CALL( timedate_list_tz, &params );
    if (needed) *needed = params.needed;
    return params.err;
}

/* Registers with polkit, then hands its requests on. On a slow start polkit and logind can answer late or not at all, and
 * after a crash of the shell polkit can still have the old one's registration: a try that fails is followed by others, after
 * 1, 2, 4... seconds and then once a minute, or the session would have no password prompts until the next logon. The same
 * when the registration is lost, because polkit or the bus was restarted. */
static DWORD WINAPI agent_event_thread( void *arg )
{
    DWORD delay = 1000;

    for (;;)
    {
        struct agent_start_params start;
        struct agent_stop_params stop;

        WEXHOST_CALL( agent_start, &start );
        if (start.err == ERROR_MOD_NOT_FOUND || start.err == ERROR_NO_SUCH_LOGON_SESSION) return 0;
        if (!start.err)
        {
            delay = 1000;
            while (WaitForSingleObject( agent_stop_event, 0 ))   /* (WexAgentStop may have come while this registered) */
            {
                struct agent_next_event_params params;

                WEXHOST_CALL( agent_next_event, &params );
                if (params.event.type == WEX_EVENT_STOP) break;
                if (agent_callback) agent_callback( &params.event, agent_context );
            }
            WEXHOST_CALL( agent_stop, &stop );
        }
        if (!WaitForSingleObject( agent_stop_event, delay )) return 0;
        if (start.err) delay = min( delay * 2, 60000 );
    }
}

/* Does not wait for polkit: the callback gets its requests from when the agent is registered */
DWORD WINAPI WexAgentStart( WEX_AGENT_CALLBACK callback, void *context )
{
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (agent_thread) return ERROR_ALREADY_EXISTS;
    agent_callback = callback;
    agent_context = context;
    if (agent_stop_event) ResetEvent( agent_stop_event );
    else if (!(agent_stop_event = CreateEventW( NULL, TRUE, FALSE, NULL ))) return GetLastError();
    agent_thread = CreateThread( NULL, 0, agent_event_thread, NULL, 0, NULL );
    return agent_thread ? ERROR_SUCCESS : ERROR_GEN_FAILURE;
}

DWORD WINAPI WexAgentRespond( const char *cookie, const char *user, const char *password, BOOL cancel )
{
    struct agent_respond_params params;
    DWORD ret;

    if (!unix_ready || !cookie) return ERROR_NOT_SUPPORTED;
    if (password && strlen( password ) >= sizeof(params.password)) return ERROR_INVALID_PARAMETER;
    memset( &params, 0, sizeof(params) );
    lstrcpynA( params.cookie, cookie, sizeof(params.cookie) );
    if (user) lstrcpynA( params.user, user, sizeof(params.user) );
    if (password) strcpy( params.password, password );
    params.cancel = cancel;
    WEXHOST_CALL( agent_respond, &params );
    ret = params.err;
    SecureZeroMemory( &params, sizeof(params) );
    return ret;
}

static HANDLE wm_thread;
static CRITICAL_SECTION wm_lifetime_lock;
static INIT_ONCE wm_lifetime_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK init_wm_lifetime_lock( INIT_ONCE *once, void *param, void **context )
{
    InitializeCriticalSection( &wm_lifetime_lock );
    return TRUE;
}

static void lock_wm_lifetime(void)
{
    InitOnceExecuteOnce( &wm_lifetime_once, init_wm_lifetime_lock, NULL, NULL );
    EnterCriticalSection( &wm_lifetime_lock );
}
static WEX_WM_CALLBACK wm_callback;
static void *wm_context;
static BOOL wm_logical;     /* the running backend reports logical coordinates (Wayland) */

DWORD WINAPI WexCompositionSetEnabled( BOOL enabled )
{
    struct composition_params params = { enabled };
    DWORD size = sizeof(params.slow_ms);

    /* 25 pictures a second; another value or 0 (never too slow) by hand */
    if (RegGetValueW( HKEY_CURRENT_USER, L"Software\\WineExplorer\\Shell", L"CompositionSlowMs", RRF_RT_REG_DWORD, NULL,
                      &params.slow_ms, &size )) params.slow_ms = 40;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( composition_set, &params );
    return params.err;
}

DWORD WINAPI WexCompositionGetEnabled( BOOL *enabled )
{
    struct composition_params params = { 0 };
    if (!enabled) return ERROR_INVALID_PARAMETER;
    *enabled = FALSE;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( composition_get, &params );
    *enabled = params.enabled;
    return params.err;
}

DWORD WINAPI WexCompositionSetShadow( UINT64 window, BOOL shadow )
{
    struct composition_shadow_params params = { window, shadow };
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( composition_shadow, &params );
    return params.err;
}

/* The PE side of the event adapter: a Wayland backend reports geometry in the compositor's logical coordinates, the
 * shell works in Wine pixels. X11 geometry is already in Wine pixels. host: the Win32 frame the event belongs to, NULL
 * while it has none (the taskbar's scale is used then). Run on the frame's thread, when the event is delivered, and
 * again for a stored event when the frame's DPI changes: the frame's margins and scale are read then (A2). */
static void map_event( const WEX_WM_EVENT *original, HWND host, WEX_WM_EVENT *mapped )
{
    const WEX_WM_EVENT *event = original;
    WEX_WM_EVENT local;
    struct wm_output_origins_params origins = { original->rect.left, original->rect.top };
    HWND hwnd = host;
    UINT scale = 0;
    int origin_x = 0, origin_y = 0;

    *mapped = *original;
    if (!wm_logical) return;
    if (original->type == WEX_WM_STATE)
    {
        /* its rectangle is no window's: the place of the monitor the program named (BINT-125), an output's logical origin */
        if (!(original->flags & WEX_WM_OUTPUT)) return;
        if (WEXHOST_CALL( wm_output_origins, &origins ) || origins.err) mapped->flags &= ~WEX_WM_OUTPUT;
        else SetRect( &mapped->rect, origins.physical_x, origins.physical_y, origins.physical_x, origins.physical_y );
        return;
    }
    /* B263: from the origin of the output the window is on (the one its top-left is on, picked once for the whole
     * rectangle), in the driver's own outputs. Everything below, the frame-local reconciliation included, then runs on
     * output-local coordinates; the output's Win32 origin is added at the end. Without the driver's outputs the
     * coordinates are taken from the origin, as before. */
    if (WEXHOST_CALL( wm_output_origins, &origins ) == 0 && !origins.err)
    {
        local = *original;
        OffsetRect( &local.rect, -origins.logical_x, -origins.logical_y );
        event = &local;
        origin_x = origins.physical_x;
        origin_y = origins.physical_y;
    }
    if (!hwnd) hwnd = FindWindowW( L"Shell_TrayWnd", NULL );
    /* A compositor of wex-window manager version 18 says which scale its logical coordinates are in (D6). */
    scale = event->scale ? event->scale : (ULONG_PTR)GetPropW( hwnd, L"__wine_wayland_scale_120" );
    if (!scale && host) scale = (ULONG_PTR)GetPropW( FindWindowW( L"Shell_TrayWnd", NULL ), L"__wine_wayland_scale_120" );
    if (!scale) scale = 120;
    mapped->rect.left = MulDiv( event->rect.left, scale, 120 );
    mapped->rect.top = MulDiv( event->rect.top, scale, 120 );
    mapped->rect.right = MulDiv( event->rect.right, scale, 120 );
    mapped->rect.bottom = MulDiv( event->rect.bottom, scale, 120 );
    mapped->min_size.cx = MulDiv( event->min_size.cx, scale, 120 );
    mapped->min_size.cy = MulDiv( event->min_size.cy, scale, 120 );
    mapped->max_size.cx = MulDiv( event->max_size.cx, scale, 120 );
    mapped->max_size.cy = MulDiv( event->max_size.cy, scale, 120 );
    if (host && scale != 120)
    {
        RECT frame;
        POINT margin = { 0 }, hole;
        int width = mapped->rect.right - mapped->rect.left, height = mapped->rect.bottom - mapped->rect.top;
        if (GetWindowRect( host, &frame ) && ClientToScreen( host, &margin ))
        {
            margin.x -= frame.left; margin.y -= frame.top;
            hole.x = MulDiv( margin.x, 120, scale ); hole.y = MulDiv( margin.y, 120, scale );
            /* Hosting validates a frame-local hole, not independently rounded
             * global endpoints. As in the driver's resize conversion, retain
             * the usual physical rectangle wherever it already maps exactly. */
            if (MulDiv( mapped->rect.left - margin.x, 120, scale ) + hole.x != event->rect.left)
                mapped->rect.left = MulDiv( event->rect.left - hole.x, scale, 120 ) + margin.x;
            if (MulDiv( mapped->rect.top - margin.y, 120, scale ) + hole.y != event->rect.top)
                mapped->rect.top = MulDiv( event->rect.top - hole.y, scale, 120 ) + margin.y;
            if (MulDiv( margin.x + width, 120, scale ) - hole.x != event->rect.right - event->rect.left)
                width = MulDiv( hole.x + event->rect.right - event->rect.left, scale, 120 ) - margin.x;
            if (MulDiv( margin.y + height, 120, scale ) - hole.y != event->rect.bottom - event->rect.top)
                height = MulDiv( hole.y + event->rect.bottom - event->rect.top, scale, 120 ) - margin.y;
            mapped->rect.right = mapped->rect.left + width; mapped->rect.bottom = mapped->rect.top + height;
            if (event->min_size.cx) mapped->min_size.cx = MulDiv( hole.x + event->min_size.cx, scale, 120 ) - margin.x;
            if (event->min_size.cy) mapped->min_size.cy = MulDiv( hole.y + event->min_size.cy, scale, 120 ) - margin.y;
            if (event->max_size.cx) mapped->max_size.cx = MulDiv( hole.x + event->max_size.cx, scale, 120 ) - margin.x;
            if (event->max_size.cy) mapped->max_size.cy = MulDiv( hole.y + event->max_size.cy, scale, 120 ) - margin.y;
        }
    }
    OffsetRect( &mapped->rect, origin_x, origin_y );
}

/* Hosted delivery (WexWmStartHosted): the events of each native window, mapped against the Win32 frame that hosts it,
 * on the thread that started the backend. Everything here belongs to that thread: no lock. */
struct hosted_window
{
    struct hosted_window *next;
    UINT64 window;
    HWND host;              /* WexWmSetHost; NULL while the shell has no frame for the window */
    BOOL has_event;
    WEX_WM_EVENT event;     /* the last MAP or OBSERVED geometry the shell took, in the backend's coordinates */
};
static struct hosted_window *hosted_windows;
static HWND wm_delivery;    /* message window on the starting thread; NULL: events go to the callback on the event thread */
static DWORD wm_hosted_thread, wm_hosted_flags;
#define WM_WEXHOST_DELIVER (WM_APP + 1)

static struct hosted_window *find_hosted( UINT64 window )
{
    struct hosted_window *hw;
    for (hw = hosted_windows; hw; hw = hw->next) if (hw->window == window) return hw;
    return NULL;
}

static struct hosted_window *get_hosted( UINT64 window )
{
    struct hosted_window *hw = find_hosted( window );
    if (hw || !(hw = calloc( 1, sizeof(*hw) ))) return hw;
    hw->window = window;
    hw->next = hosted_windows;
    hosted_windows = hw;
    return hw;
}

static void remove_hosted( UINT64 window )
{
    struct hosted_window **p, *hw;
    for (p = &hosted_windows; (hw = *p); p = &hw->next)
    {
        if (hw->window != window) continue;
        *p = hw->next;
        free( hw );
        return;
    }
}

static void free_hosted(void)
{
    struct hosted_window *hw;
    while ((hw = hosted_windows))
    {
        hosted_windows = hw->next;
        free( hw );
    }
}

/* An OBSERVED event of a window that has a frame is mapped against the frame and kept as its geometry. MAP, and
 * OBSERVED of a window without a frame, are mapped with the taskbar's scale; the geometry is kept for the frame the
 * shell may create while it handles the event (WexWmSetHost, then WexWmGetEvent). A MAP of a window that has a frame
 * is not taken by the shell and changes nothing. Other events carry no geometry the shell uses and pass unchanged. */
static void deliver_hosted( const WEX_WM_EVENT *event )
{
    struct hosted_window *hw = find_hosted( event->window );
    WEX_WM_EVENT logical = *event, mapped;
    BOOL framed = hw && hw->host;

    if (event->type == WEX_WM_WITHDRAW && hw && !framed) remove_hosted( event->window );
    if (event->type != WEX_WM_MAP && event->type != WEX_WM_OBSERVED)
    {
        wm_callback( event, wm_context );
        return;
    }
    if (event->type != WEX_WM_OBSERVED) framed = FALSE;
    /* D6's tags serve per-monitor DPI, where WM_DPICHANGED places the frame. Without it the shell converts every
     * placement itself on the scale message: a tagged client-made change at the new scale was followed first and then
     * converted again, and the frame shrank by the ratio twice. Untagged, the observation is held as before D6. */
    if (framed && logical.scale && (wm_hosted_flags & WEX_WM_HOSTED_UNTAGGED))
    {
        logical.serial = 0;
        logical.scale = 0;
    }
    if (framed || !hw || !hw->host)
    {
        if (!hw) hw = get_hosted( event->window );
        if (hw)
        {
            hw->event = logical;
            hw->has_event = TRUE;
        }
    }
    map_event( &logical, framed ? hw->host : NULL, &mapped );
    wm_callback( &mapped, wm_context );
}

static LRESULT CALLBACK delivery_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_WEXHOST_DELIVER)
    {
        deliver_hosted( (const WEX_WM_EVENT *)lp );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static DWORD WINAPI wm_event_thread( void *arg )
{
    HWND delivery = arg;

    for (;;)
    {
        struct wm_next_event_params params;

        WEXHOST_CALL( wm_next_event, &params );
        if (params.event.type == WEX_WM_STOP) break;
        if (delivery) SendMessageW( delivery, WM_WEXHOST_DELIVER, 0, (LPARAM)&params.event );
        else wm_callback( &params.event, wm_context );
    }
    return 0;
}

/* Windows programs of the session that have the ordinary Wayland socket find the shell's through this value (BINT-44). The key is
 * volatile and one value stands for one session, so a second session of the user keeps its own. */
static char wm_socket_value[32];

static void publish_shell_socket(void)
{
    struct wm_shell_socket_params params = { { 0 } };
    HKEY key;

    WEXHOST_CALL( wm_shell_socket, &params );
    if (params.err) return;
    if (RegCreateKeyExW( HKEY_CURRENT_USER, L"Software\\Wine\\Wayland", 0, NULL, REG_OPTION_VOLATILE, KEY_SET_VALUE, NULL,
                         &key, NULL )) return;
    if (!RegSetValueExA( key, params.value, 0, REG_BINARY, (const BYTE *)params.data, params.size ))
        lstrcpyA( wm_socket_value, params.value );
    RegCloseKey( key );
}

static void withdraw_shell_socket(void)
{
    HKEY key;

    if (!wm_socket_value[0]) return;
    if (!RegOpenKeyExW( HKEY_CURRENT_USER, L"Software\\Wine\\Wayland", 0, KEY_SET_VALUE, &key ))
    {
        RegDeleteValueA( key, wm_socket_value );
        RegCloseKey( key );
    }
    wm_socket_value[0] = 0;
}

static DWORD wm_start( DWORD backend, UINT64 desktop_window, BOOL hosted, DWORD flags, WEX_WM_CALLBACK callback,
                       void *context )
{
    static const WCHAR delivery_class[] = L"WexWmDelivery";
    struct wm_start_ex_params params = { desktop_window, backend };
    WNDCLASSW cls = { 0 };
    HWND delivery = NULL;

    if (!unix_ready || !callback) return ERROR_NOT_SUPPORTED;
    lock_wm_lifetime();
    if (wm_thread && WaitForSingleObject( wm_thread, 0 ) == WAIT_OBJECT_0)
    {
        CloseHandle( wm_thread );
        wm_thread = NULL;
    }
    if (wm_thread) { LeaveCriticalSection( &wm_lifetime_lock ); return ERROR_ALREADY_EXISTS; }
    /* a backend that stopped on its own left the last hosted start's window and registry */
    if (wm_delivery && wm_hosted_thread == GetCurrentThreadId()) DestroyWindow( wm_delivery );
    wm_delivery = NULL;
    free_hosted();
    if (hosted)
    {
        cls.lpfnWndProc = delivery_proc;
        cls.hInstance = wexhost_instance;
        cls.lpszClassName = delivery_class;
        RegisterClassW( &cls );
        if (!(delivery = CreateWindowExW( 0, delivery_class, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, 0,
                                          wexhost_instance, NULL )))
        {
            LeaveCriticalSection( &wm_lifetime_lock );
            return GetLastError() ? GetLastError() : ERROR_NOT_ENOUGH_MEMORY;
        }
    }
    wm_callback = callback;
    wm_context = context;
    WEXHOST_CALL( wm_start_ex, &params );
    if (params.err)
    {
        if (delivery) DestroyWindow( delivery );
        wm_callback = NULL;
        wm_context = NULL;
        LeaveCriticalSection( &wm_lifetime_lock );
        return params.err;
    }
    {
        struct wm_capabilities_params caps = { 0 };
        WEXHOST_CALL( wm_capabilities, &caps );
        wm_logical = caps.backend == WEX_WM_BACKEND_WAYLAND;
    }
    wm_delivery = delivery;
    wm_hosted_thread = hosted ? GetCurrentThreadId() : 0;
    wm_hosted_flags = flags;
    wm_thread = CreateThread( NULL, 0, wm_event_thread, delivery, 0, NULL );
    if (!wm_thread)
    {
        struct wm_stop_params stop;
        WEXHOST_CALL( wm_stop, &stop );
        if (delivery) DestroyWindow( delivery );
        wm_delivery = NULL;
        wm_hosted_thread = 0;
        wm_callback = NULL;
        wm_context = NULL;
        LeaveCriticalSection( &wm_lifetime_lock );
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if (hosted && wm_logical) publish_shell_socket();
    LeaveCriticalSection( &wm_lifetime_lock );
    return ERROR_SUCCESS;
}

DWORD WINAPI WexWmStart( UINT64 desktop_window, WEX_WM_CALLBACK callback, void *context )
{
    return WexWmStartEx( WEX_WM_BACKEND_AUTO, desktop_window, callback, context );
}

DWORD WINAPI WexWmStartEx( DWORD backend, UINT64 desktop_window, WEX_WM_CALLBACK callback, void *context )
{
    return wm_start( backend, desktop_window, FALSE, 0, callback, context );
}

DWORD WINAPI WexWmStartHosted( DWORD backend, UINT64 desktop_window, DWORD flags, WEX_WM_CALLBACK callback,
                               void *context )
{
    if (flags & ~WEX_WM_HOSTED_UNTAGGED) return ERROR_INVALID_PARAMETER;
    return wm_start( backend, desktop_window, TRUE, flags, callback, context );
}

DWORD WINAPI WexWmSetHost( UINT64 window, HWND host )
{
    struct hosted_window *hw;

    if (!wm_hosted_thread) return ERROR_NOT_SUPPORTED;
    if (wm_hosted_thread != GetCurrentThreadId()) return ERROR_INVALID_THREAD_ID;
    /* the frame is gone: so is what it took (a new frame starts from its own MAP or OBSERVED) */
    if (!host)
    {
        remove_hosted( window );
        return ERROR_SUCCESS;
    }
    if (!(hw = get_hosted( window ))) return ERROR_NOT_ENOUGH_MEMORY;
    hw->host = host;
    return ERROR_SUCCESS;
}

DWORD WINAPI WexWmGetEvent( UINT64 window, WEX_WM_EVENT *event )
{
    struct hosted_window *hw;

    if (!event) return ERROR_INVALID_PARAMETER;
    memset( event, 0, sizeof(*event) );
    if (!wm_hosted_thread) return ERROR_NOT_SUPPORTED;
    if (wm_hosted_thread != GetCurrentThreadId()) return ERROR_INVALID_THREAD_ID;
    if (!(hw = find_hosted( window )) || !hw->has_event) return ERROR_NOT_FOUND;
    map_event( &hw->event, hw->host, event );
    return ERROR_SUCCESS;
}

DWORD WINAPI WexWmGetCapabilities( DWORD *backend, DWORD *capabilities )
{
    struct wm_capabilities_params params = {0};
    if (!backend || !capabilities) return ERROR_INVALID_PARAMETER;
    *backend = WEX_WM_BACKEND_AUTO;
    *capabilities = 0;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( wm_capabilities, &params );
    *backend = params.backend;
    *capabilities = params.capabilities;
    return params.err;
}

DWORD WINAPI WexWmBindHost( UINT64 window, HWND host, const RECT *client, const RECT *screen )
{
    DWORD backend, capabilities, err;
    UINT64 parent;
    if (!IsWindow( host )) return ERROR_INVALID_WINDOW_HANDLE;
    if ((err = WexWmGetCapabilities( &backend, &capabilities ))) return err;
    if (backend == WEX_WM_BACKEND_WAYLAND && (capabilities & WEX_WM_CAP_FOREIGN_FRAME))
        return wayland_host_bind(window,host);
    if (backend != WEX_WM_BACKEND_X11 || !(capabilities & WEX_WM_CAP_X11_PARENT))
        return ERROR_NOT_SUPPORTED;
    parent = (ULONG_PTR)GetPropW( host, L"__wine_x11_whole_window" );
    if (!parent) return ERROR_INVALID_WINDOW_HANDLE;
    return WexWmManage( window, parent, client, screen );
}

DWORD WINAPI WexWmGetNativeInfo( UINT64 window, WEX_NATIVE_WINDOW *info )
{
    struct wm_native_info_params params = {0};
    if (!info) return ERROR_INVALID_PARAMETER;
    memset(info, 0, sizeof(*info));
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.window = window;
    WEXHOST_CALL(wm_native_info, &params);
    if (!params.err) *info = params.info;
    return params.err;
}

DWORD WINAPI WexWmManage( UINT64 window, UINT64 parent, const RECT *client, const RECT *screen )
{
    struct wm_manage_params params;

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    memset( &params, 0, sizeof(params) );
    params.window = window;
    params.parent = parent;
    if (client) params.client = *client;
    if (screen) params.screen = *screen;
    WEXHOST_CALL( wm_manage, &params );
    return params.err;
}

static DWORD wm_window_call( unsigned int code, UINT64 window, const RECT *client, const RECT *screen, DWORD value )
{
    struct wm_window_params params;

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    memset( &params, 0, sizeof(params) );
    params.window = window;
    if (client) params.client = *client;
    if (screen) params.screen = *screen;
    params.value = value;
    __wine_unix_call( __wine_unixlib_handle, code, &params );
    return params.err;
}

DWORD WINAPI WexWmConfigure( UINT64 window, const RECT *client, const RECT *screen )
{
    DWORD backend, capabilities;
    if (!WexWmGetCapabilities(&backend,&capabilities) && backend == WEX_WM_BACKEND_WAYLAND)
        return wayland_host_configure(window);
    return wm_window_call( unix_wm_configure, window, client, screen, 0 );
}

DWORD WINAPI WexWmSetState( UINT64 window, DWORD states )
{
    return wm_window_call( unix_wm_set_state, window, NULL, NULL, states );
}

DWORD WINAPI WexWmClose( UINT64 window )
{
    return wm_window_call( unix_wm_close, window, NULL, NULL, 0 );
}

DWORD WINAPI WexWmSetClock( void *page, HANDLE event )
{
    struct wm_clock_params params = { (UINT64)(ULONG_PTR)page, (UINT64)(ULONG_PTR)event };
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( wm_clock, &params );
    return params.err;
}

DWORD WINAPI WexWmWaitFrame( UINT64 *generation, DWORD timeout_ms )
{
    struct wm_clock_wait_params params = { 0 };
    if (!generation) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.generation = *generation;
    params.timeout_ms = timeout_ms;
    WEXHOST_CALL( wm_clock_wait, &params );
    *generation = params.generation;
    return params.err;
}

static DWORD effect_scale( HWND hwnd )
{
    DWORD scale = (ULONG_PTR)GetPropW( hwnd, L"__wine_wayland_scale_120" ) * 1000 / 120;
    return scale ? scale : 1000;
}

/* AUTO keeps effects' historical XID-first rule even in a mixed session.
 * Lists/Peek can request one backend to preserve their original session policy.
 * Identity is independent of the inventory and can name any Wine window. */
static BOOL effect_identity( HWND hwnd, DWORD backend, struct wm_apply_effects_params *params )
{
    WCHAR name[40];
    ATOM atom;
    UINT i;

    if (backend != WEX_WM_BACKEND_WAYLAND)
        params->window = (ULONG_PTR)GetPropW( hwnd, L"__wine_x11_whole_window" );
    if (params->window)
    {
        params->backend = WEX_WM_BACKEND_X11;
        return TRUE;
    }
    if (backend == WEX_WM_BACKEND_X11) return FALSE;
    atom = (ATOM)(ULONG_PTR)GetPropW( hwnd, L"__wine_wayland_window_handle" );
    if (!atom || GlobalGetAtomNameW( atom, name, ARRAY_SIZE(name) ) != 32) return FALSE;
    for (i = 0; i < 32; i++) params->handle[i] = (char)name[i];
    params->backend = WEX_WM_BACKEND_WAYLAND;
    params->scale = effect_scale( hwnd );
    return TRUE;
}

/* The XID-first identity effects are applied to, so a completed entry can detect a backend or scale change. */
DWORD WINAPI WexWmGetEffectIdentity( HWND hwnd, WEX_WM_IDENTITY *identity )
{
    struct wm_apply_effects_params params = { 0 };
    if (!identity) return ERROR_INVALID_PARAMETER;
    memset( identity, 0, sizeof(*identity) );
    if (!effect_identity( hwnd, WEX_WM_BACKEND_AUTO, &params )) return ERROR_NOT_READY;
    identity->backend = params.backend;
    identity->window = params.window;
    memcpy( identity->handle, params.handle, sizeof(identity->handle) );
    identity->scale = params.scale;
    return ERROR_SUCCESS;
}

/* size is the caller's sizeof(WEX_WINDOW_EFFECT): fields after it are zero, so a shell built before the blend field
 * (52 bytes) and one built with it (56) both work against this wexhost. */
static DWORD apply_effects( HWND hwnd, const WEX_WINDOW_EFFECT *effect_in, DWORD size, WEX_WM_EFFECT_RESULT *result )
{
    struct wm_apply_effects_params params = { 0 };
    WEX_WINDOW_EFFECT copy = { 0 };
    const WEX_WINDOW_EFFECT *effect = &copy;
    RECT wr, cr;

    if (!result) return ERROR_INVALID_PARAMETER;
    result->scale = 0;
    result->retry = TRUE;
    if (!effect_in || size < FIELD_OFFSET(WEX_WINDOW_EFFECT, blend)) return ERROR_INVALID_PARAMETER;
    memcpy( &copy, effect_in, min( size, sizeof(copy) ) );
    if (effect->kind > WEX_EFFECT_GRADIENT) return ERROR_INVALID_PARAMETER;
    if (!effect_identity( hwnd, WEX_WM_BACKEND_AUTO, &params )) return ERROR_NOT_READY;
    params.effect = *effect;
    result->scale = params.scale;
    if (params.backend == WEX_WM_BACKEND_WAYLAND && effect->materials && effect->has_region)
    {
        params.effect.has_region = FALSE;
        if (GetWindowRect( hwnd, &wr ) && GetClientRect( hwnd, &cr ))
        {
            POINT origin = { 0, 0 };
            ClientToScreen( hwnd, &origin ); /* preserve the existing unchecked result */
            SetRect( &params.effect.region, effect->region.left + origin.x - wr.left,
                     effect->region.top + origin.y - wr.top,
                     effect->region.right + origin.x - wr.left,
                     effect->region.bottom + origin.y - wr.top );
            params.effect.has_region = TRUE;
        }
    }
    /* Match the legacy handle export's validation before Unix readiness. Atom
     * names are WCHARs; narrowing a malformed name can introduce an early NUL. */
    if (params.backend == WEX_WM_BACKEND_WAYLAND && strlen( params.handle ) != 32)
        params.err = ERROR_INVALID_PARAMETER;
    else if (!unix_ready) params.err = ERROR_NOT_SUPPORTED;
    else WEXHOST_CALL( wm_apply_effects, &params );
    result->retry = params.backend == WEX_WM_BACKEND_X11 ? !!params.err : params.err == ERROR_NOT_READY;
    return params.err;
}

/* The original export: the effect struct without the blend field */
DWORD WINAPI WexWmApplyEffects( HWND hwnd, const WEX_WINDOW_EFFECT *effect, WEX_WM_EFFECT_RESULT *result )
{
    return apply_effects( hwnd, effect, FIELD_OFFSET(WEX_WINDOW_EFFECT, blend), result );
}

/* With the caller's struct size, so the struct can grow: the shell resolves this export at run time and falls back to
 * the original one (no blend, the tint is drawn over) against a wexhost that does not have it. */
DWORD WINAPI WexWmApplyEffectsEx( HWND hwnd, const WEX_WINDOW_EFFECT *effect, DWORD size, WEX_WM_EFFECT_RESULT *result )
{
    return apply_effects( hwnd, effect, size, result );
}

/* The shadow of a class with CS_DROPSHADOW (D3), one call for both backends: the shell decides which windows and when;
 * the backend's own way is here. X11: the compositor's per-window shadow flag (compose.c). Wayland: a shadow-only
 * effect (no backdrop, square corners) that wexcomp draws for any window the shell flags. ERROR_NOT_READY: the window
 * has no identity yet (its surface is not there); the caller may ask again. */
DWORD WINAPI WexWmSetClassShadow( HWND hwnd, BOOL shadow )
{
    struct wm_apply_effects_params params = { 0 };
    WEX_WINDOW_EFFECT effect = { 0 };
    WEX_WM_EFFECT_RESULT result;

    if (!effect_identity( hwnd, WEX_WM_BACKEND_AUTO, &params )) return ERROR_NOT_READY;
    if (params.backend == WEX_WM_BACKEND_X11)
    {
        BOOL enabled = FALSE;   /* the X compositor may be off (the preference, or it failed to start) */
        if (WexCompositionGetEnabled( &enabled ) || !enabled) return ERROR_SUCCESS;
        return WexCompositionSetShadow( params.window, shadow );
    }
    effect.kind = WEX_EFFECT_NONE;
    effect.shadow = shadow ? WEX_SHADOW_CLASS : 0;   /* XP's class shadow, not the frame shadow of the Windows 10/11 or Aero style */
    return WexWmApplyEffects( hwnd, &effect, &result );
}

/* Only an explicitly adopted Wayland WM selects its handle transport. */
static DWORD thumbnail_backend(void)
{
    DWORD backend, capabilities;
    if (!WexWmGetCapabilities( &backend, &capabilities ) && backend == WEX_WM_BACKEND_WAYLAND)
        return backend;
    return WEX_WM_BACKEND_X11;
}

/* Wine pixels -> surface units: floor, nearest/ties away, or ceil. */
static INT thumbnail_coord( INT value, DWORD scale, int rounding )
{
    LONGLONG pixels = (LONGLONG)value * 1000;
    LONGLONG result = pixels / scale, remainder = pixels % scale;

    if (rounding < 0 && remainder < 0) result--;
    else if (rounding > 0 && remainder > 0) result++;
    else if (!rounding)
    {
        if (remainder * 2 >= scale) result++;
        else if (-remainder * 2 >= scale) result--;
    }
    if (result > INT32_MAX) return INT32_MAX;
    if (result < INT32_MIN) return INT32_MIN;
    return result;
}

/* Where a window's client area starts in the window, in pixels: rcDestination counts from there. */
static POINT client_origin( HWND hwnd )
{
    DPI_AWARENESS_CONTEXT context = SetThreadDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    WINDOWINFO info = { sizeof(info) };
    POINT origin = { 0, 0 };

    if (GetWindowInfo( hwnd, &info ))
    {
        origin.x = info.rcClient.left - info.rcWindow.left;
        origin.y = info.rcClient.top - info.rcWindow.top;
    }
    SetThreadDpiAwarenessContext( context );
    return origin;
}

/* Resolve on every poll, including unchanged broker revisions. X11 retains its
 * compose-side duplicate suppression; Wayland caches only successful sends. */
DWORD WINAPI WexWmApplyThumbnails( const WEX_WINDOW_THUMB *records, DWORD count )
{
    static WEX_WM_THUMB sent[WEX_THUMB_MAX];
    static DWORD sent_scales[WEX_THUMB_MAX][2], sent_count;
    static BOOL sent_valid;
    WEX_WM_THUMB out[WEX_THUMB_MAX] = { 0 };
    struct compose_thumb x11[WEX_THUMB_MAX] = { 0 };
    DWORD scales[WEX_THUMB_MAX][2] = { { 0 } };
    struct wm_thumbnails_params params = { 0 };
    DWORD backend = thumbnail_backend(), i, j, n = 0;

    if (count > WEX_THUMB_MAX || (count && !records)) return ERROR_INVALID_PARAMETER;
    /* Even a failed clear must not suppress the next resend after a restart. */
    if (!records || backend != WEX_WM_BACKEND_WAYLAND) sent_valid = FALSE;
    for (i = 0; i < count; i++)
    {
        struct wm_apply_effects_params dest = { 0 }, src = { 0 };
        const WEX_WINDOW_THUMB *t = &records[i];
        INT dest_rect[4];
        POINT origin;
        if (!effect_identity( t->dest, backend, &dest ) || !effect_identity( t->src, backend, &src ) ||
            dest.backend != backend || src.backend != backend) continue;
        origin = client_origin( t->dest );
        for (j = 0; j < 4; j++) dest_rect[j] = t->dest_rect[j] + (j & 1 ? origin.y : origin.x);
        if (backend == WEX_WM_BACKEND_X11)
        {
            x11[n].dest_window = dest.window;
            x11[n].src = src.window;
            x11[n].flags = t->flags;
            x11[n].opacity = t->opacity;
            memcpy( x11[n].dest, dest_rect, sizeof(dest_rect) );
            memcpy( x11[n].source, t->source_rect, sizeof(t->source_rect) );
        }
        else
        {
            memcpy( out[n].dest, dest.handle, 32 );
            memcpy( out[n].src, src.handle, 32 );
            out[n].flags = t->flags;
            out[n].opacity = t->opacity;
            scales[n][0] = dest.scale;
            scales[n][1] = src.scale;
            for (j = 0; j < 4; j++)
            {
                out[n].dest_rect[j] = thumbnail_coord( dest_rect[j], dest.scale, 0 );
                out[n].source_rect[j] = thumbnail_coord( t->source_rect[j], src.scale, j < 2 ? -1 : 1 );
            }
        }
        n++;
    }
    if (backend == WEX_WM_BACKEND_WAYLAND && records && sent_valid && n == sent_count &&
        !memcmp( out, sent, n * sizeof(*out) ) && !memcmp( scales, sent_scales, n * sizeof(*scales) ))
        return ERROR_SUCCESS;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.count = n;
    params.backend = backend;
    if (backend == WEX_WM_BACKEND_X11) params.x11_thumbs = records ? (UINT64)(ULONG_PTR)x11 : 0;
    else memcpy( params.records, out, n * sizeof(*out) );
    WEXHOST_CALL( wm_backend_thumbnails, &params );
    /* A failed flush may still have queued the new list. Do not let the old
     * successful list suppress a resend if the broker subsequently reverts. */
    if (params.err) sent_valid = FALSE;
    if (!params.err && backend == WEX_WM_BACKEND_WAYLAND && records)
    {
        memcpy( sent, out, sizeof(sent) );
        memcpy( sent_scales, scales, sizeof(sent_scales) );
        sent_count = n;
        sent_valid = TRUE;
    }
    return params.err;
}

struct window_peek
{
    struct wm_peek_params params;
    UINT64 windows[8];
    DWORD window_count, handle_count;
};

static BOOL CALLBACK peek_keep_window( HWND hwnd, LPARAM lparam )
{
    struct window_peek *peek = (struct window_peek *)lparam;
    struct wm_apply_effects_params identity = { 0 };
    DWORD pid;

    GetWindowThreadProcessId( hwnd, &pid );
    if (pid != GetCurrentProcessId() || !IsWindowVisible( hwnd )) return TRUE;
    /* Preserve the old keep collector's handle-first preference and its X11
     * early stop, even in mixed sessions. Both identities use the same helper. */
    if (effect_identity( hwnd, WEX_WM_BACKEND_WAYLAND, &identity ))
    {
        if (peek->handle_count < ARRAY_SIZE(peek->params.keep))
            memcpy( peek->params.keep[peek->handle_count++], identity.handle, 32 );
        return TRUE;
    }
    if (!effect_identity( hwnd, WEX_WM_BACKEND_X11, &identity )) return TRUE;
    peek->windows[peek->window_count++] = identity.window;
    return peek->window_count < ARRAY_SIZE(peek->windows);
}

DWORD WINAPI WexWmPeekWindow( HWND target, HWND picture )
{
    struct window_peek peek = { 0 };
    struct wm_apply_effects_params identity = { 0 };
    BOOL resolved = FALSE;

    peek.params.backend = thumbnail_backend();
    if (target || picture)
    {
        if (picture) resolved = effect_identity( picture, peek.params.backend, &identity ) && identity.backend == peek.params.backend;
        /* X11 historically falls back when the picture has no X window;
         * Wayland waits for the picture handle instead of exposing the target. */
        if (!resolved && (!picture || peek.params.backend == WEX_WM_BACKEND_X11) && target && !IsIconic( target ))
        {
            memset( &identity, 0, sizeof(identity) );
            resolved = effect_identity( target, peek.params.backend, &identity ) && identity.backend == peek.params.backend;
        }
        if (!resolved) return ERROR_NOT_READY;
        if (identity.backend == WEX_WM_BACKEND_X11) peek.params.x11_target = identity.window;
        else
        {
            if (strlen( identity.handle ) != 32) return ERROR_INVALID_PARAMETER;
            memcpy( peek.params.target, identity.handle, 32 );
        }
        EnumWindows( peek_keep_window, (LPARAM)&peek );
        peek.params.count = peek.params.backend == WEX_WM_BACKEND_X11 ? peek.window_count : peek.handle_count;
    }
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (peek.params.count) peek.params.x11_keep = (UINT64)(ULONG_PTR)peek.windows;
    WEXHOST_CALL( wm_backend_peek, &peek.params );
    return peek.params.err;
}

DWORD WINAPI WexWmFocus( UINT64 window )
{
    return wm_window_call( unix_wm_focus, window, NULL, NULL, 0 );
}

DWORD WINAPI WexWmRelease( UINT64 window, const RECT *screen )
{
    DWORD err=wayland_host_release(window);
    if (err) return err;
    return wm_window_call( unix_wm_release, window, NULL, screen, 0 );
}

DWORD WINAPI WexWmGetTitle( UINT64 window, WCHAR *title, DWORD count )
{
    struct wm_get_title_params params;

    if (!title || !count) return ERROR_INVALID_PARAMETER;
    title[0] = 0;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.window = window;
    WEXHOST_CALL( wm_get_title, &params );
    if (!params.err && !MultiByteToWideChar( CP_UTF8, 0, params.title, -1, title, count ))
    {
        title[count - 1] = 0;
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) title[0] = 0;
    }
    return params.err;
}

DWORD WINAPI WexWmGetIcon( HWND hwnd, UINT64 window, DWORD size, WEX_ICON *icon )
{
    struct wm_get_icon_params params;
    struct wm_apply_effects_params identity = { 0 };

    if (!icon || !icon->pixels) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    memset( &params, 0, sizeof(params) );
    if (!(params.window = window))
    {
        if (!effect_identity( hwnd, WEX_WM_BACKEND_AUTO, &identity )) return ERROR_NOT_READY;
        params.window = identity.window;
        lstrcpynA( params.handle, identity.handle, sizeof(params.handle) );
    }
    params.size = size;
    params.pixels = (ULONG_PTR)icon->pixels;
    params.max = icon->max;
    WEXHOST_CALL( wm_get_icon, &params );
    icon->width = params.width;
    icon->height = params.height;
    memcpy( icon->file, params.file, sizeof(icon->file) );
    return params.err;
}

void WINAPI WexWmStop( void )
{
    struct wm_stop_params params;

    MSG msg;

    if (!unix_ready) return;
    lock_wm_lifetime();
    if (!wm_thread) { LeaveCriticalSection( &wm_lifetime_lock ); return; }
    withdraw_shell_socket();
    wayland_host_stop();
    WEXHOST_CALL( wm_stop, &params );
    /* the event thread may be sending its last events to this thread */
    while (MsgWaitForMultipleObjects( 1, &wm_thread, FALSE, 5000, QS_SENDMESSAGE ) == WAIT_OBJECT_0 + 1)
        PeekMessageW( &msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE );
    if (WaitForSingleObject( wm_thread, 0 ) != WAIT_OBJECT_0)
    {
        SetLastError( ERROR_TIMEOUT );
        LeaveCriticalSection( &wm_lifetime_lock );
        return;
    }
    CloseHandle( wm_thread );
    wm_thread = NULL;
    if (wm_delivery) DestroyWindow( wm_delivery );
    wm_delivery = NULL;
    wm_hosted_thread = 0;
    free_hosted();
    SetLastError( ERROR_SUCCESS );
    LeaveCriticalSection( &wm_lifetime_lock );
}

void WINAPI WexAgentStop( void )
{
    struct agent_stop_params params;

    if (!unix_ready || !agent_thread) return;
    SetEvent( agent_stop_event );
    WEXHOST_CALL( agent_stop, &params );
    WaitForSingleObject( agent_thread, 5000 );
    CloseHandle( agent_thread );
    agent_thread = NULL;
}

DWORD WINAPI WexOobeGetComponents( char *buffer, DWORD size, DWORD *needed )
{
    struct oobe_components_params params = {0};
    if (needed) *needed = 0;
    if (!buffer && size) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.buffer = (ULONG_PTR)buffer;
    params.size = size;
    WEXHOST_CALL( oobe_get_components, &params );
    if (needed) *needed = params.needed;
    return params.err;
}

DWORD WINAPI WexOobeGetTerms( const char *verb, char *sha256, DWORD sha256_size, char *buffer, DWORD size, DWORD *needed )
{
    struct oobe_terms_params params = {0};
    if (needed) *needed = 0;
    if (!verb || !*verb) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.verb, verb, sizeof(params.verb) );
    params.buffer = (ULONG_PTR)buffer;
    params.size = size;
    WEXHOST_CALL( oobe_get_terms, &params );
    if (sha256 && sha256_size) lstrcpynA( sha256, params.sha256, sha256_size );
    if (needed) *needed = params.needed;
    return params.err;
}

DWORD WINAPI WexOobeInstall( const char *verb, const char *sha256, char *err_buf, DWORD err_size )
{
    struct oobe_install_params params = {0};
    if (!verb || !*verb || !sha256 || !*sha256) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.verb, verb, sizeof(params.verb) );
    lstrcpynA( params.sha256, sha256, sizeof(params.sha256) );
    WEXHOST_CALL( oobe_install, &params );
    if (err_buf && err_size) lstrcpynA( err_buf, params.err_buf, err_size );
    return params.err;
}

DWORD WINAPI WexOobeGetReceipts( char *buffer, DWORD size, DWORD *needed )
{
    struct oobe_receipts_params params = {0};
    if (needed) *needed = 0;
    if (!buffer && size) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.buffer = (ULONG_PTR)buffer;
    params.size = size;
    WEXHOST_CALL( oobe_get_receipts, &params );
    if (needed) *needed = params.needed;
    return params.err;
}

DWORD WINAPI WexOobeReviewInfo( const char *verb, ULONG64 *total, DWORD *packages, BOOL *cached )
{
    struct oobe_review_info_params params = {0};
    if (!verb || !*verb) return ERROR_INVALID_PARAMETER;
    if (total) *total = 0;
    if (packages) *packages = 0;
    if (cached) *cached = FALSE;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.verb, verb, sizeof(params.verb) );
    WEXHOST_CALL( oobe_review_info, &params );
    if (!params.err)
    {
        if (total) *total = params.total;
        if (packages) *packages = params.packages;
        if (cached) *cached = params.cached;
    }
    return params.err;
}

DWORD WINAPI WexOobeReviewStart( const char *verb, char *op_id, DWORD op_id_size, char *err_buf, DWORD err_size )
{
    struct oobe_review_start_params params = {0};
    if (!verb || !*verb) return ERROR_INVALID_PARAMETER;
    if (op_id && op_id_size) op_id[0] = 0;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.verb, verb, sizeof(params.verb) );
    WEXHOST_CALL( oobe_review_start, &params );
    if (!params.err && op_id && op_id_size) lstrcpynA( op_id, params.op_id, op_id_size );
    if (err_buf && err_size) lstrcpynA( err_buf, params.err_buf, err_size );
    return params.err;
}

DWORD WINAPI WexOobeReviewQuery( const char *op_id, char *status, DWORD status_size, ULONG64 *done,
                                 ULONG64 *total, char *fingerprint, DWORD fingerprint_size,
                                 char *err_buf, DWORD err_size )
{
    struct oobe_review_query_params params = {0};
    if (!op_id || !*op_id) return ERROR_INVALID_PARAMETER;
    if (status && status_size) status[0] = 0;
    if (done) *done = 0;
    if (total) *total = 0;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.op_id, op_id, sizeof(params.op_id) );
    WEXHOST_CALL( oobe_review_query, &params );
    if (!params.err)
    {
        if (status && status_size) lstrcpynA( status, params.status, status_size );
        if (done) *done = params.done;
        if (total) *total = params.total;
        if (fingerprint && fingerprint_size) lstrcpynA( fingerprint, params.fingerprint, fingerprint_size );
    }
    if (err_buf && err_size) lstrcpynA( err_buf, params.err_buf, err_size );
    return params.err;
}

DWORD WINAPI WexOobeReviewCancel( const char *op_id, char *err_buf, DWORD err_size )
{
    struct oobe_review_cancel_params params = {0};
    if (!op_id || !*op_id) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.op_id, op_id, sizeof(params.op_id) );
    WEXHOST_CALL( oobe_review_cancel, &params );
    if (err_buf && err_size) lstrcpynA( err_buf, params.err_buf, err_size );
    return params.err;
}

/* ---- sound (audio.c) ---- */

DWORD WINAPI WexAudioList( DWORD kind, WEX_AUDIO_ITEM *items, DWORD max, DWORD *count )
{
    struct audio_list_params params = { (ULONG_PTR)items, kind, max };

    if (!count || (!items && max)) return ERROR_INVALID_PARAMETER;
    *count = 0;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( audio_list, &params );
    *count = params.count;
    return params.err;
}

static DWORD audio_change( DWORD kind, DWORD index, DWORD what, DWORD value, INT balance )
{
    struct audio_set_params params = { kind, index, what, value, balance };

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( audio_set, &params );
    return params.err;
}

DWORD WINAPI WexAudioSetVolume( DWORD kind, DWORD index, DWORD volume, INT balance )
{
    return audio_change( kind, index, WEX_AUDIO_SET_VOLUME, volume, balance );
}

DWORD WINAPI WexAudioSetMute( DWORD kind, DWORD index, BOOL mute )
{
    return audio_change( kind, index, WEX_AUDIO_SET_MUTE, mute, 0 );
}

DWORD WINAPI WexAudioSetDefault( DWORD kind, DWORD index )
{
    if (index == WEX_AUDIO_DEFAULT) return ERROR_INVALID_PARAMETER;
    return audio_change( kind, index, WEX_AUDIO_SET_DEFAULT, 0, 0 );
}

/* ---- power schemes (idle.c, unixlib.c) ---- */

DWORD WINAPI WexIdleGet( DWORD *idle, BOOL *monitor_off )
{
    struct idle_get_params params = {0};

    if (idle) *idle = 0;
    if (monitor_off) *monitor_off = FALSE;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( idle_get, &params );
    if (idle) *idle = params.idle;
    if (monitor_off) *monitor_off = params.monitor_off;
    return params.err;
}

DWORD WINAPI WexMonitorTimeoutSet( DWORD seconds )
{
    struct monitor_timeout_params params = { seconds };

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( monitor_timeout_set, &params );
    return params.err;
}

DWORD WINAPI WexPowerInfoGet( WEX_POWER_INFO *info )
{
    struct power_info_get_params params;

    if (!info) return ERROR_INVALID_PARAMETER;
    memset( info, 0, sizeof(*info) );
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( power_info_get, &params );
    if (!params.err) *info = params.info;
    return params.err;
}

DWORD WINAPI WexPowerProfileSet( const char *profile )
{
    struct power_profile_set_params params = {0};

    if (!profile || !*profile) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    lstrcpynA( params.profile, profile, sizeof(params.profile) );
    WEXHOST_CALL( power_profile_set, &params );
    return params.err;
}

DWORD WINAPI WexSleepDelay( BOOL hold, BOOL *pending )
{
    struct sleep_delay_params params = { hold };

    if (pending) *pending = FALSE;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( sleep_delay, &params );
    if (pending) *pending = params.pending;
    return params.err;
}

DWORD WINAPI WexIdleInhibit( BOOL hold )
{
    struct power_hold_params params = { hold };

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( idle_inhibit, &params );
    return params.err;
}

DWORD WINAPI WexIdleReset( void )
{
    struct power_hold_params params = {0};

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( idle_reset, &params );
    return params.err;
}

DWORD WINAPI WexMonitorHold( BOOL hold )
{
    struct power_hold_params params = { hold };

    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( monitor_hold, &params );
    return params.err;
}

DWORD WINAPI WexExecutionStateGet( WEX_EXECUTION_STATE *state, HANDLE *event )
{
    struct execution_state_params params = { event != NULL };

    if (event) *event = NULL;
    if (!state) return ERROR_INVALID_PARAMETER;
    memset( state, 0, sizeof(*state) );
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( execution_state_get, &params );
    if (params.err) return params.err;
    state->state = params.state;
    state->display_count = params.display_count;
    state->system_count = params.system_count;
    if (event) *event = ULongToHandle( params.event );
    return ERROR_SUCCESS;
}

/* ---- updates (unixlib.c) ---- */

DWORD WINAPI WexUpdateStatus( WEX_UPDATE_STATUS *status )
{
    struct update_status_params *params;
    DWORD err;

    if (!status) return ERROR_INVALID_PARAMETER;
    memset( status, 0, sizeof(*status) );
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    if (!(params = calloc( 1, sizeof(*params) ))) return ERROR_NOT_ENOUGH_MEMORY;
    WEXHOST_CALL( update_status, params );
    err = params->err;
    if (!err) *status = params->status;
    free( params );
    return err;
}

DWORD WINAPI WexUpdateSetSettings( HWND owner, DWORD mode, DWORD day, DWORD hour, char *message, DWORD message_size )
{
    struct update_settings_params params = {0};

    if (message && message_size) message[0] = 0;
    if (mode > WEX_UPDATE_MODE_AUTO || day > 7 || hour > 23) return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.mode = mode;
    params.day = day;
    params.hour = hour;
    run_pumped( owner, unix_update_set_settings, &params );
    if (message && message_size) lstrcpynA( message, params.message, message_size );
    return params.err;
}

DWORD WINAPI WexUpdateCheck( void )
{
    struct update_action_params params = {0};
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( update_check, &params );
    return params.err;
}

DWORD WINAPI WexUpdateDownload( void )
{
    struct update_action_params params = {0};
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( update_download, &params );
    return params.err;
}

DWORD WINAPI WexUpdateInstallAtRestart( DWORD power_mode )
{
    struct update_action_params params = {0};
    if (power_mode != WEX_UPDATE_INSTALL_RESTART && power_mode != WEX_UPDATE_INSTALL_OFF)
        return ERROR_INVALID_PARAMETER;
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    params.value = power_mode;
    WEXHOST_CALL( update_install, &params );
    return params.err;
}

DWORD WINAPI WexUpdateCancel( void )
{
    struct update_action_params params = {0};
    if (!unix_ready) return ERROR_NOT_SUPPORTED;
    WEXHOST_CALL( update_cancel, &params );
    return params.err;
}
