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

#include "wine/wex_accounts_status.h"

struct account
{
    uint8_t sid[28];        /* S-1-5-21-a-b-c-rid */
    size_t  sid_len;
    char    sid_name[64];
    int     domain;         /* a domain account of version 2 of the map */
};

/* WEX_ACCOUNT_OK: the map has an active record of this name and uid; WEX_ACCOUNT_UNKNOWN: it has none, or there is no map at all (a
 * machine before setup). Anything else: the map is refused, as the server refuses it, and nothing is known about any account */
enum wex_account_status account_lookup( const char *name, uid_t uid, struct account *account );
/* in words, for the log */
const char *account_refusal( enum wex_account_status status );

#endif /* ACCOUNT_H */
