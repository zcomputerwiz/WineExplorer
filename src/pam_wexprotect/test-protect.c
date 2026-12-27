/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Tests of the logon and password change logic (protect.c), without PAM and without the kernel keyring.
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

/* The passwords and shadow entries here are made up. Usage: test-protect; exit 0 when all pass. */

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "protect.h"

static int checks, failures, verbose;

#define ok( cond, ... ) do { checks++; if (!(cond)) { failures++; printf( "FAIL line %d: ", __LINE__ ); \
                             printf( __VA_ARGS__ ); printf( "\n" ); } } while (0)

/* S-1-5-21-1-2-3-1000 */
static const uint8_t sid[28] = { 1, 5, 0,0,0,0,0,5, 21,0,0,0, 1,0,0,0, 2,0,0,0, 3,0,0,0, 0xe8,3,0,0 };
static const char name[] = "S-1-5-21-1-2-3-1000";

static char home[] = "/tmp/test-protect-XXXXXX";
static int home_fd, dir_fd;

/* the session's "keyring" */
static struct { uint8_t id[16], secret[32]; } keys[16];
static int key_count, bad_key;
static char last_log[1024];

/* the account's keyring, which outlives a logon and is shared by all of them (in shared memory: other processes too) */
static struct ring { int lock, count, removals; uint8_t ids[256][16]; } *ring;

static void ring_lock(void) { while (__atomic_exchange_n( &ring->lock, 1, __ATOMIC_ACQUIRE )) sched_yield(); }
static void ring_unlock(void) { __atomic_store_n( &ring->lock, 0, __ATOMIC_RELEASE ); }

static int in_ring( const uint8_t id[16] )
{
    int i, ret = 0;

    ring_lock();
    for (i = 0; i < ring->count; i++) ret |= !memcmp( ring->ids[i], id, 16 );
    ring_unlock();
    return ret;
}

static int remove_keys( void *arg )
{
    (void)arg;
    ring_lock();
    ring->count = 0;
    ring->removals++;
    ring_unlock();
    return 0;
}

static struct wexprot file;   /* as it is on the disk now */

static void load(void)
{
    static uint8_t buf[WEXPROT_MAX];
    ssize_t size;
    int fd;

    wexprot_free( &file );
    if ((fd = openat( dir_fd, name, O_RDONLY )) == -1) return;
    size = read( fd, buf, sizeof(buf) );
    close( fd );
    ok( size > 0 && !wexprot_parse( &file, buf, size, sid, sizeof(sid) ), "the file on the disk is not valid" );
}

static int add_key( void *arg, const uint8_t id[16], const uint8_t secret[32] )
{
    uint8_t kcv[16];
    uint32_t i;

    (void)arg;
    /* every key given out is a record of the file, with the right check value (F2) */
    load();
    protect_kcv( secret, kcv );
    for (i = 0; i < file.count; i++) if (!memcmp( file.records[i].id, id, 16 )) break;
    if (i == file.count || memcmp( file.records[i].kcv, kcv, 16 )) bad_key++;
    memcpy( keys[key_count].id, id, 16 );
    memcpy( keys[key_count++].secret, secret, 32 );
    if (!in_ring( id ))
    {
        ring_lock();
        if (ring->count < 256) memcpy( ring->ids[ring->count++], id, 16 );
        ring_unlock();
    }
    return 0;
}

static void log_msg( void *arg, const char *msg )
{
    (void)arg;
    if (verbose) printf( "  log: %s\n", msg );
    if (strlen( last_log ) + strlen( msg ) + 2 < sizeof(last_log)) strcat( strcat( last_log, msg ), "\n" );
}

/* a domain account's: a secret of another session, the kept key, what the recovery service is wanted for */
static struct { int yes; uint8_t id[16], secret[32]; } shared;
static struct protect_kek kept;
static int has_kek, wanted;

static int get_key( void *arg, const uint8_t id[16], uint8_t secret[32] )
{
    (void)arg;
    if (!shared.yes || memcmp( shared.id, id, 16 )) return -1;
    memcpy( secret, shared.secret, 32 );
    return 0;
}

static void keep_kek( void *arg, const struct protect_kek *kek )
{
    (void)arg;
    if ((has_kek = kek != NULL)) kept = *kek;
}

static void recover( void *arg, enum protect_recover why ) { (void)arg; wanted = why; }

static uint8_t digest[PROTECT_DIGEST_SIZE];
static struct protect ctx =
{
    .sid = sid, .sid_len = sizeof(sid), .name = name, .digest = digest, .opslimit = 1, .memlimit = 8,
    .add_key = add_key, .remove_keys = remove_keys, .log = log_msg,
    .get_key = get_key, .keep_kek = keep_kek, .recover = recover,
};

/* the account's shadow entry is now this one */
static void shadow( const char *entry ) { ctx.digest = protect_shadow_digest( entry, digest ) ? digest : NULL; }

static void logon( const char *password )
{
    key_count = bad_key = wanted = 0;
    last_log[0] = 0;
    protect_logon( &ctx, dir_fd, password );
    ok( !bad_key, "a key without a record in the file was given out" );
    load();
}

static void change( const char *old, const char *new )
{
    key_count = wanted = 0;
    last_log[0] = 0;
    protect_change( &ctx, dir_fd, old, new );
    load();
}

static int has_key( const uint8_t id[16] )
{
    int i;
    for (i = 0; i < key_count; i++) if (!memcmp( keys[i].id, id, 16 )) return 1;
    return 0;
}

/* how many protectors of this type and state the record has */
static int count( uint32_t rec, int type, int state )
{
    uint32_t i;
    int n = 0;
    if (rec >= file.count) return -1;
    for (i = 0; i < file.records[rec].count; i++)
        n += file.records[rec].protectors[i].type == type && file.records[rec].protectors[i].state == state;
    return n;
}

static void fresh(void)
{
    struct dirent *ent;
    DIR *dir = fdopendir( dup( dir_fd ) );

    rewinddir( dir );
    while ((ent = readdir( dir ))) if (ent->d_name[0] != '.' || !strncmp( ent->d_name, ".tmp-", 5 )) unlinkat( dir_fd, ent->d_name, 0 );
    closedir( dir );
    ctx.digest = digest;
    ctx.budget_ms = 0;
    ctx.automatic = PROTECT_AUTOMATIC_UNKNOWN;
    ctx.domain = shared.yes = has_kek = wanted = ctx.changes_unseen = 0;
    ring->count = ring->removals = 0;
    load();
}

/* the file as the test has changed it */
static void save(void)
{
    uint8_t *data;
    size_t size;
    int fd;

    if (wexprot_write( &file, &data, &size )) { ok( 0, "save" ); return; }
    fd = openat( dir_fd, name, O_WRONLY | O_TRUNC );
    ok( fd != -1 && write( fd, data, size ) == (ssize_t)size, "save" );
    close( fd );
    wexprot_free_data( data, size );
}

static int leftovers(void)
{
    struct dirent *ent;
    DIR *dir = fdopendir( dup( dir_fd ) );
    int n = 0;

    rewinddir( dir );
    while ((ent = readdir( dir ))) n += !strncmp( ent->d_name, ".tmp-", 5 );
    closedir( dir );
    return n;
}

/* a file as Wine's server makes it before any password logon */
static void server_first_use( uint8_t id[16] )
{
    uint8_t secret[32], kcv[16], *data;
    struct wexprot f;
    size_t size;
    int fd;

    memset( secret, 0x5a, sizeof(secret) );
    memset( id, 0x11, 16 );
    protect_kcv( secret, kcv );
    wexprot_init( &f, sid, sizeof(sid) );
    wexprot_add_record( &f, id, 1, kcv );
    wexprot_add_protector( &f.records[0], WEXPROT_FILE, WEXPROT_ACTIVE, secret, 32 );
    wexprot_write( &f, &data, &size );
    fd = openat( dir_fd, name, O_WRONLY | O_CREAT | O_TRUNC, 0600 );
    ok( write( fd, data, size ) == (ssize_t)size, "cannot write" );
    close( fd );
    wexprot_free_data( data, size );
    wexprot_free( &f );
    load();
}

static void test_new_account(void)
{
    uint8_t id[16], secret[32];
    struct stat st;

    fresh();
    shadow( "$y$one" );
    logon( "" );
    ok( !file.count && !key_count, "an empty password made a file" );
    logon( "alpha" );
    ok( file.count == 1 && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && count( 0, WEXPROT_FILE, 0 ) == 1, "first logon" );
    ok( key_count == 1 && has_key( file.records[0].id ), "no key at the first logon" );
    ok( !fstatat( dir_fd, name, &st, 0 ) && (st.st_mode & 0777) == 0600, "mode %o", st.st_mode );
    memcpy( id, file.records[0].id, 16 );
    memcpy( secret, keys[0].secret, 32 );
    logon( "alpha" );
    ok( file.count == 1 && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && !count( 0, WEXPROT_FILE, 0 ), "second logon keeps the file protector" );
    ok( key_count == 1 && !memcmp( keys[0].secret, secret, 32 ), "another secret at the second logon" );
    logon( "alpha" );
    ok( has_key( id ) && !strstr( last_log, "written" ), "a plain logon writes the file" );
    ok( !leftovers(), "temporary files are left" );

    /* a password PAM took, but no sign of a reset: nothing changes */
    logon( "other" );
    ok( file.count == 1 && !key_count && strstr( last_log, "no sign of a reset" ), "rotated without a signal" );
    ctx.digest = NULL;
    logon( "other" );
    ok( file.count == 1 && !key_count && strstr( last_log, "shadow entry cannot be read" ) && !strstr( last_log, "administrator" ),
        "rotated without a shadow entry" );
    ctx.digest = digest;
}

