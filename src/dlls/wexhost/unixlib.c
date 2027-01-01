/*
 * WineExplorer host services - Unix side: D-Bus clients for systemd timedate1 and a polkit agent
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * libdbus is loaded at run time (like mountmgr and winebth do), so a machine without it, or without the
 * target service, just reports ERROR_NOT_SUPPORTED and the caller hides the feature.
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

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <unistd.h>
#include <pthread.h>
#include <poll.h>
#include <stdint.h>
#include <sys/eventfd.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <pwd.h>
#include <grp.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/time.h>
#include <time.h>
#include <net/if.h>
#include <arpa/inet.h>
#ifdef SONAME_LIBDBUS_1
# include <dlfcn.h>
# include <dbus/dbus.h>
#endif

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winternl.h>

#include "wine/debug.h"
#include "wexhost_unix.h"
#include "child.h"
#include "wexutf8.h"

WINE_DEFAULT_DEBUG_CHANNEL( wexhost );

static int change_stop = -1, change_route = -1;

#ifdef SONAME_LIBDBUS_1

#define DBUS_FUNCS \
    DO_FUNC( dbus_bus_add_match ); \
    DO_FUNC( dbus_connection_get_dispatch_status ); \
    DO_FUNC( dbus_connection_get_is_connected ); \
    DO_FUNC( dbus_connection_get_unix_fd ); \
    DO_FUNC( dbus_connection_ref ); \
    DO_FUNC( dbus_bus_get_private ); \
    DO_FUNC( dbus_bus_name_has_owner ); \
    DO_FUNC( dbus_connection_close ); \
    DO_FUNC( dbus_connection_flush ); \
    DO_FUNC( dbus_connection_pop_message ); \
    DO_FUNC( dbus_connection_read_write ); \
    DO_FUNC( dbus_connection_send ); \
    DO_FUNC( dbus_connection_send_with_reply_and_block ); \
    DO_FUNC( dbus_connection_set_exit_on_disconnect ); \
    DO_FUNC( dbus_connection_unref ); \
    DO_FUNC( dbus_error_free ); \
    DO_FUNC( dbus_error_has_name ); \
    DO_FUNC( dbus_error_init ); \
    DO_FUNC( dbus_error_is_set ); \
    DO_FUNC( dbus_free ); \
    DO_FUNC( dbus_message_append_args ); \
    DO_FUNC( dbus_message_get_interface ); \
    DO_FUNC( dbus_message_get_destination ); \
    DO_FUNC( dbus_message_get_member ); \
    DO_FUNC( dbus_message_get_path ); \
    DO_FUNC( dbus_message_get_sender ); \
    DO_FUNC( dbus_message_get_type ); \
    DO_FUNC( dbus_message_iter_append_basic ); \
    DO_FUNC( dbus_message_iter_close_container ); \
    DO_FUNC( dbus_message_iter_get_arg_type ); \
    DO_FUNC( dbus_message_iter_get_basic ); \
    DO_FUNC( dbus_message_iter_get_fixed_array ); \
    DO_FUNC( dbus_message_iter_get_signature ); \
    DO_FUNC( dbus_message_iter_append_fixed_array ); \
    DO_FUNC( dbus_message_iter_init ); \
    DO_FUNC( dbus_message_iter_init_append ); \
    DO_FUNC( dbus_message_iter_next ); \
    DO_FUNC( dbus_message_iter_open_container ); \
    DO_FUNC( dbus_message_iter_recurse ); \
    DO_FUNC( dbus_message_new_error ); \
    DO_FUNC( dbus_message_new_method_call ); \
    DO_FUNC( dbus_message_new_method_return ); \
    DO_FUNC( dbus_message_ref ); \
    DO_FUNC( dbus_message_unref ); \
    DO_FUNC( dbus_threads_init_default ); \
    DO_FUNC( dbus_validate_utf8 )

#define DO_FUNC( f ) static typeof( f ) (*p_##f)
DBUS_FUNCS;
#undef DO_FUNC

static pthread_once_t dbus_once = PTHREAD_ONCE_INIT;
static BOOL dbus_loaded;

static typeof( dbus_message_iter_append_basic ) *append_basic_unchecked;

/* Both functions that put text into a message, in place of libdbus' own: with a string that is not UTF-8 those end the program (B352).
 * Leaving the value out would end it as well, when the container around it is closed. */
static dbus_bool_t append_basic_text( DBusMessageIter *iter, int type, const void *value )
{
    const char *text;
    dbus_bool_t ret;
    size_t len;
    char *copy;

    if (type != DBUS_TYPE_STRING || ((text = *(const char * const *)value) && wex_utf8_valid( text )))
        return append_basic_unchecked( iter, type, value );
    if (!(copy = strdup( text ? text : "" ))) return FALSE;
    WARN( "a text for D-Bus is not UTF-8, repaired\n" );   /* not shown: it can be a password */
    len = strlen( copy );
    wex_utf8_repair( copy );
    ret = append_basic_unchecked( iter, type, &copy );
    explicit_bzero( copy, len );
    free( copy );
    return ret;
}

/* basic types only */
static dbus_bool_t append_args_text( DBusMessage *msg, int type, ... )
{
    dbus_bool_t ret = TRUE;
    DBusMessageIter iter;
    va_list args;

    p_dbus_message_iter_init_append( msg, &iter );
    va_start( args, type );
    while (ret && type != DBUS_TYPE_INVALID)
    {
        ret = append_basic_text( &iter, type, va_arg( args, const void * ) );
        type = va_arg( args, int );
    }
    va_end( args );
    return ret;
}

static void load_dbus_once( void )
{
    void *handle;

    if (!(handle = dlopen( SONAME_LIBDBUS_1, RTLD_NOW ))) { WARN( "libdbus not available: %s\n", dlerror() ); return; }
#define DO_FUNC( f ) if (!(p_##f = dlsym( handle, #f ))) { ERR( "missing %s\n", #f ); return; }
    DBUS_FUNCS;
#undef DO_FUNC
    append_basic_unchecked = p_dbus_message_iter_append_basic;
    p_dbus_message_iter_append_basic = append_basic_text;
    p_dbus_message_append_args = append_args_text;
    if (!p_dbus_threads_init_default()) return;
    dbus_loaded = TRUE;
}

static BOOL load_dbus( void )
{
    pthread_once( &dbus_once, load_dbus_once );
    return dbus_loaded;
}

/* libdbus aborts the process when given a string that is not valid UTF-8 */
static BOOL valid_utf8( const char *s )
{
    return s && dbus_loaded && p_dbus_validate_utf8( s, NULL );
}

/* the bus names of our own root services (Boot1, TimeSync1: scripts/wexrootsvc.py) */
#define WEX_SERVICE_PREFIX "org.wineexplorer."

static DWORD map_error( DBusError *err )
{
    if (p_dbus_error_has_name( err, DBUS_ERROR_ACCESS_DENIED ) ||
        p_dbus_error_has_name( err, "org.freedesktop.PolicyKit1.Error.NotAuthorized" )) return ERROR_ACCESS_DENIED;
    if (p_dbus_error_has_name( err, "org.freedesktop.PolicyKit1.Error.Cancelled" )) return ERROR_CANCELLED;
    /* NetworkManager asks polkit itself and has names of its own for its no */
    if (p_dbus_error_has_name( err, "org.freedesktop.NetworkManager.PermissionDenied" ) ||
        p_dbus_error_has_name( err, "org.freedesktop.NetworkManager.Settings.PermissionDenied" ) ||
        p_dbus_error_has_name( err, "org.freedesktop.NetworkManager.Settings.Connection.PermissionDenied" ))
        return ERROR_ACCESS_DENIED;
    /* SetTime while network time is on, or a change of that is still under way */
    if (p_dbus_error_has_name( err, "org.freedesktop.timedate1.AutomaticTimeSyncEnabled" )) return ERROR_BUSY;
    /* our root services (scripts/wexrootsvc.py): org.wineexplorer.NAME.Error.KIND, the same kinds for all */
    if (err->name && !strncmp( err->name, WEX_SERVICE_PREFIX, strlen( WEX_SERVICE_PREFIX ) ))
    {
        const char *kind = strstr( err->name, ".Error." );

        if (kind)
        {
            kind += strlen( ".Error." );
            if (!strcmp( kind, "NotAuthorized" )) return ERROR_ACCESS_DENIED;
            if (!strcmp( kind, "Cancelled" )) return ERROR_CANCELLED;
            if (!strcmp( kind, "InvalidArgs" )) return ERROR_INVALID_PARAMETER;
        }
    }
    if (p_dbus_error_has_name( err, DBUS_ERROR_SERVICE_UNKNOWN ) || p_dbus_error_has_name( err, DBUS_ERROR_NAME_HAS_NO_OWNER ) ||
        p_dbus_error_has_name( err, DBUS_ERROR_NO_SERVER ) || p_dbus_error_has_name( err, DBUS_ERROR_DISCONNECTED ) ||
        p_dbus_error_has_name( err, DBUS_ERROR_FILE_NOT_FOUND ) || p_dbus_error_has_name( err, DBUS_ERROR_UNKNOWN_METHOD ))
        return ERROR_NOT_SUPPORTED;
    if (p_dbus_error_has_name( err, DBUS_ERROR_INVALID_ARGS )) return ERROR_INVALID_PARAMETER;
    if (p_dbus_error_has_name( err, DBUS_ERROR_NO_REPLY ) ||
        p_dbus_error_has_name( err, DBUS_ERROR_TIMEOUT )) return ERROR_TIMEOUT;
    WARN( "D-Bus error %s: %s\n", err->name, err->message );
    return ERROR_GEN_FAILURE;
}

static DBusConnection *system_bus;
static pthread_mutex_t bus_mutex = PTHREAD_MUTEX_INITIALIZER;

static DBusConnection *get_system_bus( void )
{
    DBusError err;
    DBusConnection *bus;

    pthread_mutex_lock( &bus_mutex );
    if (system_bus && !p_dbus_connection_get_is_connected( system_bus ))
    {
        p_dbus_connection_close( system_bus );
        p_dbus_connection_unref( system_bus );
        system_bus = NULL;
    }
    if (!system_bus && load_dbus())
    {
        p_dbus_error_init( &err );
        if ((system_bus = p_dbus_bus_get_private( DBUS_BUS_SYSTEM, &err )))
            p_dbus_connection_set_exit_on_disconnect( system_bus, FALSE );
        else
        {
            WARN( "cannot connect to the system bus: %s\n", err.message );
            p_dbus_error_free( &err );
        }
    }
    bus = system_bus ? p_dbus_connection_ref( system_bus ) : NULL;
    pthread_mutex_unlock( &bus_mutex );
    return bus;
}

/* How long a call may take, in milliseconds:
 * - reads (Get, List, Can) and NetworkManager's request for a scan: five seconds, except the reads of our own services,
 *   which may run a tool (Boot1's GetAll asks vintner twice, up to a minute each): two and a half minutes;
 * - changes of our own services: no limit of ours. They wait for polkit's password dialog and then do the work, which
 *   the service bounds itself (Boot1 publishes a generation, up to ten minutes);
 * - other changes: two minutes for polkit's password dialog. Neither a service failure nor user input can wait forever. */
static int call_timeout( DBusMessage *msg )
{
    const char *member = p_dbus_message_get_member( msg ), *destination = p_dbus_message_get_destination( msg );
    BOOL ours = destination && !strncmp( destination, WEX_SERVICE_PREFIX, strlen( WEX_SERVICE_PREFIX ) );
    BOOL read = member && (!strncmp( member, "Get", 3 ) || !strncmp( member, "List", 4 ) || !strncmp( member, "Can", 3 ));

    if (destination && !strcmp( destination, "org.wineexplorer.Update1" ))
        return (member && !strcmp( member, "SetSettings" )) ? 120000 : 3000;
    if (ours) return read ? 150000 : DBUS_TIMEOUT_INFINITE;
    /* a property (the power profile), logind's Inhibit and a Wi-Fi scan are answered without a question to the user */
    if (member && (!strcmp( member, "Set" ) || !strcmp( member, "Inhibit" ) || !strcmp( member, "RequestScan" ))) return 5000;
    if (read) return 5000;
    return 120000;
}

/* A method call on the system bus: the reply (when asked for) and a Win32 code. message, when given, receives the
 * service's own text for an error (empty on success), for the dialog that shows it. */
static DWORD call_bus( DBusMessage *msg, DBusMessage **reply_out, char *message, size_t size )
{
    DBusConnection *bus = get_system_bus();
    DBusMessage *reply;
    DBusError err;
    DWORD ret = ERROR_SUCCESS;

    if (message && size) message[0] = 0;
    if (!bus || !msg)
    {
        if (bus) p_dbus_connection_unref( bus );
        if (reply_out) *reply_out = NULL;
        return ERROR_NOT_SUPPORTED;
    }
    p_dbus_error_init( &err );
    reply = p_dbus_connection_send_with_reply_and_block( bus, msg, call_timeout( msg ), &err );
    if (!reply)
    {
        ret = map_error( &err );
        if (message && size && err.message) snprintf( message, size, "%s", err.message );
        p_dbus_error_free( &err );
    }
    if (reply_out) *reply_out = reply; else if (reply) p_dbus_message_unref( reply );
    p_dbus_connection_unref( bus );
    return ret;
}

static DWORD call_system( DBusMessage *msg, DBusMessage **reply_out )
{
    return call_bus( msg, reply_out, NULL, 0 );
}

/* A single signal connection, independent of synchronous method calls, serves
 * both trays. Only the PE watch thread reads it. Stop wakes its eventfd; close
 * runs after that thread has joined, so poll never sees recycled descriptors. */
static DBusConnection *change_bus;
static BOOL sleep_pending;   /* between logind's two PrepareForSleep signals; the watch thread writes it */
static BOOL change_connect( void )
{
    static const char *const matches[] =
    {
        "type='signal',sender='org.freedesktop.NetworkManager',path_namespace='/org/freedesktop/NetworkManager'",
        "type='signal',sender='org.freedesktop.UPower',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',path='/org/freedesktop/UPower'",
        "type='signal',sender='org.freedesktop.UPower',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',path='/org/freedesktop/UPower/devices/DisplayDevice'",
        "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.freedesktop.NetworkManager'",
        "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.freedesktop.UPower'",
        "type='signal',sender='org.freedesktop.login1',interface='org.freedesktop.login1.Manager',member='PrepareForSleep'",
        "type='signal',sender='org.wineexplorer.Update1',interface='org.wineexplorer.Update1',member='Changed',path='/org/wineexplorer/Update1'",
        "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.wineexplorer.Update1'"
    };
    DBusError error;
    unsigned int i;
    int fd;

    if (!load_dbus()) return FALSE;
    p_dbus_error_init( &error );
    change_bus = p_dbus_bus_get_private( DBUS_BUS_SYSTEM, &error );
    if (!change_bus) { p_dbus_error_free( &error ); return FALSE; }
    p_dbus_connection_set_exit_on_disconnect( change_bus, FALSE );
    for (i = 0; i < ARRAY_SIZE(matches); i++)
    {
        /* AddMatch's reply acknowledges subscription before the first read. */
        p_dbus_bus_add_match( change_bus, matches[i], &error );
        if (p_dbus_error_is_set( &error ))
        {
            p_dbus_error_free( &error );
            p_dbus_connection_close( change_bus );
            p_dbus_connection_unref( change_bus );
            change_bus = NULL;
            return FALSE;
        }
    }
    if (!p_dbus_connection_get_unix_fd( change_bus, &fd ) || fd < 0)
    {
        p_dbus_connection_close( change_bus );
        p_dbus_connection_unref( change_bus );
        change_bus = NULL;
        return FALSE;
    }
    return TRUE;
}

/* NameOwnerChanged from the bus itself. A match rule with a sender does not say so: it is for broadcasts, and any program can send a signal
 * of this name straight to a connection. The bus writes the sender into each message. */
static BOOL is_name_owner_changed( DBusMessage *msg )
{
    const char *member = p_dbus_message_get_member( msg );
    const char *iface = p_dbus_message_get_interface( msg );
    const char *sender = p_dbus_message_get_sender( msg );

    return p_dbus_message_get_type( msg ) == DBUS_MESSAGE_TYPE_SIGNAL && iface && member && sender &&
           !strcmp( sender, DBUS_SERVICE_DBUS ) && !strcmp( iface, DBUS_INTERFACE_DBUS ) && !strcmp( member, "NameOwnerChanged" );
}

static DWORD change_message( DBusMessage *msg )
{
    const char *member = p_dbus_message_get_member( msg );
    const char *iface = p_dbus_message_get_interface( msg );
    const char *path = p_dbus_message_get_path( msg );
    DBusMessageIter it;
    const char *name;

    if (p_dbus_message_get_type( msg ) != DBUS_MESSAGE_TYPE_SIGNAL || !member || !iface || !path) return 0;
    if (is_name_owner_changed( msg ) &&
        p_dbus_message_iter_init( msg, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_STRING)
    {
        p_dbus_message_iter_get_basic( &it, &name );
        if (!strcmp( name, "org.freedesktop.NetworkManager" )) return WEX_HOST_CHANGE_NETWORK;
        if (!strcmp( name, "org.freedesktop.UPower" )) return WEX_HOST_CHANGE_POWER;
        if (!strcmp( name, "org.wineexplorer.Update1" )) return WEX_HOST_CHANGE_UPDATE;
    }
    if (!strcmp( iface, "org.freedesktop.login1.Manager" ) && !strcmp( member, "PrepareForSleep" ) &&
        p_dbus_message_iter_init( msg, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_BOOLEAN)
    {
        dbus_bool_t starts;
        p_dbus_message_iter_get_basic( &it, &starts );
        __atomic_store_n( &sleep_pending, !!starts, __ATOMIC_RELEASE );
        return WEX_HOST_CHANGE_SLEEP;
    }
    if (!strcmp( iface, "org.wineexplorer.Update1" ) && !strcmp( member, "Changed" ) &&
        !strcmp( path, "/org/wineexplorer/Update1" ))
        return WEX_HOST_CHANGE_UPDATE;
    if ((!strcmp( member, "PropertiesChanged" ) || !strcmp( member, "StateChanged" ) ||
         !strcmp( member, "DeviceAdded" ) || !strcmp( member, "DeviceRemoved" ) ||
         !strcmp( member, "Updated" ) || !strcmp( member, "NewConnection" ) || !strcmp( member, "ConnectionRemoved" )) &&
        (!strcmp( path, "/org/freedesktop/NetworkManager" ) ||
         !strncmp( path, "/org/freedesktop/NetworkManager/", strlen("/org/freedesktop/NetworkManager/") )))
        return WEX_HOST_CHANGE_NETWORK;
    if (!strcmp( iface, "org.freedesktop.DBus.Properties" ) && !strcmp( member, "PropertiesChanged" ) &&
        (!strcmp( path, "/org/freedesktop/UPower" ) ||
         !strcmp( path, "/org/freedesktop/UPower/devices/DisplayDevice" ))) return WEX_HOST_CHANGE_POWER;
    return 0;
}

/* ------------------------------------------------------------------ timedate1 */

#define TD_DEST  "org.freedesktop.timedate1"
#define TD_PATH  "/org/freedesktop/timedate1"
#define TD_IFACE "org.freedesktop.timedate1"

static NTSTATUS unix_init_impl( void *args )
{
    struct init_params *params = args;
    DBusConnection *bus = get_system_bus();
    params->err = bus ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
    if (bus) p_dbus_connection_unref( bus );
    return STATUS_SUCCESS;
}

static NTSTATUS timedate_get( void *args )
{
    struct timedate_get_params *params = args;
    DBusMessage *msg, *reply;
    DBusMessageIter it, arr, entry, var;
    const char *iface = TD_IFACE;

    memset( &params->info, 0, sizeof(params->info) );
    msg = load_dbus() ? p_dbus_message_new_method_call( TD_DEST, TD_PATH, "org.freedesktop.DBus.Properties", "GetAll" ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID );
    params->err = call_system( msg, &reply );
    if (msg) p_dbus_message_unref( msg );
    if (params->err) return STATUS_SUCCESS;

    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &it, &arr );
        while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_DICT_ENTRY)
        {
            const char *key;
            p_dbus_message_iter_recurse( &arr, &entry );
            p_dbus_message_iter_get_basic( &entry, &key );
            p_dbus_message_iter_next( &entry );
            p_dbus_message_iter_recurse( &entry, &var );
            if (!strcmp( key, "Timezone" ) && p_dbus_message_iter_get_arg_type( &var ) == DBUS_TYPE_STRING)
            {
                const char *s;
                p_dbus_message_iter_get_basic( &var, &s );
                snprintf( params->info.timezone, sizeof(params->info.timezone), "%s", s );
            }
            else if (p_dbus_message_iter_get_arg_type( &var ) == DBUS_TYPE_BOOLEAN)
            {
                dbus_bool_t b;
                p_dbus_message_iter_get_basic( &var, &b );
                if (!strcmp( key, "NTP" )) params->info.ntp_enabled = b;
                else if (!strcmp( key, "CanNTP" )) params->info.can_ntp = b;
                else if (!strcmp( key, "NTPSynchronized" )) params->info.ntp_synchronized = b;
                else if (!strcmp( key, "LocalRTC" )) params->info.local_rtc = b;
            }
            p_dbus_message_iter_next( &arr );
        }
    }
    p_dbus_message_unref( reply );
    return STATUS_SUCCESS;
}

static DWORD send_set_time( const struct timedate_set_time_params *params )
{
    DBusMessage *msg;
    DWORD err;
    dbus_int64_t usec = params->unix_usec;
    dbus_bool_t relative = params->relative, interactive = TRUE;

    msg = load_dbus() ? p_dbus_message_new_method_call( TD_DEST, TD_PATH, TD_IFACE, "SetTime" ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_INT64, &usec, DBUS_TYPE_BOOLEAN, &relative,
                                         DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID );
    err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return err;
}

static NTSTATUS timedate_set_ntp( void *args );

/* On Windows the clock can be set while Internet time is on, and the new time stays until the next synchronization, days later.
 * timedated refuses it, and timesyncd would correct the clock at once: so network time goes off first, and on again only
 * when it has not reached a server yet (a computer that is not online). */
static NTSTATUS timedate_set_time( void *args )
{
    struct timedate_set_time_params *params = args;
    struct timedate_get_params before;
    struct timedate_set_ntp_params ntp = { FALSE };
    unsigned int i;

    if ((params->err = send_set_time( params )) != ERROR_BUSY) return STATUS_SUCCESS;
    timedate_get( &before );
    timedate_set_ntp( &ntp );
    if ((params->err = ntp.err)) return STATUS_SUCCESS;
    /* its unit is being stopped, and SetTime is refused until that is done */
    for (i = 0; i < 40 && (params->err = send_set_time( params )) == ERROR_BUSY; i++) usleep( 250000 );
    if (params->err || !before.info.ntp_synchronized)
    {
        ntp.enable = TRUE;
        timedate_set_ntp( &ntp );
    }
    return STATUS_SUCCESS;
}

static NTSTATUS timedate_set_tz( void *args )
{
    struct timedate_set_tz_params *params = args;
    DBusMessage *msg;
    const char *tz = params->timezone;
    dbus_bool_t interactive = TRUE;

    params->timezone[WEX_TZ_NAME_MAX - 1] = 0;
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if (!valid_utf8( tz )) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    msg = p_dbus_message_new_method_call( TD_DEST, TD_PATH, TD_IFACE, "SetTimezone" );
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &tz, DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID );
    params->err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

static NTSTATUS timedate_set_ntp( void *args )
{
    struct timedate_set_ntp_params *params = args;
    DBusMessage *msg;
    dbus_bool_t on = params->enable, interactive = TRUE;

    msg = load_dbus() ? p_dbus_message_new_method_call( TD_DEST, TD_PATH, TD_IFACE, "SetNTP" ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_BOOLEAN, &on, DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID );
    params->err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

static NTSTATUS timedate_list_tz( void *args )
{
    struct timedate_list_tz_params *params = args;
    DBusMessage *msg, *reply;
    DBusMessageIter it, arr;
    char *out = (char *)(ULONG_PTR)params->buffer;
    DWORD used = 0;

    params->needed = 0;
    msg = load_dbus() ? p_dbus_message_new_method_call( TD_DEST, TD_PATH, TD_IFACE, "ListTimezones" ) : NULL;
    params->err = call_system( msg, &reply );
    if (msg) p_dbus_message_unref( msg );
    if (params->err) return STATUS_SUCCESS;

    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &it, &arr );
        while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_STRING)
        {
            const char *s;
            size_t len;
            p_dbus_message_iter_get_basic( &arr, &s );
            len = strlen( s ) + 1;
            if (out && used + len < params->size) { memcpy( out + used, s, len - 1 ); out[used + len - 1] = '\n'; }
            used += len;
            p_dbus_message_iter_next( &arr );
        }
    }
    p_dbus_message_unref( reply );
    if (out && used < params->size) out[used] = 0;
    params->needed = used + 1;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ generic property access */

struct prop { const char *name; int type; void *out; size_t size; };   /* type: DBUS_TYPE_* */

/* GetAll(iface) on dest/path and store the listed properties */
static DWORD get_properties( const char *dest, const char *path, const char *iface, struct prop *props, int count )
{
    DBusMessage *msg, *reply;
    DBusMessageIter it, arr, entry, var;
    DWORD err;

    if (!load_dbus()) return ERROR_NOT_SUPPORTED;
    msg = p_dbus_message_new_method_call( dest, path, "org.freedesktop.DBus.Properties", "GetAll" );
    p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID );
    err = call_system( msg, &reply );
    p_dbus_message_unref( msg );
    if (err) return err;

    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &it, &arr );
        while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_DICT_ENTRY)
        {
            const char *key;
            int i;
            p_dbus_message_iter_recurse( &arr, &entry );
            p_dbus_message_iter_get_basic( &entry, &key );
            p_dbus_message_iter_next( &entry );
            p_dbus_message_iter_recurse( &entry, &var );
            for (i = 0; i < count; i++)
            {
                union { const char *s; dbus_bool_t b; double d; dbus_uint32_t u; dbus_int64_t x; dbus_uint64_t t; } v;
                if (strcmp( key, props[i].name ) || p_dbus_message_iter_get_arg_type( &var ) != props[i].type) continue;
                if (props[i].type == DBUS_TYPE_ARRAY)          /* "ay": copy the bytes as a string (e.g. an SSID) */
                {
                    DBusMessageIter sub;
                    const unsigned char *bytes = NULL;
                    int n = 0;
                    p_dbus_message_iter_recurse( &var, &sub );
                    if (p_dbus_message_iter_get_arg_type( &sub ) == DBUS_TYPE_BYTE)
                    {
                        p_dbus_message_iter_get_fixed_array( &sub, &bytes, &n );
                        n = min( n, (int)props[i].size - 1 );
                        if (n > 0) memcpy( props[i].out, bytes, n );
                        ((char *)props[i].out)[max( n, 0 )] = 0;
                    }
                    continue;
                }
                p_dbus_message_iter_get_basic( &var, &v );
                switch (props[i].type)
                {
                case DBUS_TYPE_STRING: case DBUS_TYPE_OBJECT_PATH:
                    snprintf( props[i].out, props[i].size, "%s", v.s ); break;
                case DBUS_TYPE_BOOLEAN: *(int *)props[i].out = v.b; break;
                case DBUS_TYPE_BYTE: *(unsigned char *)props[i].out = (unsigned char)v.u; break;
                case DBUS_TYPE_DOUBLE: *(double *)props[i].out = v.d; break;
                case DBUS_TYPE_INT32: case DBUS_TYPE_UINT32: *(dbus_uint32_t *)props[i].out = v.u; break;
                case DBUS_TYPE_INT64: *(dbus_int64_t *)props[i].out = v.x; break;
                case DBUS_TYPE_UINT64: *(dbus_uint64_t *)props[i].out = v.t; break;
                }
            }
            p_dbus_message_iter_next( &arr );
        }
    }
    p_dbus_message_unref( reply );
    return ERROR_SUCCESS;
}

/* ------------------------------------------------------------------ login1: power actions */

#define LOGIN_DEST  "org.freedesktop.login1"
#define LOGIN_PATH  "/org/freedesktop/login1"
#define LOGIN_IFACE "org.freedesktop.login1.Manager"

static const char *const power_methods[] = { "PowerOff", "Reboot", "Suspend", "Hibernate" };

static BOOL find_session_id( DBusConnection *conn, char *out, size_t size );

#define GDM_DEST "org.gnome.DisplayManager"
#define LIGHTDM_DEST "org.freedesktop.DisplayManager"
#define LIGHTDM_IFACE "org.freedesktop.DisplayManager.Seat"

/* Log off, Switch User and Lock: our own login session and the display manager's greeter */
static BOOL session_can( DWORD action )
{
    char session[64];
    const char *seat = getenv( "XDG_SEAT_PATH" );
    DBusConnection *bus = get_system_bus();
    BOOL result;

    if (!bus) return FALSE;
    if (action == WEX_POWER_LOGOFF) result = find_session_id( bus, session, sizeof(session) );
    else if (seat && p_dbus_bus_name_has_owner( bus, LIGHTDM_DEST, NULL )) result = TRUE;
    else result = action == WEX_POWER_SWITCHUSER && p_dbus_bus_name_has_owner( bus, GDM_DEST, NULL );
    p_dbus_connection_unref( bus );
    return result;
}

static DWORD session_do( DWORD action )
{
    const char *seat = getenv( "XDG_SEAT_PATH" );
    DBusConnection *bus = get_system_bus();
    DBusMessage *msg;
    DWORD err;

    if (!bus) return ERROR_NOT_SUPPORTED;
    if (action == WEX_POWER_LOGOFF)
    {
        char session[64];
        const char *id = session;

        if (!find_session_id( bus, session, sizeof(session) ))
        { p_dbus_connection_unref( bus ); return ERROR_NOT_SUPPORTED; }
        msg = p_dbus_message_new_method_call( LOGIN_DEST, LOGIN_PATH, LOGIN_IFACE, "TerminateSession" );
        if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &id, DBUS_TYPE_INVALID );
    }
    else if (seat && p_dbus_bus_name_has_owner( bus, LIGHTDM_DEST, NULL ))
        msg = p_dbus_message_new_method_call( LIGHTDM_DEST, seat, LIGHTDM_IFACE,
                                               action == WEX_POWER_LOCK ? "Lock" : "SwitchToGreeter" );
    else if (action == WEX_POWER_LOCK)
    { p_dbus_connection_unref( bus ); return ERROR_NOT_SUPPORTED; }
    else msg = p_dbus_message_new_method_call( GDM_DEST, "/org/gnome/DisplayManager/LocalDisplayFactory",
                                               "org.gnome.DisplayManager.LocalDisplayFactory", "CreateTransientDisplay" );
    p_dbus_connection_unref( bus );
    err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return err;
}

