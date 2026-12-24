/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * One request to wex-bkrp, the helper that speaks to the domain controller (docs/DPAPI_SECRETS.md 4.9.6).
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

/* The caller ignores SIGPIPE: a helper that ends early must not end it. */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "bkrp.h"

#ifndef BKRP_HELPER
#define BKRP_HELPER "/usr/local/libexec/wineexplorer/wex-bkrp"
#endif

#define HEAD 16

static unsigned int now_ms(void)
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1000u + ts.tv_nsec / 1000000;
}

static uint32_t get_u32( const uint8_t *p )
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put_u32( uint8_t *p, uint32_t val )
{
    p[0] = val; p[1] = val >> 8; p[2] = val >> 16; p[3] = val >> 24;
}

static void __attribute__((noreturn)) run_helper( int in, int out, const char *ccache, pid_t parent, int quiet )
{
    char *argv[] = { "python3", "-I", BKRP_HELPER, NULL };
    char *env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "LANG=C", NULL, NULL };
    char var[300];
    sigset_t none;
    int null;

    /* it survives the exec, and Python's own start-up is covered too (I3) */
    prctl( PR_SET_PDEATHSIG, SIGKILL );
    if (getppid() != parent) _exit( 127 );
    if (ccache && snprintf( var, sizeof(var), "KRB5CCNAME=%s", ccache ) < (int)sizeof(var)) env[2] = var;
    /* (a program that logs people on may have closed its standard descriptors: then the pipes have these numbers) */
    if ((in = fcntl( in, F_DUPFD, 3 )) == -1 || (out = fcntl( out, F_DUPFD, 3 )) == -1) _exit( 127 );
    if (quiet && ((null = open( "/dev/null", O_WRONLY )) == -1 || dup2( null, 2 ) == -1)) _exit( 127 );
    if (dup2( in, 0 ) == -1 || dup2( out, 1 ) == -1 || close_range( 3, ~0u, 0 ) || chdir( "/" )) _exit( 127 );
    /* its alarm has to reach it, whatever the program around the module has blocked */
    sigemptyset( &none );
    sigprocmask( SIG_SETMASK, &none, NULL );
    signal( SIGPIPE, SIG_DFL );
    signal( SIGALRM, SIG_DFL );
    execve( "/usr/bin/python3", argv, env );
    _exit( 127 );
}

/* REQUEST has HEAD free bytes in front. The answer's data in OUT, at most MAX bytes */
static int call( uint32_t op, const char *ccache, uint8_t *request, size_t size, uint8_t *out, size_t max, size_t *out_len, unsigned int timeout_ms,
                 int quiet )
{
    uint8_t answer[HEAD + BKRP_WRAPPED_MAX + 1];
    unsigned int start = now_ms(), used;
    int to[2], from[2], status = BKRP_UNREACHABLE;
    size_t len = 0;
    ssize_t got;
    pid_t pid, parent = getpid();

    memcpy( request, "WXBK", 4 );
    put_u32( request + 4, 1 );
    put_u32( request + 8, op );
    put_u32( request + 12, size );
    if (pipe2( to, O_CLOEXEC )) return status;
    if (pipe2( from, O_CLOEXEC ))
    {
        close( to[0] ); close( to[1] );
        return status;
    }
    if (!(pid = fork())) run_helper( to[0], from[1], ccache, parent, quiet );
    close( to[0] );
    close( from[1] );
    /* less than a pipe holds, so this never waits */
    if (pid > 0 && write( to[1], request, HEAD + size ) == (ssize_t)(HEAD + size))
    {
        close( to[1] );
        to[1] = -1;
        while (len < sizeof(answer) && (used = now_ms() - start) < timeout_ms)
        {
            struct pollfd pfd = { .fd = from[0], .events = POLLIN };

            if ((got = poll( &pfd, 1, timeout_ms - used )) == -1 && errno == EINTR) continue;
            if (got <= 0) break;
            if ((got = read( from[0], answer + len, sizeof(answer) - len )) == -1 && errno == EINTR) continue;
            if (got <= 0)
            {
                if (!got && len >= HEAD && !memcmp( answer, "WXBK", 4 ) && get_u32( answer + 4 ) == 1 && get_u32( answer + 12 ) == len - HEAD)
                    status = get_u32( answer + 8 );
                break;
            }
            len += got;
        }
    }
    if (to[1] != -1) close( to[1] );
    close( from[0] );
    if (pid > 0)
    {
        kill( pid, SIGKILL );  /* it has answered, or its time is over */
        while (waitpid( pid, NULL, 0 ) == -1 && errno == EINTR) ;
    }
    if (status == BKRP_OK)
    {
        if (len - HEAD > max) status = BKRP_FAILED;
        else memcpy( out, answer + HEAD, *out_len = len - HEAD );
    }
    else if (status < 0 || status > BKRP_FAILED) status = BKRP_FAILED;
    explicit_bzero( answer, sizeof(answer) );
    return status;
}

int bkrp_wrap( uint32_t format, const void *cert, size_t cert_len, const void *sid, size_t sid_len, const uint8_t secret[32],
               uint8_t *out, size_t *out_len, unsigned int timeout_ms )
{
    uint8_t request[HEAD + 12 + BKRP_CERTIFICATE_MAX + 68 + 32], *p = request + HEAD;
    int status;

    if (cert_len > BKRP_CERTIFICATE_MAX || sid_len > 68) return BKRP_BAD_REQUEST;
    put_u32( p, format );
    put_u32( p + 4, cert_len );
    memcpy( p + 8, cert, cert_len );
    p += 8 + cert_len;
    put_u32( p, sid_len );
    memcpy( p + 4, sid, sid_len );
    p += 4 + sid_len;
    memcpy( p, secret, 32 );
    status = call( 2, NULL, request, p + 32 - (request + HEAD), out, BKRP_WRAPPED_MAX, out_len, timeout_ms, 0 );
    explicit_bzero( request, sizeof(request) );
    return status;
}

int bkrp_restore( const char *ccache, const void *wrapped, size_t len, uint8_t secret[32], unsigned int timeout_ms, int quiet )
{
    uint8_t request[HEAD + BKRP_WRAPPED_MAX];
    size_t got = 0;
    int status;

    if (len > BKRP_WRAPPED_MAX) return BKRP_BAD_REQUEST;
    memcpy( request + HEAD, wrapped, len );
    status = call( 3, ccache, request, len, secret, 32, &got, timeout_ms, quiet );
    if (status == BKRP_OK && got != 32) status = BKRP_FAILED;
    if (status != BKRP_OK) explicit_bzero( secret, 32 );
    return status;
}
