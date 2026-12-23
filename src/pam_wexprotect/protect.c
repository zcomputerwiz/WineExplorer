/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * An account's CryptProtectData secret and its logon password (docs/DPAPI_SECRETS.md 4.8, 4.10).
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

/* The file is read without the folder lock (writers replace it whole). Every key derivation is done before the lock is
 * taken, which covers one read, compare and write of the file and nothing else (4.10.1): Wine's server gives up on a
 * busy lock after 2 s. */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <sodium.h>

#include "protect.h"

/* the "password" protector's payload (4.10.4), little endian */
#define KDF_ARGON2ID 1
#define SALT_SIZE    crypto_pwhash_SALTBYTES
#define NONCE_SIZE   crypto_aead_xchacha20poly1305_ietf_NPUBBYTES
#define STAMP_SIZE   16
#define SEALED_SIZE  (WEXPROT_SECRET_SIZE + crypto_aead_xchacha20poly1305_ietf_ABYTES)
#define OFF_KDF      0
#define OFF_OPS      2
#define OFF_MEM      6
#define OFF_SALT     10
#define OFF_NONCE    (OFF_SALT + SALT_SIZE)
#define OFF_STAMP    (OFF_NONCE + NONCE_SIZE)
#define OFF_SEALED   (OFF_STAMP + STAMP_SIZE)
#define PASSWORD_PAYLOAD_SIZE (OFF_SEALED + SEALED_SIZE)

/* the "link" protector's: the newer record's id, a nonce, the sealed secret */
#define LINK_NONCE   WEXPROT_ID_SIZE
#define LINK_SEALED  (LINK_NONCE + NONCE_SIZE)
#define LINK_PAYLOAD_SIZE (LINK_SEALED + SEALED_SIZE)

_Static_assert( SALT_SIZE == 16 && NONCE_SIZE == 24 && PASSWORD_PAYLOAD_SIZE == 114, "the file's layout" );

/* a record that is open in this logon */
struct opened
{
    int     yes;
    int     tried;      /* with this logon's password */
    int     by_link;    /* the link of an earlier logon opened it, so that one is good */
    int     by_file;    /* a "file" protector of its own opened it */
    uint8_t secret[WEXPROT_SECRET_SIZE];
};

struct work
{
    const struct protect *ctx;
    int                   dir_fd;
    uint8_t              *data;       /* the file as it was read (snapshot A) */
    size_t                size;       /* 0: there is none */
    struct wexprot        file;
    unsigned int          start;      /* ms */
    unsigned int          slowest;    /* the slowest derivation so far, ms */
    struct opened        *opened;     /* one per record of the file, in its order */
    int                   derived;    /* how many */
    int                   raced;      /* someone else had changed the file before it was written */
};

static void __attribute__((format(printf, 2, 3))) report( const struct protect *ctx, const char *format, ... )
{
    char msg[256];
    va_list args;

    if (!ctx->log) return;
    va_start( args, format );
    vsnprintf( msg, sizeof(msg), format, args );
    va_end( args );
    ctx->log( ctx->arg, msg );
}

static unsigned int now_ms(void)
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1000u + ts.tv_nsec / 1000000;
}

static uint32_t get_u32( const uint8_t *p )
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put_u32( uint8_t *p, uint32_t val )
{
    p[0] = val; p[1] = val >> 8; p[2] = val >> 16; p[3] = val >> 24;
}

int protect_init(void)
{
    return sodium_init() < 0 ? -1 : 0;
}

int protect_shadow_digest( const char *sp_pwdp, uint8_t out[PROTECT_DIGEST_SIZE] )
{
    static const char label[] = "wex-pwstamp";
    crypto_hash_sha256_state state;

    if (!sp_pwdp || !*sp_pwdp || *sp_pwdp == '!' || *sp_pwdp == '*') return 0;
    crypto_hash_sha256_init( &state );
    crypto_hash_sha256_update( &state, (const uint8_t *)label, sizeof(label) - 1 );
    crypto_hash_sha256_update( &state, (const uint8_t *)sp_pwdp, strlen( sp_pwdp ) );
    crypto_hash_sha256_final( &state, out );
    sodium_memzero( &state, sizeof(state) );
    return 1;
}

static void hmac16( const uint8_t *key, size_t key_len, const void *data, size_t len, uint8_t out[16] )
{
    crypto_auth_hmacsha256_state state;
    uint8_t mac[crypto_auth_hmacsha256_BYTES];

    crypto_auth_hmacsha256_init( &state, key, key_len );
    crypto_auth_hmacsha256_update( &state, data, len );
    crypto_auth_hmacsha256_final( &state, mac );
    memcpy( out, mac, 16 );
    sodium_memzero( &state, sizeof(state) );
    sodium_memzero( mac, sizeof(mac) );
}

void protect_kcv( const uint8_t secret[WEXPROT_SECRET_SIZE], uint8_t kcv[WEXPROT_KCV_SIZE] )
{
    hmac16( secret, WEXPROT_SECRET_SIZE, "wex-kcv", 7, kcv );
}

/* the shadow entry as this protector knows it; all zero without one */
static void make_stamp( const struct protect *ctx, const uint8_t salt[SALT_SIZE], uint8_t stamp[STAMP_SIZE] )
{
    if (ctx->digest) hmac16( salt, SALT_SIZE, ctx->digest, PROTECT_DIGEST_SIZE, stamp );
    else memset( stamp, 0, STAMP_SIZE );
}

