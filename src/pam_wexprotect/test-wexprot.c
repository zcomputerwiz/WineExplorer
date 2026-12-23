/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Tests of the WEXPROT protector file's reader and writer (wexprot.c).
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

/* Usage: test-wexprot              the tests; exit 0 when all pass
 *        test-wexprot FILE         read FILE (made by Wine's server, say), write it again, compare; prints the ids and
 *                                  the protectors' types, never a payload */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wexprot.h"

static int checks, failures;

#define ok( cond, ... ) do { checks++; if (!(cond)) { failures++; printf( "FAIL line %d: ", __LINE__ ); \
                             printf( __VA_ARGS__ ); printf( "\n" ); } } while (0)

/* S-1-5-21-1-2-3-1000 */
static const uint8_t sid[28] = { 1, 5, 0,0,0,0,0,5, 21,0,0,0, 1,0,0,0, 2,0,0,0, 3,0,0,0, 0xe8,3,0,0 };

/* a file as Wine's server writes it at a first use (wexprot_new): one record, one active "file" protector */
static size_t server_file( uint8_t *buf )
{
    uint8_t *p = buf;
    int i;

    memcpy( p, "WEXPROT", 8 ); p += 8;
    *p++ = 1; *p++ = 0;
    *p++ = sizeof(sid); *p++ = 0;
    memcpy( p, sid, sizeof(sid) ); p += sizeof(sid);
    *p++ = 1; *p++ = 0; *p++ = 0; *p++ = 0;
    for (i = 0; i < 16; i++) *p++ = 0x10 + i;                       /* id */
    for (i = 0; i < 8; i++) *p++ = i + 1;                           /* time */
    for (i = 0; i < 16; i++) *p++ = 0x40 + i;                       /* kcv */
    *p++ = 1; *p++ = 0; *p++ = 0; *p++ = 0;
    *p++ = 2; *p++ = 0; *p++ = 0; *p++ = 0; *p++ = 32; *p++ = 0; *p++ = 0; *p++ = 0;
    for (i = 0; i < 32; i++) *p++ = 0x80 + i;                       /* test data, no secret */
    return p - buf;
}

static int round_trip( const uint8_t *data, size_t size )
{
    struct wexprot file;
    uint8_t *out;
    size_t out_size;
    int ret;

    if (wexprot_parse( &file, data, size, NULL, 0 )) return 0;
    ret = !wexprot_write( &file, &out, &out_size );
    if (ret) ret = out_size == size && !memcmp( out, data, size );
    wexprot_free_data( out, out_size );
    wexprot_free( &file );
    return ret;
}

