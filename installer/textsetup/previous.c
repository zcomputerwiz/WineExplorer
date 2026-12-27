/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
#include "previous.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define PART "previous-system.part"
#define OWNERS ".previous-owners"      /* lines "UID:GID[,UID:GID...] NAME"; wex-home-handover.py reads and writes it, too */
#define UNFINISHED "etc/wineexplorer/setup/copying"
#define ROOM_MB 8960                   /* what Setup leaves free beside its swap file, too (screen_init) */

void (*previous_system_step)(const char *what);

static void step(const char *what)
{
    if (previous_system_step) previous_system_step(what);
}

/* what a system has at the top of its partition */
static const char *const system_names[] = {
    "etc", "usr", "var", "root", "opt", "boot", "bin", "sbin", "lib", "lib32", "lib64", "libx32",
    "vmlinuz", "vmlinuz.old", "initrd.img", "initrd.img.old",
};
#define SYSTEM_NAMES (sizeof(system_names) / sizeof(system_names[0]))
/* These stay, but not as a link: it can lead into the old system, and the new one's files would go where it leads. */
static const char *const link_names[] = { "home", "srv", "tmp", "mnt", "media", "run", "dev", "proc", "sys" };
#define LINK_NAMES (sizeof(link_names) / sizeof(link_names[0]))

static bool exists_at(int dir, const char *path)
{
    struct stat st;
    return !fstatat(dir, path, &st, AT_SYMLINK_NOFOLLOW);
}

static bool is_link(int dir, const char *path)
{
    struct stat st;
    return !fstatat(dir, path, &st, AT_SYMLINK_NOFOLLOW) && S_ISLNK(st.st_mode);
}

static bool move_system(int root)
{
    char name[64] = "previous-system";
    bool found = exists_at(root, PART), ok = true;
    int part;

    for (size_t i = 0; i < SYSTEM_NAMES; ++i) found = found || exists_at(root, system_names[i]);
    if (!found) return true;

    step(PART);
    if (mkdirat(root, PART, 0700) && errno != EEXIST) return false;
    if ((part = openat(root, PART, O_RDONLY | O_DIRECTORY | O_NOFOLLOW)) < 0) return false;
    if (fchown(part, 0, 0) && geteuid() == 0) ok = false;
    if (fchmod(part, 0700)) ok = false;
    for (size_t i = 0; ok && i < SYSTEM_NAMES; ++i) {
        step(system_names[i]);
        ok = !renameat2(root, system_names[i], part, system_names[i], RENAME_NOREPLACE) || errno == ENOENT;
    }
    for (size_t i = 0; ok && i < LINK_NAMES; ++i)
        if (is_link(root, link_names[i])) ok = !renameat2(root, link_names[i], part, link_names[i], RENAME_NOREPLACE);
    /* all of it is on the disk before the folder has its name */
    if (ok) ok = !syncfs(part);
    close(part);
    step("previous-system");
    for (int n = 2; ok && renameat2(root, PART, root, name, RENAME_NOREPLACE); ++n) {
        if (errno != EEXIST || n > 1000) ok = false;
        else snprintf(name, sizeof(name), "previous-system.%d", n);
    }
    return ok && !syncfs(root);
}

typedef struct {
    char *numbers, *name;
} Owner;

static void free_owners(Owner *owners, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        free(owners[i].numbers);
        free(owners[i].name);
    }
    free(owners);
}

static bool add_owner(Owner **owners, size_t *count, const char *numbers, const char *name)
{
    Owner *more = realloc(*owners, (*count + 1) * sizeof(**owners));

    if (!more) return false;
    *owners = more;
    more[*count].numbers = strdup(numbers);
    more[*count].name = strdup(name);
    return more[(*count)++].name && more[*count - 1].numbers;
}

/* the list of an installation before this one (or of a call that was interrupted); one that is not root's alone counts for nothing */
static bool read_owners(int home, Owner **owners, size_t *count)
{
    int fd = openat(home, OWNERS, O_RDONLY | O_NOFOLLOW);
    char *line = NULL, *space;
    size_t size = 0;
    struct stat st;
    bool ok = true;
    ssize_t len;
    FILE *file;

    if (fd < 0) return errno == ENOENT || errno == ELOOP;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 022) || !(file = fdopen(fd, "r"))) {
        close(fd);
        return true;
    }
    while (ok && (len = getline(&line, &size, file)) > 0) {
        if (line[len - 1] == '\n') line[len - 1] = 0;
        if (!(space = strchr(line, ' ')) || !space[1]) continue;
        *space = 0;
        ok = add_owner(owners, count, line, space + 1);
    }
    free(line);
    fclose(file);
    return ok;
}

