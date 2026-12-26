/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What a logon and the recovery service both do for a domain account whose secret has to come back (docs/DPAPI_SECRETS.md 4.9.10).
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


#ifndef RECOVERY_H
#define RECOVERY_H

#include "protect.h"

struct recovery
{
    const struct protect *ctx;
    int                   dir_fd;
    const char           *ccache;       /* the Kerberos tickets' name, or NULL */
    int                   requests;     /* to the controller: how many are still allowed */
    unsigned int          deadline_ms;  /* of recovery_now_ms; 0: the helper's own time for each */
    int                   quiet;        /* the helper's messages go nowhere (another program's standard error) */
};

unsigned int recovery_now_ms(void);

/* is the record's secret in the user keyring? */
int recovery_from_keyring( const struct recovery *r, const struct wexprot_record *rec, uint8_t secret[WEXPROT_SECRET_SIZE] );

/* one request: a status of bkrp.h */
int recovery_ask( struct recovery *r, const void *wrapped, size_t len, uint8_t secret[WEXPROT_SECRET_SIZE] );

/* The record's secret from a controller: BKRP_OK; BKRP_REFUSED when each of its active copies was refused or is of no use; BKRP_UNREACHABLE when
 * that is not known; -1 when it has none */
int recovery_restore( struct recovery *r, const struct wexprot_record *rec, uint8_t secret[WEXPROT_SECRET_SIZE] );

/* The current record's secret is at hand: is there a kept key of a password that waits for it (C2)? 0 when none is left */
int recovery_use_kept_key( const struct recovery *r, const struct wexprot_record *rec, const uint8_t secret[WEXPROT_SECRET_SIZE] );

/* The domain's preferred key, which wex-bkrp-key keeps: 1 with its GUID as in a wrapped copy, and the certificate (BKRP_CERTIFICATE_MAX bytes) when CERT is given */
int recovery_preferred( const char *sid_name, uint8_t guid[16], uint8_t *cert, size_t *cert_len );

/* a copy of the record for this key, FORMAT 0 for any: its length */
size_t recovery_find_copy( const struct wexprot_record *rec, const uint8_t guid[16], uint32_t format, int state, const uint8_t **wrapped );

/* Is there something for the service to do? The current record is closed and a controller could open it; it is open and has no copy for the domain's preferred
 * key; a kept key waits; an older record is closed and a controller could open it */
int recovery_wanted( const struct recovery *r, const struct wexprot *file );

/* the current record's secret came back: the kept key first, then the keyring. 0 when nothing is left to do */
int recovery_finish( const struct recovery *r, const struct wexprot_record *rec, const uint8_t secret[WEXPROT_SECRET_SIZE] );

#endif /* RECOVERY_H */
