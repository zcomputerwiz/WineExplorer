/*
 * wex-sysrun: the setgid-wexsys launcher for the Wine system role.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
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
 *
 * Installed root:wexsys, mode 2755, with the file capability cap_setuid=ep. A desktop user runs it as "wex-sysrun <mode>" and the program starts one of
 * a fixed set of programs of the machine root with the effective group wexsys (see
 * docs/ELEVATION_SYSTEM_ROLE_WORKORDER.md, decisions S1, S2). The real uid and the real gid stay the user's, so
 * the kernel keeps the new process non-dumpable and sets AT_SECURE: the user cannot ptrace it, and the dynamic
 * linker ignores LD_*. Nothing from the caller's environment or argument list reaches the new program.
 *
 * The capability is for one thing (docs/ELEVATED_FILE_OWNERSHIP.md): the server, and only it, gets the account
 * "admins_user" as its saved uid, so that files which elevated programs make in the machine root are not the user's.
 * It is out of the effective set before anything else happens, is used for one setresuid of the saved uid, and is
 * gone before any other file than the configuration and /etc/passwd is read and before a name service module loads.
 * The launcher itself stays root's: owned by that account, every user's server could rewrite it.
 *
 * Modes:
 *   wineserver      the Wine server, started with the effective group wexsys.
 *   wineboot-init   the machine root's wineboot.exe --init through the Wine loader, so that the services.exe it
 *                   starts inherits wexsys.
 *   safe-shell W H  in Safe Mode, for an administrator only: the machine root's explorer.exe as the desktop and shell
 *                   (/desktop=Default,WxH /shell) of the user's own prefix, with wexsys, so that the administrator's
 *                   desktop runs elevated, as on Windows where UAC is off in Safe Mode
 *                   (docs/SAFE_MODE_ELEVATED_DESKTOP.md). The server gives it the elevated desktop only for an
 *                   administrator's full token in Safe Mode, and ends it otherwise.
 *   winlogon-values starts nothing: prints the two values of HKLM\Software\Microsoft\Windows NT\CurrentVersion\
 *                   Winlogon that the session scripts need before any Wine program runs, Shell and AutoRestartShell,
 *                   from the machine hive, which users cannot read (KNOWN_BUGS BXSRV-14). One line "Name=value" for
 *                   each value that is there. Exit status 0: at least one is there; 3: the hive was read and has
 *                   neither; 77: it could not be read (the reason is on stderr).
 *
 * The paths come from one root-owned file (SYSRUN_CONF, default /etc/wineexplorer/sysrun.conf), lines "key=value":
 * group, loader, ntdll, wineserver, machine_root, admins_user, and admin_group (read by the Wine server, ignored here). An
 * optional winedebug= is passed on as WINEDEBUG (tracing in a lab; only root can set it).
 * wineserver mode starts a fresh server for the user's own prefix (<passwd home>/.wine). The server drops its
 * effective group to the user's real group at once and keeps the system group as its saved group; it raises it
 * only to load and save the machine hives and for clients that have the system group themselves.
 * wineboot-init mode never reads the user's prefix: the launcher connects to the user's server itself (the path
 * is computed from the user's own prefix with stat, not from the environment), checks that the server is a
 * launcher-started one, and passes the connected socket as WINESERVERSOCKET (descriptor 3). WINEPREFIX is then
 * the machine root, whose dosdevices and drive_c are root-owned.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <linux/capability.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/auxv.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>
#include "../../wine/include/wine/wex_sysrun_conf.h"
#include "../../wine/include/wine/wex_sysrun_peer.h"

#ifndef SYSRUN_CONF
#define SYSRUN_CONF "/etc/wineexplorer/sysrun.conf"
#endif
/* where wex-is-admin is installed, beside this launcher */
#ifndef SYSRUN_LIBEXEC
#define SYSRUN_LIBEXEC "/usr/local/libexec/wineexplorer"
#endif

#define EXIT_REFUSED 77
#define EXIT_NO_VALUE 3   /* winlogon-values: the hive was read and has neither value */

struct config
{
    char group[64];
    char loader[PATH_MAX];
    char ntdll[PATH_MAX];
    char wineserver[PATH_MAX];
    char machine_root[PATH_MAX];
    char session0_user[64];
};

/* The configured system group; until the configuration is read only root's group may have write permission. */
static gid_t sys_gid = (gid_t)-1;

/* The account of what elevated programs make in the machine root, (uid_t)-1 when the configuration names none. */
static uid_t admins_uid = (uid_t)-1;

/* Set once no capability is left, and only for the server: Wine then starts an ordinary server without the system role,
 * so the session half works and the reason would be on the first program's stderr alone. No refusal of this mode
 * prints anything that the caller chose. */
static int log_refusals;

