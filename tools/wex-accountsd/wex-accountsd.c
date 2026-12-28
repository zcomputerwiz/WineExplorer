/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * wex-accountsd: the accounts helper (docs/LOCAL_USERS_DESIGN.md, "Draft 3: the helper wex-accountsd and its link").
 *
 * A native program under its own system account (wexaccounts, no supplementary groups, not in the system group). It
 * makes the AccountsService and systemd D-Bus calls that Local Users and Groups needs, for the wineserver of session 0
 * and nobody else, and it is the one place that decides account policy. polkit names only this account.
 *
 *   - Socket activation: the SEQPACKET socket (accounts.sock) is a systemd socket unit's, root-owned, 0660, group of
 *     session 0's account only. One connection is served at a time (one request at a time, start to end, so the last
 *     administrator check and its change cannot race).
 *   - The peer check runs at accept, before anything is read: the pid from SO_PEERCRED, pinned with SO_PEERPIDFD (before
 *     Linux 6.5: the process start time read before and after), must be the MainPID of the unit of session 0's server
 *     (read from systemd at each connect), its uid the session 0 account's, and the process non-dumpable (its
 *     /proc/<pid>/stat file is owned by root). Anything else is dropped at once.
 *   - The server's verdict (none, user, elevated administrator) allows a class of operation and never more. The helper
 *     checks every rule it can itself: the uid range of /etc/login.defs, never root, system accounts, the grammar and
 *     collisions of names, the hash form, the last administrator, the built-in administrator, the caller's own
 *     account, logged-in users.
 *   - The password is only ever a crypt(3) SHA-512 hash made by the client, or the empty string for a blank password
 *     (docs/BLANK_PASSWORDS.md: an empty shadow field that only the greeter accepts); it is never logged.
 *
 * Usage: wex-accountsd [--config FILE]. Lab options (only with WEX_ACCOUNTSD_TEST=1 in the environment): --bus ADDRESS
 * (a private bus), --listen PATH (make and listen on this socket), --login-defs FILE, --admin-members a,b (instead of
 * the admin group), --mainpid PID or --mainpid-file FILE (instead of systemd's answer, the file read at each connect),
 * --any-dumpable (skip the non-dumpable check), --state-dir DIR (instead of /var/lib/wex-accountsd), --no-idle-exit.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <poll.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-bus.h>
#include <systemd/sd-daemon.h>

#include "../../src/include/wexaccounts_proto.h"
#include "../wex-accounts/rename_note.h"

#ifndef SO_PEERPIDFD
#define SO_PEERPIDFD 77
#endif

#define ACC_DEST "org.freedesktop.Accounts"
#define ACC_PATH "/org/freedesktop/Accounts"
#define ACC_IFACE "org.freedesktop.Accounts"
#define ACC_USER "org.freedesktop.Accounts.User"
#define SD_DEST "org.freedesktop.systemd1"
#define LOGIN_DEST "org.freedesktop.login1"

static struct
{
    char s0user[64], unit[128], admin_group[64], builtin[64], sync_unit[128], helper_user[64], blank_unit[128];
} cfg;

/* the group that Debian's greeter stacks let in without a password (pam_succeed_if user ingroup nopasswdlogin) */
#define BLANK_GROUP "nopasswdlogin"

/* The lab options below bypass the peer check (a private bus, a socket of their own, the MainPID from a file): they exist
 * only in a build made with -DWEX_ACCOUNTSD_LAB_TEST (scripts/test_accountsd.py builds one). The shipped binary has none of
 * them: it refuses the options, and scripts/test_accountsd_units.py checks that. */
#ifdef WEX_ACCOUNTSD_LAB_TEST
static int test_mode, any_dumpable, no_idle_exit;
static const char *test_bus, *test_listen, *test_login_defs, *test_admin_members, *test_mainpid_file;
static pid_t test_mainpid = -1;
static const char *group_path = "/etc/group", *passwd_path = "/etc/passwd", *common_auth_path = "/etc/pam.d/common-auth";
static const char *state_folder = RENAME_NOTE_FOLDER;
#else
#define common_auth_path "/etc/pam.d/common-auth"
#define group_path "/etc/group"
#define passwd_path "/etc/passwd"
#define state_folder RENAME_NOTE_FOLDER
#define test_mode 0
#define any_dumpable 0
#define no_idle_exit 0
#define test_bus ((const char *)NULL)
#define test_login_defs ((const char *)NULL)
#define test_admin_members ((const char *)NULL)
#endif
#define BUS_TIMEOUT_USEC (10 * 1000000ULL)          /* one call, at most */
/* The whole operation, with everything it waits for. The server gives up after 15 s (WEX_ACCOUNTS_TIMEOUT) and the Windows program is told 1722; an answer
 * comes before that, so that it is not told so about a change that is still being made. Our time runs from the accept, the server's from its connect: a request
 * that has waited behind another one has used up some of the server's already. Changes come one at a time, and one read before a change leaves it enough;
 * several slow reads do not (begin_change sees only that the server has gone) */
#define OP_TIME_USEC     (9 * 1000000ULL)
#define READ_TIME_USEC   (5 * 1000000ULL)
#define OP_START_USEC    (2 * 1000000ULL)           /* with less than this left no change is begun */
#define ROLLBACK_USEC    (3 * 1000000ULL)           /* what taking back an unfinished account may take beyond it */
#define DELETE_WAIT_USEC (8 * 1000000ULL)           /* how long DeleteUser(remove_files=1) waits before answering WEXA_DELETE_PENDING */
#define DELETE_FILES_TIMEOUT_USEC (30ULL * 60 * 1000000ULL) /* explicit bound for an asynchronous DeleteUser(remove_files=1) call */
#define CONN_IDLE_USEC (5 * 1000000ULL)             /* matches SO_RCVTIMEO on an idle client connection */

struct user_info
{
    char path[256], name[64], full[256];
    uint32_t uid, type, locked;
    int system_account;
};

struct pending_delete
{
    sd_bus_slot *slot;
    uint32_t uid;
    char logname[64];
    char err_name[128];
    struct user_info *snap;   /* taken before DeleteUser; excludes the account being deleted */
    uint32_t snap_count;
    int waiting;
    int done;
    int status;
};

static sd_bus *bus;
static struct pending_delete *pending_delete;
static unsigned int uid_min = 1000, uid_max = 60000;

/* the request that is being served */
static uint64_t op_deadline;    /* 0: none */
static int op_client = -1;      /* its connection */
static int op_changed;          /* the first change was sent */
static int op_unanswered;       /* the last call got no answer: whether it was done is not known */

static uint64_t monotonic_usec( void )
{
    struct timespec ts;

    if (clock_gettime( CLOCK_MONOTONIC, &ts ) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000);
}

/* the bus for the next call, which may take no longer than the operation still has */
static sd_bus *timed_bus( void )
{
    uint64_t left = BUS_TIMEOUT_USEC, now = monotonic_usec();

    if (op_deadline) left = op_deadline > now ? op_deadline - now : 1000;
    sd_bus_set_method_call_timeout( bus, left < BUS_TIMEOUT_USEC ? left : BUS_TIMEOUT_USEC );
    return bus;
}

/* Before a change. The first one of an operation is not begun when the server has given up already (this request has waited behind another one) or will before
 * there is an answer: then nothing is changed, as the caller is told. What follows the first one is finished, whoever still waits */
static int begin_change( void )
{
    struct pollfd pfd = { op_client, POLLRDHUP, 0 };

    if (op_changed) return 1;
    if (op_deadline && op_deadline < monotonic_usec() + OP_START_USEC) return 0;
    if (op_client != -1 && poll( &pfd, 1, 0 ) > 0) return 0;
    op_changed = 1;
    return 1;
}

static int bus_poll_timeout_ms( uint64_t deadline_a, int has_a, uint64_t deadline_b, int has_b )
{
    uint64_t target = UINT64_MAX, now, diff_ms;

    if (has_a && deadline_a < target) target = deadline_a;
    if (has_b && deadline_b < target) target = deadline_b;
    if (target == UINT64_MAX) return -1;
    now = monotonic_usec();
    if (target <= now) return 0;
    diff_ms = (target - now + 999ULL) / 1000ULL;
    return diff_ms > (uint64_t)INT_MAX ? INT_MAX : (int)diff_ms;
}

static void sanitize_err_name( char *out, size_t size, const char *in )
{
    size_t i = 0;

    if (!size) return;
    if (!in || !in[0]) in = "error";
    for (; in[i] && i + 1 < size; i++)
    {
        unsigned char c = (unsigned char)in[i];
        out[i] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
    }
    out[i] = 0;
}

static void logf_(const char *fmt, ...)
{
    va_list ap;
    va_start( ap, fmt );
    fprintf( stderr, "wex-accountsd: " );
    vfprintf( stderr, fmt, ap );
    fputc( '\n', stderr );
    va_end( ap );
}

/* ------------------------------------------------------------------------------------------- configuration */

static int valid_ident( const char *s, size_t max )
{
    size_t i, n = strlen( s );

    if (!n || n > max) return 0;
    for (i = 0; i < n; i++)
    {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
              c == '.' || c == '@'))
            return 0;
    }
    return 1;
}

