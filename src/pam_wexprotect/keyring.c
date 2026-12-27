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

/* System calls, no library: libkeyutils would be one more thing in every logon process */

#include <errno.h>
#include <linux/keyctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "keyring.h"

/* the possessor may do anything; the uid may view, read and search (N1): its server usually does not possess the key */
#define POSSESSOR_ALL 0x3f000000u
#define USER_VIEW     0x00010000u
#define USER_READ     0x00020000u
#define USER_SEARCH   0x00080000u

static long keyctl( int op, unsigned long a, unsigned long b, unsigned long c, unsigned long d )
{
    return syscall( SYS_keyctl, op, a, b, c, d );
}

int keyring_prepare(void)
{
    /* a session keyring of this process's own, with the user keyring in it */
    if (keyctl( KEYCTL_JOIN_SESSION_KEYRING, 0, 0, 0, 0 ) == -1) return -1;
    return keyctl( KEYCTL_LINK, KEY_SPEC_USER_KEYRING, KEY_SPEC_SESSION_KEYRING, 0, 0 ) == -1 ? -1 : 0;
}

/* the description of a secret's key (ID) or of the kept one (NULL) */
static int describe( char desc[160], const char *sid_name, const uint8_t *id )
{
    int len = snprintf( desc, 160, "%s%s%s", id ? KEYRING_PREFIX : KEYRING_PENDING, sid_name, id ? ":" : "" ), i;

    if (len < 0 || len + 32 >= 160)
    {
        errno = ENAMETOOLONG;
        return -1;
    }
    for (i = 0; id && i < 16; i++) len += sprintf( desc + len, "%02x", id[i] );
    return 0;
}

static int add( const char *desc, const void *data, size_t size )
{
    long key;
    int err;

    if ((key = syscall( SYS_add_key, "user", desc, data, size, KEY_SPEC_USER_KEYRING )) == -1) return -1;
    if (keyctl( KEYCTL_SETPERM, key, POSSESSOR_ALL | USER_VIEW | USER_READ | USER_SEARCH, 0, 0 ) != -1) return 0;
    /* a key the server cannot read is worth nothing */
    err = errno;
    keyctl( KEYCTL_UNLINK, key, KEY_SPEC_USER_KEYRING, 0, 0 );
    errno = err;
    return -1;
}

/* exactly SIZE bytes; 0 on success */
static int get( const char *desc, void *data, size_t size )
{
    uint8_t buf[128];
    long key, got = -1;

    if (size >= sizeof(buf)) return -1;
    if ((key = keyctl( KEYCTL_SEARCH, KEY_SPEC_USER_KEYRING, (unsigned long)"user", (unsigned long)desc, 0 )) != -1)
        got = keyctl( KEYCTL_READ, key, (unsigned long)buf, sizeof(buf), 0 );
    if (got == (long)size) memcpy( data, buf, size );
    explicit_bzero( buf, sizeof(buf) );
    return got == (long)size ? 0 : -1;
}

int keyring_add( const char *sid_name, const uint8_t id[16], const uint8_t secret[32] )
{
    char desc[160];

    return describe( desc, sid_name, id ) ? -1 : add( desc, secret, 32 );
}

int keyring_get( const char *sid_name, const uint8_t id[16], uint8_t secret[32] )
{
    char desc[160];

    return describe( desc, sid_name, id ) ? -1 : get( desc, secret, 32 );
}

int keyring_keep_pending( const char *sid_name, const void *data, size_t size )
{
    char desc[160];

    return describe( desc, sid_name, NULL ) ? -1 : add( desc, data, size );
}

int keyring_get_pending( const char *sid_name, void *data, size_t size )
{
    char desc[160];

    return describe( desc, sid_name, NULL ) ? -1 : get( desc, data, size );
}

int keyring_drop_pending( const char *sid_name )
{
    char desc[160];
    long key;

    if (describe( desc, sid_name, NULL )) return -1;
    if ((key = keyctl( KEYCTL_SEARCH, KEY_SPEC_USER_KEYRING, (unsigned long)"user", (unsigned long)desc, 0 )) == -1) return 0;
    return keyctl( KEYCTL_UNLINK, key, KEY_SPEC_USER_KEYRING, 0, 0 ) == -1 && errno != ENOENT ? -1 : 0;
}

int keyring_remove_all(void)
{
    int32_t *keys = NULL;
    long size = 0, got;
    char desc[256], *p;
    int i, removed = 0, err = 0;

    while ((got = keyctl( KEYCTL_READ, KEY_SPEC_USER_KEYRING, (unsigned long)keys, size, 0 )) > size)
    {
        free( keys );
        size = got + 64;
        if (!(keys = malloc( size ))) return -1;
    }
    if (got < 0)
    {
        free( keys );
        return -1;
    }
    for (i = 0; i < (int)(got / sizeof(*keys)); i++)
    {
        /* "type;uid;gid;perm;description" */
        long len = keyctl( KEYCTL_DESCRIBE, keys[i], (unsigned long)desc, sizeof(desc), 0 );

        if (len <= 0 || len > (long)sizeof(desc) || strncmp( desc, "user;", 5 ) || !(p = strrchr( desc, ';' )) ||
            (strncmp( p + 1, KEYRING_PREFIX, sizeof(KEYRING_PREFIX) - 1 ) && strncmp( p + 1, KEYRING_PENDING, sizeof(KEYRING_PENDING) - 1 )))
            continue;
        /* unlinked, not revoked: that needs only the keyring's write permission, which the uid has (F3) */
        if (keyctl( KEYCTL_UNLINK, keys[i], KEY_SPEC_USER_KEYRING, 0, 0 ) != -1) removed++;
        else if (errno != ENOENT) err = errno;  /* (another process of ours was faster) */
    }
    free( keys );
    if (err) errno = err;
    return err ? -1 : removed;
}
