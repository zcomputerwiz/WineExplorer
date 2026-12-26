/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* Use raw syscalls for our own bookkeeping, not the interposed functions. */
static int armed(const char *gate)
{
    return !syscall(SYS_faccessat, AT_FDCWD, gate, F_OK);
}

static int fd_path(int fd, char *out)
{
    char name[64];
    long n;

    snprintf(name, sizeof(name), "/proc/self/fd/%d", fd);
    n = syscall(SYS_readlinkat, AT_FDCWD, name, out, PATH_MAX - 1);
    if (n < 0 || n >= PATH_MAX - 1) return 0;
    out[n] = 0;
    return 1;
}

static int underneath(const char *root, const char *path)
{
    size_t n = strlen(root);
    return !strncmp(root, path, n) && (!path[n] || path[n] == '/');
}

static int correct_process(void)
{
    const char *only = getenv("WEX_FREEZE_EXE"), *name;
    char image[PATH_MAX];
    long n;

    if (!only) return 1;
    n = syscall(SYS_readlinkat, AT_FDCWD, "/proc/self/exe", image, sizeof(image) - 1);
    if (n < 0 || (size_t)n >= sizeof(image) - 1) return 0;
    image[n] = 0;
    name = strrchr(image, '/');
    return name && !strcmp(name + 1, only);
}

static int armed_for_path(const char *root, const char *gate, const char *resolved, char *gate_out, size_t gate_sz)
{
    const char *per = getenv("WEX_FREEZE_PER_SUBDIR");
    if (per && per[0] == '1' && resolved)
    {
        size_t n = strlen(root);
        const char *rel = resolved + n;
        if (*rel == '/')
        {
            const char *slash = strchr(rel + 1, '/');
            size_t len = slash ? (size_t)(slash - (rel + 1)) : strlen(rel + 1);
            if (len > 0 && snprintf(gate_out, gate_sz, "%s.%.*s", gate, (int)len, rel + 1) < (int)gate_sz)
                return armed(gate_out);
        }
    }
    if (snprintf(gate_out, gate_sz, "%s", gate) >= (int)gate_sz) return 0;
    return armed(gate_out);
}