static int load_config( const char *path )
{
    char line[512];
    FILE *f = fopen( path, "re" );

    strcpy( cfg.admin_group, "sudo" );
    strcpy( cfg.sync_unit, "wex-accounts-sync.service" );
    strcpy( cfg.blank_unit, "wex-accounts-blank.service" );
    if (!f) { logf_( "cannot read %s: %s", path, strerror( errno ) ); return 0; }
    while (fgets( line, sizeof(line), f ))
    {
        char *eq, *nl = strchr( line, '\n' );

        if (nl) *nl = 0;
        if (!line[0] || line[0] == '#') continue;
        if (!(eq = strchr( line, '=' ))) { logf_( "bad line in %s", path ); fclose( f ); return 0; }
        *eq++ = 0;
        if (!strcmp( line, "session0_user" ) && valid_ident( eq, 63 )) strcpy( cfg.s0user, eq );
        else if (!strcmp( line, "session0_unit" ) && valid_ident( eq, 127 )) strcpy( cfg.unit, eq );
        else if (!strcmp( line, "admin_group" ) && valid_ident( eq, 63 )) strcpy( cfg.admin_group, eq );
        else if (!strcmp( line, "builtin_administrator" ) && (!*eq || valid_ident( eq, 63 ))) strcpy( cfg.builtin, eq );
        else if (!strcmp( line, "sync_unit" ) && valid_ident( eq, 127 )) strcpy( cfg.sync_unit, eq );
        else if (!strcmp( line, "blank_unit" ) && valid_ident( eq, 127 )) strcpy( cfg.blank_unit, eq );
        else if (!strcmp( line, "helper_user" ) && valid_ident( eq, 63 )) strcpy( cfg.helper_user, eq );   /* the server reads it too */
        else { logf_( "unknown or bad key %s in %s", line, path ); fclose( f ); return 0; }
    }
    fclose( f );
    if (!cfg.s0user[0] || !cfg.unit[0]) { logf_( "%s needs session0_user and session0_unit", path ); return 0; }
    return 1;
}

static void load_login_defs( void )
{
    char line[256];
    FILE *f = fopen( test_login_defs ? test_login_defs : "/etc/login.defs", "re" );

    if (!f) return;
    while (fgets( line, sizeof(line), f ))
    {
        unsigned int v;
        if (sscanf( line, "UID_MIN %u", &v ) == 1) uid_min = v;
        else if (sscanf( line, "UID_MAX %u", &v ) == 1) uid_max = v;
    }
    fclose( f );
    if (uid_min < 1000 || uid_max < uid_min || uid_max >= 65534) { uid_min = 1000; uid_max = 60000; }
}

/* ------------------------------------------------------------------------------------------------ peer check */

static unsigned long long proc_start( pid_t pid )
{
    char path[64], buf[4096], *p;
    unsigned long long start = 0;
    ssize_t n;
    int fd, i;

    snprintf( path, sizeof(path), "/proc/%d/stat", (int)pid );
    if ((fd = open( path, O_RDONLY | O_CLOEXEC )) == -1) return 0;
    n = read( fd, buf, sizeof(buf) - 1 );
    close( fd );
    if (n <= 0) return 0;
    buf[n] = 0;
    if (!(p = strrchr( buf, ')' ))) return 0;   /* the name may hold spaces and parentheses: after the last one */
    p += 2;
    for (i = 3; i < 22 && p; i++) p = strchr( p, ' ' ) ? strchr( p, ' ' ) + 1 : NULL;
    if (!p) return 0;
    start = strtoull( p, NULL, 10 );
    return start;
}

static int unit_main_pid( pid_t *pid )
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    const char *path = NULL;
    uint32_t main_pid = 0;
    int r;

#ifdef WEX_ACCOUNTSD_LAB_TEST
    if (test_mainpid_file)
    {
        FILE *f = fopen( test_mainpid_file, "re" );
        int v = 0;

        if (f && fscanf( f, "%d", &v ) == 1 && v > 0) test_mainpid = v;
        else test_mainpid = -1;
        if (f) fclose( f );
        if (test_mainpid == -1) return 0;
    }
    if (test_mainpid != -1) { *pid = test_mainpid; return 1; }
#endif
    if (!bus) return 0;
    r = sd_bus_call_method( timed_bus(), SD_DEST, "/org/freedesktop/systemd1", "org.freedesktop.systemd1.Manager", "GetUnit", &err,
                            &reply, "s", cfg.unit );
    if (r < 0) { sd_bus_error_free( &err ); return 0; }
    r = sd_bus_message_read( reply, "o", &path );
    if (r >= 0 && path)
    {
        char path_copy[256];
        snprintf( path_copy, sizeof(path_copy), "%s", path );
        sd_bus_message_unref( reply );
        r = sd_bus_get_property_trivial( timed_bus(), SD_DEST, path_copy, "org.freedesktop.systemd1.Service", "MainPID", &err, 'u',
                                         &main_pid );
        sd_bus_error_free( &err );
        if (r < 0 || !main_pid) return 0;
        *pid = (pid_t)main_pid;
        return 1;
    }
    sd_bus_message_unref( reply );
    return 0;
}

/* Is the peer of the connected socket the main process of session 0's server unit? */
static int peer_ok( int fd )
{
    struct ucred cred;
    socklen_t len = sizeof(cred);
    struct passwd *pw;
    struct pollfd pfd;
    struct stat st;
    char path[64];
    unsigned long long before, after;
    pid_t main_pid;
    int pin = -1, ok = 0;

    if (getsockopt( fd, SOL_SOCKET, SO_PEERCRED, &cred, &len ) || cred.pid <= 0) return 0;
    if (!(pw = getpwnam( cfg.s0user )) || pw->pw_uid != cred.uid) return 0;
    len = sizeof(pin);
    if (getsockopt( fd, SOL_SOCKET, SO_PEERPIDFD, &pin, &len )) pin = -1;
    before = proc_start( cred.pid );
    if (!before) goto done;
    if (!unit_main_pid( &main_pid ) || main_pid != cred.pid) goto done;
    /* the files of a non-dumpable process in /proc belong to root (the directory itself does not: the kernel gives that one
     * to the process's user whatever it is); those of a dumpable one (a program the server runs) belong to its user */
    snprintf( path, sizeof(path), "/proc/%d/stat", (int)cred.pid );
    if (stat( path, &st ) || (!any_dumpable && st.st_uid != 0)) goto done;
    after = proc_start( cred.pid );
    if (after != before) goto done;
    if (pin != -1)
    {
        pfd.fd = pin;
        pfd.events = POLLIN;   /* a pidfd is readable once its process has exited */
        pfd.revents = 0;
        if (poll( &pfd, 1, 0 ) != 0) goto done;
    }
    ok = 1;
done:
    if (pin != -1) close( pin );
    return ok;
}

/* ------------------------------------------------------------------------------------------------ the bus */

static int open_bus( void )
{
    int r;

    if (bus) return 1;
    if (test_bus)
    {
        if (sd_bus_new( &bus ) < 0) return 0;
        sd_bus_set_address( bus, test_bus );
        sd_bus_set_bus_client( bus, 1 );
        if ((r = sd_bus_start( bus )) < 0) { sd_bus_unref( bus ); bus = NULL; return 0; }
    }
    else if ((r = sd_bus_open_system( &bus )) < 0) { bus = NULL; return 0; }
    /* F6: every call has the same bounded wait */
    sd_bus_set_method_call_timeout( bus, BUS_TIMEOUT_USEC );
    return 1;
}

static void free_pending_delete( struct pending_delete *pd )
{
    if (!pd) return;
    if (pd->slot) sd_bus_slot_unref( pd->slot );
    free( pd->snap );
    free( pd );
}

static void abort_pending_delete( const char *why )
{
    struct pending_delete *pd = pending_delete;

    if (!pd) return;
    pending_delete = NULL;
    logf_( "deferred delete of user '%s' (uid %u) no longer tracked: %s", pd->logname, pd->uid, why );
    free_pending_delete( pd );
}

static void drop_bus( void )
{
    abort_pending_delete( "bus closed" );
    if (bus) sd_bus_flush_close_unref( bus );
    bus = NULL;
}

/* did a call end without an answer? Then the other side may still do what it was asked for */
static int unanswered( int r, const sd_bus_error *err )
{
    if (err && err->name) return strstr( err->name, "NoReply" ) || strstr( err->name, "Timeout" ) || strstr( err->name, "Disconnected" );
    return r == -ETIMEDOUT || r == -ENOTCONN || r == -ECONNRESET || r == -EPIPE;
}

/* an sd-bus failure as a status of the link */
static int map_error( int r, const sd_bus_error *err )
{
    if (err && err->name)
    {
        if (strstr( err->name, "PermissionDenied" ) || strstr( err->name, "PolicyKit" ) || strstr( err->name, "AccessDenied" ))
            return WEXA_DENIED;
        if (strstr( err->name, "UserExists" )) return WEXA_EXISTS;
        if (strstr( err->name, "UserDoesntExist" ) || strstr( err->name, "NoSuchUser" )) return WEXA_NOT_FOUND;
        if (strstr( err->name, "Disconnected" ) || strstr( err->name, "NoReply" ) || strstr( err->name, "ServiceUnknown" ))
            return WEXA_UNAVAILABLE;
        return WEXA_BUSY;
    }
    return (r == -ENOENT || r == -ECONNREFUSED || r == -ENOTCONN || r == -EPIPE || r == -ECONNRESET) ? WEXA_UNAVAILABLE : WEXA_BUSY;
}

/* ------------------------------------------------------------------------------- the pieces of the policy */

static const char *reserved_names[] = { "root", "sudo", "wexsys", "wexaccounts", "daemon", "bin", "sys", "nobody", "admin", NULL };

static int valid_user_name( const char *name )
{
    size_t i, n = strlen( name );
    unsigned int k;

    if (!n || n > 32) return 0;
    if (!((name[0] >= 'a' && name[0] <= 'z') || name[0] == '_')) return 0;
    for (i = 0; i < n; i++)
    {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
    }
    for (k = 0; reserved_names[k]; k++) if (!strcmp( name, reserved_names[k] )) return 0;
    if (!strcmp( name, cfg.admin_group ) || !strcmp( name, cfg.s0user )) return 0;
    return 1;
}

