/*
 * The password of the user who is logged on, changed as that user (docs/LOCAL_USERS_DESIGN.md, "The own password").
 *
 * passwd(1) does the change: it runs PAM's service "passwd", whose modules get the old and the new password together
 * (pam_unix writes the new one, a module that keeps secrets under the password seals them again), and it is the
 * program of the system that may write the password file for a user who knows the old password. PAM in this process
 * could check the old password, but not write the new one, and AccountsService's SetPassword is a reset: it takes a hash
 * and no old password.
 *
 * passwd asks on its standard output and error and reads its standard input; both are pipes here, never a file or an
 * argument. No password is logged, and the callers clear theirs.
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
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

#if 0
#pragma makedep unix
#endif

#ifndef WEX_PASSWORD_TEST   /* scripts/password-exchange-test.c includes this file without Wine, and with a stand-in for passwd */
#include "config.h"
#define PASSWD_PROGRAM "/usr/bin/passwd"
#define PASSWD_WAIT_MS 120000   /* for one answer: a domain controller, a module that seals secrets */
#endif

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

enum password_result
{
    PASSWORD_DONE,       /* changed; or, when it was only to be checked, right */
    PASSWORD_WRONG,      /* the old password is not the user's */
    PASSWORD_REFUSED,    /* the new one is not taken; message says why, when PAM said it */
    PASSWORD_NO_SERVICE, /* no passwd on this system, or it did not answer */
    PASSWORD_UNCERTAIN   /* passwd was killed or stopped answering after both new passwords were sent */
};

enum prompt { PROMPT_NONE, PROMPT_OLD, PROMPT_NEW };

/* A prompt is output that ends with a colon and no line end: "Current password: ", "New password: ", "Retype new
 * password: ", and winbind's "(current) NT password: " and "Enter new NT password: ". The lines that name the program
 * ("passwd: ...") have no "password" before their colon. */
static enum prompt find_prompt( const char *text )
{
    char lower[512];
    size_t i, len = strlen( text );

    while (len && text[len - 1] == ' ') len--;
    if (!len || len >= sizeof(lower) || text[len - 1] != ':') return PROMPT_NONE;
    for (i = 0; i < len; i++) lower[i] = tolower( (unsigned char)text[i] );
    lower[len] = 0;
    if (!strstr( lower, "password" )) return PROMPT_NONE;
    return strstr( lower, "new" ) ? PROMPT_NEW : PROMPT_OLD;
}

/* keeps the last line that says something to the user: PAM's "You must choose a longer password.", not the program's own
 * lines ("passwd: password unchanged") nor pam_unix's greeting */