static void test_change(void)
{
    uint8_t id[16];

    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( id, file.records[0].id, 16 );

    /* the user changes it; the module runs before pam_unix wrote the entry */
    change( "alpha", "beta" );
    ok( file.count == 1 && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && count( 0, WEXPROT_PASSWORD, 1 ) == 1, "after the change" );
    ok( !memcmp( file.records[0].id, id, 16 ), "a change made a new secret" );
    /* pam_unix failed after all: the old password is still the one */
    logon( "alpha" );
    ok( key_count == 1 && has_key( id ) && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && count( 0, WEXPROT_PASSWORD, 1 ) == 1,
        "the old password does not open while the change is pending" );
    /* it did take effect */
    shadow( "$y$two" );
    logon( "beta" );
    ok( key_count == 1 && has_key( id ) && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && !count( 0, WEXPROT_PASSWORD, 1 ), "logon with the new one" );
    logon( "alpha" );
    ok( !key_count && file.count == 1, "the old password still opens" );

    change( "wrong", "gamma" );
    ok( count( 0, WEXPROT_PASSWORD, 0 ) == 1 && !count( 0, WEXPROT_PASSWORD, 1 ), "a wrong old password changed something" );
    change( NULL, "gamma" );
    ok( count( 0, WEXPROT_PASSWORD, 0 ) == 1 && !count( 0, WEXPROT_PASSWORD, 1 ), "no old password changed something" );

    /* two changes without a logon between them */
    change( "beta", "gamma" ); change( "gamma", "delta" );
    ok( count( 0, WEXPROT_PASSWORD, 0 ) == 1 && count( 0, WEXPROT_PASSWORD, 1 ) == 1, "two changes" );
    shadow( "$y$three" );
    logon( "delta" );
    ok( has_key( id ), "two changes lost the secret" );

    /* to a blank password: a file protector, no key from an empty string */
    change( "delta", "" );
    ok( count( 0, WEXPROT_FILE, 0 ) == 1 && !count( 0, WEXPROT_PASSWORD, 0 ) && count( 0, WEXPROT_PASSWORD, 1 ) == 1, "blank" );
    shadow( "" );
    change( "", "epsilon" );
    shadow( "$y$four" );
    logon( "epsilon" );
    ok( has_key( id ) && !count( 0, WEXPROT_FILE, 0 ) && count( 0, WEXPROT_PASSWORD, 0 ) == 1, "from blank to a password" );
}

static void test_reset(void)
{
    uint8_t first[16], second[16], third[16];

    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );

    /* root sets another password, on the same day: the entry is another one, which is all that counts (F1) */
    shadow( "$y$two" );
    logon( "beta" );
    ok( file.count == 2 && !memcmp( file.records[1].id, first, 16 ), "a reset did not rotate" );
    ok( key_count == 1 && has_key( file.records[0].id ) && !has_key( first ), "keys after a reset" );
    ok( !count( 0, WEXPROT_FILE, 0 ), "a rotation left a file protector" );
    memcpy( second, file.records[0].id, 16 );
    logon( "beta" );
    ok( file.count == 2 && has_key( second ), "rotated twice" );

    /* the administrator sets the old one back: the older blobs open, the one made after the reset does not */
    shadow( "$y$three" );
    logon( "alpha" );
    ok( file.count == 3 && has_key( first ) && !has_key( second ), "the old password back" );
    memcpy( third, file.records[0].id, 16 );
    ok( has_key( third ) && key_count == 2, "no key for new blobs" );
    logon( "alpha" );
    ok( file.count == 3 && has_key( third ), "it rotates again" );

    /* without a readable shadow entry a reset does not show: the keys stay closed until the old password is back */
    fresh();
    ctx.digest = NULL;
    logon( "alpha" ); logon( "alpha" );
    logon( "beta" );
    ok( file.count == 1 && !key_count, "rotated without a signal" );
    logon( "alpha" );
    ok( file.count == 1 && key_count == 1, "the old password back, without a shadow entry" );

    /* a reset while a new account still has its file protector: the same secret goes on */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "$y$two" );
    logon( "beta" );
    ok( file.count == 1 && has_key( first ) && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && count( 0, WEXPROT_FILE, 0 ) == 1, "reset with a file protector" );
    logon( "beta" );
    ok( has_key( first ) && !count( 0, WEXPROT_FILE, 0 ), "then bound to the password" );
}

static void test_history_stays_open(void)
{
    uint8_t first[16], second[16], third[16];

    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "$y$two" ); logon( "beta" );
    memcpy( second, file.records[0].id, 16 );
    ok( key_count == 1 && !count( 1, WEXPROT_LINK, 0 ), "a reset linked the closed record" );

    /* the old password back: at every logon from then on, not only at the first */
    shadow( "$y$three" ); logon( "alpha" );
    memcpy( third, file.records[0].id, 16 );
    ok( has_key( first ) && has_key( third ) && count( 2, WEXPROT_LINK, 0 ) == 1, "the old password back" );
    logon( "alpha" );
    ok( has_key( first ) && has_key( third ) && key_count == 2 && !strstr( last_log, "written" ), "the logon after it" );

    /* and after the user's own change */
    change( "alpha", "gamma" ); shadow( "$y$four" );
    logon( "gamma" );
    ok( has_key( first ) && has_key( third ) && !has_key( second ), "after a change" );
    logon( "gamma" );
    ok( has_key( first ) && has_key( third ), "a second time" );

    /* the user goes back to the password of the reset: that record opens too, and stays */
    change( "gamma", "beta" ); shadow( "$y$five" );
    logon( "beta" );
    ok( key_count == 3 && has_key( second ), "a password that an older record had, by the user's own change" );
    logon( "beta" );
    ok( key_count == 3 && has_key( second ), "a second time" );
    change( "beta", "delta" ); shadow( "$y$six" ); logon( "delta" );
    ok( key_count == 3, "after another change" );

    /* a reset closes them all; the last password back opens them all */
    shadow( "$y$seven" ); logon( "epsilon" );
    ok( key_count == 1 && file.count == 4, "a reset left older records open" );
    logon( "epsilon" );
    ok( key_count == 1, "the logon after a reset" );
    shadow( "$y$eight" ); logon( "delta" );
    ok( key_count == 4 && file.count == 5 && has_key( first ) && has_key( second ) && has_key( third ), "the chain: %d keys", key_count );
    logon( "delta" );
    ok( key_count == 4, "the chain a second time: %d keys", key_count );
}

/* The old password is back, and the process is ended at one of its writes. The logons after it have to open what that password opens: a new record that is on the
 * disk opens by itself, so nobody tries the password on the older ones again */
static void test_old_password_back_cut(void)
{
    char at[] = "1";
    uint8_t first[16];
    int status;
    pid_t pid;

    for (at[0] = '1'; at[0] <= '3'; at[0]++)
    {
        fresh();
        shadow( "$y$one" ); logon( "alpha" ); logon( "alpha" );
        memcpy( first, file.records[0].id, 16 );
        shadow( "$y$two" ); logon( "beta" );
        shadow( "$y$three" );
        if (!(pid = fork()))
        {
            setenv( "WEX_TEST_DIE_BEFORE_RENAME", at, 1 );
            logon( "alpha" );
            _exit( 0 );
        }
        waitpid( pid, &status, 0 );
        ok( at[0] != '1' || (WIFEXITED( status ) && WEXITSTATUS( status ) == 77), "the logon was not cut" );
        remove_keys( NULL );
        logon( "alpha" );
        ok( has_key( first ), "cut at write %s: the older record stays closed", at );
        logon( "alpha" );
        ok( has_key( first ), "cut at write %s: closed again at the logon after it", at );
    }
}

/* The file is written, but its name is not known to be on the disk: that is no success, and no key is given out for it. The next logon goes on with what is there */
static void test_folder_sync_fails(void)
{
    uint8_t first[16];

    fresh();
    shadow( "$y$one" );
    setenv( "WEX_TEST_NO_DIR_SYNC", "1", 1 );
    logon( "alpha" );
    ok( !key_count, "a key was given out for a record that may be gone after a cut" );
    unsetenv( "WEX_TEST_NO_DIR_SYNC" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    ok( file.count == 1 && has_key( first ), "the logon after it: %u records", file.count );
    setenv( "WEX_TEST_NO_DIR_SYNC", "1", 1 );
    ok( protect_change( &ctx, dir_fd, "alpha", "beta" ) == -1, "a change is reported as done" );
    unsetenv( "WEX_TEST_NO_DIR_SYNC" );
    logon( "alpha" );
    ok( has_key( first ), "the old password" );
    shadow( "$y$two" ); logon( "beta" );
    ok( file.count == 1 && has_key( first ), "the new password: %u records", file.count );
}

/* is there a file protector that opens this record, as Wine's server looks for it? */
static int file_opens( const uint8_t id[16] )
{
    uint8_t kcv[16];
    uint32_t i, j;

    for (i = 0; i < file.count; i++)
        for (j = 0; j < file.records[i].count; j++)
        {
            if (memcmp( file.records[i].id, id, 16 ) || file.records[i].protectors[j].type != WEXPROT_FILE) continue;
            protect_kcv( file.records[i].protectors[j].payload, kcv );
            if (!memcmp( kcv, file.records[i].kcv, 16 )) return 1;
        }
    return 0;
}

static void test_blank_with_history(void)
{
    uint8_t first[16], second[16], third[16];
    uint32_t i;
    int n;

    fresh();
    shadow( "$y$one" ); logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "$y$two" ); logon( "beta" );
    memcpy( second, file.records[0].id, 16 );
    shadow( "$y$three" ); logon( "alpha" );
    memcpy( third, file.records[0].id, 16 );

    /* no password: what was open stays readable without one, what the reset closed stays closed */
    change( "alpha", "" );
    ok( file_opens( first ) && file_opens( third ) && !file_opens( second ), "file protectors for a blank password" );

    /* a password again: they go once it has proved itself */
    shadow( "" ); change( "", "gamma" ); shadow( "$y$four" );
    logon( "gamma" );
    ok( has_key( first ) && has_key( third ) && !has_key( second ), "a password again" );
    logon( "gamma" );
    ok( has_key( first ) && has_key( third ), "the logon after it" );
    for (n = 0, i = 0; i < file.count; i++) n += count( i, WEXPROT_FILE, 0 );
    ok( !n, "%d secrets are still in the file in the clear", n );
}

/* a record that opens by a file protector of its own, and an older one that is linked to it and not to the current one (a
 * logon whose write was dropped leaves such a file): a blank password keeps both open */