/* a name for a user that nothing else uses: no user and no group has it */
static int name_is_free( const char *name )
{
    return !getpwnam( name ) && !getgrnam( name );
}

static int valid_full_name( const char *s )
{
    const unsigned char *p;

    for (p = (const unsigned char *)s; *p; p++)
        if (*p < 0x20 || *p == 0x7f || *p == ':' || *p == ',') return 0;
    return 1;
}

static int is_hash_char( int c )
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '/';
}

/* "$6$" ["rounds=N$"] salt "$" 86 characters of the crypt alphabet, nothing else */
static int valid_hash( const char *h )
{
    size_t i, n = strlen( h );
    const char *p = h + 3;
    size_t salt;

    if (n < 20 || n > 200 || strncmp( h, "$6$", 3 )) return 0;
    if (!strncmp( p, "rounds=", 7 ))
    {
        char *end;
        unsigned long rounds;

        p += 7;
        if (*p < '0' || *p > '9') return 0;
        rounds = strtoul( p, &end, 10 );
        if (*end != '$' || rounds < 1000 || rounds > 999999999 || end - p > 9) return 0;
        p = end + 1;
    }
    for (salt = 0; p[salt] && p[salt] != '$'; salt++) if (!is_hash_char( (unsigned char)p[salt] )) return 0;
    if (!salt || salt > 16 || p[salt] != '$') return 0;
    p += salt + 1;
    if (strlen( p ) != 86) return 0;
    for (i = 0; i < 86; i++) if (!is_hash_char( (unsigned char)p[i] )) return 0;
    return 1;
}

/* What a password field of a request may be: a crypt(3) hash of the form above, or the empty string, which is a blank
 * password (docs/BLANK_PASSWORDS.md). The empty string is never crypt("") (a real password that every stack would take):
 * it means an empty shadow field, which only the greeter lets in. 0 refuses, 1 a hash, 2 blank. */
static int password_form( const char *h )
{
    if (!h[0]) return 2;
    return valid_hash( h ) ? 1 : 0;
}

static int uid_in_range( uid_t uid )
{
    return uid != 0 && uid != 65534 && uid >= uid_min && uid <= uid_max;
}

static int prop_string( const char *path, const char *name, char *out, size_t size )
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    char *value = NULL;
    int r = sd_bus_get_property_string( timed_bus(), ACC_DEST, path, ACC_USER, name, &err, &value );

    sd_bus_error_free( &err );
    if (r < 0) return r;
    snprintf( out, size, "%s", value ? value : "" );
    free( value );
    return 0;
}

/* the properties of the user object at u->path (and u->name), into u; the status when they cannot be had */
static int load_props( struct user_info *u )
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    int32_t type = 0;
    int locked = 0, system = 0, r;
    uint64_t uid = 0;

    if (prop_string( u->path, "RealName", u->full, sizeof(u->full) ) < 0) return WEXA_BUSY;
    if (sd_bus_get_property_trivial( timed_bus(), ACC_DEST, u->path, ACC_USER, "Uid", &err, 't', &uid ) < 0 ||
        sd_bus_get_property_trivial( timed_bus(), ACC_DEST, u->path, ACC_USER, "AccountType", &err, 'i', &type ) < 0 ||
        sd_bus_get_property_trivial( timed_bus(), ACC_DEST, u->path, ACC_USER, "Locked", &err, 'b', &locked ) < 0 ||
        sd_bus_get_property_trivial( timed_bus(), ACC_DEST, u->path, ACC_USER, "SystemAccount", &err, 'b', &system ) < 0)
    {
        r = map_error( -EIO, &err );
        sd_bus_error_free( &err );
        return r;
    }
    sd_bus_error_free( &err );
    u->uid = (uint32_t)uid;
    u->type = type == 1 ? 1 : 0;
    u->locked = locked ? 1 : 0;
    u->system_account = system;
    return WEXA_OK;
}

/* the user of a name from AccountsService; the status when it cannot be had */
static int find_user( const char *name, struct user_info *u )
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    const char *path = NULL;
    int r;

    memset( u, 0, sizeof(*u) );
    r = sd_bus_call_method( timed_bus(), ACC_DEST, ACC_PATH, ACC_IFACE, "FindUserByName", &err, &reply, "s", name );
    if (r < 0)
    {
        int is_timeout = (r == -ETIMEDOUT) ||
                         (err.name && (strstr( err.name, "Timeout" ) || strstr( err.name, "NoReply" )));
        int status = map_error( r, &err );
        sd_bus_error_free( &err );
        if (is_timeout)
            return status == WEXA_UNAVAILABLE ? WEXA_UNAVAILABLE : WEXA_BUSY;
        return status == WEXA_BUSY ? WEXA_NOT_FOUND : status;
    }
    sd_bus_error_free( &err );
    if (sd_bus_message_read( reply, "o", &path ) < 0 || !path) { sd_bus_message_unref( reply ); return WEXA_BUSY; }
    snprintf( u->path, sizeof(u->path), "%s", path );
    sd_bus_message_unref( reply );
    snprintf( u->name, sizeof(u->name), "%s", name );
    return load_props( u );
}

#define MAX_ADMINS 1024

static int add_member( char names[][64], unsigned int *n, unsigned int max, const char *name )
{
    unsigned int i;

    if (!name[0] || strlen( name ) > 63) return 1;
    for (i = 0; i < *n; i++) if (!strcmp( names[i], name )) return 1;
    if (*n >= max) return 0;
    snprintf( names[(*n)++], 64, "%s", name );
    return 1;
}

/* The members of the administrator group: those the group file lists and the users whose primary group it is, read from
 * /etc/group and /etc/passwd themselves (not through getgrnam: nscd or sssd may answer from a cache that has not yet
 * seen a change that AccountsService just made, which the last-administrator rule must not trust). The admin group is a
 * local one. The lab's list stands in for both. */
static unsigned int admin_members( char names[][64], unsigned int max )
{
    unsigned int n = 0;
    char *line = NULL, *save;
    size_t cap = 0;
    long gid = -1;
    FILE *f;

#ifdef WEX_ACCOUNTSD_LAB_TEST
    if (test_admin_members)
    {
        char *copy = strdup( test_admin_members ), *tok;
        for (tok = strtok_r( copy, ",", &save ); tok; tok = strtok_r( NULL, ",", &save )) add_member( names, &n, max, tok );
        free( copy );
        return n;
    }
#endif
    if ((f = fopen( group_path, "re" )))
    {
        while (getline( &line, &cap, f ) > 0)
        {
            char *name, *pw, *gids, *members, *m;

            line[strcspn( line, "\n" )] = 0;
            name = strtok_r( line, ":", &save );
            if (!name || strcmp( name, cfg.admin_group )) continue;
            pw = strtok_r( NULL, ":", &save );
            gids = strtok_r( NULL, ":", &save );
            members = strtok_r( NULL, ":", &save );
            (void)pw;
            if (gids) gid = strtol( gids, NULL, 10 );
            if (members)
                for (m = strtok_r( members, ",", &save ); m; m = strtok_r( NULL, ",", &save )) add_member( names, &n, max, m );
            break;
        }
        fclose( f );
    }
    if (gid >= 0 && (f = fopen( passwd_path, "re" )))
    {
        while (getline( &line, &cap, f ) > 0)
        {
            char *name, *pw, *uid, *pgid;

            line[strcspn( line, "\n" )] = 0;
            name = strtok_r( line, ":", &save );
            pw = strtok_r( NULL, ":", &save );
            uid = strtok_r( NULL, ":", &save );
            pgid = strtok_r( NULL, ":", &save );
            (void)pw; (void)uid;
            if (name && pgid && strtol( pgid, NULL, 10 ) == gid) add_member( names, &n, max, name );
        }
        fclose( f );
    }
    free( line );
    return n;
}

static int is_admin_name( const char *name )
{
    static char names[MAX_ADMINS][64];
    unsigned int i, n = admin_members( names, MAX_ADMINS );

    for (i = 0; i < n; i++) if (!strcmp( names[i], name )) return 1;
    return 0;
}

/* how many administrators other than this account can still be used: members that exist and are not locked */
static unsigned int other_active_admins( const char *name )
{
    static char names[MAX_ADMINS][64];
    unsigned int i, n = admin_members( names, MAX_ADMINS ), count = 0;

    for (i = 0; i < n; i++)
    {
        struct user_info u;

        if (!strcmp( names[i], name )) continue;
        if (find_user( names[i], &u ) == WEXA_OK && !u.locked) count++;
    }
    return count;
}

static int is_logged_in( uid_t uid )
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    int r = sd_bus_call_method( timed_bus(), LOGIN_DEST, "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "GetUser", &err,
                                &reply, "u", (uint32_t)uid );

    if (r >= 0) { sd_bus_message_unref( reply ); return 1; }
    r = err.name && (strstr( err.name, "NoSuchUser" ) != NULL) ? 0 : 1;   /* an answer we cannot read: assume yes */
    sd_bus_error_free( &err );
    return r;
}

/* the checks that every change of an existing account shares */
static int check_target( const struct user_info *u, uint32_t caller_uid )
{
    if (!uid_in_range( u->uid ) || u->system_account) return WEXA_DENIED;
    if (cfg.builtin[0] && !strcmp( u->name, cfg.builtin )) return WEXA_DENIED;
    (void)caller_uid;
    return WEXA_OK;
}

/* ------------------------------------------------------------------------------------- the message bodies */

struct reader { const uint8_t *p, *end; int bad; };

static uint32_t rd_u32( struct reader *r )
{
    uint32_t v;

    if (r->end - r->p < 4) { r->bad = 1; return 0; }
    memcpy( &v, r->p, 4 );
    r->p += 4;
    return v;
}

