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
#define UNFINISHED ".wineexplorer-setup-copying"   /* one file at the top: it is there or not, whenever the power goes */
#define ROOM_MB 8960                   /* what Setup leaves free beside its swap file, too (screen_init) */

void (*previous_system_step)(const char *what);

static void step(const char *what)
{
    if (previous_system_step) previous_system_step(what);
}

typedef struct {
    char **names;
    size_t count;
} Names;

static void free_names(Names *names)
{
    for (size_t i = 0; i < names->count; ++i) free(names->names[i]);
    free(names->names);
}

static bool add_name(Names *names, const char *name)
{
    char **more = realloc(names->names, (names->count + 1) * sizeof(*more));

    if (!more) return false;
    names->names = more;
    return (more[names->count] = strdup(name)) && ++names->count;
}

static bool is_folder(int dir, const char *name)
{
    struct stat st;
    return !fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) && S_ISDIR(st.st_mode);
}

static bool is_link(int dir, const char *name)
{
    struct stat st;
    return !fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) && S_ISLNK(st.st_mode);
}

/* previous-system, previous-system.2, ...: the systems before the old one */
static bool is_previous(const char *name)
{
    if (strncmp(name, "previous-system", 15)) return false;
    name += 15;
    return !*name || (*name == '.' && name[1] && !name[1 + strspn(name + 1, "0123456789")]);
}

/* All that lies in dir and is wanted, first and then used: the folder changes meanwhile. */
static bool list_names(int dir, bool (*wanted)(int dir, const char *name), Names *names)
{
    int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY);
    DIR *listing = fd < 0 ? NULL : fdopendir(fd);
    struct dirent *de;
    bool ok = true;

    if (!listing) {
        if (fd >= 0) close(fd);
        return false;
    }
    errno = 0;
    while (ok && (de = readdir(listing)))
        if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..") && wanted(dir, de->d_name)) ok = add_name(names, de->d_name);
    if (errno) ok = false;
    closedir(listing);
    return ok;
}

/* /home stays, but not as a link: it can lead into the old system, and the new one's files would go where it leads. */
static bool goes(int dir, const char *name)
{
    if (!strcmp(name, PART)) return false;
    return !((!strcmp(name, "home") || !strcmp(name, "lost+found") || is_previous(name)) && is_folder(dir, name));
}

/* root's alone */
static bool close_folder(int dir, const char *name)
{
    int fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    bool ok = fd >= 0 && (!fchown(fd, 0, 0) || geteuid()) && !fchmod(fd, 0700);

    if (fd >= 0) close(fd);
    return ok;
}

static bool move_names(int from, const Names *names, int to)
{
    for (size_t i = 0; i < names->count; ++i) {
        step(names->names[i]);
        if (renameat2(from, names->names[i], to, names->names[i], RENAME_NOREPLACE)) return false;
    }
    return true;
}

static bool move_system(int root)
{
    int home = openat(root, "home", O_RDONLY | O_DIRECTORY | O_NOFOLLOW), part = -1, links_folder = -1;
    Names names = { 0 }, links = { 0 };
    char name[64] = "previous-system";
    bool ok = list_names(root, goes, &names) && (home < 0 || list_names(home, is_link, &links));

    if (ok && (names.count || links.count || is_folder(root, PART))) {
        step(PART);
        ok = (!mkdirat(root, PART, 0700) || errno == EEXIST) && close_folder(root, PART) &&
             (part = openat(root, PART, O_RDONLY | O_DIRECTORY | O_NOFOLLOW)) >= 0;
        if (ok) ok = move_names(root, &names, part);
        /* a link in /home would lead nowhere now, and be in the way of an account of its name */
        if (ok && links.count)
            ok = (!mkdirat(part, "home", 0755) || errno == EEXIST) &&
                 (links_folder = openat(part, "home", O_RDONLY | O_DIRECTORY | O_NOFOLLOW)) >= 0 && move_names(home, &links, links_folder);
        /* all of it is on the disk before the folder has its name */
        if (ok) ok = !syncfs(part);
        step("previous-system");
        for (int n = 2; ok && renameat2(root, PART, root, name, RENAME_NOREPLACE); ++n) {
            if (errno != EEXIST || n > 1000) ok = false;
            else snprintf(name, sizeof(name), "previous-system.%d", n);
        }
        if (ok) ok = !syncfs(root);
    }
    if (links_folder >= 0) close(links_folder);
    if (part >= 0) close(part);
    if (home >= 0) close(home);
    free_names(&names);
    free_names(&links);
    return ok;
}

