/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * pam_wexprotect.so: opens an account's CryptProtectData secret with its logon password (docs/DPAPI_SECRETS.md 4.8,
 * 4.10).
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

/* auth      keeps the password that PAM accepted, in locked memory, and nothing else
 * session   a child that is the user opens the secrets with it and puts them into the user's kernel keyring, where the
 *           user's wineserver reads them; the password is wiped whatever the outcome. At an automatic logon there is no
 *           password: the child only closes what an administrator's reset has to close (4.11). An account without a
 *           password gets a new record when somebody took its password away without giving it (4.8.5)
 * password  the user's own change, both passwords known: the same kind of child adds a protector for the new one
 *
 * Every entry point returns PAM_IGNORE, always: this module can neither refuse nor hold up a logon beyond its deadline.
 * It acts only in the services below, whatever the PAM files say, and never writes key material or a password. */

#define PAM_SM_AUTH
#define PAM_SM_SESSION
#define PAM_SM_PASSWORD

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <shadow.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include <security/pam_ext.h>
#include <security/pam_modules.h>

#include <sodium.h>

#include "account.h"
#include "flag.h"
#include "keyring.h"
#include "lightdm.h"
#include "protect.h"
#include "recovery.h"

/* the rest of the module is hidden: it shares its process with every other module */
#define EXPORT __attribute__((visibility("default")))

#define DEADLINE_MS  8000   /* the parent ends the child then */
#define BUDGET_MS    6000   /* the child's own limit for key derivations */
#define ASK_MS       1000   /* for lightdm's answer; out of the two above */
#define RESTORE_MS   5000   /* for a domain controller's, at most (4.9.4); */
#define SPARE_MS     700    /* and so much is left of the deadline after it, to write the file */
#ifndef LIGHTDM
#define LIGHTDM      "/usr/sbin/lightdm"
#endif
#ifndef PASSWORD_STACK
#define PASSWORD_STACK "/etc/pam.d/common-password"
#endif
#define FIRST_UID    1000   /* accounts of people; root and the system's have no keys of this kind */
#define STASH        "wexprotect_password"
#define STAMP        "wexprotect_stamp"   /* the shadow entry's digest at the time of the password check */

enum { ACT_LOGON = 1, ACT_PASSWORD = 2, ACT_AUTOMATIC = 4 };

/* The module's own allowlist (N2): common-auth and common-session are also read by sudo, su and the lockers */
static int allowed( pam_handle_t *pamh, int act )
{
    static const struct { const char *name; int act; } services[] =
    {
        { "lightdm", ACT_LOGON | ACT_PASSWORD }, { "login", ACT_LOGON | ACT_PASSWORD },
        { "sshd", ACT_LOGON | ACT_PASSWORD }, { "passwd", ACT_PASSWORD },
        { "lightdm-autologin", ACT_AUTOMATIC },
    };
    const void *service = NULL;
    size_t i;

    if (pam_get_item( pamh, PAM_SERVICE, &service ) != PAM_SUCCESS || !service) return 0;
    for (i = 0; i < sizeof(services) / sizeof(services[0]); i++)
        if (!strcmp( service, services[i].name )) return services[i].act & act;
    return 0;
}

static const char *get_item( pam_handle_t *pamh, int item )
{
    const void *val = NULL;

    return pam_get_item( pamh, item, &val ) == PAM_SUCCESS ? val : NULL;
}

/* the password in memory that is locked, guarded and wiped when PAM drops it */
static void free_stash( pam_handle_t *pamh, void *data, int status )
{
    (void)pamh;
    (void)status;
    sodium_free( data );
}

static char *lock_away( const char *str )
{
    size_t size = strlen( str ) + 1;
    char *ret = sodium_malloc( size );

    if (ret) memcpy( ret, str, size );
    return ret;
}