static int is_password( const struct wexprot_protector *prot )
{
    return prot->type == WEXPROT_PASSWORD && prot->len == PASSWORD_PAYLOAD_SIZE &&
           (prot->state == WEXPROT_ACTIVE || prot->state == WEXPROT_PENDING);
}

/* has the shadow entry changed since this protector last opened? Unknown (no entry now or then) is no */
static int stamp_differs( const struct protect *ctx, const struct wexprot_protector *prot )
{
    uint8_t stamp[STAMP_SIZE];

    if (!ctx->digest || sodium_is_zero( prot->payload + OFF_STAMP, STAMP_SIZE )) return 0;
    make_stamp( ctx, prot->payload + OFF_SALT, stamp );
    return memcmp( stamp, prot->payload + OFF_STAMP, STAMP_SIZE ) != 0;
}

/* is there time for one more derivation (S1)? The first is always made */
static int have_time( const struct work *w )
{
    if (!w->ctx->budget_ms || !w->derived) return 1;
    return now_ms() - w->start + w->slowest + w->slowest / 2 <= w->ctx->budget_ms;
}

static int derive( struct work *w, const char *password, const uint8_t salt[SALT_SIZE], unsigned int ops,
                   unsigned int mem, uint8_t key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES] )
{
    unsigned int start = now_ms(), took;
    int ret;

    ret = crypto_pwhash( key, crypto_aead_xchacha20poly1305_ietf_KEYBYTES, password, strlen( password ), salt, ops,
                         (size_t)mem * 1024, crypto_pwhash_ALG_ARGON2ID13 );
    took = now_ms() - start;
    if (took > w->slowest) w->slowest = took;
    w->derived++;
    return ret;
}

/* what a protector's encryption is bound to: the file's header, the record and the type */
static size_t associated( const struct wexprot *file, const uint8_t id[WEXPROT_ID_SIZE], uint8_t type,
                          uint8_t out[WEXPROT_HEADER_MAX + WEXPROT_ID_SIZE + 2] )
{
    size_t len = wexprot_header( file, out );

    memcpy( out + len, id, WEXPROT_ID_SIZE );
    len += WEXPROT_ID_SIZE;
    out[len++] = type;
    out[len++] = 0;
    return len;
}

/* a new "password" protector's payload; 0 on success */
static int seal( struct work *w, const uint8_t id[WEXPROT_ID_SIZE], const uint8_t secret[WEXPROT_SECRET_SIZE],
                 const char *password, uint8_t payload[PASSWORD_PAYLOAD_SIZE] )
{
    uint8_t key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES], ad[WEXPROT_HEADER_MAX + WEXPROT_ID_SIZE + 2];
    unsigned int ops = w->ctx->opslimit ? w->ctx->opslimit : PROTECT_OPSLIMIT;
    unsigned int mem = w->ctx->memlimit ? w->ctx->memlimit : PROTECT_MEMLIMIT;
    int ret;

    payload[OFF_KDF] = KDF_ARGON2ID;
    payload[OFF_KDF + 1] = 0;
    put_u32( payload + OFF_OPS, ops );
    put_u32( payload + OFF_MEM, mem );
    randombytes_buf( payload + OFF_SALT, SALT_SIZE );
    randombytes_buf( payload + OFF_NONCE, NONCE_SIZE );
    make_stamp( w->ctx, payload + OFF_SALT, payload + OFF_STAMP );
    if (!(ret = derive( w, password, payload + OFF_SALT, ops, mem, key )))
        ret = crypto_aead_xchacha20poly1305_ietf_encrypt( payload + OFF_SEALED, NULL, secret, WEXPROT_SECRET_SIZE, ad,
                                                          associated( &w->file, id, WEXPROT_PASSWORD, ad ), NULL,
                                                          payload + OFF_NONCE, key );
    sodium_memzero( key, sizeof(key) );
    return ret;
}

/* open a "password" protector; 0 when the password is its own and the secret is the record's */
static int unseal( struct work *w, const struct wexprot_record *rec, const struct wexprot_protector *prot,
                   const char *password, uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    uint8_t key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES], ad[WEXPROT_HEADER_MAX + WEXPROT_ID_SIZE + 2];
    uint8_t kcv[WEXPROT_KCV_SIZE];
    uint32_t ops = get_u32( prot->payload + OFF_OPS ), mem = get_u32( prot->payload + OFF_MEM );
    int ret = -1;

    if (prot->payload[OFF_KDF] != KDF_ARGON2ID || prot->payload[OFF_KDF + 1] || !ops || ops > PROTECT_OPSLIMIT_MAX ||
        mem < crypto_pwhash_MEMLIMIT_MIN / 1024 || mem > PROTECT_MEMLIMIT_MAX)
    {
        report( w->ctx, "a password protector with unknown or excessive limits is skipped" );
        return -1;
    }
    if (!derive( w, password, prot->payload + OFF_SALT, ops, mem, key ) &&
        !crypto_aead_xchacha20poly1305_ietf_decrypt( secret, NULL, NULL, prot->payload + OFF_SEALED, SEALED_SIZE, ad,
                                                     associated( &w->file, rec->id, WEXPROT_PASSWORD, ad ),
                                                     prot->payload + OFF_NONCE, key ))
    {
        protect_kcv( secret, kcv );
        if (!sodium_memcmp( kcv, rec->kcv, sizeof(kcv) )) ret = 0;
        else sodium_memzero( secret, WEXPROT_SECRET_SIZE );
    }
    sodium_memzero( key, sizeof(key) );
    return ret;
}

