/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Is an account logged on automatically? lightdm itself is asked (docs/DPAPI_SECRETS.md 4.11).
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/* "lightdm --show-config" prints the merged settings:
 *
 *    [Seat:*]
 * B  user-session=wine-explorer
 * D  autologin-user=alice
 *
 * Sources:
 * B  /etc/lightdm/lightdm.conf.d/50-wineexplorer.conf
 * D  /etc/lightdm/lightdm.conf
 *
 * A file that it cannot read, or skips because of one bad line, gives a line of another form, with status 0. */

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "lightdm.h"

#define NOBODY 65534

const char lightdm_missing[] = "there is no lightdm";

static int starts( const char *line, size_t len, const char *start )
{
    return len >= strlen( start ) && !memcmp( line, start, strlen( start ) );
}

static int is( const char *str, size_t len, const char *other )
{
    return len == strlen( other ) && !memcmp( str, other, len );
}

/* "X  ", the letters of the source; the length, or 0 */
static size_t source_mark( const char *line, size_t len )
{
    size_t i = 0;

    while (i < len && line[i] >= 'A' && line[i] <= 'Z') i++;
    return i && i + 2 < len && line[i] == ' ' && line[i + 1] == ' ' ? i + 2 : 0;
}

enum protect_automatic lightdm_parse( const char *output, size_t len, const char *user, const char **why )
{
    enum protect_automatic ret = PROTECT_AUTOMATIC_NO;
    int seat = 0, section = 0, sources = 0;
    const char *line, *next, *eq;
    size_t n, mark, key;

    *why = "its output is not complete";
    if (!len || output[len - 1] != '\n' || memchr( output, 0, len )) return PROTECT_AUTOMATIC_UNKNOWN;
    for (line = output; line < output + len; line = next)
    {
        next = (const char *)memchr( line, '\n', output + len - line ) + 1;
        n = next - line - 1;
        if (!n) continue;
        if (is( line, n, "Sources:" ))
        {
            sources = 1;
            continue;
        }
        mark = source_mark( line, n );
        if (sources)
        {
            if (mark && line[mark] == '/') continue;
        }
        else if (starts( line, n, "   [" ) && n > 5 && line[n - 1] == ']')
        {
            section = 1;
            seat = starts( line + 4, n - 4, "Seat:" ) || is( line + 4, n - 5, "SeatDefaults" );
            continue;
        }
        else if (section && mark && line[mark] != '=' && (eq = memchr( line + mark, '=', n - mark )))
        {
            key = eq - line - mark;
            eq++;
            if (seat && is( line + mark, key, "autologin-user" ) && is( eq, n - (eq - line), user ))
                ret = PROTECT_AUTOMATIC_YES;    /* also when a more specific section empties it again: on purpose */
            if (seat && is( line + mark, key, "pam-autologin-service" ) && !is( eq, n - (eq - line), "lightdm-autologin" ))
            {
                *why = "automatic logons use another PAM service";
                return PROTECT_AUTOMATIC_UNKNOWN;
            }
            continue;
        }
        *why = "a line of its output is not understood (a file that it could not read?)";
        return PROTECT_AUTOMATIC_UNKNOWN;
    }
    if (!sources) return PROTECT_AUTOMATIC_UNKNOWN;
    *why = NULL;
    return ret;
}

static unsigned int now_ms(void)
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1000u + ts.tv_nsec / 1000000;
}

/* After the fork: nothing but system calls, and every way out ends the process. The caller may be lightdm's session child or
 * sshd's monitor, and the user's password is in this memory until the exec */
