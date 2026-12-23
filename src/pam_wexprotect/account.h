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

#ifndef ACCOUNT_H
#define ACCOUNT_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct account
{
    uint8_t sid[28];        /* S-1-5-21-a-b-c-rid */
    size_t  sid_len;
    char    sid_name[64];
    int     domain;         /* a domain account of version 2 of the map */
};

/* 0 when the map has exactly one active record of this name and uid */
int account_lookup( const char *name, uid_t uid, struct account *account );

#endif /* ACCOUNT_H */