/* the protector of REC that PASSWORD opens: the active one first, then a pending one; -1 for none. *skipped: there was
 * no time to try them all */
static int open_with_password( struct work *w, const struct wexprot_record *rec, const char *password,
                               uint8_t secret[WEXPROT_SECRET_SIZE], int *skipped )
{
    uint32_t i, state;

    for (state = WEXPROT_ACTIVE; state <= WEXPROT_PENDING; state++)
    {
        for (i = 0; i < rec->count; i++)
        {
            if (!is_password( &rec->protectors[i] ) || rec->protectors[i].state != state) continue;
            if (!have_time( w )) { *skipped = 1; return -1; }
            if (!unseal( w, rec, &rec->protectors[i], password, secret )) return i;
        }
    }
    return -1;
}

/* the secret of a "file" protector whose check value is right */
static int open_from_file( const struct wexprot_record *rec, uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    uint8_t kcv[WEXPROT_KCV_SIZE];
    uint32_t i;

    for (i = 0; i < rec->count; i++)
    {
        const struct wexprot_protector *prot = &rec->protectors[i];

        if (prot->type != WEXPROT_FILE || prot->state > WEXPROT_KEPT || prot->len != WEXPROT_SECRET_SIZE) continue;
        protect_kcv( prot->payload, kcv );
        if (sodium_memcmp( kcv, rec->kcv, sizeof(kcv) )) continue;
        memcpy( secret, prot->payload, WEXPROT_SECRET_SIZE );
        return 0;
    }
    return -1;
}

/* ---- the folder and the file ---- */

int protect_open_folder( int home_fd, int create )
{
    char path[] = PROTECT_FOLDER, *part, *save;
    int fd = dup( home_fd ), next;
    struct stat st;

    for (part = strtok_r( path, "/", &save ); part && fd != -1; part = strtok_r( NULL, "/", &save ))
    {
        next = openat( fd, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC );
        if (next == -1 && errno == ENOENT && create && (!mkdirat( fd, part, 0700 ) || errno == EEXIST))
            next = openat( fd, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC );
        close( fd );
        fd = next;
    }
    if (fd != -1 && (fstat( fd, &st ) || st.st_uid != getuid() || (st.st_mode & (S_IWGRP | S_IWOTH))))
    {
        close( fd );
        errno = EACCES;
        fd = -1;
    }
    return fd;
}

/* the whole file: 1 with *data and *size, 0 when there is none, -1 when it may not be used */
static int read_file( const struct protect *ctx, int dir_fd, uint8_t **data, size_t *size )
{
    struct stat st;
    ssize_t got;
    int fd;

    *data = NULL;
    *size = 0;
    if ((fd = openat( dir_fd, ctx->name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC )) == -1) return errno == ENOENT ? 0 : -1;
    if (!fstat( fd, &st ) && S_ISREG( st.st_mode ) && st.st_uid == getuid() && !(st.st_mode & 077) &&
        st.st_size > 0 && st.st_size <= WEXPROT_MAX && (*data = malloc( st.st_size )))
    {
        got = pread( fd, *data, st.st_size, 0 );
        if (got == st.st_size)
        {
            *size = got;
            close( fd );
            return 1;
        }
        wexprot_free_data( *data, st.st_size );
        *data = NULL;
    }
    close( fd );
    return -1;
}

/* replace the file, or create it (never over one that appeared meanwhile); the caller holds the folder lock */
static int write_file( const struct protect *ctx, int dir_fd, const uint8_t *data, size_t size, int create )
{
    uint8_t rnd[8];
    char tmp[32] = ".tmp-";
    int fd, ok;

    randombytes_buf( rnd, sizeof(rnd) );
    sodium_bin2hex( tmp + 5, sizeof(tmp) - 5, rnd, sizeof(rnd) );
    if ((fd = openat( dir_fd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600 )) == -1) return -1;
    ok = write( fd, data, size ) == (ssize_t)size && !fsync( fd );
    close( fd );
#ifdef PROTECT_TEST_HOOKS
    if (getenv( "WEX_TEST_DIE_BEFORE_RENAME" )) _exit( 77 );
    if (getenv( "WEX_TEST_NO_WRITE" )) ok = 0;
#endif
    if (ok) ok = create ? !linkat( dir_fd, tmp, dir_fd, ctx->name, 0 ) : !renameat( dir_fd, tmp, dir_fd, ctx->name );
    if (!ok || create) unlinkat( dir_fd, tmp, 0 );
    if (ok) fsync( dir_fd );
    return ok ? 0 : -1;
}

/* What a writer that was ended left behind can hold a "file" protector, the secret itself. Every writer has the folder
 * lock, Wine's server too, so under it none of these belongs to anyone */
