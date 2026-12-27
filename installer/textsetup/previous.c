/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
#include "previous.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

#define PART "previous-system.part"
#define OWNERS ".previous-owners"      /* lines "UID:GID[,UID:GID...] NAME"; wex-home-handover.py reads and writes it, too */
#define NEW NEW_SYSTEM_PART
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

static bool exists_at(int dir, const char *name)
{
    struct stat st;
    return !fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW);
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

static bool any_name(int dir, const char *name)
{
    (void)dir; (void)name;
    return true;
}

/* A folder on the same file system as dir, and no link. A bind mount of the same file system is no such folder either: with st_dev alone
 * it would look like one. */
static int open_inside(int dir, const char *name)
{
    struct open_how how = { .flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC,
                            .resolve = RESOLVE_BENEATH | RESOLVE_NO_XDEV | RESOLVE_NO_SYMLINKS };

    return syscall(SYS_openat2, dir, name, &how, sizeof(how));
}

#define DEEP 64   /* a folder further down is brought up to the top first: each open one takes a descriptor */

static bool remove_names(int dir, int top, int depth, unsigned *deep)
{
    Names names = { 0 };
    bool ok = list_names(dir, any_name, &names);

    for (size_t i = 0; i < names.count; ++i) {
        const char *name = names.names[i];
        char up[32];
        int fd;

        if (!unlinkat(dir, name, 0) || errno == ENOENT) continue;
        if (errno != EISDIR) ok = false;
        else if (depth >= DEEP) {
            do snprintf(up, sizeof(up), "deep-%u", ++*deep);
            while (renameat2(dir, name, top, up, RENAME_NOREPLACE) && errno == EEXIST);
            if (exists_at(dir, name)) ok = false;
        } else if ((fd = open_inside(dir, name)) < 0) ok = false;
        else {
            if (!remove_names(fd, top, depth + 1, deep)) ok = false;
            close(fd);
            if (unlinkat(dir, name, AT_REMOVEDIR)) ok = false;
        }
    }
    free_names(&names);
    return ok;
}

/* the open folder with all that is in it, called name in dir */
static bool remove_open(int fd, int dir, const char *name)
{
    unsigned deep = 0, before;
    bool ok;

    do {
        before = deep;
        ok = remove_names(fd, fd, 0, &deep);
    } while (ok && deep != before);
    return ok && !unlinkat(dir, name, AT_REMOVEDIR);
}

/* name and all that is in it: links are removed and not followed, another file system stays, and then the folder does, too (false) */
static bool remove_tree(int dir, const char *name)
{
    bool ok;
    int fd;

    if (!unlinkat(dir, name, 0) || errno == ENOENT) return true;
    if (errno != EISDIR || (fd = open_inside(dir, name)) < 0) return false;
    ok = remove_open(fd, dir, name);
    close(fd);
    return ok;
}

/* the room that a folder's removal gives back, in bytes; what has another name elsewhere gives none */
static uint64_t tree_size(int dir, const char *name, int depth)
{
    Names names = { 0 };
    uint64_t size = 0;
    struct stat st;
    int fd;

    if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW)) return 0;
    if (S_ISDIR(st.st_mode) || st.st_nlink == 1) size = (uint64_t)st.st_blocks * 512;
    if (!S_ISDIR(st.st_mode) || depth > DEEP || (fd = open_inside(dir, name)) < 0) return size;
    if (list_names(fd, any_name, &names))
        for (size_t i = 0; i < names.count; ++i) size += tree_size(fd, names.names[i], depth + 1);
    free_names(&names);
    close(fd);
    return size;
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

/* the top of the partition is root's: whoever may write there could change what lies there */
static bool own_top(int root)
{
    return (!fchown(root, 0, 0) || geteuid()) && !fchmod(root, 0755);
}

bool put_previous_system_aside(const char *root)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY);
    bool ok;

    if (fd < 0) return false;
    /* the homes first: without the old system nobody could tell any more whose they were */
    ok = own_top(fd) && close_homes(fd) && close_previous(fd) && move_system(fd);
    close(fd);
    return ok;
}

bool remove_new_system_part(const char *root)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY);
    bool ok = fd >= 0 && remove_tree(fd, NEW);

    if (fd >= 0) close(fd);
    return ok;
}

bool start_new_system(const char *root)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY);
    bool ok = fd >= 0 && !mkdirat(fd, NEW, 0700) && close_folder(fd, NEW);

    if (fd >= 0) close(fd);
    return ok;
}

static bool before_home(int dir, const char *name)
{
    (void)dir;
    return strcmp(name, "home") && strcmp(name, "usr") && strcmp(name, "lost+found");
}