static void refuse(const char *what, const char *path)
{
    if (log_refusals)
        syslog(LOG_AUTH | LOG_ERR, "refused to start the Wine server of uid %u: %s%s%s", (unsigned int)getuid(), what,
               path ? ": " : "", path ? path : "");
    fprintf(stderr, "wex-sysrun: refused: %s%s%s\n", what, path ? ": " : "", path ? path : "");
    exit(EXIT_REFUSED);
}

/* This process's capabilities become CAP_SETUID in the permitted set (keep) and the effective set (use), or nothing;
 * the inheritable set is empty, and with it the ambient one. */
static int set_capabilities(int keep, int use)
{
    struct __user_cap_header_struct hdr = { _LINUX_CAPABILITY_VERSION_3, 0 };
    struct __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3];

    memset(data, 0, sizeof(data));
    if (keep) data[0].permitted = 1u << CAP_SETUID;
    if (use) data[0].effective = 1u << CAP_SETUID;
    return syscall(SYS_capset, &hdr, data);
}

/* First thing in main: nothing in the effective set. Returns whether CAP_SETUID is still permitted. */
static int hold_capability(void)
{
    struct __user_cap_header_struct hdr = { _LINUX_CAPABILITY_VERSION_3, 0 };
    struct __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3];
    int have;

    if (syscall(SYS_capget, &hdr, data)) _exit(EXIT_REFUSED);
    have = !!(data[0].permitted & (1u << CAP_SETUID));
    if (set_capabilities(have, 0)) _exit(EXIT_REFUSED);
    return have;
}

static void drop_capabilities(void)
{
    struct __user_cap_header_struct hdr = { _LINUX_CAPABILITY_VERSION_3, 0 };
    struct __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3];
    size_t i;

    if (set_capabilities(0, 0) || syscall(SYS_capget, &hdr, data)) refuse("cannot drop the capabilities", NULL);
    for (i = 0; i < _LINUX_CAPABILITY_U32S_3; i++)
        if (data[i].permitted || data[i].effective || data[i].inheritable) refuse("cannot drop the capabilities", NULL);
}

/* The number of admins_user, without a name service; an unusable configuration is reported by read_config. */
static void find_admins(void)
{
    struct wex_sysrun_conf conf;

    if (wex_sysrun_conf_load(SYSRUN_CONF, &conf)) admins_uid = wex_sysrun_conf_admins_uid(&conf);
}

/* The saved uid becomes admins_user's; the real and effective ones stay the user's. */
static void take_saved_uid(uid_t uid)
{
    uid_t r, e, s;

    if (set_capabilities(1, 1) || setresuid(-1, -1, admins_uid)) refuse("cannot set the saved user", NULL);
    if (getresuid(&r, &e, &s) || r != uid || e != uid || s != admins_uid) refuse("the saved user was not set", NULL);
}

/* A file or directory the launcher trusts: root-owned and not writable by others or by the invoking user. Below the
 * machine root (when that is given) it may also be admins_user's: an elevated program may have replaced it. */
static void check_node(const char *path, const char *machine_root)
{
    size_t len = machine_root ? strlen(machine_root) : 0;
    struct stat st;

    if (lstat(path, &st)) refuse("cannot stat", path);
    if (st.st_uid != 0 && (!len || admins_uid == (uid_t)-1 || st.st_uid != admins_uid ||
                           strncmp(path, machine_root, len) || path[len] != '/'))
        refuse("not owned by root", path);
    if (S_ISLNK(st.st_mode)) return;  /* the target is checked through the resolved path */
    if (st.st_mode & S_IWOTH) refuse("writable by others", path);
    /* access() uses the real uid and the real and supplementary groups, ACLs included, but not wexsys. */
    if (!access(path, W_OK)) refuse("writable by the invoking user", path);
    /* Group write is only fine for root's group and the system group (the machine root is wexsys-writable). */
    if ((st.st_mode & S_IWGRP) && st.st_gid != 0 && st.st_gid != sys_gid)
        refuse("writable by a group other than root and the system group", path);
}

/* Check every component of an absolute path, from / down to the path itself. */
static void check_components(const char *path, const char *machine_root)
{
    char buf[PATH_MAX];
    const char *p = path;
    size_t len = 0;

    check_node("/", NULL);
    while (*p)
    {
        const char *end;

        while (*p == '/') p++;
        if (!*p) break;
        end = strchr(p, '/');
        if (!end) end = p + strlen(p);
        if (len + (end - p) + 2 > sizeof(buf)) refuse("path too long", path);
        buf[len++] = '/';
        memcpy(buf + len, p, end - p);
        len += end - p;
        buf[len] = 0;
        check_node(buf, machine_root);
        p = end;
    }
}