static const char *rd_str( struct reader *r, char *out, size_t size )
{
    uint16_t len;
    size_t i;

    if (r->end - r->p < 2) { r->bad = 1; return ""; }
    memcpy( &len, r->p, 2 );
    r->p += 2;
    if (len > WEXA_MAX_STR || len >= size || r->end - r->p < len) { r->bad = 1; return ""; }
    for (i = 0; i < len; i++) if (!r->p[i]) { r->bad = 1; return ""; }
    memcpy( out, r->p, len );
    out[len] = 0;
    r->p += len;
    return out;
}

struct writer { uint8_t *p; size_t used, size; int bad; };

static void wr_u32( struct writer *w, uint32_t v )
{
    if (w->size - w->used < 4) { w->bad = 1; return; }
    memcpy( w->p + w->used, &v, 4 );
    w->used += 4;
}

static void wr_str( struct writer *w, const char *s )
{
    size_t len = strlen( s );
    uint16_t l16 = (uint16_t)(len > WEXA_MAX_STR ? WEXA_MAX_STR : len);

    if (w->size - w->used < 2u + l16) { w->bad = 1; return; }
    memcpy( w->p + w->used, &l16, 2 );
    memcpy( w->p + w->used + 2, s, l16 );
    w->used += 2u + l16;
}

static void wr_record( struct writer *w, const struct user_info *u )
{
    wr_str( w, u->name );
    wr_str( w, u->full );
    wr_u32( w, u->uid );
    wr_u32( w, u->type );
    wr_u32( w, u->locked );
}

/* ------------------------------------------------------------------------------------------ the operations */

static int call_user_method( const struct user_info *u, const char *method, const char *sig, ... )
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message *m = NULL;
    va_list ap;
    int r;

    op_unanswered = 0;
    if (!begin_change()) return WEXA_BUSY;
    r = sd_bus_message_new_method_call( bus, &m, ACC_DEST, u->path, ACC_USER, method );
    if (r < 0) return WEXA_BUSY;
    va_start( ap, sig );
    r = sd_bus_message_appendv( m, sig, ap );
    va_end( ap );
    if (r >= 0) r = sd_bus_call( timed_bus(), m, 0, &err, NULL );
    sd_bus_message_unref( m );
    if (r < 0)
    {
        op_unanswered = unanswered( r, &err );
        r = map_error( r, &err );
        sd_bus_error_free( &err );
        return r;
    }
    return WEXA_OK;
}

#define MAX_LIST 4096   /* users the list can hold (a page is what fits in one frame; the rest comes by start index) */

static size_t record_size( const struct user_info *u )
{
    size_t n = strlen( u->name ), f = strlen( u->full );
    return 2 + (n > WEXA_MAX_STR ? WEXA_MAX_STR : n) + 2 + (f > WEXA_MAX_STR ? WEXA_MAX_STR : f) + 12;
}

/* Collect regular non-system users from AccountsService; optionally exclude one uid (for the delete snapshot). */
static int collect_users( struct user_info **out, uint32_t *total_out, int has_exclude, uint32_t exclude_uid, int strict )
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    const char *path;
    struct user_info *all = malloc( MAX_LIST * sizeof(*all) );
    uint32_t total = 0;
    int r;

    *out = NULL;
    *total_out = 0;
    if (!all) return WEXA_BUSY;
    r = sd_bus_call_method( timed_bus(), ACC_DEST, ACC_PATH, ACC_IFACE, "ListCachedUsers", &err, &reply, "" );
    if (r < 0) { r = map_error( r, &err ); sd_bus_error_free( &err ); free( all ); return r; }
    if (sd_bus_message_enter_container( reply, 'a', "o" ) < 0) { sd_bus_message_unref( reply ); free( all ); return WEXA_BUSY; }
    while (total < MAX_LIST && sd_bus_message_read( reply, "o", &path ) > 0)
    {
        struct user_info u;
        char name[64], pathcopy[256];
        int pr, fr;

        snprintf( pathcopy, sizeof(pathcopy), "%s", path );
        /* the name is a property of the user object */
        if ((pr = prop_string( pathcopy, "UserName", name, sizeof(name) )) < 0)
        {
            if (strict) { sd_bus_message_unref( reply ); free( all ); return map_error( pr, NULL ); }
            continue;
        }
        if ((fr = find_user( name, &u )) != WEXA_OK)
        {
            if (strict && fr != WEXA_NOT_FOUND) { sd_bus_message_unref( reply ); free( all ); return fr; }
            continue;
        }
        if (!uid_in_range( u.uid ) || u.system_account) continue;
        if (has_exclude && u.uid == exclude_uid) continue;
        all[total++] = u;
    }
    sd_bus_message_unref( reply );
    /* an account that did not answer in time was left out: that is no list */
    if (op_deadline && monotonic_usec() >= op_deadline) { free( all ); return WEXA_BUSY; }
    *out = all;
    *total_out = total;
    return WEXA_OK;
}

static int write_user_page( struct writer *w, uint32_t start, const struct user_info *all, uint32_t total )
{
    uint32_t count = 0, i;
    size_t count_at;

    wr_u32( w, total );
    wr_u32( w, start );
    count_at = w->used;
    wr_u32( w, 0 );
    for (i = start; i < total; i++)
    {
        if (w->size - w->used < record_size( &all[i] )) break;
        wr_record( w, &all[i] );
        count++;
    }
    memcpy( w->p + count_at, &count, 4 );
    return w->bad ? WEXA_BAD_ARGUMENT : WEXA_OK;
}

/* F1: a page of the users. The reply is u32 total, u32 first (the start asked for), u32 count in this page, then the
 * records; the page stops before a record that does not fit, and the client asks again from first + count. */
static int op_list( struct writer *w, uint32_t start )
{
    struct user_info *all = NULL;
    uint32_t total = 0;
    int r;

    if (pending_delete) return write_user_page( w, start, pending_delete->snap, pending_delete->snap_count );
    if ((r = collect_users( &all, &total, 0, 0, 0 )) != WEXA_OK) return r;
    r = write_user_page( w, start, all, total );
    free( all );
    return r;
}

/* the same paging for the members of the administrator group: u32 total, u32 first, u32 count, the names */
static int op_admin_members( struct writer *w, uint32_t start )
{
    static char names[MAX_ADMINS][64];
    unsigned int i, n = admin_members( names, MAX_ADMINS ), count = 0;
    size_t count_at;

    wr_u32( w, n );
    wr_u32( w, start );
    count_at = w->used;
    wr_u32( w, 0 );
    for (i = start; i < n; i++)
    {
        if (w->size - w->used < 2u + strlen( names[i] )) break;
        wr_str( w, names[i] );
        count++;
    }
    memcpy( w->p + count_at, &count, 4 );
    return w->bad ? WEXA_BAD_ARGUMENT : WEXA_OK;
}

static int op_start_sync( void )
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    int r = sd_bus_call_method( timed_bus(), SD_DEST, "/org/freedesktop/systemd1", "org.freedesktop.systemd1.Manager", "StartUnit", &err,
                                NULL, "ss", cfg.sync_unit, "replace" );

    if (r < 0) { r = map_error( r, &err ); sd_bus_error_free( &err ); return r; }
    return WEXA_OK;
}

/* A created, deleted or renamed user reaches the account map when the sync unit has run: the helper asks for it itself (the server
 * forwards one client message once, so the Windows-side service has no request of its own to send), and the service watches the map's
 * generation. A refusal of the unit is only logged: the change was made, and the timer syncs anyway. */
static void sync_after_change( void )
{
    int r = op_start_sync();

    if (r != WEXA_OK) logf_( "the sync unit could not be started (status %d)", r );
}

/* F5: only a name that cannot carry a control character or a newline goes into the journal; anything else is "<invalid>" */
static void set_logname( char *out, const char *name )
{
    size_t i, n = strlen( name );

    if (!n || n > 63) { strcpy( out, "<invalid>" ); return; }
    for (i = 0; i < n; i++)
    {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' ||
              c == '@'))
        {
            strcpy( out, "<invalid>" );
            return;
        }
    }
    memcpy( out, name, n + 1 );
}

static int delete_user_cb( sd_bus_message *m, void *userdata, sd_bus_error *ret_error )
{
    struct pending_delete *pd = userdata;
    const sd_bus_error *err = sd_bus_message_get_error( m );

    (void)ret_error;
    if (err)
    {
        pd->status = map_error( 0, err );
        sanitize_err_name( pd->err_name, sizeof(pd->err_name), err->name );
    }
    else
    {
        pd->status = WEXA_OK;
        pd->err_name[0] = 0;
    }
    pd->done = 1;
    return 0;
}

/* Reap the deferred DeleteUser call once its reply has arrived; sync_after_change runs outside sd_bus_process
 * and only after pending_delete is cleared so nothing touches AccountsService while it is blocked. */
static void reap_pending_delete( void )
{
    struct pending_delete *pd = pending_delete;

    if (!pd || !pd->done || pd->waiting) return;
    pending_delete = NULL;
    if (pd->status != WEXA_OK)
        logf_( "deferred delete of user '%s' (uid %u) failed: status %d (%s)",
               pd->logname, pd->uid, pd->status, pd->err_name );
    else
        logf_( "deferred delete of user '%s' (uid %u) completed", pd->logname, pd->uid );
    free_pending_delete( pd );
    if (bus) sync_after_change();
}

static void drain_bus( void )
{
    int r;

    if (!bus) return;
    while ((r = sd_bus_process( bus, NULL )) > 0) {}
    if (r < 0)
    {
        logf_( "bus processing failed (%d)", r );
        drop_bus();
        return;
    }
    reap_pending_delete();
}