struct job
{
    const char    *password;      /* the old one for a change; NULL for an automatic logon */
    const char    *new_password;  /* NULL for a logon */
    struct passwd  pw;
    struct account account;
    uint8_t        digest[PROTECT_DIGEST_SIZE];
    int            have_digest;
    uint8_t        stamp[PROTECT_DIGEST_SIZE];  /* the same of the time of the password check (keep_stamp) */
    int            have_stamp;
    int            blank;         /* the account has no password: the shadow field is there and empty */
    enum protect_automatic automatic;
    unsigned int   used_ms;       /* of the deadline and the budget, before the child */
    int            changes_unseen;  /* the module has no line in the password stack */
    int            closed;        /* (in the child) a domain account's secret has to come back */
    const char    *ccache;        /* the logon's Kerberos tickets, for a domain account's recovery service; or NULL */
};

/* ---- the child, which is the user ---- */

static void child_log( void *arg, const char *msg )
{
    (void)arg;
    /* nothing in protect.c formats key material */
    syslog( LOG_AUTHPRIV | LOG_NOTICE, "pam_wexprotect: %s", msg );
}

static int child_add_key( void *arg, const uint8_t id[WEXPROT_ID_SIZE], const uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    const struct job *job = arg;

    if (!keyring_add( job->account.sid_name, id, secret )) return 0;
    syslog( LOG_AUTHPRIV | LOG_WARNING, "pam_wexprotect: a key cannot be put into the keyring (error %d)", errno );
    return -1;
}

static int child_remove_keys( void *arg )
{
    (void)arg;
    return keyring_remove_all() == -1 ? -1 : 0;
}

/* ---- a domain account's (4.9.10) ---- */

static int child_get_key( void *arg, const uint8_t id[WEXPROT_ID_SIZE], uint8_t secret[WEXPROT_SECRET_SIZE] )
{
    const struct job *job = arg;

    return keyring_get( job->account.sid_name, id, secret );
}

static void child_keep_kek( void *arg, const struct protect_kek *kek )
{
    const struct job *job = arg;

    if (kek ? keyring_keep_pending( job->account.sid_name, kek, sizeof(*kek) ) : keyring_drop_pending( job->account.sid_name ))
        syslog( LOG_AUTHPRIV | LOG_WARNING, "pam_wexprotect: the key of the new password cannot be kept or removed (error %d)", errno );
}

static void child_recover( void *arg, enum protect_recover why )
{
    struct job *job = arg;

    if (why == PROTECT_CLOSED) job->closed = 1;
    if (flag_set( job->account.sid_name, job->ccache ))
        syslog( LOG_AUTHPRIV | LOG_INFO, "pam_wexprotect: %s: the recovery service cannot be asked for (error %d)", job->pw.pw_name, errno );
    if (why == PROTECT_NO_BACKUP)
        syslog( LOG_AUTHPRIV | LOG_INFO, "pam_wexprotect: %s: no domain controller has a copy of this account's key yet, so its protected data is not "
                "bound to the password", job->pw.pw_name );
}

/* After a domain account's logon. The password was changed elsewhere (CLOSED), and a controller may be there now: one try with what is left of the time, so that the
 * session starts with the secret open. The flag for the service is set already then: whatever stops this, the service goes on. And at every logon: the flag says what
 * is left, also what protect.c does not see (an older record that is still closed, another key of the domain) */
static void after_logon( struct job *job, const struct protect *ctx, int dir_fd, unsigned int start )
{
    struct recovery r = { .ctx = ctx, .dir_fd = dir_fd, .ccache = job->ccache, .requests = 2, .quiet = 1 };
    unsigned int end = start - job->used_ms + DEADLINE_MS - SPARE_MS;
    uint8_t secret[WEXPROT_SECRET_SIZE];
    struct wexprot file;

    r.deadline_ms = recovery_now_ms() + RESTORE_MS;
    if ((int)(r.deadline_ms - end) > 0) r.deadline_ms = end;
    if (!r.deadline_ms) r.deadline_ms = 1;
    signal( SIGPIPE, SIG_IGN );
    if (protect_read( ctx, dir_fd, &file )) return;
    if (job->closed && file.count)
    {
        /* (a logon that lost the race for the file twice does not know that another one has opened it) */
        if (recovery_from_keyring( &r, &file.records[0], secret )) recovery_use_kept_key( &r, &file.records[0], secret );
        else if (!recovery_restore( &r, &file.records[0], secret )) recovery_finish( &r, &file.records[0], secret );
        explicit_bzero( secret, sizeof(secret) );
        wexprot_free( &file );
        if (protect_read( ctx, dir_fd, &file )) return;
    }
    if (recovery_wanted( &r, &file )) flag_set( job->account.sid_name, job->ccache );
    else flag_withdraw();
    wexprot_free( &file );
}