/* Check a path as written and as resolved: both the symlinks on the way and what they lead to. machine_root: for a
 * file of the machine root (check_node), else NULL. */
static void check_path(const char *path, const char *machine_root)
{
    char real[PATH_MAX], real_root[PATH_MAX];

    if (path[0] != '/' || strstr(path, "/../") || strstr(path, "/./") || strstr(path, "//"))
        refuse("path is not absolute and canonical", path);
    check_components(path, machine_root);
    if (!realpath(path, real)) refuse("cannot resolve", path);
    if (machine_root && !realpath(machine_root, real_root)) refuse("cannot resolve", machine_root);
    if (strcmp(real, path)) check_components(real, machine_root ? real_root : NULL);
}

static void check_trusted(const char *path)
{
    check_path(path, NULL);
}

static void read_config(struct config *c)
{
    struct wex_sysrun_conf conf;
    char *line, *end, *eq;
    const char *keys[] = { "group", "loader", "ntdll", "wineserver", "machine_root", "admin_group",
                           "admins_user", "builtin_administrator", "session0_socket", "session0_user", "winedebug" };
    size_t i;

    /* the path's directories first, for the administrator's diagnostic (which one is writable by whom); the shared
     * reader then checks the same again on descriptors and is the one that decides */
    check_components(SYSRUN_CONF, NULL);
    if (!wex_sysrun_conf_load(SYSRUN_CONF, &conf)) refuse("invalid or unprotected config", SYSRUN_CONF);
    /* The launcher has always refused unknown keys. Other readers may ignore them. */
    for (line = conf.text; *line; line = end + 1)
    {
        end = strchr(line, '\n');
        if (line == end || *line == '#') continue;
        eq = strchr(line, '=');
        for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
            if (strlen(keys[i]) == (size_t)(eq - line) && !strncmp(line, keys[i], eq - line)) break;
        if (i == sizeof(keys) / sizeof(keys[0])) refuse("unknown config key", SYSRUN_CONF);
    }
    if (wex_sysrun_conf_get(&conf, "group", c->group, sizeof(c->group)) == WEX_SYSRUN_CONF_INVALID)
        refuse("invalid config group", SYSRUN_CONF);
    if (!c->group[0]) strcpy(c->group, "wexsys");
    if (wex_sysrun_conf_get(&conf, "loader", c->loader, sizeof(c->loader)) != WEX_SYSRUN_CONF_VALUE ||
        wex_sysrun_conf_get(&conf, "ntdll", c->ntdll, sizeof(c->ntdll)) != WEX_SYSRUN_CONF_VALUE ||
        wex_sysrun_conf_get(&conf, "wineserver", c->wineserver, sizeof(c->wineserver)) != WEX_SYSRUN_CONF_VALUE ||
        wex_sysrun_conf_get(&conf, "machine_root", c->machine_root, sizeof(c->machine_root)) != WEX_SYSRUN_CONF_VALUE)
        refuse("config lacks loader, ntdll, wineserver or machine_root", SYSRUN_CONF);
    if (wex_sysrun_conf_get(&conf, "session0_user", c->session0_user, sizeof(c->session0_user)) == WEX_SYSRUN_CONF_INVALID)
        refuse("invalid config session0_user", SYSRUN_CONF);
}

/* Fds 0-2 must be open, so that nothing the launcher opens lands on them. */
static void fix_std_fds(void)
{
    int fd;

    for (fd = 0; fd < 3; fd++)
    {
        if (fcntl(fd, F_GETFD) >= 0) continue;
        if (open("/dev/null", O_RDWR) != fd) _exit(EXIT_REFUSED);
    }
}

static void close_other_fds(void)
{
    long fd, max;

    if (!syscall(SYS_close_range, 3U, ~0U, 0U)) return;
    max = sysconf(_SC_OPEN_MAX);  /* shortcut: no close_range (kernel < 5.9), bounded loop; fine for a launcher */
    if (max < 0 || max > 65536) max = 65536;
    for (fd = 3; fd < max; fd++) close(fd);
}

static int safe_value(const char *v, const char *extra)
{
    size_t i;

    if (!v || !*v || strlen(v) > 200) return 0;
    for (i = 0; v[i]; i++)
    {
        char ch = v[i];
        if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            ch == '_' || ch == '.' || ch == '-' || (extra && strchr(extra, ch)))
            continue;
        return 0;
    }
    return 1;
}

/* The account name of the invoking user: a plain safe name, or "DOMAIN\user" of a domain account (Winbind with
 * winbind use default domain = no, docs/DOMAIN_LOGON.md): exactly one backslash, a safe flat name of 1 to 15
 * characters before it and a safe user name of 1 to 63 after it. Nothing else is let through. */