static void __attribute__((noreturn)) run_program( const char *program, int out, pid_t parent )
{
    char *const argv[] = { (char *)program, (char *)"--show-config", NULL }, *const env[] = { NULL };
    struct sigaction dfl = { .sa_handler = SIG_DFL };
    sigset_t none;
    int i, null;

    setpgid( 0, 0 );
    for (i = 1; i < NSIG; i++) sigaction( i, &dfl, NULL );
    sigemptyset( &none );
    sigprocmask( SIG_SETMASK, &none, NULL );
    if ((null = open( "/dev/null", O_RDWR )) == -1) _exit( 126 );
    /* both above 2 first: any of the three may be free or in use */
    if (out < 3 && (out = fcntl( out, F_DUPFD, 3 )) == -1) _exit( 126 );
    if (null < 3 && (null = fcntl( null, F_DUPFD, 3 )) == -1) _exit( 126 );
    if (dup2( null, 0 ) == -1 || dup2( out, 1 ) == -1 || dup2( out, 2 ) == -1) _exit( 126 );
    if (syscall( SYS_close_range, 3, ~0u, 0 ) || chdir( "/" )) _exit( 126 );
    if (setgroups( 0, NULL ) || setresgid( NOBODY, NOBODY, NOBODY ) || setresuid( NOBODY, NOBODY, NOBODY ) ||
        getuid() != NOBODY || geteuid() != NOBODY || setuid( 0 ) != -1 || prctl( PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0 ))
        _exit( 126 );
    prctl( PR_SET_PDEATHSIG, SIGKILL );  /* the kernel forgets it when the uid changes */
    if (getppid() != parent) _exit( 126 );
    execve( program, argv, env );
    _exit( 127 );
}

enum protect_automatic lightdm_ask( const char *program, const char *user, unsigned int deadline_ms, const char **why )
{
    enum protect_automatic ret = PROTECT_AUTOMATIC_UNKNOWN;
    struct sigaction dfl = { .sa_handler = SIG_DFL }, old;
    unsigned int start = now_ms(), used;
    int fds[2], status = -1, got, done = 0, ended = 0;
    pid_t pid, parent = getpid();
    struct pollfd pfd;
    size_t len = 0;
    ssize_t n;
    char *buf;

    *why = lightdm_missing;
    if (access( program, F_OK ) && errno == ENOENT) return ret;
    *why = "it cannot be started";
    if (!(buf = malloc( LIGHTDM_OUTPUT_MAX + 1 ))) return ret;
    if (pipe2( fds, O_CLOEXEC ))
    {
        free( buf );
        return ret;
    }
    sigaction( SIGCHLD, &dfl, &old );  /* as in run_job: the caller's handler must not see it */
    if (!(pid = fork())) run_program( program, fds[1], parent );
    close( fds[1] );
    if (pid > 0)
    {
        *why = "it did not answer in time";
        pfd.fd = fds[0];
        pfd.events = POLLIN;
        while (!done)
        {
            if ((used = now_ms() - start) >= deadline_ms) break;
            if ((got = poll( &pfd, 1, deadline_ms - used )) == -1 && errno == EINTR) continue;
            if (got <= 0) break;
            if ((n = read( fds[0], buf + len, LIGHTDM_OUTPUT_MAX + 1 - len )) == -1 && errno == EINTR) continue;
            if (n > 0) len += n;
            done = !n;
            if (n == -1 || len > LIGHTDM_OUTPUT_MAX)
            {
                *why = "its output is too long, or cannot be read";
                break;
            }
        }
        /* it has closed its output; its end follows at once, or it is ended */
        if (done && (pfd.fd = syscall( SYS_pidfd_open, pid, 0 )) != -1)
        {
            do used = now_ms() - start;
            while ((got = poll( &pfd, 1, used < deadline_ms ? deadline_ms - used : 0 )) == -1 && errno == EINTR);
            ended = got == 1;
            close( pfd.fd );
        }
        if (!ended)
        {
            kill( -pid, SIGKILL );
            kill( pid, SIGKILL );  /* before it had its group */
        }
        while ((n = waitpid( pid, &status, 0 )) == -1 && errno == EINTR) ;
        if (ended && n == pid)
        {
            if (WIFEXITED( status ) && !WEXITSTATUS( status )) ret = lightdm_parse( buf, len, user, why );
            else *why = "it failed";
        }
    }
    sigaction( SIGCHLD, &old, NULL );
    close( fds[0] );
    free( buf );
    return ret;
}
