/*
 * WineExplorer host integration: a Linux program that wexhost runs and talks to
 *
 * passwd, wex-protect-blank and polkit's helper get a password on their standard input. The pipes are close-on-exec from the
 * start, or a program that another thread starts meanwhile would inherit them; a signal ends no wait; a program that hangs is
 * ended, and always waited for.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#if 0
#pragma makedep unix
#endif

#ifndef WEX_PASSWORD_TEST   /* scripts/password-exchange-test.c includes this file without Wine */
#include "config.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "child.h"

extern char **environ;

static long long now_ms( void )
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static void close_pipe( int fd[2] )
{
    if (fd[0] >= 0) close( fd[0] );
    if (fd[1] >= 0) close( fd[1] );
}

/* Starts the program PATH. pipes: CHILD_*, the others of its standard files are ours. env NULL: our environment. A program
 * that cannot be started has the exit code 127. */
int child_start( struct child *child, const char *path, const char *const argv[], const char *const env[], unsigned int pipes )
{
    int in[2] = { -1, -1 }, out[2] = { -1, -1 };

    child->pid = -1;
    if (((pipes & CHILD_IN) && pipe2( in, O_CLOEXEC )) || ((pipes & (CHILD_OUT | CHILD_ERR)) && pipe2( out, O_CLOEXEC )) ||
        (child->pid = fork()) < 0)
    {
        close_pipe( in );
        close_pipe( out );
        return 0;
    }
    if (!child->pid)
    {
        if (pipes & CHILD_IN) dup2( in[0], 0 );
        if (pipes & CHILD_OUT) dup2( out[1], 1 );
        if (pipes & CHILD_ERR) dup2( out[1], 2 );
        signal( SIGPIPE, SIG_DFL );
        execve( path, (char *const *)argv, env ? (char *const *)env : environ );
        _exit( 127 );
    }
    if (in[0] >= 0) close( in[0] );
    if (out[1] >= 0) close( out[1] );
    child->in = in[1];
    child->out = out[0];
    return 1;
}

static int write_all( int fd, const char *data, size_t len )
{
    while (len)
    {
        ssize_t n = write( fd, data, len );

        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        data += n;
        len -= n;
    }
    return 1;
}

int child_write_line( struct child *child, const char *text )
{
    return write_all( child->in, text, strlen( text ) ) && write_all( child->in, "\n", 1 );
}

/* What it says: the number of bytes, 0 when it has ended (or closed its output), -1 when it says nothing for TIMEOUT ms */
int child_read( struct child *child, char *buffer, size_t size, int timeout )
{
    struct pollfd pfd = { child->out, POLLIN, 0 };
    long long left, end = now_ms() + timeout;
    ssize_t n;
    int ready;

    for (;;)
    {
        if ((left = end - now_ms()) < 0) left = 0;
        if ((ready = poll( &pfd, 1, left )) < 0 && errno == EINTR) continue;
        if (ready <= 0) return -1;
        if ((n = read( child->out, buffer, size )) < 0 && errno == EINTR) continue;
        return n > 0 ? n : 0;
    }
}

/* Closes the pipes and waits until it has ended; after TIMEOUT ms it is killed. TRUE when its exit is known (*status, as from
 * waitpid): not for one that another part of the process has reaped, or that cannot be killed because it runs as root. */
int child_finish( struct child *child, int timeout, int *status )
{
    long long end = now_ms() + timeout;
    pid_t pid = child->pid;
    int killed = 0;

    if (child->in >= 0) close( child->in );
    if (child->out >= 0) close( child->out );
    child->in = child->out = child->pid = -1;
    *status = 0;
    for (;;)
    {
        pid_t ret = waitpid( pid, status, killed ? 0 : WNOHANG );

        if (ret == pid) return 1;
        if (ret < 0 && errno != EINTR) return 0;
        if (ret || killed) continue;
        if (now_ms() >= end)
        {
            if (kill( pid, SIGKILL )) return 0;
            killed = 1;
            continue;
        }
        poll( NULL, 0, 10 );
    }
}