static int safe_account_name(const char *v)
{
    const char *bs;
    char flat[16];

    if (!v || !(bs = strchr(v, '\\'))) return safe_value(v, NULL);
    if (bs == v || bs - v > 15 || strchr(bs + 1, '\\') || strlen(bs + 1) > 63) return 0;
    memcpy(flat, v, bs - v);
    flat[bs - v] = 0;
    return safe_value(flat, NULL) && safe_value(bs + 1, NULL);
}

/* Is the process at the other end of the socket a server that this launcher started? The kernel gives the pid
 * and uid at listen time; the process must have the user's own ids, admins_user as its saved user and the system
 * group as its saved group (its effective group is the user's, or the system group while it is raised). Only a program run through a setgid
 * program of the system group has that saved group, and the only ones that this launcher runs are the
 * configured server and the loader. /proc/<pid>/exe is not readable for a non-dumpable process, so the image
 * cannot be compared. */
static int server_ok(int fd, uid_t uid, gid_t rgid, gid_t sys_gid)
{
    struct wex_sysrun_peer_rule rule = { uid, admins_uid, rgid, sys_gid, 0 };

    return wex_sysrun_peer_ok(fd, &rule);
}

/* Connect to the socket of the server of the user's own prefix and check the server. The directory name is what
 * Wine computes: /tmp/.wine-<uid>/server-<device>-<inode> of the prefix. */
static int connect_server(const struct passwd *pw, uid_t uid, gid_t rgid, gid_t sys_gid)
{
    char prefix[PATH_MAX], dir[PATH_MAX], path[PATH_MAX];
    struct sockaddr_un addr;
    struct stat st;
    int fd;

    if (snprintf(prefix, sizeof(prefix), "%s/.wine", pw->pw_dir) >= (int)sizeof(prefix)) refuse("prefix path too long", NULL);
    if (stat(prefix, &st) || st.st_uid != uid) refuse("the prefix does not exist or is not the user's", prefix);
    snprintf(dir, sizeof(dir), "/tmp/.wine-%u", (unsigned int)uid);
    if (lstat(dir, &st) || !S_ISDIR(st.st_mode) || st.st_uid != uid || (st.st_mode & 077))
        refuse("the server directory is not the user's private directory", dir);
    if (stat(prefix, &st)) refuse("cannot stat", prefix);
    if (snprintf(dir, sizeof(dir), "/tmp/.wine-%u/server-%llx-%llx", (unsigned int)uid,
                 (unsigned long long)st.st_dev, (unsigned long long)st.st_ino) >= (int)sizeof(dir) ||
        snprintf(path, sizeof(path), "%s/socket", dir) >= (int)sizeof(addr.sun_path))
        refuse("server socket path too long", dir);
    if (lstat(dir, &st) || !S_ISDIR(st.st_mode) || st.st_uid != uid || (st.st_mode & 077))
        refuse("the server directory is not the user's private directory", dir);
    if (lstat(path, &st) || !S_ISSOCK(st.st_mode) || st.st_uid != uid) refuse("no server socket of the user", path);
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strcpy(addr.sun_path, path);
    if ((fd = socket(AF_UNIX, SOCK_STREAM, 0)) < 0) refuse("socket failed", NULL);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr))) refuse("cannot connect to the server", path);
    if (!server_ok(fd, uid, rgid, sys_gid)) refuse("the server was not started by this launcher", path);
    return fd;
}

/* Safe Mode (docs/SAFE_MODE.md): /run/wineexplorer/bootmode, a regular file that root owns and others cannot write,
 * in a root-owned directory that others cannot write, says safe or safenet (safecmd has no desktop). The same
 * source of truth as the server's and the broker's. Returns the mode (the desktop's WEXMODE), or NULL. */
static const char *safe_mode_desktop(void)
{
    struct stat st;
    char buf[16];
    ssize_t n;
    int fd;

    if (lstat("/run/wineexplorer", &st) || !S_ISDIR(st.st_mode) || st.st_uid || (st.st_mode & 022)) return NULL;
    if ((fd = open("/run/wineexplorer/bootmode", O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)) < 0) return NULL;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid || (st.st_mode & 022) || (n = read(fd, buf, sizeof(buf) - 1)) <= 0)
    {
        close(fd);
        return NULL;
    }
    close(fd);
    buf[n] = 0;
    buf[strcspn(buf, "\r\n")] = 0;
    if (!strcmp(buf, "safe")) return "safe";
    if (!strcmp(buf, "safenet")) return "safenet";
    return NULL;
}

/* Is the invoking user an administrator? The shared rule of the server (wex-is-admin, which reads the same protected
 * configuration with the same parser), with nothing of the caller's environment. The helper keeps the system group
 * as its effective and saved group (it only reads): so it stays non-dumpable and AT_SECURE, and the caller, whose
 * ids it shares, cannot trace it or write its memory to change the answer. Anything but a plain exit 0 is a no. */
