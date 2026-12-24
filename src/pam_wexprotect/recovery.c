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


#include <string.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "bkrp.h"
#include "keyring.h"
#include "recovery.h"

#define HELPER_MS 35000     /* the helper ends itself after 30 s */
#define LEAST_MS  700       /* less is not worth starting it */

unsigned int recovery_now_ms(void)
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1000u + ts.tv_nsec / 1000000;
}

static int is_records( const struct wexprot_record *rec, const uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    uint8_t kcv[WEXPROT_KCV_SIZE];

    protect_kcv( secret, kcv );
    return !memcmp( kcv, rec->kcv, sizeof(kcv) );
}

int recovery_from_keyring( const struct recovery *r, const struct wexprot_record *rec, uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    return !keyring_get( r->ctx->name, rec->id, secret ) && is_records( rec, secret );
}

int recovery_ask( struct recovery *r, const void *wrapped, size_t len, uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    unsigned int timeout = HELPER_MS;

    /* a logon with cached credentials names tickets that are not there (yet): no use in waiting for winbind to look for a controller */
    if (!r->ccache || (!strncmp( r->ccache, "FILE:", 5 ) && access( r->ccache + 5, R_OK ))) return BKRP_UNREACHABLE;
    if (r->requests-- <= 0) return BKRP_UNREACHABLE;
    if (r->deadline_ms)
    {
        int left = r->deadline_ms - recovery_now_ms();

        if (left < LEAST_MS) return BKRP_UNREACHABLE;
        if ((unsigned int)left < timeout) timeout = left;
    }
    return bkrp_restore( r->ccache, wrapped, len, secret, timeout, r->quiet );
}

int recovery_restore( struct recovery *r, const struct wexprot_record *rec, uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    const uint8_t *wrapped;
    int ret = -1, status;
    uint32_t i;
    size_t len;

    for (i = rec->count; i-- > 0;)  /* the newest first */
    {
        if (rec->protectors[i].state != WEXPROT_ACTIVE || !(len = protect_backup_data( &rec->protectors[i], &wrapped ))) continue;
        status = recovery_ask( r, wrapped, len, secret );
        if (status == BKRP_OK && is_records( rec, secret )) return BKRP_OK;
        if (status == BKRP_OK)
        {
            r->ctx->log( r->ctx->arg, "the domain controller gave another secret back than the record's: it is not used" );
            explicit_bzero( secret, WEXPROT_SECRET_SIZE );
        }
        else if (status != BKRP_REFUSED && status != BKRP_BAD_REQUEST) return BKRP_UNREACHABLE;
        ret = BKRP_REFUSED;
    }
    return ret;
}

int recovery_use_kept_key( const struct recovery *r, const struct wexprot_record *rec, const uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    struct protect_kek kek, now;
    int ret = -1;

    if (keyring_get_pending( r->ctx->name, &kek, sizeof(kek) )) return 0;
    if (!protect_use_kek( r->ctx, r->dir_fd, rec->id, secret, &kek ))
    {
        r->ctx->log( r->ctx->arg, "the new password opens the protected data from now on" );
        /* a newer logon may have put another one there (S3) */
        if (keyring_get_pending( r->ctx->name, &now, sizeof(now) )) ret = 0;
        else if (!memcmp( now.salt, kek.salt, sizeof(kek.salt) )) ret = keyring_drop_pending( r->ctx->name );
        explicit_bzero( &now, sizeof(now) );
    }
    explicit_bzero( &kek, sizeof(kek) );
    return ret;
}

int recovery_finish( const struct recovery *r, const struct wexprot_record *rec, const uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    int ret;

    r->ctx->log( r->ctx->arg, "a domain controller has given this account's key back" );
    /* in this order: a logon that finds the secret in the keyring may seal a still newer password, which must stay the active one */
    ret = recovery_use_kept_key( r, rec, secret );
    return protect_secret_back( r->ctx, r->dir_fd, rec->id, secret ) ? -1 : ret;
}
