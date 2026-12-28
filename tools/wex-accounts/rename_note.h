/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The note that the accounts helper (tools/wex-accountsd) leaves before it renames an account, for wex-accounts, which keeps the account map.
 *
 * The map tells a renamed account from another account that got a freed uid only when somebody says that it was a rename. Without that a sync ends the old
 * record and makes a new one, with another SID: the user's profile and protected data belong to the old one. The helper knows both names, but only root
 * writes the map, and the sync also runs by itself as soon as /etc/passwd changes. So the note is on the disk before the change, and every sync reads it,
 * after it has read the accounts.
 *
 * The folder is the helper's own (systemd's StateDirectory=, below root's /var/lib). A note says no more than the helper may do anyway: the account of this
 * uid keeps its identity under its new name. wex-accounts removes it when the map has the new name, or when it can no longer be true. A rename that never came
 * leaves a note while the old name is still there: that one counts for a short time only and not after a restart, or it would give the identity to the next
 * account that got the uid and, by chance, the name.
 */
#ifndef WEX_RENAME_NOTE_H
#define WEX_RENAME_NOTE_H

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define RENAME_NOTE_FOLDER "/var/lib/wex-accountsd"
#define RENAME_NOTE        "rename"
#define RENAME_NOTE_AGE    600     /* s; for so long a rename that has not come may still come */

struct rename_note
{
    char         old_name[64], new_name[64], boot[40];
    unsigned int uid;
    time_t       written;   /* the file's time and number (not in its text) */
    ino_t        file;
};

/* the kernel's name of this boot; "-" when it cannot be read */
static inline void rename_note_boot( char boot[40] )
{
    FILE *f = fopen( "/proc/sys/kernel/random/boot_id", "re" );

    if (!f || fscanf( f, "%39[0-9a-f-]", boot ) != 1) strcpy( boot, "-" );
    if (f) fclose( f );
}

/* the old name is still there: may the rename still come? */
static inline int rename_note_fresh( const struct rename_note *note )
{
    time_t age = time( NULL ) - note->written;
    char boot[40];

    rename_note_boot( boot );
    return !strcmp( boot, note->boot ) && age >= -RENAME_NOTE_AGE && age < RENAME_NOTE_AGE;
}

static inline int rename_note_format( const struct rename_note *note, char *text, size_t size )
{
    int len = snprintf( text, size, "WEXRENAME 1\n%s %s %u %s\n", note->old_name, note->new_name, note->uid, note->boot );

    return len > 0 && (size_t)len < size ? len : -1;
}

/* the folder, or -1: nobody but its owner may write to it */
static inline int rename_note_open( const char *folder, uid_t *owner )
{
    int fd = open( folder, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC );
    struct stat st;

    if (fd == -1) return -1;
    if (!fstat( fd, &st ) && !(st.st_mode & (S_IWGRP | S_IWOTH)))
    {
        *owner = st.st_uid;
        return fd;
    }
    close( fd );
    errno = EACCES;
    return -1;
}

/* 1 with the note, 0 when there is none, -1 for one that does not count, -2 when it cannot be read now */
static inline int rename_note_read( int folder, uid_t owner, struct rename_note *note )
{
    char text[256], again[256];
    struct stat st;
    ssize_t len = -1;
    int fd = openat( folder, RENAME_NOTE, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC );

    if (fd == -1) return errno == ENOENT ? 0 : errno == ELOOP || errno == ENXIO ? -1 : -2;
    if (fstat( fd, &st )) len = -2;
    else if (S_ISREG( st.st_mode ) && st.st_nlink == 1 && st.st_uid == owner && !(st.st_mode & (S_IWGRP | S_IWOTH)) &&
             (len = read( fd, text, sizeof(text) - 1 )) == -1) len = -2;
    close( fd );
    if (len <= 0) return len == -2 ? -2 : -1;
    text[len] = 0;
    memset( note, 0, sizeof(*note) );
    note->written = st.st_mtime;
    note->file = st.st_ino;
    if (strlen( text ) != (size_t)len || sscanf( text, "WEXRENAME 1\n%63s %63s %10u %39s", note->old_name, note->new_name, &note->uid, note->boot ) != 4 ||
        rename_note_format( note, again, sizeof(again) ) != len || memcmp( text, again, len )) return -1;
    return 1;
}

/* take away the note that was read, not one that has come since */
static inline void rename_note_drop( int folder, ino_t file )
{
    struct stat st;

    if (!fstatat( folder, RENAME_NOTE, &st, AT_SYMLINK_NOFOLLOW ) && (!file || st.st_ino == file)) unlinkat( folder, RENAME_NOTE, 0 );
}

#endif /* WEX_RENAME_NOTE_H */
