/*
 * wex-s0-run: root starts a program of session 0 (B241, docs/SESSION0_LAUNCH_CAPABILITY.md)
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

/* Session 0's server serves no program that connects to its master socket on its own any more. Root's programs of
 * session 0 (Group Policy refresh, image updates, the boot unit, component installs, the suite) start through this
 * command instead:
 *
 *   wex-s0-run [OPTIONS] [VAR=VALUE...] PROGRAM [ARGS...]      wine PROGRAM ARGS as session 0's account
 *   wex-s0-run --unix [OPTIONS] [VAR=VALUE...] COMMAND [ARGS...]  a Unix program whose own "wine" calls are served
 *   wex-s0-run --server-control -k|-w [OPTIONS]                 wineserver -k or -w on session 0's prefix
 *
 * Options: --cwd DIR (default /), --home DIR (default the prefix), --prefix DIR (default sysrun.conf's machine_root),
 * --wine PATH (root-owned, not writable by others; default /usr/local/bin/wine), --wineserver PATH, --path PATH
 * (default /usr/local/bin:/usr/bin:/bin). The environment is env -i's: WINEPREFIX, HOME, PATH, USER, LOGNAME and the
 * VAR=VALUE arguments, nothing inherited.
 *
 * Root only (EPERM otherwise; session 0's server also checks the connection's uid). It asks session 0's server, on
 * the link socket sysrun.conf names, for a LocalSystem launch capability (one-use; with --unix, held by the Unix
 * program's tree), starts the program as session 0's account with the capability in WINE_S0_LAUNCH_FD, and exits
 * with its status (128 + the signal when a signal ended it). The program is the wrapper's child, in the wrapper's
 * cgroup and unit, in a process group of its own, which gets the terminal when the wrapper had it. Signals the
 * wrapper gets go to that group; when the wrapper dies, a guardian sends the group SIGTERM, then SIGKILL after 10 s.
 * Its own errors exit 125. */

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

typedef unsigned short WCHAR;  /* the header's inline helpers use Windows' type; this program uses none of them */
#include "wex_session0.h"

#define SYSRUN_CONF       "/etc/wineexplorer/sysrun.conf"
#define DEFAULT_ROOT      "/var/lib/wineexplorer/machine"
#define DEFAULT_ACCOUNT   "wexsys"
#define DEFAULT_WINE      "/usr/local/bin/wine"
#define DEFAULT_PATH      "/usr/local/bin:/usr/bin:/bin"
#define KILL_GRACE        10
#define MAX_VARS          64

static void die( const char *fmt, const char *arg )
{
    fprintf( stderr, "wex-s0-run: " );
    fprintf( stderr, fmt, arg );
    fprintf( stderr, "\n" );
    exit( 125 );
}

static void usage(void)
{
    fprintf( stderr, "usage: wex-s0-run [--cwd DIR] [--home DIR] [--prefix DIR] [--wine PATH] [--path PATH] "
             "[VAR=VALUE...] PROGRAM [ARGS...]\n"
             "       wex-s0-run --unix [OPTIONS] [VAR=VALUE...] COMMAND [ARGS...]\n"
             "       wex-s0-run --server-control -k|-w [OPTIONS]\n" );
    exit( 125 );
}

/* one key's value from sysrun.conf ("key=value" lines); exactly one line, else not set */
static int conf_get( const char *key, char *value, size_t size )
{
    char line[1024];
    size_t len = strlen( key );
    int found = 0;
    FILE *f = fopen( SYSRUN_CONF, "r" );

    if (!f) return 0;
    while (fgets( line, sizeof(line), f ))
    {
        char *end;
        if (strncmp( line, key, len ) || line[len] != '=') continue;
        if (found++) break;
        if ((end = strpbrk( line + len + 1, "\r\n" ))) *end = 0;
        snprintf( value, size, "%s", line + len + 1 );
    }
    fclose( f );
    return found == 1 && value[0];
}

