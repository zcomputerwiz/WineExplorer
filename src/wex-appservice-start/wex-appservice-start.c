/*
 * wex-appservice-start: the app-service broker's session starter (docs/uwp/APP_SERVICES.md)
 *
 * Copyright 2026 WineExplorer contributors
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/* The user's session bus starts this (installer/dbus/session/org.wineexplorer.AppServiceStart1.service) when a
 * program asks for the name through wexhost's WexAppServiceStartBroker. Activation is the whole request: there are
 * no methods and nothing of the caller's is read. It takes the name, starts system32's appservicebroker.exe through
 * Wine in the session's prefix (a process with no Windows parent: the Wine server gives it the session's own logon
 * token, filtered as the user's explorer has it), and keeps the name while that process runs, so a second request
 * starts nothing. When the broker ends, it keeps the name until two seconds after the start, so starts come at most
 * every two seconds, and exits. The broker checks its own token and that its pipe is the only one (APP_SERVICES.md);
 * a broker that finds one already serving exits at once. */

#include <dbus/dbus.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define START_NAME      "org.wineexplorer.AppServiceStart1"
#define BROKER_IMAGE    "C:\\windows\\system32\\appservicebroker.exe"
#define MIN_INTERVAL_MS 2000

#ifndef WEX_WINE_LOADER
#define WEX_WINE_LOADER "/usr/local/bin/wine"
#endif

static long long now_ms( void )
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

/* WINEPREFIX from the activation environment, only when it is an absolute path to a directory (not a symbolic
 * link) owned by this user; NULL otherwise, and Wine then uses ~/.wine */
static const char *checked_prefix( void )
{
    const char *prefix = getenv( "WINEPREFIX" );
    struct stat st;

    if (!prefix || prefix[0] != '/' || lstat( prefix, &st ) || !S_ISDIR( st.st_mode ) || st.st_uid != getuid())
        return NULL;
    return prefix;
}

/* the prefix's system32 as a Unix path, for the broker's current directory; empty when unknown */
static void system_dir( const char *prefix, char *dir, size_t size )
{
    const char *home = getenv( "HOME" );
    struct stat st;
    int len;

    dir[0] = 0;
    if (prefix) len = snprintf( dir, size, "%s/drive_c/windows/system32", prefix );
    else if (home && home[0] == '/') len = snprintf( dir, size, "%s/.wine/drive_c/windows/system32", home );
    else return;
    if (len < 0 || (size_t)len >= size || stat( dir, &st ) || !S_ISDIR( st.st_mode )) dir[0] = 0;
}

/* The broker's environment: a short list from the activation environment, never the rest of it. Every Wine process
 * of the user (Low and AppContainer ones too) has this uid and could set the session bus's activation environment,
 * and the broker is the identity boundary for AppContainer callers: no LD_*, WINEDLL*, WINELOADER, WINESERVER or
 * WINEDEBUG. NULL when out of memory. */
#define BROKER_PATH "PATH=/usr/local/bin:/usr/bin:/bin"
/* There is no display in this list, on purpose: nothing tells the bus reliably which screen the session has. So under X11 what
 * this broker starts has no window; under Wayland XDG_RUNTIME_DIR is enough to find the session's socket. The user's shell
 * starts the broker with its own environment (wine/wex_shell_start.h); this is for a session without that shell. The variable
 * tells the broker: it leaves the work to the shell's when there is a shell, now or later, and says once that windows will not be
 * seen when it starts something that may want one. A fixed string, not one of the names below: any program of the user can set the
 * activation environment. */
#define BROKER_NO_SCREEN "WEX_NO_SCREEN=1"
#define LOCALE_MAX  64      /* a locale name ("sr_RS.UTF-8@latin") is short */

/* LANG and LC_* only as locale names: for a program that is not set-id, glibc takes a value with a '/' as the path
 * of locale data, so another process of the user could make the broker parse files of its choosing */
static int locale_ok( const char *value )
{
    return !strchr( value, '/' ) && strlen( value ) <= LOCALE_MAX;
}

static char **broker_environment( const char *prefix )
{
    static const char * const names[] =
        { "HOME", "USER", "LOGNAME", "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS" };
    extern char **environ;
    size_t count = 0, i, n;
    char **env, **e;

    for (e = environ; *e; e++) count++;
    if (!(env = calloc( count + 4, sizeof(*env) ))) return NULL;
    n = 0;
    for (e = environ; *e; e++)
    {
        const char *eq = strchr( *e, '=' );
        size_t len = eq ? (size_t)(eq - *e) : 0;

        if (!len) continue;
        if ((len > 3 && !strncmp( *e, "LC_", 3 )) || (len == 4 && !strncmp( *e, "LANG", 4 )))
        {
            if (locale_ok( eq + 1 )) env[n++] = *e;
        }
        else if (len == 10 && !strncmp( *e, "WINEPREFIX", 10 )) { if (eq + 1 == prefix) env[n++] = *e; }
        else for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
            if (strlen( names[i] ) == len && !strncmp( *e, names[i], len )) { env[n++] = *e; break; }
    }
    env[n++] = (char *)BROKER_PATH;
    env[n++] = (char *)BROKER_NO_SCREEN;
    env[n] = NULL;
    return env;
}