/* DeleteUser with remove_files=1 blocks AccountsService's main thread (g_spawn_sync on userdel).
 * Take a snapshot (without the account being deleted) first; if that fails, do not start the deletion.
 * Send DeleteUser asynchronously with an explicit 30-minute timeout, wait up to DELETE_WAIT_USEC (~8 s),
 * and if it has not answered yet return WEXA_DELETE_PENDING while serving reads from the snapshot and
 * returning WEXA_BUSY for all changes. */
static int op_delete_user_files( const struct user_info *u, const char *logname )
{
    struct pending_delete *pd;
    sd_bus_message *m = NULL;
    uint64_t deadline, bus_to;
    int r = 0, status;

    if (!(pd = calloc( 1, sizeof(*pd) ))) return WEXA_BUSY;
    pd->uid = u->uid;
    pd->waiting = 1;
    set_logname( pd->logname, logname );

    if ((r = collect_users( &pd->snap, &pd->snap_count, 1, u->uid, 1 )) != WEXA_OK)
    {
        free_pending_delete( pd );
        return r == WEXA_UNAVAILABLE ? WEXA_UNAVAILABLE : WEXA_BUSY;
    }
    if (!begin_change()) { free_pending_delete( pd ); return WEXA_BUSY; }

    r = sd_bus_message_new_method_call( bus, &m, ACC_DEST, ACC_PATH, ACC_IFACE, "DeleteUser" );
    if (r >= 0) r = sd_bus_message_append( m, "xb", (int64_t)u->uid, 1 );
    if (r < 0) { if (m) sd_bus_message_unref( m ); free_pending_delete( pd ); return WEXA_BUSY; }

    r = sd_bus_call_async( bus, &pd->slot, m, delete_user_cb, pd, DELETE_FILES_TIMEOUT_USEC );
    sd_bus_message_unref( m );
    if (r < 0) { free_pending_delete( pd ); return map_error( r, NULL ); }

    pending_delete = pd;

    deadline = monotonic_usec() + DELETE_WAIT_USEC;
    if (op_deadline && op_deadline < deadline) deadline = op_deadline;
    while (!pd->done)
    {
        struct pollfd pfd;
        int fd, events, pr;

        while ((r = sd_bus_process( bus, NULL )) > 0)
            if (pd->done) break;
        if (r < 0 || pd->done) break;
        if (monotonic_usec() >= deadline) break;
        fd = sd_bus_get_fd( bus );
        events = sd_bus_get_events( bus );
        if (fd < 0 || events < 0) { r = -EIO; break; }
        bus_to = UINT64_MAX;
        if (sd_bus_get_timeout( bus, &bus_to ) < 0) bus_to = UINT64_MAX;
        pfd.fd = fd;
        pfd.events = (short)events;
        pfd.revents = 0;
        pr = poll( &pfd, 1, bus_poll_timeout_ms( bus_to, bus_to != UINT64_MAX, deadline, 1 ) );
        if (pr < 0 && errno != EINTR) { r = -errno; break; }
    }

    pd->waiting = 0;
    if (pd->done)
    {
        status = pd->status;
        pending_delete = NULL;
        free_pending_delete( pd );
        if (status == WEXA_OK && bus) sync_after_change();
        return status;
    }
    if (r < 0)
    {
        pending_delete = NULL;
        free_pending_delete( pd );
        drop_bus();
        return map_error( r, NULL );
    }
    logf_( "deferred delete of user '%s' (uid %u) still running after %llu s",
           pd->logname, pd->uid, (unsigned long long)(DELETE_WAIT_USEC / 1000000ULL) );
    return WEXA_DELETE_PENDING;
}

/* F2: a user that was made and then could not be finished is deleted again (files are never removed) */
static void rollback_create( uint32_t uid )
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    uint64_t end = monotonic_usec() + ROLLBACK_USEC;
    int r;

    if (op_deadline && op_deadline < end) op_deadline = end;
    r = sd_bus_call_method( timed_bus(), ACC_DEST, ACC_PATH, ACC_IFACE, "DeleteUser", &err, NULL, "xb", (int64_t)uid, 0 );
    if (r < 0) logf_( "rollback of a created user (uid %u) failed: %s", uid, err.name ? err.name : "error" );
    sd_bus_error_free( &err );
}

/* the uid in the path of a user object, the only thing that is known of an account which was made and does not answer; 0 for none */
static uint32_t uid_of_path( const char *path )
{
    unsigned int uid;
    char again[256];

    if (sscanf( path, ACC_PATH "/User%10u", &uid ) != 1) return 0;
    snprintf( again, sizeof(again), ACC_PATH "/User%u", uid );
    return strcmp( path, again ) ? 0 : uid;
}

/* -------------------------------------------------------------------------------------- the note of a rename */

/* the account that has this uid in the passwd file now; empty for none. 0 when the file cannot be read */
static int name_of_uid( uint32_t uid, char name[64] )
{
    char *line = NULL, *save, *n, *p;
    size_t cap = 0;
    FILE *f = fopen( passwd_path, "re" );

    name[0] = 0;
    if (!f) return 0;
    while (!name[0] && getline( &line, &cap, f ) > 0)
    {
        if (!(n = strtok_r( line, ":", &save )) || !strtok_r( NULL, ":", &save ) || !(p = strtok_r( NULL, ":", &save ))) continue;
        if (strtoul( p, NULL, 10 ) == uid && strlen( n ) < 64) strcpy( name, n );
    }
    free( line );
    if (!name[0] && ferror( f )) uid = 0;
    fclose( f );
    return uid != 0;
}

static void drop_rename_note( void )
{
    uid_t owner;
    int dir = rename_note_open( state_folder, &owner );

    if (dir == -1) return;
    unlinkat( dir, RENAME_NOTE, 0 );
    close( dir );
}

/* Before an account is made, deleted or renamed: what a rename before it has left. A note whose account still has the old name is of a rename that got no answer: it
 * may still come (then nothing else is begun), or it never will, and then the note must not wait for the next account with this uid. */
static int settle_rename_note( void )
{
    struct rename_note before;
    char now[64];
    uid_t owner;
    int dir = rename_note_open( state_folder, &owner ), got, status = WEXA_OK;

    if (dir == -1) return WEXA_OK;
    if ((got = rename_note_read( dir, owner, &before )) == 1)
    {
        if (!name_of_uid( before.uid, now )) status = WEXA_BUSY;
        else if (!strcmp( now, before.old_name ) && time( NULL ) - before.written >= 0 && time( NULL ) - before.written < 30) status = WEXA_BUSY;
        else if (strcmp( now, before.new_name )) rename_note_drop( dir, before.file );
    }
    else if (got == -2) status = WEXA_BUSY;   /* it is there, and what it says is not known now */
    else if (got) unlinkat( dir, RENAME_NOTE, 0 );
    close( dir );
    return status;
}

/* Before SetUserName: what wex-accounts has to know so that the account keeps its SID (tools/wex-accounts/rename_note.h). There is one note at a time. Without it
 * nothing is renamed: a sync would take the account for another one */
static int write_rename_note( const char *old_name, const char *new_name, uint32_t uid )
{
    struct rename_note note, before;
    char text[256], now[64];
    int dir, fd, len, got, i, ok = 0;
    uid_t owner;

    memset( &note, 0, sizeof(note) );
    if (strlen( old_name ) >= sizeof(note.old_name) || strlen( new_name ) >= sizeof(note.new_name)) return WEXA_BAD_ARGUMENT;
    strcpy( note.old_name, old_name );
    strcpy( note.new_name, new_name );
    note.uid = uid;
    rename_note_boot( note.boot );
    if ((len = rename_note_format( &note, text, sizeof(text) )) < 0) return WEXA_BAD_ARGUMENT;
    if ((dir = rename_note_open( state_folder, &owner )) == -1)
    {
        logf_( "nothing is renamed: %s cannot be used (%s)", state_folder, strerror( errno ) );
        return WEXA_BUSY;
    }
    /* the one before was made and is not in the map yet: its sync first (settle_rename_note has dealt with any other) */
    for (i = 0; (got = rename_note_read( dir, owner, &before )) == 1; i++)
    {
        name_of_uid( before.uid, now );
        if (strcmp( now, before.new_name )) break;
        if (i == 30)
        {
            logf_( "nothing is renamed: the rename before this one is not in the account map yet" );
            close( dir );
            return WEXA_BUSY;
        }
        if (i % 10 == 0) op_start_sync();
        usleep( 100000 );
    }
    if ((fd = openat( dir, ".rename.new", O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600 )) != -1)
    {
        ok = write( fd, text, len ) == len && !fsync( fd );
        close( fd );
        ok = ok && !renameat( dir, ".rename.new", dir, RENAME_NOTE ) && !fsync( dir );
    }
    if (!ok) logf_( "nothing is renamed: the note for the account map cannot be written (%s)", strerror( errno ) );
    close( dir );
    return ok ? WEXA_OK : WEXA_BUSY;
}

/* ------------------------------------------------------------------------------------- blank passwords */

/* Is this name a member of the greeter's passwordless group? Read from the group file itself, as admin_members does. */
static int in_blank_group( const char *name )
{
    char *line = NULL, *save;
    size_t cap = 0;
    int found = 0;
    FILE *f = fopen( group_path, "re" );

    if (!f) return 0;
    while (!found && getline( &line, &cap, f ) > 0)
    {
        char *g, *members, *m;

        line[strcspn( line, "\n" )] = 0;
        g = strtok_r( line, ":", &save );
        if (!g || strcmp( g, BLANK_GROUP )) continue;
        strtok_r( NULL, ":", &save );
        strtok_r( NULL, ":", &save );
        members = strtok_r( NULL, ":", &save );
        if (members)
            for (m = strtok_r( members, ",", &save ); m; m = strtok_r( NULL, ",", &save )) if (!strcmp( m, name )) found = 1;
        break;
    }
    free( line );
    fclose( f );
    return found;
}