static NTSTATUS power_can( void *args )
{
    struct power_can_params *params = args;
    char name[32];
    DBusMessage *msg, *reply;
    DBusMessageIter it;
    const char *s;

    params->result = WEX_POWER_NO;
    if (params->action == WEX_POWER_LOGOFF || params->action == WEX_POWER_SWITCHUSER || params->action == WEX_POWER_LOCK)
    {
        params->err = load_dbus() ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
        if (!params->err && session_can( params->action )) params->result = WEX_POWER_YES;
        return STATUS_SUCCESS;
    }
    if (params->action >= ARRAYSIZE(power_methods)) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    snprintf( name, sizeof(name), "Can%s", power_methods[params->action] );
    msg = load_dbus() ? p_dbus_message_new_method_call( LOGIN_DEST, LOGIN_PATH, LOGIN_IFACE, name ) : NULL;
    params->err = call_system( msg, &reply );
    if (msg) p_dbus_message_unref( msg );
    if (params->err) return STATUS_SUCCESS;

    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_STRING)
    {
        p_dbus_message_iter_get_basic( &it, &s );
        if (!strcmp( s, "yes" )) params->result = WEX_POWER_YES;
        else if (!strcmp( s, "challenge" )) params->result = WEX_POWER_CHALLENGE;
    }
    p_dbus_message_unref( reply );
    return STATUS_SUCCESS;
}

static NTSTATUS power_do( void *args )
{
    struct power_do_params *params = args;
    DBusMessage *msg;
    dbus_bool_t interactive = TRUE;

    if (params->action == WEX_POWER_LOGOFF || params->action == WEX_POWER_SWITCHUSER || params->action == WEX_POWER_LOCK)
    {
        params->err = load_dbus() ? session_do( params->action ) : ERROR_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }
    if (params->action >= ARRAYSIZE(power_methods)) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    msg = load_dbus() ? p_dbus_message_new_method_call( LOGIN_DEST, LOGIN_PATH, LOGIN_IFACE, power_methods[params->action] ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID );
    params->err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ UPower: battery */

static NTSTATUS battery_get( void *args )
{
    struct battery_get_params *params = args;
    int present = 0, on_battery = 0, lid = 0;
    double percentage = 0;
    dbus_uint32_t state = 0;
    dbus_int64_t to_empty = 0, to_full = 0;
    struct prop root[] = { { "OnBattery", DBUS_TYPE_BOOLEAN, &on_battery, 0 } };
    struct prop disp[] = {
        { "IsPresent", DBUS_TYPE_BOOLEAN, &present, 0 }, { "Percentage", DBUS_TYPE_DOUBLE, &percentage, 0 },
        { "State", DBUS_TYPE_UINT32, &state, 0 }, { "TimeToEmpty", DBUS_TYPE_INT64, &to_empty, 0 },
        { "TimeToFull", DBUS_TYPE_INT64, &to_full, 0 } };

    memset( &params->info, 0, sizeof(params->info) );
    (void)lid;
    params->err = get_properties( "org.freedesktop.UPower", "/org/freedesktop/UPower", "org.freedesktop.UPower",
                                  root, ARRAYSIZE(root) );
    if (params->err) return STATUS_SUCCESS;
    params->err = get_properties( "org.freedesktop.UPower", "/org/freedesktop/UPower/devices/DisplayDevice",
                                  "org.freedesktop.UPower.Device", disp, ARRAYSIZE(disp) );
    if (params->err) return STATUS_SUCCESS;

    params->info.has_battery = present;
    params->info.on_battery = on_battery;
    params->info.percent = (DWORD)(percentage + 0.5);
    params->info.state = state;        /* 1 charging, 2 discharging, 3 empty, 4 fully charged, 5/6 pending */
    params->info.seconds_to_empty = (to_empty > 0) ? (int)to_empty : -1;
    params->info.seconds_to_full = (to_full > 0) ? (int)to_full : -1;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ power schemes: logind, the processor's profile */

/* TRUE when a colon separated list has the word */
static BOOL list_has( const char *list, const char *word )
{
    size_t len = strlen( word );
    const char *p = list;

    for (;;)
    {
        if (!strncmp( p, word, len ) && (!p[len] || p[len] == ':')) return TRUE;
        if (!(p = strchr( p, ':' ))) return FALSE;
        p++;
    }
}

/* power-profiles-daemon's names: the present one, and the one before version 0.20 */
static const struct { const char *dest, *path; } profile_services[] =
{
    { "org.freedesktop.UPower.PowerProfiles", "/org/freedesktop/UPower/PowerProfiles" },
    { "net.hadess.PowerProfiles", "/net/hadess/PowerProfiles" },
};

static NTSTATUS power_info_get( void *args )
{
    struct power_info_get_params *params = args;
    int active = 0, lid = 0;
    char blocked[256] = "";
    struct prop manager[] = {
        { "HandlePowerKey", DBUS_TYPE_STRING, params->info.power_key, sizeof(params->info.power_key) },
        { "HandleLidSwitch", DBUS_TYPE_STRING, params->info.lid_switch, sizeof(params->info.lid_switch) },
        { "BlockInhibited", DBUS_TYPE_STRING, blocked, sizeof(blocked) } };
    struct prop session[] = { { "Active", DBUS_TYPE_BOOLEAN, &active, 0 } };
    struct prop upower[] = { { "LidIsPresent", DBUS_TYPE_BOOLEAN, &lid, 0 } };
    struct prop profile[] = { { "ActiveProfile", DBUS_TYPE_STRING, params->info.profile, sizeof(params->info.profile) } };
    unsigned int i;

    memset( &params->info, 0, sizeof(params->info) );
    params->err = get_properties( LOGIN_DEST, LOGIN_PATH, LOGIN_IFACE, manager, ARRAYSIZE(manager) );
    if (params->err) return STATUS_SUCCESS;
    /* "auto": the caller's session, or the one of the user's screen for a process outside of it */
    get_properties( LOGIN_DEST, "/org/freedesktop/login1/session/auto", "org.freedesktop.login1.Session",
                    session, ARRAYSIZE(session) );
    get_properties( "org.freedesktop.UPower", "/org/freedesktop/UPower", "org.freedesktop.UPower", upower, ARRAYSIZE(upower) );
    for (i = 0; i < ARRAYSIZE(profile_services) && !params->info.profile[0]; i++)
        get_properties( profile_services[i].dest, profile_services[i].path, profile_services[i].dest,
                        profile, ARRAYSIZE(profile) );
    params->info.session_active = active;
    params->info.sleep_blocked = list_has( blocked, "sleep" ) || list_has( blocked, "idle" );
    params->info.has_lid = lid;
    return STATUS_SUCCESS;
}

static DWORD set_profile( unsigned int service, const char *profile )
{
    const char *iface = profile_services[service].dest, *name = "ActiveProfile";
    DBusMessageIter it, var;
    DBusMessage *msg;
    DWORD err;

    if (!valid_utf8( profile )) return ERROR_INVALID_PARAMETER;
    msg = p_dbus_message_new_method_call( profile_services[service].dest, profile_services[service].path,
                                          "org.freedesktop.DBus.Properties", "Set" );
    if (!msg) return ERROR_NOT_ENOUGH_MEMORY;
    p_dbus_message_iter_init_append( msg, &it );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_STRING, &iface );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_STRING, &name );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_VARIANT, "s", &var );
    p_dbus_message_iter_append_basic( &var, DBUS_TYPE_STRING, &profile );
    p_dbus_message_iter_close_container( &it, &var );
    err = call_system( msg, NULL );
    p_dbus_message_unref( msg );
    return err;
}

static NTSTATUS power_profile_set( void *args )
{
    struct power_profile_set_params *params = args;
    unsigned int i;

    params->profile[sizeof(params->profile) - 1] = 0;
    params->err = ERROR_NOT_SUPPORTED;
    if (!load_dbus()) return STATUS_SUCCESS;
    for (i = 0; i < ARRAYSIZE(profile_services) && params->err == ERROR_NOT_SUPPORTED; i++)
    {
        params->err = set_profile( i, params->profile );
        /* not every processor has "performance" */
        if (params->err && params->err != ERROR_NOT_SUPPORTED && !strcmp( params->profile, "performance" ))
            params->err = set_profile( i, "balanced" );
    }
    return STATUS_SUCCESS;
}

/* logind's inhibitors: a file descriptor, and the lock lasts until it is closed, by us or by the end of the process.
 * what: the kind, who, why and the mode */
static DWORD hold_inhibitor( int *lock_fd, const char *const what[4], BOOL hold )
{
    static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    DBusMessage *msg, *reply;
    DBusMessageIter it;
    unsigned int i;
    DWORD err = ERROR_SUCCESS;

    pthread_mutex_lock( &mutex );
    if (!hold)
    {
        if (*lock_fd >= 0) close( *lock_fd );
        *lock_fd = -1;
    }
    else if (*lock_fd < 0)
    {
        msg = load_dbus() ? p_dbus_message_new_method_call( LOGIN_DEST, LOGIN_PATH, LOGIN_IFACE, "Inhibit" ) : NULL;
        if (msg)
        {
            p_dbus_message_iter_init_append( msg, &it );
            for (i = 0; i < 4; i++) p_dbus_message_iter_append_basic( &it, DBUS_TYPE_STRING, &what[i] );
        }
        err = call_system( msg, &reply );
        if (msg) p_dbus_message_unref( msg );
        if (!err)
        {
            if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_UNIX_FD)
                p_dbus_message_iter_get_basic( &it, lock_fd );   /* a duplicate, ours to close; close on exec */
            else err = ERROR_GEN_FAILURE;
            p_dbus_message_unref( reply );
        }
    }
    pthread_mutex_unlock( &mutex );
    return err;
}

static NTSTATUS sleep_delay( void *args )
{
    static const char *const what[] = { "sleep", "WineExplorer", "The session is locked first", "delay" };
    static int lock_fd = -1;
    struct sleep_delay_params *params = args;

    params->pending = __atomic_load_n( &sleep_pending, __ATOMIC_ACQUIRE );
    params->err = hold_inhibitor( &lock_fd, what, params->hold );
    return STATUS_SUCCESS;
}

/* "idle" and not "sleep": the computer does not go to sleep by itself, but the user can still send it to sleep. logind
 * gives this lock to every account, also when nobody is logged on. */
static NTSTATUS idle_inhibit( void *args )
{
    static const char *const what[] = { "idle", "WineExplorer", "A Windows program keeps the computer awake", "block" };
    static int lock_fd = -1;
    struct power_hold_params *params = args;

    params->err = hold_inhibitor( &lock_fd, what, params->hold );
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ hostname1 */

#define HN_DEST  "org.freedesktop.hostname1"
#define HN_PATH  "/org/freedesktop/hostname1"
#define HN_IFACE "org.freedesktop.hostname1"

static NTSTATUS hostname_get( void *args )
{
    struct hostname_get_params *params = args;
    struct prop props[] = {
        { "StaticHostname", DBUS_TYPE_STRING, params->info.static_name, sizeof(params->info.static_name) },
        { "PrettyHostname", DBUS_TYPE_STRING, params->info.pretty_name, sizeof(params->info.pretty_name) },
        { "Hostname", DBUS_TYPE_STRING, params->info.transient_name, sizeof(params->info.transient_name) } };

    memset( &params->info, 0, sizeof(params->info) );
    params->err = get_properties( HN_DEST, HN_PATH, HN_IFACE, props, ARRAYSIZE(props) );
    return STATUS_SUCCESS;
}

static NTSTATUS hostname_set( void *args )
{
    struct hostname_set_params *params = args;
    DBusMessage *msg;
    const char *name = params->name;
    dbus_bool_t interactive = TRUE;

    params->name[sizeof(params->name) - 1] = 0;
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if (!valid_utf8( name )) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    msg = p_dbus_message_new_method_call( HN_DEST, HN_PATH, HN_IFACE,
                                          params->pretty ? "SetPrettyHostname" : "SetStaticHostname" );
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &name, DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID );
    params->err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ Updates: org.wineexplorer.Update1 */

#define UPDATE_DEST  "org.wineexplorer.Update1"
#define UPDATE_PATH  "/org/wineexplorer/Update1"
#define UPDATE_IFACE "org.wineexplorer.Update1"

static void read_update_items( DBusMessageIter *var, WEX_UPDATE_STATUS *st )
{
    DBusMessageIter arr, item;

    if (p_dbus_message_iter_get_arg_type( var ) != DBUS_TYPE_ARRAY) return;
    p_dbus_message_iter_recurse( var, &arr );
    while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_STRUCT && st->update_count < WEX_UPDATE_MAX_ITEMS)
    {
        WEX_UPDATE_ITEM *dst = &st->updates[st->update_count];
        const char *s;
        dbus_uint64_t sz = 0;

        p_dbus_message_iter_recurse( &arr, &item );
        if (p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_STRING) goto next;
        p_dbus_message_iter_get_basic( &item, &s );
        snprintf( dst->name, sizeof(dst->name), "%s", s ? s : "" );
        if (!p_dbus_message_iter_next( &item ) || p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_STRING) goto next;
        p_dbus_message_iter_get_basic( &item, &s );
        snprintf( dst->current_version, sizeof(dst->current_version), "%s", s ? s : "" );
        if (!p_dbus_message_iter_next( &item ) || p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_STRING) goto next;
        p_dbus_message_iter_get_basic( &item, &s );
        snprintf( dst->new_version, sizeof(dst->new_version), "%s", s ? s : "" );
        if (!p_dbus_message_iter_next( &item ) || p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_UINT64) goto next;
        p_dbus_message_iter_get_basic( &item, &sz );
        dst->size_bytes = sz;
        if (!p_dbus_message_iter_next( &item ) || p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_STRING) goto next;
        p_dbus_message_iter_get_basic( &item, &s );
        snprintf( dst->summary, sizeof(dst->summary), "%s", s ? s : "" );
        if (!p_dbus_message_iter_next( &item ) || p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_STRING) goto next;
        p_dbus_message_iter_get_basic( &item, &s );
        snprintf( dst->notes, sizeof(dst->notes), "%s", s ? s : "" );
        if (!p_dbus_message_iter_next( &item ) || p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_STRING) goto next;
        p_dbus_message_iter_get_basic( &item, &s );
        snprintf( dst->state, sizeof(dst->state), "%s", s ? s : "" );
        st->update_count++;
    next:
        p_dbus_message_iter_next( &arr );
    }
}

static void read_update_history( DBusMessageIter *var, WEX_UPDATE_STATUS *st )
{
    DBusMessageIter arr, item;

    if (p_dbus_message_iter_get_arg_type( var ) != DBUS_TYPE_ARRAY) return;
    p_dbus_message_iter_recurse( var, &arr );
    while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_STRUCT && st->history_count < WEX_UPDATE_MAX_HISTORY)
    {
        WEX_UPDATE_HISTORY_ITEM *dst = &st->history[st->history_count];
        const char *s;
        dbus_int64_t ts = 0;

        p_dbus_message_iter_recurse( &arr, &item );
        if (p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_INT64) goto next;
        p_dbus_message_iter_get_basic( &item, &ts );
        dst->timestamp = ts;
        if (!p_dbus_message_iter_next( &item ) || p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_STRING) goto next;
        p_dbus_message_iter_get_basic( &item, &s );
        snprintf( dst->name, sizeof(dst->name), "%s", s ? s : "" );
        if (!p_dbus_message_iter_next( &item ) || p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_STRING) goto next;
        p_dbus_message_iter_get_basic( &item, &s );
        snprintf( dst->version, sizeof(dst->version), "%s", s ? s : "" );
        if (!p_dbus_message_iter_next( &item ) || p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_STRING) goto next;
        p_dbus_message_iter_get_basic( &item, &s );
        snprintf( dst->action, sizeof(dst->action), "%s", s ? s : "" );
        if (!p_dbus_message_iter_next( &item ) || p_dbus_message_iter_get_arg_type( &item ) != DBUS_TYPE_STRING) goto next;
        p_dbus_message_iter_get_basic( &item, &s );
        snprintf( dst->result, sizeof(dst->result), "%s", s ? s : "" );
        st->history_count++;
    next:
        p_dbus_message_iter_next( &arr );
    }
}

static NTSTATUS update_status( void *args )
{
    struct update_status_params *params = args;
    DBusMessage *msg, *reply = NULL;
    DBusMessageIter it, arr, entry, var;

    memset( &params->status, 0, sizeof(params->status) );
    params->status.can_configure = TRUE;
    msg = load_dbus() ? p_dbus_message_new_method_call( UPDATE_DEST, UPDATE_PATH, UPDATE_IFACE, "Status" ) : NULL;
    params->err = call_system( msg, &reply );
    if (msg) p_dbus_message_unref( msg );
    if (params->err || !reply)
    {
        if (reply) p_dbus_message_unref( reply );
        return STATUS_SUCCESS;
    }
    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &it, &arr );
        while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_DICT_ENTRY)
        {
            const char *key = NULL;
            int type;

            p_dbus_message_iter_recurse( &arr, &entry );
            if (p_dbus_message_iter_get_arg_type( &entry ) != DBUS_TYPE_STRING) goto next_entry;
            p_dbus_message_iter_get_basic( &entry, &key );
            if (!p_dbus_message_iter_next( &entry ) || p_dbus_message_iter_get_arg_type( &entry ) != DBUS_TYPE_VARIANT) goto next_entry;
            p_dbus_message_iter_recurse( &entry, &var );
            type = p_dbus_message_iter_get_arg_type( &var );
            if (!strcmp( key, "updates" )) read_update_items( &var, &params->status );
            else if (!strcmp( key, "history" )) read_update_history( &var, &params->status );
            else if (type == DBUS_TYPE_UINT32)
            {
                dbus_uint32_t u = 0;
                p_dbus_message_iter_get_basic( &var, &u );
                if (!strcmp( key, "mode" )) params->status.mode = u;
                else if (!strcmp( key, "day" )) params->status.day = u;
                else if (!strcmp( key, "hour" )) params->status.hour = u;
                else if (!strcmp( key, "progress_percent" )) params->status.progress_percent = u > 100 ? 100 : u;
            }
            else if (type == DBUS_TYPE_BOOLEAN)
            {
                dbus_bool_t b = FALSE;
                p_dbus_message_iter_get_basic( &var, &b );
                if (!strcmp( key, "can_configure" )) params->status.can_configure = b != 0;
                else if (!strcmp( key, "has_updates" )) params->status.has_updates = b != 0;
                else if (!strcmp( key, "index_stale" )) params->status.index_stale = b != 0;
                else if (!strcmp( key, "restart_required" )) params->status.restart_required = b != 0;
                else if (!strcmp( key, "ready_to_install" )) params->status.ready_to_install = b != 0;
                else if (!strcmp( key, "can_cancel" )) params->status.can_cancel = b != 0;
            }
            else if (type == DBUS_TYPE_INT64)
            {
                dbus_int64_t x = 0;
                p_dbus_message_iter_get_basic( &var, &x );
                if (!strcmp( key, "last_check" )) params->status.last_check = x;
            }
            else if (type == DBUS_TYPE_UINT64)
            {
                dbus_uint64_t t = 0;
                p_dbus_message_iter_get_basic( &var, &t );
                if (!strcmp( key, "downloaded_bytes" )) params->status.downloaded_bytes = t;
                else if (!strcmp( key, "total_bytes" )) params->status.total_bytes = t;
            }
            else if (type == DBUS_TYPE_STRING)
            {
                const char *s = "";
                p_dbus_message_iter_get_basic( &var, &s );
                if (!s) s = "";
                if (!strcmp( key, "state" )) snprintf( params->status.state, sizeof(params->status.state), "%s", s );
                else if (!strcmp( key, "install_mode" )) snprintf( params->status.install_mode, sizeof(params->status.install_mode), "%s", s );
                else if (!strcmp( key, "current_item" )) snprintf( params->status.current_item, sizeof(params->status.current_item), "%s", s );
                else if (!strcmp( key, "error_code" )) snprintf( params->status.error_code, sizeof(params->status.error_code), "%s", s );
                else if (!strcmp( key, "error_detail" )) snprintf( params->status.error_detail, sizeof(params->status.error_detail), "%s", s );
            }
        next_entry:
            p_dbus_message_iter_next( &arr );
        }
    }
    p_dbus_message_unref( reply );
    if (params->status.mode > WEX_UPDATE_MODE_AUTO) params->status.mode = WEX_UPDATE_MODE_OFF;
    if (params->status.day > 7) params->status.day = 0;
    if (params->status.hour > 23) params->status.hour = 3;
    return STATUS_SUCCESS;
}

static NTSTATUS update_set_settings( void *args )
{
    struct update_settings_params *params = args;
    DBusMessage *msg;
    dbus_uint32_t mode = params->mode, day = params->day, hour = params->hour;
    dbus_bool_t interactive = TRUE;

    msg = load_dbus() ? p_dbus_message_new_method_call( UPDATE_DEST, UPDATE_PATH, UPDATE_IFACE, "SetSettings" ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_UINT32, &mode, DBUS_TYPE_UINT32, &day,
                                         DBUS_TYPE_UINT32, &hour, DBUS_TYPE_BOOLEAN, &interactive,
                                         DBUS_TYPE_INVALID );
    params->err = call_bus( msg, NULL, params->message, sizeof(params->message) );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

static NTSTATUS update_simple_call( struct update_action_params *params, const char *method )
{
    DBusMessage *msg;

    msg = load_dbus() ? p_dbus_message_new_method_call( UPDATE_DEST, UPDATE_PATH, UPDATE_IFACE, method ) : NULL;
    params->err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

static NTSTATUS update_check( void *args )
{
    return update_simple_call( args, "Check" );
}

static NTSTATUS update_download( void *args )
{
    return update_simple_call( args, "Download" );
}

static NTSTATUS update_install( void *args )
{
    struct update_action_params *params = args;
    const char *action = params->value == WEX_UPDATE_INSTALL_OFF ? "off" : "restart";
    DBusMessage *msg;

    msg = load_dbus() ? p_dbus_message_new_method_call( UPDATE_DEST, UPDATE_PATH, UPDATE_IFACE, "InstallAtRestart" ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &action, DBUS_TYPE_INVALID );
    params->err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

static NTSTATUS update_cancel( void *args )
{
    return update_simple_call( args, "Cancel" );
}

/* ------------------------------------------------------------------ Startup and Recovery: org.wineexplorer.Boot1 */

#define BOOT_DEST  "org.wineexplorer.Boot1"
#define BOOT_PATH  "/org/wineexplorer/Boot1"
#define BOOT_IFACE "org.wineexplorer.Boot1"

static NTSTATUS boot_get( void *args )
{
    struct boot_get_params *params = args;
    dbus_uint32_t menu = 0, recovery = 0;
    struct prop props[] = {
        { "OperatingSystem", DBUS_TYPE_STRING, params->info.os_name, sizeof(params->info.os_name) },
        { "HasLoader", DBUS_TYPE_BOOLEAN, &params->info.has_loader, sizeof(params->info.has_loader) },
        { "MenuTimeout", DBUS_TYPE_UINT32, &menu, sizeof(menu) },
        { "RecoveryEnabled", DBUS_TYPE_BOOLEAN, &params->info.recovery_enabled, sizeof(params->info.recovery_enabled) },
        { "RecoveryTimeout", DBUS_TYPE_UINT32, &recovery, sizeof(recovery) },
        { "AutoRestart", DBUS_TYPE_BOOLEAN, &params->info.auto_restart, sizeof(params->info.auto_restart) },
        { "HasOptions", DBUS_TYPE_BOOLEAN, &params->info.has_options, sizeof(params->info.has_options) },
        { "Options", DBUS_TYPE_STRING, params->info.options, sizeof(params->info.options) } };

    memset( &params->info, 0, sizeof(params->info) );
    params->err = get_properties( BOOT_DEST, BOOT_PATH, BOOT_IFACE, props, ARRAYSIZE(props) );
    params->info.menu_timeout = menu;
    params->info.recovery_timeout = recovery;
    return STATUS_SUCCESS;
}

static NTSTATUS boot_set( void *args )
{
    struct boot_set_params *params = args;
    DBusMessage *msg;
    dbus_uint32_t menu = params->menu_timeout, recovery = params->recovery_timeout;
    dbus_bool_t recovery_on = params->recovery_enabled != 0, restart = params->auto_restart != 0, interactive = TRUE;

    msg = load_dbus() ? p_dbus_message_new_method_call( BOOT_DEST, BOOT_PATH, BOOT_IFACE, "Apply" ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_UINT32, &menu, DBUS_TYPE_BOOLEAN, &recovery_on,
                                         DBUS_TYPE_UINT32, &recovery, DBUS_TYPE_BOOLEAN, &restart,
                                         DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID );
    params->err = call_bus( msg, NULL, params->message, sizeof(params->message) );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

static NTSTATUS boot_set_options( void *args )
{
    struct boot_set_options_params *params = args;
    DBusMessage *msg, *reply = NULL;
    const char *text = params->text;
    dbus_bool_t interactive = TRUE, published = FALSE;
    dbus_uint32_t generation = 0;

    params->text[sizeof(params->text) - 1] = 0;
    params->generation = 0;
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if (!valid_utf8( text )) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    msg = p_dbus_message_new_method_call( BOOT_DEST, BOOT_PATH, BOOT_IFACE, "SetOptions" );
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &text, DBUS_TYPE_BOOLEAN, &interactive,
                                         DBUS_TYPE_INVALID );
    params->err = call_bus( msg, &reply, params->message, sizeof(params->message) );
    if (msg) p_dbus_message_unref( msg );
    if (reply)
    {
        DBusMessageIter it;
        if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_BOOLEAN)
        {
            p_dbus_message_iter_get_basic( &it, &published );
            if (p_dbus_message_iter_next( &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_UINT32)
                p_dbus_message_iter_get_basic( &it, &generation );
        }
        if (published) params->generation = generation;
        p_dbus_message_unref( reply );
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ Internet Time: org.wineexplorer.TimeSync1 */

#define TS_DEST  "org.wineexplorer.TimeSync1"
#define TS_PATH  "/org/wineexplorer/TimeSync1"
#define TS_IFACE "org.wineexplorer.TimeSync1"

static NTSTATUS timesync_get( void *args )
{
    struct timesync_get_params *params = args;
    struct prop props[] = { { "Servers", DBUS_TYPE_STRING, params->servers, WEX_TIMESYNC_SERVERS_MAX + 1 } };

    memset( params->servers, 0, sizeof(params->servers) );
    params->err = get_properties( TS_DEST, TS_PATH, TS_IFACE, props, ARRAYSIZE(props) );
    return STATUS_SUCCESS;
}

static NTSTATUS timesync_set( void *args )
{
    struct timesync_set_params *params = args;
    DBusMessage *msg;
    const char *servers = params->servers;
    dbus_bool_t interactive = TRUE;

    params->servers[sizeof(params->servers) - 1] = 0;
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if (!valid_utf8( servers )) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    msg = p_dbus_message_new_method_call( TS_DEST, TS_PATH, TS_IFACE, "SetServers" );
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &servers, DBUS_TYPE_BOOLEAN, &interactive,
                                         DBUS_TYPE_INVALID );
    params->err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

static NTSTATUS timesync_now( void *args )
{
    struct timesync_now_params *params = args;
    DBusMessage *msg;
    dbus_bool_t interactive = TRUE;

    msg = load_dbus() ? p_dbus_message_new_method_call( TS_DEST, TS_PATH, TS_IFACE, "SyncNow" ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID );
    params->err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ files of root: org.wineexplorer.Files1 */

#define FILES_NAME "org.wineexplorer.Files1"

static NTSTATUS files_run( void *args )
{
    struct files_run_params *params = args;
    const char *verb = params->verb, *target = (const char *)(ULONG_PTR)params->target, *source;
    dbus_bool_t replace = !!params->replace, interactive = TRUE;
    DBusMessageIter it, list;
    DBusMessage *msg;

    params->err = ERROR_NOT_SUPPORTED;
    if (!load_dbus()) return STATUS_SUCCESS;
    params->err = ERROR_INVALID_PARAMETER;
    if (!valid_utf8( target )) return STATUS_SUCCESS;
    if (!(msg = p_dbus_message_new_method_call( FILES_NAME, "/org/wineexplorer/Files1", FILES_NAME, "Run" ))) return STATUS_SUCCESS;
    p_dbus_message_iter_init_append( msg, &it );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_STRING, &verb );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "s", &list );
    for (source = (const char *)(ULONG_PTR)params->sources; *source && valid_utf8( source ); source += strlen( source ) + 1)
        p_dbus_message_iter_append_basic( &list, DBUS_TYPE_STRING, &source );
    p_dbus_message_iter_close_container( &it, &list );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_STRING, &target );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_BOOLEAN, &replace );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_BOOLEAN, &interactive );
    if (!*source) params->err = call_bus( msg, NULL, params->message, sizeof(params->message) );
    p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ the app-service broker's session starter */

/* docs/uwp/APP_SERVICES.md: the session bus activates wex-appservice-start (installer/dbus/session), which starts
 * system32's appservicebroker.exe with the session's own token and owns this name while the broker runs. Activation
 * is the whole request: the caller passes nothing, and a second request while the name is owned starts nothing. */
#define APPSVC_START_NAME "org.wineexplorer.AppServiceStart1"

static NTSTATUS appsvc_start( void *args )
{
    struct appsvc_start_params *params = args;
    const char *name = APPSVC_START_NAME;
    dbus_uint32_t flags = 0;
    DBusConnection *bus;
    DBusMessage *msg, *reply;
    DBusError err;

    params->err = ERROR_NOT_SUPPORTED;
    /* never libdbus' autolaunch (dbus-launch) for a process outside a session */
    if (!getenv( "DBUS_SESSION_BUS_ADDRESS" ) || !load_dbus()) return STATUS_SUCCESS;
    p_dbus_error_init( &err );
    if (!(bus = p_dbus_bus_get_private( DBUS_BUS_SESSION, &err )))
    {
        WARN( "cannot connect to the session bus: %s\n", err.message );
        p_dbus_error_free( &err );
        return STATUS_SUCCESS;
    }
    p_dbus_connection_set_exit_on_disconnect( bus, FALSE );
    if ((msg = p_dbus_message_new_method_call( DBUS_SERVICE_DBUS, DBUS_PATH_DBUS, DBUS_INTERFACE_DBUS,
                                               "StartServiceByName" )))
    {
        p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &name, DBUS_TYPE_UINT32, &flags, DBUS_TYPE_INVALID );
        /* the reply comes once the starter owns the name (it has started the broker), or at once when it already
         * does (DBUS_START_REPLY_ALREADY_RUNNING): both are success, the caller then waits for the broker's pipe */
        if ((reply = p_dbus_connection_send_with_reply_and_block( bus, msg, 10000, &err )))
        {
            params->err = ERROR_SUCCESS;
            p_dbus_message_unref( reply );
        }
        else
        {
            params->err = map_error( &err );
            TRACE( "%s: %s\n", err.name, err.message );
            p_dbus_error_free( &err );
        }
        p_dbus_message_unref( msg );
    }
    p_dbus_connection_close( bus );
    p_dbus_connection_unref( bus );
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ AccountsService: the logged-in user */

/* the AccountsService object of the caller's account */
static DWORD own_user_path( char *path, size_t size )
{
    DBusMessage *msg, *reply;
    DBusMessageIter it;
    dbus_int64_t uid = getuid();
    DWORD err;

    path[0] = 0;
    msg = load_dbus() ? p_dbus_message_new_method_call( "org.freedesktop.Accounts", "/org/freedesktop/Accounts",
                                                        "org.freedesktop.Accounts", "FindUserById" ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_INT64, &uid, DBUS_TYPE_INVALID );
    err = call_system( msg, &reply );
    if (msg) p_dbus_message_unref( msg );
    if (err) return err;

    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_OBJECT_PATH)
    {
        const char *s;
        p_dbus_message_iter_get_basic( &it, &s );
        snprintf( path, size, "%s", s );
    }
    p_dbus_message_unref( reply );
    return path[0] ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

static NTSTATUS user_get( void *args )
{
    struct user_get_params *params = args;
    char path[128];
    struct prop props[] = {
        { "UserName", DBUS_TYPE_STRING, params->info.name, sizeof(params->info.name) },
        { "RealName", DBUS_TYPE_STRING, params->info.real_name, sizeof(params->info.real_name) },
        { "IconFile", DBUS_TYPE_STRING, params->info.icon_file, sizeof(params->info.icon_file) } };

    memset( &params->info, 0, sizeof(params->info) );
    if (!(params->err = own_user_path( path, sizeof(path) )))
        params->err = get_properties( "org.freedesktop.Accounts", path, "org.freedesktop.Accounts.User", props, ARRAYSIZE(props) );
    return STATUS_SUCCESS;
}

/* logind's users that have a session now (Welcome screen: "Logged on"), as "\nname\n" entries in out. logind lists a user
 * also after the last logoff, as "closing", for as long as a process of theirs runs, and "lingering" without any session */
static void logged_on_users( char *out, size_t size )
{
    DBusMessage *msg, *reply;
    DBusMessageIter it, arr, st;
    size_t used = 1;

    snprintf( out, size, "\n" );
    msg = p_dbus_message_new_method_call( LOGIN_DEST, LOGIN_PATH, LOGIN_IFACE, "ListUsers" );
    if (call_system( msg, &reply )) { if (msg) p_dbus_message_unref( msg ); return; }
    if (msg) p_dbus_message_unref( msg );
    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &it, &arr );
        while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_STRUCT)   /* (uid, name, path) */
        {
            const char *name, *path;
            char state[16] = "";
            struct prop props[] = { { "State", DBUS_TYPE_STRING, state, sizeof(state) } };
            int n;
            p_dbus_message_iter_recurse( &arr, &st );
            p_dbus_message_iter_next( &st );
            p_dbus_message_iter_get_basic( &st, &name );
            p_dbus_message_iter_next( &st );
            p_dbus_message_iter_get_basic( &st, &path );
            get_properties( LOGIN_DEST, path, "org.freedesktop.login1.User", props, ARRAYSIZE(props) );
            n = !state[0] || !strcmp( state, "active" ) || !strcmp( state, "online" ) ?
                snprintf( out + used, size - used, "%s\n", name ) : 0;
            if (n > 0 && used + n < size) used += n;
            p_dbus_message_iter_next( &arr );
        }
    }
    p_dbus_message_unref( reply );
}