/* a binary root runs as another account: root-owned, not writable by group or others */
static void check_binary( const char *path )
{
    struct stat st;

    if (path[0] != '/') die( "%s: an absolute path is needed", path );
    if (stat( path, &st ) == -1) die( "%s: not found", path );
    if (!S_ISREG( st.st_mode ) || st.st_uid != 0 || (st.st_mode & (S_IWGRP | S_IWOTH)))
        die( "%s: not a root-owned file that only root can write", path );
}

/* root's launch capability from session 0's server; the descriptor, or exits */
static int get_capability( const char *socket_path, int multi_use )
{
    struct wex_session0_request req;
    struct wex_session0_reply reply;
    struct sockaddr_un addr;
    char cmsg_buffer[CMSG_SPACE( sizeof(int) )];
    struct iovec vec = { &reply, sizeof(reply) };
    struct msghdr msg;
    struct cmsghdr *cmsg;
    int sock, fd = -1;
    ssize_t n;

    if (strlen( socket_path ) >= sizeof(addr.sun_path)) die( "%s: socket path too long", socket_path );
    memset( &addr, 0, sizeof(addr) );
    addr.sun_family = AF_UNIX;
    strcpy( addr.sun_path, socket_path );
    if ((sock = socket( AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0 )) == -1 ||
        connect( sock, (struct sockaddr *)&addr, sizeof(addr) ) == -1)
        die( "session 0 does not answer on %s", socket_path );

    memset( &req, 0, sizeof(req) );
    req.magic = WEX_SESSION0_MAGIC;
    req.version = WEX_SESSION0_VERSION;
    req.desc_size = 0;
    req.type = WEX_SESSION0_ROOT_LAUNCH;
    req.launch_use = multi_use ? WEX_LAUNCH_MULTI_USE : WEX_LAUNCH_ONE_USE;
    if (send( sock, &req, sizeof(req), MSG_NOSIGNAL ) != sizeof(req)) die( "cannot ask session 0 on %s", socket_path );

    memset( &msg, 0, sizeof(msg) );
    msg.msg_iov = &vec;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsg_buffer;
    msg.msg_controllen = sizeof(cmsg_buffer);
    n = recvmsg( sock, &msg, MSG_CMSG_CLOEXEC );
    close( sock );
    for (cmsg = CMSG_FIRSTHDR( &msg ); n > 0 && cmsg; cmsg = CMSG_NXTHDR( &msg, cmsg ))
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS &&
            cmsg->cmsg_len == CMSG_LEN( sizeof(int) ))
            memcpy( &fd, CMSG_DATA( cmsg ), sizeof(int) );
    if (n != sizeof(reply) || reply.magic != WEX_SESSION0_MAGIC)
    {
        if (fd != -1) close( fd );
        die( "no answer from session 0 on %s", socket_path );
    }
    if (reply.status || fd == -1)
    {
        char status[16];
        if (fd != -1) close( fd );
        snprintf( status, sizeof(status), "%08x", reply.status );
        die( "session 0 refused the launch (status %s)", status );
    }
    return fd;
}

static pid_t payload_group;
static int forwarded;

static void forward_signal( int sig )
{
    if (payload_group > 0) kill( -payload_group, sig );
    forwarded = sig;
}

/* the guardian: when the wrapper dies (killed, so it cannot forward), the payload's group gets SIGTERM, then
 * SIGKILL after KILL_GRACE seconds. The wrapper kills it once the payload ended. */
static pid_t start_guardian( pid_t group )
{
    pid_t wrapper = getpid(), pid = fork();
    sigset_t set;
    int sig;

    if (pid) return pid;
    sigemptyset( &set );
    sigaddset( &set, SIGUSR1 );
    sigprocmask( SIG_BLOCK, &set, NULL );
    prctl( PR_SET_PDEATHSIG, SIGUSR1 );
    if (getppid() != wrapper) raise( SIGUSR1 );  /* the wrapper died before the line above */
    sigwait( &set, &sig );
    kill( -group, SIGTERM );
    sleep( KILL_GRACE );
    kill( -group, SIGKILL );
    _exit( 0 );
}

