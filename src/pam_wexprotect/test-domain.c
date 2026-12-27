/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The part of a domain account's recovery service in the tests of pam_wexprotect, without a domain controller.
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

/* What a domain account's recovery service will do, for test-pam.sh, as the account itself and without a controller. Prints words and numbers, never a key.
 *   test-domain SID FOLDER copy     adds a made-up copy to the current record, and confirms it with the secret of its "file" protector or of the keyring
 *   test-domain SID FOLDER kept     is there a kept key of a password?
 *   test-domain SID FOLDER finish   uses the kept key for the current record, whose secret is in FOLDER/secret (the test's own), and drops it
 *   test-domain SID FOLDER secret   writes the current record's secret into FOLDER/secret
 */

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "keyring.h"
#include "protect.h"

static int no_key( void *arg, const uint8_t id[16], const uint8_t secret[32] ) { (void)arg; (void)id; (void)secret; return 0; }
static int no_remove( void *arg ) { (void)arg; return 0; }
static int no_get( void *arg, const uint8_t id[16], uint8_t secret[32] ) { (void)arg; (void)id; (void)secret; return -1; }
static void no_keep( void *arg, const struct protect_kek *kek ) { (void)arg; (void)kek; }
static void no_recover( void *arg, enum protect_recover why ) { (void)arg; (void)why; }

int main( int argc, char **argv )
{
    static uint8_t buf[WEXPROT_MAX];
    uint8_t secret[32], kcv[16], copy[428] = { 3 };
    struct protect ctx = { .add_key = no_key, .remove_keys = no_remove, .domain = 1, .get_key = no_get, .keep_kek = no_keep, .recover = no_recover };
    struct protect_kek kek;
    struct wexprot file;
    int dir, fd, have = 0;
    ssize_t size;
    uint32_t i;

    if (argc != 4 || protect_init() || (dir = open( argv[2], O_RDONLY | O_DIRECTORY )) == -1) return 2;
    if (!strcmp( argv[3], "kept" ))
    {
        printf( "kept=%s\n", keyring_get_pending( argv[1], &kek, sizeof(kek) ) ? "no" : "yes" );
        explicit_bzero( &kek, sizeof(kek) );
        return 0;
    }
    if ((fd = openat( dir, argv[1], O_RDONLY )) == -1 || (size = read( fd, buf, sizeof(buf) )) <= 0 || wexprot_parse( &file, buf, size, NULL, 0 ) || !file.count) return 2;
    close( fd );
    ctx.sid = file.sid; ctx.sid_len = file.sid_len; ctx.name = argv[1];
    if (!strcmp( argv[3], "finish" )) have = (fd = openat( dir, "secret", O_RDONLY )) != -1 && read( fd, secret, 32 ) == 32;
    else
    {
        for (i = 0; i < file.records[0].count && !have; i++)
            if (file.records[0].protectors[i].type == WEXPROT_FILE && (have = file.records[0].protectors[i].len == 32))
                memcpy( secret, file.records[0].protectors[i].payload, 32 );
        if (!have) have = !keyring_get( argv[1], file.records[0].id, secret );
    }
    if (!have) { printf( "no secret\n" ); return 1; }
    protect_kcv( secret, kcv );
    if (memcmp( kcv, file.records[0].kcv, 16 )) { printf( "wrong secret\n" ); return 1; }
    if (!strcmp( argv[3], "secret" ))
        return (fd = openat( dir, "secret", O_WRONLY | O_CREAT | O_TRUNC, 0600 )) == -1 || write( fd, secret, 32 ) != 32;
    if (!strcmp( argv[3], "copy" ))
        return protect_add_backup( &ctx, dir, file.records[0].id, copy, sizeof(copy) ) || protect_confirm_backup( &ctx, dir, file.records[0].id, copy, sizeof(copy), secret );
    if (!strcmp( argv[3], "finish" ))
    {
        if (keyring_prepare() || keyring_get_pending( argv[1], &kek, sizeof(kek) )) { printf( "no kept key\n" ); return 1; }
        return protect_use_kek( &ctx, dir, file.records[0].id, secret, &kek ) || keyring_drop_pending( argv[1] );
    }
    return 2;
}
