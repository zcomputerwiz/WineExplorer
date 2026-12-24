/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * wex-protect-recover: a domain account's CryptProtectData secret and the domain controller (docs/DPAPI_SECRETS.md 4.9.10).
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

/* A unit of the user manager starts it on the flag that pam_wexprotect sets, and a timer again while something is left to do. One run does what is
 * possible now and ends:
 *   - the secret is open (in the user keyring), but no controller can give it back yet: a copy is wrapped for the domain's key and restored once;
 *   - the password was changed elsewhere: the controller gives the secret back, and the kept key of the new password becomes its protector;
 *   - older records that nothing opens any more: the same, and a link to the current one.
 * It asks the controller without any lock, and protect.c reads the file again before each change. */

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "bkrp.h"
#include "flag.h"
#include "keyring.h"
#include "protect.h"

#ifndef BKRP_STATE
#define BKRP_STATE "/var/lib/wineexplorer/bkrp"
#endif

#define HELPER_MS    35000      /* the helper ends itself after 30 s */
#define REQUESTS_MAX 12         /* to the controller, in one run */
#define FIRST_WAIT   3600       /* s, after a refusal; */
#define NEXT_WAIT    86400      /* and after each later one (S2) */

struct service
{
    struct protect ctx;
    int            dir_fd;
    const char    *ccache;
    uint8_t        cert[BKRP_CERTIFICATE_MAX];
    size_t         cert_len;    /* 0: the domain's key is not here (yet) */
    uint8_t        guid[16];    /* its name, as in a wrapped copy */
    int            requests;
    int            left;        /* there is something to do another time */
    int            refused;     /* a controller refused something in this run */
};

/* S-1-5-21-a-b-c-rid */
static int parse_sid( const char *name, uint8_t sid[28], size_t *domain_len )
{
    unsigned int sub[5] = { 21 }, i, j;
    char again[64];

    if (sscanf( name, "S-1-5-21-%10u-%10u-%10u-%10u", &sub[1], &sub[2], &sub[3], &sub[4] ) != 4) return -1;
    snprintf( again, sizeof(again), "S-1-5-21-%u-%u-%u-%u", sub[1], sub[2], sub[3], sub[4] );
    if (strcmp( name, again )) return -1;
    memcpy( sid, "\1\5\0\0\0\0\0\5", 8 );
    for (i = 0; i < 5; i++) for (j = 0; j < 4; j++) sid[8 + 4 * i + j] = sub[i] >> (8 * j);
    *domain_len = strrchr( name, '-' ) - name;
    return 0;
}

/* the domain's preferred key, which wex-bkrp-key keeps: root's own files */
static void read_certificate( struct service *s, size_t domain_len )
{
    char path[160], name[64];
    unsigned int part[11];
    struct stat st;
    ssize_t got;
    int fd, i;

    snprintf( path, sizeof(path), BKRP_STATE "/%.*s/preferred", (int)domain_len, s->ctx.name );
    if ((got = readlink( path, name, sizeof(name) - 1 )) <= 0) return;
    name[got] = 0;
    if (got != 40 || sscanf( name, "%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x.cer", &part[0], &part[1], &part[2], &part[3], &part[4], &part[5], &part[6],
                             &part[7], &part[8], &part[9], &part[10] ) != 11) return;
    for (i = 0; i < 4; i++) s->guid[i] = part[0] >> (8 * i);
    for (i = 0; i < 2; i++) s->guid[4 + i] = part[1] >> (8 * i);
    for (i = 0; i < 2; i++) s->guid[6 + i] = part[2] >> (8 * i);
    for (i = 0; i < 8; i++) s->guid[8 + i] = part[3 + i];
    if ((fd = open( path, O_RDONLY | O_NONBLOCK | O_CLOEXEC )) == -1) return;
    if (!fstat( fd, &st ) && S_ISREG( st.st_mode ) && !st.st_uid && !(st.st_mode & (S_IWGRP | S_IWOTH)) && st.st_size > 0 &&
        st.st_size <= (off_t)sizeof(s->cert) && (got = read( fd, s->cert, sizeof(s->cert) )) == st.st_size) s->cert_len = got;
    close( fd );
}

/* ---- what protect.c calls ---- */

static void log_msg( void *arg, const char *msg )
{
    (void)arg;
    syslog( LOG_INFO, "%s", msg );
}

static int add_key( void *arg, const uint8_t id[WEXPROT_ID_SIZE], const uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    const struct service *s = arg;

    if (!keyring_add( s->ctx.name, id, secret )) return 0;
    syslog( LOG_WARNING, "a key cannot be put into the keyring (error %d)", errno );
    return -1;
}

static int get_key( void *arg, const uint8_t id[WEXPROT_ID_SIZE], uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    const struct service *s = arg;

    return keyring_get( s->ctx.name, id, secret );
}

/* (only a logon does these) */
static int remove_keys( void *arg ) { (void)arg; return 0; }
static void keep_kek( void *arg, const struct protect_kek *kek ) { (void)arg; (void)kek; }
static void recover( void *arg, enum protect_recover why ) { (void)arg; (void)why; }