static void one_line( char *text )
{
    for (; *text; text++) if (*text == '\t' || *text == '\n') *text = ' ';
}

/* The accounts the logon screen offers: AccountsService's cached users without system accounts and without locked
 * ones (they cannot log on; XP leaves disabled accounts off the Welcome screen too, and the built-in Administrator
 * stays locked while it has no password), one per line as "name\treal name\ticon file\tlogged on (0 or 1)\tsession"
 * (the session LightDM saved for the account, AccountsService's XSession, which may be empty). needed gets the size
 * including the terminating NUL. An account that is not in this list cannot log on at all, so a tab or a line break
 * in a full name, which users may be able to set for themselves, becomes a space (B350). */
static NTSTATUS users_list( void *args )
{
    struct users_list_params *params = args;
    char *out = (char *)(ULONG_PTR)params->buffer;
    DBusMessage *msg, *reply;
    DBusMessageIter it, arr;
    size_t used = 0;
    char logged[4096];

    params->needed = 0;
    if (load_dbus()) logged_on_users( logged, sizeof(logged) );
    msg = load_dbus() ? p_dbus_message_new_method_call( "org.freedesktop.Accounts", "/org/freedesktop/Accounts",
                                                        "org.freedesktop.Accounts", "ListCachedUsers" ) : NULL;
    params->err = call_system( msg, &reply );
    if (msg) p_dbus_message_unref( msg );
    if (params->err) return STATUS_SUCCESS;

    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &it, &arr );
        while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_OBJECT_PATH)
        {
            const char *path;
            char name[64] = "", real[128] = "", icon[260] = "", session[64] = "", line[600], key[80];
            int system = 0, locked = 0, n;
            struct prop props[] = {
                { "UserName", DBUS_TYPE_STRING, name, sizeof(name) },
                { "RealName", DBUS_TYPE_STRING, real, sizeof(real) },
                { "IconFile", DBUS_TYPE_STRING, icon, sizeof(icon) },
                { "SystemAccount", DBUS_TYPE_BOOLEAN, &system, 0 },
                { "Locked", DBUS_TYPE_BOOLEAN, &locked, 0 },
                { "XSession", DBUS_TYPE_STRING, session, sizeof(session) } };

            p_dbus_message_iter_get_basic( &arr, &path );
            p_dbus_message_iter_next( &arr );
            if (get_properties( "org.freedesktop.Accounts", path, "org.freedesktop.Accounts.User", props, ARRAYSIZE(props) )
                || system || locked || !name[0] || strpbrk( name, "\t\n" ))
                continue;
            one_line( real );
            if (strpbrk( icon, "\t\n" )) icon[0] = 0;
            if (strpbrk( session, "\t\n" )) session[0] = 0;
            snprintf( key, sizeof(key), "\n%s\n", name );
            n = snprintf( line, sizeof(line), "%s\t%s\t%s\t%d\t%s\n", name, real, icon, strstr( logged, key ) != NULL,
                          session );
            if (n <= 0 || n >= sizeof(line)) continue;
            if (out && used + n < params->size) memcpy( out + used, line, n );
            used += n;
        }
    }
    p_dbus_message_unref( reply );
    params->needed = used + 1;
    if (!out || used >= params->size) params->err = ERROR_MORE_DATA;
    else out[used] = 0;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ Setup: locale, accounts (setup.exe, oobe.exe)
 * The setup account is allowed these actions by installer/systemd/49-wexsetup.rules while Setup runs. */

#define ACC_DEST  "org.freedesktop.Accounts"
#define ACC_PATH  "/org/freedesktop/Accounts"
#define ACC_USER  "org.freedesktop.Accounts.User"
#define LOC_DEST  "org.freedesktop.locale1"
#define LOC_PATH  "/org/freedesktop/locale1"

/* crypt(3) SHA-512 with a random salt, for AccountsService SetPassword; libcrypt is loaded at run time */
static BOOL hash_password( const char *password, char *out, size_t size )
{
    static const char chars[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    static char *(*p_crypt)( const char *, const char * );
    unsigned char raw[16];
    char salt[3 + 16 + 2];
    const char *hash;
    FILE *f;
    int i;

    if (!p_crypt)
    {
        void *lib = dlopen( "libcrypt.so.1", RTLD_NOW );
        if (!lib) lib = dlopen( "libcrypt.so", RTLD_NOW );
        if (lib) p_crypt = dlsym( lib, "crypt" );
        if (!p_crypt) return FALSE;
    }
    if (!(f = fopen( "/dev/urandom", "rb" ))) return FALSE;
    i = fread( raw, 1, sizeof(raw), f );
    fclose( f );
    if (i != sizeof(raw)) return FALSE;
    strcpy( salt, "$6$" );
    for (i = 0; i < sizeof(raw); i++) salt[3 + i] = chars[raw[i] % 64];
    strcpy( salt + 3 + sizeof(raw), "$" );
    hash = p_crypt( password, salt );
    if (!hash || strncmp( hash, "$6$", 3 ) || strlen( hash ) >= size) return FALSE;   /* "*0" and the like: failure */
    strcpy( out, hash );
    return TRUE;
}

/* the AccountsService object of a user name */
/* ERROR_NO_SUCH_USER only when the accounts service says so; one that does not answer is another error */
static DWORD find_user( const char *name, char *path, size_t size )
{
    DBusMessage *msg, *reply;
    DBusMessageIter it;
    const char *s;
    DWORD err;

    if (!valid_utf8( name )) return ERROR_INVALID_PARAMETER;
    msg = p_dbus_message_new_method_call( ACC_DEST, ACC_PATH, "org.freedesktop.Accounts", "FindUserByName" );
    if (!msg) return ERROR_NOT_SUPPORTED;
    p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID );
    err = call_system( msg, &reply );
    if (err == ERROR_GEN_FAILURE) err = ERROR_NO_SUCH_USER;   /* org.freedesktop.Accounts.Error.Failed */
    if (!err)
    {
        err = ERROR_NO_SUCH_USER;
        if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_OBJECT_PATH)
        {
            p_dbus_message_iter_get_basic( &it, &s );
            if (snprintf( path, size, "%s", s ) < size) err = ERROR_SUCCESS;
        }
        p_dbus_message_unref( reply );
    }
    p_dbus_message_unref( msg );
    return err;
}

static DWORD call_user( const char *path, const char *method, int type, const void *value )
{
    DBusMessage *msg;
    DWORD err;

    if (type == DBUS_TYPE_STRING && !valid_utf8( *(const char *const *)value )) return ERROR_INVALID_PARAMETER;
    msg = p_dbus_message_new_method_call( ACC_DEST, path, ACC_USER, method );
    if (msg) p_dbus_message_append_args( msg, type, value, DBUS_TYPE_INVALID );
    err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return err;
}

static DWORD set_password( const char *path, char *password )
{
    char hash[256];
    const char *h = hash, *hint = "";
    DBusMessage *msg;
    DWORD err;

    if (!hash_password( password, hash, sizeof(hash) )) return ERROR_NOT_SUPPORTED;
    msg = p_dbus_message_new_method_call( ACC_DEST, path, ACC_USER, "SetPassword" );
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &h, DBUS_TYPE_STRING, &hint, DBUS_TYPE_INVALID );
    err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    explicit_bzero( hash, sizeof(hash) );
    return err;
}

/* locale1: SetLocale(["LANG=<locale>"]) and SetX11Keyboard(layout), which also sets the console keymap */
static NTSTATUS locale_set( void *args )
{
    struct locale_set_params *params = args;
    dbus_bool_t interactive = TRUE, convert = TRUE;
    DBusMessage *msg;

    params->locale[sizeof(params->locale) - 1] = params->layout[sizeof(params->layout) - 1] = 0;
    params->err = load_dbus() ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
    if (!params->err && (!valid_utf8( params->locale ) || !valid_utf8( params->layout )))
        params->err = ERROR_INVALID_PARAMETER;
    if (!params->err && params->locale[0])
    {
        char env[96];
        const char *s = env;
        DBusMessageIter it, arr;

        snprintf( env, sizeof(env), "LANG=%s", params->locale );
        msg = p_dbus_message_new_method_call( LOC_DEST, LOC_PATH, LOC_DEST, "SetLocale" );
        if (msg)
        {
            p_dbus_message_iter_init_append( msg, &it );
            p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "s", &arr );
            p_dbus_message_iter_append_basic( &arr, DBUS_TYPE_STRING, &s );
            p_dbus_message_iter_close_container( &it, &arr );
            p_dbus_message_iter_append_basic( &it, DBUS_TYPE_BOOLEAN, &interactive );
        }
        params->err = call_system( msg, NULL );
        if (msg) p_dbus_message_unref( msg );
    }
    if (!params->err && params->layout[0])
    {
        const char *layout = params->layout, *model = "pc105", *empty = "";
        msg = p_dbus_message_new_method_call( LOC_DEST, LOC_PATH, LOC_DEST, "SetX11Keyboard" );
        if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &layout, DBUS_TYPE_STRING, &model,
                                             DBUS_TYPE_STRING, &empty, DBUS_TYPE_STRING, &empty,
                                             DBUS_TYPE_BOOLEAN, &convert, DBUS_TYPE_BOOLEAN, &interactive,
                                             DBUS_TYPE_INVALID );
        params->err = call_system( msg, NULL );
        if (msg) p_dbus_message_unref( msg );
    }
    return STATUS_SUCCESS;
}

/* the Administrator password: root's password, through AccountsService (an empty one leaves root locked) */
static NTSTATUS root_pass_set( void *args )
{
    struct root_pass_set_params *params = args;
    char path[128];

    params->password[sizeof(params->password) - 1] = 0;
    if (!params->password[0]) params->err = ERROR_SUCCESS;
    else if (!load_dbus()) params->err = ERROR_NOT_SUPPORTED;
    else if (!(params->err = find_user( "root", path, sizeof(path) ))) params->err = set_password( path, params->password );
    explicit_bzero( params->password, sizeof(params->password) );
    return STATUS_SUCCESS;
}

/* CreateUser (account type 1: administrator, the sudo group), the WineExplorer session, and the password when one is
 * given; AccountsService copies /etc/skel, including the template Wine prefix, into the new home */
static NTSTATUS user_create( void *args )
{
    struct user_create_params *params = args;
    const char *name = params->name, *real = params->real_name, *session = "wine-explorer";
    dbus_int32_t type = params->account_type;
    DBusMessage *msg;
    char path[128];

    params->name[sizeof(params->name) - 1] = params->real_name[sizeof(params->real_name) - 1] = 0;
    params->password[sizeof(params->password) - 1] = 0;
    if (!load_dbus()) params->err = ERROR_NOT_SUPPORTED;
    else if (!name[0] || !valid_utf8( name ) || !valid_utf8( real )) params->err = ERROR_INVALID_PARAMETER;
    else
    {
        params->err = find_user( name, path, sizeof(path) );
        if (!params->err && !params->begun) params->err = ERROR_USER_EXISTS;
        else if (!params->err)
        {
            /* an earlier call began it, and its reply came too late: what CreateUser had to do */
            params->err = call_user( path, "SetRealName", DBUS_TYPE_STRING, &real );
            if (!params->err) params->err = call_user( path, "SetAccountType", DBUS_TYPE_INT32, &type );
        }
        else if (params->err == ERROR_NO_SUCH_USER)
        {
            msg = p_dbus_message_new_method_call( ACC_DEST, ACC_PATH, "org.freedesktop.Accounts", "CreateUser" );
            if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &real,
                                                 DBUS_TYPE_INT32, &type, DBUS_TYPE_INVALID );
            params->err = call_system( msg, NULL );
            if (msg) p_dbus_message_unref( msg );
            if (!params->err) params->err = find_user( name, path, sizeof(path) );
        }
        if (!params->err) params->err = call_user( path, "SetXSession", DBUS_TYPE_STRING, &session );
        if (!params->err)
        {
            call_user( path, "SetSession", DBUS_TYPE_STRING, &session );   /* (not every version has it) */
            if (params->password[0]) params->err = set_password( path, params->password );
            else
            {
                /* no password: logs on without one, as on Windows (useradd leaves the account locked) */
                dbus_int32_t mode = 2;
                params->err = call_user( path, "SetPasswordMode", DBUS_TYPE_INT32, &mode );
            }
        }
    }
    explicit_bzero( params->password, sizeof(params->password) );
    return STATUS_SUCCESS;
}

/* the user's session and automatic logon (AccountsService writes the display manager's setting) */
static NTSTATUS user_set_session( void *args )
{
    struct user_set_session_params *params = args;
    const char *session = params->session;
    dbus_bool_t autologin = params->autologin;
    char path[128];

    params->name[sizeof(params->name) - 1] = params->session[sizeof(params->session) - 1] = 0;
    if (!load_dbus()) params->err = ERROR_NOT_SUPPORTED;
    else if (!valid_utf8( params->name ) || !valid_utf8( session )) params->err = ERROR_INVALID_PARAMETER;
    else if (!(params->err = find_user( params->name, path, sizeof(path) )))
    {
        params->err = session[0] ? call_user( path, "SetXSession", DBUS_TYPE_STRING, &session ) : ERROR_SUCCESS;
        if (!params->err) params->err = call_user( path, "SetAutomaticLogin", DBUS_TYPE_BOOLEAN, &autologin );
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ User Accounts (nusrmgr.cpl)
 * Reading one account, and the two changes netapi32 has no call for: the picture, and deleting an account with its files.
 * AccountsService asks polkit: nothing for the own picture, an administrator for the rest. */

static BOOL valid_account_query( const char *name )
{
    const unsigned char *p;

    if (!valid_utf8( name )) return FALSE;
    for (p = (const unsigned char *)name; *p; p++)
        if (*p < 0x20 || *p == 0x7f) return FALSE;
    return TRUE;
}

static DWORD account_path( const char *name, char *path, size_t size )
{
    if (!load_dbus()) return ERROR_NOT_SUPPORTED;
    if (!name[0]) return own_user_path( path, size );
    if (!valid_account_query( name )) return ERROR_INVALID_PARAMETER;
    return find_user( name, path, size );
}

/* A user is in the group nopasswdlogin if and only if the password is empty (docs/BLANK_PASSWORDS.md); the shadow file
 * itself is root's to read. */
static BOOL password_is_blank( const char *name )
{
    struct group group, *found = NULL;
    char buffer[16384], **member;

    if (getgrnam_r( "nopasswdlogin", &group, buffer, sizeof(buffer), &found ) || !found) return FALSE;
    for (member = group.gr_mem; *member; member++) if (!strcmp( *member, name )) return TRUE;
    return FALSE;
}

static BOOL is_logged_on( const char *name )
{
    char logged[4096], key[80];

    logged_on_users( logged, sizeof(logged) );
    snprintf( key, sizeof(key), "\n%s\n", name );
    return strstr( logged, key ) != NULL;
}

/* when the caller's login session began, in microseconds since 1970; 0 when logind does not say */
static dbus_uint64_t session_start_time( void )
{
    DBusConnection *bus = get_system_bus();
    DBusMessage *msg, *reply = NULL;
    DBusMessageIter it;
    char session[64], path[128] = "";
    const char *id = session, *s;
    dbus_uint64_t usec = 0;
    struct prop props[] = { { "Timestamp", DBUS_TYPE_UINT64, &usec, 0 } };

    if (!bus) return 0;
    if (find_session_id( bus, session, sizeof(session) ) &&
        (msg = p_dbus_message_new_method_call( LOGIN_DEST, LOGIN_PATH, LOGIN_IFACE, "GetSession" )))
    {
        p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &id, DBUS_TYPE_INVALID );
        if (!call_system( msg, &reply ) && p_dbus_message_iter_init( reply, &it ) &&
            p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_OBJECT_PATH)
        {
            p_dbus_message_iter_get_basic( &it, &s );
            snprintf( path, sizeof(path), "%s", s );
        }
        if (reply) p_dbus_message_unref( reply );
        p_dbus_message_unref( msg );
    }
    p_dbus_connection_unref( bus );
    if (path[0]) get_properties( LOGIN_DEST, path, "org.freedesktop.login1.Session", props, ARRAYSIZE(props) );
    return usec;
}

static NTSTATUS account_get( void *args )
{
    struct account_get_params *params = args;
    WEX_ACCOUNT *info = &params->info;
    dbus_uint64_t uid = 0;
    dbus_int32_t type = 0;
    char path[128];
    struct prop props[] = {
        { "UserName", DBUS_TYPE_STRING, info->name, sizeof(info->name) },
        { "RealName", DBUS_TYPE_STRING, info->real_name, sizeof(info->real_name) },
        { "IconFile", DBUS_TYPE_STRING, info->icon_file, sizeof(info->icon_file) },
        { "Uid", DBUS_TYPE_UINT64, &uid, 0 },
        { "AccountType", DBUS_TYPE_INT32, &type, 0 } };

    params->name[sizeof(params->name) - 1] = 0;
    memset( info, 0, sizeof(*info) );
    if ((params->err = account_path( params->name, path, sizeof(path) ))) return STATUS_SUCCESS;
    if ((params->err = get_properties( ACC_DEST, path, ACC_USER, props, ARRAYSIZE(props) ))) return STATUS_SUCCESS;
    info->uid = uid;
    info->admin = type == 1;
    info->blank = password_is_blank( info->name );
    info->logged_on = is_logged_on( info->name );
    if (!params->name[0]) info->logon_time = session_start_time();
    return STATUS_SUCCESS;
}

static DWORD check_picture_file( const char *path )
{
    unsigned char header[12];
    struct stat st;
    ssize_t n;
    int fd;

    if (path[0] != '/') return ERROR_INVALID_PARAMETER;
    fd = open( path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK );
    if (fd < 0) return errno == EACCES || errno == EPERM || errno == ELOOP ? ERROR_ACCESS_DENIED : ERROR_FILE_NOT_FOUND;
    if (fstat( fd, &st ) || !S_ISREG( st.st_mode ) || st.st_size <= 0 || st.st_size > 1024 * 1024)
    { close( fd ); return ERROR_INVALID_PARAMETER; }
    n = read( fd, header, sizeof(header) );
    close( fd );
    if (n >= 8 && !memcmp( header, "\x89PNG\r\n\x1a\n", 8 )) return ERROR_SUCCESS;
    if (n >= 3 && header[0] == 0xff && header[1] == 0xd8 && header[2] == 0xff) return ERROR_SUCCESS;
    if (n >= 6 && (!memcmp( header, "GIF87a", 6 ) || !memcmp( header, "GIF89a", 6 ))) return ERROR_SUCCESS;
    if (n >= 2 && header[0] == 'B' && header[1] == 'M') return ERROR_SUCCESS;
    return ERROR_INVALID_PARAMETER;
}

static NTSTATUS account_set_picture( void *args )
{
    struct account_set_picture_params *params = args;
    const char *file = params->path;
    char path[128];

    params->name[sizeof(params->name) - 1] = params->path[sizeof(params->path) - 1] = 0;
    if ((params->err = check_picture_file( file ))) return STATUS_SUCCESS;
    if (!(params->err = account_path( params->name, path, sizeof(path) )))
        params->err = call_user( path, "SetIconFile", DBUS_TYPE_STRING, &file );
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ NetworkManager */

#define NM_DEST   "org.freedesktop.NetworkManager"
#define NM_PATH   "/org/freedesktop/NetworkManager"
#define NM_IFACE  "org.freedesktop.NetworkManager"
#define NM_DEV    "org.freedesktop.NetworkManager.Device"
#define NM_WIRED  "org.freedesktop.NetworkManager.Device.Wired"
#define NM_WIFI   "org.freedesktop.NetworkManager.Device.Wireless"
#define NM_AP     "org.freedesktop.NetworkManager.AccessPoint"

#define NM_DEVICE_TYPE_ETHERNET 1
#define NM_DEVICE_TYPE_WIFI     2
#define NM_DEVICE_STATE_ACTIVATED 100

#define AP_FLAG_PRIVACY   0x1
#define SEC_PSK           0x100
#define SEC_8021X         0x200
#define SEC_SAE           0x400

#define MAX_DEVICES 16

struct nm_device { char path[128]; char name[32]; char driver[32]; dbus_uint32_t type, state; };

/* All devices we care about (Ethernet and Wi-Fi). */
static int nm_get_devices( struct nm_device *devs, int max )
{
    DBusMessage *msg, *reply;
    DBusMessageIter it, arr;
    int count = 0;

    msg = load_dbus() ? p_dbus_message_new_method_call( NM_DEST, NM_PATH, NM_IFACE, "GetDevices" ) : NULL;
    if (call_system( msg, &reply )) { if (msg) p_dbus_message_unref( msg ); return -1; }
    p_dbus_message_unref( msg );

    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &it, &arr );
        while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_OBJECT_PATH && count < max)
        {
            const char *path;
            struct nm_device *d = &devs[count];
            struct prop props[] = {
                { "Interface", DBUS_TYPE_STRING, d->name, sizeof(d->name) },
                { "Driver", DBUS_TYPE_STRING, d->driver, sizeof(d->driver) },
                { "DeviceType", DBUS_TYPE_UINT32, &d->type, 0 },
                { "State", DBUS_TYPE_UINT32, &d->state, 0 } };

            p_dbus_message_iter_get_basic( &arr, &path );
            memset( d, 0, sizeof(*d) );
            snprintf( d->path, sizeof(d->path), "%s", path );
            if (!get_properties( NM_DEST, d->path, NM_DEV, props, ARRAYSIZE(props) ) &&
                (d->type == NM_DEVICE_TYPE_ETHERNET || d->type == NM_DEVICE_TYPE_WIFI))
                count++;
            p_dbus_message_iter_next( &arr );
        }
    }
    p_dbus_message_unref( reply );
    return count;
}

static DWORD nm_call_path( const char *path, const char *iface, const char *method )
{
    DBusMessage *msg = load_dbus() ? p_dbus_message_new_method_call( NM_DEST, path, iface, method ) : NULL;
    DWORD err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return err;
}

static NTSTATUS net_get_status( void *args )
{
    struct net_get_status_params *params = args;
    struct nm_device devs[MAX_DEVICES];
    int count, i, pick = -1;
    WEX_NET_STATUS *st = &params->status;

    memset( st, 0, sizeof(*st) );
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    count = nm_get_devices( devs, MAX_DEVICES );
    if (count < 0) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    params->err = ERROR_SUCCESS;

    for (i = 0; i < count; i++)
        if (devs[i].state == NM_DEVICE_STATE_ACTIVATED) { pick = i; break; }
    if (pick < 0 && count) pick = 0;
    if (pick < 0) return STATUS_SUCCESS;

    st->present = TRUE;
    st->type = devs[pick].type;
    st->state = devs[pick].state;
    st->connected = (devs[pick].state == NM_DEVICE_STATE_ACTIVATED);
    snprintf( st->ifname, sizeof(st->ifname), "%s", devs[pick].name );
    snprintf( st->driver, sizeof(st->driver), "%s", devs[pick].driver );

    if (devs[pick].type == NM_DEVICE_TYPE_ETHERNET)
    {
        dbus_uint32_t speed = 0;
        struct prop props[] = { { "Speed", DBUS_TYPE_UINT32, &speed, 0 } };
        if (!get_properties( NM_DEST, devs[pick].path, NM_WIRED, props, 1 )) st->speed_mbps = speed;
    }
    else
    {
        char ap_path[128] = "";
        dbus_uint32_t bitrate = 0;
        struct prop props[] = { { "ActiveAccessPoint", DBUS_TYPE_OBJECT_PATH, ap_path, sizeof(ap_path) },
                                { "Bitrate", DBUS_TYPE_UINT32, &bitrate, 0 } };

        if (!get_properties( NM_DEST, devs[pick].path, NM_WIFI, props, ARRAYSIZE(props) ))
        {
            st->speed_mbps = bitrate / 1000;           /* NM reports kb/s */
            if (ap_path[0] && strcmp( ap_path, "/" ))
            {
                unsigned char strength = 0;
                struct prop ap[] = { { "Ssid", DBUS_TYPE_ARRAY, st->ssid, sizeof(st->ssid) },
                                     { "Strength", DBUS_TYPE_BYTE, &strength, 0 } };
                if (!get_properties( NM_DEST, ap_path, NM_AP, ap, ARRAYSIZE(ap) )) st->signal = strength;
            }
        }
    }
    return STATUS_SUCCESS;
}

static const char *security_name( dbus_uint32_t flags, dbus_uint32_t wpa, dbus_uint32_t rsn )
{
    if ((rsn & SEC_SAE) && (rsn & SEC_PSK)) return "WPA2/WPA3-PSK";
    if (rsn & SEC_SAE) return "WPA3";
    if (rsn & SEC_8021X) return "WPA2-Enterprise";
    if (rsn & SEC_PSK) return "WPA2-PSK";
    if (wpa & SEC_8021X) return "WPA-Enterprise";
    if (wpa & SEC_PSK) return "WPA-PSK";
    if (flags & AP_FLAG_PRIVACY) return "WEP";
    return "";
}

static BOOL nm_first_wifi( char *path, size_t size )
{
    struct nm_device devs[MAX_DEVICES];
    int count = nm_get_devices( devs, MAX_DEVICES ), i;

    for (i = 0; i < count; i++)
        if (devs[i].type == NM_DEVICE_TYPE_WIFI) { snprintf( path, size, "%s", devs[i].path ); return TRUE; }
    return FALSE;
}

/* a wireless card for which the kernel made no interface: no driver, or one that found no firmware. Adapters at USB do not say
 * what they are. */
static BOOL idle_wifi_card( void )
{
    static const char devices[] = "/sys/bus/pci/devices";
    char path[sizeof(devices) + 300], class[16];
    struct dirent *de;
    BOOL ret = FALSE;
    DIR *dir = opendir( devices );
    FILE *f;

    if (!dir) return FALSE;
    while (!ret && (de = readdir( dir )))
    {
        if (de->d_name[0] == '.') continue;
        snprintf( path, sizeof(path), "%s/%s/class", devices, de->d_name );
        if (!(f = fopen( path, "r" ))) continue;
        ret = fgets( class, sizeof(class), f ) && !strncmp( class, "0x0280", 6 );
        fclose( f );
        snprintf( path, sizeof(path), "%s/%s/net", devices, de->d_name );
        if (!access( path, F_OK )) ret = FALSE;
    }
    closedir( dir );
    return ret;
}

static NTSTATUS net_wifi_state( void *args )
{
    struct net_wifi_state_params *params = args;
    dbus_bool_t hardware = TRUE, enabled = TRUE, no_firmware = FALSE;
    struct prop props[] = { { "WirelessHardwareEnabled", DBUS_TYPE_BOOLEAN, &hardware, 0 },
                            { "WirelessEnabled", DBUS_TYPE_BOOLEAN, &enabled, 0 } };
    struct prop firmware[] = { { "FirmwareMissing", DBUS_TYPE_BOOLEAN, &no_firmware, 0 } };
    char dev[128];

    params->state = WEX_WIFI_NONE;
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if ((params->err = get_properties( NM_DEST, NM_PATH, NM_IFACE, props, ARRAYSIZE(props) ))) return STATUS_SUCCESS;
    if (!nm_first_wifi( dev, sizeof(dev) ))
    {
        if (idle_wifi_card()) params->state = WEX_WIFI_NO_DRIVER;
        return STATUS_SUCCESS;
    }
    get_properties( NM_DEST, dev, NM_DEV, firmware, 1 );
    if (no_firmware) params->state = WEX_WIFI_NO_DRIVER;
    else if (!hardware) params->state = WEX_WIFI_SWITCH;
    else params->state = enabled ? WEX_WIFI_READY : WEX_WIFI_OFF;
    return STATUS_SUCCESS;
}

struct saved_ssid { unsigned char bytes[64]; int len; };
static void collect_wifi_ssids( struct saved_ssid **list_out, DWORD *count_out );
static BOOL has_saved_ssid( const struct saved_ssid *list, DWORD count, const char *ssid, size_t slen );
static BOOL find_wifi_profile( const char *ssid, char *out, size_t size );

