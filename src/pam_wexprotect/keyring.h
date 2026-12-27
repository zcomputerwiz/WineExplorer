/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The opened secrets in the user keyring of the kernel (docs/DPAPI_SECRETS.md 4.8.1, 4.10.3).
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

#ifndef KEYRING_H
#define KEYRING_H

#include <stddef.h>
#include <stdint.h>

#define KEYRING_PREFIX  "wex:protect:"
#define KEYRING_PENDING "wex:protect-pending:"   /* a domain account's: the key of a password that opened nothing yet (4.9.10) */

/* once in the process that adds keys: it has to possess the user keyring to set a key's permissions */
int keyring_prepare(void);

/* the description is the one Wine's server searches for (server/wex_protect.c, keyring_secret) */
int keyring_add( const char *sid_name, const uint8_t id[16], const uint8_t secret[32] );

/* the secret that keyring_add has put there; 0 when it is there */
int keyring_get( const char *sid_name, const uint8_t id[16], uint8_t secret[32] );

/* the kept key of a password, in place of an earlier one; and out again: 0 when none is there afterwards */
int keyring_keep_pending( const char *sid_name, const void *data, size_t size );
int keyring_get_pending( const char *sid_name, void *data, size_t size );
int keyring_drop_pending( const char *sid_name );

/* take every key of ours out of this uid's user keyring, the kept ones too; how many, or -1 when it cannot be read or a key is left */
int keyring_remove_all(void);

#endif /* KEYRING_H */