static void stall(int fd, const char *path, const char *call)
{
    static _Thread_local int inspecting;
    int saved = errno;
    const char *root = getenv("WEX_FREEZE_PATH"), *gate = getenv("WEX_FREEZE_GATE");
    const char *log = getenv("WEX_FREEZE_LOG");
    char base[PATH_MAX], absolute[PATH_MAX], resolved[PATH_MAX], use_gate[PATH_MAX];
    char *parent;
    int len, match = 0;

    if (inspecting || !root || root[0] != '/' || !root[1] ||
        root[strlen(root) - 1] == '/' || !gate || !correct_process()) goto done;
    if (!(getenv("WEX_FREEZE_PER_SUBDIR") && getenv("WEX_FREEZE_PER_SUBDIR")[0] == '1') && !armed(gate)) goto done;
    inspecting = 1;
    resolved[0] = 0;
    if (!path || !*path)
    {
        if (!fd_path(fd, absolute)) goto checked;
    }
    else if (path[0] == '/')
    {
        if (strlen(path) >= sizeof(absolute)) goto checked;
        strcpy(absolute, path);
    }
    else
    {
        if (fd == AT_FDCWD)
        {
            if (!getcwd(base, sizeof(base))) goto checked;
        }
        else if (!fd_path(fd, base)) goto checked;
        len = snprintf(absolute, sizeof(absolute), "%s/%s", base, path);
        if (len < 0 || (size_t)len >= sizeof(absolute)) goto checked;
    }

    /* Existing symlinks include both the simulated desktop mount and Wine's drive alias.
     * For creates/missing files, resolve the nearest existing parent. */
    if (realpath(absolute, resolved)) match = underneath(root, resolved);
    else if (!(match = underneath(root, absolute)))
    {
        strcpy(base, absolute);
        while ((parent = strrchr(base, '/')) && parent != base)
        {
            *parent = 0;
            if (realpath(base, resolved))
            {
                match = underneath(root, resolved);
                break;
            }
        }
    }
checked:
    inspecting = 0;
    if (match && armed_for_path(root, gate, resolved[0] ? resolved : absolute, use_gate, sizeof(use_gate)))
    {
        if (log)
        {
            int out = syscall(SYS_openat, AT_FDCWD, log, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
            if (out >= 0)
            {
                char comm[16] = "?";
                char line[2 * PATH_MAX + 128];
                prctl(PR_GET_NAME, comm);
                len = snprintf(line, sizeof(line), "%ld/%ld %s %s %s\n",
                               (long)getpid(), syscall(SYS_gettid), comm, call, absolute);
                if (len > 0 && (size_t)len < sizeof(line)) syscall(SYS_write, out, line, len);
                syscall(SYS_close, out);
            }
        }
        while (armed(use_gate)) nanosleep(&(const struct timespec){0, 10000000}, NULL);
    }
done:
    errno = saved;
}

#define WRAP(ret, name, decl, args, dir, path) \
    ret name decl \
    { \
        ret (*next) decl; \
        stall(dir, path, #name); \
        next = dlsym(RTLD_NEXT, #name); \
        return next args; \
    }

#define OPEN(name, decl, dir, args) \
    int name decl \
    { \
        int (*next) decl; \
        mode_t mode = 0; \
        if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) \
        { \
            va_list va; \
            va_start(va, flags); \
            mode = va_arg(va, mode_t); \
            va_end(va); \
        } \
        stall(dir, path, #name); \
        next = dlsym(RTLD_NEXT, #name); \
        return next args; \
    }

OPEN(open, (const char *path, int flags, ...), AT_FDCWD, (path, flags, mode))
OPEN(open64, (const char *path, int flags, ...), AT_FDCWD, (path, flags, mode))
OPEN(openat, (int fd, const char *path, int flags, ...), fd, (fd, path, flags, mode))
OPEN(openat64, (int fd, const char *path, int flags, ...), fd, (fd, path, flags, mode))
WRAP(int, creat, (const char *path, mode_t mode), (path, mode), AT_FDCWD, path)
WRAP(int, creat64, (const char *path, mode_t mode), (path, mode), AT_FDCWD, path)
WRAP(int, __open_2, (const char *path, int flags), (path, flags), AT_FDCWD, path)
WRAP(int, __open64_2, (const char *path, int flags), (path, flags), AT_FDCWD, path)
WRAP(int, __openat_2, (int fd, const char *path, int flags), (fd, path, flags), fd, path)
WRAP(int, __openat64_2, (int fd, const char *path, int flags), (fd, path, flags), fd, path)

#define STATS(suffix) \
    WRAP(int, stat##suffix, (const char *path, struct stat##suffix *buf), (path, buf), AT_FDCWD, path) \
    WRAP(int, lstat##suffix, (const char *path, struct stat##suffix *buf), (path, buf), AT_FDCWD, path) \
    WRAP(int, fstat##suffix, (int fd, struct stat##suffix *buf), (fd, buf), fd, NULL) \
    WRAP(int, fstatat##suffix, (int fd, const char *path, struct stat##suffix *buf, int flags), \
         (fd, path, buf, flags), fd, path) \
    WRAP(int, __xstat##suffix, (int ver, const char *path, struct stat##suffix *buf), \
         (ver, path, buf), AT_FDCWD, path) \
    WRAP(int, __lxstat##suffix, (int ver, const char *path, struct stat##suffix *buf), \
         (ver, path, buf), AT_FDCWD, path) \
    WRAP(int, __fxstat##suffix, (int ver, int fd, struct stat##suffix *buf), (ver, fd, buf), fd, NULL) \
    WRAP(int, __fxstatat##suffix, (int ver, int fd, const char *path, struct stat##suffix *buf, int flags), \
         (ver, fd, path, buf, flags), fd, path)

STATS()
STATS(64)
WRAP(int, statx, (int fd, const char *path, int flags, unsigned int mask, struct statx *buf),
     (fd, path, flags, mask, buf), fd, path)

#define SPACE(name) \
    WRAP(int, name, (const char *path, struct name *buf), (path, buf), AT_FDCWD, path) \
    WRAP(int, f##name, (int fd, struct name *buf), (fd, buf), fd, NULL)
SPACE(statfs)
SPACE(statfs64)
SPACE(statvfs)
SPACE(statvfs64)

WRAP(DIR *, opendir, (const char *path), (path), AT_FDCWD, path)
WRAP(DIR *, fdopendir, (int fd), (fd), fd, NULL)
WRAP(struct dirent *, readdir, (DIR *dir), (dir), dirfd(dir), NULL)
WRAP(struct dirent64 *, readdir64, (DIR *dir), (dir), dirfd(dir), NULL)
WRAP(ssize_t, getdents64, (int fd, void *buf, size_t count), (fd, buf, count), fd, NULL)
WRAP(ssize_t, readlink, (const char *path, char *buf, size_t len), (path, buf, len), AT_FDCWD, path)
WRAP(ssize_t, readlinkat, (int fd, const char *path, char *buf, size_t len), (fd, path, buf, len), fd, path)
WRAP(int, inotify_add_watch, (int fd, const char *path, uint32_t mask), (fd, path, mask), AT_FDCWD, path)