static void run_tests(void)
{
    uint8_t buf[512], copy[512], other[sizeof(sid)], id[16], kcv[16], header[WEXPROT_HEADER_MAX], *out, *big;
    static const uint8_t payload[5] = { 1, 2, 3, 4, 5 };
    size_t size = server_file( buf ), i, out_size;
    struct wexprot file;

    /* the server's own file */
    ok( !wexprot_parse( &file, buf, size, sid, sizeof(sid) ), "the server's file is refused" );
    ok( file.count == 1 && file.records[0].count == 1, "%u records", file.count );
    ok( file.records[0].id[0] == 0x10 && file.records[0].kcv[15] == 0x4f, "id or kcv" );
    ok( file.records[0].time == 0x0807060504030201ull, "time %llx", (unsigned long long)file.records[0].time );
    ok( file.records[0].protectors[0].type == WEXPROT_FILE && file.records[0].protectors[0].state == WEXPROT_ACTIVE &&
        file.records[0].protectors[0].len == 32 && file.records[0].protectors[0].payload[31] == 0x9f, "protector" );
    ok( wexprot_header( &file, header ) == 12 + sizeof(sid) && !memcmp( header, buf, 12 + sizeof(sid) ), "header" );
    wexprot_free( &file );
    ok( round_trip( buf, size ), "the server's file changes when it is written again" );

    /* another account's */
    memcpy( other, sid, sizeof(sid) );
    other[24]++;
    ok( wexprot_parse( &file, buf, size, other, sizeof(other) ), "another account's file is taken" );

    /* cut anywhere, or with something after it */
    for (i = 0; i < size; i++)
        ok( wexprot_parse( &file, buf, i, NULL, 0 ), "a file cut to %zu bytes is taken", i );
    memcpy( copy, buf, size );
    copy[size] = 0;
    ok( wexprot_parse( &file, copy, size + 1, NULL, 0 ), "a byte after the last record is taken" );

    /* counts and lengths that lie */
    memcpy( copy, buf, size );
    memset( copy + 12 + sizeof(sid), 0xff, 4 );
    ok( wexprot_parse( &file, copy, size, NULL, 0 ), "a record count of 4 G is taken" );
    memcpy( copy, buf, size );
    memset( copy + 12 + sizeof(sid) + 4 + 40, 0xff, 4 );
    ok( wexprot_parse( &file, copy, size, NULL, 0 ), "a protector count of 4 G is taken" );
    memcpy( copy, buf, size );
    memset( copy + 12 + sizeof(sid) + 4 + 44 + 4, 0xff, 4 );
    ok( wexprot_parse( &file, copy, size, NULL, 0 ), "a payload of 4 G is taken" );
    memcpy( copy, buf, size );
    copy[8] = 2;
    ok( wexprot_parse( &file, copy, size, NULL, 0 ), "another version is taken" );
    memcpy( copy, buf, size );
    copy[13] = 4;  /* the SID says 4 subauthorities, its length 5 */
    ok( wexprot_parse( &file, copy, size, NULL, 0 ), "a SID of another length is taken" );

    /* unknown types and states are kept */
    memcpy( copy, buf, size );
    copy[12 + sizeof(sid) + 4 + 44] = 0x77;
    copy[12 + sizeof(sid) + 4 + 46] = 0x55;
    ok( round_trip( copy, size ), "an unknown protector is not kept as it was" );

    /* a rotation: a new current record, the old one as history; protectors added and removed */
    ok( !wexprot_parse( &file, buf, size, sid, sizeof(sid) ), "parse" );
    memset( id, 0xaa, sizeof(id) );
    memset( kcv, 0xbb, sizeof(kcv) );
    ok( !wexprot_add_record( &file, id, 5, kcv ), "add a record" );
    ok( file.count == 2 && file.records[0].id[0] == 0xaa && !file.records[0].count, "the new record is not the first" );
    ok( file.records[1].id[0] == 0x10 && file.records[1].count == 1 && file.records[1].protectors[0].payload[0] == 0x80,
        "the old record is not kept" );
    ok( !wexprot_add_protector( &file.records[0], WEXPROT_PASSWORD, WEXPROT_ACTIVE, payload, sizeof(payload) ), "add" );
    ok( !wexprot_add_protector( &file.records[0], WEXPROT_FILE, WEXPROT_PENDING, payload, 0 ), "add an empty one" );
    ok( !wexprot_add_protector( &file.records[0], WEXPROT_DOMAIN_BACKUP, WEXPROT_ACTIVE, payload, 3 ), "add" );
    wexprot_remove_protector( &file.records[0], 1 );
    wexprot_remove_protector( &file.records[0], 9 );
    ok( file.records[0].count == 2 && file.records[0].protectors[1].type == WEXPROT_DOMAIN_BACKUP &&
        file.records[0].protectors[1].len == 3, "remove" );
    ok( !wexprot_write( &file, &out, &out_size ), "write" );
    ok( out_size == size + 44 + 8 + sizeof(payload) + 8 + 3, "%zu bytes", out_size );
    ok( round_trip( out, out_size ), "the changed file does not read back" );
    wexprot_free_data( out, out_size );

    /* never a file the server would refuse for its size */
    big = calloc( 1, WEXPROT_MAX );
    ok( !wexprot_add_protector( &file.records[0], 9, 0, big, WEXPROT_MAX - 100 ), "add a long one" );
    ok( wexprot_write( &file, &out, &out_size ) && !out, "a file over the limit is written" );
    ok( wexprot_add_protector( &file.records[0], 9, 0, big, WEXPROT_MAX + 1 ), "a payload over the limit is taken" );
    free( big );
    wexprot_free( &file );

    /* a new file */
    ok( wexprot_init( &file, sid, sizeof(sid) - 4 ), "a SID of a wrong length is taken" );
    ok( !wexprot_init( &file, sid, sizeof(sid) ) && !wexprot_add_record( &file, id, 1, kcv ) &&
        !wexprot_add_protector( &file.records[0], WEXPROT_FILE, WEXPROT_ACTIVE, big = calloc( 1, 32 ), 32 ) &&
        !wexprot_write( &file, &out, &out_size ), "a new file" );
    free( big );
    ok( out_size == size && !memcmp( out, buf, 12 + sizeof(sid) + 4 ), "a new file is not laid out as the server's" );
    wexprot_free_data( out, out_size );
    wexprot_free( &file );
}

static int show( const char *name )
{
    static uint8_t buf[WEXPROT_MAX + 1];
    struct wexprot file;
    size_t size;
    uint32_t i, j;
    FILE *f;
    int ret;

    if (!(f = fopen( name, "rb" ))) { perror( name ); return 2; }
    size = fread( buf, 1, sizeof(buf), f );
    fclose( f );
    if (wexprot_parse( &file, buf, size, NULL, 0 )) { printf( "not a valid file\n" ); return 1; }
    for (i = 0; i < file.count; i++)
    {
        printf( "record %u id=", i );
        for (j = 0; j < WEXPROT_ID_SIZE; j++) printf( "%02x", file.records[i].id[j] );
        for (j = 0; j < file.records[i].count; j++)
            printf( " type=%u state=%u len=%u", file.records[i].protectors[j].type,
                    file.records[i].protectors[j].state, file.records[i].protectors[j].len );
        printf( "\n" );
    }
    wexprot_free( &file );
    ret = round_trip( buf, size );
    printf( "round trip %s\n", ret ? "ok" : "DIFFERS" );
    explicit_bzero( buf, sizeof(buf) );
    return !ret;
}

int main( int argc, char **argv )
{
    if (argc == 2) return show( argv[1] );
    run_tests();
    printf( "wexprot: %d checks, %d failures\n", checks, failures );
    return failures != 0;
}
