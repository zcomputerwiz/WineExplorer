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

#include <stdlib.h>
#include <string.h>

#include "wexprot.h"

static const uint8_t magic[8] = { 'W','E','X','P','R','O','T',0 };

#define RECORD_HEAD    (WEXPROT_ID_SIZE + 8 + WEXPROT_KCV_SIZE + 4)
#define PROTECTOR_HEAD (2 + 2 + 4)

struct reader
{
    const uint8_t *p;
    size_t         left;
};

static const uint8_t *take( struct reader *r, size_t size )
{
    const uint8_t *ret = r->p;

    if (r->left < size) return NULL;
    r->p += size;
    r->left -= size;
    return ret;
}

static int take_int( struct reader *r, unsigned int size, uint64_t *val )
{
    const uint8_t *p = take( r, size );
    unsigned int i;

    if (!p) return 0;
    for (*val = 0, i = 0; i < size; i++) *val |= (uint64_t)p[i] << (8 * i);
    return 1;
}

static uint8_t *put_int( uint8_t *p, unsigned int size, uint64_t val )
{
    unsigned int i;

    for (i = 0; i < size; i++) *p++ = val >> (8 * i);
    return p;
}

static uint8_t *put( uint8_t *p, const void *data, size_t size )
{
    if (size) memcpy( p, data, size );
    return p + size;
}

/* a SID's length follows from its subauthority count */
static int valid_sid( const uint8_t *sid, size_t len )
{
    return len >= WEXPROT_SID_MIN && len <= WEXPROT_SID_MAX && sid[0] == 1 && len == 8 + 4 * (size_t)sid[1];
}

int wexprot_init( struct wexprot *file, const void *sid, size_t sid_len )
{
    memset( file, 0, sizeof(*file) );
    if (!valid_sid( sid, sid_len )) return -1;
    memcpy( file->sid, sid, sid_len );
    file->sid_len = sid_len;
    return 0;
}

static void free_payload( struct wexprot_protector *prot )
{
    if (prot->payload) explicit_bzero( prot->payload, prot->len );
    free( prot->payload );
    prot->payload = NULL;
}

void wexprot_free( struct wexprot *file )
{
    uint32_t i, j;

    for (i = 0; i < file->count; i++)
    {
        for (j = 0; j < file->records[i].count; j++) free_payload( &file->records[i].protectors[j] );
        free( file->records[i].protectors );
    }
    free( file->records );
    memset( file, 0, sizeof(*file) );
}

void wexprot_free_data( uint8_t *data, size_t size )
{
    if (data) explicit_bzero( data, size );
    free( data );
}

int wexprot_add_protector( struct wexprot_record *record, uint16_t type, uint16_t state, const void *payload, size_t len )
{
    struct wexprot_protector *array, *prot;

    if (len > WEXPROT_MAX) return -1;
    /* the array holds pointers only: nothing secret stays behind when it moves */
    if (!(array = realloc( record->protectors, (record->count + 1) * sizeof(*array) ))) return -1;
    record->protectors = array;
    prot = &array[record->count];
    prot->type = type;
    prot->state = state;
    prot->len = len;
    if (!(prot->payload = malloc( len ? len : 1 ))) return -1;
    if (len) memcpy( prot->payload, payload, len );
    record->count++;
    return 0;
}

void wexprot_remove_protector( struct wexprot_record *record, uint32_t index )
{
    if (index >= record->count) return;
    free_payload( &record->protectors[index] );
    record->count--;
    memmove( &record->protectors[index], &record->protectors[index + 1],
             (record->count - index) * sizeof(*record->protectors) );
}

/* a record at INDEX, or NULL */
static struct wexprot_record *insert_record( struct wexprot *file, uint32_t index )
{
    struct wexprot_record *array;

    if (!(array = realloc( file->records, (file->count + 1) * sizeof(*array) ))) return NULL;
    file->records = array;
    memmove( &array[index + 1], &array[index], (file->count - index) * sizeof(*array) );
    memset( &array[index], 0, sizeof(*array) );
    file->count++;
    return &array[index];
}