static void remove_leftovers( int dir_fd )
{
    struct dirent *ent;
    DIR *dir;
    int fd;

    if ((fd = openat( dir_fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1) return;
    if (!(dir = fdopendir( fd )))
    {
        close( fd );
        return;
    }
    while ((ent = readdir( dir ))) if (!strncmp( ent->d_name, ".tmp-", 5 )) unlinkat( dir_fd, ent->d_name, 0 );
    closedir( dir );
}

/* write w->file, if the file is still the one that was read: under the folder lock, with nothing left to derive */
static int commit( struct work *w )
{
    uint8_t *out, *now = NULL;
    size_t out_size, now_size = 0;
    unsigned int start;
    int ret = -1, got;

    if (wexprot_write( &w->file, &out, &out_size ))
    {
        report( w->ctx, "the protector file would be too long: it is left as it is" );
        return -1;
    }
    while (flock( w->dir_fd, LOCK_EX ))
    {
        if (errno == EINTR) continue;
        wexprot_free_data( out, out_size );
        return -1;
    }
    start = now_ms();
    remove_leftovers( w->dir_fd );
    got = read_file( w->ctx, w->dir_fd, &now, &now_size );
    if (got < 0 || now_size != w->size || (now_size && memcmp( now, w->data, now_size )))
    {
        report( w->ctx, "the protector file was changed by someone else: this change is dropped" );
        w->raced = 1;
    }
    else if (!(ret = write_file( w->ctx, w->dir_fd, out, out_size, !w->size )))
        report( w->ctx, "the protector file is written; the folder was locked for %u ms", now_ms() - start );
    else
        report( w->ctx, "the protector file cannot be written (error %d)", errno );
    flock( w->dir_fd, LOCK_UN );
    wexprot_free_data( now, now_size );
    if (ret) wexprot_free_data( out, out_size );
    else
    {
        /* what the next change of this logon starts from */
        wexprot_free_data( w->data, w->size );
        w->data = out;
        w->size = out_size;
    }
    return ret;
}

/* ---- the two entry points ---- */

/* read the file; -1 when there is one that may not be used */
static int start( struct work *w, const struct protect *ctx, int dir_fd )
{
    int got;

    memset( w, 0, sizeof(*w) );
    w->ctx = ctx;
    w->dir_fd = dir_fd;
    w->start = now_ms();
    if (!(got = read_file( ctx, dir_fd, &w->data, &w->size ))) return wexprot_init( &w->file, ctx->sid, ctx->sid_len );
    if (got > 0 && !wexprot_parse( &w->file, w->data, w->size, ctx->sid, ctx->sid_len ))
    {
        if ((w->opened = calloc( w->file.count + 1, sizeof(*w->opened) ))) return 0;  /* one more for a new record */
        wexprot_free( &w->file );
    }
    report( ctx, "the protector file is not valid: it is left as it is" );
    wexprot_free_data( w->data, w->size );
    return -1;
}

static void finish( struct work *w )
{
    if (w->opened) sodium_memzero( w->opened, w->file.count * sizeof(*w->opened) );
    free( w->opened );
    wexprot_free( &w->file );
    wexprot_free_data( w->data, w->size );
}

/* a new current record for a new secret, with the password's protector; the old records become the history */
static int add_new_secret( struct work *w, const char *password, uint8_t secret[WEXPROT_SECRET_SIZE], int with_file )
{
    uint8_t id[WEXPROT_ID_SIZE], kcv[WEXPROT_KCV_SIZE], payload[PASSWORD_PAYLOAD_SIZE];

    randombytes_buf( secret, WEXPROT_SECRET_SIZE );
    randombytes_buf( id, sizeof(id) );
    protect_kcv( secret, kcv );
    if (seal( w, id, secret, password, payload ) || wexprot_add_record( &w->file, id, time( NULL ), kcv )) return -1;
    if (wexprot_add_protector( &w->file.records[0], WEXPROT_PASSWORD, WEXPROT_ACTIVE, payload, sizeof(payload) )) return -1;
    /* a new account's: a net until the password has opened the secret at a later logon (D3, S2) */
    if (with_file && wexprot_add_protector( &w->file.records[0], WEXPROT_FILE, WEXPROT_ACTIVE, secret, WEXPROT_SECRET_SIZE ))
        return -1;
    return 0;
}

/* the same for an account without a password: only a "file" protector, never a key from an empty string */
static int add_new_blank_secret( struct work *w, uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    uint8_t id[WEXPROT_ID_SIZE], kcv[WEXPROT_KCV_SIZE];

    randombytes_buf( secret, WEXPROT_SECRET_SIZE );
    randombytes_buf( id, sizeof(id) );
    protect_kcv( secret, kcv );
    if (wexprot_add_record( &w->file, id, time( NULL ), kcv )) return -1;
    return wexprot_add_protector( &w->file.records[0], WEXPROT_FILE, WEXPROT_ACTIVE, secret, WEXPROT_SECRET_SIZE ) ? -1 : 0;
}

/* ---- kept protectors (automatic logon, 4.11) ---- */

static int is_kept( const struct wexprot_protector *prot )
{
    return prot->type == WEXPROT_FILE && prot->state == WEXPROT_KEPT;
}

static int has_kept( const struct wexprot_record *rec )
{
    uint32_t i;

    for (i = 0; i < rec->count; i++) if (is_kept( &rec->protectors[i] )) return 1;
    return 0;
}

/* The record's "file" protector becomes a kept one, in place, or it gets one: one, and no other beside it. The caller has
 * made sure that the record has a password or a link protector too. 1 when something changed */
static int keep_file_protector( struct wexprot_record *rec, const uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    int found = 0, changed = 0;
    uint32_t i;

    for (i = rec->count; i-- > 0;)
    {
        struct wexprot_protector *prot = &rec->protectors[i];

        if (prot->type != WEXPROT_FILE) continue;
        if (!found && prot->len == WEXPROT_SECRET_SIZE && !sodium_memcmp( prot->payload, secret, WEXPROT_SECRET_SIZE ))
        {
            found = 1;
            if (prot->state == WEXPROT_KEPT) continue;
            prot->state = WEXPROT_KEPT;
        }
        else wexprot_remove_protector( rec, i );
        changed = 1;
    }
    if (!found && !wexprot_add_protector( rec, WEXPROT_FILE, WEXPROT_KEPT, secret, WEXPROT_SECRET_SIZE )) changed = 1;
    return changed;
}

/* the kept protectors of the records from FIRST on go, but never a record's last protector. 1 when something changed */
static int remove_kept( struct work *w, uint32_t first )
{
    int changed = 0;
    uint32_t i, j;

    for (i = first; i < w->file.count; i++)
    {
        struct wexprot_record *rec = &w->file.records[i];

        for (j = rec->count; j-- > 0;)
        {
            if (!is_kept( &rec->protectors[j] ) || rec->count < 2) continue;
            wexprot_remove_protector( rec, j );
            changed = 1;
        }
    }
    return changed;
}

/* the current record opened with its password protector INDEX: what it makes superfluous goes, its stamp follows the
 * shadow entry. 1 when the file has to be written */
static int tidy_current( struct work *w, uint32_t index )
{
    struct wexprot_record *rec = &w->file.records[0];
    struct wexprot_protector *prot = &rec->protectors[index];
    uint8_t stamp[STAMP_SIZE];
    int changed = 0;
    uint32_t i;

    if (w->ctx->digest)
    {
        make_stamp( w->ctx, prot->payload + OFF_SALT, stamp );
        if (memcmp( stamp, prot->payload + OFF_STAMP, STAMP_SIZE ))
        {
            memcpy( prot->payload + OFF_STAMP, stamp, STAMP_SIZE );
            changed = 1;
        }
    }
    /* a pending one opened: the password change that followed it did not take effect, so its successor is no proof */
    if (prot->state != WEXPROT_ACTIVE) return changed;
    for (i = rec->count; i-- > 0;)
    {
        if (i == index) continue;
        if (rec->protectors[i].type != WEXPROT_FILE && !is_password( &rec->protectors[i] )) continue;
        if (rec->protectors[i].type == WEXPROT_FILE && w->ctx->automatic == PROTECT_AUTOMATIC_YES) continue;
        if (is_kept( &rec->protectors[i] ) && w->ctx->automatic != PROTECT_AUTOMATIC_NO) continue;
        wexprot_remove_protector( rec, i );
        if (i < index) index--;
        changed = 1;
    }
    if (w->ctx->automatic == PROTECT_AUTOMATIC_YES) changed |= keep_file_protector( rec, w->opened[0].secret );
    return changed;
}

/* may the password protectors that did not open be given up? Only on a signal (P1 c, F1, S4) */
static int password_was_reset( const struct work *w )
{
    const struct wexprot_record *rec = &w->file.records[0];
    uint32_t i, count = 0;

    for (i = 0; i < rec->count; i++)
    {
        if (!is_password( &rec->protectors[i] )) continue;
        if (!stamp_differs( w->ctx, &rec->protectors[i] )) return 0;
        count++;
    }
    return count != 0;
}

/* A reset is seen: what other logons of this account have put into the keyring goes, all of it and first, so that a process that is
 * ended after this leaves the data closed. What opens is given out again afterwards. The logoff step cannot do it: the user's
 * manager stays for ten seconds after the last session, or for ever with linger (4.10.3) */
static void take_keys_back( const struct work *w )
{
#ifdef PROTECT_TEST_HOOKS
    if (getenv( "WEX_TEST_SLOW_RESET" )) { unsetenv( "WEX_TEST_SLOW_RESET" ); usleep( 500000 ); }
#endif
    if (w->ctx->remove_keys( w->ctx->arg )) report( w->ctx, "the older keys cannot be taken out of the keyring (error %d)", errno );
}

/* ---- the older records (F1) ----
 * The password that opens one is needed once: from then on it is sealed with the current record's secret too, so every
 * later logon opens it with the current one, whatever the password is by then. A reset breaks that where it must: the
 * current record does not open, a new one takes its place, and what was linked to the old one stays closed with it. */

static void link_key( const uint8_t secret[WEXPROT_SECRET_SIZE], uint8_t key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES] )
{
    static const char label[] = "wex-history";
    crypto_auth_hmacsha256_state state;

    crypto_auth_hmacsha256_init( &state, secret, WEXPROT_SECRET_SIZE );
    crypto_auth_hmacsha256_update( &state, (const uint8_t *)label, sizeof(label) - 1 );
    crypto_auth_hmacsha256_final( &state, key );
    sodium_memzero( &state, sizeof(state) );
}

static int is_link( const struct wexprot_protector *prot )
{
    return prot->type == WEXPROT_LINK && prot->state == WEXPROT_ACTIVE && prot->len == LINK_PAYLOAD_SIZE;
}

/* open record I with the link protectors to records that are open */
static int follow_link( struct work *w, uint32_t i )
{
    uint8_t key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES], ad[WEXPROT_HEADER_MAX + WEXPROT_ID_SIZE + 2];
    const struct wexprot_record *rec = &w->file.records[i];
    uint8_t kcv[WEXPROT_KCV_SIZE];
    uint32_t j, k;
    int ret = 0;

    for (j = 0; j < rec->count && !ret; j++)
    {
        const uint8_t *payload = rec->protectors[j].payload;

        if (!is_link( &rec->protectors[j] )) continue;
        for (k = 0; k < w->file.count; k++)
            if (k != i && w->opened[k].yes && !memcmp( w->file.records[k].id, payload, WEXPROT_ID_SIZE )) break;
        if (k == w->file.count) continue;
        link_key( w->opened[k].secret, key );
        if (crypto_aead_xchacha20poly1305_ietf_decrypt( w->opened[i].secret, NULL, NULL, payload + LINK_SEALED, SEALED_SIZE,
                                                        ad, associated( &w->file, rec->id, WEXPROT_LINK, ad ),
                                                        payload + LINK_NONCE, key ))
            continue;
        protect_kcv( w->opened[i].secret, kcv );
        if (!sodium_memcmp( kcv, rec->kcv, sizeof(kcv) )) ret = 1;
        else sodium_memzero( w->opened[i].secret, WEXPROT_SECRET_SIZE );
    }
    sodium_memzero( key, sizeof(key) );
    return ret;
}

