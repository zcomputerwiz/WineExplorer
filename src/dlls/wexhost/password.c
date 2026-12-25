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
#define BLANK_PROGRAM "/usr/local/libexec/wineexplorer/wex-protect-blank"
#define BLANK_WAIT_MS 15000     /* it gives itself 6 s */
#endif

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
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

/* ---- the own password is removed: the protected data has to open without it (docs/DPAPI_SECRETS.md 4.8.5) ---- */

enum blank_result
{
    BLANK_DONE,      /* these four are the exit codes of wex-protect-blank */
    BLANK_NO,        /* the password does not open the data; nothing was changed */
    BLANK_NOTHING,   /* nothing is protected yet */
    BLANK_FAILED,
    BLANK_KILLED     /* it did not end by itself: what it has done is not known */
};

/* The accounts that something is protected for in this Unix user's folder, one SID on a line. It holds only the account's own file, whoever's
 * token the program has: what another account protects in this session lies in the prefix (4.1). 0 when that cannot be said. */
static int protected_accounts( char *buffer, size_t size )
{
    const struct passwd *pw = getpwuid( getuid() );
    const struct dirent *entry;
    char path[1024];
    size_t used = 0, len;
    DIR *dir;

    buffer[0] = 0;
    if (!pw || snprintf( path, sizeof(path), "%s/.local/share/wineexplorer/protect", pw->pw_dir ) >= (int)sizeof(path)) return 0;
    if (!(dir = opendir( path ))) return errno == ENOENT;
    while (errno = 0, (entry = readdir( dir )))
    {
        len = strlen( entry->d_name );
        if (strncmp( entry->d_name, "S-1-5-21-", 9 ) || strspn( entry->d_name + 9, "0123456789-" ) != len - 9) continue;
        if (used + len + 2 > size) { errno = ENOSPC; break; }
        used += sprintf( buffer + used, "%s\n", entry->d_name );
    }
    len = errno;
    closedir( dir );
    return !len;
}

static enum blank_result run_protect_blank( const char *sid, const char *password, int undo )
{
    static const char *const environment[] = { "LC_ALL=C", "PATH=/usr/bin:/bin", NULL };
    int input[2], alive[2], status = 0, ended = 0;
    pid_t pid, reaped = -1;
    struct pollfd pfd;

    if (pipe2( input, O_CLOEXEC )) return BLANK_FAILED;
    if (pipe2( alive, O_CLOEXEC ))
    {
        close( input[0] );
        close( input[1] );
        return BLANK_FAILED;
    }
    if (!(pid = fork()))
    {
        /* its output is the pipe that closes when it ends; it has nothing to say there */
        dup2( input[0], 0 );
        dup2( alive[1], 1 );
        dup2( alive[1], 2 );
        signal( SIGPIPE, SIG_DFL );
        if (undo) execle( BLANK_PROGRAM, "wex-protect-blank", "--undo", sid, (char *)NULL, (char *const *)environment );
        else execle( BLANK_PROGRAM, "wex-protect-blank", sid, (char *)NULL, (char *const *)environment );
        _exit( 127 );
    }
    close( input[0] );
    close( alive[1] );
    if (pid > 0)
    {
        answer( input[1], password );
        pfd.fd = alive[0];
        pfd.events = POLLIN;
        while (!ended)
        {
            char text[256];
            int ready = poll( &pfd, 1, BLANK_WAIT_MS );
            ssize_t n;

            if (ready < 0 && errno == EINTR) continue;
            if (ready <= 0) break;
            n = read( alive[0], text, sizeof(text) );
            if (n < 0 && errno == EINTR) continue;
            ended = n <= 0;
        }
        if (!ended) kill( pid, SIGKILL );
        while ((reaped = waitpid( pid, &status, 0 )) < 0 && errno == EINTR) ;
    }
    close( input[1] );
    close( alive[0] );
    if (pid <= 0) return BLANK_FAILED;
    /* no exit code (a process that ignores SIGCHLD gets none) is not "done" */
    if (!ended || reaped != pid || !WIFEXITED(status)) return BLANK_KILLED;
    return WEXITSTATUS(status) < BLANK_FAILED ? WEXITSTATUS(status) : BLANK_FAILED;
}

static enum blank_result protect_blank( const char *sid, const char *password, int undo )
{
    enum blank_result result;
    const struct passwd *pw;
    char path[1024];
    int killed;

    if (strpbrk( password, "\r\n" )) return BLANK_FAILED;
    if (access( BLANK_PROGRAM, X_OK ))
    {
        /* a computer without the module has bound nothing to a password, unless there is a file from before */
        if (!(pw = getpwuid( getuid() )) || snprintf( path, sizeof(path), "%s/.local/share/wineexplorer/protect/%s", pw->pw_dir, sid ) >= (int)sizeof(path))
            return BLANK_FAILED;
        return access( path, F_OK ) && errno == ENOENT ? BLANK_NOTHING : BLANK_FAILED;
    }
    result = run_protect_blank( sid, password, undo );
    killed = result == BLANK_KILLED;
    if (result >= BLANK_FAILED)
    {
        result = run_protect_blank( sid, password, undo );
        killed |= result == BLANK_KILLED;
    }
    if (result < BLANK_FAILED) return result;
    /* After an error the caller may count on it that nothing has changed. The password is still there, so this is no guess. */
    if (killed && !undo) run_protect_blank( sid, password, 1 );
    return BLANK_FAILED;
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

NTSTATUS password_protected_accounts( void *args )
{
    struct password_protected_accounts_params *params = args;

    params->err = protected_accounts( params->sids, sizeof(params->sids) ) ? ERROR_SUCCESS : ERROR_GEN_FAILURE;
    return STATUS_SUCCESS;
}

NTSTATUS password_protect_blank( void *args )
{
    struct password_protect_blank_params *params = args;
    enum blank_result result;

    params->sid[sizeof(params->sid) - 1] = 0;
    params->password[sizeof(params->password) - 1] = 0;
    result = protect_blank( params->sid, params->password, params->undo );
    explicit_bzero( params->password, sizeof(params->password) );
    TRACE( "undo %d, result %u\n", params->undo, result );
    switch (result)
    {
    case BLANK_DONE: case BLANK_NOTHING: params->err = ERROR_SUCCESS; break;
    case BLANK_NO:                       params->err = ERROR_INVALID_PASSWORD; break;
    default:                             params->err = ERROR_GEN_FAILURE; break;
    }
    return STATUS_SUCCESS;
}

#endif /* WEX_PASSWORD_TEST */