static int become_user( const struct passwd *pw )
{
    return !setresgid( pw->pw_gid, pw->pw_gid, pw->pw_gid ) && !setresuid( pw->pw_uid, pw->pw_uid, pw->pw_uid ) &&
           getuid() == pw->pw_uid && geteuid() == pw->pw_uid && setuid( 0 ) == -1;
}

static void __attribute__((noreturn)) run_child( struct job *job, pid_t parent )
{
    struct protect ctx =
    {
        .sid = job->account.sid, .sid_len = job->account.sid_len, .name = job->account.sid_name,
        .digest = job->have_stamp ? job->stamp : job->have_digest ? job->digest : NULL,
        .digest_now = job->have_stamp && job->have_digest ? job->digest : NULL, .budget_ms = BUDGET_MS - job->used_ms,
        .automatic = job->automatic, .changes_unseen = job->changes_unseen,
        .add_key = child_add_key, .remove_keys = child_remove_keys, .log = child_log, .arg = job,
        .domain = job->account.domain, .get_key = child_get_key, .keep_kek = child_keep_kek, .recover = child_recover,
    };
    unsigned int start = recovery_now_ms();
    int home_fd, dir_fd;

    /* the groups are root's to drop, so before the uid */
    if (setgroups( 0, NULL ) || !become_user( &job->pw )) _exit( 1 );
    /* the kernel does this by itself only as fs.suid_dumpable says, and the password is in this process (S5) */
    prctl( PR_SET_DUMPABLE, 0 );
    /* the kernel forgets this one when the uid changes, so it is set here; the parent may have gone before that */
    prctl( PR_SET_PDEATHSIG, SIGKILL );
    if (getppid() != parent) _exit( 1 );
    umask( 077 );
    if (job->password && keyring_prepare())
        syslog( LOG_AUTHPRIV | LOG_WARNING, "pam_wexprotect: no user keyring (error %d)", errno );

    if ((home_fd = open( job->pw.pw_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC )) == -1) _exit( 1 );  /* no home yet */
    if (!job->password && job->blank)
    {
        /* (no folder: nothing was protected yet, and Wine's server makes it) */
        if ((dir_fd = protect_open_folder( home_fd, 0 )) != -1) protect_blank_logon( &ctx, dir_fd );
        _exit( 0 );
    }
    if (!job->password)
    {
        /* nothing is made here: no folder either */
        if ((dir_fd = protect_open_folder( home_fd, 0 )) != -1 && protect_automatic_logon( &ctx, dir_fd ))
            syslog( LOG_AUTHPRIV | LOG_WARNING, "pam_wexprotect: automatic logon of %s: this account's protected data (saved "
                    "passwords, private keys) is closed; log on once with the password", job->pw.pw_name );
        _exit( 0 );
    }
    if ((dir_fd = protect_open_folder( home_fd, 1 )) != -1)
    {
        if (job->new_password) protect_change( &ctx, dir_fd, job->password, job->new_password );
        else
        {
            protect_logon( &ctx, dir_fd, job->password );
            if (job->account.domain) after_logon( job, &ctx, dir_fd, start );
        }
    }
    else syslog( LOG_AUTHPRIV | LOG_WARNING, "pam_wexprotect: the protector folder cannot be used (error %d)", errno );
    _exit( 0 );
}