static int caller_is_administrator(const char *helper, const struct passwd *pw, gid_t rgid, gid_t sys)
{
    char *args[3] = { "wex-is-admin", pw->pw_name, NULL };
    char *env[] = { "PATH=/usr/bin:/bin", NULL };
    int status;
    pid_t pid;

    if ((pid = fork()) < 0) return 0;
    if (!pid)
    {
        if (setresgid(rgid, sys, sys) || prctl(PR_SET_DUMPABLE, 0, 0, 0, 0)) _exit(EXIT_REFUSED);
        execve(helper, args, env);
        _exit(EXIT_REFUSED);
    }
    if (waitpid(pid, &status, 0) != pid) return 0;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* WIDTH or HEIGHT of the Safe Mode desktop: a number of pixels in a sane range, nothing else */
static unsigned int desktop_size(const char *v)
{
    unsigned long n;
    char *end;

    if (!v || !*v || strlen(v) > 5 || strspn(v, "0123456789") != strlen(v)) refuse("invalid desktop size", v);
    n = strtoul(v, &end, 10);
    if (*end || n < 320 || n > 16384) refuse("invalid desktop size", v);
    return (unsigned int)n;
}

/* Open the machine hive for reading, with the Wine server's checks (fopen_machine_hive in server/registry.c): no
 * link, a regular file of root or of session 0's account and of the system group, not writable by others. */
static FILE *open_machine_hive(const struct config *c, const char *path)
{
    const struct passwd *pw = c->session0_user[0] ? getpwnam(c->session0_user) : NULL;
    struct stat st;
    FILE *f;
    int fd;

    if ((fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)) < 0)
        refuse(strerror(errno), path);
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (st.st_uid != 0 && (!pw || st.st_uid != pw->pw_uid)) ||
        st.st_gid != sys_gid || (st.st_mode & S_IWOTH))
        refuse("not a regular file of root or session 0 and the system group", path);
    if (!(f = fdopen(fd, "r"))) refuse("out of memory", NULL);
    return f;
}

/* The UTF-16 unit of an escape \xN to \xNNNN at s: the number of characters it takes, 0 when there is none */
static int decode_unit(const char *s, unsigned int *ch)
{
    size_t i, n = s[0] == '\\' && s[1] == 'x' ? strspn(s + 2, "0123456789abcdef") : 0;

    if (!n) return 0;
    if (n > 4) n = 4;
    for (i = 2, *ch = 0; i < n + 2; i++) *ch = *ch * 16 + (s[i] <= '9' ? s[i] - '0' : s[i] - 'a' + 10);
    return n + 2;
}

/* Decode a quoted string of a hive (the server's dump_strW) in place to UTF-8: a backslash before a backslash or a
 * quote, \xNNNN for a UTF-16 unit. Anything else the server could have written is a control character, which has no
 * place in either value and could end the output line: 0, as for a string that is not closed. */
static int decode_string(char *s)
{
    char *in = s, *out = s;

    for (;;)
    {
        unsigned int ch, low;
        int len;

        if (!*in || (unsigned char)*in < 32 || *in == 127) return 0;
        if (*in == '"') break;
        if (*in != '\\') { *out++ = *in++; continue; }
        if (in[1] == '\\' || in[1] == '"') { *out++ = in[1]; in += 2; continue; }
        if (!(len = decode_unit(in, &ch))) return 0;
        in += len;
        if (ch >= 0xd800 && ch < 0xdc00)   /* a surrogate pair is two units, \xd83d\xdda5 */
        {
            if (!(len = decode_unit(in, &low)) || low < 0xdc00 || low > 0xdfff) return 0;
            in += len;
            ch = 0x10000 + ((ch - 0xd800) << 10) + (low - 0xdc00);
        }
        else if (ch < 0xa0 || (ch >= 0xdc00 && ch < 0xe000)) return 0;
        /* never longer than the escape it replaces */
        if (ch < 0x800) *out++ = 0xc0 | ch >> 6;
        else
        {
            if (ch < 0x10000) *out++ = 0xe0 | ch >> 12;
            else
            {
                *out++ = 0xf0 | ch >> 18;
                *out++ = 0x80 | (ch >> 12 & 0x3f);
            }
            *out++ = 0x80 | (ch >> 6 & 0x3f);
        }
        *out++ = 0x80 | (ch & 0x3f);
    }
    *out = 0;
    return 1;
}

/* winlogon-values: nothing of the caller chooses what is read; the last value of a name counts, as when Wine loads
 * the hive. A Shell that is not a plain string is as good as absent, as the session scripts always took it. */