static void test_blank_with_a_link_to_an_older_record(void)
{
    uint8_t first[16], third[16], secret[32], *data;
    size_t size;
    uint32_t i;
    int fd;

    fresh();
    shadow( "$y$one" ); logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "$y$two" ); logon( "beta" );
    shadow( "$y$three" ); logon( "alpha" );
    memcpy( third, file.records[0].id, 16 );
    for (i = 0; i < (uint32_t)key_count; i++) if (!memcmp( keys[i].id, third, 16 )) memcpy( secret, keys[i].secret, 32 );
    shadow( "$y$four" ); logon( "epsilon" );
    ok( key_count == 1 && !has_key( first ) && !has_key( third ), "a reset closes both" );

    for (i = 0; i < file.count && memcmp( file.records[i].id, third, 16 ); i++) ;
    ok( i < file.count && !wexprot_add_protector( &file.records[i], WEXPROT_FILE, WEXPROT_ACTIVE, secret, 32 ), "no file protector" );
    wexprot_write( &file, &data, &size );
    fd = openat( dir_fd, name, O_WRONLY | O_TRUNC );
    ok( write( fd, data, size ) == (ssize_t)size, "cannot write" );
    close( fd );
    wexprot_free_data( data, size );
    load();
    ok( file_opens( third ) && !file_opens( first ), "the file is not as this case needs it" );

    change( "epsilon", "" );
    ok( file_opens( first ) && file_opens( third ), "a record linked to an older one that is open stayed closed" );
}

static void test_changed_between_auth_and_session(void)
{
    /* the record is made with a password that is no longer the account's; the file protector heals it */
    fresh();
    shadow( "$y$new" );
    logon( "old" );
    ok( count( 0, WEXPROT_PASSWORD, 0 ) == 1 && count( 0, WEXPROT_FILE, 0 ) == 1, "first logon" );
    logon( "new" );
    ok( key_count == 1 && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && count( 0, WEXPROT_FILE, 0 ) == 1, "second logon" );
    logon( "new" );
    ok( key_count == 1 && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && !count( 0, WEXPROT_FILE, 0 ), "not bound to the password" );
}

static void test_kept(void)
{
    uint8_t *data;
    size_t size;
    int fd;

    /* a file protector kept on purpose survives logons, and opens the record */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" );
    file.records[0].protectors[1].state = WEXPROT_KEPT;
    ok( file.records[0].protectors[1].type == WEXPROT_FILE && !wexprot_write( &file, &data, &size ), "write" );
    fd = openat( dir_fd, name, O_WRONLY | O_TRUNC );
    ok( write( fd, data, size ) == (ssize_t)size, "write" );
    close( fd );
    wexprot_free_data( data, size );
    logon( "alpha" ); logon( "alpha" );
    ok( key_count == 1 && count( 0, WEXPROT_FILE, WEXPROT_KEPT ) == 1 && count( 0, WEXPROT_PASSWORD, 0 ) == 1, "a kept protector went" );
    logon( "other" );
    ok( key_count == 1, "a kept protector does not open" );
}

static void test_server_first(void)
{
    uint8_t id[16];

    fresh();
    shadow( "$y$one" );
    server_first_use( id );
    logon( "alpha" );
    ok( file.count == 1 && has_key( id ) && count( 0, WEXPROT_FILE, 0 ) == 1 && count( 0, WEXPROT_PASSWORD, 0 ) == 1, "first logon after a first use" );
    logon( "alpha" );
    ok( has_key( id ) && !count( 0, WEXPROT_FILE, 0 ), "second logon after a first use" );
}

static void test_bad_files(void)
{
    uint8_t before[4096];
    struct wexprot f;
    uint8_t *data;
    size_t size;
    ssize_t n;
    int fd, i;

    fresh();
    shadow( "$y$one" );
    fd = openat( dir_fd, name, O_WRONLY | O_CREAT, 0600 );
    ok( write( fd, "garbage", 7 ) == 7, "write" );
    close( fd );
    key_count = 0;
    protect_logon( &ctx, dir_fd, "alpha" );
    fd = openat( dir_fd, name, O_RDONLY );
    ok( read( fd, before, sizeof(before) ) == 7 && !key_count, "a damaged file was replaced" );
    close( fd );
    fchmodat( dir_fd, name, 0644, 0 );
    protect_logon( &ctx, dir_fd, "alpha" );
    ok( !key_count, "a readable file was used" );
    fresh();
    ok( !symlinkat( "/etc/passwd", dir_fd, name ), "symlink" );
    protect_logon( &ctx, dir_fd, "alpha" );
    ok( !key_count, "a link was followed" );
    fresh();

    /* limits above the caps: skipped, not obeyed */
    logon( "alpha" ); logon( "alpha" );
    memset( &f, 0, sizeof(f) );
    for (i = 0; i < 2; i++)
    {
        wexprot_free( &f );
        wexprot_write( &file, &data, &size );
        wexprot_parse( &f, data, size, NULL, 0 );
        wexprot_free_data( data, size );
        if (i) memset( f.records[0].protectors[0].payload + 6, 0xff, 4 );
        else f.records[0].protectors[0].payload[2] = PROTECT_OPSLIMIT_MAX + 1;
        wexprot_write( &f, &data, &size );
        fd = openat( dir_fd, name, O_WRONLY | O_TRUNC );
        n = write( fd, data, size );
        close( fd );
        ok( n == (ssize_t)size, "write" );
        wexprot_free_data( data, size );
        last_log[0] = 0;
        key_count = 0;
        protect_logon( &ctx, dir_fd, "alpha" );
        ok( !key_count && strstr( last_log, "excessive limits" ), "limits over the caps were used" );
    }
    wexprot_free( &f );
}

static void test_moved_protector(void)
{
    uint8_t id[16], *data;
    struct wexprot f;
    size_t size;
    int fd;

    /* a protector copied into another record does not open there (its encryption is bound to the record) */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memset( id, 0x33, sizeof(id) );
    wexprot_init( &f, sid, sizeof(sid) );
    wexprot_add_record( &f, id, 1, file.records[0].kcv );
    wexprot_add_protector( &f.records[0], WEXPROT_PASSWORD, WEXPROT_ACTIVE, file.records[0].protectors[0].payload,
                           file.records[0].protectors[0].len );
    wexprot_write( &f, &data, &size );
    fd = openat( dir_fd, name, O_WRONLY | O_TRUNC );
    ok( write( fd, data, size ) == (ssize_t)size, "write" );
    close( fd );
    wexprot_free_data( data, size );
    wexprot_free( &f );
    logon( "alpha" );
    ok( !key_count, "a protector of another record opened" );
}

static void test_two_logons(void)
{
    pid_t pids[8];
    int i, status, bad = 0;

    /* a reset pending, eight logons at once: one new record, and every key given out is in the file */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    shadow( "$y$two" );
    fflush( stdout );
    for (i = 0; i < 8; i++)
    {
        if ((pids[i] = fork())) continue;
        /* a descriptor of its own, as each logon has: a flock belongs to the open folder, not to the process */
        key_count = bad_key = 0;
        dir_fd = protect_open_folder( home_fd, 0 );
        protect_logon( &ctx, dir_fd, "beta" );
        _exit( bad_key ? 1 : 0 );
    }
    for (i = 0; i < 8; i++)
    {
        waitpid( pids[i], &status, 0 );
        bad += status != 0;
    }
    ok( !bad, "%d logons gave out a key that no record names", bad );
    load();
    ok( file.count == 2, "%u records after eight logons at once", file.count );
    logon( "beta" );
    ok( file.count == 2 && key_count == 1, "the next logon" );
    ok( !leftovers(), "temporary files are left" );
}

static void test_killed(void)
{
    uint8_t id[16];
    int status;
    pid_t pid;

    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( id, file.records[0].id, 16 );
    shadow( "$y$two" );
    fflush( stdout );
    if (!(pid = fork()))
    {
        setenv( "WEX_TEST_DIE_BEFORE_RENAME", "1", 1 );
        protect_logon( &ctx, dir_fd, "beta" );
        _exit( 0 );
    }
    waitpid( pid, &status, 0 );
    ok( WIFEXITED( status ) && WEXITSTATUS( status ) == 77, "the child was not ended in the write" );
    load();
    ok( file.count == 1 && !memcmp( file.records[0].id, id, 16 ) && leftovers() == 1, "the file after a kill" );
    logon( "beta" );
    ok( file.count == 2 && key_count == 1, "the logon after a kill" );
    ok( !leftovers(), "the killed writer's file, which can hold a secret, is still there" );
}