/* seal record I's secret with the current record's, instead of any link it had */
enum link_result { LINK_FAILED, LINK_THERE, LINK_MADE };
static enum link_result make_link( struct work *w, uint32_t i )
{
    uint8_t key[crypto_aead_xchacha20poly1305_ietf_KEYBYTES], ad[WEXPROT_HEADER_MAX + WEXPROT_ID_SIZE + 2];
    struct wexprot_record *rec = &w->file.records[i];
    uint8_t payload[LINK_PAYLOAD_SIZE];
    uint32_t j;

    for (j = 0; j < rec->count; j++)
        if (is_link( &rec->protectors[j] ) && !memcmp( rec->protectors[j].payload, w->file.records[0].id, WEXPROT_ID_SIZE ))
            return LINK_THERE;
    memcpy( payload, w->file.records[0].id, WEXPROT_ID_SIZE );
    randombytes_buf( payload + LINK_NONCE, NONCE_SIZE );
    link_key( w->opened[0].secret, key );
    crypto_aead_xchacha20poly1305_ietf_encrypt( payload + LINK_SEALED, NULL, w->opened[i].secret, WEXPROT_SECRET_SIZE, ad,
                                                associated( &w->file, rec->id, WEXPROT_LINK, ad ), NULL,
                                                payload + LINK_NONCE, key );
    sodium_memzero( key, sizeof(key) );
    if (wexprot_add_protector( rec, WEXPROT_LINK, WEXPROT_ACTIVE, payload, sizeof(payload) )) return LINK_FAILED;
    for (j = rec->count - 1; j-- > 0;) if (rec->protectors[j].type == WEXPROT_LINK) wexprot_remove_protector( rec, j );
    return LINK_MADE;
}