static NTSTATUS net_scan_wifi( void *args )
{
    struct net_scan_wifi_params *params = args;
    WEX_WIFI_AP *out = (WEX_WIFI_AP *)(ULONG_PTR)params->buffer;
    struct saved_ssid *saved_list = NULL;
    DWORD saved_count = 0;
    char dev[128], active[128] = "";
    DBusMessage *msg, *reply;
    DBusMessageIter it, arr, opts;
    struct prop dprops[] = { { "ActiveAccessPoint", DBUS_TYPE_OBJECT_PATH, active, sizeof(active) } };
    DWORD n = 0;

    params->count = 0;
    if (!out && params->max) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    if (!load_dbus() || !nm_first_wifi( dev, sizeof(dev) )) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }

    /* ask for a fresh scan; the results below are whatever NetworkManager already knows */
    if ((msg = p_dbus_message_new_method_call( NM_DEST, dev, NM_WIFI, "RequestScan" )))
    {
        p_dbus_message_iter_init_append( msg, &it );
        p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sv}", &opts );
        p_dbus_message_iter_close_container( &it, &opts );
        call_system( msg, NULL );
        p_dbus_message_unref( msg );
    }

    get_properties( NM_DEST, dev, NM_WIFI, dprops, 1 );

    msg = p_dbus_message_new_method_call( NM_DEST, dev, NM_WIFI, "GetAllAccessPoints" );
    if (!msg) { params->err = ERROR_NOT_ENOUGH_MEMORY; return STATUS_SUCCESS; }
    params->err = call_system( msg, &reply );
    p_dbus_message_unref( msg );
    if (params->err) return STATUS_SUCCESS;

    collect_wifi_ssids( &saved_list, &saved_count );

    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &it, &arr );
        while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_OBJECT_PATH)
        {
            const char *path;
            char ssid[64] = "";
            unsigned char strength = 0;
            dbus_uint32_t flags = 0, wpa = 0, rsn = 0;
            struct prop ap[] = { { "Ssid", DBUS_TYPE_ARRAY, ssid, sizeof(ssid) }, { "Strength", DBUS_TYPE_BYTE, &strength, 0 },
                                 { "Flags", DBUS_TYPE_UINT32, &flags, 0 }, { "WpaFlags", DBUS_TYPE_UINT32, &wpa, 0 },
                                 { "RsnFlags", DBUS_TYPE_UINT32, &rsn, 0 } };
            DWORD i;

            p_dbus_message_iter_get_basic( &arr, &path );
            p_dbus_message_iter_next( &arr );
            if (get_properties( NM_DEST, path, NM_AP, ap, ARRAYSIZE(ap) ) || !ssid[0]) continue;

            for (i = 0; i < n; i++) if (!strcmp( out[i].ssid, ssid )) break;   /* same network, several access points */
            if (i < n)
            {
                if (strength > out[i].strength) out[i].strength = strength;
                if (!strcmp( path, active )) out[i].connected = TRUE;
                continue;
            }
            if (n >= params->max) continue;
            memset( &out[n], 0, sizeof(out[n]) );
            snprintf( out[n].ssid, sizeof(out[n].ssid), "%s", ssid );
            out[n].strength = strength;
            snprintf( out[n].security, sizeof(out[n].security), "%s", security_name( flags, wpa, rsn ) );
            out[n].secured = out[n].security[0] != 0;
            out[n].sae_only = (rsn & SEC_SAE) && !(rsn & SEC_PSK);
            out[n].connected = !strcmp( path, active );
            out[n].saved = has_saved_ssid( saved_list, saved_count, ssid, strlen( ssid ) );
            n++;
        }
    }
    free( saved_list );
    p_dbus_message_unref( reply );
    params->count = n;
    return STATUS_SUCCESS;
}

static BOOL append_str_var( DBusMessageIter *dict, const char *key, const char *value )
{
    DBusMessageIter entry, var;

    if (!valid_utf8( key ) || !valid_utf8( value )) return FALSE;
    p_dbus_message_iter_open_container( dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry );
    p_dbus_message_iter_append_basic( &entry, DBUS_TYPE_STRING, &key );
    p_dbus_message_iter_open_container( &entry, DBUS_TYPE_VARIANT, "s", &var );
    p_dbus_message_iter_append_basic( &var, DBUS_TYPE_STRING, &value );
    p_dbus_message_iter_close_container( &entry, &var );
    p_dbus_message_iter_close_container( dict, &entry );
    return TRUE;
}

static void append_bool_var( DBusMessageIter *dict, const char *key, dbus_bool_t value )
{
    DBusMessageIter entry, var;

    p_dbus_message_iter_open_container( dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry );
    p_dbus_message_iter_append_basic( &entry, DBUS_TYPE_STRING, &key );
    p_dbus_message_iter_open_container( &entry, DBUS_TYPE_VARIANT, "b", &var );
    p_dbus_message_iter_append_basic( &var, DBUS_TYPE_BOOLEAN, &value );
    p_dbus_message_iter_close_container( &entry, &var );
    p_dbus_message_iter_close_container( dict, &entry );
}

static void append_bytes_var( DBusMessageIter *dict, const char *key, const char *bytes, int len )
{
    DBusMessageIter entry, var, arr;

    p_dbus_message_iter_open_container( dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry );
    p_dbus_message_iter_append_basic( &entry, DBUS_TYPE_STRING, &key );
    p_dbus_message_iter_open_container( &entry, DBUS_TYPE_VARIANT, "ay", &var );
    p_dbus_message_iter_open_container( &var, DBUS_TYPE_ARRAY, "y", &arr );
    p_dbus_message_iter_append_fixed_array( &arr, DBUS_TYPE_BYTE, &bytes, len );
    p_dbus_message_iter_close_container( &var, &arr );
    p_dbus_message_iter_close_container( &entry, &var );
    p_dbus_message_iter_close_container( dict, &entry );
}

static void begin_section( DBusMessageIter *conn, DBusMessageIter *sec_entry, DBusMessageIter *sec_dict, const char *name )
{
    p_dbus_message_iter_open_container( conn, DBUS_TYPE_DICT_ENTRY, NULL, sec_entry );
    p_dbus_message_iter_append_basic( sec_entry, DBUS_TYPE_STRING, &name );
    p_dbus_message_iter_open_container( sec_entry, DBUS_TYPE_ARRAY, "{sv}", sec_dict );
}

static void end_section( DBusMessageIter *conn, DBusMessageIter *sec_entry, DBusMessageIter *sec_dict )
{
    p_dbus_message_iter_close_container( sec_entry, sec_dict );
    p_dbus_message_iter_close_container( conn, sec_entry );
}

/* The call that makes a profile of a network (with the passphrase when given) and activates it on the Wi-Fi device. The profile
 * is not on the disk, and gone when the attempt fails, whoever is still there to see it; save_profile keeps it. */
static DBusMessage *wifi_message( const char *dev, const char *ssid, const char *passphrase, DWORD flags )
{
    DBusMessage *msg;
    DBusMessageIter it, conn, se, sd, options;
    const char *any = "/";

    if (!valid_utf8( ssid ) || !valid_utf8( passphrase )) return NULL;
    msg = p_dbus_message_new_method_call( NM_DEST, NM_PATH, NM_IFACE, "AddAndActivateConnection2" );
    if (!msg) return NULL;
    p_dbus_message_iter_init_append( msg, &it );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sa{sv}}", &conn );

    begin_section( &conn, &se, &sd, "connection" );
    append_str_var( &sd, "id", ssid );
    append_str_var( &sd, "type", "802-11-wireless" );
    end_section( &conn, &se, &sd );

    begin_section( &conn, &se, &sd, "802-11-wireless" );
    append_bytes_var( &sd, "ssid", ssid, (int)strlen( ssid ) );
    if (flags & WEX_WIFI_JOIN_HIDDEN) append_bool_var( &sd, "hidden", TRUE );
    end_section( &conn, &se, &sd );

    if (passphrase[0])
    {
        begin_section( &conn, &se, &sd, "802-11-wireless-security" );
        append_str_var( &sd, "key-mgmt", flags & WEX_WIFI_JOIN_SAE ? "sae" : "wpa-psk" );
        append_str_var( &sd, "psk", passphrase );
        end_section( &conn, &se, &sd );
    }
    p_dbus_message_iter_close_container( &it, &conn );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_OBJECT_PATH, &dev );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_OBJECT_PATH, &any );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sv}", &options );
    append_str_var( &options, "persist", "volatile" );
    p_dbus_message_iter_close_container( &it, &options );
    return msg;
}

/* Validate IEEE 802.11 SSID and passphrase before sending them to NetworkManager. */
static BOOL valid_wifi_credentials( const char *ssid, const char *passphrase, BOOL sae, char *message, size_t size )
{
    size_t slen = strlen( ssid ), plen = strlen( passphrase ), i;

    if (!slen || slen > 32)
    {
        if (message && size) snprintf( message, size, "The wireless network name must be 1 to 32 bytes long." );
        return FALSE;
    }
    if (!plen) return TRUE;
    for (i = 0; i < plen; i++)
    {
        unsigned char c = (unsigned char)passphrase[i];
        if (c < 0x20 || c == 0x7f)
        {
            if (message && size) snprintf( message, size, "The wireless network key contains invalid control characters." );
            return FALSE;
        }
    }
    if (!sae && !((plen >= 8 && plen <= 63) || (plen == 64 && strspn( passphrase, "0123456789abcdefABCDEF" ) == 64)))
    {
        if (message && size) snprintf( message, size, "The network key needs 8 to 63 characters, or 64 hexadecimal digits." );
        return FALSE;
    }
    return TRUE;
}

static BOOL nm_primary_path( char *path, size_t size )
{
    struct nm_device devs[MAX_DEVICES];
    int count = nm_get_devices( devs, MAX_DEVICES ), i, pick = -1;

    for (i = 0; i < count; i++) if (devs[i].state == NM_DEVICE_STATE_ACTIVATED) { pick = i; break; }
    if (pick < 0 && count) pick = 0;
    if (pick < 0 || pick >= count || (size_t)pick >= MAX_DEVICES) return FALSE;
    snprintf( path, size, "%.*s", (int)sizeof(devs[0].path) - 1, devs[pick].path );
    return TRUE;
}

static NTSTATUS net_disconnect( void *args )
{
    struct net_disconnect_params *params = args;
    char path[128];

    if (!load_dbus() || !nm_primary_path( path, sizeof(path) )) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    params->err = nm_call_path( path, NM_DEV, "Disconnect" );
    return STATUS_SUCCESS;
}

/* "Enable": let NetworkManager activate the best connection on the device again. */
static NTSTATUS net_enable( void *args )
{
    struct net_enable_params *params = args;
    char path[128];
    DBusMessage *msg;
    const char *none = "/", *dev = path;

    if (!load_dbus() || !nm_primary_path( path, sizeof(path) )) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    msg = p_dbus_message_new_method_call( NM_DEST, NM_PATH, NM_IFACE, "ActivateConnection" );
    p_dbus_message_append_args( msg, DBUS_TYPE_OBJECT_PATH, &none, DBUS_TYPE_OBJECT_PATH, &dev,
                                DBUS_TYPE_OBJECT_PATH, &none, DBUS_TYPE_INVALID );
    params->err = call_system( msg, NULL );
    p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ NetworkManager: Network Connections (netshell.dll) */

#define NM_SETTINGS      "org.freedesktop.NetworkManager.Settings"
#define NM_SETTINGS_PATH "/org/freedesktop/NetworkManager/Settings"
#define NM_CONN          "org.freedesktop.NetworkManager.Settings.Connection"
#define NM_ACTIVE        "org.freedesktop.NetworkManager.Connection.Active"
#define NM_IP4           "org.freedesktop.NetworkManager.IP4Config"
#define NM_IP6           "org.freedesktop.NetworkManager.IP6Config"
#define NM_DHCP4         "org.freedesktop.NetworkManager.DHCP4Config"
#define PROPERTIES_IFACE "org.freedesktop.DBus.Properties"

#define NM_ACTIVE_ACTIVATED   2     /* NMActiveConnectionState */
#define NM_ACTIVE_DEACTIVATED 4
#define NM_REASON_USER_REQUESTED 39 /* NMDeviceStateReason */
#define NM_FLAGS_NOT_A_PERSONS 0xe  /* NMSettingsConnectionFlags: made by NetworkManager, volatile, external */
#define NM_UPDATE2_TO_DISK 1
#define NM_UPDATE2_IN_MEMORY 2
#define NM_WAIT 90000               /* milliseconds a connection may take: DHCP alone has 45 seconds */

/* the reply of a call without arguments, NULL when it fails */
static DBusMessage *nm_reply( const char *path, const char *iface, const char *method )
{
    DBusMessage *msg = p_dbus_message_new_method_call( NM_DEST, path, iface, method ), *reply = NULL;

    if (call_system( msg, &reply )) reply = NULL;
    if (msg) p_dbus_message_unref( msg );
    return reply;
}

/* One property of any type: the reply (to be released) and the iterator at the value. */
static DBusMessage *nm_get( const char *path, const char *iface, const char *name, DBusMessageIter *value )
{
    DBusMessage *msg = p_dbus_message_new_method_call( NM_DEST, path, PROPERTIES_IFACE, "Get" ), *reply = NULL;
    DBusMessageIter it;

    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID );
    if (call_system( msg, &reply )) reply = NULL;
    if (msg) p_dbus_message_unref( msg );
    if (!reply) return NULL;
    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_VARIANT)
    {
        p_dbus_message_iter_recurse( &it, value );
        return reply;
    }
    p_dbus_message_unref( reply );
    return NULL;
}

/* An object path property, or the first of a list of them; FALSE when there is none ("/"). */
static BOOL nm_get_path( const char *path, const char *iface, const char *name, char *out, size_t size )
{
    DBusMessageIter value, list;
    DBusMessage *reply = nm_get( path, iface, name, &value );
    const char *s;

    out[0] = 0;
    if (!reply) return FALSE;
    if (p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &value, &list );
        value = list;
    }
    if (p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_OBJECT_PATH)
    {
        p_dbus_message_iter_get_basic( &value, &s );
        if (strcmp( s, "/" )) snprintf( out, size, "%s", s );
    }
    p_dbus_message_unref( reply );
    return out[0] != 0;
}

/* The value of a key in the dictionary at dict, without its variant. */
static BOOL dict_find( DBusMessageIter *dict, const char *key, DBusMessageIter *value )
{
    DBusMessageIter arr, entry;
    const char *name;

    if (p_dbus_message_iter_get_arg_type( dict ) != DBUS_TYPE_ARRAY) return FALSE;
    for (p_dbus_message_iter_recurse( dict, &arr ); p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_DICT_ENTRY;
         p_dbus_message_iter_next( &arr ))
    {
        p_dbus_message_iter_recurse( &arr, &entry );
        if (p_dbus_message_iter_get_arg_type( &entry ) != DBUS_TYPE_STRING) return FALSE;
        p_dbus_message_iter_get_basic( &entry, &name );
        p_dbus_message_iter_next( &entry );
        if (strcmp( name, key )) continue;
        if (p_dbus_message_iter_get_arg_type( &entry ) == DBUS_TYPE_VARIANT) p_dbus_message_iter_recurse( &entry, value );
        else *value = entry;
        return TRUE;
    }
    return FALSE;
}

static BOOL dict_string( DBusMessageIter *dict, const char *key, char *out, size_t size )
{
    DBusMessageIter value;
    const char *s;

    out[0] = 0;
    if (!dict_find( dict, key, &value ) || p_dbus_message_iter_get_arg_type( &value ) != DBUS_TYPE_STRING) return FALSE;
    p_dbus_message_iter_get_basic( &value, &s );
    snprintf( out, size, "%s", s );
    return TRUE;
}

static dbus_uint32_t dict_uint( DBusMessageIter *dict, const char *key )
{
    DBusMessageIter value;
    dbus_uint32_t ret = 0;

    if (dict_find( dict, key, &value ) && p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_UINT32)
        p_dbus_message_iter_get_basic( &value, &ret );
    return ret;
}

/* The same in the settings of a profile (GetSettings, a{sa{sv}}). */
static BOOL setting_find( DBusMessage *settings, const char *section, const char *key, DBusMessageIter *value )
{
    DBusMessageIter it, dict;

    return p_dbus_message_iter_init( settings, &it ) && dict_find( &it, section, &dict ) && dict_find( &dict, key, value );
}

static BOOL setting_string( DBusMessage *settings, const char *section, const char *key, char *out, size_t size )
{
    DBusMessageIter it, dict;

    out[0] = 0;
    return p_dbus_message_iter_init( settings, &it ) && dict_find( &it, section, &dict ) &&
           dict_string( &dict, key, out, size );
}

/* Adds a word to a list separated by spaces; one that does not fit is left out whole. */
static void add_word( char *list, size_t size, const char *word )
{
    size_t len = strlen( list );

    if (len + strlen( word ) + 2 > size) return;
    snprintf( list + len, size - len, "%s%s", len ? " " : "", word );
}

/* Takes the next word of such a list, and cuts what follows its slash as a number. */
static BOOL next_word( const char **list, char *word, size_t size, dbus_uint32_t *number )
{
    size_t len;
    char *slash;

    if (number) *number = 0;
    *list += strspn( *list, " " );
    if (!(len = strcspn( *list, " " ))) return FALSE;
    snprintf( word, size, "%.*s", (int)len, *list );
    *list += len;
    if (number && (slash = strchr( word, '/' )))
    {
        *slash = 0;
        *number = strtoul( slash + 1, NULL, 10 );
    }
    return TRUE;
}

/* The addresses of an aa{sv} (address-data, NameserverData), with their prefix lengths when they have them. */
static void read_addresses( DBusMessageIter *value, char *out, size_t size )
{
    DBusMessageIter arr, prefix;
    char address[64], word[80];

    out[0] = 0;
    if (p_dbus_message_iter_get_arg_type( value ) != DBUS_TYPE_ARRAY) return;
    for (p_dbus_message_iter_recurse( value, &arr ); p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_ARRAY;
         p_dbus_message_iter_next( &arr ))
    {
        if (!dict_string( &arr, "address", address, sizeof(address) )) continue;
        if (dict_find( &arr, "prefix", &prefix ))
            snprintf( word, sizeof(word), "%s/%u", address, dict_uint( &arr, "prefix" ));
        else snprintf( word, sizeof(word), "%s", address );
        add_word( out, size, word );
    }
}

static void get_addresses( const char *path, const char *iface, const char *name, char *out, size_t size )
{
    DBusMessageIter value;
    DBusMessage *reply = nm_get( path, iface, name, &value );

    out[0] = 0;
    if (!reply) return;
    read_addresses( &value, out, size );
    p_dbus_message_unref( reply );
}

/* What a key stands for: an adapter with the profile it uses, or a profile of its own. */
struct nm_target
{
    DWORD type;                 /* WEX_NET_* */
    struct nm_device dev;       /* path empty: none (a profile that is not active) */
    char profile[128];          /* empty: the adapter has none */
    char active[128];           /* empty: not active */
};