bool publish_new_system(const char *root)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY), part = -1, from = -1, to = -1;
    Names names = { 0 }, homes = { 0 };
    bool ok = fd >= 0 && (part = openat(fd, NEW, O_RDONLY | O_DIRECTORY | O_NOFOLLOW)) >= 0 && !syncfs(part) &&
              list_names(part, before_home, &names) && move_names(part, &names, fd);

    /* a home that is there already is an old one: its account gets it (wex-home-handover), and the new one goes with the folder */
    if (ok && is_folder(part, "home")) {
        step("home");
        if (renameat2(part, "home", fd, "home", RENAME_NOREPLACE)) {
            ok = errno == EEXIST && (from = openat(part, "home", O_RDONLY | O_DIRECTORY | O_NOFOLLOW)) >= 0 &&
                 (to = openat(fd, "home", O_RDONLY | O_DIRECTORY | O_NOFOLLOW)) >= 0 && list_names(from, any_name, &homes);
            for (size_t i = 0; ok && i < homes.count; ++i) {
                step(homes.names[i]);
                ok = !renameat2(from, homes.names[i], to, homes.names[i], RENAME_NOREPLACE) || errno == EEXIST;
            }
        }
    }
    /* last: without it nothing of the new system starts */
    if (ok) {
        step("usr");
        ok = !renameat2(part, "usr", fd, "usr", RENAME_NOREPLACE) && own_top(fd) && !syncfs(fd);
    }
    if (from >= 0) close(from);
    if (to >= 0) close(to);
    if (part >= 0) close(part);
    if (ok) {
        step("the rest");
        ok = remove_tree(fd, NEW) && !syncfs(fd);
    }
    if (fd >= 0) close(fd);
    free_names(&names);
    free_names(&homes);
    return ok;
}

bool finish_copy(const char *root)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY);
    bool ok = fd >= 0 && !syncfs(fd);

    if (fd >= 0) close(fd);
    return ok;
}

/* which folder it is: its inode, and when it was made (its other times change with what is done to it) */
static bool identify(int fd, PreviousSystem *system)
{
    struct statx st;

    if (statx(fd, "", AT_EMPTY_PATH, STATX_INO | STATX_BTIME | STATX_MTIME, &st)) return false;
    system->inode = st.stx_ino;
    system->made = st.stx_mask & STATX_BTIME ? st.stx_btime.tv_sec : st.stx_mtime.tv_sec;
    return true;
}

static bool same_folder(const PreviousSystem *a, const PreviousSystem *b)
{
    return !strcmp(a->name, b->name) && a->inode == b->inode && a->made == b->made;
}

size_t list_previous_systems(const char *root, PreviousSystem *systems, size_t known, size_t max)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY), folder;
    PreviousSystem *before = known ? malloc(known * sizeof(*before)) : NULL;
    size_t count = 0;

    if (!before) known = 0;
    else memcpy(before, systems, known * sizeof(*before));
    for (int n = 1; fd >= 0 && n <= 1000 && count < max; ++n) {
        PreviousSystem system = { 0 };
        size_t i = 0;
        bool ok;

        if (n == 1) strcpy(system.name, "previous-system");
        else snprintf(system.name, sizeof(system.name), "previous-system.%d", n);
        if ((folder = open_inside(fd, system.name)) < 0) continue;
        ok = identify(folder, &system);
        close(folder);
        if (!ok) continue;
        while (i < known && !same_folder(&before[i], &system)) ++i;
        if (i < known) system.mb = before[i].mb;
        else {
            step(system.name);
            system.mb = tree_size(fd, system.name, 0) >> 20;
        }
        systems[count++] = system;
    }
    if (fd >= 0) close(fd);
    free(before);
    return count;
}

DeleteResult delete_previous_system(const char *root, const PreviousSystem *system)
{
    int fd = open(root, O_RDONLY | O_DIRECTORY), folder = -1;
    DeleteResult result = DELETE_INCOMPLETE;
    PreviousSystem now = *system;

    if (fd >= 0 && is_previous(system->name)) {
        /* the list is from the time before the journal was read: what is open here is compared, and that is removed */
        if ((folder = open_inside(fd, system->name)) < 0 || !identify(folder, &now) || !same_folder(system, &now)) result = DELETE_OTHER_FOLDER;
        else if (remove_open(folder, fd, system->name)) result = DELETE_DONE;
    }
    if (folder >= 0) close(folder);
    if (fd >= 0) {
        syncfs(fd);
        close(fd);
    }
    return result;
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
    bool files = false, ok;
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
        room += tree_size(dir, NEW, 0);
        while (fgets(line, sizeof(line), layout)) {
            char *p = line;
            unsigned long long size;

            while (isspace((unsigned char)*p)) ++p;
            if (*p == '[') files = !strncasecmp(p, "[SourceDisksFiles]", 18);
            else if (files && sscanf(p, "%*[^=]= %*d,,%llu", &size) == 1) {
                size = (size + 4095) & ~4095ull;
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