/* ---- the parent, which is root ---- */

static unsigned int now_ms(void)
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1000u + ts.tv_nsec / 1000000;
}

/* run the child under the deadline. How it ended does not matter to the logon */
static void run_job( pam_handle_t *pamh, struct job *job )
{
    struct sigaction dfl = { .sa_handler = SIG_DFL }, old;
    unsigned int start = now_ms(), used;
    int got, fd;
    struct pollfd pfd;
    pid_t pid, parent = getpid();

    /* the greeter's handler must not see a child that it does not know */
    sigaction( SIGCHLD, &dfl, &old );
    if (!(pid = fork()))
    {
        setpgid( 0, 0 );
        run_child( job, parent );
    }
    if (pid > 0)
    {
        fd = syscall( SYS_pidfd_open, pid, 0 );
        pfd.fd = fd;
        pfd.events = POLLIN;
        do
        {
            used = now_ms() - start + job->used_ms;
            got = fd == -1 ? 0 : poll( &pfd, 1, used < DEADLINE_MS ? DEADLINE_MS - used : 0 );
        } while (got == -1 && errno == EINTR);
        if (got <= 0) pam_syslog( pamh, LOG_WARNING, "the key step did not end in %d s: it is stopped", DEADLINE_MS / 1000 );
        /* Also when it has ended by itself: the helper may have been stopped in the middle of something that it had started. The number is still the child's,
         * nobody has waited for it yet */
        kill( -pid, SIGKILL );
        kill( pid, SIGKILL );
        if (fd != -1) close( fd );
        while (waitpid( pid, NULL, 0 ) == -1 && errno == EINTR) ;
    }
    sigaction( SIGCHLD, &old, NULL );
}

/* Is there a line of the module in the common password stack? Looked at on every logon: the file can be changed by hand or the profile switched off at any time, and
 * then the user's own change would look like an administrator's reset (4.9.11, P1). A file that cannot be read counts as none */
static int sees_changes(void)
{
    char line[1024], *p;
    int found = 0;
    FILE *f;

    if (!(f = fopen( PASSWORD_STACK, "re" ))) return 0;
    while (!found && fgets( line, sizeof(line), f ))
    {
        for (p = line; *p == ' ' || *p == '\t'; p++) ;
        if (*p == '-') p++;
        found = !strncmp( p, "password", 8 ) && (p[8] == ' ' || p[8] == '\t') && strstr( p, "pam_wexprotect.so" ) &&
                (!strchr( p, '#' ) || strchr( p, '#' ) > strstr( p, "pam_wexprotect.so" ));
    }
    fclose( f );
    return found;
}

/* 1 with the digest of the account's shadow entry; *BLANK: the entry is there and empty */
static int read_shadow( const char *user, uint8_t digest[PROTECT_DIGEST_SIZE], int *blank )
{
    struct spwd sp, *entry = NULL;
    char *buf = malloc( 16384 );
    int ret = 0;

    *blank = 0;
    if (!buf) return 0;
    if (!getspnam_r( user, &sp, buf, 16384, &entry ) && entry)
    {
        ret = protect_shadow_digest( entry->sp_pwdp, digest );
        *blank = entry->sp_pwdp && !*entry->sp_pwdp;
    }
    explicit_bzero( buf, 16384 );
    free( buf );
    return ret;
}

