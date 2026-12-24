/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The account of a uid in the accounts map (docs/E1_S4_ACCOUNTS_MAP.md).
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

#include "account.h"

#ifndef ACCOUNTS_MAP
#define ACCOUNTS_MAP "/etc/wineexplorer/accounts.map"
#endif
#define MAP_MAX      (1024 * 1024)
#define FIELDS_MAX   10

/* a decimal number without sign or leading zero */
static int number( const char *str, uint32_t *val )
{
    char *end;
    unsigned long long n;

    if (*str < '0' || *str > '9' || (*str == '0' && str[1])) return 0;
    errno = 0;
    n = strtoull( str, &end, 10 );
    if (errno || *end || n > 0xffffffffull) return 0;
    *val = n;
    return 1;
}

/* the server's rules in short (accounts.c read_protected): root's own file, that nobody else writes */
static char *read_map(void)
{
    struct stat st;
    char *buf = NULL;
    ssize_t got;
    int fd = open( ACCOUNTS_MAP, O_RDONLY | O_NOFOLLOW | O_CLOEXEC );

    if (fd == -1) return NULL;
    if (!fstat( fd, &st ) && S_ISREG( st.st_mode ) && !st.st_uid && !(st.st_mode & (S_IWGRP | S_IWOTH)) &&
        st.st_size > 0 && st.st_size <= MAP_MAX && (buf = malloc( st.st_size + 1 )))
    {
        got = pread( fd, buf, st.st_size, 0 );
        if (got == st.st_size && !memchr( buf, 0, got )) buf[got] = 0;
        else
        {
            free( buf );
            buf = NULL;
        }
    }
    close( fd );
    return buf;
}

int account_lookup( const char *name, uid_t uid, struct account *account )
{
    char *map, *line, *next, *field[FIELDS_MAX + 1], *p;
    unsigned int version = 0, count, want, found = 0, i, j;
    uint32_t sub[5], val;

    if (!(map = read_map())) return -1;
    if (!strncmp( map, "WEXACCOUNTS 1 ", 14 )) version = 1;
    else if (!strncmp( map, "WEXACCOUNTS 2 ", 14 )) version = 2;
    want = version == 1 ? 9 : 10;

    /* the header, then one record a line: name uid incarnation active|tombstone [local|domain] 21 a b c rid */
    for (line = version ? strchr( map, '\n' ) : NULL; line; line = next)
    {
        if ((next = strchr( ++line, '\n' ))) *next = 0;
        for (count = 0, p = line; p && count <= FIELDS_MAX; count++)
        {
            field[count] = p;
            if ((p = strchr( p, ' ' ))) *p++ = 0;
        }
        if (count != want || strcmp( field[0], name ) || !number( field[1], &val ) || val != uid ||
            strcmp( field[3], "active" ))
            continue;
        for (i = 0; i < 5 && number( field[want - 5 + i], &sub[i] ); i++) ;
        if (i < 5 || sub[0] != 21) continue;
        found++;
        account->domain = version == 2 && strcmp( field[4], "local" );
        account->sid[0] = 1;
        account->sid[1] = 5;
        memset( account->sid + 2, 0, 5 );
        account->sid[7] = 5;
        for (i = 0; i < 5; i++) for (j = 0; j < 4; j++) account->sid[8 + 4 * i + j] = sub[i] >> (8 * j);
        account->sid_len = sizeof(account->sid);
        snprintf( account->sid_name, sizeof(account->sid_name), "S-1-5-%u-%u-%u-%u-%u", sub[0], sub[1], sub[2], sub[3], sub[4] );
    }
    free( map );
    return found == 1 ? 0 : -1;
}