/* the keys that an earlier session left in the keyring, and a reset */
static void test_keyring_after_a_reset(void)
{
    uint8_t first[16], second[16];
    int status, i;
    pid_t pid;

    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    ok( in_ring( first ) && !ring->removals, "setup" );
    /* the user's own change, and logons without a sign of a reset, leave a running session's keys alone */
    change( "alpha", "beta" );
    shadow( "$y$two" );
    logon( "beta" );
    logon( "wrong" );
    ctx.digest = NULL;
    logon( "wrong" );
    protect_automatic_logon( &ctx, dir_fd );
    ok( in_ring( first ) && !ring->removals, "keys went without a reset" );

    shadow( "$y$three" );
    logon( "gamma" );
    memcpy( second, file.records[0].id, 16 );
    ok( !in_ring( first ) && in_ring( second ) && ring->count == 1, "a reset left the old key in the keyring" );
    shadow( "$y$four" );
    logon( "beta" );
    ok( in_ring( first ) && !in_ring( second ) && in_ring( file.records[0].id ), "the old password back" );

    /* ended right after the removal, or the new record is not written: closed */
    logon( "beta" );
    shadow( "$y$five" );
    fflush( stdout );
    if (!(pid = fork()))
    {
        setenv( "WEX_TEST_DIE_BEFORE_RENAME", "1", 1 );
        protect_logon( &ctx, dir_fd, "delta" );
        _exit( 0 );
    }
    waitpid( pid, &status, 0 );
    ok( WIFEXITED( status ) && WEXITSTATUS( status ) == 77 && !ring->count, "a killed logon left %d keys", ring->count );
    shadow( "$y$four" );
    logon( "beta" );
    ok( in_ring( first ), "setup of the failed write" );
    shadow( "$y$five" );
    setenv( "WEX_TEST_NO_WRITE", "1", 1 );
    logon( "delta" );
    unsetenv( "WEX_TEST_NO_WRITE" );
    ok( !ring->count && !key_count, "a failed write left %d keys", ring->count );

    /* no time: for a new record, and for all protectors; with and without a kept one */
    for (i = 0; i < 4; i++)
    {
        fresh();
        shadow( "$y$one" );
        ctx.memlimit = 65536;
        if (i & 1) ctx.automatic = PROTECT_AUTOMATIC_YES;
        logon( "alpha" ); logon( "alpha" );
        if (i & 2) change( "alpha", "beta" );   /* a pending protector beside the active one */
        ok( ring->count == 1, "setup of the slow machine %d", i );
        shadow( "$y$three" );
        ctx.budget_ms = 1;
        logon( "gamma" );
        ok( !ring->count && strstr( last_log, "no time" ), "no time (%d) left %d keys", i, ring->count );
        ctx.budget_ms = 0;
        ctx.memlimit = 8;
    }

    /* an automatic logon: with a kept protector and without, and when the write fails */
    for (i = 0; i < 3; i++)
    {
        fresh();
        shadow( "$y$one" );
        if (i) ctx.automatic = PROTECT_AUTOMATIC_YES;
        logon( "alpha" ); logon( "alpha" );
        protect_automatic_logon( &ctx, dir_fd );
        ok( ring->count == 1, "an automatic logon without a reset took the key" );
        shadow( "$y$three" );
        if (i == 2) setenv( "WEX_TEST_NO_WRITE", "1", 1 );
        protect_automatic_logon( &ctx, dir_fd );
        unsetenv( "WEX_TEST_NO_WRITE" );
        ok( !ring->count, "an automatic logon after a reset (%d) left %d keys", i, ring->count );
    }

    /* two logons at once: the slower one, which has read the file before the other wrote it, must not take the new key and leave none */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "$y$two" );
    fflush( stdout );
    if (!(pid = fork()))
    {
        setenv( "WEX_TEST_SLOW_RESET", "1", 1 );
        protect_logon( &ctx, dir_fd, "beta" );
        _exit( 0 );
    }
    usleep( 200000 );
    logon( "beta" );
    ok( file.count == 2 && in_ring( file.records[0].id ), "the faster logon" );
    waitpid( pid, &status, 0 );
    load();
    ok( file.count == 2 && in_ring( file.records[0].id ) && !in_ring( first ) && ring->removals == 2, "the slower logon took the new key (%d removals)",
        ring->removals );
    for (i = 0; i < 40; i++)
    {
        pid_t pids[4];
        int j;

        fresh();
        shadow( "$y$one" );
        logon( "alpha" ); logon( "alpha" );
        memcpy( first, file.records[0].id, 16 );
        shadow( "$y$two" );
        fflush( stdout );
        for (j = 0; j < 4; j++) if (!(pids[j] = fork())) { protect_logon( &ctx, dir_fd, "beta" ); _exit( 0 ); }
        for (j = 0; j < 4; j++) waitpid( pids[j], &status, 0 );
        load();
        if (file.count == 2 && in_ring( file.records[0].id ) && !in_ring( first )) continue;
        ok( 0, "round %d of logons at once: %u records, new key %d, old key %d", i, file.count, in_ring( file.records[0].id ), in_ring( first ) );
        break;
    }
    ok( i == 40, "logons at once" );
}

static int opens_without_password( const uint8_t id[16] );

/* the password taken away by an administrator, who does not know it: the shadow field is empty (4.8.5) */
static void test_blank_by_an_administrator(void)
{
    uint8_t first[16], second[16];
    int i, status;
    pid_t pids[4];

    /* no file: nothing is made, Wine's server does that */
    fresh();
    shadow( "" );
    protect_blank_logon( &ctx, dir_fd );
    load();
    ok( !file.count && !ring->count, "a file for an account that has protected nothing" );

    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "" );
    ok( !ctx.digest, "an empty field has a digest" );
    protect_blank_logon( &ctx, dir_fd );
    load();
    memcpy( second, file.records[0].id, 16 );
    ok( file.count == 2 && !memcmp( file.records[1].id, first, 16 ), "%u records", file.count );
    ok( opens_without_password( second ) && count( 0, WEXPROT_FILE, 0 ) == 1 && !count( 0, WEXPROT_PASSWORD, 0 ), "the new record" );
    ok( !opens_without_password( first ) && count( 1, WEXPROT_PASSWORD, 0 ) == 1, "the old record" );
    ok( !ring->count, "%d older keys left", ring->count );
    /* again: nothing changes */
    protect_blank_logon( &ctx, dir_fd );
    load();
    ok( file.count == 2 && !memcmp( file.records[0].id, second, 16 ), "a second logon made another record" );

    /* a password again: the data of the time without one stays open, the older one is closed until its password is back */
    shadow( "$y$two" );
    logon( "beta" ); logon( "beta" );
    ok( in_ring( second ) && !in_ring( first ) && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && !count( 0, WEXPROT_FILE, 0 ), "a new password" );
    shadow( "$y$three" );
    logon( "alpha" );
    ok( in_ring( first ), "the old password back" );

    /* the old password back at once: the record that opened without one is no way into the older one, not for a single logon */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "" );
    protect_blank_logon( &ctx, dir_fd );
    load();
    memcpy( second, file.records[0].id, 16 );
    ok( opens_without_password( second ), "setup: no record that opens without a password" );
    shadow( "$y$two" );
    logon( "alpha" );
    ok( in_ring( first ) && in_ring( second ) && count( 1, WEXPROT_LINK, 0 ) == 1, "the old password back at once" );
    ok( !opens_without_password( second ) && count( 0, WEXPROT_PASSWORD, 0 ) == 1, "the linked record opens without the password" );
    shadow( "$y$three" );
    logon( "beta" );
    ok( !in_ring( first ) && !in_ring( second ) && file.count == 3, "a reset after it closes both" );
    shadow( "$y$four" );
    logon( "alpha" );
    ok( in_ring( first ) && in_ring( second ), "and that password opens both" );

    /* another password proves nothing: the net stays for one logon, and the older record closed */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "" );
    protect_blank_logon( &ctx, dir_fd );
    shadow( "$y$two" );
    logon( "beta" );
    ok( !in_ring( first ) && count( 0, WEXPROT_FILE, 0 ) == 1 && count( 0, WEXPROT_PASSWORD, 0 ) == 1, "a new password after a blank one" );
    logon( "beta" );
    ok( !in_ring( first ) && !count( 0, WEXPROT_FILE, 0 ), "the net at the second logon" );

    /* where the file protector has another reason to be there it stays, although the old password has proved itself: the module's line is missing
     * in the password stack (0), or the account is logged on automatically (1) */
    for (i = 0; i < 2; i++)
    {
        fresh();
        shadow( "$y$one" );
        logon( "alpha" ); logon( "alpha" );
        memcpy( first, file.records[0].id, 16 );
        shadow( "" );
        protect_blank_logon( &ctx, dir_fd );
        if (i) ctx.automatic = PROTECT_AUTOMATIC_YES;
        else ctx.changes_unseen = 1;
        shadow( "$y$two" );
        logon( "alpha" );
        ok( in_ring( first ) && count( 1, WEXPROT_LINK, 0 ) == 1 && count( 0, WEXPROT_PASSWORD, 0 ) == 1, "%d: the old password back", i );
        ok( count( 0, WEXPROT_FILE, 0 ) + count( 0, WEXPROT_FILE, WEXPROT_KEPT ) == 1, "%d: the file protector went", i );
    }

    /* the user's own change to a blank one is no reset */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    change( "alpha", "" );
    shadow( "" );
    protect_blank_logon( &ctx, dir_fd );
    load();
    ok( file.count == 1 && opens_without_password( first ) && ring->count == 1, "the user's own change looked like a reset" );

    /* the same with automatic logon: the kept protector must not carry the older data over, nor lose what is protected meanwhile */
    for (i = 0; i < 2; i++)
    {
        fresh();
        ctx.automatic = PROTECT_AUTOMATIC_YES;
        shadow( "$y$one" );
        logon( "alpha" ); logon( "alpha" );
        memcpy( first, file.records[0].id, 16 );
        ok( count( 0, WEXPROT_FILE, WEXPROT_KEPT ) == 1, "setup: no kept protector" );
        if (i)
        {
            /* the user's own change: nothing closes */
            change( "alpha", "" );
            shadow( "" );
            protect_blank_logon( &ctx, dir_fd );
            load();
            ok( file.count == 1 && opens_without_password( first ) && !count( 0, WEXPROT_FILE, WEXPROT_KEPT ), "the user's own change with a kept protector" );
            shadow( "$y$two" );
            logon( "beta" ); logon( "beta" );
            ok( file.count == 1 && in_ring( first ), "and a password after it" );
            break;
        }
        shadow( "" );
        protect_blank_logon( &ctx, dir_fd );
        load();
        memcpy( second, file.records[0].id, 16 );
        ok( file.count == 2 && opens_without_password( second ) && !opens_without_password( first ) && !count( 0, WEXPROT_FILE, WEXPROT_KEPT ) && !count( 1, WEXPROT_FILE, WEXPROT_KEPT ), "blanked with a kept protector" );
        ok( !ring->count, "%d keys left beside a kept protector", ring->count );
        shadow( "$y$two" );
        logon( "beta" ); logon( "beta" );
        ok( file.count == 2 && in_ring( second ) && !in_ring( first ), "what was protected while the account was blank is lost" );
        shadow( "$y$three" );
        logon( "alpha" );
        ok( in_ring( first ), "the old password back, with automatic logon" );
    }
    ctx.automatic = PROTECT_AUTOMATIC_UNKNOWN;

    /* the new record cannot be written: closed, and the file is as it was */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "" );
    setenv( "WEX_TEST_NO_WRITE", "1", 1 );
    protect_blank_logon( &ctx, dir_fd );
    unsetenv( "WEX_TEST_NO_WRITE" );
    load();
    ok( file.count == 1 && !memcmp( file.records[0].id, first, 16 ) && !ring->count, "a failed write" );

    /* logons at once make one record */
    for (i = 0; i < 20 * 4; i++)
    {
        if (!(i % 4))
        {
            fresh();
            shadow( "$y$one" );
            logon( "alpha" ); logon( "alpha" );
            shadow( "" );
            fflush( stdout );
        }
        if (!(pids[i % 4] = fork())) { protect_blank_logon( &ctx, dir_fd ); _exit( 0 ); }
        if (i % 4 != 3) continue;
        for (status = 0; status < 4; status++) waitpid( pids[status], NULL, 0 );
        load();
        if (file.count == 2 && opens_without_password( file.records[0].id )) continue;
        ok( 0, "round %d of blank logons at once: %u records", i / 4, file.count );
        break;
    }
    ok( i == 80, "blank logons at once" );
}

