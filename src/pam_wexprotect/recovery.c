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


#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "bkrp.h"
#include "keyring.h"
#include "recovery.h"

#ifndef BKRP_STATE
#define BKRP_STATE "/var/lib/wineexplorer/bkrp"
#endif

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

int recovery_preferred( const char *sid_name, uint8_t guid[16], uint8_t *cert, size_t *cert_len )
{
    char path[160], name[64];
    unsigned int part[11];
    struct stat st;
    ssize_t got;
    int fd, i;

    /* one folder for each domain: the account's SID without the last number */
    snprintf( path, sizeof(path), BKRP_STATE "/%.*s/preferred", (int)(strrchr( sid_name, '-' ) - sid_name), sid_name );
    if ((got = readlink( path, name, sizeof(name) - 1 )) != 40) return 0;
    name[got] = 0;
    if (sscanf( name, "%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x", &part[0], &part[1], &part[2], &part[3], &part[4], &part[5], &part[6], &part[7],
                &part[8], &part[9], &part[10] ) != 11 || strcmp( name + 36, ".cer" )) return 0;
    for (i = 0; i < 4; i++) guid[i] = part[0] >> (8 * i);
    for (i = 0; i < 2; i++) guid[4 + i] = part[1] >> (8 * i);
    for (i = 0; i < 2; i++) guid[6 + i] = part[2] >> (8 * i);
    for (i = 0; i < 8; i++) guid[8 + i] = part[3 + i];
    if (!cert) return 1;
    if ((fd = open( path, O_RDONLY | O_NONBLOCK | O_CLOEXEC )) == -1) return 0;
    got = -1;
    if (!fstat( fd, &st ) && S_ISREG( st.st_mode ) && !st.st_uid && !(st.st_mode & (S_IWGRP | S_IWOTH)) && st.st_size > 0 &&
        st.st_size <= BKRP_CERTIFICATE_MAX) got = read( fd, cert, st.st_size );
    close( fd );
    if (got <= 0 || got != st.st_size) return 0;
    *cert_len = got;
    return 1;
}

size_t recovery_find_copy( const struct wexprot_record *rec, const uint8_t guid[16], uint32_t format, int state, const uint8_t **wrapped )
{
    uint32_t i;
    size_t len;

    for (i = 0; i < rec->count; i++)
        if (rec->protectors[i].state == state && (len = protect_backup_data( &rec->protectors[i], wrapped )) &&
            (!format || (*wrapped)[0] == format) && !memcmp( *wrapped + 12, guid, 16 )) return len;
    return 0;
}

static int has_copy( const struct wexprot_record *rec )
{
    const uint8_t *wrapped;
    uint32_t i;

    for (i = 0; i < rec->count; i++)
        if (rec->protectors[i].state == WEXPROT_ACTIVE && protect_backup_data( &rec->protectors[i], &wrapped )) return 1;
    return 0;
}

int recovery_wanted( const struct recovery *r, const struct wexprot *file )
{
    uint8_t secret[WEXPROT_SECRET_SIZE], guid[16];
    const uint8_t *wrapped;
    struct protect_kek kek;
    int ret = 0;
    uint32_t i;

    if (!file->count) return 0;
    if (!recovery_from_keyring( r, &file->records[0], secret )) ret = has_copy( &file->records[0] );
    else if (!keyring_get_pending( r->ctx->name, &kek, sizeof(kek) )) ret = 1;
    else if (!recovery_preferred( r->ctx->name, guid, NULL, NULL )) ret = !has_copy( &file->records[0] );
    else ret = !recovery_find_copy( &file->records[0], guid, 0, WEXPROT_ACTIVE, &wrapped );
    for (i = 1; i < file->count && !ret; i++) ret = has_copy( &file->records[i] ) && !recovery_from_keyring( r, &file->records[i], secret );
    explicit_bzero( secret, sizeof(secret) );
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