/* Does an Ethernet profile fit the adapter? */
static BOOL ethernet_profile_fits( DBusMessage *settings, const struct nm_device *dev )
{
    char text[64], hwaddr[24] = "", mac[24];
    struct prop props[] = { { "HwAddress", DBUS_TYPE_STRING, hwaddr, sizeof(hwaddr) } };
    DBusMessageIter value, bytes;
    const unsigned char *b = NULL;
    int n = 0;

    if (!setting_string( settings, "connection", "type", text, sizeof(text) ) || strcmp( text, "802-3-ethernet" )) return FALSE;
    if (setting_string( settings, "connection", "interface-name", text, sizeof(text) ) && text[0] &&
        strcmp( text, dev->name )) return FALSE;
    if (!setting_find( settings, "802-3-ethernet", "mac-address", &value ) ||
        p_dbus_message_iter_get_arg_type( &value ) != DBUS_TYPE_ARRAY) return TRUE;
    p_dbus_message_iter_recurse( &value, &bytes );
    if (p_dbus_message_iter_get_arg_type( &bytes ) != DBUS_TYPE_BYTE) return TRUE;
    p_dbus_message_iter_get_fixed_array( &bytes, &b, &n );
    if (n != 6) return TRUE;
    snprintf( mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", b[0], b[1], b[2], b[3], b[4], b[5] );
    get_properties( NM_DEST, dev->path, NM_WIRED, props, ARRAYSIZE(props) );
    return !strcasecmp( mac, hwaddr );
}

/* Of the profiles at list, the one that fits the adapter and was used last. */
static BOOL last_used_profile( DBusMessageIter *list, const struct nm_device *dev, char *out, size_t size )
{
    dbus_uint64_t best = 0, stamp;
    DBusMessageIter arr, value;

    if (p_dbus_message_iter_get_arg_type( list ) != DBUS_TYPE_ARRAY) return FALSE;
    for (p_dbus_message_iter_recurse( list, &arr ); p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_OBJECT_PATH;
         p_dbus_message_iter_next( &arr ))
    {
        DBusMessage *settings;
        const char *path;

        p_dbus_message_iter_get_basic( &arr, &path );
        if (!(settings = nm_reply( path, NM_CONN, "GetSettings" ))) continue;
        if (ethernet_profile_fits( settings, dev ))
        {
            stamp = 0;
            if (setting_find( settings, "connection", "timestamp", &value ) &&
                p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_UINT64)
                p_dbus_message_iter_get_basic( &value, &stamp );
            if (!out[0] || stamp > best)
            {
                snprintf( out, size, "%s", path );
                best = stamp;
            }
        }
        p_dbus_message_unref( settings );
    }
    return out[0] != 0;
}

/* The profile an adapter uses: the active one. An Ethernet adapter that is not connected has the one it would use; while
 * the cable is out NetworkManager offers none for it, so all are looked at. A Wi-Fi adapter without a network has none:
 * its profiles belong to the networks. */
static void find_adapter_profile( struct nm_target *target )
{
    DBusMessage *reply;
    DBusMessageIter value;

    target->profile[0] = target->active[0] = 0;
    if (nm_get_path( target->dev.path, NM_DEV, "ActiveConnection", target->active, sizeof(target->active) ) &&
        nm_get_path( target->active, NM_ACTIVE, "Connection", target->profile, sizeof(target->profile) )) return;
    target->active[0] = 0;
    if (target->type != WEX_NET_ETHERNET) return;
    if ((reply = nm_get( target->dev.path, NM_DEV, "AvailableConnections", &value )))
    {
        last_used_profile( &value, &target->dev, target->profile, sizeof(target->profile) );
        p_dbus_message_unref( reply );
    }
    if (target->profile[0] || !(reply = nm_reply( NM_SETTINGS_PATH, NM_SETTINGS, "ListConnections" ))) return;
    if (p_dbus_message_iter_init( reply, &value ))
        last_used_profile( &value, &target->dev, target->profile, sizeof(target->profile) );
    p_dbus_message_unref( reply );
}

/* The active connection of a profile, its state and its interface. */
static dbus_uint32_t find_active( const char *uuid, struct nm_target *target )
{
    DBusMessageIter value, arr;
    DBusMessage *reply = nm_get( NM_PATH, NM_IFACE, "ActiveConnections", &value );
    dbus_uint32_t found = 0;

    if (!reply) return 0;
    if (p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_ARRAY)
        for (p_dbus_message_iter_recurse( &value, &arr );
             !found && p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_OBJECT_PATH; p_dbus_message_iter_next( &arr ))
        {
            char id[64] = "";
            dbus_uint32_t state = 0;
            const char *path;
            struct prop props[] = { { "Uuid", DBUS_TYPE_STRING, id, sizeof(id) }, { "State", DBUS_TYPE_UINT32, &state, 0 } };

            p_dbus_message_iter_get_basic( &arr, &path );
            if (get_properties( NM_DEST, path, NM_ACTIVE, props, ARRAYSIZE(props) ) || strcmp( id, uuid )) continue;
            snprintf( target->active, sizeof(target->active), "%s", path );
            if (nm_get_path( path, NM_ACTIVE, "Devices", target->dev.path, sizeof(target->dev.path) ))
            {
                struct prop name[] = { { "Interface", DBUS_TYPE_STRING, target->dev.name, sizeof(target->dev.name) } };
                get_properties( NM_DEST, target->dev.path, NM_DEV, name, 1 );
            }
            found = state;
        }
    p_dbus_message_unref( reply );
    return found;
}

/* The kind of connection of its own a profile is, 0 when it belongs to an adapter. */
static DWORD profile_type( DBusMessage *settings, const char *path )
{
    static const char *const made[] = { "bridge", "bond", "team", "vlan" };
    char type[64];
    dbus_uint32_t flags = 0;
    struct prop props[] = { { "Flags", DBUS_TYPE_UINT32, &flags, 0 } };
    unsigned int i;

    setting_string( settings, "connection", "type", type, sizeof(type) );
    if (!strcmp( type, "vpn" ) || !strcmp( type, "wireguard" )) return WEX_NET_VPN;
    for (i = 0; i < ARRAYSIZE(made); i++) if (!strcmp( type, made[i] )) break;
    if (i == ARRAYSIZE(made)) return 0;
    /* containers and virtual machines make bridges that NetworkManager only shows */
    get_properties( NM_DEST, path, NM_CONN, props, 1 );
    return flags & NM_FLAGS_NOT_A_PERSONS ? 0 : WEX_NET_BRIDGE;
}

/* Reads the SSID bytes of a client (non-AP) 802-11-wireless profile. */
static BOOL match_wifi_profile_ssid( DBusMessage *settings, const unsigned char **ssid_out, int *len_out )
{
    DBusMessageIter value, bytes;
    char type[64], mode[32];

    if (!setting_string( settings, "connection", "type", type, sizeof(type) ) || strcmp( type, "802-11-wireless" ))
        return FALSE;
    if (setting_string( settings, "802-11-wireless", "mode", mode, sizeof(mode) ) && !strcmp( mode, "ap" ))
        return FALSE;
    if (!setting_find( settings, "802-11-wireless", "ssid", &value ) ||
        p_dbus_message_iter_get_arg_type( &value ) != DBUS_TYPE_ARRAY)
        return FALSE;
    p_dbus_message_iter_recurse( &value, &bytes );
    if (p_dbus_message_iter_get_arg_type( &bytes ) != DBUS_TYPE_BYTE) return FALSE;
    *ssid_out = NULL;
    *len_out = 0;
    p_dbus_message_iter_get_fixed_array( &bytes, ssid_out, len_out );
    return *len_out > 0;
}

static BOOL has_saved_ssid( const struct saved_ssid *list, DWORD count, const char *ssid, size_t slen )
{
    DWORD i;

    for (i = 0; i < count; i++)
        if ((size_t)list[i].len == slen && !memcmp( list[i].bytes, ssid, slen )) return TRUE;
    return FALSE;
}

static void collect_wifi_ssids( struct saved_ssid **list_out, DWORD *count_out )
{
    struct saved_ssid *items = NULL;
    DWORD count = 0, cap = 0;
    DBusMessage *list, *settings;
    DBusMessageIter it, arr;

    *list_out = NULL;
    *count_out = 0;
    if (!(list = nm_reply( NM_SETTINGS_PATH, NM_SETTINGS, "ListConnections" ))) return;
    if (p_dbus_message_iter_init( list, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
        for (p_dbus_message_iter_recurse( &it, &arr ); p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_OBJECT_PATH;
             p_dbus_message_iter_next( &arr ))
        {
            const unsigned char *b = NULL;
            const char *path;
            int n = 0;

            p_dbus_message_iter_get_basic( &arr, &path );
            if (!(settings = nm_reply( path, NM_CONN, "GetSettings" ))) continue;
            if (match_wifi_profile_ssid( settings, &b, &n ) && n <= (int)sizeof(items[0].bytes) &&
                !has_saved_ssid( items, count, (const char *)b, (size_t)n ) && count < 4096)
            {
                if (count == cap)
                {
                    DWORD next_cap = cap ? cap * 2 : 16;
                    struct saved_ssid *grown = realloc( items, next_cap * sizeof(*items) );
                    if (!grown) { p_dbus_message_unref( settings ); break; }
                    items = grown;
                    cap = next_cap;
                }
                memcpy( items[count].bytes, b, (size_t)n );
                items[count].len = n;
                count++;
            }
            p_dbus_message_unref( settings );
        }
    p_dbus_message_unref( list );
    *list_out = items;
    *count_out = count;
}

static BOOL find_wifi_profile( const char *ssid, char *out, size_t size )
{
    size_t slen = strlen( ssid );
    DBusMessage *list, *settings;
    DBusMessageIter it, arr, value;
    dbus_uint64_t best = 0, stamp;

    out[0] = 0;
    if (!slen || !(list = nm_reply( NM_SETTINGS_PATH, NM_SETTINGS, "ListConnections" ))) return FALSE;
    if (p_dbus_message_iter_init( list, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
        for (p_dbus_message_iter_recurse( &it, &arr ); p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_OBJECT_PATH;
             p_dbus_message_iter_next( &arr ))
        {
            const unsigned char *b = NULL;
            const char *path;
            int n = 0;

            p_dbus_message_iter_get_basic( &arr, &path );
            if (!(settings = nm_reply( path, NM_CONN, "GetSettings" ))) continue;
            if (match_wifi_profile_ssid( settings, &b, &n ) && (size_t)n == slen && !memcmp( b, ssid, slen ))
            {
                stamp = 0;
                if (setting_find( settings, "connection", "timestamp", &value ) &&
                    p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_UINT64)
                    p_dbus_message_iter_get_basic( &value, &stamp );
                if (!out[0] || stamp > best)
                {
                    snprintf( out, size, "%s", path );
                    best = stamp;
                }
            }
            p_dbus_message_unref( settings );
        }
    p_dbus_message_unref( list );
    return out[0] != 0;
}

static BOOL find_target( const char *key, struct nm_target *target )
{
    struct nm_device devs[MAX_DEVICES];
    int count = nm_get_devices( devs, MAX_DEVICES ), i;
    DBusMessage *msg, *reply = NULL;
    DBusMessageIter it;
    const char *path;

    memset( target, 0, sizeof(*target) );
    if (!key || !key[0] || !valid_utf8( key )) return FALSE;
    for (i = 0; i < count; i++)
    {
        if (strcmp( devs[i].name, key )) continue;
        target->dev = devs[i];
        target->type = devs[i].type;   /* WEX_NET_ETHERNET and WEX_NET_WIFI are NetworkManager's numbers */
        find_adapter_profile( target );
        return TRUE;
    }
    if (count < 0) return FALSE;

    msg = p_dbus_message_new_method_call( NM_DEST, NM_SETTINGS_PATH, NM_SETTINGS, "GetConnectionByUuid" );
    if (!msg) return FALSE;
    p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &key, DBUS_TYPE_INVALID );
    if (call_system( msg, &reply )) reply = NULL;
    p_dbus_message_unref( msg );
    if (!reply) return FALSE;
    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_OBJECT_PATH)
    {
        p_dbus_message_iter_get_basic( &it, &path );
        snprintf( target->profile, sizeof(target->profile), "%s", path );
    }
    p_dbus_message_unref( reply );
    if (!target->profile[0] || !(reply = nm_reply( target->profile, NM_CONN, "GetSettings" ))) return FALSE;
    target->type = profile_type( reply, target->profile );
    p_dbus_message_unref( reply );
    find_active( key, target );
    return TRUE;
}

/* Windows XP's "limited or no connectivity": an address nobody gave, or a gateway through which nothing answers
 * (NetworkManager's connectivity check, when the distribution has it on). A network without a gateway is no fault. */
static BOOL is_limited( const char *device )
{
    dbus_uint32_t ip4 = 0, ip6 = 0;
    char config[128] = "", gateway[64] = "", addresses[256];
    struct prop props[] = { { "Ip4Connectivity", DBUS_TYPE_UINT32, &ip4, 0 }, { "Ip6Connectivity", DBUS_TYPE_UINT32, &ip6, 0 },
                            { "Ip4Config", DBUS_TYPE_OBJECT_PATH, config, sizeof(config) } };
    struct prop ip[] = { { "Gateway", DBUS_TYPE_STRING, gateway, sizeof(gateway) } };

    if (get_properties( NM_DEST, device, NM_DEV, props, ARRAYSIZE(props) ) || !config[0] || !strcmp( config, "/" )) return FALSE;
    get_addresses( config, NM_IP4, "AddressData", addresses, sizeof(addresses) );
    if (!strncmp( addresses, "169.254.", 8 )) return TRUE;
    get_properties( NM_DEST, config, NM_IP4, ip, ARRAYSIZE(ip) );
    return gateway[0] && ip4 >= 1 && ip4 <= 3 && ip6 != 4;   /* NMConnectivityState: 1 none, 2 portal, 3 limited, 4 full */
}

/* Was the adapter disconnected by hand (Disable)? Otherwise it is without an address because none was given. */
static BOOL disconnected_by_hand( const char *device )
{
    DBusMessageIter value, pair;
    DBusMessage *reply = nm_get( device, NM_DEV, "StateReason", &value );
    dbus_uint32_t reason = 0;

    if (!reply) return TRUE;
    if (p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_STRUCT)
    {
        p_dbus_message_iter_recurse( &value, &pair );
        if (p_dbus_message_iter_next( &pair ) && p_dbus_message_iter_get_arg_type( &pair ) == DBUS_TYPE_UINT32)
            p_dbus_message_iter_get_basic( &pair, &reason );
    }
    p_dbus_message_unref( reply );
    return reason == NM_REASON_USER_REQUESTED;
}

static void describe_adapter( const struct nm_device *dev, WEX_NET_CONNECTION *con )
{
    struct nm_target target = { dev->type, *dev };
    BOOL wifi = dev->type == NM_DEVICE_TYPE_WIFI;
    dbus_bool_t carrier = FALSE;
    dbus_uint32_t speed = 0;
    char ap_path[128] = "";

    memset( con, 0, sizeof(*con) );
    snprintf( con->key, sizeof(con->key), "%s", dev->name );
    snprintf( con->ifname, sizeof(con->ifname), "%s", dev->name );
    snprintf( con->driver, sizeof(con->driver), "%s", dev->driver );
    con->type = dev->type;
    con->managed = dev->state != 10;
    if (wifi)
    {
        struct prop props[] = { { "HwAddress", DBUS_TYPE_STRING, con->hwaddr, sizeof(con->hwaddr) },
                                { "ActiveAccessPoint", DBUS_TYPE_OBJECT_PATH, ap_path, sizeof(ap_path) },
                                { "Bitrate", DBUS_TYPE_UINT32, &speed, 0 } };

        get_properties( NM_DEST, dev->path, NM_WIFI, props, ARRAYSIZE(props) );
        con->speed_mbps = speed / 1000;     /* NM reports kb/s */
        if (ap_path[0] && strcmp( ap_path, "/" ))
        {
            unsigned char strength = 0;
            struct prop ap[] = { { "Ssid", DBUS_TYPE_ARRAY, con->ssid, sizeof(con->ssid) },
                                 { "Strength", DBUS_TYPE_BYTE, &strength, 0 } };

            get_properties( NM_DEST, ap_path, NM_AP, ap, ARRAYSIZE(ap) );
            con->signal = strength;
        }
    }
    else
    {
        struct prop props[] = { { "HwAddress", DBUS_TYPE_STRING, con->hwaddr, sizeof(con->hwaddr) },
                                { "Carrier", DBUS_TYPE_BOOLEAN, &carrier, 0 }, { "Speed", DBUS_TYPE_UINT32, &speed, 0 } };

        get_properties( NM_DEST, dev->path, NM_WIRED, props, ARRAYSIZE(props) );
        con->speed_mbps = speed;
    }

    if (dev->state == NM_DEVICE_STATE_ACTIVATED) con->state = WEX_NET_STATE_CONNECTED;
    else if (dev->state == 110) con->state = WEX_NET_STATE_DISCONNECTING;
    else if (dev->state >= 70 && dev->state < 100) con->state = WEX_NET_STATE_ACQUIRING;
    else if (dev->state >= 40 && dev->state < 70) con->state = WEX_NET_STATE_CONNECTING;
    else if (dev->state == 10) con->state = carrier ? WEX_NET_STATE_CONNECTED : wifi ? WEX_NET_STATE_DISCONNECTED : WEX_NET_STATE_UNPLUGGED;
    else if (wifi) con->state = dev->state <= 20 ? WEX_NET_STATE_DISABLED : WEX_NET_STATE_DISCONNECTED;
    else if (!carrier) con->state = WEX_NET_STATE_UNPLUGGED;
    else con->state = dev->state <= 20 || disconnected_by_hand( dev->path ) ? WEX_NET_STATE_DISABLED : WEX_NET_STATE_DISCONNECTED;

    if (!con->managed) return;
    find_adapter_profile( &target );
    con->has_profile = target.profile[0] != 0;
    if (con->state == WEX_NET_STATE_CONNECTED) con->limited = is_limited( dev->path );
    else if (con->state == WEX_NET_STATE_DISCONNECTED && !wifi) con->limited = TRUE;
}

static NTSTATUS net_list( void *args )
{
    struct net_list_params *params = args;
    WEX_NET_CONNECTION *out = (WEX_NET_CONNECTION *)(ULONG_PTR)params->buffer;
    struct nm_device devs[MAX_DEVICES];
    DBusMessage *list, *settings;
    DBusMessageIter it, arr;
    int count, i;

    params->count = 0;
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if (!out && params->max) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    count = nm_get_devices( devs, MAX_DEVICES );
    if (count < 0) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    params->err = ERROR_SUCCESS;
    for (i = 0; i < count && params->count < params->max; i++) describe_adapter( &devs[i], &out[params->count++] );

    if (!(list = nm_reply( NM_SETTINGS_PATH, NM_SETTINGS, "ListConnections" ))) return STATUS_SUCCESS;
    if (p_dbus_message_iter_init( list, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
        for (p_dbus_message_iter_recurse( &it, &arr );
             p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_OBJECT_PATH && params->count < params->max;
             p_dbus_message_iter_next( &arr ))
        {
            WEX_NET_CONNECTION con = {{0}};
            struct nm_target target = {0};
            const char *path;

            p_dbus_message_iter_get_basic( &arr, &path );
            if (!(settings = nm_reply( path, NM_CONN, "GetSettings" ))) continue;
            if ((con.type = profile_type( settings, path )) &&
                setting_string( settings, "connection", "uuid", con.key, sizeof(con.key) ))
            {
                setting_string( settings, "connection", "id", con.name, sizeof(con.name) );
                con.managed = con.has_profile = TRUE;
                switch (find_active( con.key, &target ))
                {
                case 1:  con.state = WEX_NET_STATE_CONNECTING; break;
                case 2:  con.state = WEX_NET_STATE_CONNECTED; break;
                case 3:  con.state = WEX_NET_STATE_DISCONNECTING; break;
                default: con.state = con.type == WEX_NET_VPN ? WEX_NET_STATE_DISCONNECTED : WEX_NET_STATE_DISABLED; break;
                }
                /* of a VPN with a plugin NetworkManager names the adapter below it */
                setting_string( settings, "connection", "type", con.driver, sizeof(con.driver) );
                if (strcmp( con.driver, "vpn" )) snprintf( con.ifname, sizeof(con.ifname), "%s", target.dev.name );
                out[params->count++] = con;
            }
            p_dbus_message_unref( settings );
        }
    p_dbus_message_unref( list );
    return STATUS_SUCCESS;
}

/* Seconds since an interface got its IPv4 address (since the kernel has it; a renewed lease keeps it), 0 if unknown. */
static DWORD address_age( const char *ifname )
{
    struct { struct nlmsghdr hdr; struct ifaddrmsg msg; } request;
    struct timeval timeout = { 1, 0 };
    char data[16384] __attribute__((aligned(8)));
    unsigned int index = if_nametoindex( ifname );
    struct timespec now;
    DWORD age = 0, value;
    BOOL done = FALSE;
    struct nlmsghdr *hdr;
    int fd, len;

    if (!index || (fd = socket( AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE )) < 0) return 0;
    setsockopt( fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout) );
    memset( &request, 0, sizeof(request) );
    request.hdr.nlmsg_len = sizeof(request);
    request.hdr.nlmsg_type = RTM_GETADDR;
    request.hdr.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    request.msg.ifa_family = AF_INET;
    if (send( fd, &request, sizeof(request), 0 ) != sizeof(request) || clock_gettime( CLOCK_MONOTONIC, &now ) != 0)
        done = TRUE;
    while (!done && (len = recv( fd, data, sizeof(data), 0 )) > 0)
        for (hdr = (struct nlmsghdr *)data; NLMSG_OK( hdr, len ); hdr = NLMSG_NEXT( hdr, len ))
        {
            struct ifaddrmsg *msg = NLMSG_DATA( hdr );
            struct rtattr *attr;
            int left;

            if (hdr->nlmsg_type == NLMSG_DONE || hdr->nlmsg_type == NLMSG_ERROR) { done = TRUE; break; }
            if (hdr->nlmsg_type != RTM_NEWADDR || hdr->nlmsg_len < NLMSG_LENGTH( sizeof(struct ifaddrmsg) ) ||
                msg->ifa_index != index) continue;
            left = IFA_PAYLOAD( hdr );
            for (attr = IFA_RTA( msg ); RTA_OK( attr, left ); attr = RTA_NEXT( attr, left ))
            {
                if (attr->rta_type != IFA_CACHEINFO || RTA_PAYLOAD( attr ) < sizeof(struct ifa_cacheinfo)) continue;
                /* hundredths of a second since the start of the computer */
                value = (DWORD)((uint64_t)now.tv_sec * 100 + (uint64_t)(now.tv_nsec / 10000000)) -
                        ((struct ifa_cacheinfo *)RTA_DATA( attr ))->cstamp;
                if (value < 0x80000000 && value / 100 > age) age = value / 100;
            }
        }
    close( fd );
    return age;
}

static NTSTATUS net_get_details( void *args )
{
    struct net_get_details_params *params = args;
    WEX_NET_DETAILS *d = &params->details;
    struct nm_target target;
    char ip4[128], ip6[128], dhcp[128], text[64];
    DBusMessageIter value;
    DBusMessage *reply;

    memset( d, 0, sizeof(*d) );
    params->key[sizeof(params->key) - 1] = 0;
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if (!valid_utf8( params->key )) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    if (!find_target( params->key, &target )) { params->err = ERROR_NOT_FOUND; return STATUS_SUCCESS; }
    params->err = ERROR_SUCCESS;
    if (!target.active[0]) return STATUS_SUCCESS;

    if (nm_get_path( target.active, NM_ACTIVE, "Ip4Config", ip4, sizeof(ip4) ))
    {
        struct prop props[] = { { "Gateway", DBUS_TYPE_STRING, d->gateway, sizeof(d->gateway) } };

        get_properties( NM_DEST, ip4, NM_IP4, props, 1 );
        get_addresses( ip4, NM_IP4, "AddressData", d->addresses, sizeof(d->addresses) );
        get_addresses( ip4, NM_IP4, "NameserverData", d->dns, sizeof(d->dns) );
        if ((reply = nm_get( ip4, NM_IP4, "WinsServerData", &value )))
        {
            DBusMessageIter arr;
            const char *s;

            if (p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_ARRAY)
                for (p_dbus_message_iter_recurse( &value, &arr ); p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_STRING;
                     p_dbus_message_iter_next( &arr ))
                {
                    p_dbus_message_iter_get_basic( &arr, &s );
                    add_word( d->wins, sizeof(d->wins), s );
                }
            p_dbus_message_unref( reply );
        }
    }
    if (nm_get_path( target.active, NM_ACTIVE, "Ip6Config", ip6, sizeof(ip6) ))
        get_addresses( ip6, NM_IP6, "AddressData", d->addresses6, sizeof(d->addresses6) );
    if (nm_get_path( target.active, NM_ACTIVE, "Dhcp4Config", dhcp, sizeof(dhcp) ) &&
        (reply = nm_get( dhcp, NM_DHCP4, "Options", &value )))
    {
        d->dhcp = TRUE;
        dict_string( &value, "dhcp_server_identifier", d->dhcp_server, sizeof(d->dhcp_server) );
        if (dict_string( &value, "expiry", text, sizeof(text) )) d->lease_expires = strtoul( text, NULL, 10 );
        if (d->lease_expires && dict_string( &value, "dhcp_lease_time", text, sizeof(text) ))
        {
            unsigned long lease_time = strtoul( text, NULL, 10 );
            if (lease_time && lease_time <= d->lease_expires) d->lease_obtained = d->lease_expires - lease_time;
        }
        p_dbus_message_unref( reply );
    }
    if (target.dev.name[0]) d->duration = address_age( target.dev.name );
    return STATUS_SUCCESS;
}

static DWORD ip_method( DBusMessage *settings, const char *section )
{
    char method[32];

    if (!setting_string( settings, section, "method", method, sizeof(method) )) return WEX_NET_IP_AUTO;
    if (!strcmp( method, "auto" ) || !strcmp( method, "dhcp" )) return WEX_NET_IP_AUTO;
    if (!strcmp( method, "manual" )) return WEX_NET_IP_MANUAL;
    if (!strcmp( method, "disabled" ) || !strcmp( method, "ignore" )) return WEX_NET_IP_DISABLED;
    return WEX_NET_IP_OTHER;
}

/* The DNS servers of a profile: numbers in network byte order (IPv4), sixteen bytes each (IPv6). */
static void read_dns( DBusMessage *settings, const char *section, char *out, size_t size )
{
    DBusMessageIter value, arr, sub;
    char text[INET6_ADDRSTRLEN];

    out[0] = 0;
    if (!setting_find( settings, section, "dns", &value ) || p_dbus_message_iter_get_arg_type( &value ) != DBUS_TYPE_ARRAY) return;
    for (p_dbus_message_iter_recurse( &value, &arr ); ; p_dbus_message_iter_next( &arr ))
    {
        int type = p_dbus_message_iter_get_arg_type( &arr );

        if (type == DBUS_TYPE_UINT32)
        {
            dbus_uint32_t address;

            p_dbus_message_iter_get_basic( &arr, &address );
            if (inet_ntop( AF_INET, &address, text, sizeof(text) )) add_word( out, size, text );
        }
        else if (type == DBUS_TYPE_ARRAY)
        {
            const unsigned char *bytes = NULL;
            int n = 0;

            p_dbus_message_iter_recurse( &arr, &sub );
            if (p_dbus_message_iter_get_arg_type( &sub ) != DBUS_TYPE_BYTE) continue;
            p_dbus_message_iter_get_fixed_array( &sub, &bytes, &n );
            if (n == 16 && inet_ntop( AF_INET6, bytes, text, sizeof(text) )) add_word( out, size, text );
        }
        else break;
    }
}

/* Is this route of route-data a default route (another gateway in Windows XP's words)? */
static BOOL is_default_route( DBusMessageIter *route, char *hop, size_t size )
{
    char dest[64];

    return dict_string( route, "dest", dest, sizeof(dest) ) && !strcmp( dest, "0.0.0.0" ) && !dict_uint( route, "prefix" ) &&
           dict_string( route, "next-hop", hop, size );
}

static NTSTATUS net_get_ip( void *args )
{
    struct net_get_ip_params *params = args;
    WEX_NET_IP *ip = &params->ip;
    struct nm_target target;
    DBusMessage *settings;
    DBusMessageIter value, arr;
    char text[64], word[80];

    memset( ip, 0, sizeof(*ip) );
    params->key[sizeof(params->key) - 1] = 0;
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if (!valid_utf8( params->key )) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    if (!find_target( params->key, &target ) || !target.profile[0] ||
        !(settings = nm_reply( target.profile, NM_CONN, "GetSettings" ))) { params->err = ERROR_NOT_FOUND; return STATUS_SUCCESS; }
    params->err = ERROR_SUCCESS;

    ip->method = ip_method( settings, "ipv4" );
    if (setting_find( settings, "ipv4", "address-data", &value )) read_addresses( &value, ip->addresses, sizeof(ip->addresses) );
    if (setting_string( settings, "ipv4", "gateway", text, sizeof(text) ) && text[0])
    {
        dbus_int64_t metric = 0;

        if (setting_find( settings, "ipv4", "route-metric", &value ) &&
            p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_INT64) p_dbus_message_iter_get_basic( &value, &metric );
        snprintf( word, sizeof(word), "%s/%u", text, metric > 0 ? (unsigned int)metric : 0 );
        add_word( ip->gateways, sizeof(ip->gateways), word );
    }
    if (setting_find( settings, "ipv4", "route-data", &value ) && p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_ARRAY)
        for (p_dbus_message_iter_recurse( &value, &arr ); p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_ARRAY;
             p_dbus_message_iter_next( &arr ))
            if (is_default_route( &arr, text, sizeof(text) ))
            {
                snprintf( word, sizeof(word), "%s/%u", text, dict_uint( &arr, "metric" ));
                add_word( ip->gateways, sizeof(ip->gateways), word );
            }
    read_dns( settings, "ipv4", ip->dns, sizeof(ip->dns) );
    if (setting_find( settings, "ipv4", "dns-search", &value ) && p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_ARRAY)
        for (p_dbus_message_iter_recurse( &value, &arr ); p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_STRING;
             p_dbus_message_iter_next( &arr ))
        {
            const char *s;

            p_dbus_message_iter_get_basic( &arr, &s );
            add_word( ip->search, sizeof(ip->search), s );
        }

    ip->method6 = ip_method( settings, "ipv6" );
    if (setting_find( settings, "ipv6", "address-data", &value )) read_addresses( &value, ip->addresses6, sizeof(ip->addresses6) );
    setting_string( settings, "ipv6", "gateway", ip->gateway6, sizeof(ip->gateway6) );
    read_dns( settings, "ipv6", ip->dns6, sizeof(ip->dns6) );
    p_dbus_message_unref( settings );
    return STATUS_SUCCESS;
}

/* Copies the value at from, whatever its type is, and all that is in it. */
static void copy_value( DBusMessageIter *from, DBusMessageIter *to )
{
    int type = p_dbus_message_iter_get_arg_type( from );
    DBusMessageIter from_sub, to_sub;
    char *signature = NULL;

    switch (type)
    {
    case DBUS_TYPE_ARRAY:
    case DBUS_TYPE_VARIANT:
    case DBUS_TYPE_STRUCT:
    case DBUS_TYPE_DICT_ENTRY:
        p_dbus_message_iter_recurse( from, &from_sub );
        if (type == DBUS_TYPE_ARRAY) signature = p_dbus_message_iter_get_signature( from );   /* "a" and the element's */
        else if (type == DBUS_TYPE_VARIANT) signature = p_dbus_message_iter_get_signature( &from_sub );
        if ((type == DBUS_TYPE_ARRAY || type == DBUS_TYPE_VARIANT) && !signature) break;
        if (!p_dbus_message_iter_open_container( to, type, type == DBUS_TYPE_ARRAY ? signature + 1 : signature, &to_sub ))
        {
            if (signature) p_dbus_free( signature );
            break;
        }
        while (p_dbus_message_iter_get_arg_type( &from_sub ) != DBUS_TYPE_INVALID)
        {
            copy_value( &from_sub, &to_sub );
            p_dbus_message_iter_next( &from_sub );
        }
        p_dbus_message_iter_close_container( to, &to_sub );
        if (signature) p_dbus_free( signature );
        break;
    case DBUS_TYPE_INVALID:
        break;
    default:
    {
        union { const char *s; dbus_uint64_t t; double d; } basic = { 0 };

        p_dbus_message_iter_get_basic( from, &basic );
        p_dbus_message_iter_append_basic( to, type, &basic );
    }
    }
}

static void open_var( DBusMessageIter *dict, const char *key, const char *signature, DBusMessageIter *entry, DBusMessageIter *var )
{
    p_dbus_message_iter_open_container( dict, DBUS_TYPE_DICT_ENTRY, NULL, entry );
    p_dbus_message_iter_append_basic( entry, DBUS_TYPE_STRING, &key );
    p_dbus_message_iter_open_container( entry, DBUS_TYPE_VARIANT, signature, var );
}

static void close_var( DBusMessageIter *dict, DBusMessageIter *entry, DBusMessageIter *var )
{
    p_dbus_message_iter_close_container( entry, var );
    p_dbus_message_iter_close_container( dict, entry );
}

static void append_basic_var( DBusMessageIter *dict, const char *key, int type, const char *signature, const void *value )
{
    DBusMessageIter entry, var;

    open_var( dict, key, signature, &entry, &var );
    p_dbus_message_iter_append_basic( &var, type, value );
    close_var( dict, &entry, &var );
}

static void append_addresses( DBusMessageIter *dict, const char *list )
{
    DBusMessageIter entry, var, arr, item;
    dbus_uint32_t prefix;
    char word[64];

    open_var( dict, "address-data", "aa{sv}", &entry, &var );
    p_dbus_message_iter_open_container( &var, DBUS_TYPE_ARRAY, "a{sv}", &arr );
    while (next_word( &list, word, sizeof(word), &prefix ))
    {
        p_dbus_message_iter_open_container( &arr, DBUS_TYPE_ARRAY, "{sv}", &item );
        append_str_var( &item, "address", word );
        append_basic_var( &item, "prefix", DBUS_TYPE_UINT32, "u", &prefix );
        p_dbus_message_iter_close_container( &arr, &item );
    }
    p_dbus_message_iter_close_container( &var, &arr );
    close_var( dict, &entry, &var );
}

static void append_dns( DBusMessageIter *dict, const char *list, int family )
{
    DBusMessageIter entry, var, arr, item;
    unsigned char address[16], *bytes = address;
    dbus_bool_t ignore = TRUE;
    char word[64];

    if (!list[0]) return;
    open_var( dict, "dns", family == AF_INET ? "au" : "aay", &entry, &var );
    p_dbus_message_iter_open_container( &var, DBUS_TYPE_ARRAY, family == AF_INET ? "u" : "ay", &arr );
    while (next_word( &list, word, sizeof(word), NULL ))
    {
        if (inet_pton( family, word, address ) != 1) continue;
        if (family == AF_INET)
        {
            dbus_uint32_t addr4;
            memcpy( &addr4, address, sizeof(addr4) );
            p_dbus_message_iter_append_basic( &arr, DBUS_TYPE_UINT32, &addr4 );
        }
        else
        {
            p_dbus_message_iter_open_container( &arr, DBUS_TYPE_ARRAY, "y", &item );
            p_dbus_message_iter_append_fixed_array( &item, DBUS_TYPE_BYTE, &bytes, 16 );
            p_dbus_message_iter_close_container( &arr, &item );
        }
    }
    p_dbus_message_iter_close_container( &var, &arr );
    close_var( dict, &entry, &var );
    /* as on Windows, servers given by hand take the place of DHCP's */
    append_basic_var( dict, "ignore-auto-dns", DBUS_TYPE_BOOLEAN, "b", &ignore );
}

static const char *method_name( DWORD method )
{
    return method == WEX_NET_IP_MANUAL ? "manual" : method == WEX_NET_IP_DISABLED ? "disabled" : "auto";
}

/* The new values of the ipv4 section. Its other keys, and the routes a person made, stay as they are in old. */
static void append_ip4( DBusMessageIter *dict, const WEX_NET_IP *ip, DBusMessage *old )
{
    const char *gateways = ip->gateways, *search = ip->search;
    DBusMessageIter value, routes, entry, var, arr, item;
    dbus_uint32_t metric;
    char word[128];

    append_str_var( dict, "method", method_name( ip->method ));
    if (ip->method == WEX_NET_IP_DISABLED) return;
    if (ip->addresses[0]) append_addresses( dict, ip->addresses );   /* with DHCP too: more addresses beside its own */
    else gateways = "";                                              /* NetworkManager takes a gateway only with an address */
    if (next_word( &gateways, word, sizeof(word), &metric ))
    {
        dbus_int64_t route_metric = metric;

        append_str_var( dict, "gateway", word );
        if (metric) append_basic_var( dict, "route-metric", DBUS_TYPE_INT64, "x", &route_metric );
    }

    open_var( dict, "route-data", "aa{sv}", &entry, &var );
    p_dbus_message_iter_open_container( &var, DBUS_TYPE_ARRAY, "a{sv}", &arr );
    if (setting_find( old, "ipv4", "route-data", &value ) && p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_ARRAY)
        for (p_dbus_message_iter_recurse( &value, &routes ); p_dbus_message_iter_get_arg_type( &routes ) == DBUS_TYPE_ARRAY;
             p_dbus_message_iter_next( &routes ))
            if (!is_default_route( &routes, word, sizeof(word) )) copy_value( &routes, &arr );
    while (next_word( &gateways, word, sizeof(word), &metric ))
    {
        dbus_uint32_t prefix = 0;

        p_dbus_message_iter_open_container( &arr, DBUS_TYPE_ARRAY, "{sv}", &item );
        append_str_var( &item, "dest", "0.0.0.0" );
        append_basic_var( &item, "prefix", DBUS_TYPE_UINT32, "u", &prefix );
        append_str_var( &item, "next-hop", word );
        if (metric) append_basic_var( &item, "metric", DBUS_TYPE_UINT32, "u", &metric );
        p_dbus_message_iter_close_container( &arr, &item );
    }
    p_dbus_message_iter_close_container( &var, &arr );
    close_var( dict, &entry, &var );

    append_dns( dict, ip->dns, AF_INET );
    if (!search[0]) return;
    open_var( dict, "dns-search", "as", &entry, &var );
    p_dbus_message_iter_open_container( &var, DBUS_TYPE_ARRAY, "s", &arr );
    while (next_word( &search, word, sizeof(word), NULL ))
    {
        const char *s = word;
        if (valid_utf8( s )) p_dbus_message_iter_append_basic( &arr, DBUS_TYPE_STRING, &s );
    }
    p_dbus_message_iter_close_container( &var, &arr );
    close_var( dict, &entry, &var );
}

static void append_ip6( DBusMessageIter *dict, const WEX_NET_IP *ip )
{
    append_str_var( dict, "method", method_name( ip->method6 ));
    if (ip->method6 == WEX_NET_IP_DISABLED) return;
    if (ip->addresses6[0])
    {
        append_addresses( dict, ip->addresses6 );
        if (ip->gateway6[0]) append_str_var( dict, "gateway", ip->gateway6 );
    }
    append_dns( dict, ip->dns6, AF_INET6 );
}

/* what a change of a profile replaces; NULL/FALSE: stays */
struct nm_change
{
    const WEX_NET_IP *ip4, *ip6;
    const char *id;
    const char *psk;                /* non-NULL: replace 802-11-wireless-security key fields and write this psk */
    BOOL clear_psk;                 /* TRUE (with psk == NULL): replace key fields and omit psk */
    const char *key_mgmt;           /* when psk != NULL || clear_psk: value to write, or NULL to omit */
    const dbus_uint32_t *psk_flags; /* when psk != NULL || clear_psk: value to write, or NULL to omit */
};

/* Is this key given anew? NetworkManager's settings have the addresses and routes twice, in an old and a new form, and
 * its service believes the old one when both are there: that goes with the new one. */
static BOOL is_replaced( const struct nm_change *change, const char *section, const char *key )
{
    static const char *const ip_keys[] = { "method", "addresses", "address-data", "address-labels", "gateway", "dns", "dns-data",
                                           "ignore-auto-dns" };
    static const char *const route_keys[] = { "routes", "route-data", "dns-search" };
    BOOL ip4 = change->ip4 && !strcmp( section, "ipv4" ), ip6 = change->ip6 && !strcmp( section, "ipv6" );
    unsigned int i;

    if (change->id && !strcmp( section, "connection" )) return !strcmp( key, "id" );
    if ((change->psk || change->clear_psk) && !strcmp( section, "802-11-wireless-security" ))
        return !strcmp( key, "key-mgmt" ) || !strcmp( key, "psk" ) || !strcmp( key, "psk-flags" );
    if (!ip4 && !ip6) return FALSE;
    for (i = 0; i < ARRAYSIZE(ip_keys); i++) if (!strcmp( key, ip_keys[i] )) return TRUE;
    if (ip4 && !strcmp( key, "route-metric" )) return change->ip4->gateways[0] != 0 || change->ip4->method == WEX_NET_IP_DISABLED;
    if (ip4 || change->ip6->method6 == WEX_NET_IP_DISABLED)
        for (i = 0; i < ARRAYSIZE(route_keys); i++) if (!strcmp( key, route_keys[i] )) return TRUE;
    return FALSE;
}

static void append_section( DBusMessageIter *conn, const char *name, DBusMessageIter *old_keys, const struct nm_change *change,
                            DBusMessage *old )
{
    DBusMessageIter section, dict, entry;
    const char *key;

    begin_section( conn, &section, &dict, name );
    if (old_keys && p_dbus_message_iter_get_arg_type( old_keys ) == DBUS_TYPE_ARRAY)
        for (p_dbus_message_iter_recurse( old_keys, &entry ); p_dbus_message_iter_get_arg_type( &entry ) == DBUS_TYPE_DICT_ENTRY;
             p_dbus_message_iter_next( &entry ))
        {
            DBusMessageIter first;

            p_dbus_message_iter_recurse( &entry, &first );
            p_dbus_message_iter_get_basic( &first, &key );
            if (!is_replaced( change, name, key )) copy_value( &entry, &dict );
        }
    if (change->id && !strcmp( name, "connection" )) append_str_var( &dict, "id", change->id );
    if ((change->psk || change->clear_psk) && !strcmp( name, "802-11-wireless-security" ))
    {
        if (change->key_mgmt) append_str_var( &dict, "key-mgmt", change->key_mgmt );
        if (change->psk) append_str_var( &dict, "psk", change->psk );
        if (change->psk_flags) append_basic_var( &dict, "psk-flags", DBUS_TYPE_UINT32, "u", change->psk_flags );
    }
    if (change->ip4 && !strcmp( name, "ipv4" )) append_ip4( &dict, change->ip4, old );
    if (change->ip6 && !strcmp( name, "ipv6" )) append_ip6( &dict, change->ip6 );
    end_section( conn, &section, &dict );
}

/* Writes a changed profile: NetworkManager wants all of its settings, so the others are given back as they were. GetSettings
 * leaves the passwords out, and Update2 keeps those it has when it gets none. A changed key is on trial: it is in
 * NetworkManager's memory only, and the disk keeps the old one until save_profile, also when this program or the computer stops.
 * NetworkManager itself goes on with it after an attempt that was cut off, until the next restart. The old key that GetSecrets
 * gives can therefore be one that never worked, or be missing: a failed attempt puts it back in memory, never on the disk. */
static DWORD update_profile( const char *path, const struct nm_change *change, char *message, size_t size )
{
    DBusMessage *old = nm_reply( path, NM_CONN, "GetSettings" ), *msg;
    DBusMessageIter it, conn, from, sections, entry, args;
    dbus_uint32_t flags = change->psk || change->clear_psk ? NM_UPDATE2_IN_MEMORY : NM_UPDATE2_TO_DISK;
    BOOL has_ip4 = FALSE, has_ip6 = FALSE, has_sec = FALSE;
    const char *name;
    DWORD err;

    if (!old) return ERROR_NOT_FOUND;
    msg = p_dbus_message_new_method_call( NM_DEST, path, NM_CONN, "Update2" );
    if (!msg) { p_dbus_message_unref( old ); return ERROR_NOT_ENOUGH_MEMORY; }
    p_dbus_message_iter_init_append( msg, &it );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sa{sv}}", &conn );
    if (p_dbus_message_iter_init( old, &from ) && p_dbus_message_iter_get_arg_type( &from ) == DBUS_TYPE_ARRAY)
        for (p_dbus_message_iter_recurse( &from, &sections );
             p_dbus_message_iter_get_arg_type( &sections ) == DBUS_TYPE_DICT_ENTRY; p_dbus_message_iter_next( &sections ))
        {
            p_dbus_message_iter_recurse( &sections, &entry );
            p_dbus_message_iter_get_basic( &entry, &name );
            p_dbus_message_iter_next( &entry );
            append_section( &conn, name, &entry, change, old );
            if (!strcmp( name, "ipv4" )) has_ip4 = TRUE;
            if (!strcmp( name, "ipv6" )) has_ip6 = TRUE;
            if (!strcmp( name, "802-11-wireless-security" )) has_sec = TRUE;
        }
    if (change->ip4 && !has_ip4) append_section( &conn, "ipv4", NULL, change, old );
    if (change->ip6 && !has_ip6) append_section( &conn, "ipv6", NULL, change, old );
    if ((change->psk || (change->clear_psk && (change->key_mgmt || change->psk_flags))) && !has_sec)
        append_section( &conn, "802-11-wireless-security", NULL, change, old );
    p_dbus_message_iter_close_container( &it, &conn );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_UINT32, &flags );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sv}", &args );
    p_dbus_message_iter_close_container( &it, &args );
    err = call_bus( msg, NULL, message, size );
    p_dbus_message_unref( msg );
    p_dbus_message_unref( old );
    return err;
}

/* Puts a profile on the disk as NetworkManager has it in its memory. */
static DWORD save_profile( const char *path, char *message, size_t size )
{
    DBusMessage *msg = p_dbus_message_new_method_call( NM_DEST, path, NM_CONN, "Update2" );
    dbus_uint32_t flags = NM_UPDATE2_TO_DISK;
    DBusMessageIter it, none;
    DWORD err;

    if (!msg) return ERROR_NOT_ENOUGH_MEMORY;
    p_dbus_message_iter_init_append( msg, &it );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sa{sv}}", &none );
    p_dbus_message_iter_close_container( &it, &none );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_UINT32, &flags );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sv}", &none );
    p_dbus_message_iter_close_container( &it, &none );
    err = call_bus( msg, NULL, message, size );
    p_dbus_message_unref( msg );
    return err;
}

