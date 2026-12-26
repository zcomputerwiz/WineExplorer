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

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "wine/wex_accounts_map.h"   /* the server's own reader: a map that it refuses is none here either */
#include "account.h"

#ifndef ACCOUNTS_MAP
#define ACCOUNTS_MAP "/etc/wineexplorer/accounts.map"
#endif

static struct account_map *read_map(void)
{
    static const char path[] = ACCOUNTS_MAP;
    const char *name = strrchr( path, '/' ) + 1;
    struct account_map *map = NULL;
    char dir_name[sizeof(path)], *buf;
    size_t len;
    int dir;

    memcpy( dir_name, path, name - path );
    dir_name[name - path] = 0;
    if ((dir = open( dir_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1) return NULL;
    if (!read_protected( dir, name, (gid_t)-1, &buf, &len ))
    {
        if ((map = malloc( sizeof(*map) )) && parse_map( buf, map ))
        {
            free( map );
            map = NULL;
        }
        free( buf );
    }
    close( dir );
    return map;
}

int account_lookup( const char *name, uid_t uid, struct account *account )
{
    const struct account_record *record;
    struct account_map *map;
    uint32_t sub[5];
    unsigned int i, j;

    if (!(map = read_map())) return -1;
    /* (at most one active record has the uid, and at most one the name) */
    for (i = 0; i < map->count; i++)
        if (map->records[i].active && map->records[i].uid == uid && !strcmp( map->records[i].name, name )) break;
    if (i == map->count)
    {
        free( map );
        return -1;
    }
    record = &map->records[i];
    sub[0] = 21;
    memcpy( sub + 1, record->sid, sizeof(record->sid) );
    sub[4] = record->rid;
    account->domain = record->domain;
    free( map );
    account->sid[0] = 1;
    account->sid[1] = 5;
    memset( account->sid + 2, 0, 5 );
    account->sid[7] = 5;
    for (i = 0; i < 5; i++) for (j = 0; j < 4; j++) account->sid[8 + 4 * i + j] = sub[i] >> (8 * j);
    account->sid_len = sizeof(account->sid);
    snprintf( account->sid_name, sizeof(account->sid_name), "S-1-5-%u-%u-%u-%u-%u", sub[0], sub[1], sub[2], sub[3], sub[4] );
    return 0;
}