/* the "file" protectors of a record that has another way to open; the kept ones too with KEPT */
static int drop_file_protectors( struct wexprot_record *rec, int kept )
{
    int changed = 0;
    uint32_t i;

    for (i = rec->count; i-- > 0;)
    {
        if (rec->protectors[i].type != WEXPROT_FILE || (!kept && rec->protectors[i].state == WEXPROT_KEPT)) continue;
        wexprot_remove_protector( rec, i );
        changed = 1;
    }
    return changed;
}

/* A blank password: nobody will follow the links any more (the module does nothing without a password, and Wine's server
 * does not read them), so each older record that is open gets a "file" protector of its own, as the current one does */
static void open_history_without_password( struct work *w )
{
    uint8_t secret[WEXPROT_SECRET_SIZE];
    int progress;
    uint32_t i;

    do
    {
        progress = 0;
        for (i = 1; i < w->file.count; i++)
        {
            if (w->opened[i].yes) continue;
            /* one that opens by a file protector of its own counts too: another may be linked to it */
            if (!follow_link( w, i ) && open_from_file( &w->file.records[i], w->opened[i].secret )) continue;
            w->opened[i].yes = progress = 1;
            if (open_from_file( &w->file.records[i], secret ))
                wexprot_add_protector( &w->file.records[i], WEXPROT_FILE, WEXPROT_ACTIVE, w->opened[i].secret, WEXPROT_SECRET_SIZE );
        }
    } while (progress);
    sodium_memzero( secret, sizeof(secret) );
}

/* The older records: by their links to the open ones; those that stay closed with the password too when WITH_PASSWORD (it
 * may be one they had). What opens is given out, and linked to the current record when that is open. BOUND: the password
 * opened the current record itself, ACTIVE: with its active protector. 1 when the file has to be written */