int main( int argc, char **argv )
{
    const char *cwd = "/", *home = NULL, *wine = DEFAULT_WINE, *wineserver = NULL, *path = DEFAULT_PATH;
    const char *vars[MAX_VARS], *control = NULL;
    char prefix[PATH_MAX], account[64], socket_path[256], capbuf[16], server_bin[PATH_MAX];
    char *envp[MAX_VARS + 8], **args;
    int nvars = 0, nenv = 0, unix_mode = 0, cap = -1, status, i, prog, tty = -1;
    struct passwd *pw;
    struct sigaction sa;
    pid_t pid, guardian;

    if (getuid() != 0 || geteuid() != 0)
    {
        errno = EPERM;
        perror( "wex-s0-run: root only" );
        return 126;
    }
    if (!conf_get( "machine_root", prefix, sizeof(prefix) )) snprintf( prefix, sizeof(prefix), "%s", DEFAULT_ROOT );

    for (i = 1; i < argc; i++)
    {
        const char *a = argv[i];
        if (!strcmp( a, "--cwd" ) && i + 1 < argc) cwd = argv[++i];
        else if (!strcmp( a, "--home" ) && i + 1 < argc) home = argv[++i];
        else if (!strcmp( a, "--prefix" ) && i + 1 < argc) snprintf( prefix, sizeof(prefix), "%s", argv[++i] );
        else if (!strcmp( a, "--wine" ) && i + 1 < argc) wine = argv[++i];
        else if (!strcmp( a, "--wineserver" ) && i + 1 < argc) wineserver = argv[++i];
        else if (!strcmp( a, "--path" ) && i + 1 < argc) path = argv[++i];
        else if (!strcmp( a, "--unix" )) unix_mode = 1;
        else if (!strcmp( a, "--server-control" ) && i + 1 < argc &&
                 (!strcmp( argv[i + 1], "-k" ) || !strcmp( argv[i + 1], "-w" ))) control = argv[++i];
        else if (!strcmp( a, "--" )) { i++; break; }
        else if (a[0] == '-' && a[1] == '-') usage();
        else break;
    }
    for (; i < argc && strchr( argv[i], '=' ) && argv[i][0] != '='; i++)
    {
        if (nvars == MAX_VARS) die( "%s", "too many VAR=VALUE arguments" );
        vars[nvars++] = argv[i];
    }
    if (control ? i != argc : i == argc) usage();
    prog = i;  /* the program and its arguments: argv[prog..] (i is reused below) */
    if (prefix[0] != '/') die( "%s: the prefix must be an absolute path", prefix );
    if (!home) home = prefix;

    if (!conf_get( "session0_user", account, sizeof(account) )) snprintf( account, sizeof(account), "%s", DEFAULT_ACCOUNT );
    if (!(pw = getpwnam( account ))) die( "session 0's account %s does not exist", account );
    if (!pw->pw_uid) die( "%s", "session 0's account is root" );

    if (control)
    {
        if (!wineserver)
        {
            /* next to the wine binary: a build tree's server/wineserver, or an installed wineserver */
            const char *slash = strrchr( wine, '/' );
            int dir = slash ? (int)(slash - wine) : 0;
            struct stat st;
            snprintf( server_bin, sizeof(server_bin), "%.*s/server/wineserver", dir, wine );
            if (stat( server_bin, &st ) == -1) snprintf( server_bin, sizeof(server_bin), "%.*s/wineserver", dir, wine );
            wineserver = server_bin;
        }
        check_binary( wineserver );
    }
    else
    {
        if (!conf_get( "session0_socket", socket_path, sizeof(socket_path) ) || socket_path[0] != '/')
            die( "%s", "no session0_socket in " SYSRUN_CONF );
        if (!unix_mode) check_binary( wine );
        cap = get_capability( socket_path, unix_mode );
    }

    /* the environment, env -i's */
    if (asprintf( &envp[nenv++], "WINEPREFIX=%s", prefix ) == -1 || asprintf( &envp[nenv++], "HOME=%s", home ) == -1 ||
        asprintf( &envp[nenv++], "PATH=%s", path ) == -1 || asprintf( &envp[nenv++], "USER=%s", account ) == -1 ||
        asprintf( &envp[nenv++], "LOGNAME=%s", account ) == -1)
        die( "%s", "out of memory" );
    for (i = 0; i < nvars; i++)
    {
        /* as env: a later VAR=VALUE replaces an earlier one of the same name, the fixed ones included */
        size_t len = strchr( vars[i], '=' ) - vars[i] + 1;
        int j;
        for (j = 0; j < nenv; j++) if (!strncmp( envp[j], vars[i], len )) break;
        envp[j == nenv ? nenv++ : j] = (char *)vars[i];
    }
    if (cap != -1)
    {
        snprintf( capbuf, sizeof(capbuf), "%d", cap );
        if (asprintf( &envp[nenv++], "WINE_S0_LAUNCH_FD=%s", capbuf ) == -1) die( "%s", "out of memory" );
    }
    envp[nenv] = NULL;

    /* the program's argv */
    if (!(args = calloc( argc + 3, sizeof(*args) ))) die( "%s", "out of memory" );
    {
        int n = 0, first = prog;
        if (control) { args[n++] = (char *)wineserver; args[n++] = (char *)control; }
        else
        {
            if (!unix_mode) args[n++] = (char *)wine;
            for (; first < argc; first++) args[n++] = argv[first];
        }
        args[n] = NULL;
    }

    if (isatty( 0 ) && tcgetpgrp( 0 ) == getpgrp()) tty = 0;  /* the wrapper has the terminal: the payload gets it */

    memset( &sa, 0, sizeof(sa) );
    sa.sa_handler = forward_signal;
    sigemptyset( &sa.sa_mask );
    sigaction( SIGINT, &sa, NULL );
    sigaction( SIGTERM, &sa, NULL );
    sigaction( SIGHUP, &sa, NULL );
    sigaction( SIGQUIT, &sa, NULL );
    signal( SIGTTOU, SIG_IGN );

    if (!(pid = fork()))
    {
        setpgid( 0, 0 );
        if (tty != -1) tcsetpgrp( tty, getpid() );
        signal( SIGINT, SIG_DFL );
        signal( SIGTERM, SIG_DFL );
        signal( SIGHUP, SIG_DFL );
        signal( SIGQUIT, SIG_DFL );
        signal( SIGTTOU, SIG_DFL );
        if (initgroups( pw->pw_name, pw->pw_gid ) == -1 || setgid( pw->pw_gid ) == -1 || setuid( pw->pw_uid ) == -1 ||
            setuid( 0 ) != -1)
        {
            perror( "wex-s0-run: cannot become session 0's account" );
            _exit( 125 );
        }
        /* R4: nothing the payload runs gains privileges (setuid or setgid tools, file capabilities), from a shell or
         * script as from a unit with NoNewPrivileges= */
        if (prctl( PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0 ) == -1)
        {
            perror( "wex-s0-run: PR_SET_NO_NEW_PRIVS" );
            _exit( 125 );
        }
        if (chdir( cwd ) == -1)
        {
            perror( "wex-s0-run: --cwd" );
            _exit( 125 );
        }
        if (cap != -1) fcntl( cap, F_SETFD, 0 );  /* inherited by the program (and, with --unix, its tree) */
        environ = envp;
        if (unix_mode) execvp( args[0], args );
        else execv( args[0], args );
        fprintf( stderr, "wex-s0-run: %s: %s\n", args[0], strerror( errno ));
        _exit( errno == ENOENT ? 127 : 126 );
    }
    if (pid == -1) die( "%s", "cannot fork" );
    setpgid( pid, pid );
    payload_group = pid;
    if (forwarded) kill( -pid, forwarded );  /* a signal that came before the group existed */
    if (cap != -1) close( cap );
    guardian = start_guardian( pid );

    while (waitpid( pid, &status, 0 ) == -1)
        if (errno != EINTR) die( "%s", "lost the program" );
    if (guardian > 0)
    {
        kill( guardian, SIGKILL );
        waitpid( guardian, NULL, 0 );
    }
    if (tty != -1) tcsetpgrp( tty, getpgrp() );
    if (WIFEXITED( status )) return WEXITSTATUS( status );
    if (WIFSIGNALED( status )) return 128 + WTERMSIG( status );
    return 125;
}
