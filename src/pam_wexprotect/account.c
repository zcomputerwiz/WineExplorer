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
#include <time.h>
#include <unistd.h>

#include "wine/wex_accounts_map.h"   /* the server's own reader: a map that it refuses is none here either */
#include "account.h"

#ifndef ACCOUNTS_MAP
#define ACCOUNTS_MAP "/etc/wineexplorer/accounts.map"
#endif

static enum wex_account_status read_map( struct account_map *map )
{
    static const char path[] = ACCOUNTS_MAP;
    const char *name = strrchr( path, '/' ) + 1;
    enum wex_account_status status;
    char dir_name[sizeof(path)], *buf;
    struct stat st;
    size_t len;
    int dir;

    memcpy( dir_name, path, name - path );
    dir_name[name - path] = 0;
    if ((dir = open( dir_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1)
        return errno == ENOENT ? WEX_ACCOUNT_UNKNOWN : WEX_ACCOUNT_MAP_UNREADABLE;
    /* any group: it says who may read the map, not who may change it. A wrong one is setup's fault, which the server reports */
    if (!(status = read_protected( dir, name, (gid_t)-1, &buf, &len )))
    {
        status = parse_map( buf, map );
        free( buf );
    }
    else if (fstatat( dir, name, &st, AT_SYMLINK_NOFOLLOW ) && errno == ENOENT) status = WEX_ACCOUNT_UNKNOWN;
    close( dir );
    return status;
}

const char *account_refusal( enum wex_account_status status )
{
    switch (status)
    {
    case WEX_ACCOUNT_MAP_UNREADABLE:  return "it cannot be read";
    case WEX_ACCOUNT_MAP_UNPROTECTED: return "it is not root's own file, or others may write it";
    case WEX_ACCOUNT_SID_COLLISION:   return "two accounts have one SID";
    case WEX_ACCOUNT_LEGACY_CONFLICT: return "its record of an old installation is wrong";
    default:                          return "a line in it is wrong";
    }
}

enum wex_account_status account_lookup( const char *name, uid_t uid, struct account *account )
{
    const struct account_record *record;
    struct account_map *map;
    uint32_t sub[5];
    enum wex_account_status status;
    unsigned int i, j;

    if (!(map = malloc( sizeof(*map) ))) return WEX_ACCOUNT_MAP_UNREADABLE;
    /* a map that is replaced at this moment looks changed or without a name: such a refusal does not count before the third time */
    for (i = 0; (status = read_map( map )) && status != WEX_ACCOUNT_UNKNOWN && i < 2; i++)
        nanosleep( &(struct timespec){ .tv_nsec = 20000000 }, NULL );
    if (status)
    {
        free( map );
        return status;
    }
    /* (at most one active record has the uid, and at most one the name) */
    for (i = 0; i < map->count; i++)
        if (map->records[i].active && map->records[i].uid == uid && !strcmp( map->records[i].name, name )) break;
    if (i == map->count)
    {
        free( map );
        return WEX_ACCOUNT_UNKNOWN;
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
    return WEX_ACCOUNT_OK;
}