static bool stays_closed(int dir, const char *name)
{
    return (!strcmp(name, "lost+found") || is_previous(name)) && is_folder(dir, name);
}

/* the folders before this one: whatever the old system did with them, only root enters them */
static bool close_previous(int root)
{
    Names names = { 0 };
    bool ok = list_names(root, stays_closed, &names);

    for (size_t i = 0; ok && i < names.count; ++i) ok = close_folder(root, names.names[i]);
    free_names(&names);
    return ok;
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
    int fd;
    FILE *file;
    bool ok;

    if (!count) return (!unlinkat(home, OWNERS, 0) || errno == ENOENT) && !fsync(home);
    fd = openat(home, OWNERS ".new", O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    file = fd < 0 ? NULL : fdopen(fd, "w");
    if (!file) return false;
    for (size_t i = 0; i < count; ++i)
        if (!strchr(owners[i].name, '\n')) fprintf(file, "%s %s\n", owners[i].numbers, owners[i].name);   /* (no account's name) */
    ok = !fflush(file) && !ferror(file) && !fsync(fd);
    if (fclose(file)) ok = false;
    return ok && !renameat(home, OWNERS ".new", home, OWNERS) && !fsync(home);
}

static bool any_name(int dir, const char *name)
{
    (void)dir; (void)name;
    return true;
}

/* What lies in /home becomes root's: the folders 0700, and files, which belong to nobody's home, 0600. The numbers of the folders'
 * owners are written down. Links are move_system's. */
static bool close_homes(int root)
{
    int home = openat(root, "home", O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    Owner *before = NULL, *now = NULL;
    size_t before_count = 0, count = 0;
    Names names = { 0 };
    struct stat st;
    bool ok;

    if (home < 0) return errno == ENOENT || errno == ELOOP || errno == ENOTDIR;
    /* first of all nobody but root changes anything in here */
    ok = (!fchown(home, 0, 0) || geteuid()) && !fchmod(home, 0755) && read_owners(home, &before, &before_count) &&
         list_names(home, any_name, &names);
    for (size_t i = 0; ok && i < names.count; ++i) {
        const char *name = names.names[i];
        char numbers[64];
        size_t old = 0;

        if (!is_folder(home, name)) continue;
        if (fstatat(home, name, &st, AT_SYMLINK_NOFOLLOW)) ok = false;
        else if (st.st_uid) {
            snprintf(numbers, sizeof(numbers), "%u:%u", st.st_uid, st.st_gid);
            ok = add_owner(&now, &count, numbers, name);
        } else {   /* closed already, and nobody has had it since; or always root's */
            while (old < before_count && strcmp(before[old].name, name)) ++old;
            if (old < before_count) ok = add_owner(&now, &count, before[old].numbers, name);
        }
    }
    /* the numbers are on the disk before the first folder loses its own */
    step(OWNERS);
    if (ok && (count || before_count)) ok = write_owners(home, now, count);
    for (size_t i = 0; ok && i < names.count; ++i) {
        const char *name = names.names[i];

        if (!strcmp(name, OWNERS) || !strcmp(name, OWNERS ".new") || is_link(home, name)) continue;
        step(name);
        if (is_folder(home, name)) ok = close_folder(home, name);
        else ok = !fchownat(home, name, 0, 0, AT_SYMLINK_NOFOLLOW) && !fchmodat(home, name, 0600, 0);
    }
    if (ok) ok = !syncfs(home);
    close(home);
    free_names(&names);
    free_owners(before, before_count);
    free_owners(now, count);
    return ok;
}

static bool copy_is_unfinished(int root)
{
    struct stat st;
    return !fstatat(root, UNFINISHED, &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode);
}

bool put_previous_system_aside(const char *root)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY);
    bool ok;

    if (fd < 0) return false;
    /* The homes first: without the old system nobody could tell any more whose they were. With an unfinished copy all of this is done,
     * and a folder in /home that is not root's is the new system's. */
    ok = copy_is_unfinished(fd) || (close_homes(fd) && close_previous(fd) && move_system(fd));
    close(fd);
    return ok;
}

bool mark_unfinished_copy(const char *root)
{
    int dir = open(root, O_RDONLY | O_DIRECTORY), fd;
    bool ok;

    if (dir < 0) return false;
    fd = openat(dir, UNFINISHED, O_WRONLY | O_CREAT | O_NOFOLLOW, 0600);
    ok = fd >= 0 && !syncfs(fd);
    if (fd >= 0) close(fd);
    close(dir);
    return ok;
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
        unfinished = copy_is_unfinished(dir);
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