/* ---- the work ---- */

static int is_records( const struct wexprot_record *rec, const uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    uint8_t kcv[WEXPROT_KCV_SIZE];

    protect_kcv( secret, kcv );
    return !memcmp( kcv, rec->kcv, sizeof(kcv) );
}

static int from_keyring( const struct service *s, const struct wexprot_record *rec, uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    return !keyring_get( s->ctx.name, rec->id, secret ) && is_records( rec, secret );
}

static int ask( struct service *s, const void *wrapped, size_t len, uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    if (!s->ccache || s->requests++ >= REQUESTS_MAX) return BKRP_UNREACHABLE;
    return bkrp_restore( s->ccache, wrapped, len, secret, HELPER_MS );
}

/* The record's secret from a controller: BKRP_OK; BKRP_REFUSED when each of its active copies was refused or is of no use; BKRP_UNREACHABLE when
 * that is not known; -1 when it has none */
static int restore( struct service *s, const struct wexprot_record *rec, uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    const uint8_t *wrapped;
    int ret = -1, status;
    uint32_t i;
    size_t len;

    for (i = rec->count; i-- > 0;)  /* the newest first */
    {
        if (rec->protectors[i].state != WEXPROT_ACTIVE || !(len = protect_backup_data( &rec->protectors[i], &wrapped ))) continue;
        status = ask( s, wrapped, len, secret );
        if (status == BKRP_OK && is_records( rec, secret )) return BKRP_OK;
        if (status == BKRP_OK)
        {
            syslog( LOG_WARNING, "the domain controller gave another secret back than the record's: it is not used" );
            explicit_bzero( secret, WEXPROT_SECRET_SIZE );
        }
        else if (status != BKRP_REFUSED && status != BKRP_BAD_REQUEST) return BKRP_UNREACHABLE;
        ret = BKRP_REFUSED;
    }
    return ret;
}

/* the current record's secret is at hand: is there a kept key of a password that waits for it (C2)? */
static void use_kept_key( struct service *s, const struct wexprot_record *rec, const uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    struct protect_kek kek, now;

    if (keyring_get_pending( s->ctx.name, &kek, sizeof(kek) )) return;
    if (protect_use_kek( &s->ctx, s->dir_fd, rec->id, secret, &kek )) s->left = 1;
    else
    {
        syslog( LOG_INFO, "the new password opens the protected data from now on" );
        /* a newer logon may have put another one there (S3) */
        if (!keyring_get_pending( s->ctx.name, &now, sizeof(now) ))
        {
            if (!memcmp( now.salt, kek.salt, sizeof(kek.salt) )) keyring_drop_pending( s->ctx.name );
            else s->left = 1;
        }
        explicit_bzero( &now, sizeof(now) );
    }
    explicit_bzero( &kek, sizeof(kek) );
}

/* a copy of the record for the domain's key, in this format: its length */
static size_t find_copy( const struct service *s, const struct wexprot_record *rec, uint32_t format, int state, const uint8_t **wrapped )
{
    uint32_t i;
    size_t len;

    for (i = 0; i < rec->count; i++)
        if (rec->protectors[i].state == state && (len = protect_backup_data( &rec->protectors[i], wrapped )) && (*wrapped)[0] == format &&
            !memcmp( *wrapped + 12, s->guid, sizeof(s->guid) )) return len;
    return 0;
}

/* a copy that a controller has given back once, for the key that the domain prefers now */
static void make_copy( struct service *s, const struct wexprot_record *rec, const uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    uint8_t back[WEXPROT_SECRET_SIZE], out[BKRP_WRAPPED_MAX];
    const uint8_t *wrapped;
    uint32_t i, format;
    int status;
    size_t len;

    if (!s->cert_len)
    {
        for (i = 0; i < rec->count; i++)
            if (rec->protectors[i].state == WEXPROT_ACTIVE && protect_backup_data( &rec->protectors[i], &wrapped )) return;
        s->left = 1;
        return;
    }
    for (format = 3; format >= 2; format--) if (find_copy( s, rec, format, WEXPROT_ACTIVE, &wrapped )) return;
    s->left = 1;
    for (format = 3; format >= 2; format--)
    {
        if (!(len = find_copy( s, rec, format, WEXPROT_PENDING, &wrapped )))
        {
            if ((status = bkrp_wrap( format, s->cert, s->cert_len, s->ctx.sid, s->ctx.sid_len, secret, out, &len, HELPER_MS )))
            {
                syslog( LOG_WARNING, "no copy can be made for the domain's key (status %d)", status );
                return;
            }
            if (protect_add_backup( &s->ctx, s->dir_fd, rec->id, out, len )) return;
            wrapped = out;
        }
        status = ask( s, wrapped, len, back );
        if (status == BKRP_OK && !memcmp( back, secret, sizeof(back) ))
        {
            if (!protect_confirm_backup( &s->ctx, s->dir_fd, rec->id, wrapped, len, back ))
            {
                syslog( LOG_NOTICE, "the domain can give this account's key back from now on" );
                s->left = 0;
            }
            explicit_bzero( back, sizeof(back) );
            return;
        }
        explicit_bzero( back, sizeof(back) );
        if (status != BKRP_OK && status != BKRP_REFUSED && status != BKRP_BAD_REQUEST) return;
        syslog( LOG_WARNING, "the domain controller does not give the key back that was wrapped in format %u", format );
        s->refused = 1;  /* the older format, then */
    }
}