int wexprot_add_record( struct wexprot *file, const uint8_t id[WEXPROT_ID_SIZE], uint64_t time,
                        const uint8_t kcv[WEXPROT_KCV_SIZE] )
{
    struct wexprot_record *rec;

    if (!(rec = insert_record( file, 0 ))) return -1;
    memcpy( rec->id, id, WEXPROT_ID_SIZE );
    rec->time = time;
    memcpy( rec->kcv, kcv, WEXPROT_KCV_SIZE );
    return 0;
}

int wexprot_parse( struct wexprot *file, const void *data, size_t size, const void *sid, size_t sid_len )
{
    struct reader r = { data, size };
    uint64_t version, len, count, nprot, type, state, i, j;
    const uint8_t *p;

    memset( file, 0, sizeof(*file) );
    if (size > WEXPROT_MAX || !(p = take( &r, sizeof(magic) )) || memcmp( p, magic, sizeof(magic) ) ||
        !take_int( &r, 2, &version ) || version != WEXPROT_VERSION || !take_int( &r, 2, &len ) ||
        !(p = take( &r, len )) || wexprot_init( file, p, len ))
        return -1;
    if (sid && (sid_len != len || memcmp( sid, p, len ))) return -1;
    if (!take_int( &r, 4, &count )) return -1;

    /* a count is believed only as far as the bytes go: each step takes from what is left */
    for (i = 0; i < count; i++)
    {
        struct wexprot_record *rec;

        if (r.left < RECORD_HEAD || !(rec = insert_record( file, file->count ))) goto failed;
        memcpy( rec->id, take( &r, WEXPROT_ID_SIZE ), WEXPROT_ID_SIZE );
        take_int( &r, 8, &rec->time );
        memcpy( rec->kcv, take( &r, WEXPROT_KCV_SIZE ), WEXPROT_KCV_SIZE );
        take_int( &r, 4, &nprot );
        for (j = 0; j < nprot; j++)
        {
            if (!take_int( &r, 2, &type ) || !take_int( &r, 2, &state ) || !take_int( &r, 4, &len ) ||
                !(p = take( &r, len )) || wexprot_add_protector( rec, type, state, p, len ))
                goto failed;
        }
    }
    if (!r.left) return 0;  /* nothing after the last record, as the server requires */

failed:
    wexprot_free( file );
    return -1;
}

size_t wexprot_header( const struct wexprot *file, uint8_t out[WEXPROT_HEADER_MAX] )
{
    uint8_t *p = put( out, magic, sizeof(magic) );

    p = put_int( p, 2, WEXPROT_VERSION );
    p = put_int( p, 2, file->sid_len );
    return put( p, file->sid, file->sid_len ) - out;
}

int wexprot_write( const struct wexprot *file, uint8_t **data, size_t *size )
{
    uint8_t header[WEXPROT_HEADER_MAX], *p;
    size_t header_len = wexprot_header( file, header ), total = header_len + 4;
    uint32_t i, j;

    *data = NULL;
    *size = 0;
    for (i = 0; i < file->count; i++)
    {
        total += RECORD_HEAD;
        for (j = 0; j < file->records[i].count && total <= WEXPROT_MAX; j++)
            total += PROTECTOR_HEAD + file->records[i].protectors[j].len;
        if (total > WEXPROT_MAX) return -1;  /* the server would refuse the file, and every key in it */
    }
    if (!(*data = malloc( total ))) return -1;
    p = put( *data, header, header_len );
    p = put_int( p, 4, file->count );
    for (i = 0; i < file->count; i++)
    {
        const struct wexprot_record *rec = &file->records[i];

        p = put( p, rec->id, WEXPROT_ID_SIZE );
        p = put_int( p, 8, rec->time );
        p = put( p, rec->kcv, WEXPROT_KCV_SIZE );
        p = put_int( p, 4, rec->count );
        for (j = 0; j < rec->count; j++)
        {
            p = put_int( p, 2, rec->protectors[j].type );
            p = put_int( p, 2, rec->protectors[j].state );
            p = put_int( p, 4, rec->protectors[j].len );
            p = put( p, rec->protectors[j].payload, rec->protectors[j].len );
        }
    }
    *size = total;
    return 0;
}