/* Fail closed: a blank password is made only while the common PAM stack refuses an empty password, that is, while no pam_unix
 * line of /etc/pam.d/common-auth has nullok. A failed `wex-blank-pam.sh apply`, a later pam-auth-update or a libpam-runtime
 * change can bring nullok back, and then an empty field would be taken by su and sudo. A stack that cannot be read counts as
 * accepting. */
static int pam_refuses_empty( void )
{
    char *line = NULL;
    size_t cap = 0;
    int ok = 1;
    FILE *f = fopen( common_auth_path, "re" );

    if (!f) return 0;
    while (getline( &line, &cap, f ) > 0)
    {
        const char *p = line + strspn( line, " \t" );

        if (*p == '#') continue;
        if (strstr( p, "pam_unix" ) && strstr( p, "nullok" )) ok = 0;
    }
    free( line );
    fclose( f );
    return ok;
}

/* AccountsService on Debian does not keep nopasswdlogin (it runs passwd -d and nothing else), so a root-run unit does: it
 * makes the group's members exactly the accounts whose shadow field is empty (installer/blank/wex-accounts-blank-reconcile).
 * The helper only asks for it, through the one polkit grant, and checks the result in the group file. */
static int start_blank_reconcile( void )
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    int r = sd_bus_call_method( timed_bus(), SD_DEST, "/org/freedesktop/systemd1", "org.freedesktop.systemd1.Manager", "StartUnit", &err,
                                NULL, "ss", cfg.blank_unit, "replace" );

    if (r < 0) { r = map_error( r, &err ); sd_bus_error_free( &err ); return r; }
    return WEXA_OK;
}

/* the reconcile has run when the group file says so: wait (at most 8 s) until the user is, or is not, a member */
static int wait_membership( const char *name, int want )
{
    int i;

    for (i = 0; i < 80; i++)
    {
        if (in_blank_group( name ) == want) return 1;
        if (op_deadline && op_deadline < monotonic_usec()) return 0;
        /* a start that comes while the unit is running is merged into that run, which may have read the shadow file before our
         * change: ask again every two seconds (the reconcile also re-reads until nothing changes) */
        if (i && i % 20 == 0) start_blank_reconcile();
        usleep( 100000 );
    }
    return 0;
}

/* The password of a user, in either form (password_form): a hash is SetPassword; a blank is SetPasswordMode(NONE), which
 * empties the shadow field. Invariant: a user is in nopasswdlogin if and only if the shadow field is empty. A blank is
 * finished when the reconcile has put the user in the group (until then the greeter refuses it: fail safe); a hash is
 * finished when the reconcile has taken the user out (the account is passwordless at the greeter until then, as it was).
 * An account that is locked has "!" in the field, so it is not blank and not a member. SetPassword writes the whole field, so it also enables an account or, with
 * WILL_BE_LOCKED and that "!" in front of the hash, disables it, in the one write (measured on Debian 13).
 * Once AccountsService has changed the password, every failure is BUSY: a DENIED, which systemd or polkit may give for the
 * reconcile, means to the caller that nothing was touched (User Accounts takes its preparation back then, docs/DPAPI_SECRETS.md 4.8.5). */
static int apply_password( const struct user_info *u, const char *hash, int will_be_locked )
{
    char locked_hash[WEXA_MAX_STR + 2];
    int status;

    if (!hash[0])
    {
        if (!pam_refuses_empty()) return WEXA_BLANK_REFUSED;
        if ((status = call_user_method( u, "SetPasswordMode", "i", 2 )) != WEXA_OK) return status;
        if (will_be_locked) return WEXA_OK;
        /* from here the account is blank whatever the status says: the old password is gone (a BUSY below means the greeter
         * does not take it yet, not that nothing changed) */
        if ((status = start_blank_reconcile()) != WEXA_OK)
        {
            logf_( "user '%s' is blank, but the reconcile could not be started (%d)", u->name, status );
            return WEXA_BUSY;
        }
        if (wait_membership( u->name, 1 )) return WEXA_OK;
        logf_( "user '%s' is blank (the old password is gone), but is not in %s yet", u->name, BLANK_GROUP );
        return WEXA_BUSY;
    }
    snprintf( locked_hash, sizeof(locked_hash), "!%s", hash );
    status = call_user_method( u, "SetPassword", "ss", will_be_locked ? locked_hash : hash, "" );
    explicit_bzero( locked_hash, sizeof(locked_hash) );
    if (status != WEXA_OK) return status;
    if (!in_blank_group( u->name )) return WEXA_OK;
    if ((status = start_blank_reconcile()) != WEXA_OK)
    {
        logf_( "user '%s' has a password, but the reconcile could not be started (%d)", u->name, status );
        return WEXA_BUSY;
    }
    if (wait_membership( u->name, 0 )) return WEXA_OK;
    logf_( "user '%s' has a password but is still in %s", u->name, BLANK_GROUP );
    return WEXA_BUSY;
}

/* Disable or enable an account, and make sure that an enabled one is.
 * An account whose field is only "!" (a blank account that was disabled: usermod -L turned the empty field into "!", or an account that never had a password) is
 * not enabled by this: shadow's usermod -U refuses to leave a passwordless account and AccountsService still answers success (the lab run of 2026-11-25). The
 * account stays locked; it is not made blank again here (a "!" made by useradd for an ssh-key-only account would get a passwordless console logon): the caller is
 * told to set a password first (a blank one included). */
static int apply_locked( const struct user_info *u, int locked )
{
    struct user_info now;
    int status;

    if ((status = call_user_method( u, "SetLocked", "b", locked )) != WEXA_OK || locked) return status;
    sleep( 1 );   /* AccountsService may report Locked=false for a moment before its file monitor reloads the account */
    if ((status = find_user( u->name, &now )) != WEXA_OK)
    {
        logf_( "user '%s' was unlocked, but whether it is cannot be asked (status %d)", u->name, status );
        return WEXA_BUSY;
    }
    if (!now.locked) return WEXA_OK;
    logf_( "user '%s' is still locked after an unlock: it has no password; set a password first", u->name );
    return WEXA_BAD_ARGUMENT;
}

/* A new password together with the account's state, for a caller that sets both at once: everything that can be refused has been before this, and the password
 * and the state are one write. AccountsService itself says "enabled" of a disabled account until it has read the file again, up to two seconds later; asked to
 * disable it once more it says so at once. That changes nothing on the disk, and neither does its failure. */
static int apply_password_and_state( const struct user_info *u, const char *hash, int locked )
{
    int status = apply_password( u, hash, locked );

    if (locked && status == WEXA_OK) call_user_method( u, "SetLocked", "b", 1 );
    return status;
}

