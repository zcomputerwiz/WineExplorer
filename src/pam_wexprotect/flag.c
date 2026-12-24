/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The flag that asks for a domain account's recovery service (docs/DPAPI_SECRETS.md 4.9.10, C4 and C5).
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

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "flag.h"

#ifndef RUNTIME_DIR
#define RUNTIME_DIR "/run/user/%u"
#endif
#define FOLDER "wexprotect"
#define MAGIC  "WEXRECOVER 1\n"

/* a folder that belongs to this uid and that nobody else can write to */
static int own_folder( int at, const char *name )
{
    int fd = openat( at, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC );
    struct stat st;

    if (fd == -1 || (!fstat( fd, &st ) && st.st_uid == getuid() && !(st.st_mode & (S_IWGRP | S_IWOTH)))) return fd;
    close( fd );
    errno = EACCES;
    return -1;
}

static int open_folder( int create )
{
    char path[128];
    int base, fd;

    snprintf( path, sizeof(path), RUNTIME_DIR, (unsigned int)getuid() );
    if ((base = own_folder( AT_FDCWD, path )) == -1) return -1;  /* no logind session */
    if (create) mkdirat( base, FOLDER, 0700 );
    fd = own_folder( base, FOLDER );
    close( base );
    return fd;
}

static int write_text( int dir_fd, const char *name, const char *text )
{
    char tmp[64];
    size_t len = strlen( text );
    int fd, ok;

    snprintf( tmp, sizeof(tmp), ".%s.%d", name, (int)getpid() );
    unlinkat( dir_fd, tmp, 0 );
    if ((fd = openat( dir_fd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600 )) == -1) return -1;
    ok = write( fd, text, len ) == (ssize_t)len;
    close( fd );
    if (ok && !renameat( dir_fd, tmp, dir_fd, name )) return 0;
    unlinkat( dir_fd, tmp, 0 );
    return -1;
}

static int read_text( int dir_fd, const char *name, char *text, size_t size )
{
    int fd = openat( dir_fd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC );
    struct stat st;
    ssize_t got = -1;

    if (fd == -1) return -1;
    if (!fstat( fd, &st ) && S_ISREG( st.st_mode ) && st.st_uid == getuid()) got = read( fd, text, size - 1 );
    close( fd );
    if (got < 0) return -1;
    text[got] = 0;
    return 0;
}

/* a name of the kinds that Kerberos has, without anything that would not belong into an environment variable */
static int valid_ccache( const char *name )
{
    static const char * const kinds[] = { "FILE:/", "DIR:/", "KEYRING:", "KCM:", "/" };
    const char *p;
    size_t i;

    if (strlen( name ) >= FLAG_CCACHE_MAX) return 0;
    for (p = name; *p; p++) if (*p <= ' ' || *p > '~') return 0;
    for (i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) if (!strncmp( name, kinds[i], strlen( kinds[i] ) )) return 1;
    return 0;
}

int flag_set( const char *sid_name, const char *ccache )
{
    char text[128];
    int dir_fd, ret;

    if ((dir_fd = open_folder( 1 )) == -1) return -1;
    /* first, since the service may start as soon as the flag is there */
    if (ccache && valid_ccache( ccache )) write_text( dir_fd, "ccache", ccache );
    snprintf( text, sizeof(text), MAGIC "sid=%s\n", sid_name );
    ret = write_text( dir_fd, "recover", text );
    close( dir_fd );
    return ret;
}

void flag_withdraw(void)
{
    int dir_fd = open_folder( 0 );

    if (dir_fd == -1) return;
    unlinkat( dir_fd, "recover", 0 );
    close( dir_fd );
}

int flag_take( struct flag *flag )
{
    char text[256], *line, *save;
    long long next = 0;

    memset( flag, 0, sizeof(*flag) );
    if ((flag->dir_fd = open_folder( 0 )) == -1) return 0;
    /* a new one takes the place of what is left of an earlier one: a new logon tries at once */
    renameat( flag->dir_fd, "recover", flag->dir_fd, "recover.busy" );
    if (!read_text( flag->dir_fd, "recover.busy", text, sizeof(text) ))
    {
        if (!strncmp( text, MAGIC, sizeof(MAGIC) - 1 ))
        {
            for (line = strtok_r( text + sizeof(MAGIC) - 1, "\n", &save ); line; line = strtok_r( NULL, "\n", &save ))
            {
                if (!strncmp( line, "sid=", 4 )) snprintf( flag->sid_name, sizeof(flag->sid_name), "%.63s", line + 4 );
                if (!strncmp( line, "refusals=", 9 )) flag->refusals = atoi( line + 9 );
                if (!strncmp( line, "next=", 5 )) next = atoll( line + 5 );
            }
            flag->next = next;
            if (read_text( flag->dir_fd, "ccache", flag->ccache, sizeof(flag->ccache) ) || !valid_ccache( flag->ccache )) flag->ccache[0] = 0;
            if (flag->sid_name[0]) return 1;
        }
        unlinkat( flag->dir_fd, "recover.busy", 0 );  /* not one of ours */
    }
    close( flag->dir_fd );
    return 0;
}

void flag_keep( const struct flag *flag )
{
    char text[256];

    snprintf( text, sizeof(text), MAGIC "sid=%s\nrefusals=%d\nnext=%lld\n", flag->sid_name, flag->refusals, (long long)flag->next );
    write_text( flag->dir_fd, "recover.busy", text );
}

void flag_drop( const struct flag *flag )
{
    unlinkat( flag->dir_fd, "recover.busy", 0 );
}