/* the account the job is for. 0 when there is nothing to do for it: a system account, one that the accounts map does not know (yet) */
static int prepare_job( const char *user, struct job *job, char *buf, size_t size )
{
    enum wex_account_status status;
    struct passwd *found;

    if (getpwnam_r( user, &job->pw, buf, size, &found ) || !found || job->pw.pw_uid < FIRST_UID) return 0;
    if ((status = account_lookup( job->pw.pw_name, job->pw.pw_uid, &job->account )))
    {
        /* the module is optional: it cannot hold up a logon or a change of the password, but it says what they leave behind */
        if (status != WEX_ACCOUNT_UNKNOWN)
            syslog( LOG_AUTHPRIV | LOG_WARNING, "pam_wexprotect: the accounts map is refused (%d: %s): protected data of %s stays closed at a logon, "
                    "and a new password does not open it", status, account_refusal( status ), job->pw.pw_name );
        return 0;
    }
    if (job->account.domain) return 1;  /* its password is the domain's: no shadow entry says anything about it */
    if (!sees_changes())
    {
        job->changes_unseen = 1;
        syslog( LOG_AUTHPRIV | LOG_WARNING, "pam_wexprotect: " PASSWORD_STACK " has no pam_wexprotect line, so a change of the own password would not be "
                "seen: protected data of %s is not bound to the password", job->pw.pw_name );
    }
    job->have_digest = read_shadow( user, job->digest, &job->blank );
    return 1;
}

static void free_stamp( pam_handle_t *pamh, void *data, int status )
{
    (void)pamh;
    (void)status;
    free( data );
}

/* The shadow entry that belongs to the kept password. It is read when the password has just been checked, not when the session opens: an administrator may have
 * reset it by then. This logon's password would open the record and give its protector the new entry's stamp, and the next logon, with the new password, would
 * find no sign of a reset: it could open nothing, and make nothing new either */
static void keep_stamp( pam_handle_t *pamh, const char *user )
{
    uint8_t *digest = malloc( PROTECT_DIGEST_SIZE );
    int blank;

    pam_set_data( pamh, STAMP, NULL, NULL );
    if (!digest || !user || !read_shadow( user, digest, &blank ) || pam_set_data( pamh, STAMP, digest, free_stamp ) != PAM_SUCCESS) free( digest );
}

/* keep the password for open_session, in place of an earlier one */
static void keep_password( pam_handle_t *pamh, const char *password )
{
    char *stash;

    if (protect_init() || !(stash = lock_away( password ))) return;
    if (pam_set_data( pamh, STASH, stash, free_stash ) != PAM_SUCCESS) sodium_free( stash );
}

EXPORT int pam_sm_authenticate( pam_handle_t *pamh, int flags, int argc, const char **argv )
{
    const char *user, *ruser, *password;
    int i;

    (void)flags;
    if (!allowed( pamh, ACT_LOGON )) return PAM_IGNORE;
    pam_set_data( pamh, STASH, NULL, NULL );  /* never one of an earlier authentication on the same handle */
    pam_set_data( pamh, STAMP, NULL, NULL );
    for (i = 0; i < argc; i++) if (!strcmp( argv[i], "no_password" )) return PAM_IGNORE;  /* the stack's token is none */
    if (!(user = get_item( pamh, PAM_USER )) || !(password = get_item( pamh, PAM_AUTHTOK )) || !*password) return PAM_IGNORE;
    /* one account authenticating as another is not that account's logon */
    if ((ruser = get_item( pamh, PAM_RUSER )) && *ruser && strcmp( ruser, user )) return PAM_IGNORE;
    keep_password( pamh, password );
    keep_stamp( pamh, user );
    return PAM_IGNORE;
}

EXPORT int pam_sm_setcred( pam_handle_t *pamh, int flags, int argc, const char **argv )
{
    (void)pamh; (void)flags; (void)argc; (void)argv;
    return PAM_IGNORE;
}

