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

/* Everything here runs as the account itself (the module's child after it dropped to the uid), and knows nothing of
 * PAM or of the kernel keyring: the caller gives the password, and a function that takes the opened secrets. */

#ifndef PROTECT_H
#define PROTECT_H

#include "wexprot.h"

#define PROTECT_FOLDER       ".local/share/wineexplorer/protect"
#define PROTECT_DIGEST_SIZE  32
#define PROTECT_HISTORY_MAX  4

/* Argon2id: what new protectors get, and the most that is accepted from a file (N3) */
#define PROTECT_OPSLIMIT     3
#define PROTECT_MEMLIMIT     65536     /* KiB */
#define PROTECT_OPSLIMIT_MAX 10
#define PROTECT_MEMLIMIT_MAX 262144

/* is the account logged on automatically (4.11)? Unknown makes and removes no kept protector */
enum protect_automatic { PROTECT_AUTOMATIC_UNKNOWN = 0, PROTECT_AUTOMATIC_NO, PROTECT_AUTOMATIC_YES };

struct protect
{
    const void    *sid;            /* the account's */
    size_t         sid_len;
    const char    *name;           /* the file's: the SID as a string */
    const uint8_t *digest;         /* protect_shadow_digest of the shadow entry, or NULL when it cannot be read */
    enum protect_automatic automatic;  /* for protect_logon */
    unsigned int   opslimit;       /* 0: the defaults above */
    unsigned int   memlimit;
    unsigned int   budget_ms;      /* the time for key derivations; 0: no limit */
    /* takes an opened secret (the user keyring in the module); 0 on success */
    int          (*add_key)( void *arg, const uint8_t id[WEXPROT_ID_SIZE], const uint8_t secret[WEXPROT_SECRET_SIZE] );
    /* takes every secret given out so far, at this logon or another, back out of the keyring; 0 on success */
    int          (*remove_keys)( void *arg );
    void         (*log)( void *arg, const char *msg );  /* never key material */
    void          *arg;
};

/* sodium_init, once per process before anything else; 0 on success */
int protect_init(void);

/* What the root parent hands to the child instead of the shadow entry's password field; 1 when there is one. There is none
 * for an empty field, nor for a locked account ("!" or "*" in front): it would look like a reset one (4.11, 2) */
int protect_shadow_digest( const char *sp_pwdp, uint8_t out[PROTECT_DIGEST_SIZE] );

/* the check value that Wine's server compares too */
void protect_kcv( const uint8_t secret[WEXPROT_SECRET_SIZE], uint8_t kcv[WEXPROT_KCV_SIZE] );

/* The folder below HOME_FD, with the server's rules (wex_secret_open_dir): one component at a time, no link followed,
 * created 0700, owned by this uid and writable by nobody else. The descriptor, or -1. */
int protect_open_folder( int home_fd, int create );

/* A password logon that PAM accepted: opens the secrets, hands them to add_key, and keeps the file up to date */
void protect_logon( const struct protect *ctx, int dir_fd, const char *password );

/* The user's own password change, the old password known. An empty new password gives a "file" protector. */
void protect_change( const struct protect *ctx, int dir_fd, const char *old_password, const char *new_password );

/* An automatic logon: there is no password, and nothing is made or given out. After an administrator's reset the kept
 * protectors go, so that the older secrets are closed (4.11, 6). 1 when the current record cannot be opened without the
 * password, so that the user's programs will find it closed */
int protect_automatic_logon( const struct protect *ctx, int dir_fd );

/* A logon without a password because the account has none: its shadow field is empty (not locked, and not an automatic logon with a
 * password). When the current record does not open without one, or only by a kept protector, somebody took the password away without
 * giving it: that is a reset, and a new record is made that opens without a password */
void protect_blank_logon( const struct protect *ctx, int dir_fd );

#endif /* PROTECT_H */