static dbus_int64_t monotonic_ms( void )
{
    struct timespec now;

    clock_gettime( CLOCK_MONOTONIC, &now );
    return (dbus_int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* NMDeviceStateReason as WEX_NET_FAIL_* */
static DWORD device_failure( dbus_uint32_t reason )
{
    switch (reason)
    {
    case 7: case 8: case 9: case 10: return WEX_NET_FAIL_KEY;           /* no secrets, the supplicant's failures */
    case 5: case 6: case 15: case 16: case 17: case 20: case 21: case 22: return WEX_NET_FAIL_ADDRESS;
    case 11: return WEX_NET_FAIL_TIMEOUT;
    case 40: return WEX_NET_FAIL_CABLE;
    case 53: return WEX_NET_FAIL_NOT_FOUND;
    default: return WEX_NET_FAIL_OTHER;
    }
}

/* NMActiveConnectionStateReason as WEX_NET_FAIL_* */
static DWORD active_failure( dbus_uint32_t reason )
{
    switch (reason)
    {
    case 9: case 10: return WEX_NET_FAIL_KEY;
    case 5: return WEX_NET_FAIL_ADDRESS;
    case 6: case 7: return WEX_NET_FAIL_TIMEOUT;
    default: return WEX_NET_FAIL_OTHER;
    }
}

/* Sends a call that activates a connection and waits until it is up or has failed. NetworkManager answers the call at once
 * and tells the rest, with the reason, in signals only: the call goes over a connection of its own that gets them.
 * profile (may be NULL) gets the path of the profile the call made. */
static DWORD activate_and_wait( DBusMessage *msg, const char *device, char *profile, size_t profile_size, DWORD *reason,
                                char *message, size_t size )
{
    static const char *const matches[] =
    {
        "type='signal',sender='org.freedesktop.NetworkManager',interface='org.freedesktop.NetworkManager.Device',member='StateChanged'",
        "type='signal',sender='org.freedesktop.NetworkManager',interface='org.freedesktop.NetworkManager.Connection.Active',member='StateChanged'"
    };
    DWORD ret = ERROR_IO_PENDING, device_reason = WEX_NET_FAIL_OTHER;
    dbus_int64_t end = 0;
    char active[128] = "";
    DBusConnection *bus;
    DBusMessage *reply = NULL, *sig;
    DBusMessageIter it;
    DBusError error;
    unsigned int i;

    *reason = WEX_NET_FAIL_OTHER;
    if (message && size) message[0] = 0;
    p_dbus_error_init( &error );
    if (!(bus = p_dbus_bus_get_private( DBUS_BUS_SYSTEM, &error )))
    {
        p_dbus_error_free( &error );
        return ERROR_NOT_SUPPORTED;
    }
    p_dbus_connection_set_exit_on_disconnect( bus, FALSE );
    for (i = 0; i < ARRAYSIZE(matches) && !p_dbus_error_is_set( &error ); i++) p_dbus_bus_add_match( bus, matches[i], &error );
    if (!p_dbus_error_is_set( &error ))
        reply = p_dbus_connection_send_with_reply_and_block( bus, msg, call_timeout( msg ), &error );
    if (!reply)
    {
        ret = map_error( &error );
        if (message && size && error.message) snprintf( message, size, "%s", error.message );
        p_dbus_error_free( &error );
        goto done;
    }
    /* the active connection comes last; a call that makes a profile gives that first */
    if (p_dbus_message_iter_init( reply, &it ))
        for (i = 0; p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_OBJECT_PATH; i++, p_dbus_message_iter_next( &it ))
        {
            const char *path;

            p_dbus_message_iter_get_basic( &it, &path );
            if (!i && profile) snprintf( profile, profile_size, "%s", path );
            if (!profile || i >= 1) snprintf( active, sizeof(active), "%s", path );
        }
    p_dbus_message_unref( reply );
    if (!active[0]) { ret = ERROR_GEN_FAILURE; goto done; }

    end = monotonic_ms() + NM_WAIT;
    while (ret == ERROR_IO_PENDING)
    {
        while (ret == ERROR_IO_PENDING && (sig = p_dbus_connection_pop_message( bus )))
        {
            const char *path = p_dbus_message_get_path( sig ), *iface = p_dbus_message_get_interface( sig );
            const char *member = p_dbus_message_get_member( sig );
            dbus_uint32_t value[3] = { 0 };

            if (path && iface && member && !strcmp( member, "StateChanged" ) && p_dbus_message_iter_init( sig, &it ))
            {
                for (i = 0; i < ARRAYSIZE(value) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_UINT32; i++)
                {
                    p_dbus_message_iter_get_basic( &it, &value[i] );
                    p_dbus_message_iter_next( &it );
                }
                /* the device: new state, old state, reason; it says why, just before the active connection ends */
                if (!strcmp( iface, NM_DEV ) && !strcmp( path, device ) && value[0] == 120)
                    device_reason = device_failure( value[2] );
                else if (!strcmp( iface, NM_ACTIVE ) && !strcmp( path, active ))
                {
                    if (value[0] == NM_ACTIVE_ACTIVATED) ret = ERROR_SUCCESS;
                    else if (value[0] == NM_ACTIVE_DEACTIVATED)
                    {
                        *reason = device_reason ? device_reason : active_failure( value[1] );
                        ret = ERROR_CONNECTION_ABORTED;
                    }
                }
            }
            p_dbus_message_unref( sig );
        }
        if (ret != ERROR_IO_PENDING) break;
        if (monotonic_ms() >= end)
        {
            *reason = WEX_NET_FAIL_TIMEOUT;
            ret = ERROR_TIMEOUT;
        }
        else if (!p_dbus_connection_read_write( bus, 500 )) ret = ERROR_NOT_SUPPORTED;   /* the bus is gone */
    }
done:
    p_dbus_connection_close( bus );
    p_dbus_connection_unref( bus );
    return ret;
}

/* Activates a profile. An Ethernet adapter without one gets one with DHCP, as a new adapter has it on Windows. */
static DWORD activate_target( const struct nm_target *target, BOOL adapter, DWORD *reason, char *message, size_t size )
{
    const char *none = "/", *profile = target->profile[0] ? target->profile : none;
    const char *device = adapter && target->dev.path[0] ? target->dev.path : none;
    DBusMessage *msg;
    DWORD err;

    if (target->type == WEX_NET_ETHERNET && !target->profile[0])
    {
        DBusMessageIter it, conn, section, dict;
        char name[64];

        snprintf( name, sizeof(name), "Ethernet (%s)", target->dev.name );
        if (!valid_utf8( name )) return ERROR_INVALID_PARAMETER;
        msg = p_dbus_message_new_method_call( NM_DEST, NM_PATH, NM_IFACE, "AddAndActivateConnection" );
        if (!msg) return ERROR_NOT_ENOUGH_MEMORY;
        p_dbus_message_iter_init_append( msg, &it );
        p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sa{sv}}", &conn );
        begin_section( &conn, &section, &dict, "connection" );
        append_str_var( &dict, "id", name );
        append_str_var( &dict, "type", "802-3-ethernet" );
        append_str_var( &dict, "interface-name", target->dev.name );
        end_section( &conn, &section, &dict );
        p_dbus_message_iter_close_container( &it, &conn );
        p_dbus_message_iter_append_basic( &it, DBUS_TYPE_OBJECT_PATH, &device );
        p_dbus_message_iter_append_basic( &it, DBUS_TYPE_OBJECT_PATH, &none );
    }
    else
    {
        msg = p_dbus_message_new_method_call( NM_DEST, NM_PATH, NM_IFACE, "ActivateConnection" );
        if (!msg) return ERROR_NOT_ENOUGH_MEMORY;
        p_dbus_message_append_args( msg, DBUS_TYPE_OBJECT_PATH, &profile, DBUS_TYPE_OBJECT_PATH, &device,
                                    DBUS_TYPE_OBJECT_PATH, &none, DBUS_TYPE_INVALID );
    }
    err = activate_and_wait( msg, device, NULL, 0, reason, message, size );
    p_dbus_message_unref( msg );
    return err;
}

/* a boolean property of NetworkManager itself */
static DWORD nm_set_switch( const char *name, BOOL on, char *message, size_t size )
{
    DBusMessage *msg = p_dbus_message_new_method_call( NM_DEST, NM_PATH, PROPERTIES_IFACE, "Set" );
    const char *iface = NM_IFACE;
    dbus_bool_t value = on;
    DBusMessageIter it, var;
    DWORD err;

    if (!msg) return ERROR_NOT_ENOUGH_MEMORY;
    p_dbus_message_iter_init_append( msg, &it );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_STRING, &iface );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_STRING, &name );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_VARIANT, "b", &var );
    p_dbus_message_iter_append_basic( &var, DBUS_TYPE_BOOLEAN, &value );
    p_dbus_message_iter_close_container( &it, &var );
    err = call_bus( msg, NULL, message, size );
    p_dbus_message_unref( msg );
    return err;
}

/* Validate IPv4/IPv6 fields in WEX_NET_IP before sending them to NetworkManager. */
static BOOL valid_ip_word_list( const char *list, int family, BOOL need_prefix, BOOL need_one, BOOL allow_metric )
{
    const char *p = list;
    char word[128];
    unsigned char addr[16];
    dbus_uint32_t max_num = allow_metric ? 65535 : (family == AF_INET ? 32 : 128);
    int count = 0;

    while (next_word( &p, word, sizeof(word), NULL ))
    {
        char *slash = strchr( word, '/' );
        if (slash)
        {
            char *end = NULL;
            unsigned long num;
            if (!need_prefix && !allow_metric) return FALSE;
            *slash = 0;
            if (!slash[1]) return FALSE;
            num = strtoul( slash + 1, &end, 10 );
            if (*end || num > max_num || (need_prefix && num == 0)) return FALSE;
        }
        else if (need_prefix) return FALSE;
        if (inet_pton( family, word, addr ) != 1) return FALSE;
        count++;
    }
    return !need_one || count > 0;
}

static BOOL valid_search_list( const char *list )
{
    const char *p = list;
    char word[128];

    while (next_word( &p, word, sizeof(word), NULL ))
    {
        size_t i;
        if (!word[0] || word[0] == '.' || strstr( word, ".." )) return FALSE;
        for (i = 0; word[i]; i++)
        {
            unsigned char c = (unsigned char)word[i];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '-' || c == '.' || c == '_'))
                return FALSE;
        }
    }
    return TRUE;
}

static BOOL valid_net_ip( WEX_NET_IP *ip, DWORD which, char *message, size_t size )
{
    ip->addresses[sizeof(ip->addresses) - 1] = 0;
    ip->gateways[sizeof(ip->gateways) - 1] = 0;
    ip->dns[sizeof(ip->dns) - 1] = 0;
    ip->search[sizeof(ip->search) - 1] = 0;
    ip->addresses6[sizeof(ip->addresses6) - 1] = 0;
    ip->gateway6[sizeof(ip->gateway6) - 1] = 0;
    ip->dns6[sizeof(ip->dns6) - 1] = 0;

    if (!(which & (WEX_NET_SET_IP4 | WEX_NET_SET_IP6)))
    {
        snprintf( message, size, "No IP settings were selected to change." );
        return FALSE;
    }
    if (which & WEX_NET_SET_IP4)
    {
        if (ip->method > WEX_NET_IP_DISABLED)
        {
            snprintf( message, size, "The IPv4 method cannot be changed from here." );
            return FALSE;
        }
        if (ip->method != WEX_NET_IP_DISABLED)
        {
            if (!valid_ip_word_list( ip->addresses, AF_INET, TRUE, ip->method == WEX_NET_IP_MANUAL, FALSE ))
            {
                snprintf( message, size, "The IPv4 address list is not valid." );
                return FALSE;
            }
            if (!valid_ip_word_list( ip->gateways, AF_INET, FALSE, FALSE, TRUE ))
            {
                snprintf( message, size, "The IPv4 gateway list is not valid." );
                return FALSE;
            }
            if (!valid_ip_word_list( ip->dns, AF_INET, FALSE, FALSE, FALSE ))
            {
                snprintf( message, size, "The IPv4 DNS server list is not valid." );
                return FALSE;
            }
            if (!valid_search_list( ip->search ))
            {
                snprintf( message, size, "The DNS suffix list is not valid." );
                return FALSE;
            }
        }
    }
    if (which & WEX_NET_SET_IP6)
    {
        if (ip->method6 > WEX_NET_IP_DISABLED)
        {
            snprintf( message, size, "The IPv6 method cannot be changed from here." );
            return FALSE;
        }
        if (ip->method6 != WEX_NET_IP_DISABLED)
        {
            if (!valid_ip_word_list( ip->addresses6, AF_INET6, TRUE, ip->method6 == WEX_NET_IP_MANUAL, FALSE ))
            {
                snprintf( message, size, "The IPv6 address list is not valid." );
                return FALSE;
            }
            if (ip->gateway6[0])
            {
                unsigned char addr6[16];
                if (inet_pton( AF_INET6, ip->gateway6, addr6 ) != 1)
                {
                    snprintf( message, size, "The IPv6 gateway address is not valid." );
                    return FALSE;
                }
            }
            if (!valid_ip_word_list( ip->dns6, AF_INET6, FALSE, FALSE, FALSE ))
            {
                snprintf( message, size, "The IPv6 DNS server list is not valid." );
                return FALSE;
            }
        }
    }
    return TRUE;
}

static NTSTATUS net_set_ip( void *args )
{
    struct net_set_ip_params *params = args;
    struct nm_change change = {0};
    struct nm_target target;
    DBusMessage *msg;
    DBusMessageIter it, conn;
    dbus_uint64_t version = 0;
    dbus_uint32_t flags = 0;
    DWORD reason;

    params->key[sizeof(params->key) - 1] = 0;
    params->message[0] = 0;
    if (!valid_net_ip( &params->ip, params->which, params->message, sizeof(params->message) ))
    {
        params->err = ERROR_INVALID_PARAMETER;
        return STATUS_SUCCESS;
    }
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if (!valid_utf8( params->key )) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    if (!find_target( params->key, &target ) || !target.profile[0]) { params->err = ERROR_NOT_FOUND; return STATUS_SUCCESS; }
    if (params->which & WEX_NET_SET_IP4) change.ip4 = &params->ip;
    if (params->which & WEX_NET_SET_IP6) change.ip6 = &params->ip;
    params->err = update_profile( target.profile, &change, params->message, sizeof(params->message) );
    if (params->err || !target.active[0] || !target.dev.path[0]) return STATUS_SUCCESS;

    /* the connection in use takes the new settings without going down; what Reapply cannot do needs a new start */
    msg = p_dbus_message_new_method_call( NM_DEST, target.dev.path, NM_DEV, "Reapply" );
    if (!msg) { params->err = ERROR_NOT_ENOUGH_MEMORY; return STATUS_SUCCESS; }
    p_dbus_message_iter_init_append( msg, &it );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sa{sv}}", &conn );
    p_dbus_message_iter_close_container( &it, &conn );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_UINT64, &version );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_UINT32, &flags );
    params->err = call_bus( msg, NULL, params->message, sizeof(params->message) );
    if (params->err && params->err != ERROR_ACCESS_DENIED && params->err != ERROR_CANCELLED)
    {
        params->err = activate_target( &target, target.type == WEX_NET_ETHERNET || target.type == WEX_NET_WIFI, &reason,
                                       params->message, sizeof(params->message) );
        if (params->err && !params->message[0])
        {
            static const char *const reasons[] =
            {
                "",
                "The network key or password is missing or not correct.",
                "The network did not give this computer an address.",
                "The network did not answer in time.",
                "The wireless network is not in range.",
                "The network cable is unplugged.",
            };
            if (reason > 0 && reason < ARRAYSIZE(reasons)) snprintf( params->message, sizeof(params->message), "%s", reasons[reason] );
        }
    }
    p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

static NTSTATUS net_action( void *args )
{
    struct net_action_params *params = args;
    char *message = params->message;
    const size_t size = sizeof(params->message);
    struct nm_target target;
    BOOL adapter;

    params->key[sizeof(params->key) - 1] = 0;
    params->reason = WEX_NET_FAIL_OTHER;
    message[0] = 0;
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if (!valid_utf8( params->key )) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    if (!find_target( params->key, &target )) { params->err = ERROR_NOT_FOUND; return STATUS_SUCCESS; }
    adapter = target.type == WEX_NET_ETHERNET || target.type == WEX_NET_WIFI;

    if (target.type == WEX_NET_WIFI && (params->action == WEX_NET_ACTION_ENABLE || params->action == WEX_NET_ACTION_DISABLE))
    {
        /* the adapter as a whole, which NetworkManager remembers; WEX_NET_ACTION_LEAVE only leaves the network */
        dbus_bool_t hardware = TRUE;
        struct prop props[] = { { "WirelessHardwareEnabled", DBUS_TYPE_BOOLEAN, &hardware, 0 } };

        get_properties( NM_DEST, NM_PATH, NM_IFACE, props, 1 );
        if (params->action == WEX_NET_ACTION_ENABLE && !hardware) params->err = ERROR_NOT_READY;
        else params->err = nm_set_switch( "WirelessEnabled", params->action == WEX_NET_ACTION_ENABLE, message, size );
        return STATUS_SUCCESS;
    }
    switch (params->action)
    {
    case WEX_NET_ACTION_DISABLE:
    case WEX_NET_ACTION_LEAVE:
    {
        const char *active = target.active;
        DBusMessage *msg;

        if (!target.active[0]) { params->err = ERROR_SUCCESS; break; }
        if (adapter) msg = p_dbus_message_new_method_call( NM_DEST, target.dev.path, NM_DEV, "Disconnect" );
        else if ((msg = p_dbus_message_new_method_call( NM_DEST, NM_PATH, NM_IFACE, "DeactivateConnection" )))
            p_dbus_message_append_args( msg, DBUS_TYPE_OBJECT_PATH, &active, DBUS_TYPE_INVALID );
        if (!msg) { params->err = ERROR_NOT_ENOUGH_MEMORY; break; }
        params->err = call_bus( msg, NULL, message, size );
        p_dbus_message_unref( msg );
        break;
    }
    case WEX_NET_ACTION_ENABLE:
        params->err = activate_target( &target, adapter, &params->reason, message, size );
        break;
    case WEX_NET_ACTION_RENEW:
        if (!target.profile[0]) params->err = ERROR_NOT_FOUND;
        else params->err = activate_target( &target, adapter, &params->reason, message, size );
        break;
    default:
        params->err = ERROR_INVALID_PARAMETER;
        break;
    }
    return STATUS_SUCCESS;
}

static BOOL valid_connection_name_utf8( const char *name )
{
    static const char invalid[] = "\\/:*?\"<>|";
    const unsigned char *p;

    if (!name[0] || !valid_utf8( name )) return FALSE;
    for (p = (const unsigned char *)name; *p; p++)
        if (*p < 0x20 || *p == 0x7f || strchr( invalid, (char)*p )) return FALSE;
    return TRUE;
}

static NTSTATUS net_rename( void *args )
{
    struct net_rename_params *params = args;
    struct nm_change change = { NULL, NULL, params->name };
    struct nm_target target;

    params->key[sizeof(params->key) - 1] = params->name[sizeof(params->name) - 1] = 0;
    params->message[0] = 0;
    if (!load_dbus()) params->err = ERROR_NOT_SUPPORTED;
    else if (!valid_utf8( params->key ) || !valid_connection_name_utf8( params->name )) params->err = ERROR_INVALID_PARAMETER;
    else if (!find_target( params->key, &target ) || !target.profile[0]) params->err = ERROR_NOT_FOUND;
    else params->err = update_profile( target.profile, &change, params->message, sizeof(params->message) );
    return STATUS_SUCCESS;
}

struct wifi_sec_backup
{
    BOOL has_key_mgmt;
    char key_mgmt[64];
    BOOL has_psk_flags;
    dbus_uint32_t psk_flags;
    BOOL has_psk;
    char psk[128];
};

/* Checks that a saved profile may receive a plain PSK/SAE key (key-mgmt is wpa-psk, sae, or missing)
 * and reads its current key via GetSecrets so it can be restored in memory on any failed join. */
static DWORD check_and_backup_wifi_sec( const char *path, struct wifi_sec_backup *backup, char *message, size_t size )
{
    DBusMessage *settings, *msg, *secrets = NULL;
    DBusMessageIter value;
    const char *sec_name = "802-11-wireless-security";

    memset( backup, 0, sizeof(*backup) );
    if (!(settings = nm_reply( path, NM_CONN, "GetSettings" ))) return ERROR_NOT_FOUND;
    if (setting_find( settings, sec_name, "key-mgmt", &value ) &&
        p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_STRING)
    {
        const char *km = NULL;
        p_dbus_message_iter_get_basic( &value, &km );
        if (km && km[0])
        {
            if (strcmp( km, "wpa-psk" ) && strcmp( km, "sae" ))
            {
                snprintf( message, size, "This saved wireless profile does not use a network key (key management: %s).", km );
                p_dbus_message_unref( settings );
                return ERROR_NOT_SUPPORTED;
            }
            snprintf( backup->key_mgmt, sizeof(backup->key_mgmt), "%s", km );
            backup->has_key_mgmt = TRUE;
        }
    }
    if (setting_find( settings, sec_name, "psk-flags", &value ) &&
        p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_UINT32)
    {
        p_dbus_message_iter_get_basic( &value, &backup->psk_flags );
        backup->has_psk_flags = TRUE;
    }
    p_dbus_message_unref( settings );

    if ((msg = p_dbus_message_new_method_call( NM_DEST, path, NM_CONN, "GetSecrets" )))
    {
        p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &sec_name, DBUS_TYPE_INVALID );
        if (call_system( msg, &secrets )) secrets = NULL;
        p_dbus_message_unref( msg );
    }
    if (secrets)
    {
        if (setting_find( secrets, sec_name, "psk", &value ) &&
            p_dbus_message_iter_get_arg_type( &value ) == DBUS_TYPE_STRING)
        {
            const char *s = NULL;
            size_t slen;
            p_dbus_message_iter_get_basic( &value, &s );
            if (s && s[0] && (slen = strlen( s )) < sizeof(backup->psk))
            {
                memcpy( backup->psk, s, slen + 1 );
                backup->has_psk = TRUE;
            }
        }
        p_dbus_message_unref( secrets );
    }
    return ERROR_SUCCESS;
}

/* A network with WPA3 refuses a wrong password before it lets the computer in. NetworkManager (seen with 1.52.1) has no reason
 * for that: it tries for 25 seconds and says that the network was not found. It was, when a scan has seen it since the first
 * try (since, in seconds of CLOCK_BOOTTIME); the list alone does not say so, it keeps a network that is gone for minutes.
 * A weak signal and a network that refuses for another reason (too many computers) look the same: WEX_NET_FAIL_UNSURE. */
static BOOL wifi_with_sae_seen( const char *dev, const char *wanted, int since )
{
    DBusMessage *msg = p_dbus_message_new_method_call( NM_DEST, dev, NM_WIFI, "GetAllAccessPoints" ), *reply;
    DBusMessageIter it, arr;
    BOOL found = FALSE;
    DWORD err;

    if (!msg) return FALSE;
    err = call_system( msg, &reply );
    p_dbus_message_unref( msg );
    if (err) return FALSE;
    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
        for (p_dbus_message_iter_recurse( &it, &arr ); !found && p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_OBJECT_PATH;
             p_dbus_message_iter_next( &arr ))
        {
            const char *path;
            char ssid[64] = "";
            dbus_uint32_t rsn = 0;
            int seen = -1;
            struct prop ap[] = { { "Ssid", DBUS_TYPE_ARRAY, ssid, sizeof(ssid) }, { "RsnFlags", DBUS_TYPE_UINT32, &rsn, 0 },
                                 { "LastSeen", DBUS_TYPE_INT32, &seen, 0 } };

            p_dbus_message_iter_get_basic( &arr, &path );
            found = !get_properties( NM_DEST, path, NM_AP, ap, ARRAYSIZE(ap) ) && (rsn & SEC_SAE) && seen >= since &&
                    !strcmp( ssid, wanted );
        }
    p_dbus_message_unref( reply );
    return found;
}

/* activate_and_wait for the wireless network ssid; profile is NULL for a saved one, which may have a password */
static DWORD activate_wifi_and_wait( DBusMessage *msg, const char *dev, char *profile, size_t profile_size,
                                     struct net_join_wifi_params *params )
{
    struct timespec start;
    DWORD err;

    clock_gettime( CLOCK_BOOTTIME, &start );
    err = activate_and_wait( msg, dev, profile, profile_size, &params->reason, params->message, sizeof(params->message) );
    if (err && params->reason == WEX_NET_FAIL_NOT_FOUND && (params->passphrase[0] || !profile) &&
        wifi_with_sae_seen( dev, params->ssid, start.tv_sec ))
        params->reason = WEX_NET_FAIL_KEY | WEX_NET_FAIL_UNSURE;
    return err;
}