static void test_time(void)
{
    /* a real derivation takes far longer than 1 ms, so nothing but the first is made */
    fresh();
    shadow( "$y$one" );
    ctx.memlimit = 65536;
    logon( "alpha" ); logon( "alpha" );
    shadow( "$y$two" );
    ctx.budget_ms = 1;
    logon( "beta" );
    ok( file.count == 1 && !key_count && strstr( last_log, "no time" ), "no time, yet it rotated" );
    logon( "alpha" );
    ok( key_count == 1, "the current record is not opened when time is short" );
    ctx.budget_ms = 60000;
    logon( "beta" );
    /* the logon before refreshed the stamp for the entry "two", so this is a password without a signal */
    ok( file.count == 1 && !key_count, "no signal" );
    shadow( "$y$three" );
    logon( "beta" );
    ok( file.count == 2 && key_count == 1, "with time it rotates" );
    ctx.budget_ms = 0;
    ctx.memlimit = 8;
}

static void test_folder(void)
{
    struct stat st;
    int fd;

    ok( !fstat( dir_fd, &st ) && (st.st_mode & 0777) == 0700, "the folder's mode %o", st.st_mode );
    fchmod( dir_fd, 0770 );
    ok( (fd = protect_open_folder( home_fd, 0 )) == -1, "a folder others can write to is used" );
    fchmod( dir_fd, 0700 );
    ok( (fd = protect_open_folder( home_fd, 0 )) != -1, "the folder does not open" );
    close( fd );
    ok( !renameat( home_fd, ".local/share/wineexplorer", home_fd, "elsewhere" ) &&
        !symlinkat( "../../elsewhere", home_fd, ".local/share/wineexplorer" ), "rename" );
    ok( protect_open_folder( home_fd, 1 ) == -1, "a link in the path is followed" );
    unlinkat( home_fd, ".local/share/wineexplorer", 0 );
    ok( !renameat( home_fd, "elsewhere", home_fd, ".local/share/wineexplorer" ), "rename back" );
}

/* ---- automatic logon (4.11) ---- */

static void automatic_logon(void)
{
    int i;

    key_count = 0;
    last_log[0] = 0;
    i = protect_automatic_logon( &ctx, dir_fd );
    ok( !key_count, "an automatic logon gave out a key" );
    load();
    ok( i == (file.count && !opens_without_password( file.records[0].id )), "closed: %d", i );
}

/* what Wine's server can open without a password: the records with a "file" protector */
static int opens_without_password( const uint8_t id[16] )
{
    uint32_t i, j;

    for (i = 0; i < file.count; i++)
        if (!memcmp( file.records[i].id, id, 16 ))
            for (j = 0; j < file.records[i].count; j++) if (file.records[i].protectors[j].type == WEXPROT_FILE) return 1;
    return 0;
}

#define KEPT(rec) count( rec, WEXPROT_FILE, WEXPROT_KEPT )

static void test_automatic(void)
{
    uint8_t first[16], second[16], third[16];
    struct stat st1, st2;
    int i;

    /* made where D3 drops the file protector, in place, and only one */
    fresh();
    shadow( "$y$one" );
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    logon( "alpha" );
    ok( count( 0, WEXPROT_FILE, 0 ) == 1 && !KEPT( 0 ), "kept at the first logon" );
    logon( "alpha" );
    ok( KEPT( 0 ) == 1 && !count( 0, WEXPROT_FILE, 0 ) && count( 0, WEXPROT_PASSWORD, 0 ) == 1, "not kept at the second logon" );
    memcpy( first, file.records[0].id, 16 );
    fstatat( dir_fd, name, &st1, 0 );
    logon( "alpha" );
    fstatat( dir_fd, name, &st2, 0 );
    ok( st1.st_ino == st2.st_ino && KEPT( 0 ) == 1, "written again without a change" );
    automatic_logon();
    ok( opens_without_password( first ), "an automatic logon without a reset closed it" );

    /* unknown changes nothing about it; no removes it; switched on again it is back at the next logon */
    ctx.automatic = PROTECT_AUTOMATIC_UNKNOWN;
    logon( "alpha" );
    ok( KEPT( 0 ) == 1, "unknown removed it" );
    ctx.automatic = PROTECT_AUTOMATIC_NO;
    logon( "alpha" );
    ok( !KEPT( 0 ) && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && has_key( first ), "no left it" );
    ctx.automatic = PROTECT_AUTOMATIC_UNKNOWN;
    logon( "alpha" );
    ok( !KEPT( 0 ), "unknown made one" );
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    logon( "alpha" );
    ok( KEPT( 0 ) == 1, "not added again" );

    /* the user's own change; the old password while it is pending proves nothing about the new one */
    change( "alpha", "beta" );
    ok( KEPT( 0 ) == 1, "a change took it" );
    ctx.automatic = PROTECT_AUTOMATIC_NO;
    logon( "alpha" );
    ok( KEPT( 0 ) == 1 && has_key( first ), "a pending protector removed it" );
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    shadow( "$y$two" );
    logon( "beta" );
    ok( KEPT( 0 ) == 1 && has_key( first ) && !count( 0, WEXPROT_PASSWORD, 1 ), "logon after the change" );

    /* locked and unlocked: no digest meanwhile, and the same entry again */
    shadow( "!$y$two" );
    ok( !ctx.digest, "a locked account has a digest" );
    automatic_logon();
    ok( opens_without_password( first ), "a locked account looked like a reset" );
    shadow( "$y$two" );
    automatic_logon();
    ok( opens_without_password( first ), "unlocked, it looked like a reset" );

    /* an administrator's reset: another record, the old one closed, the new one kept at once */
    shadow( "$y$three" );
    logon( "gamma" );
    ok( file.count == 2 && !has_key( first ) && !opens_without_password( first ), "a reset left the old record open" );
    ok( key_count == 1 && KEPT( 0 ) == 1 && !count( 1, WEXPROT_LINK, 0 ), "the record after a reset" );
    memcpy( second, file.records[0].id, 16 );
    logon( "gamma" );
    ok( file.count == 2 && has_key( second ) && !has_key( first ), "it rotates again" );
    /* the old password back */
    shadow( "$y$four" );
    logon( "beta" );
    ok( file.count == 3 && has_key( first ) && !has_key( second ), "the old password back" );
    memcpy( third, file.records[0].id, 16 );
    logon( "beta" );
    ok( has_key( first ) && has_key( third ) && opens_without_password( first ) && opens_without_password( third ),
        "the older record is not kept too" );
    ok( !opens_without_password( second ), "a closed record is kept" );
    /* switched off: the older record's goes too, and it still opens by its link; on again, both are back */
    ctx.automatic = PROTECT_AUTOMATIC_NO;
    logon( "beta" );
    ok( !opens_without_password( first ) && !opens_without_password( third ), "switched off, a record opens without the password" );
    logon( "beta" );
    ok( has_key( first ) && has_key( third ), "switched off, the older record is lost" );
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    logon( "beta" );
    ok( opens_without_password( first ) && opens_without_password( third ), "switched on again" );

    /* reset again: both that were kept close, and the link of the older one leads nowhere now */
    shadow( "$y$five" );
    logon( "delta" );
    ok( file.count == 4 && key_count == 1 && !opens_without_password( first ) && !opens_without_password( third ), "reset with older ones" );
    for (i = 0; i < (int)file.count; i++) ok( file.records[i].count > 0, "record %d has no protector left", i );
    logon( "delta" );
    ok( key_count == 1 && !has_key( first ) && !has_key( third ), "a closed record was linked to the new one" );

    /* a reset while the setting is unknown: the old ones close, the new one is not kept */
    ctx.automatic = PROTECT_AUTOMATIC_UNKNOWN;
    memcpy( first, file.records[0].id, 16 );
    ok( opens_without_password( first ), "setup of the next case" );
    shadow( "$y$six" );
    logon( "epsilon" );
    ok( !opens_without_password( first ) && !has_key( first ) && !KEPT( 0 ) && key_count == 1, "a reset with unknown" );

    /* the reset, then an automatic logon before any with the password: only a removal */
    fresh();
    shadow( "$y$one" );
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "$y$two" );
    automatic_logon();
    ok( file.count == 1 && !opens_without_password( first ) && count( 0, WEXPROT_PASSWORD, 0 ) == 1, "an automatic logon after a reset" );
    logon( "beta" );
    ok( file.count == 2 && !has_key( first ), "the password logon after it" );
    shadow( "$y$three" );
    logon( "alpha" );
    ok( has_key( first ), "the old password back, after it" );

    /* password, blank, another password: that is no reset */
    fresh();
    shadow( "$y$one" );
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    change( "alpha", "" );
    ok( count( 0, WEXPROT_FILE, 0 ) == 1 && !KEPT( 0 ), "blank: not an ordinary file protector" );
    shadow( "" );
    ok( !ctx.digest, "a blank account has a digest" );
    automatic_logon();
    ok( opens_without_password( first ), "a blank account's automatic logon" );
    shadow( "!" );          /* and disabled */
    automatic_logon();
    ok( !ctx.digest && opens_without_password( first ), "a disabled blank account" );
    shadow( "$y$two" );     /* pam_unix asks no old password: the module saw nothing */
    automatic_logon();
    ok( opens_without_password( first ), "a password after a blank one looked like a reset" );
    logon( "beta" );
    ok( file.count == 1 && has_key( first ), "blank, then a password: the user is locked out" );
    logon( "beta" );
    ok( has_key( first ) && KEPT( 0 ) == 1 && count( 0, WEXPROT_FILE, 0 ) == 0, "and it is kept again" );

    /* a reset to a temporary password that the user has to change before the logon: the change must not carry the old
     * secret over to the new password */
    fresh();
    shadow( "$y$one" );
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "$y$three" );   /* (the module runs after pam_unix wrote the changed one) */
    change( "temporary", "new" );
    ok( strstr( last_log, "reset" ) && count( 0, WEXPROT_PASSWORD, 0 ) == 1 && !count( 0, WEXPROT_PASSWORD, 1 ), "the change after a reset" );
    logon( "new" );
    ok( file.count == 2 && !has_key( first ) && !opens_without_password( first ) && !count( 1, WEXPROT_LINK, 0 ),
        "a reset and a change opened the old record" );
    logon( "new" );
    ok( key_count == 1 && !has_key( first ), "and linked it" );
    /* without a kept protector: a new account's first password, changed before its first logon with it */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "$y$three" );
    change( "temporary", "new" );
    ok( count( 0, WEXPROT_PASSWORD, 0 ) == 1 && count( 0, WEXPROT_PASSWORD, 1 ) == 1 && !strstr( last_log, "reset" ),
        "a new account's change is refused" );
    logon( "new" );
    ok( file.count == 1 && has_key( first ), "a new account's change lost its secret" );

    /* a reset on a machine so slow that not all password protectors can be tried */
    fresh();
    shadow( "$y$one" );
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    ctx.memlimit = 65536;
    logon( "alpha" ); logon( "alpha" );
    change( "alpha", "beta" );
    memcpy( first, file.records[0].id, 16 );
    ok( KEPT( 0 ) == 1 && count( 0, WEXPROT_PASSWORD, 1 ) == 1, "setup of the slow machine" );
    shadow( "$y$three" );
    ctx.budget_ms = 1;
    logon( "gamma" );
    ok( !key_count && !opens_without_password( first ) && file.count == 1, "a reset without time opened the old record" );
    ctx.budget_ms = 0;
    logon( "gamma" );
    ok( file.count == 2 && key_count == 1 && !has_key( first ), "with time it rotates" );
    ctx.memlimit = 8;

    /* no file, and nothing to remove: nothing is made */
    fresh();
    automatic_logon();
    ok( !file.count && !leftovers(), "an automatic logon made something" );

    /* never a record's last protector: an older record that has only its kept one, and a reset */
    fresh();
    shadow( "$y$one" );
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    logon( "alpha" ); logon( "alpha" );
    memcpy( first, file.records[0].id, 16 );
    shadow( "$y$two" );
    logon( "beta" );
    shadow( "$y$three" );
    logon( "alpha" ); logon( "alpha" );
    for (i = 0; i < (int)file.count && memcmp( file.records[i].id, first, 16 ); i++) ;
    ok( i && i < (int)file.count && KEPT( i ) == 1, "setup of the last protector" );
    if (i < (int)file.count)
    {
        struct wexprot_record *rec = &file.records[i];
        int j;

        for (j = rec->count; j-- > 0;) if (rec->protectors[j].type != WEXPROT_FILE) wexprot_remove_protector( rec, j );
        save();
        shadow( "$y$four" );
        automatic_logon();
        ok( !KEPT( 0 ) && opens_without_password( first ), "an automatic logon took the last protector" );
        logon( "gamma" );
        ok( opens_without_password( first ), "a password logon took the last protector" );
    }
    ctx.automatic = PROTECT_AUTOMATIC_UNKNOWN;
}