static int print_winlogon_values(const struct config *c)
{
    static const char key[] = "[Software\\\\Microsoft\\\\Windows NT\\\\CurrentVersion\\\\Winlogon]";
    static const char shell_name[] = "\"Shell\"=\"", restart_name[] = "\"AutoRestartShell\"=dword:";
    char path[PATH_MAX], *line = NULL, *shell = NULL;
    unsigned int restart = 0;
    int in_key = 0, have_restart = 0;
    size_t size = 0;
    FILE *f;

    if (snprintf(path, sizeof(path), "%s/system.reg", c->machine_root) >= (int)sizeof(path))
        refuse("machine root path too long", c->machine_root);
    check_trusted(c->machine_root);
    f = open_machine_hive(c, path);
    if (getline(&line, &size, f) < 0 || strncmp(line, "WINE REGISTRY Version ", 22)) refuse("not a registry file", path);
    while (getline(&line, &size, f) >= 0)
    {
        if (line[0] == '[') in_key = !strncasecmp(line, key, sizeof(key) - 1);
        else if (!in_key) continue;
        else if (!strncasecmp(line, shell_name, sizeof(shell_name) - 1))
        {
            free(shell);
            if (!(shell = strdup(line + sizeof(shell_name) - 1))) refuse("out of memory", NULL);
            if (!decode_string(shell)) refuse("the Shell value is not a plain line of text", NULL);
        }
        else if (!strncasecmp(line, restart_name, sizeof(restart_name) - 1))
        {
            if (sscanf(line + sizeof(restart_name) - 1, "%8x", &restart) != 1) refuse("invalid AutoRestartShell value", NULL);
            have_restart = 1;
        }
    }
    if (!feof(f)) refuse("cannot read", path);
    if (shell) printf("Shell=%s\n", shell);
    if (have_restart) printf("AutoRestartShell=%u\n", restart);
    if (fflush(stdout) || ferror(stdout)) refuse("cannot write the values", NULL);
    return shell || have_restart ? 0 : EXIT_NO_VALUE;
}

#define MAX_ENV 40

static void add_env(char **env, int *count, const char *key, const char *value)
{
    char *s;

    if (*count >= MAX_ENV - 1 || asprintf(&s, "%s=%s", key, value) < 0) refuse("environment too large", key);
    env[(*count)++] = s;
}