static NTSTATUS net_join_wifi( void *args )
{
    struct net_join_wifi_params *params = args;
    struct wifi_sec_backup backup;
    char dev[128], saved[128] = "", profile[128] = "";
    BOOL updated = FALSE;
    DBusMessage *msg;

    memset( &backup, 0, sizeof(backup) );
    params->ssid[sizeof(params->ssid) - 1] = 0;
    params->passphrase[sizeof(params->passphrase) - 1] = 0;
    params->message[0] = 0;
    params->reason = WEX_NET_FAIL_OTHER;
    if (!load_dbus() || !nm_first_wifi( dev, sizeof(dev) )) params->err = ERROR_NOT_SUPPORTED;
    else if (!valid_utf8( params->ssid ) || !valid_utf8( params->passphrase ) ||
             !valid_wifi_credentials( params->ssid, params->passphrase, params->flags & WEX_WIFI_JOIN_SAE, params->message, sizeof(params->message) ))
        params->err = ERROR_INVALID_PARAMETER;
    else if (find_wifi_profile( params->ssid, saved, sizeof(saved) ))
    {
        /* activate the saved profile instead of creating a duplicate; update its key only when one was supplied */
        params->err = ERROR_SUCCESS;
        if (params->passphrase[0])
        {
            params->err = check_and_backup_wifi_sec( saved, &backup, params->message, sizeof(params->message) );
            if (!params->err)
            {
                dbus_uint32_t psk_flags = 0;
                /* The flag comes from the list of networks, and anybody can put one of this name on the air. A profile with WPA3 keeps it as
                 * long as the network is seen with WPA3 at all: with WPA2 the new password could be guessed from what is sent. */
                BOOL sae = (params->flags & WEX_WIFI_JOIN_SAE) ||
                           (backup.has_key_mgmt && !strcmp( backup.key_mgmt, "sae" ) && wifi_with_sae_seen( dev, params->ssid, 0 ));
                struct nm_change change = { NULL, NULL, NULL, params->passphrase, FALSE, sae ? "sae" : "wpa-psk", &psk_flags };
                params->err = update_profile( saved, &change, params->message, sizeof(params->message) );
                updated = !params->err;
            }
        }
        if (!params->err)
        {
            const char *conn = saved, *device = dev, *none = "/";

            msg = p_dbus_message_new_method_call( NM_DEST, NM_PATH, NM_IFACE, "ActivateConnection" );
            if (!msg) params->err = ERROR_NOT_ENOUGH_MEMORY;
            else
            {
                p_dbus_message_append_args( msg, DBUS_TYPE_OBJECT_PATH, &conn, DBUS_TYPE_OBJECT_PATH, &device,
                                            DBUS_TYPE_OBJECT_PATH, &none, DBUS_TYPE_INVALID );
                params->err = activate_wifi_and_wait( msg, dev, NULL, 0, params );
                p_dbus_message_unref( msg );
            }
            if (!params->err && updated) params->err = save_profile( saved, params->message, sizeof(params->message) );
            if (params->err && updated)
            {
                BOOL restore_psk = backup.has_psk;
                BOOL clear_psk = !backup.has_psk &&
                                 ((backup.has_psk_flags && backup.psk_flags != 0) ||
                                  (params->reason & WEX_NET_FAIL_REASON_MASK) == WEX_NET_FAIL_KEY);

                if (restore_psk || clear_psk)
                {
                    struct nm_change restore = {
                        NULL, NULL, NULL,
                        restore_psk ? backup.psk : NULL,
                        clear_psk,
                        backup.has_key_mgmt ? backup.key_mgmt : NULL,
                        backup.has_psk_flags ? &backup.psk_flags : NULL
                    };
                    char restore_msg[512];
                    DWORD restore_err = ERROR_SUCCESS;

                    /* Update2 without a key keeps the refused one, also behind the flags of a keyring; "not saved" (2) drops it.
                     * Seen with NetworkManager 1.52.1 */
                    if (clear_psk)
                    {
                        static const dbus_uint32_t not_saved = 2;
                        struct nm_change drop = restore;

                        drop.psk_flags = &not_saved;
                        restore_err = update_profile( saved, &drop, restore_msg, sizeof(restore_msg) );
                    }
                    if (!restore_err) restore_err = update_profile( saved, &restore, restore_msg, sizeof(restore_msg) );
                    if (restore_err)
                    {
                        WARN( "could not restore previous Wi-Fi key: %u\n", (unsigned int)restore_err );
                        params->reason |= WEX_NET_FAIL_RESTORE_FAILED;
                    }
                    /* the profile has no key now, and no keyring to ask: there is no saved one to try again */
                    else if (clear_psk && !(backup.has_psk_flags && backup.psk_flags)) params->reason |= WEX_NET_FAIL_RESTORE_FAILED;
                }
            }
        }
    }
    else
    {
        msg = wifi_message( dev, params->ssid, params->passphrase, params->flags );
        if (!msg) params->err = ERROR_NOT_ENOUGH_MEMORY;
        else
        {
            params->err = activate_wifi_and_wait( msg, dev, profile, sizeof(profile), params );
            p_dbus_message_unref( msg );
            if (!params->err) params->err = save_profile( profile, params->message, sizeof(params->message) );
            /* the profile was made for this attempt: one with a wrong key would be tried again and again */
            if (params->err && profile[0]) nm_call_path( profile, NM_CONN, "Delete" );
        }
    }
    explicit_bzero( &backup, sizeof(backup) );
    explicit_bzero( params->passphrase, sizeof(params->passphrase) );
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ systemd-resolved */

static NTSTATUS dns_flush( void *args )
{
    struct dns_flush_params *params = args;
    DBusMessage *msg = load_dbus() ? p_dbus_message_new_method_call( "org.freedesktop.resolve1", "/org/freedesktop/resolve1",
                                                                     "org.freedesktop.resolve1.Manager", "FlushCaches" ) : NULL;

    params->err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ polkit authentication agent */

#define PK_DEST   "org.freedesktop.PolicyKit1"
#define PK_PATH   "/org/freedesktop/PolicyKit1/Authority"
#define PK_IFACE  "org.freedesktop.PolicyKit1.Authority"
#define AGENT_PATH "/org/wineexplorer/PolicyKit1/AuthenticationAgent"
#define AGENT_IFACE "org.freedesktop.PolicyKit1.AuthenticationAgent"
#define EVENT_QUEUE 16
#define MAX_PENDING 8

static DBusConnection *agent_conn;
static pthread_t agent_thread;
static BOOL agent_running;
static BOOL agent_lost;           /* the registration is gone, with the bus or with the polkit that had it */
static char agent_polkit[256];    /* the bus name of the polkit that has it */
static pthread_mutex_t agent_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t agent_cond = PTHREAD_COND_INITIALIZER;
static WEX_AGENT_EVENT event_queue[EVENT_QUEUE];
static unsigned int ev_head, ev_count;
static struct { char cookie[WEX_COOKIE_MAX]; DBusMessage *msg; } pending[MAX_PENDING];

static void push_event( const WEX_AGENT_EVENT *ev )   /* agent_mutex held */
{
    if (ev_count == EVENT_QUEUE) return;
    event_queue[(ev_head + ev_count++) % EVENT_QUEUE] = *ev;
    pthread_cond_signal( &agent_cond );
}

static void add_identity( WEX_AGENT_EVENT *ev, const char *name )
{
    DWORD i;
    for (i = 0; i < ev->identity_count; i++) if (!strcmp( ev->identities[i], name )) return;
    if (ev->identity_count < WEX_MAX_IDENTITIES)
        snprintf( ev->identities[ev->identity_count++], WEX_USER_MAX, "%s", name );
}

/* unix-user: {uid}; unix-group: {gid} expands to the group's members */
static void parse_identity( DBusMessageIter *st, WEX_AGENT_EVENT *ev )
{
    DBusMessageIter dict, entry, var;
    const char *kind;

    p_dbus_message_iter_get_basic( st, &kind );
    p_dbus_message_iter_next( st );
    if (p_dbus_message_iter_get_arg_type( st ) != DBUS_TYPE_ARRAY) return;
    p_dbus_message_iter_recurse( st, &dict );
    while (p_dbus_message_iter_get_arg_type( &dict ) == DBUS_TYPE_DICT_ENTRY)
    {
        const char *key;
        dbus_uint32_t id;
        p_dbus_message_iter_recurse( &dict, &entry );
        p_dbus_message_iter_get_basic( &entry, &key );
        p_dbus_message_iter_next( &entry );
        p_dbus_message_iter_recurse( &entry, &var );
        if (p_dbus_message_iter_get_arg_type( &var ) == DBUS_TYPE_UINT32)
        {
            p_dbus_message_iter_get_basic( &var, &id );
            if (!strcmp( kind, "unix-user" ) && !strcmp( key, "uid" ))
            {
                struct passwd *pw = getpwuid( id );
                if (pw) add_identity( ev, pw->pw_name );
            }
            else if (!strcmp( kind, "unix-group" ) && !strcmp( key, "gid" ))
            {
                struct group *gr = getgrgid( id );
                if (gr) for (char **m = gr->gr_mem; *m; m++) add_identity( ev, *m );
            }
        }
        p_dbus_message_iter_next( &dict );
    }
}

static void handle_begin( DBusMessage *msg )
{
    DBusMessageIter it, arr, st;
    WEX_AGENT_EVENT ev;
    const char *action, *message, *icon, *cookie = "";
    int i;

    memset( &ev, 0, sizeof(ev) );
    ev.type = WEX_EVENT_BEGIN;
    if (!p_dbus_message_iter_init( msg, &it )) goto bad;
    p_dbus_message_iter_get_basic( &it, &action );  p_dbus_message_iter_next( &it );
    p_dbus_message_iter_get_basic( &it, &message ); p_dbus_message_iter_next( &it );
    p_dbus_message_iter_get_basic( &it, &icon );    p_dbus_message_iter_next( &it );
    p_dbus_message_iter_next( &it );                                   /* details a{ss}: unused */
    p_dbus_message_iter_get_basic( &it, &cookie );  p_dbus_message_iter_next( &it );
    snprintf( ev.action_id, sizeof(ev.action_id), "%s", action );
    snprintf( ev.message, sizeof(ev.message), "%s", message );
    snprintf( ev.cookie, sizeof(ev.cookie), "%s", cookie );
    if (p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &it, &arr );
        while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_STRUCT)
        {
            p_dbus_message_iter_recurse( &arr, &st );
            parse_identity( &st, &ev );
            p_dbus_message_iter_next( &arr );
        }
    }
    if (!ev.identity_count) goto bad;

    pthread_mutex_lock( &agent_mutex );
    for (i = 0; i < MAX_PENDING; i++) if (!pending[i].msg) break;
    if (i == MAX_PENDING) { pthread_mutex_unlock( &agent_mutex ); goto bad; }
    snprintf( pending[i].cookie, sizeof(pending[i].cookie), "%s", ev.cookie );
    pending[i].msg = p_dbus_message_ref( msg );
    push_event( &ev );
    pthread_mutex_unlock( &agent_mutex );
    return;

bad:
    {
        DBusMessage *r = p_dbus_message_new_error( msg, "org.freedesktop.PolicyKit1.Error.Failed", "cannot authenticate" );
        p_dbus_connection_send( agent_conn, r, NULL );
        p_dbus_message_unref( r );
    }
}

/* No dbus_connection_flush here: while agent_loop runs it takes the connection back each time before a flush gets it, so
 * the flush can wait for ever, and the password window with it. The loop itself sends the answer within 200 ms. */
static void finish_pending( int i, const char *error_name )   /* agent_mutex held */
{
    DBusMessage *r;
    if (error_name) r = p_dbus_message_new_error( pending[i].msg, error_name, "cancelled" );
    else r = p_dbus_message_new_method_return( pending[i].msg );
    p_dbus_connection_send( agent_conn, r, NULL );
    p_dbus_message_unref( r );
    p_dbus_message_unref( pending[i].msg );
    pending[i].msg = NULL;
}

static int find_pending( const char *cookie )   /* agent_mutex held; -1: answered or withdrawn */
{
    int i;
    for (i = 0; i < MAX_PENDING; i++) if (pending[i].msg && !strcmp( pending[i].cookie, cookie )) return i;
    return -1;
}

static void handle_cancel( DBusMessage *msg )
{
    DBusMessageIter it;
    const char *cookie;
    WEX_AGENT_EVENT ev;
    DBusMessage *r;
    int i;

    if (p_dbus_message_iter_init( msg, &it ))
    {
        memset( &ev, 0, sizeof(ev) );
        ev.type = WEX_EVENT_CANCEL;
        p_dbus_message_iter_get_basic( &it, &cookie );
        snprintf( ev.cookie, sizeof(ev.cookie), "%s", cookie );
        pthread_mutex_lock( &agent_mutex );
        push_event( &ev );
        /* its place is free again: the window closes without an answer */
        if ((i = find_pending( ev.cookie )) >= 0) finish_pending( i, "org.freedesktop.PolicyKit1.Error.Cancelled" );
        pthread_mutex_unlock( &agent_mutex );
    }
    r = p_dbus_message_new_method_return( msg );
    p_dbus_connection_send( agent_conn, r, NULL );
    p_dbus_message_unref( r );
}

/* A polkit that was restarted knows nothing of its agents. (One that only went away is started by the next request.) */
static BOOL is_new_polkit( DBusMessage *msg )
{
    DBusMessageIter it;
    const char *name[3];   /* the name, its old and its new owner */
    int i;

    if (!p_dbus_message_iter_init( msg, &it )) return FALSE;
    for (i = 0; i < 3; i++, p_dbus_message_iter_next( &it ))
    {
        if (p_dbus_message_iter_get_arg_type( &it ) != DBUS_TYPE_STRING) return FALSE;
        p_dbus_message_iter_get_basic( &it, &name[i] );
    }
    return !strcmp( name[0], PK_DEST ) && name[2][0] && strcmp( name[2], agent_polkit );
}

/* The windows that are open close, and agent_next_event says WEX_EVENT_STOP: the caller stops the agent and registers anew */
static void agent_is_lost(void)
{
    WEX_AGENT_EVENT ev;
    int i;

    pthread_mutex_lock( &agent_mutex );
    for (i = 0; i < MAX_PENDING; i++)
    {
        if (!pending[i].msg) continue;
        memset( &ev, 0, sizeof(ev) );
        ev.type = WEX_EVENT_CANCEL;
        memcpy( ev.cookie, pending[i].cookie, sizeof(ev.cookie) );
        push_event( &ev );
    }
    agent_lost = TRUE;
    pthread_cond_broadcast( &agent_cond );
    pthread_mutex_unlock( &agent_mutex );
}

static void *agent_loop( void *arg )
{
    BOOL lost = FALSE;

    while (agent_running && !lost)
    {
        DBusMessage *msg;
        lost = !p_dbus_connection_read_write( agent_conn, 200 );   /* the bus is gone */
        while ((msg = p_dbus_connection_pop_message( agent_conn )))
        {
            if (p_dbus_message_get_type( msg ) == DBUS_MESSAGE_TYPE_METHOD_CALL)
            {
                const char *iface = p_dbus_message_get_interface( msg ), *member = p_dbus_message_get_member( msg );
                if (iface && member && !strcmp( iface, AGENT_IFACE ))
                {
                    if (!strcmp( member, "BeginAuthentication" )) handle_begin( msg );
                    else if (!strcmp( member, "CancelAuthentication" )) handle_cancel( msg );
                }
            }
            else if (is_name_owner_changed( msg ) && is_new_polkit( msg )) lost = TRUE;
            p_dbus_message_unref( msg );
        }
    }
    if (lost) agent_is_lost();
    return NULL;
}

/* "/org/freedesktop/login1/session/_31" -> "1": components escape non-alphanumerics as _xx. FALSE for a name that is not
 * plain ASCII: libdbus ends the program when it is given a string that is not UTF-8. */
static BOOL session_id_from_path( const char *path, char *out, size_t size )
{
    const char *p = strrchr( path, '/' );
    size_t n = 0;

    if (!p || !*++p) return FALSE;
    while (*p && n + 1 < size)
    {
        if (*p == '_' && p[1] && p[2]) { char hex[3] = { p[1], p[2], 0 }; out[n++] = (char)strtol( hex, NULL, 16 ); p += 3; }
        else out[n++] = *p++;
        if (out[n - 1] <= ' ' || out[n - 1] > '~') return FALSE;
    }
    out[n] = 0;
    return n > 0;
}

/* ERROR_NO_SUCH_LOGON_SESSION: logind says that there is none; any other error may be gone the next time */
static DWORD get_session_id( DBusConnection *conn, char *out, size_t size )
{
    const char *env = getenv( "XDG_SESSION_ID" );
    DBusMessage *msg, *reply;
    DBusError err;
    dbus_uint32_t pid = getpid();
    const char *path;
    DWORD ret = ERROR_NO_SUCH_LOGON_SESSION;

    if (env && *env)
    {
        if (!valid_utf8( env )) return ERROR_NO_SUCH_LOGON_SESSION;
        snprintf( out, size, "%s", env );
        return ERROR_SUCCESS;
    }

    msg = p_dbus_message_new_method_call( "org.freedesktop.login1", "/org/freedesktop/login1",
                                          "org.freedesktop.login1.Manager", "GetSessionByPID" );
    p_dbus_message_append_args( msg, DBUS_TYPE_UINT32, &pid, DBUS_TYPE_INVALID );
    p_dbus_error_init( &err );
    reply = p_dbus_connection_send_with_reply_and_block( conn, msg, 5000, &err );
    p_dbus_message_unref( msg );
    if (!reply)
    {
        if (!p_dbus_error_has_name( &err, "org.freedesktop.login1.NoSessionForPID" )) ret = map_error( &err );
        p_dbus_error_free( &err );
        return ret;
    }
    {
        DBusMessageIter it;
        if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_OBJECT_PATH)
        {
            p_dbus_message_iter_get_basic( &it, &path );
            if (session_id_from_path( path, out, size )) ret = ERROR_SUCCESS;
        }
    }
    p_dbus_message_unref( reply );
    return ret;
}

static BOOL find_session_id( DBusConnection *conn, char *out, size_t size )
{
    return !get_session_id( conn, out, size );
}

/* One try to register, on a connection of its own: polkit drops a registration with its connection, so one that it only
 * gets to after our time is up is not in the way of the next. ERROR_MOD_NOT_FOUND and ERROR_NO_SUCH_LOGON_SESSION: there is
 * no use in another try. Blocks for up to 15 seconds; WexAgentStart calls it on the agent's thread. */
static NTSTATUS agent_start( void *args )
{
    struct agent_start_params *params = args;
    DBusError err;
    DBusMessage *msg, *reply;
    DBusMessageIter it, st, arr, dict, var;
    char session[64];
    const char *kind = "unix-session", *key = "session-id", *locale = "en_US.UTF-8", *objpath = AGENT_PATH, *sid = session;
    const char *sender;

    params->err = ERROR_SUCCESS;
    if (agent_running) return STATUS_SUCCESS;
    if (!load_dbus()) { params->err = ERROR_MOD_NOT_FOUND; return STATUS_SUCCESS; }

    p_dbus_error_init( &err );
    if (!(agent_conn = p_dbus_bus_get_private( DBUS_BUS_SYSTEM, &err )))
    {
        params->err = map_error( &err );
        p_dbus_error_free( &err );
        return STATUS_SUCCESS;
    }
    p_dbus_connection_set_exit_on_disconnect( agent_conn, FALSE );

    if ((params->err = get_session_id( agent_conn, session, sizeof(session) )))
    {
        WARN( "no login session found (%u), cannot register as polkit agent\n", (unsigned int)params->err );
        goto fail;
    }

    /* before the registration, so that no restart of polkit is missed */
    p_dbus_bus_add_match( agent_conn, "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                          "member='NameOwnerChanged',arg0='" PK_DEST "'", &err );
    if (p_dbus_error_is_set( &err ))
    {
        params->err = map_error( &err );
        p_dbus_error_free( &err );
        goto fail;
    }

    msg = p_dbus_message_new_method_call( PK_DEST, PK_PATH, PK_IFACE, "RegisterAuthenticationAgent" );
    p_dbus_message_iter_init_append( msg, &it );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_STRUCT, NULL, &st );
    p_dbus_message_iter_append_basic( &st, DBUS_TYPE_STRING, &kind );
    p_dbus_message_iter_open_container( &st, DBUS_TYPE_ARRAY, "{sv}", &arr );
    p_dbus_message_iter_open_container( &arr, DBUS_TYPE_DICT_ENTRY, NULL, &dict );
    p_dbus_message_iter_append_basic( &dict, DBUS_TYPE_STRING, &key );
    p_dbus_message_iter_open_container( &dict, DBUS_TYPE_VARIANT, "s", &var );
    p_dbus_message_iter_append_basic( &var, DBUS_TYPE_STRING, &sid );
    p_dbus_message_iter_close_container( &dict, &var );
    p_dbus_message_iter_close_container( &arr, &dict );
    p_dbus_message_iter_close_container( &st, &arr );
    p_dbus_message_iter_close_container( &it, &st );
    p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &locale, DBUS_TYPE_STRING, &objpath, DBUS_TYPE_INVALID );

    p_dbus_error_init( &err );
    reply = p_dbus_connection_send_with_reply_and_block( agent_conn, msg, 10000, &err );
    p_dbus_message_unref( msg );
    if (!reply)
    {
        WARN( "RegisterAuthenticationAgent failed: %s\n", err.message );
        params->err = map_error( &err );
        p_dbus_error_free( &err );
        goto fail;
    }
    snprintf( agent_polkit, sizeof(agent_polkit), "%s", (sender = p_dbus_message_get_sender( reply )) ? sender : "" );
    p_dbus_message_unref( reply );

    pthread_mutex_lock( &agent_mutex );
    ev_count = 0;
    agent_lost = FALSE;
    agent_running = TRUE;   /* before the thread, which ends when it is not set */
    if (pthread_create( &agent_thread, NULL, agent_loop, NULL ))
    {
        agent_running = FALSE;
        params->err = ERROR_NO_SYSTEM_RESOURCES;
    }
    pthread_mutex_unlock( &agent_mutex );
    if (params->err) goto fail;
    TRACE( "polkit agent registered for session %s\n", session );
    return STATUS_SUCCESS;

fail:
    p_dbus_connection_close( agent_conn );
    p_dbus_connection_unref( agent_conn );
    agent_conn = NULL;
    return STATUS_SUCCESS;
}

static NTSTATUS agent_next_event( void *args )
{
    struct agent_next_event_params *params = args;

    pthread_mutex_lock( &agent_mutex );
    while (!ev_count && agent_running && !agent_lost) pthread_cond_wait( &agent_cond, &agent_mutex );
    if (ev_count)
    {
        params->event = event_queue[ev_head];
        ev_head = (ev_head + 1) % EVENT_QUEUE;
        ev_count--;
    }
    else
    {
        memset( &params->event, 0, sizeof(params->event) );
        params->event.type = WEX_EVENT_STOP;
    }
    pthread_mutex_unlock( &agent_mutex );
    params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

static NTSTATUS agent_respond( void *args )
{
    struct agent_respond_params *params = args;
    int i;

    params->cookie[WEX_COOKIE_MAX - 1] = 0;
    params->user[WEX_USER_MAX - 1] = 0;
    params->password[WEX_PASSWORD_UTF8_MAX - 1] = 0;

    pthread_mutex_lock( &agent_mutex );
    if ((i = find_pending( params->cookie )) < 0) params->err = ERROR_NOT_FOUND;
    else if (params->cancel)
    {
        finish_pending( i, "org.freedesktop.PolicyKit1.Error.Cancelled" );
        params->err = ERROR_CANCELLED;
    }
    else
    {
        BOOL authorized;

        pthread_mutex_unlock( &agent_mutex );
        authorized = polkit_authorize( params->user, params->cookie, params->password );
        pthread_mutex_lock( &agent_mutex );
        /* it may have been withdrawn meanwhile, and its place taken by another */
        if ((i = find_pending( params->cookie )) < 0) params->err = ERROR_NOT_FOUND;
        else if (authorized)
        {
            finish_pending( i, NULL );
            params->err = ERROR_SUCCESS;
        }
        else params->err = ERROR_ACCESS_DENIED;        /* leave it pending so the dialog can retry */
    }
    pthread_mutex_unlock( &agent_mutex );

    memset( params->password, 0, sizeof(params->password) );
    return STATUS_SUCCESS;
}

static NTSTATUS agent_stop( void *args )
{
    struct agent_stop_params *params = args;
    BOOL running;
    int i;

    params->err = ERROR_SUCCESS;
    pthread_mutex_lock( &agent_mutex );
    running = agent_running;   /* (one of two callers ends it: WexAgentStop, and the agent's own thread) */
    agent_running = FALSE;
    pthread_cond_broadcast( &agent_cond );
    pthread_mutex_unlock( &agent_mutex );
    if (!running) return STATUS_SUCCESS;
    pthread_join( agent_thread, NULL );
    pthread_mutex_lock( &agent_mutex );   /* (a password window can still answer) */
    for (i = 0; i < MAX_PENDING; i++) if (pending[i].msg) finish_pending( i, "org.freedesktop.PolicyKit1.Error.Cancelled" );
    pthread_mutex_unlock( &agent_mutex );
    p_dbus_connection_flush( agent_conn );   /* (the loop has ended) */
    p_dbus_connection_close( agent_conn );
    p_dbus_connection_unref( agent_conn );
    agent_conn = NULL;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ login1: the console session (B216) */

/* the logind session of a process, as its object path; FALSE when it has none (a system service) */
static BOOL session_path_of_pid( DBusConnection *bus, dbus_uint32_t pid, char *out, size_t size )
{
    DBusMessage *msg, *reply;
    DBusMessageIter it;
    DBusError err;
    const char *path;
    BOOL ok = FALSE;

    if (!(msg = p_dbus_message_new_method_call( LOGIN_DEST, LOGIN_PATH, LOGIN_IFACE, "GetSessionByPID" ))) return FALSE;
    p_dbus_message_append_args( msg, DBUS_TYPE_UINT32, &pid, DBUS_TYPE_INVALID );
    p_dbus_error_init( &err );
    reply = p_dbus_connection_send_with_reply_and_block( bus, msg, 5000, &err );
    p_dbus_message_unref( msg );
    if (!reply) { p_dbus_error_free( &err ); return FALSE; }
    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_OBJECT_PATH)
    {
        p_dbus_message_iter_get_basic( &it, &path );
        if (strlen( path ) < size) { strcpy( out, path ); ok = TRUE; }
    }
    p_dbus_message_unref( reply );
    return ok;
}

/* seat0's active session (Seat.ActiveSession, a (so) struct) as its object path */
static BOOL seat0_active_path( DBusConnection *bus, char *out, size_t size )
{
    static const char *iface = "org.freedesktop.login1.Seat", *prop = "ActiveSession";
    DBusMessage *msg, *reply;
    DBusMessageIter it, var, st;
    DBusError err;
    const char *path;
    BOOL ok = FALSE;

    if (!(msg = p_dbus_message_new_method_call( LOGIN_DEST, "/org/freedesktop/login1/seat/seat0",
                                                "org.freedesktop.DBus.Properties", "Get" ))) return FALSE;
    p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID );
    p_dbus_error_init( &err );
    reply = p_dbus_connection_send_with_reply_and_block( bus, msg, 5000, &err );
    p_dbus_message_unref( msg );
    if (!reply) { p_dbus_error_free( &err ); return FALSE; }
    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_VARIANT)
    {
        p_dbus_message_iter_recurse( &it, &var );
        if (p_dbus_message_iter_get_arg_type( &var ) == DBUS_TYPE_STRUCT)
        {
            p_dbus_message_iter_recurse( &var, &st );
            if (p_dbus_message_iter_next( &st ) && p_dbus_message_iter_get_arg_type( &st ) == DBUS_TYPE_OBJECT_PATH)
            {
                p_dbus_message_iter_get_basic( &st, &path );
                /* "/" is logind's answer for a seat without an active session */
                if (strcmp( path, "/" ) && strlen( path ) < size) { strcpy( out, path ); ok = TRUE; }
            }
        }
    }
    p_dbus_message_unref( reply );
    return ok;
}

/* the uid of a logind session (Session.User, a (uo) struct) */
static BOOL session_uid( DBusConnection *bus, const char *session, dbus_uint32_t *uid )
{
    static const char *iface = "org.freedesktop.login1.Session", *prop = "User";
    DBusMessage *msg, *reply;
    DBusMessageIter it, var, st;
    DBusError err;
    BOOL ok = FALSE;

    if (!(msg = p_dbus_message_new_method_call( LOGIN_DEST, session, "org.freedesktop.DBus.Properties", "Get" )))
        return FALSE;
    p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID );
    p_dbus_error_init( &err );
    reply = p_dbus_connection_send_with_reply_and_block( bus, msg, 5000, &err );
    p_dbus_message_unref( msg );
    if (!reply) { p_dbus_error_free( &err ); return FALSE; }
    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_VARIANT)
    {
        p_dbus_message_iter_recurse( &it, &var );
        if (p_dbus_message_iter_get_arg_type( &var ) == DBUS_TYPE_STRUCT)
        {
            p_dbus_message_iter_recurse( &var, &st );
            if (p_dbus_message_iter_get_arg_type( &st ) == DBUS_TYPE_UINT32)
            {
                p_dbus_message_iter_get_basic( &st, uid );
                ok = TRUE;
            }
        }
    }
    p_dbus_message_unref( reply );
    return ok;
}

/* which of the linked sessions is seat0's active logind session. The user's server is normally started inside the
 * user's login session (its scope), so GetSessionByPID of the server names the session. A server started outside it
 * (from a systemd user unit, say) has no login session: then the active session's account decides, but only when
 * exactly one linked session belongs to that account (the Session 0 reviewer, N1) */
static NTSTATUS console_session( void *args )
{
    struct console_session_params *params = args;
    DBusConnection *bus = get_system_bus();
    char active[256], path[256];
    dbus_uint32_t uid;
    DWORD i, count = min( params->count, ARRAY_SIZE(params->pids) ), match = ~0u, matches = 0;

    params->index = ~0u;
    params->err = 0;
    if (!bus) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    if (seat0_active_path( bus, active, sizeof(active) ))
    {
        for (i = 0; i < count; i++)
        {
            if (session_path_of_pid( bus, params->pids[i], path, sizeof(path) ) && !strcmp( path, active ))
            {
                params->index = i;
                break;
            }
        }
        if (params->index == ~0u && session_uid( bus, active, &uid ))
        {
            for (i = 0; i < count; i++) if (params->uids[i] == uid) { match = i; matches++; }
            if (matches == 1) params->index = match;
        }
    }
    p_dbus_connection_unref( bus );
    return STATUS_SUCCESS;
}

#else /* SONAME_LIBDBUS_1 */

#define STUB( name, params_type ) static NTSTATUS name( void *args ) { ((params_type *)args)->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
STUB( unix_init_impl, struct init_params )
STUB( timedate_get, struct timedate_get_params )
STUB( timedate_set_time, struct timedate_set_time_params )
STUB( timedate_set_tz, struct timedate_set_tz_params )
STUB( timedate_set_ntp, struct timedate_set_ntp_params )
STUB( timedate_list_tz, struct timedate_list_tz_params )
STUB( agent_start, struct agent_start_params )
STUB( agent_next_event, struct agent_next_event_params )
STUB( agent_respond, struct agent_respond_params )
STUB( agent_stop, struct agent_stop_params )
STUB( power_can, struct power_can_params )
STUB( power_do, struct power_do_params )
STUB( battery_get, struct battery_get_params )
STUB( hostname_get, struct hostname_get_params )
STUB( hostname_set, struct hostname_set_params )
STUB( boot_get, struct boot_get_params )
STUB( boot_set, struct boot_set_params )
STUB( boot_set_options, struct boot_set_options_params )
STUB( timesync_get, struct timesync_get_params )
STUB( timesync_set, struct timesync_set_params )
STUB( timesync_now, struct timesync_now_params )
STUB( files_run, struct files_run_params )
STUB( appsvc_start, struct appsvc_start_params )
STUB( user_get, struct user_get_params )
STUB( net_get_status, struct net_get_status_params )
STUB( net_scan_wifi, struct net_scan_wifi_params )
STUB( net_disconnect, struct net_disconnect_params )
STUB( net_enable, struct net_enable_params )
STUB( net_list, struct net_list_params )
STUB( net_get_details, struct net_get_details_params )
STUB( net_get_ip, struct net_get_ip_params )
STUB( net_set_ip, struct net_set_ip_params )
STUB( net_action, struct net_action_params )
STUB( net_rename, struct net_rename_params )
STUB( net_join_wifi, struct net_join_wifi_params )
STUB( net_wifi_state, struct net_wifi_state_params )
STUB( dns_flush, struct dns_flush_params )
STUB( users_list, struct users_list_params )
STUB( locale_set, struct locale_set_params )
STUB( root_pass_set, struct root_pass_set_params )
STUB( user_create, struct user_create_params )
STUB( user_set_session, struct user_set_session_params )
STUB( console_session, struct console_session_params )
STUB( power_info_get, struct power_info_get_params )
STUB( power_profile_set, struct power_profile_set_params )
STUB( sleep_delay, struct sleep_delay_params )
STUB( idle_inhibit, struct power_hold_params )
STUB( account_get, struct account_get_params )
STUB( account_set_picture, struct account_set_picture_params )
STUB( update_status, struct update_status_params )
STUB( update_set_settings, struct update_settings_params )
STUB( update_check, struct update_action_params )
STUB( update_download, struct update_action_params )
STUB( update_install, struct update_action_params )
STUB( update_cancel, struct update_action_params )

#endif

static BOOL is_safe_xkb_token( const char *s, BOOL allow_empty )
{
    size_t i;
    if (!s || !s[0]) return allow_empty;
    if (s[0] == '-') return FALSE;
    for (i = 0; s[i]; ++i)
    {
        char c = s[i];
        BOOL ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' ||
                  c == ',' || c == ':';
        if (!ok) return FALSE;
    }
    return TRUE;
}

/* Apply XKB layout immediately to the current X11 display via setxkbmap (no shell). */
static NTSTATUS keyboard_set_now( void *args )
{
    struct keyboard_set_now_params *params = args;
    const char *model;
    const char *path = access( "/usr/bin/setxkbmap", X_OK ) ? "/bin/setxkbmap" : "/usr/bin/setxkbmap", *argv[12];
    int argc = 0, status;
    struct child child;

    params->model[sizeof(params->model) - 1] = 0;
    params->layout[sizeof(params->layout) - 1] = 0;
    params->variant[sizeof(params->variant) - 1] = 0;
    params->options[sizeof(params->options) - 1] = 0;

    model = params->model[0] ? params->model : "pc105";
    if (!is_safe_xkb_token( model, FALSE ) ||
        !is_safe_xkb_token( params->layout, FALSE ) ||
        !is_safe_xkb_token( params->variant, TRUE ) ||
        !is_safe_xkb_token( params->options, TRUE ))
    {
        params->err = ERROR_INVALID_PARAMETER;
        return STATUS_SUCCESS;
    }

    argv[argc++] = "setxkbmap";
    argv[argc++] = "-model";
    argv[argc++] = model;
    argv[argc++] = "-layout";
    argv[argc++] = params->layout;
    argv[argc++] = "-variant";
    argv[argc++] = params->variant;
    /* Clear existing options first so toggling back from a non-Latin pair removes grp:alt_shift_toggle. */
    argv[argc++] = "-option";
    argv[argc++] = "";
    if (params->options[0])
    {
        argv[argc++] = "-option";
        argv[argc++] = params->options;
    }
    argv[argc] = NULL;

    if (access( path, X_OK )) params->err = ERROR_FILE_NOT_FOUND;
    else if (child_start( &child, path, argv, NULL, 0 ) && child_finish( &child, 30000, &status ) &&
             WIFEXITED( status ) && !WEXITSTATUS( status )) params->err = ERROR_SUCCESS;
    else params->err = ERROR_GEN_FAILURE;
    return STATUS_SUCCESS;
}