EXPORT int pam_sm_open_session( pam_handle_t *pamh, int flags, int argc, const char **argv )
{
    struct job job = { 0 };
    const void *password = NULL, *stamp = NULL;
    const char *user;
    char buf[4096];
    const char *why;
    unsigned int asked;

    (void)flags; (void)argc; (void)argv;
    if (allowed( pamh, ACT_AUTOMATIC ))
    {
        if ((user = get_item( pamh, PAM_USER )) && !protect_init() && prepare_job( user, &job, buf, sizeof(buf) ))
            run_job( pamh, &job );
        explicit_bzero( &job, sizeof(job) );
        return PAM_IGNORE;
    }
    if (!allowed( pamh, ACT_LOGON )) return PAM_IGNORE;
    /* nothing kept: a logon with a key, or auth ran in another process (N3) */
    if (pam_get_data( pamh, STASH, &password ) != PAM_SUCCESS || !password)
    {
        /* or the account has none, which its shadow field says */
        if ((user = get_item( pamh, PAM_USER )) && !protect_init() && prepare_job( user, &job, buf, sizeof(buf) ) && job.blank)
            run_job( pamh, &job );
        explicit_bzero( &job, sizeof(job) );
        return PAM_IGNORE;
    }
    if ((user = get_item( pamh, PAM_USER )) && prepare_job( user, &job, buf, sizeof(buf) ))
    {
        job.password = password;
        if (!job.account.domain && pam_get_data( pamh, STAMP, &stamp ) == PAM_SUCCESS && stamp)
        {
            memcpy( job.stamp, stamp, sizeof(job.stamp) );
            job.have_stamp = 1;
        }
        job.ccache = pam_getenv( pamh, "KRB5CCNAME" );
        asked = now_ms();
        if ((job.automatic = lightdm_ask( LIGHTDM, job.pw.pw_name, ASK_MS, &why )) == PROTECT_AUTOMATIC_UNKNOWN)
            pam_syslog( pamh, why == lightdm_missing ? LOG_DEBUG : LOG_WARNING, "lightdm's settings do not say whether %s is logged on automatically: %s. "
                        "Nothing is changed for automatic logon", job.pw.pw_name, why );
        job.used_ms = now_ms() - asked;
        if (job.used_ms > 2 * ASK_MS) job.used_ms = 2 * ASK_MS;
        run_job( pamh, &job );
    }
    explicit_bzero( &job, sizeof(job) );
    pam_set_data( pamh, STASH, NULL, NULL );  /* wipes and frees it: some greeters keep the handle for the session */
    return PAM_IGNORE;
}

EXPORT int pam_sm_close_session( pam_handle_t *pamh, int flags, int argc, const char **argv )
{
    (void)pamh; (void)flags; (void)argc; (void)argv;
    return PAM_IGNORE;  /* the keys go with the user's last session (wex-protect-revoke), not with this one (P4) */
}

EXPORT int pam_sm_chauthtok( pam_handle_t *pamh, int flags, int argc, const char **argv )
{
    const char *user, *old_password, *new_password;
    char *old_copy = NULL, *new_copy = NULL;
    const void *stash = NULL;
    struct job job = { 0 };
    char buf[4096];

    (void)argc; (void)argv;
    if (!(flags & PAM_UPDATE_AUTHTOK) || !allowed( pamh, ACT_PASSWORD )) return PAM_IGNORE;
    /* a password that had to be changed at the logon: the session that follows opens with the new one (F2) */
    if (allowed( pamh, ACT_LOGON ) && (new_password = get_item( pamh, PAM_AUTHTOK )) && *new_password &&
        pam_get_data( pamh, STASH, &stash ) == PAM_SUCCESS && stash)
    {
        keep_password( pamh, new_password );
        keep_stamp( pamh, get_item( pamh, PAM_USER ) );
    }
    /* without the old password (root's passwd) nothing can be opened: the next logon sees the reset */
    if (!(user = get_item( pamh, PAM_USER )) || !(old_password = get_item( pamh, PAM_OLDAUTHTOK )) ||
        !(new_password = get_item( pamh, PAM_AUTHTOK )))
        return PAM_IGNORE;
    if (!protect_init() && prepare_job( user, &job, buf, sizeof(buf) ) && (old_copy = lock_away( old_password )) &&
        (new_copy = lock_away( new_password )))
    {
        job.password = old_copy;
        job.new_password = new_copy;
        run_job( pamh, &job );
    }
    sodium_free( old_copy );
    sodium_free( new_copy );
    explicit_bzero( &job, sizeof(job) );
    return PAM_IGNORE;
}
