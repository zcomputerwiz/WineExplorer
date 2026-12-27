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

/* A key derived from the password of a logon that opened nothing (domain accounts, 4.9.10): with it a "password" protector can be made later, when
 * the secret is back. It opens nothing by itself */
struct protect_kek
{
    uint32_t opslimit;
    uint32_t memlimit;     /* KiB */
    uint8_t  salt[16];
    uint8_t  key[32];
};

/* what a domain account's recovery service is wanted for */
enum protect_recover { PROTECT_NO_BACKUP = 1,   /* the secret is open, but no controller could give it back yet */
                       PROTECT_CLOSED,          /* the password was changed elsewhere: the secret has to come back */
                       PROTECT_KEPT };          /* the secret is open and the key of this password kept, in case the file does not get its protector now */

struct protect
{
    const void    *sid;            /* the account's */
    size_t         sid_len;
    const char    *name;           /* the file's: the SID as a string */
    const uint8_t *digest;         /* protect_shadow_digest of the shadow entry, or NULL when it cannot be read */
    const uint8_t *digest_now;     /* at a logon whose DIGEST is of the password check: of the entry as it is now; NULL: the same */
    enum protect_automatic automatic;  /* for protect_logon */
    unsigned int   opslimit;       /* 0: the defaults above */
    unsigned int   memlimit;
    unsigned int   budget_ms;      /* the time for key derivations; 0: no limit */
    /* takes an opened secret (the user keyring in the module); 0 on success */
    int          (*add_key)( void *arg, const uint8_t id[WEXPROT_ID_SIZE], const uint8_t secret[WEXPROT_SECRET_SIZE] );
    /* takes every secret given out so far, at this logon or another, back out of the keyring; 0 on success */
    int          (*remove_keys)( void *arg );
    /* The user's own password change does not come past the module (its line is missing in the password stack, 4.9.11), so it looks like a reset. Then a "file"
     * protector stays, or is put back, and a kept one is not given up on that sign: less bound, never lost */
    int            changes_unseen;
    /* only for a domain account (4.9.10). Its password can be changed on another computer, which does not show here: no reset is ever concluded,
     * and the last way in without a password stays until a controller has given the secret back once */
    int            domain;
    /* a secret that an earlier logon has put into the keyring; 0 when it is there */
    int          (*get_key)( void *arg, const uint8_t id[WEXPROT_ID_SIZE], uint8_t secret[WEXPROT_SECRET_SIZE] );
    /* keep this one in place of an earlier one; NULL: none is needed any more */
    void         (*keep_kek)( void *arg, const struct protect_kek *kek );
    void         (*recover)( void *arg, enum protect_recover why );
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

/* The user's own password change, the old password known. An empty new password gives a "file" protector. PROTECT_NO: the old password opens nothing and nothing was
 * changed; PROTECT_NONE: there is no record; -1: the file could not be read or written */
enum protect_result { PROTECT_DONE = 0, PROTECT_NO, PROTECT_NONE };
int protect_change( const struct protect *ctx, int dir_fd, const char *old_password, const char *new_password );

/* The password was to be taken away (protect_change with an empty one), and then it was not: PASSWORD, which has to open the record, is its protector again. The "file"
 * protectors stay as kept ones until the next logon, which knows whether this account is logged on automatically */
int protect_change_undone( const struct protect *ctx, int dir_fd, const char *password );

/* An automatic logon: there is no password, and nothing is made or given out. After an administrator's reset the kept
 * protectors go, so that the older secrets are closed (4.11, 6). 1 when the current record cannot be opened without the
 * password, so that the user's programs will find it closed */
int protect_automatic_logon( const struct protect *ctx, int dir_fd );

/* A logon without a password because the account has none: its shadow field is empty (not locked, and not an automatic logon with a
 * password). When the current record does not open without one, or only by a kept protector, somebody took the password away without
 * giving it: that is a reset, and a new record is made that opens without a password */
void protect_blank_logon( const struct protect *ctx, int dir_fd );

/* ---- for a domain account's recovery service (4.9.10). ID: the record; all return 0 when the file holds the result ---- */

/* The secret of the current record ID is back (or still in the keyring): the kept key becomes its "password" protector. The others stay, pending, until
 * this one has opened at a logon */
int protect_use_kek( const struct protect *ctx, int dir_fd, const uint8_t id[WEXPROT_ID_SIZE],
                     const uint8_t secret[WEXPROT_SECRET_SIZE], const struct protect_kek *kek );

/* The secret of record ID is back: it and what its links open go into the keyring. An older record is linked to the current one, when that one's secret is
 * in the keyring, so that later logons open it without a controller. After protect_use_kek, never before it: a logon with a still newer password
 * would find the secret there and seal it, and the kept key's password would become the active one after it */
int protect_secret_back( const struct protect *ctx, int dir_fd, const uint8_t id[WEXPROT_ID_SIZE], const uint8_t secret[WEXPROT_SECRET_SIZE] );

/* A wrapped copy of the record's secret for the domain's controller (a Client-Side-Wrapped Secret of [MS-BKRP] 2.2.2, not looked into): pending, until
 * the controller has given back what it was made of */
int protect_add_backup( const struct protect *ctx, int dir_fd, const uint8_t id[WEXPROT_ID_SIZE], const void *wrapped, size_t len );

/* the file as it is now, for a look; wexprot_free. A file that is not there has no records */
int protect_read( const struct protect *ctx, int dir_fd, struct wexprot *file );
/* the wrapped copy in a protector: its length, or 0 when it is none of a known form */
size_t protect_backup_data( const struct wexprot_protector *prot, const uint8_t **wrapped );

/* When a proved controller refuses to give a record's secret back: the first time and the latest, in a file of its own beside the other, <SID>.refused. After a day of it a
 * logon makes a new record (4.9.10, C3) */
void protect_note_refusal( const struct protect *ctx, int dir_fd, const uint8_t id[WEXPROT_ID_SIZE], int64_t now );
void protect_forget_refusal( const struct protect *ctx, int dir_fd );

/* The controller gave SECRET back for it: active when that is the record's */
int protect_confirm_backup( const struct protect *ctx, int dir_fd, const uint8_t id[WEXPROT_ID_SIZE], const void *wrapped, size_t len,
                            const uint8_t secret[WEXPROT_SECRET_SIZE] );

#endif /* PROTECT_H */