#define BACKUP(rec, state) count( rec, WEXPROT_DOMAIN_BACKUP, state )
#define PASSWORDS(rec, state) count( rec, WEXPROT_PASSWORD, state )
#define NET(rec) count( rec, WEXPROT_FILE, WEXPROT_ACTIVE )

static void make_copy( uint8_t copy[428], int nr ) { memset( copy, nr, 428 ); copy[0] = 3; copy[1] = copy[2] = copy[3] = 0; }

/* the domain account of these tests: one record, opened with PASSWORD, and with BACKUP a copy that a controller gave back once */
static void domain_account( const char *password, int backup, uint8_t id[16], uint8_t secret[32] )
{
    uint8_t copy[428];

    fresh();
    ctx.domain = 1;
    ctx.digest = NULL;
    logon( password );
    memcpy( id, keys[0].id, 16 );
    memcpy( secret, keys[0].secret, 32 );
    if (!backup) return;
    make_copy( copy, 1 );
    ok( !protect_add_backup( &ctx, dir_fd, id, copy, sizeof(copy) ) && !protect_confirm_backup( &ctx, dir_fd, id, copy, sizeof(copy), secret ), "setup of the copy" );
    logon( password );
}

/* 4.9.10: domain accounts, whose password can be changed on another computer */
static void test_domain(void)
{
    uint8_t id[16], id2[16], secret[32], wrong[32] = { 7 }, copy[428], copy2[428], before[WEXPROT_MAX], after[WEXPROT_MAX];
    ssize_t size, size2;
    int i, fd;

    /* the net stays, however often the password opens the record, until a controller gave the secret back (C1) */
    domain_account( "alpha", 0, id, secret );
    ok( file.count == 1 && NET( 0 ) == 1 && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1 && wanted == PROTECT_NO_BACKUP, "a new domain account" );
    for (i = 0; i < 3; i++) logon( "alpha" );
    ok( NET( 0 ) == 1 && wanted == PROTECT_NO_BACKUP && key_count == 1, "the net went without a copy" );
    make_copy( copy, 1 );
    ok( !protect_add_backup( &ctx, dir_fd, id, copy, sizeof(copy) ), "add a copy" );
    logon( "alpha" );
    ok( BACKUP( 0, WEXPROT_PENDING ) == 1 && NET( 0 ) == 1 && wanted == PROTECT_NO_BACKUP, "a copy that nobody gave back yet counted" );
    ok( protect_confirm_backup( &ctx, dir_fd, id, copy, sizeof(copy), wrong ), "another secret confirmed the copy" );
    make_copy( copy2, 2 );
    ok( protect_confirm_backup( &ctx, dir_fd, id, copy2, sizeof(copy2), secret ), "a copy that is not there was confirmed" );
    ok( protect_add_backup( &ctx, dir_fd, id, copy, 20 ) && protect_add_backup( &ctx, dir_fd, id, copy, 5000 ) &&
        protect_add_backup( &ctx, dir_fd, wrong, copy, sizeof(copy) ), "a copy of a wrong size, or for no record" );
    load();
    ok( BACKUP( 0, WEXPROT_PENDING ) == 1 && !BACKUP( 0, WEXPROT_ACTIVE ), "the copy after failed confirmations" );
    ok( !protect_confirm_backup( &ctx, dir_fd, id, copy, sizeof(copy), secret ), "confirm" );
    load();
    ok( BACKUP( 0, WEXPROT_ACTIVE ) == 1 && NET( 0 ) == 1, "the net goes at a logon, not at once (D3)" );
    logon( "alpha" );
    ok( !NET( 0 ) && BACKUP( 0, WEXPROT_ACTIVE ) == 1 && !wanted && key_count == 1, "the net after a logon with an active copy" );
    ok( !opens_without_password( id ), "the secret is still open without a password" );

    /* changed elsewhere: nothing is lost and nothing is changed, the new password's key is kept */
    fd = openat( dir_fd, name, O_RDONLY ); size = read( fd, before, sizeof(before) ); close( fd );
    logon( "beta" );
    fd = openat( dir_fd, name, O_RDONLY ); size2 = read( fd, after, sizeof(after) ); close( fd );
    ok( !key_count && has_kek && wanted == PROTECT_CLOSED && size == size2 && !memcmp( before, after, size ), "a password that was changed elsewhere" );
    /* and the old one again, before anything came back */
    logon( "alpha" );
    ok( key_count == 1 && !has_kek && !wanted, "the old password again" );

    /* the controller gave the secret back */
    logon( "beta" );
    ok( protect_use_kek( &ctx, dir_fd, id, wrong, &kept ), "another secret was sealed" );
    ok( !protect_use_kek( &ctx, dir_fd, id, secret, &kept ) && !protect_use_kek( &ctx, dir_fd, id, secret, &kept ), "use the kept key" );
    load();
    ok( PASSWORDS( 0, WEXPROT_ACTIVE ) == 1 && PASSWORDS( 0, WEXPROT_PENDING ) == 1, "the protectors after it" );
    logon( "beta" );
    ok( key_count == 1 && !memcmp( keys[0].secret, secret, 32 ) && !has_kek && !wanted, "the new password opens the old secret" );
    ok( PASSWORDS( 0, WEXPROT_ACTIVE ) == 1 && !PASSWORDS( 0, WEXPROT_PENDING ), "the old protector goes then" );

    /* another session still has the secret: no controller is needed (C2) */
    shared.yes = 1; memcpy( shared.id, id, 16 ); memcpy( shared.secret, wrong, 32 );
    logon( "gamma" );
    ok( !key_count && wanted == PROTECT_CLOSED, "a wrong secret from the keyring was taken" );
    memcpy( shared.secret, secret, 32 );
    logon( "gamma" );
    ok( key_count == 1 && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1 && PASSWORDS( 0, WEXPROT_PENDING ) == 1 && wanted == PROTECT_KEPT && !has_kek, "the secret of another session" );
    shared.yes = 0;
    logon( "gamma" );
    ok( key_count == 1 && !PASSWORDS( 0, WEXPROT_PENDING ), "its password at the next logon" );

    /* a kept key of an earlier password goes when a later one gets its protector: the service must not make the earlier one active */
    logon( "delta" );
    ok( has_kek && !key_count, "setup of a kept key" );
    shared.yes = 1;
    logon( "epsilon" );
    ok( !has_kek && key_count == 1, "the earlier password's key stayed" );
    shared.yes = 0;
    logon( "epsilon" );
    ok( key_count == 1 && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1 && !PASSWORDS( 0, WEXPROT_PENDING ), "the later password" );

    /* the user's own change here, after one elsewhere: with the secret of a session, and without it */
    shared.yes = 1;
    change( "zeta", "eta" );
    ok( !has_kek && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1 && PASSWORDS( 0, WEXPROT_PENDING ) == 1, "a change with the secret of a session" );
    shared.yes = 0;
    logon( "eta" );
    ok( key_count == 1 && !PASSWORDS( 0, WEXPROT_PENDING ), "its new password" );
    logon( "theta" );
    ok( has_kek && !key_count, "setup of the change without the secret" );
    change( "theta", "iota" );
    ok( has_kek && wanted == PROTECT_CLOSED && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1, "a change while the record is closed" );
    ok( !protect_use_kek( &ctx, dir_fd, id, secret, &kept ), "use the key of the change" );
    logon( "iota" );
    ok( key_count == 1 && !memcmp( keys[0].secret, secret, 32 ), "the kept key was not the new password's" );

    /* a write that fails: the right key is kept, and the service finishes the work */
    shared.yes = 1;
    setenv( "WEX_TEST_NO_WRITE", "1", 1 );
    logon( "kappa" );
    unsetenv( "WEX_TEST_NO_WRITE" );
    ok( key_count == 1 && has_kek && wanted == PROTECT_KEPT, "a logon whose write failed" );
    ok( !protect_use_kek( &ctx, dir_fd, id, secret, &kept ), "use its key" );
    setenv( "WEX_TEST_NO_WRITE", "1", 1 );
    change( "kappa", "lambda" );
    unsetenv( "WEX_TEST_NO_WRITE" );
    ok( has_kek && wanted == PROTECT_KEPT, "a change whose write failed" );
    shared.yes = 0;
    logon( "kappa" );
    ok( key_count == 1 && !has_kek, "the password before the change" );
    logon( "lambda" );
    ok( !key_count && has_kek && wanted == PROTECT_CLOSED && !protect_use_kek( &ctx, dir_fd, id, secret, &kept ), "the password of the change" );
    logon( "lambda" );
    ok( key_count == 1 && !memcmp( keys[0].secret, secret, 32 ), "it opens the record afterwards" );

    /* changed elsewhere again and again */
    shared.yes = 1;
    for (i = 0; i < 6; i++)
    {
        char password[8] = "mu0";
        password[2] += i;
        logon( password );
        ok( key_count == 1 && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1 && PASSWORDS( 0, WEXPROT_PENDING ) <= 3, "change %d elsewhere", i );
    }
    ok( PASSWORDS( 0, WEXPROT_PENDING ) == 3, "the earlier passwords at the end" );
    shared.yes = 0;
    logon( "mu4" );
    ok( key_count == 1, "the newest of the earlier passwords went, not the oldest" );

    /* no copy anywhere and no net: a new record at once, the old one stays for its password (C3) */
    domain_account( "alpha", 0, id, secret );
    for (i = file.records[0].count; i-- > 0;) if (file.records[0].protectors[i].type == WEXPROT_FILE) wexprot_remove_protector( &file.records[0], i );
    save();
    logon( "beta" );
    ok( file.count == 2 && key_count == 1 && NET( 0 ) == 1 && wanted == PROTECT_NO_BACKUP && !memcmp( file.records[1].id, id, 16 ), "nothing to wait for" );
    logon( "alpha" );
    ok( file.count == 2 && has_key( id ), "the old password opens the old record" );

    /* an older record's secret comes back: from then on the current one opens it (its link), without the secret of the current one it is for now only */
    domain_account( "alpha", 0, id, secret );
    for (i = file.records[0].count; i-- > 0;) if (file.records[0].protectors[i].type == WEXPROT_FILE) wexprot_remove_protector( &file.records[0], i );
    save();
    logon( "beta" );
    ok( file.count == 2 && key_count == 1 && !has_key( id ), "setup of an older record" );
    shared.yes = 1; memcpy( shared.id, keys[0].id, 16 ); memcpy( shared.secret, keys[0].secret, 32 );
    memset( wrong, 7, sizeof(wrong) );
    key_count = 0;
    ok( protect_secret_back( &ctx, dir_fd, id, wrong ) && !key_count, "a wrong secret came back" );
    shared.yes = 0;
    ok( !protect_secret_back( &ctx, dir_fd, id, secret ) && has_key( id ), "back without the current one" );
    load();
    ok( !count( 1, WEXPROT_LINK, WEXPROT_ACTIVE ), "a link to a closed record" );
    shared.yes = 1; key_count = 0;
    ok( !protect_secret_back( &ctx, dir_fd, id, secret ) && has_key( id ), "back with the current one" );
    load();
    ok( count( 1, WEXPROT_LINK, WEXPROT_ACTIVE ) == 1, "no link to the current record" );
    shared.yes = 0;
    logon( "beta" );
    ok( key_count == 2 && has_key( id ), "the older record at the next logon" );
    /* and the current one's: what is linked to it opens with it */
    key_count = 0;
    ok( !protect_secret_back( &ctx, dir_fd, shared.id, shared.secret ) && key_count == 2, "the current record's secret and its links" );

    /* another writer is faster each time: the service is asked all the same */
    domain_account( "alpha", 0, id, secret );
    for (i = file.records[0].count; i-- > 0;) if (file.records[0].protectors[i].type == WEXPROT_FILE) wexprot_remove_protector( &file.records[0], i );
    save();
    setenv( "WEX_TEST_RACED", "1", 1 );
    logon( "beta" );
    unsetenv( "WEX_TEST_RACED" );
    ok( file.count == 1 && !key_count && wanted == PROTECT_CLOSED, "a logon that lost twice" );

    /* a logon with too little time concludes nothing */
    domain_account( "alpha", 1, id, secret );
    ctx.budget_ms = 1; ctx.opslimit = 4; ctx.memlimit = 65536;
    logon( "beta" );
    ok( file.count == 1 && has_kek && wanted == PROTECT_CLOSED, "a logon without time" );
    ctx.budget_ms = 0; ctx.opslimit = 1; ctx.memlimit = 8;

    /* the user's own change, from a record that Wine's server made: the net stays there too (C1) */
    fresh();
    server_first_use( id );
    ctx.domain = 1; ctx.digest = NULL;
    change( "alpha", "beta" );
    ok( NET( 0 ) == 1 && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1, "a change at a record that opens by file" );
    logon( "beta" ); logon( "beta" );
    ok( NET( 0 ) == 1 && key_count == 1, "the net after the change" );
    ctx.domain = 0;
    logon( "beta" );
    ok( !NET( 0 ), "a local account keeps no net" );

    /* an older record's net (made here by hand) goes only when the current record, whose link opens it, has a copy */
    domain_account( "alpha", 0, id, secret );
    for (i = file.records[0].count; i-- > 0;) if (file.records[0].protectors[i].type == WEXPROT_FILE) wexprot_remove_protector( &file.records[0], i );
    save();
    logon( "beta" );
    memcpy( id2, file.records[0].id, 16 );
    logon( "alpha" );
    ok( file.count == 2, "setup of the older record: %u", file.count );
    logon( "beta" );
    ok( !wexprot_add_protector( &file.records[1], WEXPROT_FILE, WEXPROT_ACTIVE, secret, 32 ), "setup of its net" );
    save();
    logon( "beta" ); logon( "beta" );
    ok( NET( 1 ) == 1 && NET( 0 ) == 1, "an older record's net went without a copy" );
    for (i = 0; i < key_count; i++) if (!memcmp( keys[i].id, id2, 16 )) memcpy( wrong, keys[i].secret, 32 );
    make_copy( copy, 3 );
    ok( !protect_add_backup( &ctx, dir_fd, id2, copy, sizeof(copy) ) && !protect_confirm_backup( &ctx, dir_fd, id2, copy, sizeof(copy), wrong ), "its copy" );
    logon( "beta" ); logon( "beta" );
    ok( !NET( 0 ) && !NET( 1 ) && key_count == 2, "the nets with a copy: %d %d, %d keys", NET( 0 ), NET( 1 ), key_count );

    /* a controller that refuses: only after a day of it a new record, and the older one stays (C3) */
    domain_account( "alpha", 1, id, secret );
    protect_note_refusal( &ctx, dir_fd, id, 1000000 );
    logon( "beta" );
    ok( file.count == 1 && has_kek, "a new record after one refusal" );
    protect_note_refusal( &ctx, dir_fd, id, 1000000 + 3600 );
    logon( "beta" );
    ok( file.count == 1, "a new record after an hour of refusals" );
    protect_note_refusal( &ctx, dir_fd, wrong, 1000000 + 90000 );
    logon( "beta" );
    ok( file.count == 1, "another record's refusals counted" );
    protect_note_refusal( &ctx, dir_fd, id, 2000000 );
    protect_note_refusal( &ctx, dir_fd, id, 1000 );
    protect_note_refusal( &ctx, dir_fd, id, 2000 );
    logon( "beta" );
    ok( file.count == 1, "a clock that was set back made a day" );
    protect_forget_refusal( &ctx, dir_fd );
    protect_note_refusal( &ctx, dir_fd, id, 1000000 );
    protect_note_refusal( &ctx, dir_fd, id, 1000000 + 86400 );
    logon( "beta" );
    ok( file.count == 2 && key_count == 1 && !has_kek && NET( 0 ) == 1 && wanted == PROTECT_NO_BACKUP && BACKUP( 1, WEXPROT_ACTIVE ) == 1, "after a day of refusals" );
    ok( faccessat( dir_fd, "S-1-5-21-1-2-3-1000.refused", F_OK, 0 ), "the note stayed" );
    logon( "alpha" );
    ok( file.count == 2 && has_key( id ), "the older record's own password" );

    /* a note does not outlive the record's being open: much later one refusal is one again */
    domain_account( "alpha", 1, id, secret );
    logon( "beta" );
    protect_note_refusal( &ctx, dir_fd, id, 1000000 );
    logon( "alpha" );
    ok( key_count == 1 && faccessat( dir_fd, "S-1-5-21-1-2-3-1000.refused", F_OK, 0 ), "the note stayed when the record opened" );
    logon( "beta" );
    protect_note_refusal( &ctx, dir_fd, id, 9000000 );
    logon( "beta" );
    ok( file.count == 1 && has_kek, "an old refusal and a new one made a day" );

    /* never more than four copies, and never without the last active one */
    domain_account( "alpha", 1, id, secret );
    for (i = 2; i < 9; i++)
    {
        make_copy( copy, i );
        ok( !protect_add_backup( &ctx, dir_fd, id, copy, sizeof(copy) ), "copy %d", i );
        load();
        ok( BACKUP( 0, WEXPROT_ACTIVE ) == 1 && BACKUP( 0, WEXPROT_ACTIVE ) + BACKUP( 0, WEXPROT_PENDING ) <= 4, "copies after number %d", i );
    }
    ok( !protect_confirm_backup( &ctx, dir_fd, id, copy, sizeof(copy), secret ), "confirm the newest" );
    for (i = 9; i < 14; i++)
    {
        make_copy( copy, i );
        protect_add_backup( &ctx, dir_fd, id, copy, sizeof(copy) );
        protect_confirm_backup( &ctx, dir_fd, id, copy, sizeof(copy), secret );
    }
    load();
    ok( BACKUP( 0, WEXPROT_ACTIVE ) == 4 && !BACKUP( 0, WEXPROT_PENDING ), "active copies at the end" );

    /* a file that somebody changes all the time costs the change, not the file */
    ok( !leftovers(), "leftovers" );
}

