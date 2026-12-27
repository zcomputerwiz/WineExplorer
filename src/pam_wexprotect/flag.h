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

/* A folder of the user alone, /run/user/UID/wexprotect. Everything here runs as the user; nothing that runs as root touches it (R3).
 *   recover       the module's: there is something to do. A path unit starts the service on it
 *   recover.busy  the service's own: what it has taken, until all is done. A timer looks at it again
 *   ccache        the name of the logon's Kerberos tickets, which a unit of the user manager would not know */

#ifndef FLAG_H
#define FLAG_H

#include <time.h>

#define FLAG_CCACHE_MAX 256

struct flag
{
    int    dir_fd;
    char   sid_name[64];
    char   ccache[FLAG_CCACHE_MAX];  /* empty: none is known */
    int    refusals;                 /* how often the controller has refused in a row */
    time_t next;                     /* not before then */
};

/* CCACHE may be NULL: an earlier logon's stays. 0 on success */
int flag_set( const char *sid_name, const char *ccache );

/* what it asked for is done already: it goes, if the service has not taken it yet */
void flag_withdraw(void);

/* Take the flag, or go on with the one that was taken: 1, with an open dir_fd; 0 when there is none */
int flag_take( struct flag *flag );
/* it stays, with the refusals and the time in FLAG */
void flag_keep( const struct flag *flag );
/* all is done */
void flag_drop( const struct flag *flag );

#endif /* FLAG_H */
