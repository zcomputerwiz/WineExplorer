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
#include <unistd.h>
#include <pthread.h>
#include <poll.h>
#include <stdint.h>
#include <sys/eventfd.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <pwd.h>
#include <grp.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>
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
    DO_FUNC( dbus_message_append_args ); \
    DO_FUNC( dbus_message_get_interface ); \
    DO_FUNC( dbus_message_get_destination ); \
    DO_FUNC( dbus_message_get_member ); \
    DO_FUNC( dbus_message_get_path ); \
    DO_FUNC( dbus_message_get_type ); \
    DO_FUNC( dbus_message_iter_append_basic ); \
    DO_FUNC( dbus_message_iter_close_container ); \
    DO_FUNC( dbus_message_iter_get_arg_type ); \
    DO_FUNC( dbus_message_iter_get_basic ); \
    DO_FUNC( dbus_message_iter_get_fixed_array ); \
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
    DO_FUNC( dbus_threads_init_default )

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

/* the bus names of our own root services (Boot1, TimeSync1: scripts/wexrootsvc.py) */
#define WEX_SERVICE_PREFIX "org.wineexplorer."

static DWORD map_error( DBusError *err )
{
    if (p_dbus_error_has_name( err, DBUS_ERROR_ACCESS_DENIED ) ||
        p_dbus_error_has_name( err, "org.freedesktop.PolicyKit1.Error.NotAuthorized" )) return ERROR_ACCESS_DENIED;
    if (p_dbus_error_has_name( err, "org.freedesktop.PolicyKit1.Error.Cancelled" )) return ERROR_CANCELLED;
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
 * - reads (Get, List, Can) and NetworkManager: five seconds, except the reads of our own services, which may run a
 *   tool (Boot1's GetAll asks vintner twice, up to a minute each): two and a half minutes;
 * - changes of our own services: no limit of ours. They wait for polkit's password dialog and then do the work, which
 *   the service bounds itself (Boot1 publishes a generation, up to ten minutes);
 * - other changes: two minutes for polkit's password dialog. Neither a service failure nor user input can wait forever. */
static int call_timeout( DBusMessage *msg )
{
    const char *member = p_dbus_message_get_member( msg ), *destination = p_dbus_message_get_destination( msg );
    BOOL ours = destination && !strncmp( destination, WEX_SERVICE_PREFIX, strlen( WEX_SERVICE_PREFIX ) );
    BOOL read = member && (!strncmp( member, "Get", 3 ) || !strncmp( member, "List", 4 ) || !strncmp( member, "Can", 3 ));

    if (destination && !strcmp( destination, "org.wineexplorer.Update1" ))
    {
        if (member && !strcmp( member, "SetSettings" )) return 120000;
        /* It answers when the update boot is prepared: the index asked again, half a gigabyte hashed and copied, 405 s at most
         * (RECHECK, RELIST and STAGE_TIMEOUT_S in wex-updated.c). The window calls on a thread of its own. */
        if (member && !strcmp( member, "InstallAtRestart" )) return 480000;
        return 3000;
    }
    if (ours) return read ? 150000 : DBUS_TIMEOUT_INFINITE;
    if (read || (destination && !strcmp( destination, "org.freedesktop.NetworkManager" ))) return 5000;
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
static BOOL change_connect( void )
{
    static const char *const matches[] =
    {
        "type='signal',sender='org.freedesktop.NetworkManager',path_namespace='/org/freedesktop/NetworkManager'",
        "type='signal',sender='org.freedesktop.UPower',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',path='/org/freedesktop/UPower'",
        "type='signal',sender='org.freedesktop.UPower',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',path='/org/freedesktop/UPower/devices/DisplayDevice'",
        "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.freedesktop.NetworkManager'",
        "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.freedesktop.UPower'",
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

static DWORD change_message( DBusMessage *msg )
{
    const char *member = p_dbus_message_get_member( msg );
    const char *iface = p_dbus_message_get_interface( msg );
    const char *path = p_dbus_message_get_path( msg );
    DBusMessageIter it;
    const char *name;

    if (p_dbus_message_get_type( msg ) != DBUS_MESSAGE_TYPE_SIGNAL || !member || !iface || !path) return 0;
    if (!strcmp( iface, DBUS_INTERFACE_DBUS ) && !strcmp( member, "NameOwnerChanged" ) &&
        p_dbus_message_iter_init( msg, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_STRING)
    {
        p_dbus_message_iter_get_basic( &it, &name );
        if (!strcmp( name, "org.freedesktop.NetworkManager" )) return WEX_HOST_CHANGE_NETWORK;
        if (!strcmp( name, "org.freedesktop.UPower" )) return WEX_HOST_CHANGE_POWER;
        if (!strcmp( name, "org.wineexplorer.Update1" ))
        {
            /* (name, old owner, new owner): only an owner that appears is news. The update service ends when it is idle and is
             * started by the next call, so the Status() that listeners answer a change with would start it again, for ever.
             * What it said last stays true while it is away (docs/UPDATES_DESIGN.md, section 5). */
            if (!p_dbus_message_iter_next( &it ) || !p_dbus_message_iter_next( &it ) ||
                p_dbus_message_iter_get_arg_type( &it ) != DBUS_TYPE_STRING) return 0;
            p_dbus_message_iter_get_basic( &it, &name );
            return name && name[0] ? WEX_HOST_CHANGE_UPDATE : 0;
        }
    }
    if (!strcmp( iface, "org.wineexplorer.Update1" ) && !strcmp( member, "Changed" ) &&
        !strcmp( path, "/org/wineexplorer/Update1" ))
        return WEX_HOST_CHANGE_UPDATE;
    if ((!strcmp( member, "PropertiesChanged" ) || !strcmp( member, "StateChanged" ) ||
         !strcmp( member, "DeviceAdded" ) || !strcmp( member, "DeviceRemoved" )) &&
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

static NTSTATUS timedate_set_time( void *args )
{
    struct timedate_set_time_params *params = args;
    DBusMessage *msg;
    dbus_int64_t usec = params->unix_usec;
    dbus_bool_t relative = params->relative, interactive = TRUE;

    msg = load_dbus() ? p_dbus_message_new_method_call( TD_DEST, TD_PATH, TD_IFACE, "SetTime" ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_INT64, &usec, DBUS_TYPE_BOOLEAN, &relative,
                                         DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID );
    params->err = call_system( msg, NULL );
    if (msg) p_dbus_message_unref( msg );
    return STATUS_SUCCESS;
}

static NTSTATUS timedate_set_tz( void *args )
{
    struct timedate_set_tz_params *params = args;
    DBusMessage *msg;
    const char *tz = params->timezone;
    dbus_bool_t interactive = TRUE;

    params->timezone[WEX_TZ_NAME_MAX - 1] = 0;
    msg = load_dbus() ? p_dbus_message_new_method_call( TD_DEST, TD_PATH, TD_IFACE, "SetTimezone" ) : NULL;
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
                case DBUS_TYPE_UINT32: *(dbus_uint32_t *)props[i].out = v.u; break;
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
    msg = load_dbus() ? p_dbus_message_new_method_call( HN_DEST, HN_PATH, HN_IFACE,
                                                        params->pretty ? "SetPrettyHostname" : "SetStaticHostname" ) : NULL;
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
    msg = load_dbus() ? p_dbus_message_new_method_call( BOOT_DEST, BOOT_PATH, BOOT_IFACE, "SetOptions" ) : NULL;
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
    msg = load_dbus() ? p_dbus_message_new_method_call( TS_DEST, TS_PATH, TS_IFACE, "SetServers" ) : NULL;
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

static NTSTATUS user_get( void *args )
{
    struct user_get_params *params = args;
    DBusMessage *msg, *reply;
    DBusMessageIter it;
    dbus_int64_t uid = getuid();
    char path[128] = "";
    struct prop props[] = {
        { "UserName", DBUS_TYPE_STRING, params->info.name, sizeof(params->info.name) },
        { "RealName", DBUS_TYPE_STRING, params->info.real_name, sizeof(params->info.real_name) },
        { "IconFile", DBUS_TYPE_STRING, params->info.icon_file, sizeof(params->info.icon_file) } };

    memset( &params->info, 0, sizeof(params->info) );
    msg = load_dbus() ? p_dbus_message_new_method_call( "org.freedesktop.Accounts", "/org/freedesktop/Accounts",
                                                        "org.freedesktop.Accounts", "FindUserById" ) : NULL;
    if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_INT64, &uid, DBUS_TYPE_INVALID );
    params->err = call_system( msg, &reply );
    if (msg) p_dbus_message_unref( msg );
    if (params->err) return STATUS_SUCCESS;

    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_OBJECT_PATH)
    {
        const char *s;
        p_dbus_message_iter_get_basic( &it, &s );
        snprintf( path, sizeof(path), "%s", s );
    }
    p_dbus_message_unref( reply );
    if (!path[0]) { params->err = ERROR_NOT_FOUND; return STATUS_SUCCESS; }
    params->err = get_properties( "org.freedesktop.Accounts", path, "org.freedesktop.Accounts.User", props, ARRAYSIZE(props) );
    return STATUS_SUCCESS;
}

/* logind's users that have a session now (Welcome screen: "Logged on"), as "\nname\n" entries in out */
static void logged_on_users( char *out, size_t size )
{
    DBusMessage *msg, *reply;
    DBusMessageIter it, arr, st;
    size_t used = 1;

    snprintf( out, size, "\n" );
    msg = p_dbus_message_new_method_call( LOGIN_DEST, LOGIN_PATH, LOGIN_IFACE, "ListUsers" );
    if (call_system( msg, &reply )) { if (msg) p_dbus_message_unref( msg ); return; }
    p_dbus_message_unref( msg );
    if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse( &it, &arr );
        while (p_dbus_message_iter_get_arg_type( &arr ) == DBUS_TYPE_STRUCT)   /* (uid, name, path) */
        {
            const char *name;
            int n;
            p_dbus_message_iter_recurse( &arr, &st );
            p_dbus_message_iter_next( &st );
            p_dbus_message_iter_get_basic( &st, &name );
            n = snprintf( out + used, size - used, "%s\n", name );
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
static BOOL find_user_path( const char *name, char *path, size_t size )
{
    DBusMessage *msg, *reply;
    DBusMessageIter it;
    const char *s;
    BOOL ok = FALSE;

    msg = p_dbus_message_new_method_call( ACC_DEST, ACC_PATH, "org.freedesktop.Accounts", "FindUserByName" );
    if (!msg) return FALSE;
    p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID );
    if (!call_system( msg, &reply ))
    {
        if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_OBJECT_PATH)
        {
            p_dbus_message_iter_get_basic( &it, &s );
            ok = snprintf( path, size, "%s", s ) < size;
        }
        p_dbus_message_unref( reply );
    }
    p_dbus_message_unref( msg );
    return ok;
}

static DWORD call_user( const char *path, const char *method, int type, const void *value )
{
    DBusMessage *msg = p_dbus_message_new_method_call( ACC_DEST, path, ACC_USER, method );
    DWORD err;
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
    else if (!find_user_path( "root", path, sizeof(path) )) params->err = ERROR_NO_SUCH_USER;
    else params->err = set_password( path, params->password );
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
    else if (!name[0]) params->err = ERROR_INVALID_PARAMETER;
    else
    {
        msg = p_dbus_message_new_method_call( ACC_DEST, ACC_PATH, "org.freedesktop.Accounts", "CreateUser" );
        if (msg) p_dbus_message_append_args( msg, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &real,
                                             DBUS_TYPE_INT32, &type, DBUS_TYPE_INVALID );
        params->err = call_system( msg, NULL );
        if (msg) p_dbus_message_unref( msg );
        if (!params->err && !find_user_path( name, path, sizeof(path) )) params->err = ERROR_NO_SUCH_USER;
        if (!params->err)
        {
            call_user( path, "SetXSession", DBUS_TYPE_STRING, &session );
            call_user( path, "SetSession", DBUS_TYPE_STRING, &session );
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
    else if (!find_user_path( params->name, path, sizeof(path) )) params->err = ERROR_NO_SUCH_USER;
    else
    {
        params->err = session[0] ? call_user( path, "SetXSession", DBUS_TYPE_STRING, &session ) : ERROR_SUCCESS;
        if (!params->err) params->err = call_user( path, "SetAutomaticLogin", DBUS_TYPE_BOOLEAN, &autologin );
    }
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

static NTSTATUS net_scan_wifi( void *args )
{
    struct net_scan_wifi_params *params = args;
    WEX_WIFI_AP *out = (WEX_WIFI_AP *)(ULONG_PTR)params->buffer;
    char dev[128], active[128] = "";
    DBusMessage *msg, *reply;
    DBusMessageIter it, arr, opts;
    struct prop dprops[] = { { "ActiveAccessPoint", DBUS_TYPE_OBJECT_PATH, active, sizeof(active) } };
    DWORD n = 0;

    params->count = 0;
    if (!load_dbus() || !nm_first_wifi( dev, sizeof(dev) )) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }

    /* ask for a fresh scan; the results below are whatever NetworkManager already knows */
    msg = p_dbus_message_new_method_call( NM_DEST, dev, NM_WIFI, "RequestScan" );
    p_dbus_message_iter_init_append( msg, &it );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sv}", &opts );
    p_dbus_message_iter_close_container( &it, &opts );
    call_system( msg, NULL );
    p_dbus_message_unref( msg );

    get_properties( NM_DEST, dev, NM_WIFI, dprops, 1 );

    msg = p_dbus_message_new_method_call( NM_DEST, dev, NM_WIFI, "GetAllAccessPoints" );
    params->err = call_system( msg, &reply );
    p_dbus_message_unref( msg );
    if (params->err) return STATUS_SUCCESS;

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
            n++;
        }
    }
    p_dbus_message_unref( reply );
    params->count = n;
    return STATUS_SUCCESS;
}

static void append_str_var( DBusMessageIter *dict, const char *key, const char *value )
{
    DBusMessageIter entry, var;

    p_dbus_message_iter_open_container( dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry );
    p_dbus_message_iter_append_basic( &entry, DBUS_TYPE_STRING, &key );
    p_dbus_message_iter_open_container( &entry, DBUS_TYPE_VARIANT, "s", &var );
    p_dbus_message_iter_append_basic( &var, DBUS_TYPE_STRING, &value );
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

/* Connect to a network: create a profile (with the passphrase when given) and activate it on the Wi-Fi device. */
static NTSTATUS net_connect_wifi( void *args )
{
    struct net_connect_wifi_params *params = args;
    char dev[128];
    DBusMessage *msg;
    DBusMessageIter it, conn, se, sd;
    const char *any = "/", *ssid = params->ssid, *devp = dev;

    params->ssid[sizeof(params->ssid) - 1] = 0;
    params->passphrase[sizeof(params->passphrase) - 1] = 0;
    if (!wex_utf8_valid( params->passphrase ))   /* a repaired key would only be a wrong one */
    {
        memset( params->passphrase, 0, sizeof(params->passphrase) );
        params->err = ERROR_INVALID_PARAMETER;
        return STATUS_SUCCESS;
    }
    if (!load_dbus() || !nm_first_wifi( dev, sizeof(dev) )) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }

    msg = p_dbus_message_new_method_call( NM_DEST, NM_PATH, NM_IFACE, "AddAndActivateConnection" );
    p_dbus_message_iter_init_append( msg, &it );
    p_dbus_message_iter_open_container( &it, DBUS_TYPE_ARRAY, "{sa{sv}}", &conn );

    begin_section( &conn, &se, &sd, "connection" );
    append_str_var( &sd, "id", ssid );
    append_str_var( &sd, "type", "802-11-wireless" );
    end_section( &conn, &se, &sd );

    begin_section( &conn, &se, &sd, "802-11-wireless" );
    append_bytes_var( &sd, "ssid", ssid, (int)strlen( ssid ) );
    end_section( &conn, &se, &sd );

    if (params->passphrase[0])
    {
        begin_section( &conn, &se, &sd, "802-11-wireless-security" );
        append_str_var( &sd, "key-mgmt", params->sae ? "sae" : "wpa-psk" );
        append_str_var( &sd, "psk", params->passphrase );
        end_section( &conn, &se, &sd );
    }
    p_dbus_message_iter_close_container( &it, &conn );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_OBJECT_PATH, &devp );
    p_dbus_message_iter_append_basic( &it, DBUS_TYPE_OBJECT_PATH, &any );
    params->err = call_system( msg, NULL );
    p_dbus_message_unref( msg );
    memset( params->passphrase, 0, sizeof(params->passphrase) );
    return STATUS_SUCCESS;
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

static void handle_cancel( DBusMessage *msg )
{
    DBusMessageIter it;
    const char *cookie;
    WEX_AGENT_EVENT ev;
    DBusMessage *r;

    if (p_dbus_message_iter_init( msg, &it ))
    {
        memset( &ev, 0, sizeof(ev) );
        ev.type = WEX_EVENT_CANCEL;
        p_dbus_message_iter_get_basic( &it, &cookie );
        snprintf( ev.cookie, sizeof(ev.cookie), "%s", cookie );
        pthread_mutex_lock( &agent_mutex );
        push_event( &ev );
        pthread_mutex_unlock( &agent_mutex );
    }
    r = p_dbus_message_new_method_return( msg );
    p_dbus_connection_send( agent_conn, r, NULL );
    p_dbus_message_unref( r );
}

static void *agent_loop( void *arg )
{
    while (agent_running)
    {
        DBusMessage *msg;
        p_dbus_connection_read_write( agent_conn, 200 );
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
            p_dbus_message_unref( msg );
        }
    }
    return NULL;
}

/* "/org/freedesktop/login1/session/_31" -> "1": components escape non-alphanumerics as _xx */
static BOOL session_id_from_path( const char *path, char *out, size_t size )
{
    const char *p = strrchr( path, '/' );
    size_t n = 0;

    if (!p || !*++p) return FALSE;
    while (*p && n + 1 < size)
    {
        if (*p == '_' && p[1] && p[2]) { char hex[3] = { p[1], p[2], 0 }; out[n++] = (char)strtol( hex, NULL, 16 ); p += 3; }
        else out[n++] = *p++;
    }
    out[n] = 0;
    return n > 0;
}

static BOOL find_session_id( DBusConnection *conn, char *out, size_t size )
{
    const char *env = getenv( "XDG_SESSION_ID" );
    DBusMessage *msg, *reply;
    DBusError err;
    dbus_uint32_t pid = getpid();
    const char *path;
    BOOL ok = FALSE;

    if (env && *env) { snprintf( out, size, "%s", env ); return TRUE; }

    msg = p_dbus_message_new_method_call( "org.freedesktop.login1", "/org/freedesktop/login1",
                                          "org.freedesktop.login1.Manager", "GetSessionByPID" );
    p_dbus_message_append_args( msg, DBUS_TYPE_UINT32, &pid, DBUS_TYPE_INVALID );
    p_dbus_error_init( &err );
    reply = p_dbus_connection_send_with_reply_and_block( conn, msg, 5000, &err );
    p_dbus_message_unref( msg );
    if (!reply) { p_dbus_error_free( &err ); return FALSE; }
    {
        DBusMessageIter it;
        if (p_dbus_message_iter_init( reply, &it ) && p_dbus_message_iter_get_arg_type( &it ) == DBUS_TYPE_OBJECT_PATH)
        {
            p_dbus_message_iter_get_basic( &it, &path );
            ok = session_id_from_path( path, out, size );
        }
    }
    p_dbus_message_unref( reply );
    return ok;
}

static NTSTATUS agent_start( void *args )
{
    struct agent_start_params *params = args;
    DBusError err;
    DBusMessage *msg, *reply;
    DBusMessageIter it, st, arr, dict, var;
    char session[64];
    const char *kind = "unix-session", *key = "session-id", *locale = "en_US.UTF-8", *objpath = AGENT_PATH, *sid = session;

    params->err = ERROR_SUCCESS;
    if (agent_running) return STATUS_SUCCESS;
    if (!load_dbus()) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }

    p_dbus_error_init( &err );
    if (!(agent_conn = p_dbus_bus_get_private( DBUS_BUS_SYSTEM, &err )))
    {
        params->err = map_error( &err );
        p_dbus_error_free( &err );
        return STATUS_SUCCESS;
    }
    p_dbus_connection_set_exit_on_disconnect( agent_conn, FALSE );

    if (!find_session_id( agent_conn, session, sizeof(session)))
    {
        WARN( "no login session found, cannot register as polkit agent\n" );
        params->err = ERROR_NOT_SUPPORTED;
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
    p_dbus_message_unref( reply );

    agent_running = TRUE;
    pthread_create( &agent_thread, NULL, agent_loop, NULL );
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
    while (!ev_count && agent_running) pthread_cond_wait( &agent_cond, &agent_mutex );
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

static const char *helper_path( void )
{
    static const char *const paths[] = { "/usr/lib/polkit-1/polkit-agent-helper-1",
                                         "/usr/libexec/polkit-1/polkit-agent-helper-1",
                                         "/usr/lib/policykit-1/polkit-agent-helper-1" };
    unsigned int i;
    for (i = 0; i < ARRAYSIZE(paths); i++) if (!access( paths[i], X_OK )) return paths[i];
    return NULL;
}

/* polkit-agent-helper-1 speaks a line protocol: we send the cookie, it asks PAM prompts
 * ("PAM_PROMPT_ECHO_OFF text"), we answer with the password, it ends with SUCCESS or FAILURE and, on
 * success, tells polkitd itself. Returns TRUE if authorized. */
static BOOL run_helper( const char *user, const char *cookie, const char *password )
{
    const char *helper = helper_path();
    int to_child[2], from_child[2];
    pid_t pid;
    char line[512];
    size_t len = 0;
    BOOL ok = FALSE, answered = FALSE, done = FALSE;

    if (!helper || pipe( to_child ) || pipe( from_child )) return FALSE;
    if ((pid = fork()) < 0) return FALSE;
    if (!pid)
    {
        dup2( to_child[0], 0 );
        dup2( from_child[1], 1 );
        close( to_child[0] ); close( to_child[1] ); close( from_child[0] ); close( from_child[1] );
        execl( helper, helper, user, (char *)NULL );
        _exit( 127 );
    }
    close( to_child[0] );
    close( from_child[1] );

    dprintf( to_child[1], "%s\n", cookie );
    while (!done)
    {
        struct pollfd pfd = { from_child[0], POLLIN, 0 };
        char c;
        ssize_t n;

        if (poll( &pfd, 1, 60000 ) <= 0) break;
        if ((n = read( from_child[0], &c, 1 )) <= 0) break;
        if (c != '\n') { if (len < sizeof(line) - 1) line[len++] = c; continue; }
        line[len] = 0; len = 0;

        if (!strncmp( line, "PAM_PROMPT_ECHO_OFF", 19 ) || !strncmp( line, "PAM_PROMPT_ECHO_ON", 18 ))
        {
            if (answered) break;                                  /* asked again: wrong password, let it fail */
            dprintf( to_child[1], "%s\n", password );
            answered = TRUE;
        }
        else if (!strcmp( line, "SUCCESS" )) { ok = TRUE; done = TRUE; }
        else if (!strcmp( line, "FAILURE" )) done = TRUE;
    }
    close( to_child[1] );
    close( from_child[0] );
    waitpid( pid, NULL, 0 );
    return ok;
}

static void finish_pending( int i, const char *error_name )
{
    DBusMessage *r;
    if (error_name) r = p_dbus_message_new_error( pending[i].msg, error_name, "cancelled" );
    else r = p_dbus_message_new_method_return( pending[i].msg );
    p_dbus_connection_send( agent_conn, r, NULL );
    p_dbus_connection_flush( agent_conn );
    p_dbus_message_unref( r );
    p_dbus_message_unref( pending[i].msg );
    pending[i].msg = NULL;
}

static NTSTATUS agent_respond( void *args )
{
    struct agent_respond_params *params = args;
    int i;

    params->cookie[WEX_COOKIE_MAX - 1] = 0;
    params->user[WEX_USER_MAX - 1] = 0;
    params->password[WEX_PASSWORD_MAX - 1] = 0;

    pthread_mutex_lock( &agent_mutex );
    for (i = 0; i < MAX_PENDING; i++) if (pending[i].msg && !strcmp( pending[i].cookie, params->cookie )) break;
    pthread_mutex_unlock( &agent_mutex );
    if (i == MAX_PENDING) { params->err = ERROR_NOT_FOUND; return STATUS_SUCCESS; }

    if (params->cancel)
    {
        finish_pending( i, "org.freedesktop.PolicyKit1.Error.Cancelled" );
        params->err = ERROR_CANCELLED;
    }
    else if (run_helper( params->user, params->cookie, params->password ))
    {
        finish_pending( i, NULL );
        params->err = ERROR_SUCCESS;
    }
    else params->err = ERROR_ACCESS_DENIED;        /* leave it pending so the dialog can retry */

    memset( params->password, 0, sizeof(params->password) );
    return STATUS_SUCCESS;
}

static NTSTATUS agent_stop( void *args )
{
    struct agent_stop_params *params = args;
    int i;

    params->err = ERROR_SUCCESS;
    if (!agent_running) return STATUS_SUCCESS;
    pthread_mutex_lock( &agent_mutex );
    agent_running = FALSE;
    pthread_cond_broadcast( &agent_cond );
    pthread_mutex_unlock( &agent_mutex );
    pthread_join( agent_thread, NULL );
    for (i = 0; i < MAX_PENDING; i++) if (pending[i].msg) finish_pending( i, "org.freedesktop.PolicyKit1.Error.Cancelled" );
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
STUB( appsvc_start, struct appsvc_start_params )
STUB( user_get, struct user_get_params )
STUB( net_get_status, struct net_get_status_params )
STUB( net_scan_wifi, struct net_scan_wifi_params )
STUB( net_connect_wifi, struct net_connect_wifi_params )
STUB( net_disconnect, struct net_disconnect_params )
STUB( net_enable, struct net_enable_params )
STUB( users_list, struct users_list_params )
STUB( locale_set, struct locale_set_params )
STUB( root_pass_set, struct root_pass_set_params )
STUB( user_create, struct user_create_params )
STUB( user_set_session, struct user_set_session_params )
STUB( console_session, struct console_session_params )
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
    char *argv[12];
    int argc = 0, status = 0;
    pid_t pid, r;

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

    argv[argc++] = (char *)"setxkbmap";
    argv[argc++] = (char *)"-model";
    argv[argc++] = (char *)model;
    argv[argc++] = (char *)"-layout";
    argv[argc++] = params->layout;
    argv[argc++] = (char *)"-variant";
    argv[argc++] = params->variant;
    /* Clear existing options first so toggling back from a non-Latin pair removes grp:alt_shift_toggle. */
    argv[argc++] = (char *)"-option";
    argv[argc++] = (char *)"";
    if (params->options[0])
    {
        argv[argc++] = (char *)"-option";
        argv[argc++] = params->options;
    }
    argv[argc] = NULL;

    pid = fork();
    if (pid < 0)
    {
        params->err = ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }
    if (pid == 0)
    {
        execv( "/usr/bin/setxkbmap", argv );
        if (errno == ENOENT) execv( "/bin/setxkbmap", argv );
        _exit( errno == ENOENT ? 127 : 126 );
    }
    do {
        r = waitpid( pid, &status, 0 );
    } while (r < 0 && errno == EINTR);

    if (r < 0) params->err = ERROR_GEN_FAILURE;
    else if (WIFEXITED( status ) && WEXITSTATUS( status ) == 0) params->err = ERROR_SUCCESS;
    else if (WIFEXITED( status ) && WEXITSTATUS( status ) == 127) params->err = ERROR_FILE_NOT_FOUND;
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