/* 4.9.11, P1: the module's line is missing in the password stack, so the user's own change looks like a reset */
static void test_changes_unseen(void)
{
    uint8_t id[16], secret[32];

    fresh();
    shadow( "$y$one" );
    ctx.changes_unseen = 1;
    logon( "alpha" ); logon( "alpha" ); logon( "alpha" );
    ok( file.count == 1 && NET( 0 ) == 1 && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1, "the net went although a change would not be seen" );
    memcpy( id, keys[0].id, 16 ); memcpy( secret, keys[0].secret, 32 );
    shadow( "$y$two" );
    logon( "beta" );
    ok( file.count == 1 && key_count == 1 && !memcmp( keys[0].secret, secret, 32 ), "an unseen change closed the older data" );
    logon( "beta" );
    ok( file.count == 1 && key_count == 1 && NET( 0 ) == 1, "the logon after it" );

    /* the line is there again: bound as before, and a reset is one */
    ctx.changes_unseen = 0;
    logon( "beta" );
    ok( !NET( 0 ), "the net stays when changes are seen again" );
    /* and taken out later */
    ctx.changes_unseen = 1;
    logon( "beta" );
    ok( NET( 0 ) == 1 && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1, "no net for a line that was taken out later" );
    shadow( "$y$three" );
    logon( "gamma" );
    ok( file.count == 1 && key_count == 1 && !memcmp( keys[0].secret, secret, 32 ), "a change after that closed the older data" );
    ctx.changes_unseen = 0;
    logon( "gamma" ); logon( "gamma" );
    shadow( "$y$four" );
    logon( "delta" );
    ok( file.count == 2 && !has_key( id ), "a reset with the line there closes the older data" );

    /* with automatic logon: the kept one is not given up on a sign that may be the user's own change */
    fresh();
    shadow( "$y$one" );
    ctx.changes_unseen = 1;
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    logon( "alpha" ); logon( "alpha" );
    memcpy( id, keys[0].id, 16 );
    ok( KEPT( 0 ) == 1, "setup of a kept one" );
    shadow( "$y$two" );
    ok( !protect_automatic_logon( &ctx, dir_fd ), "an automatic logon after an unseen change closed the data" );
    logon( "beta" );
    ok( file.count == 1 && has_key( id ), "a kept one was given up after an unseen change" );
    ctx.changes_unseen = 0;
    shadow( "$y$three" );
    logon( "gamma" );
    ok( file.count == 2 && !has_key( id ), "a reset with automatic logon and the line there" );
}

