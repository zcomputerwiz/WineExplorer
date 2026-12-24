/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What a process of this uid can read of the opened secrets, by the calls of Wine's server.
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

/* Usage: test-keyring SID FILE: for each record of the account's protector FILE, whether its key is in the user keyring
 * and can be read, and has the record's check value. Prints ids and yes or no, never a key. */

#include <linux/keyctl.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "protect.h"

int main( int argc, char **argv )
{
    static uint8_t buf[WEXPROT_MAX];
    struct wexprot file;
    size_t size, j;
    uint32_t i;
    FILE *f;

    if (argc != 3 || protect_init() || !(f = fopen( argv[2], "rb" ))) return 2;
    size = fread( buf, 1, sizeof(buf), f );
    fclose( f );
    if (wexprot_parse( &file, buf, size, NULL, 0 )) return 2;
    printf( "records=%u\n", file.count );
    for (i = 0; i < file.count; i++)
    {
        uint8_t got[33], kcv[16];
        char desc[160];
        long serial, len = -1;
        int n = snprintf( desc, sizeof(desc), "wex:protect:%s:", argv[1] );

        for (j = 0; j < 16; j++) n += sprintf( desc + n, "%02x", file.records[i].id[j] );
        if ((serial = syscall( SYS_keyctl, KEYCTL_SEARCH, KEY_SPEC_USER_KEYRING, "user", desc, 0 )) != -1)
            len = syscall( SYS_keyctl, KEYCTL_READ, serial, got, sizeof(got), 0 );
        if (len == 32) protect_kcv( got, kcv );
        printf( "record=%u open=%s", i, len != 32 ? "no" : memcmp( kcv, file.records[i].kcv, 16 ) ? "WRONG" : "yes" );
        for (j = 0; j < file.records[i].count; j++)
            printf( " %s%s", file.records[i].protectors[j].type == WEXPROT_PASSWORD ? "password" :
                    file.records[i].protectors[j].type == WEXPROT_FILE ? "file" :
                    file.records[i].protectors[j].type == WEXPROT_LINK ? "link" :
                    file.records[i].protectors[j].type == WEXPROT_DOMAIN_BACKUP ? "copy" : "other",
                    file.records[i].protectors[j].state == WEXPROT_PENDING ? "(pending)" :
                    file.records[i].protectors[j].state == WEXPROT_KEPT ? "(kept)" : "" );
        printf( "\n" );
        explicit_bzero( got, sizeof(got) );
    }
    wexprot_free( &file );
    explicit_bzero( buf, sizeof(buf) );
    return 0;
}