static int open_history( struct work *w, const char *password, int with_password, int bound, int active )
{
    enum protect_automatic automatic = w->ctx->automatic;
    enum link_result link;
    uint32_t i, count = 0, tried = 0;
    int progress, skipped = 0, changed = 0, index;

    do
    {
        progress = 0;
        for (i = 1; i < w->file.count; i++)
        {
            if (w->opened[i].yes) continue;
            if (follow_link( w, i )) w->opened[i].by_link = 1;
            else if (open_from_file( &w->file.records[i], w->opened[i].secret )) continue;
            else w->opened[i].by_file = 1;
            w->opened[i].yes = progress = 1;
        }
        if (progress || !with_password) continue;
        /* the newest that is still closed; what is linked to it follows without a derivation */
        for (i = 1; i < w->file.count && tried < PROTECT_HISTORY_MAX && !skipped && !progress; i++)
        {
            if (w->opened[i].yes || w->opened[i].tried) continue;
            index = open_with_password( w, &w->file.records[i], password, w->opened[i].secret, &skipped );
            w->opened[i].tried = 1;
            tried++;
            if (index >= 0) w->opened[i].yes = progress = 1;
        }
    } while (progress);

    for (i = 1; i < w->file.count; i++)
    {
        if (!w->opened[i].yes) continue;
        if (!w->ctx->add_key( w->ctx->arg, w->file.records[i].id, w->opened[i].secret )) count++;
        link = w->opened[0].yes ? make_link( w, i ) : LINK_FAILED;
        changed |= link == LINK_MADE;
        if (automatic == PROTECT_AUTOMATIC_YES)
        {
            /* (one that only its file protector opened keeps that until its link has opened it) */
            if (active && link != LINK_FAILED && !w->opened[i].by_file)
                changed |= keep_file_protector( &w->file.records[i], w->opened[i].secret );
        }
        /* made for a blank password (protect_change); the account has one again, and the link has proved itself (D3) */
        else if (bound && w->opened[i].by_link)
            changed |= drop_file_protectors( &w->file.records[i], active && automatic == PROTECT_AUTOMATIC_NO );
    }
    if (skipped) report( w->ctx, "no time to try all older records: they stay closed for this session" );
    if (count) report( w->ctx, "%u older records opened", count );
    return changed;
}

/* 1 when a reset was seen but another logon was faster in making the new record: its key went with the older ones, so the
 * caller tries again with the file as it is now */
static int logon_once( const struct protect *ctx, int dir_fd, const char *password )
{
    uint8_t secret[WEXPROT_SECRET_SIZE], payload[PASSWORD_PAYLOAD_SIZE];
    struct wexprot_record *rec;
    int index, skipped = 0, changed = 0, new_password = 0, active = 0, again = 0;
    struct work w;
    uint32_t i;

    if (start( &w, ctx, dir_fd )) return 0;

    if (!w.file.count)
    {
        /* a new account. The secret is given out only once the file holds it (F2 of the design review) */
        if (!add_new_secret( &w, password, secret, 1 ) && !commit( &w ))
            ctx->add_key( ctx->arg, w.file.records[0].id, secret );
        goto done;
    }

    rec = &w.file.records[0];
    if ((index = open_with_password( &w, rec, password, secret, &skipped )) >= 0)
    {
        ctx->add_key( ctx->arg, rec->id, secret );
        memcpy( w.opened[0].secret, secret, sizeof(secret) );
        w.opened[0].yes = 1;
        active = rec->protectors[index].state == WEXPROT_ACTIVE;
        /* something to tidy: the first logon with a changed password, which an older record may have had */
        changed = new_password = tidy_current( &w, index );
    }
    /* a kept protector is no net for a password set twice, as a new account's is: a reset closes the record (4.11, 5) */
    else if (!(has_kept( rec ) && password_was_reset( &w )) && !open_from_file( rec, secret ))
    {
        ctx->add_key( ctx->arg, rec->id, secret );
        memcpy( w.opened[0].secret, secret, sizeof(secret) );
        w.opened[0].yes = new_password = 1;
        /* no sign of a reset is needed here: nothing can be lost, as the file protector stays until the new one has
         * opened at a later logon (an account whose password was changed between its logon and its session, say) */
        if (skipped || !have_time( &w ))
            report( ctx, "no time to make a password protector at this logon" );
        else if (!seal( &w, rec->id, secret, password, payload ))
        {
            for (i = rec->count; i-- > 0;) if (is_password( &rec->protectors[i] )) wexprot_remove_protector( rec, i );
            if (!wexprot_add_protector( rec, WEXPROT_PASSWORD, WEXPROT_ACTIVE, payload, sizeof(payload) )) changed = 1;
        }
    }
    else if (skipped)
    {
        report( ctx, "no time to try all protectors of the current record" );
        /* the stamps alone say it is a reset: closed, as at an automatic logon. The next logon with time makes a new one */
        if (password_was_reset( &w ))
        {
            take_keys_back( &w );
            if (remove_kept( &w, 0 )) commit( &w );
        }
    }
    else if (!ctx->digest)
        report( ctx, "the password does not open the current record, and the shadow entry cannot be read, so a reset does not "
                "show: nothing is changed (the earlier password opens it again)" );
    else if (!password_was_reset( &w ))
        report( ctx, "the password does not open the current record, and there is no sign of a reset: nothing is changed "
                "(an administrator's reset makes a new one)" );
    else if (!have_time( &w ))
    {
        report( ctx, "no time to make a new record at this logon" );
        take_keys_back( &w );
        if (remove_kept( &w, 0 )) commit( &w );  /* the older secrets are closed all the same */
    }
    else if (take_keys_back( &w ), !add_new_secret( &w, password, secret, 0 ))
    {
        w.opened[1].tried = 1;  /* the records moved on by one, and the old current one is known not to open */
        /* in this write, before the older records are tried: one opened by a kept protector would be linked to the new one */
        remove_kept( &w, 1 );
        if (ctx->automatic == PROTECT_AUTOMATIC_YES) keep_file_protector( &w.file.records[0], secret );
        if (!commit( &w ))
        {
            report( ctx, "the password was reset: a new record is made, the older ones are kept" );
            ctx->add_key( ctx->arg, w.file.records[0].id, secret );
            memcpy( w.opened[0].secret, secret, sizeof(secret) );
            w.opened[0].yes = new_password = 1;
        }
        else if ((again = w.raced)) goto done;
    }

    /* without an open current record its password is tried on the older ones all the same, as Windows opens what it can */
    changed |= open_history( &w, password, new_password || !w.opened[0].yes, index >= 0, active );
    if (changed) commit( &w );

done:
    sodium_memzero( secret, sizeof(secret) );
    sodium_memzero( payload, sizeof(payload) );
    finish( &w );
    return again;
}