/* 4.8.5: a user takes the own password away; and it does not happen after all */
static void test_own_password_removed(void)
{
    uint8_t id[16], old_id[16];

    /* an older record beside the current one, linked to it */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( old_id, keys[0].id, 16 );
    shadow( "$y$two" );
    logon( "beta" ); logon( "beta" );
    shadow( "$y$three" ); logon( "alpha" ); logon( "alpha" );
    memcpy( id, file.records[0].id, 16 );
    ok( file.count == 3 && has_key( id ) && has_key( old_id ) && !NET( 0 ), "setup: %u records", file.count );

    ok( protect_change( &ctx, dir_fd, "wrong", "" ) == PROTECT_NO, "a wrong password took itself away" );
    load();
    ok( !NET( 0 ) && !opens_without_password( id ), "after a wrong password" );
    ok( protect_change( &ctx, dir_fd, "alpha", "" ) == PROTECT_DONE, "take the password away" );
    load();
    ok( opens_without_password( id ) && opens_without_password( old_id ), "the data does not open without a password" );

    /* the empty password was not set: as before */
    ok( protect_change_undone( &ctx, dir_fd, "wrong" ) == PROTECT_NO, "undone with a wrong password" );
    load();
    ok( opens_without_password( id ), "a wrong password changed something" );
    ok( protect_change_undone( &ctx, dir_fd, "alpha" ) == PROTECT_DONE, "undo" );
    load();
    ok( !NET( 0 ) && KEPT( 0 ) == 1 && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1 && !PASSWORDS( 0, WEXPROT_PENDING ), "after the undo" );
    ctx.automatic = PROTECT_AUTOMATIC_NO;
    logon( "alpha" );
    ok( file.count == 3 && has_key( id ) && has_key( old_id ), "the password after the undo" );
    ok( !opens_without_password( id ) && !opens_without_password( old_id ), "the data still opens without a password after the undo and a logon" );
    ctx.automatic = PROTECT_AUTOMATIC_UNKNOWN;

    /* and set: a blank logon changes nothing, the next password binds again */
    protect_change( &ctx, dir_fd, "alpha", "" );
    shadow( "" );
    protect_blank_logon( &ctx, dir_fd );
    load();
    ok( file.count == 3 && opens_without_password( id ) && opens_without_password( old_id ), "a blank logon after the own change closed something" );
    shadow( "$y$four" );
    logon( "gamma" ); logon( "gamma" );
    ok( file.count == 3 && has_key( id ) && has_key( old_id ) && !NET( 0 ), "the next password" );

    /* the empty password was never set, and nobody undid it (the dialog ended): bound again at the next logons */
    fresh();
    shadow( "$y$one" );
    logon( "alpha" ); logon( "alpha" );
    memcpy( id, keys[0].id, 16 );
    protect_change( &ctx, dir_fd, "alpha", "" );
    logon( "alpha" ); logon( "alpha" );
    ok( file.count == 1 && has_key( id ) && !NET( 0 ) && !KEPT( 0 ) && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1 && !PASSWORDS( 0, WEXPROT_PENDING ), "the dialog ended in between: unbound for good" );
    /* it was set, and later the same password again */
    protect_change( &ctx, dir_fd, "alpha", "" );
    shadow( "" ); protect_blank_logon( &ctx, dir_fd );
    shadow( "$y$two" );
    logon( "alpha" ); logon( "alpha" );
    ok( file.count == 1 && has_key( id ) && !NET( 0 ) && !KEPT( 0 ) && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1, "the same password set again: unbound for good" );
    /* a pending one that has a successor changes nothing, as before */
    change( "alpha", "beta" );
    logon( "alpha" );
    ok( key_count == 1 && PASSWORDS( 0, WEXPROT_ACTIVE ) == 1 && PASSWORDS( 0, WEXPROT_PENDING ) == 1, "a pending one took its successor's place" );
    logon( "beta" );
    ok( key_count == 1 && !PASSWORDS( 0, WEXPROT_PENDING ), "the successor afterwards" );

    /* with automatic logon: undone, and the next automatic logon finds the data open */
    fresh();
    shadow( "$y$one" );
    ctx.automatic = PROTECT_AUTOMATIC_YES;
    logon( "alpha" ); logon( "alpha" );
    memcpy( id, keys[0].id, 16 );
    ctx.automatic = PROTECT_AUTOMATIC_UNKNOWN;
    ok( KEPT( 0 ) == 1 && protect_change( &ctx, dir_fd, "alpha", "" ) == PROTECT_DONE && protect_change_undone( &ctx, dir_fd, "alpha" ) == PROTECT_DONE, "setup with automatic logon" );
    ok( !protect_automatic_logon( &ctx, dir_fd ), "the undo closed the data for automatic logon" );
    load();
    ok( KEPT( 0 ) == 1, "the kept one after the undo" );
    /* the helper has no shadow entry: a wrong password is not made good by the kept one */
    ctx.digest = NULL;
    {
        uint8_t before[WEXPROT_MAX], after[WEXPROT_MAX];
        ssize_t size, size2;
        int fd = openat( dir_fd, name, O_RDONLY );

        size = read( fd, before, sizeof(before) ); close( fd );
        ok( protect_change( &ctx, dir_fd, "wrong", "" ) == PROTECT_NO, "a wrong password was taken because of the kept one" );
        fd = openat( dir_fd, name, O_RDONLY ); size2 = read( fd, after, sizeof(after) ); close( fd );
        ok( size > 0 && size == size2 && !memcmp( before, after, size ), "and changed the file" );
    }
    /* no time to try every password: that is no "no" */
    fresh();
    shadow( "$y$one" );
    ctx.opslimit = 3; ctx.memlimit = 65536;
    logon( "alpha" ); logon( "alpha" );
    change( "alpha", "beta" );
    ctx.budget_ms = 1;
    ok( protect_change( &ctx, dir_fd, "wrong", "" ) == -1, "a password that was not tried on everything got a no" );
    ctx.budget_ms = 0; ctx.opslimit = 1; ctx.memlimit = 8;

    fresh();
    ok( protect_change( &ctx, dir_fd, "alpha", "" ) == PROTECT_NONE && protect_change_undone( &ctx, dir_fd, "alpha" ) == PROTECT_NONE && !file.count, "without a file" );
}

int main( int argc, char **argv )
{
    char cmd[128];

    (void)argv;
    verbose = argc > 1;
    ring = mmap( NULL, sizeof(*ring), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0 );
    if (ring == MAP_FAILED || protect_init() || !mkdtemp( home ) || (home_fd = open( home, O_RDONLY | O_DIRECTORY )) == -1) return 2;
    ok( protect_open_folder( home_fd, 0 ) == -1, "a folder that is not there" );
    if ((dir_fd = protect_open_folder( home_fd, 1 )) == -1) { perror( "folder" ); return 2; }
    test_folder();
    test_new_account();
    test_change();
    test_reset();
    test_history_stays_open();
    test_old_password_back_cut();
    test_folder_sync_fails();
    test_blank_with_history();
    test_blank_with_a_link_to_an_older_record();
    test_changed_between_auth_and_session();
    test_kept();
    test_automatic();
    test_server_first();
    test_bad_files();
    test_moved_protector();
    test_two_logons();
    test_killed();
    test_keyring_after_a_reset();
    test_blank_by_an_administrator();
    test_time();
    test_domain();
    test_changes_unseen();
    test_own_password_removed();
    fresh();
    wexprot_free( &file );
    snprintf( cmd, sizeof(cmd), "rm -rf %s", home );
    if (system( cmd )) printf( "cannot remove %s\n", home );
    printf( "protect: %d checks, %d failures\n", checks, failures );
    return failures != 0;
}
