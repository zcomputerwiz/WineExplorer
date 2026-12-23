/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The WEXPROT protector file of an account's CryptProtectData secret (docs/DPAPI_SECRETS.md 4.8.2).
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

/* The same format as the reader and writer in Wine's server/wex_protect.c, all integers little endian:
 *   "WEXPROT\0", u16 version, u16 SID length, SID, u32 record count,
 *   per record: id (16), u64 creation time, kcv (16), u32 protector count,
 *     per protector: u16 type, u16 state, u32 payload length, payload.
 * The current record is the first. Protector types and states this code does not know are kept as they are. */

#ifndef WEXPROT_H
#define WEXPROT_H

#include <stddef.h>
#include <stdint.h>

#define WEXPROT_MAX         65536   /* the server reads no longer file */
#define WEXPROT_VERSION     1
#define WEXPROT_ID_SIZE     16
#define WEXPROT_KCV_SIZE    16
#define WEXPROT_SECRET_SIZE 32
#define WEXPROT_SID_MIN     8
#define WEXPROT_SID_MAX     68      /* 15 subauthorities */
#define WEXPROT_HEADER_MAX  (8 + 2 + 2 + WEXPROT_SID_MAX)

/* WEXPROT_LINK: an older record's secret, sealed with a newer record's (only this module reads it) */
enum { WEXPROT_PASSWORD = 1, WEXPROT_FILE = 2, WEXPROT_DOMAIN_BACKUP = 3, WEXPROT_LINK = 4 };
/* WEXPROT_KEPT: a "file" protector that stays beside a password on purpose (automatic logon, 4.8.5). Reserved: it is
 * read and kept, and nothing writes it yet */
enum { WEXPROT_ACTIVE = 0, WEXPROT_PENDING = 1, WEXPROT_KEPT = 2 };

struct wexprot_protector
{
    uint16_t type;
    uint16_t state;
    uint32_t len;
    uint8_t *payload;
};

struct wexprot_record
{
    uint8_t                   id[WEXPROT_ID_SIZE];
    uint64_t                  time;
    uint8_t                   kcv[WEXPROT_KCV_SIZE];
    uint32_t                  count;
    struct wexprot_protector *protectors;
};

struct wexprot
{
    uint8_t                sid[WEXPROT_SID_MAX];
    size_t                 sid_len;
    uint32_t               count;
    struct wexprot_record *records;
};

/* All return 0 on success and -1 on failure (a malformed file, a size over a limit, no memory). */

/* a file without records for this SID */
int wexprot_init( struct wexprot *file, const void *sid, size_t sid_len );
/* read DATA; when SID is given, the file must be that account's. FILE needs no wexprot_free after a failure */
int wexprot_parse( struct wexprot *file, const void *data, size_t size, const void *sid, size_t sid_len );
/* the file's bytes, in *data (free them with wexprot_free_data) */
int wexprot_write( const struct wexprot *file, uint8_t **data, size_t *size );
/* wipes everything it frees: a "file" protector is the secret itself */
void wexprot_free( struct wexprot *file );
void wexprot_free_data( uint8_t *data, size_t size );

/* the header's bytes before the record count (magic, version, SID), which a protector's encryption is bound to */
size_t wexprot_header( const struct wexprot *file, uint8_t out[WEXPROT_HEADER_MAX] );

/* a new current record, before the others; its protectors are added afterwards */
int wexprot_add_record( struct wexprot *file, const uint8_t id[WEXPROT_ID_SIZE], uint64_t time,
                        const uint8_t kcv[WEXPROT_KCV_SIZE] );
/* the payload is copied */
int wexprot_add_protector( struct wexprot_record *record, uint16_t type, uint16_t state, const void *payload, size_t len );
void wexprot_remove_protector( struct wexprot_record *record, uint32_t index );

#endif /* WEXPROT_H */