static bool write_owners(int home, const Owner *owners, size_t count)
{
    int fd = openat(home, OWNERS ".new", O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    FILE *file = fd < 0 ? NULL : fdopen(fd, "w");
    bool ok;

    if (!file) return false;
    for (size_t i = 0; i < count; ++i)
        if (!strchr(owners[i].name, '\n')) fprintf(file, "%s %s\n", owners[i].numbers, owners[i].name);   /* (no account's name) */
    ok = !fflush(file) && !ferror(file) && !fsync(fd);
    if (fclose(file)) ok = false;
    return ok && !renameat(home, OWNERS ".new", home, OWNERS) && !fsync(home);
}

static bool close_homes(int root)
{
    int home = openat(root, "home", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    Owner *before = NULL, *now = NULL;
    size_t before_count = 0, count = 0, i;
    struct dirent *de;
    struct stat st;
    DIR *dir = NULL;
    bool ok;

    if (home < 0) return errno == ENOENT || errno == ELOOP || errno == ENOTDIR;
    ok = read_owners(home, &before, &before_count) && (dir = fdopendir(dup(home)));
    while (ok && (de = readdir(dir))) {
        char numbers[64];

        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (fstatat(home, de->d_name, &st, AT_SYMLINK_NOFOLLOW)) ok = errno == ENOENT;
        else if (!S_ISDIR(st.st_mode)) continue;
        else if (st.st_uid) {
            snprintf(numbers, sizeof(numbers), "%u:%u", st.st_uid, st.st_gid);
            ok = add_owner(&now, &count, numbers, de->d_name);
        } else {   /* closed already, and nobody has had it since */
            for (i = 0; i < before_count && strcmp(before[i].name, de->d_name); ++i) ;
            if (i < before_count) ok = add_owner(&now, &count, before[i].numbers, de->d_name);
        }
    }
    if (dir) closedir(dir);
    /* the numbers are on the disk before the first folder loses its own */
    step(OWNERS);
    if (ok && (count || before_count)) ok = write_owners(home, now, count);
    for (i = 0; ok && i < count; ++i) {
        int fd;

        step(now[i].name);
        fd = openat(home, now[i].name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        ok = fd >= 0 && !fchown(fd, 0, 0) && !fchmod(fd, 0700);
        if (fd >= 0) close(fd);
    }
    if (ok) ok = !syncfs(home);
    close(home);
    free_owners(before, before_count);
    free_owners(now, count);
    return ok;
}

bool put_previous_system_aside(const char *root)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY);
    bool ok;

    if (fd < 0) return false;
    /* the homes first: without the old system nobody could tell any more whose they were */
    ok = close_homes(fd) && (exists_at(fd, UNFINISHED) || move_system(fd));
    close(fd);
    return ok;
}

bool mark_unfinished_copy(const char *root)
{
    int dir = open(root, O_RDONLY | O_DIRECTORY), next, fd;
    const char *names[] = { "etc", "wineexplorer", "setup" };

    for (size_t i = 0; dir >= 0 && i < sizeof(names) / sizeof(names[0]); ++i) {
        if (mkdirat(dir, names[i], 0755) && errno != EEXIST) {
            close(dir);
            return false;
        }
        next = openat(dir, names[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        close(dir);
        dir = next;
    }
    if (dir < 0) return false;
    fd = openat(dir, "copying", O_WRONLY | O_CREAT | O_NOFOLLOW, 0644);
    if (fd >= 0) {
        syncfs(fd);
        close(fd);
    }
    close(dir);
    return fd >= 0;
}

bool finish_copy(const char *root)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY);
    bool ok = fd >= 0 && !syncfs(fd) && (!unlinkat(fd, UNFINISHED, 0) || errno == ENOENT);

    if (fd >= 0) close(fd);
    return ok;
}

static int open_old_swapfile(int root, struct stat *st)
{
    int fd = openat(root, "swapfile", O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    char magic[10] = "";

    if (fd < 0) return -1;
    if (!fstat(fd, st) && S_ISREG(st->st_mode) && pread(fd, magic, sizeof(magic), sysconf(_SC_PAGESIZE) - 10) == 10 &&
        !memcmp(magic, "SWAPSPACE2", 10)) return fd;
    close(fd);
    return -1;
}

bool remove_old_swapfile(const char *root)
{
    int dir = open(root, O_RDONLY | O_DIRECTORY), fd;
    struct stat st;
    bool ok = true;

    if (dir < 0) return false;
    if ((fd = open_old_swapfile(dir, &st)) >= 0) {
        close(fd);
        ok = !unlinkat(dir, "swapfile", 0);
    }
    close(dir);
    return ok;
}

bool room_beside_previous_system(const char *root, const char *layout_path, uint64_t *free_mb, uint64_t *need_mb)
{
    FILE *layout = layout_path ? fopen(layout_path, "r") : NULL;
    int dir = open(root, O_RDONLY | O_DIRECTORY), fd;
    bool files = false, unfinished, ok;
    uint64_t need = 0, room = 0;
    struct statvfs sv;
    struct stat st;
    char line[1024];

    ok = layout && dir >= 0 && !fstatvfs(dir, &sv);
    if (ok) {
        room = (uint64_t)sv.f_bavail * sv.f_frsize;
        if ((fd = open_old_swapfile(dir, &st)) >= 0) {
            room += (uint64_t)st.st_blocks * 512;
            close(fd);
        }
        unfinished = exists_at(dir, UNFINISHED);
        while (fgets(line, sizeof(line), layout)) {
            char path[512], *p = line;
            unsigned long long size;

            while (isspace((unsigned char)*p)) ++p;
            if (*p == '[') files = !strncasecmp(p, "[SourceDisksFiles]", 18);
            else if (files && sscanf(p, "%511[^=]= %*d,,%llu", path, &size) == 2) {
                size_t len = strlen(path);

                while (len && isspace((unsigned char)path[len - 1])) path[--len] = 0;
                size = (size + 4095) & ~4095ull;
                /* what an interrupted copy has there already needs no new room */
                if (unfinished && !fstatat(dir, path, &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode))
                    size -= size < (uint64_t)st.st_blocks * 512 ? size : (uint64_t)st.st_blocks * 512;
                need += size;
            }
        }
        *free_mb = room >> 20;
        *need_mb = (need >> 20) + ROOM_MB;
    }
    if (layout) fclose(layout);
    if (dir >= 0) close(dir);
    return ok;
}