static void work( struct service *s )
{
    uint8_t secret[WEXPROT_SECRET_SIZE];
    struct wexprot file;
    int open, status, copy_left;
    uint32_t i;

    if (protect_read( &s->ctx, s->dir_fd, &file )) return;
    if (!file.count) goto done;
    if ((open = from_keyring( s, &file.records[0], secret ))) use_kept_key( s, &file.records[0], secret );
    else if (!(status = restore( s, &file.records[0], secret )))
    {
        syslog( LOG_NOTICE, "a domain controller has given this account's key back" );
        /* in this order: a logon that finds the secret in the keyring may seal a still newer password, which must stay the active one */
        use_kept_key( s, &file.records[0], secret );
        if (protect_secret_back( &s->ctx, s->dir_fd, file.records[0].id, secret )) s->left = 1;
        open = 1;
    }
    else if (status > 0)
    {
        s->left = 1;
        if (status == BKRP_REFUSED)
        {
            syslog( LOG_WARNING, "the domain controller refuses to give this account's key back" );
            s->refused = 1;
            protect_note_refusal( &s->ctx, s->dir_fd, file.records[0].id, time( NULL ) );
        }
    }
    if (!open) goto done;

    protect_forget_refusal( &s->ctx, s->dir_fd );
    copy_left = s->left;
    s->left = 0;
    make_copy( s, &file.records[0], secret );
    s->left |= copy_left;
    /* what neither a password nor a link has opened */
    for (i = 1; i < file.count; i++)
    {
        if (from_keyring( s, &file.records[i], secret ) || (status = restore( s, &file.records[i], secret )) == -1) continue;
        if (status == BKRP_OK && !protect_secret_back( &s->ctx, s->dir_fd, file.records[i].id, secret )) continue;
        s->left = 1;
        if (status == BKRP_REFUSED) s->refused = 1;
        else break;
    }
done:
    explicit_bzero( secret, sizeof(secret) );
    wexprot_free( &file );
}

int main(void)
{
    static struct service s;
    struct rlimit none = { 0, 0 };
    size_t domain_len;
    struct passwd *pw;
    struct flag flag;
    uint8_t sid[28];
    int home_fd;
    time_t now;

    /* a secret passes through this process (S4) */
    if (setrlimit( RLIMIT_CORE, &none ) || prctl( PR_SET_DUMPABLE, 0 )) return 1;
    openlog( "wex-protect-recover", 0, LOG_AUTHPRIV );
    signal( SIGPIPE, SIG_IGN );
    umask( 077 );
    if (getuid() < 1000 || getuid() != geteuid() || !flag_take( &flag )) return 0;
    now = time( NULL );
    if (flag.next > now && flag.next <= now + NEXT_WAIT) return 0;  /* (a time further away is none of ours) */
    if (parse_sid( flag.sid_name, sid, &domain_len ))
    {
        flag_drop( &flag );
        return 0;
    }
    s.ctx.sid = sid;
    s.ctx.sid_len = sizeof(sid);
    s.ctx.name = flag.sid_name;
    s.ctx.domain = 1;
    s.ctx.add_key = add_key;
    s.ctx.get_key = get_key;
    s.ctx.remove_keys = remove_keys;
    s.ctx.keep_kek = keep_kek;
    s.ctx.recover = recover;
    s.ctx.log = log_msg;
    s.ctx.arg = &s;
    s.ccache = flag.ccache[0] ? flag.ccache : NULL;
    s.dir_fd = -1;
    if ((pw = getpwuid( getuid() )) && (home_fd = open( pw->pw_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC )) != -1)
    {
        s.dir_fd = protect_open_folder( home_fd, 0 );
        if (s.dir_fd == -1 && errno == ENOENT)  /* nothing was protected yet */
        {
            flag_drop( &flag );
            return 0;
        }
        close( home_fd );
    }
    if (s.dir_fd == -1 || protect_init() || keyring_prepare())
    {
        syslog( LOG_WARNING, "the protector folder or the keyring cannot be used (error %d)", errno );
        return 1;
    }
    read_certificate( &s, domain_len );
    work( &s );
    if (!s.left) flag_drop( &flag );
    else
    {
        flag.refusals = s.refused ? flag.refusals + 1 : 0;
        flag.next = !s.refused ? 0 : time( NULL ) + (flag.refusals == 1 ? FIRST_WAIT : NEXT_WAIT);
        flag_keep( &flag );
    }
    return 0;
}
