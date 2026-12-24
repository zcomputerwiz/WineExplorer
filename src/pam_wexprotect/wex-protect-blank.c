/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * wex-protect-blank: a user takes their own password away, and the protected data stays open (docs/DPAPI_SECRETS.md 4.8.5)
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

/* User Accounts has the old password checked and an empty one set by the accounts helper, without PAM's password stack, so pam_wexprotect does not see that change and
 * would take it for an administrator's. This is its part of it, run by the user's own session as the user:
 *
 *   wex-protect-blank SID         before the empty password is set: the data opens without a password too, if the old one opens it
 *   wex-protect-blank --undo SID  it was certainly not set after all: the password again. Never on a guess: when the empty password is there, the next logon
 *                                 would take it for an administrator's change and close the data
 *
 * The old password comes on standard input, one line or up to the end. Exit 0: done; 1: this password does not open the data, nothing was changed; 2: there is
 * nothing protected yet; 3: it did not work, or not everything was tried. No setuid bit: it can only do what the user can. */

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <sodium.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

#include "protect.h"

#define PASSWORD_MAX 1024
#define BUDGET_MS    6000

static void log_msg( void *arg, const char *msg ) { (void)arg; syslog( LOG_INFO, "%s", msg ); }
/* nothing is given out or taken back here: the session goes on with the keys it has */
static int add_key( void *arg, const uint8_t id[WEXPROT_ID_SIZE], const uint8_t secret[WEXPROT_SECRET_SIZE] ) { (void)arg; (void)id; (void)secret; return 0; }
static int remove_keys( void *arg ) { (void)arg; return 0; }

/* the account's own file: S-1-5-21-a-b-c-rid, nothing that is a path */
static int valid_sid( const char *sid )
{
    size_t len = strlen( sid );

    return len < 64 && !strncmp( sid, "S-1-5-21-", 9 ) && strspn( sid + 9, "0123456789-" ) == len - 9;
}

int main( int argc, char **argv )
{
    struct protect ctx = { .add_key = add_key, .remove_keys = remove_keys, .log = log_msg, .budget_ms = BUDGET_MS };
    int undo = argc == 3 && !strcmp( argv[1], "--undo" ), home_fd, dir_fd, ret = -1;
    struct rlimit none = { 0, 0 };
    struct passwd *pw;
    struct wexprot file;
    size_t len = 0;
    char *password;
    ssize_t got;

    /* the password is in this process (S5) */
    if (setrlimit( RLIMIT_CORE, &none ) || prctl( PR_SET_DUMPABLE, 0 ) || sodium_init() < 0) return 3;
    openlog( "wex-protect-blank", 0, LOG_AUTHPRIV );
    if (argc != 2 + undo || !valid_sid( argv[argc - 1] ) || getuid() != geteuid() || getuid() < 1000) return 3;
    if (!(password = sodium_malloc( PASSWORD_MAX + 1 ))) return 3;
    while (len < PASSWORD_MAX && ((got = read( 0, password + len, PASSWORD_MAX - len )) > 0 || (got == -1 && errno == EINTR)))
    {
        if (got > 0) len += got;
        if (len && memchr( password, '\n', len )) break;
    }
    password[len] = 0;
    password[strcspn( password, "\n" )] = 0;

    umask( 077 );
    if (*password && len < PASSWORD_MAX && (pw = getpwuid( getuid() )) && (home_fd = open( pw->pw_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC )) != -1)
    {
        ctx.name = argv[argc - 1];
        if ((dir_fd = protect_open_folder( home_fd, 0 )) == -1) ret = errno == ENOENT ? PROTECT_NONE : -1;
        else if (faccessat( dir_fd, ctx.name, F_OK, AT_SYMLINK_NOFOLLOW )) ret = errno == ENOENT ? PROTECT_NONE : -1;
        else
        {
            /* the SID as the file has it: the encryption is bound to it, so a file of another account does not open */
            if (!protect_read( &ctx, dir_fd, &file ))
            {
                ctx.sid = file.sid;
                ctx.sid_len = file.sid_len;
                ret = undo ? protect_change_undone( &ctx, dir_fd, password ) : protect_change( &ctx, dir_fd, password, "" );
                wexprot_free( &file );
            }
        }
    }
    sodium_free( password );
    return ret == PROTECT_DONE ? 0 : ret == PROTECT_NO ? 1 : ret == PROTECT_NONE ? 2 : 3;
}