static void note_line( const char *line, char *message, size_t size )
{
    while (*line == ' ' || *line == '\r') line++;
    if (!*line || !strncmp( line, "passwd:", 7 ) || !strncmp( line, "Changing password", 17 ) ||
        !strncmp( line, "Authentication failure", 22 )) return;
    snprintf( message, size, "%s", line );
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

static int answer( int fd, const char *password )
{
    return write_all( fd, password, strlen( password ) ) && write_all( fd, "\n", 1 );
}

/* Changes the caller's password from old_password to new_password. new_password NULL: only finds out whether
 * old_password is right, by leaving passwd when it asks for the new one. An account without a password is asked for no old
 * one; old_password is then empty. */
static enum password_result exchange_password( const char *old_password, const char *new_password, char *message, size_t size )
{
    static const char *const environment[] = { "LC_ALL=C", "PATH=/usr/bin:/bin", NULL };   /* the prompts in English */
    int to_child[2], from_child[2], old_sent = 0, new_sent = 0, accepted = 0, hung = 0, done = 0, status = 0;
    char text[1024];
    size_t len = 0;
    pid_t pid;

    message[0] = 0;
    if (strpbrk( old_password, "\r\n" ) || (new_password && strpbrk( new_password, "\r\n" ))) return PASSWORD_REFUSED;
    if (access( PASSWD_PROGRAM, X_OK ) || pipe2( to_child, O_CLOEXEC )) return PASSWORD_NO_SERVICE;
    if (pipe2( from_child, O_CLOEXEC ))
    {
        close( to_child[0] );
        close( to_child[1] );
        return PASSWORD_NO_SERVICE;
    }
    if (!(pid = fork()))
    {
        dup2( to_child[0], 0 );
        dup2( from_child[1], 1 );
        dup2( from_child[1], 2 );
        signal( SIGPIPE, SIG_DFL );
        execle( PASSWD_PROGRAM, "passwd", (char *)NULL, (char *const *)environment );
        _exit( 127 );
    }
    close( to_child[0] );
    close( from_child[1] );

    while (pid > 0 && !done)
    {
        struct pollfd pfd = { from_child[0], POLLIN, 0 };
        int ready = poll( &pfd, 1, PASSWD_WAIT_MS );
        enum prompt prompt;
        ssize_t n;
        char *end;

        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) { hung = 1; break; }
        n = read( from_child[0], text + len, sizeof(text) - 1 - len );
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;   /* it has ended */
        len += n;
        text[len] = 0;
        while ((end = strchr( text, '\n' )))
        {
            *end++ = 0;
            note_line( text, message, size );
            len -= end - text;
            memmove( text, end, len + 1 );
        }

        if ((prompt = find_prompt( text )) == PROMPT_NONE)
        {
            if (len == sizeof(text) - 1) len = 0;   /* no line of passwd is that long */
            continue;
        }
        if (prompt == PROMPT_OLD)
        {
            /* asked for it again: the first answer was not right */
            if (old_sent) { done = 1; break; }
            old_sent = 1;
            message[0] = 0;
            if (!answer( to_child[1], old_password )) done = 1;
        }
        else
        {
            /* never a new password without the old one: that would be a reset, and lose what the old one protects */
            if (!old_sent) { done = 1; break; }
            accepted = 1;
            if (!new_password) { done = 1; break; }
            /* new, new again; a third time means that this one was refused, and message says why */
            if (new_sent == 2) { done = 1; break; }
            message[0] = 0;
            if (!answer( to_child[1], new_password )) { done = 1; break; }
            new_sent++;
        }
        len = 0;
        text[0] = 0;
    }

    /* without its input passwd gives up and changes nothing more */
    close( to_child[1] );
    close( from_child[0] );
    if (pid > 0)
    {
        if (hung) kill( pid, SIGKILL );
        while (waitpid( pid, &status, 0 ) < 0 && errno == EINTR) ;
    }

    if (pid <= 0 || (WIFEXITED(status) && WEXITSTATUS(status) == 127)) return PASSWORD_NO_SERVICE;
    if (accepted && new_password && new_sent == 2 && !done && (hung || WIFSIGNALED(status)))
        return PASSWORD_UNCERTAIN;
    if (hung) return PASSWORD_NO_SERVICE;
    if (accepted)
    {
        if (!new_password) return PASSWORD_DONE;
        return !done && new_sent == 2 && WIFEXITED(status) && !WEXITSTATUS(status) ? PASSWORD_DONE : PASSWORD_REFUSED;
    }
    /* a reason other than the password, such as a password that is too young to be changed */
    if (message[0]) return PASSWORD_REFUSED;
    return old_sent ? PASSWORD_WRONG : PASSWORD_NO_SERVICE;
}

#ifndef WEX_PASSWORD_TEST

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include "wine/debug.h"
#include "wexhost_unix.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

NTSTATUS password_change( void *args )
{
    struct password_change_params *params = args;
    enum password_result result;

    params->old_password[sizeof(params->old_password) - 1] = 0;
    params->new_password[sizeof(params->new_password) - 1] = 0;
    result = exchange_password( params->old_password, params->check_only ? NULL : params->new_password,
                                params->message, sizeof(params->message) );
    explicit_bzero( params->old_password, sizeof(params->old_password) );
    explicit_bzero( params->new_password, sizeof(params->new_password) );
    TRACE( "result %u\n", result );
    switch (result)
    {
    case PASSWORD_DONE:      params->err = ERROR_SUCCESS; break;
    case PASSWORD_WRONG:     params->err = ERROR_INVALID_PASSWORD; break;
    case PASSWORD_REFUSED:   params->err = ERROR_PASSWORD_RESTRICTION; break;
    case PASSWORD_UNCERTAIN:
        snprintf( params->message, sizeof(params->message), "It is not certain which password counts now. Try the new one first." );
        params->err = ERROR_GEN_FAILURE;
        break;
    default:                 params->err = ERROR_NOT_SUPPORTED; break;
    }
    return STATUS_SUCCESS;
}

#endif /* WEX_PASSWORD_TEST */