/* The environment of the new program: nothing but what is derived here or taken from a short list, checked. */
static void build_env(char **env, int with_display, const struct passwd *pw, const char *prefix, int server_fd,
                      const char *mode, const char *boot_mode)
{
    extern char **environ;
    char **e;
    int count = 0;
    char fdstr[16];

    /* which mode started the program: ntdll skips the session's wineboot only in the wineboot-init it is */
    add_env(env, &count, "WEXSYSRUN_MODE", mode);
    /* the Safe Mode desktop: the verified boot mode, which Explorer and the shell read as the session's WEXMODE */
    if (boot_mode) add_env(env, &count, "WEXMODE", boot_mode);
    add_env(env, &count, "HOME", pw->pw_dir);
    add_env(env, &count, "USER", pw->pw_name);
    add_env(env, &count, "LOGNAME", pw->pw_name);
    add_env(env, &count, "PATH", "/usr/bin:/bin");
    add_env(env, &count, "WINEPREFIX", prefix);
    if (server_fd >= 0)
    {
        snprintf(fdstr, sizeof(fdstr), "%d", server_fd);
        add_env(env, &count, "WINESERVERSOCKET", fdstr);
    }
    /* Tracing for the lab: "winedebug=" of the root-owned configuration becomes WINEDEBUG of the system role's
     * programs (and of the elevated programs the broker among them starts). Never the caller's WINEDEBUG. */
    {
        struct wex_sysrun_conf conf;
        char debug[256];

        if (wex_sysrun_conf_load(SYSRUN_CONF, &conf) &&
            wex_sysrun_conf_get(&conf, "winedebug", debug, sizeof(debug)) == WEX_SYSRUN_CONF_VALUE &&
            debug[strspn(debug, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_+-,:.")] == 0)
            add_env(env, &count, "WINEDEBUG", debug);
    }
    for (e = environ; e && *e; e++)
    {
        char *eq = strchr(*e, '=');
        size_t klen = eq ? (size_t)(eq - *e) : 0;
        char key[32];

        if (!eq || klen == 0 || klen >= sizeof(key)) continue;
        memcpy(key, *e, klen);
        key[klen] = 0;
        if (!strcmp(key, "LANG") || !strncmp(key, "LC_", 3))
        {
            if (safe_value(eq + 1, "@")) add_env(env, &count, key, eq + 1);
        }
        else if (with_display && (!strcmp(key, "DISPLAY") || !strcmp(key, "WAYLAND_DISPLAY") ||
                                  !strcmp(key, "XDG_RUNTIME_DIR")))
        {
            if (safe_value(eq + 1, ":/")) add_env(env, &count, key, eq + 1);
        }
        else if (with_display == 2 && !strcmp(key, "WEX_SHELL_SOCKET"))
        {
            /* the compositor's private socket: a name in XDG_RUNTIME_DIR, never a path */
            if (safe_value(eq + 1, "-") && !strchr(eq + 1, '/')) add_env(env, &count, key, eq + 1);
        }
    }
    if (with_display == 2) add_env(env, &count, "WEX_WAYLAND_NATIVE_WINDOWS", "1");
    env[count] = NULL;
}

int main(int argc, char **argv)
{
    struct config cfg;
    struct passwd *pw;
    struct group *gr;
    gid_t rgid, egid, sgid, groups[NGROUPS_MAX];
    uid_t uid = getuid(), ruid, euid, suid;
    int have_capability = hold_capability();
    int i, ngroups, server_mode = 0, wineboot_mode = 0, shell_mode = 0, values_mode = 0, server_fd = -1;
    unsigned int width = 0, height = 0;
    char wineboot[PATH_MAX], services[PATH_MAX], explorer[PATH_MAX], is_admin[PATH_MAX], user_prefix[PATH_MAX];
    char desktop[64], *env[MAX_ENV], *args[5];
    const char *boot_mode = NULL;

    fix_std_fds();
    /* The table of modes. Anything else, and any extra argument, is refused. */
    if (argc == 2 && !strcmp(argv[1], "wineserver")) server_mode = 1;
    else if (argc == 2 && !strcmp(argv[1], "wineboot-init")) wineboot_mode = 1;
    else if (argc == 4 && !strcmp(argv[1], "safe-shell"))
    {
        /* an administrator's elevated desktop in Safe Mode (docs/SAFE_MODE_ELEVATED_DESKTOP.md) */
        shell_mode = 1;
        width = desktop_size(argv[2]);
        height = desktop_size(argv[3]);
    }
    else if (argc == 2 && !strcmp(argv[1], "safe-shell-wayland"))
        shell_mode = 2;  /* the same under the Wayland compositor: Explorer's shell on its private socket */
    else if (argc == 2 && !strcmp(argv[1], "winlogon-values")) values_mode = 1;
    else refuse("usage: wex-sysrun wineserver|wineboot-init|safe-shell WIDTH HEIGHT|safe-shell-wayland|winlogon-values", NULL);

    /* A setgid bit that was not applied (nosuid mount, no_new_privs, a copy of the file) must not go on. */
    if (prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 0) refuse("no_new_privs is set, the setgid bit is ignored", NULL);
    if (getresuid(&ruid, &euid, &suid) || ruid != euid || ruid != suid) refuse("started with a second user id", NULL);
    find_admins();
    if (admins_uid == uid) refuse("the invoking user is the account of elevated programs' files", NULL);
    if (server_mode && have_capability && admins_uid != (uid_t)-1) take_saved_uid(uid);
    drop_capabilities();
    if (server_mode)
    {
        openlog("wex-sysrun", LOG_PID, LOG_AUTH);
        log_refusals = 1;
    }
    if (getresuid(&ruid, &euid, &suid)) refuse("getresuid failed", NULL);
    if (getresgid(&rgid, &egid, &sgid)) refuse("getresgid failed", NULL);
    read_config(&cfg);
    if (!(gr = getgrnam(cfg.group))) refuse("no such group", cfg.group);
    sys_gid = gr->gr_gid;
    if (egid != gr->gr_gid || sgid != gr->gr_gid) refuse("the effective group is not the system group", cfg.group);
    if (rgid == gr->gr_gid) refuse("the invoking user's primary group is the system group", cfg.group);
    if ((ngroups = getgroups(NGROUPS_MAX, groups)) < 0) refuse("getgroups failed", NULL);
    for (i = 0; i < ngroups; i++)
        if (groups[i] == gr->gr_gid) refuse("the invoking user is a member of the system group", cfg.group);

    if (admins_uid == (uid_t)-1) refuse("admins_user of the config names no account of /etc/passwd", SYSRUN_CONF);
    if (server_mode && suid != admins_uid) refuse("this program lacks its file capability, cap_setuid=ep", NULL);

    if (values_mode)
    {
        /* the hive is read into this process: never dumpable (the kernel has said so since the exec) */
        if (prctl(PR_SET_DUMPABLE, 0, 0, 0, 0)) refuse("PR_SET_DUMPABLE failed", NULL);
        return print_winlogon_values(&cfg);
    }

    if (!(pw = getpwuid(uid)) || pw->pw_dir[0] != '/' || !safe_account_name(pw->pw_name) ||
        !safe_value(pw->pw_dir, "/"))
        refuse("cannot use the passwd entry of the invoking user", NULL);

    /* Everything that gets executed or loaded on the way, and the directories above it. */
    if (snprintf(wineboot, sizeof(wineboot), "%s/drive_c/windows/system32/wineboot.exe", cfg.machine_root) >= (int)sizeof(wineboot) ||
        snprintf(services, sizeof(services), "%s/drive_c/windows/system32/services.exe", cfg.machine_root) >= (int)sizeof(services))
        refuse("machine root path too long", cfg.machine_root);
    check_trusted(cfg.loader);
    check_trusted(cfg.ntdll);
    check_trusted(cfg.wineserver);
    check_path(wineboot, cfg.machine_root);
    check_path(services, cfg.machine_root);

    if (snprintf(user_prefix, sizeof(user_prefix), "%s/.wine", pw->pw_dir) >= (int)sizeof(user_prefix))
        refuse("home directory path too long", pw->pw_dir);
    if (shell_mode)
    {
        /* Safe Mode and an administrator, both checked here; the server checks both again (it gives a launcher-started
         * explorer.exe the elevated desktop only for an administrator's full token in Safe Mode, else ends it) */
        if (snprintf(explorer, sizeof(explorer), "%s/drive_c/windows/explorer.exe", cfg.machine_root) >= (int)sizeof(explorer) ||
            snprintf(is_admin, sizeof(is_admin), "%s/wex-is-admin", SYSRUN_LIBEXEC) >= (int)sizeof(is_admin))
            refuse("path too long", NULL);
        check_path(explorer, cfg.machine_root);
        check_trusted(is_admin);
        if (!(boot_mode = safe_mode_desktop())) refuse("not a Safe Mode start with a desktop", NULL);
        if (!caller_is_administrator(is_admin, pw, rgid, gr->gr_gid))
            refuse("the invoking user is not an administrator", pw->pw_name);
        if (shell_mode == 1) snprintf(desktop, sizeof(desktop), "/desktop=Default,%ux%u", width, height);
    }
    /* Keep the real gid: egid != rgid is what keeps the new image non-dumpable and AT_SECURE. */
    if (setresgid(rgid, gr->gr_gid, gr->gr_gid)) refuse("setresgid failed", NULL);
    if (prctl(PR_SET_DUMPABLE, 0, 0, 0, 0)) refuse("PR_SET_DUMPABLE failed", NULL);
    umask(022);
    if (chdir("/")) refuse("cannot chdir to /", NULL);
    close_other_fds();

    if (wineboot_mode)
    {
        /* the new process is a client of the user's server and never reads the user's prefix */
        server_fd = connect_server(pw, uid, rgid, gr->gr_gid);
        if (server_fd != 3 && (dup2(server_fd, 3) != 3 || close(server_fd))) refuse("cannot place the server socket", NULL);
        server_fd = 3;
    }
    build_env(env, shell_mode == 2 ? 2 : wineboot_mode || shell_mode, pw, wineboot_mode ? cfg.machine_root : user_prefix, server_fd,
              wineboot_mode ? "wineboot-init" : shell_mode ? "safe-shell" : "wineserver", boot_mode);

    if (wineboot_mode)
    {
        args[0] = "wine";
        args[1] = wineboot;
        args[2] = "--init";
        args[3] = NULL;
        execve(cfg.loader, args, env);
    }
    else if (shell_mode)
    {
        /* the user's own prefix and server: explorer.exe of the machine root (through the prefix's link) runs the
         * desktop and the shell, as the session does outside Safe Mode */
        args[0] = "wine";
        args[1] = explorer;
        if (shell_mode == 1)
        {
            args[2] = desktop;
            args[3] = "/shell";
            args[4] = NULL;
        }
        else
        {
            args[2] = "/shell";  /* Wayland: the compositor is the desktop */
            args[3] = NULL;
        }
        execve(cfg.loader, args, env);
    }
    else
    {
        args[0] = "wineserver";
        args[1] = NULL;
        /* The exec makes the saved uid the effective one, so the effective one is raised to admins_user only now. The
         * server lowers it again first thing (sysrun_init). */
        if (setresuid(-1, admins_uid, -1) || getresuid(&ruid, &euid, &suid) || ruid != uid || euid != admins_uid ||
            suid != admins_uid)
            refuse("cannot set the server's user", NULL);
        if (prctl(PR_SET_DUMPABLE, 0, 0, 0, 0)) refuse("PR_SET_DUMPABLE failed", NULL);
        execve(cfg.wineserver, args, env);
    }
    fprintf(stderr, "wex-sysrun: exec failed: %s\n", strerror(errno));
    return 1;
}
