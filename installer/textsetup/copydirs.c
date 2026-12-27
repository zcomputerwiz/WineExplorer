/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "copydirs.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool make_parents(char *path)
{
    for (char *p = path + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = '\0';
        int result = mkdir(path, 0755);
        *p = '/';
        if (result < 0 && errno != EEXIST) return false;
    }
    return mkdir(path, 0755) == 0 || errno == EEXIST;
}

bool copy_layout_directories(FILE *layout, const char *source_root, const char *target_root)
{
    char line[1024], section[64], path[256], source[512], target[512];
    bool directories = false;
    rewind(layout);
    while (fgets(line, sizeof(line), layout)) {
        char *p = line;
        while (isspace((unsigned char)*p)) ++p;
        if (*p == ';' || *p == '#' || !*p) continue;
        if (*p == '[') {
            directories = sscanf(p, "[%63[^]]", section) == 1 &&
                          strcasecmp(section, "WinntDirectories") == 0;
            continue;
        }
        if (!directories) continue;
        if (sscanf(p, "%*u = \"%255[^\"]\"", path) != 1 ||
            path[0] != '/' || strstr(path, "/../") ||
            strcmp(path, "/..") == 0 ||
            (strlen(path) >= 3 && strcmp(path + strlen(path) - 3, "/..") == 0))
            return false;
        if (snprintf(source, sizeof(source), "%s%s", source_root, path) >= (int)sizeof(source) ||
            snprintf(target, sizeof(target), "%s%s", target_root, path) >= (int)sizeof(target))
            return false;
        struct stat st;
        if (lstat(source, &st) < 0 || !S_ISDIR(st.st_mode) || !make_parents(target) ||
            chown(target, st.st_uid, st.st_gid) < 0 || chmod(target, st.st_mode & 07777) < 0)
            return false;
    }
    return !ferror(layout);
}

/* the old services' links in one folder of the systemd configuration, and the folders with their own settings */
static bool remove_unit_links(int units, const char *name, int old)
{
    bool ok = true, wants = strcmp(name, ".") != 0;
    int fd = openat(units, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    DIR *dir = fd < 0 ? NULL : fdopendir(fd);
    struct dirent *de;
    struct stat st;

    if (!dir) {
        if (fd >= 0) close(fd);
        return fd < 0 && (errno == ENOENT || errno == ENOTDIR || errno == ELOOP);
    }
    while (ok && (de = readdir(dir))) {
        size_t len = strlen(de->d_name);

        if (de->d_name[0] == '.' || fstatat(fd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) < 0) continue;
        if (!strncmp(de->d_name, "wex", 3)) {
            if (S_ISLNK(st.st_mode)) ok = !unlinkat(fd, de->d_name, 0);
            else if (!wants && S_ISDIR(st.st_mode)) ok = !renameat(fd, de->d_name, old, de->d_name);
        }
        else if (!wants && S_ISDIR(st.st_mode) && len > 6 && !strcmp(de->d_name + len - 6, ".wants"))
            ok = remove_unit_links(units, de->d_name, old);
    }
    closedir(dir);
    return ok;
}

bool set_aside_old_system(const char *target_root)
{
    static const struct { const char *path, *name; } items[] = {
        { "etc/skel/.wine", "template" },           /* first: without the machine root its links lead nowhere */
        { "etc/wineexplorer", "settings" },
        { "var/lib/wineexplorer", "data" },
    };
    char name[64] = "var/lib/wineexplorer.old";
    struct stat st;
    bool found = false, ok = true;
    int root = open(target_root, O_RDONLY | O_DIRECTORY), old, units;

    if (root < 0) return false;
    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); ++i)
        if (!fstatat(root, items[i].path, &st, AT_SYMLINK_NOFOLLOW)) found = true;
    if (!found) {
        close(root);
        return true;
    }
    /* the hives and the services' own files are in there: root's alone, as they were not all before */
    for (int n = 2; (ok = !mkdirat(root, name, 0700)) == false && errno == EEXIST && n < 1000; ++n)
        snprintf(name, sizeof(name), "var/lib/wineexplorer.old.%d", n);
    old = ok ? openat(root, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW) : -1;
    ok = old >= 0;
    for (size_t i = 0; ok && i < sizeof(items) / sizeof(items[0]); ++i)
        ok = !renameat(root, items[i].path, old, items[i].name) || errno == ENOENT;
    units = ok ? openat(root, "etc/systemd/system", O_RDONLY | O_DIRECTORY | O_NOFOLLOW) : -1;
    if (units >= 0) {
        ok = remove_unit_links(units, ".", old);
        close(units);
    }
    if (old >= 0) close(old);
    close(root);
    return ok;
}