static int handle_op( const struct wexa_request *req, const uint8_t *body, struct writer *w, char *logname, char *hash )
{
    struct reader r = { body, body + req->body_len, 0 };
    char name[WEXA_MAX_STR + 1], other[WEXA_MAX_STR + 1], full[WEXA_MAX_STR + 1];
    struct user_info u;
    int status;
    uint32_t value, locked;
    int change;

    if (req->op < WEXA_LIST_USERS || req->op >= WEXA_OP_LAST || req->flags) return WEXA_BAD_REQUEST;
    change = req->op >= WEXA_CREATE_USER;
    if (req->verdict == WEXA_VERDICT_NONE || req->verdict > WEXA_VERDICT_ELEVATED) return WEXA_DENIED;
    if (change && req->verdict != WEXA_VERDICT_ELEVATED) return WEXA_DENIED;
    if (change && pending_delete) return WEXA_BUSY;
    if (!pending_delete && !open_bus()) return WEXA_UNAVAILABLE;

    switch (req->op)
    {
    case WEXA_LIST_USERS:
    case WEXA_ADMIN_MEMBERS:
        /* an optional start index: the page asked for (F1) */
        value = 0;
        if (req->body_len) { value = rd_u32( &r ); if (r.bad || r.p != r.end) return WEXA_BAD_REQUEST; }
        return req->op == WEXA_LIST_USERS ? op_list( w, value ) : op_admin_members( w, value );

    case WEXA_START_SYNC:
        if (req->body_len) return WEXA_BAD_REQUEST;
        return op_start_sync();

    case WEXA_GET_USER:
        rd_str( &r, name, sizeof(name) );
        if (r.bad || r.p != r.end) return WEXA_BAD_REQUEST;
        set_logname( logname, name );
        if (pending_delete)
        {
            uint32_t i;
            for (i = 0; i < pending_delete->snap_count; i++)
                if (!strcmp( pending_delete->snap[i].name, name ))
                {
                    wr_record( w, &pending_delete->snap[i] );
                    return WEXA_OK;
                }
            return WEXA_NOT_FOUND;
        }
        if (!valid_user_name( name ) && !getpwnam( name )) return WEXA_NOT_FOUND;
        if ((status = find_user( name, &u )) != WEXA_OK) return status;
        if (!uid_in_range( u.uid ) || u.system_account) return WEXA_NOT_FOUND;
        wr_record( w, &u );
        return WEXA_OK;

    case WEXA_CREATE_USER:
        rd_str( &r, name, sizeof(name) );
        rd_str( &r, full, sizeof(full) );
        value = rd_u32( &r );
        rd_str( &r, hash, WEXA_MAX_STR + 1 );
        /* an optional trailing u32: create the account disabled, in the one operation (so that it is never enabled, even
         * briefly); the older form without it creates an enabled one */
        locked = 0;
        if (!r.bad && r.p != r.end) locked = rd_u32( &r );
        if (r.bad || r.p != r.end || locked > 1) return WEXA_BAD_REQUEST;
        set_logname( logname, name );
        if (!valid_user_name( name ) || !valid_full_name( full ) || value > 1 || !password_form( hash )) return WEXA_BAD_ARGUMENT;
        if (!name_is_free( name )) return WEXA_EXISTS;
        if ((status = settle_rename_note()) != WEXA_OK) return status;
        if (!hash[0] && !pam_refuses_empty()) { logf_( "a blank password is refused: PAM accepts empty passwords (nullok)" ); return WEXA_BLANK_REFUSED; }
        {
            sd_bus_error err = SD_BUS_ERROR_NULL;
            sd_bus_message *reply = NULL;
            const char *path = NULL;
            int rr;

            if (!begin_change()) return WEXA_BUSY;
            rr = sd_bus_call_method( timed_bus(), ACC_DEST, ACC_PATH, ACC_IFACE, "CreateUser", &err, &reply, "ssi", name, full, 0 );
            if (rr < 0)
            {
                /* (one that is made later all the same has no password, so nobody can use it) */
                if (unanswered( rr, &err )) logf_( "whether user '%s' was made is not known: AccountsService did not answer in time", logname );
                rr = map_error( rr, &err );
                sd_bus_error_free( &err );
                return rr;
            }
            memset( &u, 0, sizeof(u) );
            if (sd_bus_message_read( reply, "o", &path ) >= 0 && path) snprintf( u.path, sizeof(u.path), "%s", path );
            sd_bus_message_unref( reply );
            snprintf( u.name, sizeof(u.name), "%.63s", name );
        }
        /* from here on the user exists: any failure takes it away again and reports the original status (F2) */
        if (!u.path[0] || (status = load_props( &u )) != WEXA_OK)
        {
            uint32_t uid = uid_of_path( u.path );   /* (find_user clears it) */

            if (find_user( name, &u ) != WEXA_OK)
            {
                /* it exists, and nothing can be said or done about it but this */
                if (uid_in_range( uid )) rollback_create( uid );
                else logf_( "user '%s' was made and could not be finished: delete it", logname );
                return WEXA_BUSY;
            }
        }
        if (!uid_in_range( u.uid ) || u.system_account) { rollback_create( u.uid ); return WEXA_DENIED; }
        if ((status = apply_password( &u, hash, locked )) != WEXA_OK) { rollback_create( u.uid ); return status; }
        if (value == 1 && (status = call_user_method( &u, "SetAccountType", "i", 1 )) != WEXA_OK)
        {
            rollback_create( u.uid );
            return status;
        }
        if (locked && (status = call_user_method( &u, "SetLocked", "b", 1 )) != WEXA_OK)
        {
            rollback_create( u.uid );
            return status;
        }
        if (find_user( name, &u ) == WEXA_OK) wr_record( w, &u );
        sync_after_change();
        return WEXA_OK;

    case WEXA_DELETE_USER:
        rd_str( &r, name, sizeof(name) );
        /* an optional trailing u32: 1 deletes the home folder too; absent keeps the files */
        value = 0;
        if (!r.bad && r.p != r.end) value = rd_u32( &r );
        if (r.bad || r.p != r.end || value > 1) return WEXA_BAD_REQUEST;
        set_logname( logname, name );
        if ((status = find_user( name, &u )) != WEXA_OK) return status;
        if ((status = check_target( &u, req->caller_uid )) != WEXA_OK) return status;
        if (u.uid == req->caller_uid) return WEXA_DENIED;
        if (is_admin_name( name ) && !other_active_admins( name )) return WEXA_LAST_ADMIN;
        if (is_logged_in( u.uid )) return WEXA_LOGGED_IN;
        if ((status = settle_rename_note()) != WEXA_OK) return status;
        if (value) return op_delete_user_files( &u, logname );
        {
            sd_bus_error err = SD_BUS_ERROR_NULL;
            int rr;

            if (!begin_change()) return WEXA_BUSY;
            rr = sd_bus_call_method( timed_bus(), ACC_DEST, ACC_PATH, ACC_IFACE, "DeleteUser", &err, NULL, "xb", (int64_t)u.uid, 0 );
            if (rr < 0) { rr = map_error( rr, &err ); sd_bus_error_free( &err ); return rr; }
        }
        sync_after_change();
        return WEXA_OK;

    case WEXA_RENAME_USER:
        rd_str( &r, name, sizeof(name) );
        rd_str( &r, other, sizeof(other) );
        if (r.bad || r.p != r.end) return WEXA_BAD_REQUEST;
        set_logname( logname, name );
        if (!valid_user_name( other )) return WEXA_BAD_ARGUMENT;
        if ((status = find_user( name, &u )) != WEXA_OK) return status;
        if ((status = check_target( &u, req->caller_uid )) != WEXA_OK) return status;
        if (!name_is_free( other )) return WEXA_EXISTS;
        if (is_logged_in( u.uid )) return WEXA_LOGGED_IN;
        if ((status = settle_rename_note()) != WEXA_OK || (status = write_rename_note( name, other, u.uid )) != WEXA_OK) return status;
        status = call_user_method( &u, "SetUserName", "s", other );
        if (status == WEXA_OK) sync_after_change();
        else if (!op_unanswered) drop_rename_note();   /* (else it may still happen, and the sync that sees it needs the note) */
        return status;

    case WEXA_SET_FULLNAME:
        rd_str( &r, name, sizeof(name) );
        rd_str( &r, full, sizeof(full) );
        if (r.bad || r.p != r.end) return WEXA_BAD_REQUEST;
        set_logname( logname, name );
        if (!valid_full_name( full )) return WEXA_BAD_ARGUMENT;
        if ((status = find_user( name, &u )) != WEXA_OK) return status;
        if ((status = check_target( &u, req->caller_uid )) != WEXA_OK) return status;
        return call_user_method( &u, "SetRealName", "s", full );

    case WEXA_SET_LOCKED:
        rd_str( &r, name, sizeof(name) );
        value = rd_u32( &r );
        if (r.bad || r.p != r.end || value > 1) return WEXA_BAD_REQUEST;
        set_logname( logname, name );
        if ((status = find_user( name, &u )) != WEXA_OK) return status;
        if ((status = check_target( &u, req->caller_uid )) != WEXA_OK) return status;
        if (value && u.uid == req->caller_uid) return WEXA_DENIED;
        if (value && is_admin_name( name ) && !other_active_admins( name )) return WEXA_LAST_ADMIN;
        return apply_locked( &u, (int)value );

    case WEXA_SET_TYPE:
        rd_str( &r, name, sizeof(name) );
        value = rd_u32( &r );
        if (r.bad || r.p != r.end || value > 1) return WEXA_BAD_REQUEST;
        set_logname( logname, name );
        if ((status = find_user( name, &u )) != WEXA_OK) return status;
        if ((status = check_target( &u, req->caller_uid )) != WEXA_OK) return status;
        if (!value && is_admin_name( name ) && !other_active_admins( name )) return WEXA_LAST_ADMIN;
        return call_user_method( &u, "SetAccountType", "i", (int)value );

    case WEXA_SET_PASSWORD:
        rd_str( &r, name, sizeof(name) );
        rd_str( &r, hash, WEXA_MAX_STR + 1 );
        /* an optional trailing u32: the account is disabled or enabled with it, in the one operation */
        value = locked = 0;
        if (!r.bad && r.p != r.end) { locked = rd_u32( &r ); value = 1; }
        if (r.bad || r.p != r.end || locked > 1) return WEXA_BAD_REQUEST;
        set_logname( logname, name );
        if (!password_form( hash )) return WEXA_BAD_ARGUMENT;
        if ((status = find_user( name, &u )) != WEXA_OK) return status;
        if ((status = check_target( &u, req->caller_uid )) != WEXA_OK) return status;
        if (locked && u.uid == req->caller_uid) return WEXA_DENIED;
        if (locked && !u.locked && is_admin_name( name ) && !other_active_admins( name )) return WEXA_LAST_ADMIN;
        /* a blank password for a disabled account would leave it neither blank nor disabled in a way that can be undone
         * (the lock puts "!" in the field): the account is enabled first, or given a password */
        if (!hash[0] && (u.locked || locked)) return WEXA_BAD_ARGUMENT;
        /* without the flag the state stays as it is: SetPassword would enable a disabled account */
        if (!value) locked = u.locked;
        if (!hash[0] && !pam_refuses_empty()) { logf_( "a blank password is refused: PAM accepts empty passwords (nullok)" ); return WEXA_BLANK_REFUSED; }
        return apply_password_and_state( &u, hash, (int)locked );
    }
    return WEXA_BAD_REQUEST;
}

/* F4: the hash lives in a buffer of this function and is wiped on every way out */
static int handle( const struct wexa_request *req, const uint8_t *body, struct writer *w, char *logname, int client )
{
    char hash[WEXA_MAX_STR + 1];
    int status;

    hash[0] = 0;
    /* (the first request of a connection has the time from its accept, with the peer check in it) */
    if (!op_deadline) op_deadline = monotonic_usec() + OP_TIME_USEC;
    if (req->op < WEXA_CREATE_USER) op_deadline -= OP_TIME_USEC - READ_TIME_USEC;
    op_client = client;
    op_changed = 0;
    status = handle_op( req, body, w, logname, hash );
    op_deadline = 0;
    op_client = -1;
    explicit_bzero( hash, sizeof(hash) );
    return status;
}