static NTSTATUS host_watch_start( void *args )
{
    struct init_params *params = args;
    struct sockaddr_nl address = {0};

    params->err = ERROR_ALREADY_EXISTS;
    if (change_stop >= 0) return STATUS_SUCCESS;
    if ((change_stop = eventfd( 0, EFD_NONBLOCK | EFD_CLOEXEC )) < 0)
    { params->err = ERROR_NOT_ENOUGH_MEMORY; return STATUS_SUCCESS; }
    /* Kernel link/address changes also cover the no-NetworkManager fallback. */
    change_route = socket( AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE );
    address.nl_family = AF_NETLINK;
    address.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR;
    if (change_route >= 0 && bind( change_route, (struct sockaddr *)&address, sizeof(address) ))
    { close( change_route ); change_route = -1; }
#ifdef SONAME_LIBDBUS_1
    change_connect();
#endif
    params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

static NTSTATUS host_watch_next( void *args )
{
    struct host_watch_params *params = args;
    struct pollfd fds[3];
#ifdef SONAME_LIBDBUS_1
    DBusMessage *msg;
#endif
    uint64_t stop;
    char data[8192];
    int ret, timeout = -1;
    ssize_t length;
    unsigned int count;

    params->changes = 0;
    params->err = ERROR_SUCCESS;
    for (;;)
    {
        /* The event is level-triggered, including stop before the first wait. */
        if (change_stop < 0 || read( change_stop, &stop, sizeof(stop) ) == (ssize_t)sizeof(stop))
        { params->err = ERROR_CANCELLED; return STATUS_SUCCESS; }
#ifdef SONAME_LIBDBUS_1
        if (change_bus)
        {
            p_dbus_connection_read_write( change_bus, 0 );
            for (count = 0; count < 64 &&
                 p_dbus_connection_get_dispatch_status( change_bus ) == DBUS_DISPATCH_DATA_REMAINS &&
                 (msg = p_dbus_connection_pop_message( change_bus )); count++)
            {
                params->changes |= change_message( msg );
                p_dbus_message_unref( msg );
            }
            if (!p_dbus_connection_get_is_connected( change_bus ))
            {
                p_dbus_connection_close( change_bus );
                p_dbus_connection_unref( change_bus );
                change_bus = NULL;
                params->changes |= WEX_HOST_CHANGE_NETWORK | WEX_HOST_CHANGE_POWER | WEX_HOST_CHANGE_UPDATE;
            }
        }
#endif
        if (change_route >= 0)
        {
            length = 0;
            for (count = 0; count < 64 && (length = recv( change_route, data, sizeof(data), 0 )) > 0; count++)
                params->changes |= WEX_HOST_CHANGE_NETWORK;
            /* A full kernel queue means the snapshot must be read again. */
            if (length < 0 && errno == ENOBUFS) params->changes |= WEX_HOST_CHANGE_NETWORK;
        }
        if (params->changes) return STATUS_SUCCESS;
#ifdef SONAME_LIBDBUS_1
        if (change_bus && p_dbus_connection_get_dispatch_status( change_bus ) == DBUS_DISPATCH_DATA_REMAINS) continue;
        timeout = change_bus ? -1 : 30000;
#endif
        fds[0].fd = change_stop;
        fds[1].fd = -1;
#ifdef SONAME_LIBDBUS_1
        if (change_bus) p_dbus_connection_get_unix_fd( change_bus, &fds[1].fd );
#endif
        fds[2].fd = change_route;
        fds[0].events = fds[1].events = fds[2].events = POLLIN;
        fds[0].revents = fds[1].revents = fds[2].revents = 0;
        ret = poll( fds, 3, timeout );
        if (ret < 0 && errno == EINTR) continue;
        if (ret < 0) { params->err = ERROR_GEN_FAILURE; return STATUS_SUCCESS; }
#ifdef SONAME_LIBDBUS_1
        /* Bus recovery is the only timed wake, and never polls service state. */
        if (!ret && !change_bus && change_connect())
        {
            params->changes = WEX_HOST_CHANGE_NETWORK | WEX_HOST_CHANGE_POWER | WEX_HOST_CHANGE_UPDATE;
            return STATUS_SUCCESS;
        }
#endif
    }
}

static NTSTATUS host_watch_stop( void *args )
{
    uint64_t one = 1;
    ssize_t ret;
    if (change_stop >= 0)
        do ret = write( change_stop, &one, sizeof(one) ); while (ret < 0 && errno == EINTR);
    ((struct init_params *)args)->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

static NTSTATUS host_watch_close( void *args )
{
#ifdef SONAME_LIBDBUS_1
    if (change_bus)
    {
        p_dbus_connection_close( change_bus );
        p_dbus_connection_unref( change_bus );
        change_bus = NULL;
    }
#endif
    if (change_route >= 0) close( change_route );
    if (change_stop >= 0) close( change_stop );
    change_stop = change_route = -1;
    ((struct init_params *)args)->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

static BOOL oobe_write_all( int fd, const void *buf, size_t count )
{
    const char *p = buf;
    size_t remaining = count;
    while (remaining > 0)
    {
        ssize_t n = send( fd, p, remaining, MSG_NOSIGNAL );
        if (n < 0)
        {
            if (errno == EINTR) continue;
            return FALSE;
        }
        if (!n) return FALSE;
        p += n;
        remaining -= n;
    }
    return TRUE;
}

static ssize_t oobe_read_retry( int fd, void *buf, size_t count )
{
    for (;;)
    {
        ssize_t n = read( fd, buf, count );
        if (n < 0 && errno == EINTR) continue;
        return n;
    }
}

static int oobe_connect( void )
{
    const char *sock_path = getenv( "WEX_OOBE_SOCKET" );
    struct sockaddr_un addr;
    struct timeval tv;
    size_t len;
    int fd;

    if (!sock_path || !*sock_path)
        sock_path = "/run/wex-oobe/coordinator.sock";

    fd = socket( AF_UNIX, SOCK_STREAM, 0 );
    if (fd < 0) return -1;

    tv.tv_sec = 15;
    tv.tv_usec = 0;
    setsockopt( fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv) );
    setsockopt( fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv) );

    memset( &addr, 0, sizeof(addr) );
    addr.sun_family = AF_UNIX;
    len = strlen( sock_path );
    if (len >= sizeof(addr.sun_path)) len = sizeof(addr.sun_path) - 1;
    memcpy( addr.sun_path, sock_path, len );
    addr.sun_path[len] = '\0';

    if (connect( fd, (struct sockaddr *)&addr, sizeof(addr) ) < 0)
    {
        close( fd );
        return -1;
    }
    return fd;
}

static NTSTATUS oobe_get_components( void *args )
{
    struct oobe_components_params *params = args;
    char buffer[4096];
    ssize_t n, total = 0;
    int fd = oobe_connect();

    if (fd < 0)
    {
        params->err = ERROR_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }

    if (!oobe_write_all( fd, "GET_COMPONENTS\n", 15 ))
    {
        close( fd );
        params->err = ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }
    shutdown( fd, SHUT_WR );

    while (total < sizeof(buffer) - 1 && (n = oobe_read_retry( fd, buffer + total, sizeof(buffer) - 1 - total )) > 0)
        total += n;
    buffer[total] = '\0';
    close( fd );

    if (strncmp( buffer, "OK\n", 3 ) == 0)
    {
        const char *data = buffer + 3;
        DWORD len = strlen( data ) + 1;
        params->needed = len;
        if (!params->buffer || params->size < len)
        {
            params->err = ERROR_MORE_DATA;
        }
        else
        {
            memcpy( (void *)(ULONG_PTR)params->buffer, data, len );
            params->err = ERROR_SUCCESS;
        }
    }
    else
    {
        params->err = ERROR_GEN_FAILURE;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS oobe_get_terms( void *args )
{
    struct oobe_terms_params *params = args;
    char cmd[128];
    char *text_buf = NULL;
    char *terms;
    char *nl;
    DWORD len;
    size_t text_capacity = 65536;
    size_t total = 0;
    unsigned long expected_bytes = 0;
    ssize_t n;
    int fd = oobe_connect();

    if (fd < 0)
    {
        params->err = ERROR_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }

    snprintf( cmd, sizeof(cmd), "GET_TERMS %s\n", params->verb );
    if (!oobe_write_all( fd, cmd, strlen(cmd) ))
    {
        close( fd );
        params->err = ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }
    shutdown( fd, SHUT_WR );

    text_buf = malloc( text_capacity );
    if (!text_buf)
    {
        close( fd );
        params->err = ERROR_NOT_ENOUGH_MEMORY;
        return STATUS_SUCCESS;
    }

    while ((n = oobe_read_retry( fd, text_buf + total, text_capacity - 1 - total )) > 0)
    {
        total += n;
        if (total >= text_capacity - 1)
        {
            size_t new_cap = text_capacity * 2;
            char *new_buf;
            if (new_cap > 2 * 1024 * 1024) break; /* Bounded max document size: 2MB */
            new_buf = realloc( text_buf, new_cap );
            if (!new_buf) break;
            text_buf = new_buf;
            text_capacity = new_cap;
        }
    }
    text_buf[total] = '\0';
    close( fd );

    if (n < 0)
    {
        params->err = ERROR_TIMEOUT;
    }
    else if (strncmp( text_buf, "OK ", 3 ) == 0)
    {
        nl = strchr( text_buf, '\n' );
        if (nl)
        {
            char digest[65];
            int consumed = 0;
            *nl = '\0';
            if (sscanf( text_buf + 3, "%64s %lu%n", digest, &expected_bytes, &consumed ) == 2 &&
                consumed > 0 && !text_buf[3 + consumed] && strlen(digest) == 64 &&
                strspn(digest, "0123456789abcdef") == 64 && expected_bytes > 0 &&
                expected_bytes < 2 * 1024 * 1024)
            {
                terms = nl + 1;
                len = total - (terms - text_buf);
                /* Require the exact complete body, not a prefix or C string
                 * truncated at an embedded NUL. */
                if (len != expected_bytes || memchr( terms, 0, len ))
                {
                    params->err = ERROR_INVALID_DATA;
                }
                else
                {
                    memcpy( params->sha256, digest, sizeof(digest) );
                    params->needed = len + 1;
                    if (!params->buffer || params->size < len + 1)
                    {
                        params->err = ERROR_MORE_DATA;
                    }
                    else
                    {
                        memcpy( (void *)(ULONG_PTR)params->buffer, terms, len + 1 );
                        params->err = ERROR_SUCCESS;
                    }
                }
            }
            else
            {
                params->err = ERROR_GEN_FAILURE;
            }
        }
        else
        {
            params->err = ERROR_GEN_FAILURE;
        }
    }
    else
    {
        params->err = ERROR_GEN_FAILURE;
    }
    free( text_buf );
    return STATUS_SUCCESS;
}

static NTSTATUS oobe_install( void *args )
{
    struct oobe_install_params *params = args;
    char cmd[256];
    char reply[512];
    char op_id[128];
    ssize_t n, total = 0;
    int fd = oobe_connect();
    int retries = 0, consumed = 0;

    if (fd < 0)
    {
        params->err = ERROR_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }

    snprintf( cmd, sizeof(cmd), "START_INSTALL %s %s\n", params->verb, params->sha256 );
    if (!oobe_write_all( fd, cmd, strlen(cmd) ))
    {
        close( fd );
        params->err = ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }
    shutdown( fd, SHUT_WR );

    while (total < sizeof(reply) - 1 && (n = oobe_read_retry( fd, reply + total, sizeof(reply) - 1 - total )) > 0)
        total += n;
    reply[total] = '\0';
    close( fd );

    if (n < 0 || !total || reply[total - 1] != '\n')
    {
        params->err = ERROR_TIMEOUT;
        snprintf( params->err_buf, sizeof(params->err_buf), "Acknowledgement lost; installation outcome unknown; reconnect before retrying" );
        return STATUS_SUCCESS;
    }

    if (!strcmp( reply, "OK ALREADY_INSTALLED\n" ))
    {
        params->err = ERROR_SUCCESS;
        return STATUS_SUCCESS;
    }

    op_id[0] = '\0';
    if (strncmp( reply, "OK ", 3 ) == 0)
    {
        if (sscanf( reply, "OK %127s STARTED%n", op_id, &consumed ) < 1 ||
            !consumed || strcmp( reply + consumed, "\n" ))
        {
            params->err = 1603;
            snprintf( params->err_buf, sizeof(params->err_buf), "Malformed coordinator acknowledgement" );
            return STATUS_SUCCESS;
        }
    }
    else
    {
        params->err = 1603; /* ERROR_INSTALL_FAILURE */
        if (strncmp( reply, "ERR ", 4 ) == 0)
            snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", reply + 4 );
        else
            snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", reply );
        return STATUS_SUCCESS;
    }

    /* Operation submitted with ID op_id. Poll status until complete or terminal failure. */
    for (;;)
    {
        usleep( 500000 ); /* 500ms delay between polls */
        fd = oobe_connect();
        if (fd < 0)
        {
            /* Transient disconnect: retry up to 60 times before considering transport dead */
            if (++retries > 60)
            {
                params->err = ERROR_TIMEOUT;
                snprintf( params->err_buf, sizeof(params->err_buf), "Installation outcome unknown; coordinator unavailable; reconnect before retrying" );
                break;
            }
            continue;
        }
        snprintf( cmd, sizeof(cmd), "QUERY_INSTALL %s\n", op_id );
        if (!oobe_write_all( fd, cmd, strlen(cmd) ))
        {
            close( fd );
            if (++retries > 60)
            {
                params->err = ERROR_TIMEOUT;
                snprintf( params->err_buf, sizeof(params->err_buf), "Installation outcome unknown; reconnect before retrying" );
                break;
            }
            continue;
        }
        shutdown( fd, SHUT_WR );

        total = 0;
        while (total < sizeof(reply) - 1 && (n = oobe_read_retry( fd, reply + total, sizeof(reply) - 1 - total )) > 0)
            total += n;
        reply[total] = '\0';
        close( fd );

        /* A successful connect is not a successful status query. Ignore partial
         * or timed-out frames; never turn them into an installer failure. */
        if (n < 0 || !total || reply[total - 1] != '\n')
        {
            if (++retries > 60)
            {
                params->err = ERROR_TIMEOUT;
                snprintf( params->err_buf, sizeof(params->err_buf), "Installation outcome unknown; reconnect before retrying" );
                break;
            }
            continue;
        }

        if (!strcmp( reply, "STATUS RUNNING\n" ))
        {
            retries = 0;
            continue;
        }
        else if (!strcmp( reply, "STATUS SUCCESS\n" ))
        {
            params->err = ERROR_SUCCESS;
            break;
        }
        else if (strncmp( reply, "STATUS FAILED", 13 ) == 0)
        {
            const char *err_text = reply + 13;
            params->err = 1603;
            while (*err_text == ' ') err_text++;
            snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", err_text );
            break;
        }
        else
        {
            params->err = 1603;
            if (strncmp( reply, "ERR ", 4 ) == 0)
                snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", reply + 4 );
            else
                snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", reply );
            break;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS oobe_get_receipts( void *args )
{
    struct oobe_receipts_params *params = args;
    char buffer[1024];
    ssize_t n, total = 0;
    int fd = oobe_connect();

    if (fd < 0)
    {
        params->err = ERROR_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }

    if (!oobe_write_all( fd, "GET_RECEIPTS\n", 13 ))
    {
        close( fd );
        params->err = ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }
    shutdown( fd, SHUT_WR );

    while (total < sizeof(buffer) - 1 && (n = oobe_read_retry( fd, buffer + total, sizeof(buffer) - 1 - total )) > 0)
        total += n;
    buffer[total] = '\0';
    close( fd );

    if (strncmp( buffer, "OK", 2 ) == 0)
    {
        const char *data = (buffer[2] == ' ') ? (buffer + 3) : "";
        DWORD len = strlen( data ) + 1;
        params->needed = len;
        if (!params->buffer || params->size < len)
        {
            params->err = ERROR_MORE_DATA;
        }
        else
        {
            memcpy( (void *)(ULONG_PTR)params->buffer, data, len );
            params->err = ERROR_SUCCESS;
        }
    }
    else
    {
        params->err = ERROR_GEN_FAILURE;
    }
    return STATUS_SUCCESS;
}

/* BEGIN review-wire strict parsing (Q6) */
#define OOBE_REVIEW_WIRE_MAX_BYTES 17179869184ULL   /* 16 GiB, matches catalog cap */
#define OOBE_REVIEW_WIRE_MAX_PACKAGES 4096U         /* generous bound; real components use <= ~11 */

/* Parse one strict base-10 field from *pp: only "0" or [1-9][0-9]* (no sign,
 * no leading zeros), value <= limit. Advances *pp past the digits on success.
 * Returns FALSE on any deviation so callers reject the whole frame instead of
 * trusting sscanf, which would accept signs and wrap overflowing values. */
static BOOL oobe_wire_decimal( const char **pp, unsigned long long limit,
                               unsigned long long *out )
{
    const char *p = *pp;
    unsigned long long value = 0;

    if (!*p || (*p < '0' || *p > '9'))
        return FALSE;
    if (*p == '0')
    {
        if (p[1] >= '0' && p[1] <= '9')
            return FALSE;   /* "0123" is not canonical */
        *pp = p + 1;
        *out = 0;
        return TRUE;
    }
    while (*p >= '0' && *p <= '9')
    {
        unsigned digit = (unsigned)(*p - '0');
        if (digit > limit || value > (limit - digit) / 10)
            return FALSE;   /* would exceed limit */
        value = value * 10 + digit;
        p++;
    }
    *pp = p;
    *out = value;
    return TRUE;
}

/* TRUE iff reply[0..len) is exactly one protocol line: nonempty, ending in a
 * single trailing '\n', with no embedded NUL and no second newline. The C-string
 * readers (strcmp/strncmp/sscanf) stop at the first NUL, so they alone cannot
 * reject a trailing frame or an embedded NUL; this validates every received byte
 * of the counted reply before any field is parsed. */
static BOOL oobe_wire_single_line( const char *reply, size_t len )
{
    size_t i;

    if (!len || reply[len - 1] != '\n')
        return FALSE;
    for (i = 0; i < len; i++)
    {
        if (reply[i] == '\0' || (i + 1 < len && reply[i] == '\n'))
            return FALSE;
    }
    return TRUE;
}

/* "OK <total> <packages> <cached>\n" with total <= 16 GiB, packages bounded,
 * cached in {0,1}. Any deviation (signs, leading zeros, overflow, a missing or
 * extra field) is rejected. A real review catalog always has a positive byte
 * total and at least one package; all-zero totals are not a valid response. */
static BOOL oobe_parse_review_info( const char *reply, unsigned long long *total,
                                    unsigned int *packages, unsigned int *cached )
{
    const char *p = reply;
    unsigned long long total_bytes = 0, packages_ll = 0, cached_ll = 0;

    if (strncmp( p, "OK ", 3 ))
        return FALSE;
    p += 3;
    if (!oobe_wire_decimal( &p, OOBE_REVIEW_WIRE_MAX_BYTES, &total_bytes ))
        return FALSE;
    if (*p != ' ')
        return FALSE;
    p++;
    if (!oobe_wire_decimal( &p, OOBE_REVIEW_WIRE_MAX_PACKAGES, &packages_ll ))
        return FALSE;
    if (*p != ' ')
        return FALSE;
    p++;
    if (!oobe_wire_decimal( &p, 1, &cached_ll ))
        return FALSE;
    if (*p != '\n')
        return FALSE;
    if (total_bytes == 0 || packages_ll == 0)
        return FALSE;   /* a real review catalog has bytes and at least one package */
    *total = total_bytes;
    *packages = (unsigned int)packages_ll;
    *cached = (unsigned int)cached_ll;
    return TRUE;
}

/* "STATUS RUNNING <done> <total>\n" with both counters bounded, done <= total,
 * and a positive total. A real review download always has bytes to transfer, so
 * zero total is malformed even though zero done (the start of the transfer) is
 * valid whenever total is positive. */
static BOOL oobe_parse_review_running( const char *reply, unsigned long long *done,
                                       unsigned long long *total )
{
    const char *p = reply;

    if (strncmp( p, "STATUS RUNNING ", 15 ))
        return FALSE;
    p += 15;
    if (!oobe_wire_decimal( &p, OOBE_REVIEW_WIRE_MAX_BYTES, done ))
        return FALSE;
    if (*p != ' ')
        return FALSE;
    p++;
    if (!oobe_wire_decimal( &p, OOBE_REVIEW_WIRE_MAX_BYTES, total ))
        return FALSE;
    if (*p != '\n')
        return FALSE;
    if (*total == 0)
        return FALSE;   /* a real review download has a positive byte total */
    if (*done > *total)
        return FALSE;   /* progress can never exceed the total */
    return TRUE;
}

/* TRUE iff op_id is exactly the coordinator's own review operation id for this
 * verb: "review_" <verb> "_" followed by precisely 32 lowercase hex digits and
 * nothing else — the format wex-components.py generates in START_REVIEW
 * (review_id = f"review_{verb}_{uuid.uuid4().hex}", distinct from START_INSTALL's
 * op_{verb}_{uuid}). The value is echoed back in QUERY_REVIEW/CANCEL_REVIEW, so
 * accepting an arbitrary token or an install-prefixed op_ id here would let a
 * damaged or hostile STARTED acknowledgement seed an id the coordinator cannot
 * match to a real review operation. */
static BOOL oobe_valid_review_op_id( const char *op_id, const char *verb )
{
    static const char prefix[] = "review_";
    size_t vlen = strlen( verb );
    size_t i;

    if (strncmp( op_id, prefix, sizeof(prefix) - 1 ))
        return FALSE;
    op_id += sizeof(prefix) - 1;
    if (strncmp( op_id, verb, vlen ) || op_id[vlen] != '_')
        return FALSE;
    op_id += vlen + 1;
    for (i = 0; i < 32; i++)
    {
        char c = op_id[i];
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))
            continue;
        return FALSE;   /* non-hex, uppercase hex, or a short id */
    }
    return op_id[32] == '\0';   /* exactly 32 hex digits, no trailing token */
}

static NTSTATUS oobe_review_info( void *args )
{
    struct oobe_review_info_params *params = args;
    char cmd[128];
    char reply[128];
    ssize_t n, total = 0;
    unsigned long long total_bytes = 0;
    unsigned int packages = 0, cached = 0;
    int fd = oobe_connect();

    if (fd < 0)
    {
        params->err = ERROR_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }

    snprintf( cmd, sizeof(cmd), "REVIEW_INFO %s\n", params->verb );
    if (!oobe_write_all( fd, cmd, strlen(cmd) ))
    {
        close( fd );
        params->err = ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }
    shutdown( fd, SHUT_WR );

    while (total < sizeof(reply) - 1 && (n = oobe_read_retry( fd, reply + total, sizeof(reply) - 1 - total )) > 0)
        total += n;
    reply[total] = '\0';
    close( fd );

    if (n < 0 || !total || reply[total - 1] != '\n')
    {
        params->err = ERROR_TIMEOUT;
    }
    else if (!oobe_wire_single_line( reply, (size_t)total ))
    {
        params->err = ERROR_GEN_FAILURE;   /* embedded NUL or trailing frame */
    }
    else if (oobe_parse_review_info( reply, &total_bytes, &packages, &cached ))
    {
        params->total = total_bytes;
        params->packages = packages;
        params->cached = cached ? TRUE : FALSE;
        params->err = ERROR_SUCCESS;
    }
    else
    {
        params->err = ERROR_GEN_FAILURE;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS oobe_review_start( void *args )
{
    struct oobe_review_start_params *params = args;
    char cmd[128];
    char reply[512];
    char op_id[96];
    ssize_t n, total = 0;
    int consumed = 0;
    int fd = oobe_connect();

    if (fd < 0)
    {
        params->err = ERROR_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }

    snprintf( cmd, sizeof(cmd), "START_REVIEW %s\n", params->verb );
    if (!oobe_write_all( fd, cmd, strlen(cmd) ))
    {
        close( fd );
        params->err = ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }
    shutdown( fd, SHUT_WR );

    while (total < sizeof(reply) - 1 && (n = oobe_read_retry( fd, reply + total, sizeof(reply) - 1 - total )) > 0)
        total += n;
    reply[total] = '\0';
    close( fd );

    if (n < 0 || !total || reply[total - 1] != '\n')
    {
        /* A lost acknowledgement may still have started the download. The
         * coordinator treats a repeated START for the same verb as idempotent
         * (it returns the existing operation), so retrying with the same verb
         * cannot start a second download; it must not be retried with another. */
        params->err = ERROR_TIMEOUT;
        snprintf( params->err_buf, sizeof(params->err_buf), "Acknowledgement lost; review outcome unknown" );
        return STATUS_SUCCESS;
    }

    if (!oobe_wire_single_line( reply, (size_t)total ))
    {
        params->err = ERROR_GEN_FAILURE;
        snprintf( params->err_buf, sizeof(params->err_buf), "Malformed coordinator acknowledgement" );
        return STATUS_SUCCESS;
    }

    /* No reject path may leave an accepted id behind: clear it up front so a
     * malformed, wrong-verb, or unrecognised acknowledgement can never populate
     * the value that later rides into QUERY_REVIEW/CANCEL_REVIEW. */
    op_id[0] = '\0';
    params->op_id[0] = '\0';
    if (strncmp( reply, "OK ", 3 ) == 0)
    {
        if (sscanf( reply, "OK %95s STARTED%n", op_id, &consumed ) < 1 ||
            !consumed || strcmp( reply + consumed, "\n" ))
        {
            params->err = ERROR_GEN_FAILURE;
            snprintf( params->err_buf, sizeof(params->err_buf), "Malformed coordinator acknowledgement" );
            return STATUS_SUCCESS;
        }
        if (!oobe_valid_review_op_id( op_id, params->verb ))
        {
            /* Framed correctly but not the coordinator's own id for this verb: a
             * wrong-verb, uppercase, short/long, or non-hex token is rejected
             * with the (already-cleared) accepted id left empty. */
            params->err = ERROR_GEN_FAILURE;
            snprintf( params->err_buf, sizeof(params->err_buf), "Malformed coordinator acknowledgement" );
            return STATUS_SUCCESS;
        }
        lstrcpynA( params->op_id, op_id, sizeof(params->op_id) );
        params->err = ERROR_SUCCESS;
    }
    else
    {
        params->err = ERROR_GEN_FAILURE;
        if (strncmp( reply, "ERR ", 4 ) == 0)
            snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", reply + 4 );
        else
            snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", reply );
    }
    return STATUS_SUCCESS;
}

static NTSTATUS oobe_review_query( void *args )
{
    struct oobe_review_query_params *params = args;
    char cmd[160];
    char reply[512];
    char fingerprint[65];
    ssize_t n, total = 0;
    unsigned long long done = 0, total_bytes = 0;
    int consumed = 0;
    int fd = oobe_connect();

    if (fd < 0)
    {
        params->err = ERROR_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }

    snprintf( cmd, sizeof(cmd), "QUERY_REVIEW %s\n", params->op_id );
    if (!oobe_write_all( fd, cmd, strlen(cmd) ))
    {
        close( fd );
        params->err = ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }
    shutdown( fd, SHUT_WR );

    while (total < sizeof(reply) - 1 && (n = oobe_read_retry( fd, reply + total, sizeof(reply) - 1 - total )) > 0)
        total += n;
    reply[total] = '\0';
    close( fd );

    /* Query is read-only: a partial or timed-out frame is retried as-is by the
     * caller and can never resubmit a start or an install. */
    if (n < 0 || !total || reply[total - 1] != '\n')
    {
        params->err = ERROR_TIMEOUT;
        return STATUS_SUCCESS;
    }

    if (!oobe_wire_single_line( reply, (size_t)total ))
    {
        params->status[0] = '\0';
        params->err = ERROR_INVALID_DATA;   /* embedded NUL or trailing frame */
        return STATUS_SUCCESS;
    }

    if (!strcmp( reply, "STATUS CANCELLED\n" ))
    {
        lstrcpynA( params->status, "CANCELLED", sizeof(params->status) );
        params->err = ERROR_SUCCESS;
        return STATUS_SUCCESS;
    }

    if (oobe_parse_review_running( reply, &done, &total_bytes ))
    {
        lstrcpynA( params->status, "RUNNING", sizeof(params->status) );
        params->done = done;
        params->total = total_bytes;
        params->err = ERROR_SUCCESS;
        return STATUS_SUCCESS;
    }

    fingerprint[0] = '\0';
    if (sscanf( reply, "STATUS SUCCESS %64s%n", fingerprint, &consumed ) == 1 &&
        consumed > 0 && !strcmp( reply + consumed, "\n" ) && strlen(fingerprint) == 64 &&
        strspn( fingerprint, "0123456789abcdef" ) == 64)
    {
        lstrcpynA( params->status, "SUCCESS", sizeof(params->status) );
        lstrcpynA( params->fingerprint, fingerprint, sizeof(params->fingerprint) );
        params->err = ERROR_SUCCESS;
        return STATUS_SUCCESS;
    }

    if (strncmp( reply, "STATUS FAILED ", 14 ) == 0)
    {
        const char *err_text = reply + 14;
        while (*err_text == ' ') err_text++;
        lstrcpynA( params->status, "FAILED", sizeof(params->status) );
        snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", err_text );
        params->err = ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }

    /* ERR Unknown review operation or any other unrecognised frame. */
    params->status[0] = '\0';
    params->err = ERROR_INVALID_DATA;
    if (strncmp( reply, "ERR ", 4 ) == 0)
        snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", reply + 4 );
    else
        snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", reply );
    return STATUS_SUCCESS;
}

static NTSTATUS oobe_review_cancel( void *args )
{
    struct oobe_review_cancel_params *params = args;
    char cmd[160];
    char reply[256];
    ssize_t n, total = 0;
    int fd = oobe_connect();

    if (fd < 0)
    {
        params->err = ERROR_NOT_SUPPORTED;
        return STATUS_SUCCESS;
    }

    snprintf( cmd, sizeof(cmd), "CANCEL_REVIEW %s\n", params->op_id );
    if (!oobe_write_all( fd, cmd, strlen(cmd) ))
    {
        close( fd );
        params->err = ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }
    shutdown( fd, SHUT_WR );

    while (total < sizeof(reply) - 1 && (n = oobe_read_retry( fd, reply + total, sizeof(reply) - 1 - total )) > 0)
        total += n;
    reply[total] = '\0';
    close( fd );

    if (n < 0 || !total || reply[total - 1] != '\n')
    {
        params->err = ERROR_TIMEOUT;
        return STATUS_SUCCESS;
    }
    if (!oobe_wire_single_line( reply, (size_t)total ))
    {
        params->err = ERROR_INVALID_DATA;   /* embedded NUL or trailing frame */
        return STATUS_SUCCESS;
    }
    if (!strcmp( reply, "OK CANCELLING\n" ))
    {
        params->err = ERROR_SUCCESS;
    }
    else
    {
        params->err = ERROR_INVALID_DATA;
        if (strncmp( reply, "ERR ", 4 ) == 0)
            snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", reply + 4 );
        else
            snprintf( params->err_buf, sizeof(params->err_buf), "%.255s", reply );
    }
    return STATUS_SUCCESS;
}

const unixlib_entry_t __wine_unix_call_funcs[] =
{
#define WEXHOST_UNIX_FUNC( e, f ) f,
#include "wexhost_unix_funcs.h"
#undef WEXHOST_UNIX_FUNC
};

C_ASSERT( ARRAYSIZE(__wine_unix_call_funcs) == unix_funcs_count );

#ifdef _WIN64
/* The bridge ABI uses fixed-width scalars and ULONG64 pointer slots, so both
 * PE architectures use the same entry points without pointer conversion. */
const unixlib_entry_t __wine_unix_call_wow64_funcs[] =
{
#define WEXHOST_UNIX_FUNC( e, f ) f,
#include "wexhost_unix_funcs.h"
#undef WEXHOST_UNIX_FUNC
};
C_ASSERT( ARRAYSIZE(__wine_unix_call_wow64_funcs) == unix_funcs_count );
#endif