void protect_logon( const struct protect *ctx, int dir_fd, const char *password )
{
    if (!password || !*password) return;  /* never a key from an empty string */
    if (logon_once( ctx, dir_fd, password )) logon_once( ctx, dir_fd, password );
}

void protect_change( const struct protect *ctx, int dir_fd, const char *old_password, const char *new_password )
{
    uint8_t secret[WEXPROT_SECRET_SIZE], payload[PASSWORD_PAYLOAD_SIZE];
    struct wexprot_record *rec;
    int index = -1, skipped = 0, blank;
    struct work w;
    uint32_t i, j;

    if (!new_password) return;
    blank = !*new_password;
    if (start( &w, ctx, dir_fd )) return;
    if (!w.file.count) goto done;  /* the next logon makes it */
    rec = &w.file.records[0];

    if (old_password && *old_password) index = open_with_password( &w, rec, old_password, secret, &skipped );
    /* a temporary password after an administrator's reset opens no password protector; the kept one would carry the old secret
     * over to the new password. The next logon makes a new record (4.11, 5) */
    if (index < 0 && has_kept( rec ) && password_was_reset( &w ))
    {
        report( ctx, "the password was reset before this change: nothing is changed, the next logon makes a new record" );
        goto done;
    }
    if (index < 0 && open_from_file( rec, secret ))
    {
        report( ctx, "the old password does not open the current record: nothing is changed" );
        goto done;
    }
    if (!blank && seal( &w, rec->id, secret, new_password, payload )) goto done;

    /* the protector that opened stays, pending, until the new one has opened at a logon; other pending ones go */
    for (i = rec->count; i-- > 0;)
    {
        if (!is_password( &rec->protectors[i] )) continue;
        if (index < 0 || (int)i == index) rec->protectors[i].state = WEXPROT_PENDING;
        else
        {
            wexprot_remove_protector( rec, i );
            if ((int)i < index) index--;
        }
    }
    if (!blank) i = !wexprot_add_protector( rec, WEXPROT_PASSWORD, WEXPROT_ACTIVE, payload, sizeof(payload) );
    else if (open_from_file( rec, payload )) i = !wexprot_add_protector( rec, WEXPROT_FILE, WEXPROT_ACTIVE, secret, sizeof(secret) );
    else i = 1;  /* it has one */
    if (i && blank)
    {
        memcpy( w.opened[0].secret, secret, sizeof(secret) );
        w.opened[0].yes = 1;
        open_history_without_password( &w );
        /* they are the only way in now, and no reset must take them for one that was kept beside a password (C2) */
        for (j = 0; j < w.file.count; j++)
            for (i = 0; i < w.file.records[j].count; i++)
                if (is_kept( &w.file.records[j].protectors[i] )) w.file.records[j].protectors[i].state = WEXPROT_ACTIVE;
        i = 1;
    }
    if (i) commit( &w );

done:
    sodium_memzero( secret, sizeof(secret) );
    sodium_memzero( payload, sizeof(payload) );
    finish( &w );
}

/* 1 when another logon was faster, as logon_once */
static int blank_logon_once( const struct protect *ctx, int dir_fd )
{
    uint8_t secret[WEXPROT_SECRET_SIZE];
    struct work w;
    int again = 0;

    if (start( &w, ctx, dir_fd )) return 0;
    /* Without a file Wine's server makes one that opens without a password, at the first use. The user's own change has made an active "file"
     * protector already, also of a kept one (protect_change). A kept one still there means that somebody else took the password away: the
     * record counts as closed too. If it stayed in use, the next password would look like a reset of it, and what was protected in between
     * would be lost */
    if (w.file.count && (has_kept( &w.file.records[0] ) || open_from_file( &w.file.records[0], secret )))
    {
        take_keys_back( &w );
        if (!add_new_blank_secret( &w, secret ))
        {
            remove_kept( &w, 1 );  /* in the same write */
            if (!commit( &w )) report( ctx, "the password was taken away: a new record is made, the older ones are kept for the old password" );
            else again = w.raced;
        }
    }
    sodium_memzero( secret, sizeof(secret) );
    finish( &w );
    return again;
}

void protect_blank_logon( const struct protect *ctx, int dir_fd )
{
    if (blank_logon_once( ctx, dir_fd )) blank_logon_once( ctx, dir_fd );
}

int protect_automatic_logon( const struct protect *ctx, int dir_fd )
{
    uint8_t secret[WEXPROT_SECRET_SIZE];
    struct work w;
    int closed;

    if (start( &w, ctx, dir_fd )) return 0;
    /* (without a digest, for a blank or a locked account, no stamp differs) */
    if (w.file.count && password_was_reset( &w ))
    {
        take_keys_back( &w );
        if (remove_kept( &w, 0 ) && !commit( &w ))
            report( ctx, "the password was reset: the protected data of before stays closed until it is set back" );
    }
    closed = w.file.count && open_from_file( &w.file.records[0], secret );
    sodium_memzero( secret, sizeof(secret) );
    finish( &w );
    return closed;
}