static pid_t start_broker( void )
{
    const char *prefix = checked_prefix();
    char dir[PATH_MAX], **env;
    pid_t pid;
    int fd;

    system_dir( prefix, dir, sizeof(dir) );
    if (!(env = broker_environment( prefix ))) return -1;
    if ((pid = fork()) != 0)
    {
        free( env );
        return pid;
    }

    /* the child: its own session, no descriptors of ours, the environment above */
    setsid();
    if ((fd = open( "/dev/null", O_RDWR )) >= 0)
    {
        dup2( fd, 0 );
        dup2( fd, 1 );
        dup2( fd, 2 );
        if (fd > 2) close( fd );
    }
#ifdef SYS_close_range
    if (syscall( SYS_close_range, 3U, ~0U, 0 ))
#endif
    {
        long max = sysconf( _SC_OPEN_MAX );

        for (fd = 3; fd < (max > 0 && max < 65536 ? max : 65536); fd++) close( fd );
    }
    if (dir[0] && chdir( dir )) dir[0] = 0;
    if (!dir[0] && chdir( "/" )) _exit( 126 );
    {
        char *argv[] = { (char *)"wine", (char *)BROKER_IMAGE, NULL };

        execve( WEX_WINE_LOADER, argv, env );
    }
    _exit( 127 );
}

/* nothing is served under the name: a method call gets UnknownMethod, anything else is dropped */
static void drain( DBusConnection *bus )
{
    DBusMessage *msg, *reply;

    while ((msg = dbus_connection_pop_message( bus )))
    {
        if (dbus_message_get_type( msg ) == DBUS_MESSAGE_TYPE_METHOD_CALL && !dbus_message_get_no_reply( msg ) &&
            (reply = dbus_message_new_error( msg, DBUS_ERROR_UNKNOWN_METHOD, "nothing is served here" )))
        {
            dbus_connection_send( bus, reply, NULL );
            dbus_message_unref( reply );
        }
        dbus_message_unref( msg );
    }
}

int main( void )
{
    DBusConnection *bus;
    DBusError err;
    long long start;
    pid_t pid, done = 0;
    int ret, status;

    /* a user's session only: never root (no user session runs as root, and AppContainer programs talk to the
     * broker: nothing on the app-service path runs as root), never set-id */
    if (!getuid() || !geteuid())
    {
        fprintf( stderr, "wex-appservice-start: refusing to run as root; the broker runs in a user's session\n" );
        return 1;
    }
    if (getuid() != geteuid() || getgid() != getegid())
    {
        fprintf( stderr, "wex-appservice-start: refusing to run set-id\n" );
        return 1;
    }
    signal( SIGPIPE, SIG_IGN );

    dbus_error_init( &err );
    if (!(bus = dbus_bus_get_private( getenv( "DBUS_STARTER_ADDRESS" ) ? DBUS_BUS_STARTER : DBUS_BUS_SESSION, &err )))
    {
        fprintf( stderr, "wex-appservice-start: no session bus: %s\n", err.message );
        dbus_error_free( &err );
        return 1;
    }
    dbus_connection_set_exit_on_disconnect( bus, FALSE );
    ret = dbus_bus_request_name( bus, START_NAME, DBUS_NAME_FLAG_DO_NOT_QUEUE, &err );
    if (ret != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER)
    {
        /* another starter has it: that one's broker serves */
        if (dbus_error_is_set( &err )) dbus_error_free( &err );
        dbus_connection_close( bus );
        dbus_connection_unref( bus );
        return 0;
    }

    start = now_ms();
    if ((pid = start_broker()) < 0) fprintf( stderr, "wex-appservice-start: fork: %s\n", strerror( errno ) );
    while (pid > 0)
    {
        if ((done = waitpid( pid, &status, WNOHANG )) == pid || (done < 0 && errno != EINTR)) break;
        /* the session ends: the broker runs on with its Wine server, nothing more to hold */
        if (!dbus_connection_read_write( bus, 1000 )) break;
        drain( bus );
    }
    if (done == pid && WIFEXITED( status ) && WEXITSTATUS( status ) >= 126)
        fprintf( stderr, "wex-appservice-start: cannot run %s (%d)\n", WEX_WINE_LOADER, WEXITSTATUS( status ) );

    /* at most one start per interval, however fast the broker ended */
    while (dbus_connection_get_is_connected( bus ) && now_ms() - start < MIN_INTERVAL_MS)
    {
        long long left = MIN_INTERVAL_MS - (now_ms() - start);

        if (!dbus_connection_read_write( bus, (int)(left > 0 ? left : 1) )) break;
        drain( bus );
    }
    dbus_connection_close( bus );
    dbus_connection_unref( bus );
    return 0;
}