/* one datagram from the server: the request, the check of its frame, the reply */
static int serve_datagram( int fd, uint8_t *buf )
{
    static uint8_t out[WEXA_MAX_FRAME];
    struct wexa_request req;
    struct wexa_reply rep = { WEXA_MAGIC, WEXA_VERSION, 0, 0, 0 };
    struct writer w = { out + sizeof(rep), 0, sizeof(out) - sizeof(rep), 0 };
    char logname[64] = "";
    ssize_t n = recv( fd, buf, WEXA_MAX_FRAME + 1, MSG_TRUNC );

    if (n <= 0) return 0;
    if ((size_t)n < sizeof(req) || n > WEXA_MAX_FRAME) { logf_( "bad frame size %zd: connection closed", n ); return 0; }
    memcpy( &req, buf, sizeof(req) );
    if (req.magic != WEXA_MAGIC || req.version != WEXA_VERSION || (size_t)n != sizeof(req) + req.body_len)
    {
        logf_( "bad frame header: connection closed" );
        return 0;
    }
    rep.request_id = req.request_id;
    rep.status = (uint16_t)handle( &req, buf + sizeof(req), &w, logname, fd );
    explicit_bzero( buf, (size_t)n );   /* the request may hold a hash: it does not stay in the receive buffer (F4) */
    if (rep.status != WEXA_OK) w.used = 0;
    if (rep.status == WEXA_UNAVAILABLE && (!pending_delete || !bus || sd_bus_is_open( bus ) <= 0)) drop_bus();
    rep.body_len = (uint32_t)w.used;
    memcpy( out, &rep, sizeof(rep) );
    /* a line per request: the operation, the kind of verdict, the account named and the result; never the hash */
    logf_( "op %u verdict %u caller %u user '%s': status %u", req.op, req.verdict, req.caller_uid, logname, rep.status );
    n = send( fd, out, sizeof(rep) + w.used, MSG_NOSIGNAL );
    explicit_bzero( out, sizeof(rep) + w.used );
    return n >= 0;
}

static int blank_checked;

static void serve_connection( int fd )
{
    static uint8_t buf[WEXA_MAX_FRAME + 1];
    struct timeval tv = { 5, 0 };
    uint64_t idle_deadline;

    /* the peer check first, before anything is read (it asks systemd over the bus: no answer, no accept) */
    op_deadline = monotonic_usec() + OP_TIME_USEC;
    open_bus();
    if (!peer_ok( fd )) { op_deadline = 0; logf_( "peer refused" ); return; }
    setsockopt( fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv) );
    /* once per start of the helper: the root-run reconcile repairs the passwordless group (a member whose field is not
     * empty is removed, an empty field's account is added), so that a change made outside of us never stands.
     * Postponed while a deferred DeleteUser runs so no bus call races it. */
    if (!blank_checked && bus && !pending_delete)
    {
        blank_checked = 1;
        if (start_blank_reconcile() != WEXA_OK) logf_( "the blank-password reconcile could not be started" );
    }
    idle_deadline = monotonic_usec() + CONN_IDLE_USEC;

    for (;;)
    {
        struct pollfd pfds[2];
        nfds_t nfds = 1;
        uint64_t bus_to = UINT64_MAX;
        int bus_idx = -1, r;

        drain_bus();
        if (!blank_checked && bus && !pending_delete)
        {
            blank_checked = 1;
            if (start_blank_reconcile() != WEXA_OK) logf_( "the blank-password reconcile could not be started" );
        }
        pfds[0].fd = fd;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        if (bus && pending_delete)
        {
            int bfd = sd_bus_get_fd( bus ), bev = sd_bus_get_events( bus );
            if (bfd >= 0 && bev >= 0)
            {
                bus_idx = (int)nfds;
                pfds[nfds].fd = bfd;
                pfds[nfds].events = (short)bev;
                pfds[nfds].revents = 0;
                nfds++;
                if (sd_bus_get_timeout( bus, &bus_to ) < 0) bus_to = UINT64_MAX;
            }
        }
        r = poll( pfds, nfds, bus_poll_timeout_ms( idle_deadline, 1, bus_to, bus_to != UINT64_MAX ) );
        if (r < 0)
        {
            if (errno == EINTR) continue;
            break;
        }
        if (bus_idx >= 0 && pfds[bus_idx].revents)
            drain_bus();
        else if (r == 0 && bus_idx >= 0 && bus_to != UINT64_MAX && monotonic_usec() >= bus_to)
            drain_bus();
        if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR))
        {
            if (!serve_datagram( fd, buf )) break;
            idle_deadline = monotonic_usec() + CONN_IDLE_USEC;
        }
        else if (monotonic_usec() >= idle_deadline)
            break;
    }
    op_deadline = 0;
}

#ifdef WEX_ACCOUNTSD_LAB_TEST
static int make_listener( const char *path )
{
    struct sockaddr_un sa;
    int fd = socket( AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0 );

    if (fd < 0) return -1;
    memset( &sa, 0, sizeof(sa) );
    sa.sun_family = AF_UNIX;
    snprintf( sa.sun_path, sizeof(sa.sun_path), "%s", path );
    unlink( path );
    if (bind( fd, (struct sockaddr *)&sa, sizeof(sa) ) || chmod( path, 0600 ) || listen( fd, 4 )) { close( fd ); return -1; }
    return fd;
}
#endif

int main( int argc, char **argv )
{
    const char *config = WEXA_CONFIG;
    struct rlimit nocore = { 0, 0 };
    int i, listener;

#ifdef WEX_ACCOUNTSD_LAB_TEST
    test_mode = getenv( "WEX_ACCOUNTSD_TEST" ) && !strcmp( getenv( "WEX_ACCOUNTSD_TEST" ), "1" );
#endif
    for (i = 1; i < argc; i++)
    {
        if (!strcmp( argv[i], "--config" ) && i + 1 < argc) config = argv[++i];
#ifdef WEX_ACCOUNTSD_LAB_TEST
        else if (test_mode && !strcmp( argv[i], "--bus" ) && i + 1 < argc) test_bus = argv[++i];
        else if (test_mode && !strcmp( argv[i], "--listen" ) && i + 1 < argc) test_listen = argv[++i];
        else if (test_mode && !strcmp( argv[i], "--login-defs" ) && i + 1 < argc) test_login_defs = argv[++i];
        else if (test_mode && !strcmp( argv[i], "--admin-members" ) && i + 1 < argc) test_admin_members = argv[++i];
        else if (test_mode && !strcmp( argv[i], "--mainpid" ) && i + 1 < argc) test_mainpid = (pid_t)atoi( argv[++i] );
        else if (test_mode && !strcmp( argv[i], "--mainpid-file" ) && i + 1 < argc) test_mainpid_file = argv[++i];
        else if (test_mode && !strcmp( argv[i], "--group-file" ) && i + 1 < argc) group_path = argv[++i];
        else if (test_mode && !strcmp( argv[i], "--passwd-file" ) && i + 1 < argc) passwd_path = argv[++i];
        else if (test_mode && !strcmp( argv[i], "--state-dir" ) && i + 1 < argc) state_folder = argv[++i];
        else if (test_mode && !strcmp( argv[i], "--common-auth" ) && i + 1 < argc) common_auth_path = argv[++i];
        else if (test_mode && !strcmp( argv[i], "--any-dumpable" )) any_dumpable = 1;
        else if (test_mode && !strcmp( argv[i], "--no-idle-exit" )) no_idle_exit = 1;
#endif
        else { fprintf( stderr, "usage: wex-accountsd [--config FILE]\n" ); return 2; }
    }
    prctl( PR_SET_DUMPABLE, 0 );
    setrlimit( RLIMIT_CORE, &nocore );
    if (!load_config( config )) return 1;
    load_login_defs();
#ifdef WEX_ACCOUNTSD_LAB_TEST
    if (test_listen) listener = make_listener( test_listen );
    else
#endif
    if (sd_listen_fds( 0 ) == 1) listener = SD_LISTEN_FDS_START;
    else { logf_( "no socket from systemd" ); return 1; }
    if (listener < 0) { logf_( "cannot listen: %s", strerror( errno ) ); return 1; }
    for (;;)
    {
        struct pollfd pfds[2];
        nfds_t nfds = 1;
        uint64_t bus_to = UINT64_MAX, idle_to = UINT64_MAX;
        int has_idle = 0, bus_idx = -1, fd, r;

        drain_bus();
        pfds[0].fd = listener;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        if (bus && pending_delete)
        {
            int bfd = sd_bus_get_fd( bus ), bev = sd_bus_get_events( bus );
            if (bfd >= 0 && bev >= 0)
            {
                bus_idx = (int)nfds;
                pfds[nfds].fd = bfd;
                pfds[nfds].events = (short)bev;
                pfds[nfds].revents = 0;
                nfds++;
                if (sd_bus_get_timeout( bus, &bus_to ) < 0) bus_to = UINT64_MAX;
            }
        }
        else if (!test_mode && !no_idle_exit)
        {
            idle_to = monotonic_usec() + 60000ULL * 1000ULL;
            has_idle = 1;
        }
        r = poll( pfds, nfds, bus_poll_timeout_ms( idle_to, has_idle, bus_to, bus_to != UINT64_MAX ) );
        if (r == 0)
        {
            if (bus_idx >= 0) { drain_bus(); continue; }
            break;   /* idle: socket activation starts us again */
        }
        if (r < 0) { if (errno == EINTR) continue; close( listener ); abort_pending_delete( "poll error" ); drop_bus(); return 1; }
        if (bus_idx >= 0 && pfds[bus_idx].revents) drain_bus();
        if (pfds[0].revents & POLLIN)
        {
            if ((fd = accept4( listener, NULL, NULL, SOCK_CLOEXEC )) < 0) continue;
            serve_connection( fd );
            close( fd );
        }
    }
    close( listener );
    if (bus && pending_delete) drain_bus();
    if (pending_delete) abort_pending_delete( "service stopping; AccountsService continues the deletion" );
    drop_bus();
    return 0;
}
