/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * wex-updated: the system-bus update service (org.wineexplorer.Update1,
 * docs/UPDATES_DESIGN.md sections 5/8/9 and docs/UPDATES_WINDOWS.md).
 *
 * Runs as root, activated on demand by D-Bus, exits after idle timeout when no
 * job or polkit prompt is active. No D-Bus method accepts a package name, path,
 * URL, flag, or command string. Every caller is checked against systemd-logind
 * (active local session for mutating calls) and polkit (fail-closed) for
 * org.wineexplorer.update1.configure. All APT work runs in child processes
 * (wex-update-apt) with a clean environment, no shell, stdin=/dev/null, and
 * strict time limits; Cancel kills the entire child process group.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-bus.h>
#include <systemd/sd-daemon.h>
#include <systemd/sd-event.h>

#define BUS_NAME      "org.wineexplorer.Update1"
#define OBJ_PATH      "/org/wineexplorer/Update1"
#define IFACE         "org.wineexplorer.Update1"
#define POLKIT_DEST   "org.freedesktop.PolicyKit1"
#define POLKIT_PATH   "/org/freedesktop/PolicyKit1/Authority"
#define POLKIT_IFACE  "org.freedesktop.PolicyKit1.Authority"
#define POLKIT_ACTION "org.wineexplorer.update1.configure"
#define LOGIN_DEST    "org.freedesktop.login1"
#define LOGIN_PATH    "/org/freedesktop/login1"
#define LOGIN_IFACE   "org.freedesktop.login1.Manager"
#define NM_DEST       "org.freedesktop.NetworkManager"
#define NM_PATH       "/org/freedesktop/NetworkManager"
#define NM_IFACE      "org.freedesktop.NetworkManager"
#define UPOWER_DEST   "org.freedesktop.UPower"
#define UPOWER_ROOT   "/org/freedesktop/UPower"
#define UPOWER_IFACE  "org.freedesktop.UPower"
#define UPOWER_DISP   "/org/freedesktop/UPower/devices/DisplayDevice"
#define UPOWER_DEV_IF "org.freedesktop.UPower.Device"

#define MAX_UPDATES        32
#define MAX_HISTORY        200
#define MAX_SUMMARY_LEN    200
#define MAX_NOTES_LEN      8192
#define MAX_FILE_BYTES     (2 * 1024 * 1024)
#define MAX_CHILD_STDOUT   (512 * 1024)
#define MAX_PENDING_STATUS 16
#define STALE_SECONDS      (14LL * 86400LL)
#define CHECK_TIMEOUT_S    120
#define DL_STALL_TIMEOUT_S 300
/* InstallAtRestart answers when all three are through; wexhost waits longer than their sum (call_timeout in unixlib.c) */
#define RECHECK_TIMEOUT_S  45
#define RELIST_TIMEOUT_S   60
#define STAGE_TIMEOUT_S    300
#define CANCEL_GRACE_S     3
#define CHECK_COOLDOWN_MS  (60 * 1000LL)
#define BUS_CALL_TIMEOUT_US (2 * 1000000ULL)
#define POLKIT_STATUS_US   (500 * 1000ULL)
#define POLKIT_SET_US      (120 * 1000000ULL)
#define PROG_RATE_MS       250

#ifdef WEX_UPDATED_LAB_TEST
static int g_test_mode = 0;
static int g_no_idle_exit = 0;
static int g_idle_sec = 60;
static char g_bus_addr[256];
static char g_state_dir[PATH_MAX] = "/var/lib/wineexplorer/update";
static char g_apt_helper[PATH_MAX] = "/usr/lib/wineexplorer/update/wex-update-apt";
static char g_sysupd_link[PATH_MAX] = "/system-update";
static char g_stage_target[PATH_MAX] = "/var/lib/wineexplorer/update/staged";
static char g_admin_group[64] = "sudo";
static char g_admin_members[256];
static int g_check_timeout_s = CHECK_TIMEOUT_S;
static int g_dl_timeout_s = DL_STALL_TIMEOUT_S;
static int g_force_skip_space = 0;
static int g_mock_now = 0;
static int64_t g_mock_now_val = 0;
#else
#define g_test_mode 0
#define g_no_idle_exit 0
#define g_idle_sec 60
#define g_state_dir "/var/lib/wineexplorer/update"
#define g_apt_helper "/usr/lib/wineexplorer/update/wex-update-apt"
#define g_sysupd_link "/system-update"
#define g_stage_target "/var/lib/wineexplorer/update/staged"
#define g_admin_group "sudo"
#define g_admin_members ""
#define g_check_timeout_s CHECK_TIMEOUT_S
#define g_dl_timeout_s DL_STALL_TIMEOUT_S
#define g_force_skip_space 0
#define g_mock_now 0
#define g_mock_now_val 0
#endif

struct update_item
{
    char name[128];
    char current_version[96];
    char new_version[96];
    uint64_t size_bytes;
    char summary[MAX_SUMMARY_LEN + 1];
    char notes[MAX_NOTES_LEN + 1];
    char state[24];
};

struct hist_item
{
    int64_t ts;
    char name[128];
    char version[96];
    char action[24];
    char result[24];
};

struct svc_state
{
    uint32_t mode;
    uint32_t day;
    uint32_t hour;
    int64_t last_check;
    int64_t last_release_ts;
    char state[24];
    int has_updates;
    int restart_required;
    int ready_to_install;
    char install_mode[16];
    uint32_t progress_percent;
    uint64_t downloaded_bytes;
    uint64_t total_bytes;
    uint64_t installed_size;
    char current_item[128];
    char error_code[32];
    char error_detail[256];
    char step[32];
    struct update_item updates[MAX_UPDATES];
    uint32_t update_count;
};

enum job_kind
{
    JOB_NONE = 0,
    JOB_CHECK,
    JOB_LIST_AFTER_CHECK,
    JOB_DOWNLOAD,
    JOB_VERIFY_AFTER_DL,
    JOB_RECHECK_FOR_INSTALL,    /* InstallAtRestart: the index once more, then what it offers, then the set for the update boot */
    JOB_RELIST_FOR_INSTALL,
    JOB_STAGE_FOR_INSTALL
};

static sd_event *g_event = NULL;
static sd_bus *g_bus = NULL;
static sd_bus_slot *g_slot = NULL;
static struct svc_state g_st;
static struct hist_item g_hist[MAX_HISTORY];
static uint32_t g_hist_count = 0;

static enum job_kind g_job = JOB_NONE;
static int g_scheduled_mode = 0;
static sd_bus_message *g_install_msg = NULL;    /* the InstallAtRestart call that waits for its answer */
static pid_t g_child_pid = -1;
static int g_child_fd = -1;
static int g_child_err_fd = -1;
static sd_event_source *g_child_src = NULL;
static sd_event_source *g_io_src = NULL;
static sd_event_source *g_err_io_src = NULL;
static sd_event_source *g_timeout_src = NULL;
static sd_event_source *g_kill_src = NULL;
static sd_event_source *g_idle_src = NULL;
static char g_child_buf[MAX_CHILD_STDOUT];
static size_t g_child_len = 0;
static char g_child_err_buf[16384];
static size_t g_child_err_len = 0;
static int g_child_cancelled = 0;
static int g_child_timed_out = 0;
static int g_pending_polkit = 0;
static int g_pending_status = 0;
static int g_pending_set_settings = 0;
static int64_t g_last_good_check_ms = 0;
static int64_t g_last_activity = 0;
static int64_t g_last_changed_ms = 0;

static void logf_(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "wex-updated: ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static int64_t now_unix(void)
{
    if (g_mock_now) return g_mock_now_val;
    return (int64_t)time(NULL);
}

static int64_t now_mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void touch_activity(void)
{
    g_last_activity = now_mono_ms();
}

static void path_join(char *out, size_t sz, const char *dir, const char *name)
{
    size_t dl = strlen(dir), nl = strlen(name);
    if (dl + 1 + nl >= sz) { if (sz) out[0] = 0; return; }
    memcpy(out, dir, dl);
    out[dl] = '/';
    memcpy(out + dl + 1, name, nl + 1);
}

static void safe_copy(char *dst, size_t sz, const char *src)
{
    if (!sz) return;
    if (!src) { dst[0] = 0; return; }
    size_t n = strlen(src);
    if (n >= sz) n = sz - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void sanitize_one_line(char *dst, size_t sz, const char *src)
{
    size_t i = 0;
    if (!sz) return;
    if (!src) { dst[0] = 0; return; }
    while (*src && i + 1 < sz)
    {
        unsigned char c = (unsigned char)*src++;
        if (c == '\r' || c == '\n' || c == '\t') dst[i++] = ' ';
        else if (c >= 0x20 && c != 0x7f) dst[i++] = (char)c;
    }
    dst[i] = 0;
}

/* ------------------------------------------------------------------ JSON helpers */

static void json_write_str(FILE *f, const char *s)
{
    fputc('"', f);
    for (; s && *s; s++)
    {
        unsigned char c = (unsigned char)*s;
        if (c == '"') fputs("\\\"", f);
        else if (c == '\\') fputs("\\\\", f);
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\r') fputs("\\r", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}

struct jcur { const char *p; const char *end; };

static void jskip(struct jcur *c)
{
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n'))
        c->p++;
}

static int jmatch(struct jcur *c, char ch)
{
    jskip(c);
    if (c->p < c->end && *c->p == ch) { c->p++; return 1; }
    return 0;
}

static int jread_str(struct jcur *c, char *out, size_t sz)
{
    size_t i = 0;
    jskip(c);
    if (c->p >= c->end || *c->p != '"') return 0;
    c->p++;
    while (c->p < c->end && *c->p != '"')
    {
        char ch = *c->p++;
        if (ch == '\\')
        {
            if (c->p >= c->end) return 0;
            char e = *c->p++;
            if (e == '"' || e == '\\' || e == '/') ch = e;
            else if (e == 'n') ch = '\n';
            else if (e == 'r') ch = '\r';
            else if (e == 't') ch = '\t';
            else if (e == 'u')
            {
                if (c->p + 4 > c->end) return 0;
                unsigned val = 0;
                for (int k = 0; k < 4; k++)
                {
                    char h = c->p[k];
                    val <<= 4;
                    if (h >= '0' && h <= '9') val |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') val |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') val |= (unsigned)(h - 'A' + 10);
                    else return 0;
                }
                c->p += 4;
                ch = (val >= 0x20 && val < 0x7f) ? (char)val : ' ';
            }
            else return 0;
        }
        if (out && i + 1 < sz) out[i++] = ch;
    }
    if (c->p >= c->end || *c->p != '"') return 0;
    c->p++;
    if (out && sz) out[i] = 0;
    return 1;
}

static int jread_int64(struct jcur *c, int64_t *out)
{
    char *ep = NULL;
    long long v;
    jskip(c);
    if (c->p >= c->end || (!isdigit((unsigned char)*c->p) && *c->p != '-')) return 0;
    errno = 0;
    v = strtoll(c->p, &ep, 10);
    if (errno || ep == c->p || ep > c->end) return 0;
    c->p = ep;
    *out = (int64_t)v;
    return 1;
}

static int jread_uint64(struct jcur *c, uint64_t *out)
{
    char *ep = NULL;
    unsigned long long v;
    jskip(c);
    if (c->p >= c->end || !isdigit((unsigned char)*c->p)) return 0;
    errno = 0;
    v = strtoull(c->p, &ep, 10);
    if (errno || ep == c->p || ep > c->end) return 0;
    c->p = ep;
    *out = (uint64_t)v;
    return 1;
}

static int jread_bool(struct jcur *c, int *out)
{
    jskip(c);
    if (c->end - c->p >= 4 && !memcmp(c->p, "true", 4)) { c->p += 4; *out = 1; return 1; }
    if (c->end - c->p >= 5 && !memcmp(c->p, "false", 5)) { c->p += 5; *out = 0; return 1; }
    return 0;
}

static int jskip_val(struct jcur *c, int depth)
{
    if (depth > 8) return 0;
    jskip(c);
    if (c->p >= c->end) return 0;
    if (*c->p == '"') return jread_str(c, NULL, 0);
    if (*c->p == 't' || *c->p == 'f') { int b; return jread_bool(c, &b); }
    if (c->end - c->p >= 4 && !memcmp(c->p, "null", 4)) { c->p += 4; return 1; }
    if (*c->p == '-' || isdigit((unsigned char)*c->p)) { int64_t v; return jread_int64(c, &v); }
    if (*c->p == '[')
    {
        c->p++;
        if (jmatch(c, ']')) return 1;
        for (;;)
        {
            if (!jskip_val(c, depth + 1)) return 0;
            if (jmatch(c, ']')) return 1;
            if (!jmatch(c, ',')) return 0;
        }
    }
    if (*c->p == '{')
    {
        c->p++;
        if (jmatch(c, '}')) return 1;
        for (;;)
        {
            if (!jread_str(c, NULL, 0) || !jmatch(c, ':') || !jskip_val(c, depth + 1)) return 0;
            if (jmatch(c, '}')) return 1;
            if (!jmatch(c, ',')) return 0;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ atomic I/O */

static int read_trusted_file(const char *path, char **out_buf, size_t *out_len)
{
    struct stat st;
    int fd;
    size_t cap, len = 0;
    char *buf;
    uid_t expected_uid = g_test_mode ? geteuid() : 0;

    fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != expected_uid ||
        (st.st_mode & 0022) != 0 || st.st_size < 0 || (uint64_t)st.st_size > MAX_FILE_BYTES)
    {
        close(fd);
        return -1;
    }
    cap = (size_t)st.st_size;
    buf = malloc(cap + 1);
    if (!buf) { close(fd); return -1; }
    while (len < cap)
    {
        ssize_t n = read(fd, buf + len, cap - len);
        if (n < 0) { if (errno == EINTR) continue; free(buf); close(fd); return -1; }
        if (n == 0) break;
        len += (size_t)n;
    }
    close(fd);
    buf[len] = 0;
    *out_buf = buf;
    *out_len = len;
    return 0;
}

static int atomic_write_file(const char *path, const char *data, size_t len, mode_t mode)
{
    char dir[PATH_MAX], tmp[PATH_MAX + 64], *slash;
    int fd, dfd, n;
    size_t off = 0;

    safe_copy(dir, sizeof(dir), path);
    slash = strrchr(dir, '/');
    if (!slash) return -1;
    *slash = 0;
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) return -1;

    n = snprintf(tmp, sizeof(tmp), "%s/.tmp-%d-%ld", dir, (int)getpid(), (long)now_mono_ms());
    if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
    fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
    if (fd < 0) return -1;
    if (fchmod(fd, mode) != 0) { close(fd); unlink(tmp); return -1; }
    while (off < len)
    {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) { if (errno == EINTR) continue; close(fd); unlink(tmp); return -1; }
        off += (size_t)n;
    }
    if (fsync(fd) != 0) { close(fd); unlink(tmp); return -1; }
    if (close(fd) != 0) { unlink(tmp); return -1; }
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }

    dfd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd >= 0) { fsync(dfd); close(dfd); }
    return 0;
}

static int valid_state_word(const char *s)
{
    return !strcmp(s, "idle") || !strcmp(s, "checking") || !strcmp(s, "no_updates") ||
           !strcmp(s, "available") || !strcmp(s, "downloading") || !strcmp(s, "ready") ||
           !strcmp(s, "waiting_restart") || !strcmp(s, "error");
}

static int valid_item_state(const char *s)
{
    return !strcmp(s, "due") || !strcmp(s, "downloading") || !strcmp(s, "ready") ||
           !strcmp(s, "later") || !strcmp(s, "held-back") || !strcmp(s, "failed");
}

static int valid_install_mode(const char *s)
{
    return !s[0] || !strcmp(s, "restart") || !strcmp(s, "off");
}

static void state_defaults(struct svc_state *s)
{
    memset(s, 0, sizeof(*s));
    s->mode = 3;
    s->day = 0;
    s->hour = 3;
    safe_copy(s->state, sizeof(s->state), "idle");
}

static int save_settings(void)
{
    char path[PATH_MAX], buf[128];
    int n = snprintf(buf, sizeof(buf), "{\n  \"mode\": %u,\n  \"day\": %u,\n  \"hour\": %u\n}\n",
                     g_st.mode, g_st.day, g_st.hour);
    if (n <= 0 || (size_t)n >= sizeof(buf)) return -1;
    path_join(path, sizeof(path), g_state_dir, "settings");
    return atomic_write_file(path, buf, (size_t)n, 0600);
}

static void load_settings(void)
{
    char path[PATH_MAX], *buf = NULL;
    size_t len = 0;
    struct jcur c;
    uint32_t mode = 0, day = 0, hour = 3;
    int bad = 0;

    /* C12: If settings file exists and cannot be read/parsed, default mode=0 (off), NEVER 3 (auto). */
    path_join(path, sizeof(path), g_state_dir, "settings");
    if (read_trusted_file(path, &buf, &len) != 0)
    {
        struct stat st;
        if (lstat(path, &st) == 0)
            g_st.mode = 0;
        return;
    }
    c.p = buf;
    c.end = buf + len;
    if (!jmatch(&c, '{')) { free(buf); g_st.mode = 0; return; }
    if (!jmatch(&c, '}'))
    {
        for (;;)
        {
            char k[32];
            uint64_t v = 0;
            if (!jread_str(&c, k, sizeof(k)) || !jmatch(&c, ':')) { bad = 1; break; }
            if (!strcmp(k, "mode")) { if (!jread_uint64(&c, &v) || v > 3) { bad = 1; break; } mode = (uint32_t)v; }
            else if (!strcmp(k, "day")) { if (!jread_uint64(&c, &v) || v > 7) { bad = 1; break; } day = (uint32_t)v; }
            else if (!strcmp(k, "hour")) { if (!jread_uint64(&c, &v) || v > 23) { bad = 1; break; } hour = (uint32_t)v; }
            else if (!jskip_val(&c, 1)) { bad = 1; break; }
            if (jmatch(&c, '}')) break;
            if (!jmatch(&c, ',')) { bad = 1; break; }
        }
    }
    free(buf);
    if (bad) { g_st.mode = 0; return; }
    g_st.mode = mode;
    g_st.day = day;
    g_st.hour = hour;
}

static int save_state(void)
{
    char path[PATH_MAX], *buf = NULL;
    size_t sz = 0;
    FILE *f = open_memstream(&buf, &sz);
    if (!f) return -1;

    fputs("{\n", f);
    fprintf(f, "  \"last_check\": %lld,\n", (long long)g_st.last_check);
    fprintf(f, "  \"last_release_ts\": %lld,\n", (long long)g_st.last_release_ts);
    fputs("  \"state\": ", f); json_write_str(f, g_st.state); fputs(",\n", f);
    fprintf(f, "  \"has_updates\": %s,\n", g_st.has_updates ? "true" : "false");
    fprintf(f, "  \"restart_required\": %s,\n", g_st.restart_required ? "true" : "false");
    fprintf(f, "  \"ready_to_install\": %s,\n", g_st.ready_to_install ? "true" : "false");
    fputs("  \"install_mode\": ", f); json_write_str(f, g_st.install_mode); fputs(",\n", f);
    fprintf(f, "  \"progress_percent\": %u,\n", g_st.progress_percent);
    fprintf(f, "  \"downloaded_bytes\": %llu,\n", (unsigned long long)g_st.downloaded_bytes);
    fprintf(f, "  \"total_bytes\": %llu,\n", (unsigned long long)g_st.total_bytes);
    fprintf(f, "  \"installed_size\": %llu,\n", (unsigned long long)g_st.installed_size);
    fputs("  \"current_item\": ", f); json_write_str(f, g_st.current_item); fputs(",\n", f);
    fputs("  \"error_code\": ", f); json_write_str(f, g_st.error_code); fputs(",\n", f);
    fputs("  \"error_detail\": ", f); json_write_str(f, g_st.error_detail); fputs(",\n", f);
    fputs("  \"step\": ", f); json_write_str(f, g_st.step); fputs(",\n", f);
    /* How often an installation was tried is not in here: this file is written from memory, and a number that comes back by
     * that could restart the computer once more. wex-update-offline keeps it in a file of its own (offline-record). */
    fputs("  \"updates\": [\n", f);
    for (uint32_t i = 0; i < g_st.update_count; i++)
    {
        const struct update_item *u = &g_st.updates[i];
        fputs("    {", f);
        fputs("\"name\":", f); json_write_str(f, u->name);
        fputs(",\"cur\":", f); json_write_str(f, u->current_version);
        fputs(",\"new\":", f); json_write_str(f, u->new_version);
        fprintf(f, ",\"size\":%llu", (unsigned long long)u->size_bytes);
        fputs(",\"summary\":", f); json_write_str(f, u->summary);
        fputs(",\"notes\":", f); json_write_str(f, u->notes);
        fputs(",\"state\":", f); json_write_str(f, u->state);
        fprintf(f, "}%s\n", (i + 1 < g_st.update_count) ? "," : "");
    }
    fputs("  ]\n}\n", f);
    fclose(f);
    if (!buf) return -1;

    path_join(path, sizeof(path), g_state_dir, "state");
    int rc = atomic_write_file(path, buf, sz, 0600);
    free(buf);
    return rc;
}

static void load_state(void)
{
    char path[PATH_MAX], *buf = NULL;
    size_t len = 0;
    struct svc_state tmp;
    struct jcur c;
    int bad = 0;

    state_defaults(&g_st);
    path_join(path, sizeof(path), g_state_dir, "state");
    if (read_trusted_file(path, &buf, &len) != 0)
        return;

    state_defaults(&tmp);
    c.p = buf;
    c.end = buf + len;
    if (!jmatch(&c, '{')) { free(buf); return; }
    if (!jmatch(&c, '}'))
    {
        for (;;)
        {
            char key[64];
            if (!jread_str(&c, key, sizeof(key)) || !jmatch(&c, ':')) { bad = 1; break; }
            if (!strcmp(key, "mode"))
            {
                uint64_t v = 0;
                if (!jread_uint64(&c, &v) || v > 3) { bad = 1; break; }
                tmp.mode = (uint32_t)v;
            }
            else if (!strcmp(key, "day"))
            {
                uint64_t v = 0;
                if (!jread_uint64(&c, &v) || v > 7) { bad = 1; break; }
                tmp.day = (uint32_t)v;
            }
            else if (!strcmp(key, "hour"))
            {
                uint64_t v = 0;
                if (!jread_uint64(&c, &v) || v > 23) { bad = 1; break; }
                tmp.hour = (uint32_t)v;
            }
            else if (!strcmp(key, "last_check"))
            {
                if (!jread_int64(&c, &tmp.last_check) || tmp.last_check < 0) { bad = 1; break; }
            }
            else if (!strcmp(key, "last_release_ts"))
            {
                if (!jread_int64(&c, &tmp.last_release_ts) || tmp.last_release_ts < 0) { bad = 1; break; }
            }
            else if (!strcmp(key, "state"))
            {
                if (!jread_str(&c, tmp.state, sizeof(tmp.state)) || !valid_state_word(tmp.state)) { bad = 1; break; }
            }
            else if (!strcmp(key, "has_updates")) { if (!jread_bool(&c, &tmp.has_updates)) { bad = 1; break; } }
            else if (!strcmp(key, "restart_required")) { if (!jread_bool(&c, &tmp.restart_required)) { bad = 1; break; } }
            else if (!strcmp(key, "ready_to_install")) { if (!jread_bool(&c, &tmp.ready_to_install)) { bad = 1; break; } }
            else if (!strcmp(key, "install_mode"))
            {
                if (!jread_str(&c, tmp.install_mode, sizeof(tmp.install_mode)) || !valid_install_mode(tmp.install_mode)) { bad = 1; break; }
            }
            else if (!strcmp(key, "progress_percent"))
            {
                uint64_t v = 0;
                if (!jread_uint64(&c, &v) || v > 100) { bad = 1; break; }
                tmp.progress_percent = (uint32_t)v;
            }
            else if (!strcmp(key, "downloaded_bytes")) { if (!jread_uint64(&c, &tmp.downloaded_bytes)) { bad = 1; break; } }
            else if (!strcmp(key, "total_bytes")) { if (!jread_uint64(&c, &tmp.total_bytes)) { bad = 1; break; } }
            else if (!strcmp(key, "installed_size")) { if (!jread_uint64(&c, &tmp.installed_size)) { bad = 1; break; } }
            else if (!strcmp(key, "current_item")) { if (!jread_str(&c, tmp.current_item, sizeof(tmp.current_item))) { bad = 1; break; } }
            else if (!strcmp(key, "error_code")) { if (!jread_str(&c, tmp.error_code, sizeof(tmp.error_code))) { bad = 1; break; } }
            else if (!strcmp(key, "error_detail")) { if (!jread_str(&c, tmp.error_detail, sizeof(tmp.error_detail))) { bad = 1; break; } }
            else if (!strcmp(key, "step")) { if (!jread_str(&c, tmp.step, sizeof(tmp.step))) { bad = 1; break; } }
            else if (!strcmp(key, "updates"))
            {
                if (!jmatch(&c, '[')) { bad = 1; break; }
                if (!jmatch(&c, ']'))
                {
                    for (;;)
                    {
                        struct update_item u;
                        memset(&u, 0, sizeof(u));
                        safe_copy(u.state, sizeof(u.state), "due");
                        if (!jmatch(&c, '{')) { bad = 1; break; }
                        if (!jmatch(&c, '}'))
                        {
                            for (;;)
                            {
                                char uk[32];
                                if (!jread_str(&c, uk, sizeof(uk)) || !jmatch(&c, ':')) { bad = 1; break; }
                                if (!strcmp(uk, "name")) { if (!jread_str(&c, u.name, sizeof(u.name))) { bad = 1; break; } }
                                else if (!strcmp(uk, "cur")) { if (!jread_str(&c, u.current_version, sizeof(u.current_version))) { bad = 1; break; } }
                                else if (!strcmp(uk, "new")) { if (!jread_str(&c, u.new_version, sizeof(u.new_version))) { bad = 1; break; } }
                                else if (!strcmp(uk, "size")) { if (!jread_uint64(&c, &u.size_bytes)) { bad = 1; break; } }
                                else if (!strcmp(uk, "summary")) { if (!jread_str(&c, u.summary, sizeof(u.summary))) { bad = 1; break; } }
                                else if (!strcmp(uk, "notes")) { if (!jread_str(&c, u.notes, sizeof(u.notes))) { bad = 1; break; } }
                                else if (!strcmp(uk, "state"))
                                {
                                    if (!jread_str(&c, u.state, sizeof(u.state)) || !valid_item_state(u.state)) { bad = 1; break; }
                                }
                                else if (!jskip_val(&c, 2)) { bad = 1; break; }
                                if (jmatch(&c, '}')) break;
                                if (!jmatch(&c, ',')) { bad = 1; break; }
                            }
                        }
                        if (bad) break;
                        if (tmp.update_count < MAX_UPDATES)
                        {
                            sanitize_one_line(u.summary, sizeof(u.summary), u.summary);
                            tmp.updates[tmp.update_count++] = u;
                        }
                        if (jmatch(&c, ']')) break;
                        if (!jmatch(&c, ',')) { bad = 1; break; }
                    }
                }
                if (bad) break;
            }
            else if (!jskip_val(&c, 1)) { bad = 1; break; }
            if (jmatch(&c, '}')) break;
            if (!jmatch(&c, ',')) { bad = 1; break; }
        }
    }
    free(buf);
    if (bad)
    {
        logf_("untrusted or corrupt state file ignored; resetting to safe defaults");
        return;
    }
    /* Transient in-flight states from a killed daemon must not look stuck. */
    if (!strcmp(tmp.state, "checking") || !strcmp(tmp.state, "downloading"))
        safe_copy(tmp.state, sizeof(tmp.state), tmp.ready_to_install ? "ready" : (tmp.has_updates ? "available" : "idle"));
    g_st = tmp;
}

static void save_history(void)
{
    char path[PATH_MAX], *buf = NULL;
    size_t sz = 0;
    FILE *f = open_memstream(&buf, &sz);
    if (!f) return;
    fputs("[\n", f);
    for (uint32_t i = 0; i < g_hist_count; i++)
    {
        const struct hist_item *h = &g_hist[i];
        fprintf(f, "  {\"ts\":%lld,\"name\":", (long long)h->ts);
        json_write_str(f, h->name);
        fputs(",\"ver\":", f); json_write_str(f, h->version);
        fputs(",\"action\":", f); json_write_str(f, h->action);
        fputs(",\"result\":", f); json_write_str(f, h->result);
        fprintf(f, "}%s\n", (i + 1 < g_hist_count) ? "," : "");
    }
    fputs("]\n", f);
    fclose(f);
    if (!buf) return;
    path_join(path, sizeof(path), g_state_dir, "history");
    atomic_write_file(path, buf, sz, 0600);
    free(buf);
}

static void load_history(void)
{
    char path[PATH_MAX], *buf = NULL;
    size_t len = 0;
    struct jcur c;
    int bad = 0;
    g_hist_count = 0;
    path_join(path, sizeof(path), g_state_dir, "history");
    if (read_trusted_file(path, &buf, &len) != 0) return;
    c.p = buf;
    c.end = buf + len;
    if (!jmatch(&c, '[')) { free(buf); return; }
    if (!jmatch(&c, ']'))
    {
        for (;;)
        {
            struct hist_item h;
            memset(&h, 0, sizeof(h));
            if (!jmatch(&c, '{')) { bad = 1; break; }
            if (!jmatch(&c, '}'))
            {
                for (;;)
                {
                    char k[32];
                    if (!jread_str(&c, k, sizeof(k)) || !jmatch(&c, ':')) { bad = 1; break; }
                    if (!strcmp(k, "ts")) { if (!jread_int64(&c, &h.ts) || h.ts < 0) { bad = 1; break; } }
                    else if (!strcmp(k, "name")) { if (!jread_str(&c, h.name, sizeof(h.name))) { bad = 1; break; } }
                    else if (!strcmp(k, "ver")) { if (!jread_str(&c, h.version, sizeof(h.version))) { bad = 1; break; } }
                    else if (!strcmp(k, "action")) { if (!jread_str(&c, h.action, sizeof(h.action))) { bad = 1; break; } }
                    else if (!strcmp(k, "result")) { if (!jread_str(&c, h.result, sizeof(h.result))) { bad = 1; break; } }
                    else if (!jskip_val(&c, 2)) { bad = 1; break; }
                    if (jmatch(&c, '}')) break;
                    if (!jmatch(&c, ',')) { bad = 1; break; }
                }
            }
            if (bad) break;
            if (g_hist_count < MAX_HISTORY) g_hist[g_hist_count++] = h;
            if (jmatch(&c, ']')) break;
            if (!jmatch(&c, ',')) { bad = 1; break; }
        }
    }
    free(buf);
    if (bad) g_hist_count = 0;
}

static void add_history(const char *name, const char *ver, const char *action, const char *result)
{
    /* C8: Keep at most one "check" entry in history so checks never push real installs/rollbacks out. */
    if (!strcmp(action, "check"))
    {
        for (uint32_t i = 0; i < g_hist_count; i++)
        {
            if (!strcmp(g_hist[i].action, "check"))
            {
                if (i > 0)
                    memmove(&g_hist[1], &g_hist[0], i * sizeof(g_hist[0]));
                g_hist[0].ts = now_unix();
                safe_copy(g_hist[0].name, sizeof(g_hist[0].name), name);
                safe_copy(g_hist[0].version, sizeof(g_hist[0].version), ver);
                safe_copy(g_hist[0].action, sizeof(g_hist[0].action), action);
                safe_copy(g_hist[0].result, sizeof(g_hist[0].result), result);
                save_history();
                return;
            }
        }
    }
    uint32_t keep = (g_hist_count < MAX_HISTORY) ? g_hist_count : (MAX_HISTORY - 1);
    if (keep > 0)
        memmove(&g_hist[1], &g_hist[0], keep * sizeof(g_hist[0]));
    g_hist[0].ts = now_unix();
    safe_copy(g_hist[0].name, sizeof(g_hist[0].name), name);
    safe_copy(g_hist[0].version, sizeof(g_hist[0].version), ver);
    safe_copy(g_hist[0].action, sizeof(g_hist[0].action), action);
    safe_copy(g_hist[0].result, sizeof(g_hist[0].result), result);
    g_hist_count = keep + 1;
    save_history();
}

/* ------------------------------------------------------------------ D-Bus signal */

static void emit_changed(int force)
{
    int64_t ms = now_mono_ms();
    if (!g_bus) return;
    if (!force && ms - g_last_changed_ms < PROG_RATE_MS) return;
    g_last_changed_ms = ms;
    sd_bus_emit_signal(g_bus, OBJ_PATH, IFACE, "Changed", "");
}

/* ------------------------------------------------------------------ symlink helper */

static int our_sysupd_present(void)
{
    char target[PATH_MAX];
    ssize_t n = readlink(g_sysupd_link, target, sizeof(target) - 1);
    if (n < 0) return 0;
    target[n] = 0;
    return !strcmp(target, g_stage_target);
}

static int foreign_sysupd_present(void)
{
    struct stat st;
    if (lstat(g_sysupd_link, &st) != 0) return 0;
    return !our_sysupd_present();
}

static int create_our_sysupd(void)
{
    char dir[PATH_MAX];
    safe_copy(dir, sizeof(dir), g_stage_target);
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) return -1;
    if (foreign_sysupd_present()) return -2;
    if (our_sysupd_present()) return 0;
    if (symlink(g_stage_target, g_sysupd_link) != 0) return -1;
    safe_copy(dir, sizeof(dir), g_sysupd_link);
    {
        char *slash = strrchr(dir, '/');
        int fd;
        if (slash) slash[slash == dir ? 1 : 0] = 0;
        fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd >= 0) { fsync(fd); close(fd); }
    }
    return 0;
}

static void remove_our_sysupd(void)
{
    if (our_sysupd_present())
        unlink(g_sysupd_link);
}

/* ------------------------------------------------------------------ caller checks */

static int uid_in_admin_group(uid_t uid)
{
    struct passwd *pw;
    struct group *gr;
    if (uid == 0) return 1;
    pw = getpwuid(uid);
    if (!pw) return 0;
    if (g_test_mode && g_admin_members[0])
    {
        char copy[256], *tok, *save = NULL;
        safe_copy(copy, sizeof(copy), g_admin_members);
        for (tok = strtok_r(copy, ",", &save); tok; tok = strtok_r(NULL, ",", &save))
            if (!strcmp(tok, pw->pw_name)) return 1;
        return 0;
    }
    gr = getgrnam(g_admin_group);
    if (!gr) return 0;
    if (pw->pw_gid == gr->gr_gid) return 1;
    for (char **m = gr->gr_mem; m && *m; m++)
        if (!strcmp(*m, pw->pw_name)) return 1;
    return 0;
}

struct auth_req
{
    sd_bus_message *msg;
    int is_status;
    uint32_t mode, day, hour;
    int interactive;
    uid_t uid;
    int need_admin;
};

static int reply_status(sd_bus_message *msg, int can_configure)
{
    sd_bus_message *reply = NULL;
    int r;
    int64_t now = now_unix();
    /* C12: Count staleness from the last good check, including when no good check has ever happened. */
    int index_stale = (g_st.last_check == 0) || (now > g_st.last_check + STALE_SECONDS);
    int can_cancel = (g_job != JOB_NONE) || (g_st.restart_required && our_sysupd_present());

    r = sd_bus_message_new_method_return(msg, &reply);
    if (r < 0) return r;
    r = sd_bus_message_open_container(reply, 'a', "{sv}");
    if (r < 0) goto out;

#define ADD_U(k, v) do { uint32_t _v = (v); sd_bus_message_append(reply, "{sv}", (k), "u", _v); } while (0)
#define ADD_B(k, v) do { int _v = (v) ? 1 : 0; sd_bus_message_append(reply, "{sv}", (k), "b", _v); } while (0)
#define ADD_X(k, v) do { int64_t _v = (v); sd_bus_message_append(reply, "{sv}", (k), "x", _v); } while (0)
#define ADD_T(k, v) do { uint64_t _v = (v); sd_bus_message_append(reply, "{sv}", (k), "t", _v); } while (0)
#define ADD_S(k, v) do { const char *_v = (v) ? (v) : ""; sd_bus_message_append(reply, "{sv}", (k), "s", _v); } while (0)

    ADD_U("mode", g_st.mode);
    ADD_U("day", g_st.day);
    ADD_U("hour", g_st.hour);
    ADD_B("can_configure", can_configure);
    ADD_X("last_check", g_st.last_check);
    ADD_S("state", g_st.state);
    ADD_B("has_updates", g_st.has_updates);
    ADD_B("index_stale", index_stale);
    ADD_B("restart_required", g_st.restart_required);
    ADD_B("ready_to_install", g_st.ready_to_install);
    ADD_S("install_mode", g_st.install_mode);
    ADD_B("can_cancel", can_cancel);
    ADD_U("progress_percent", g_st.progress_percent);
    ADD_T("downloaded_bytes", g_st.downloaded_bytes);
    ADD_T("total_bytes", g_st.total_bytes);
    ADD_S("current_item", g_st.current_item);
    ADD_S("error_code", g_st.error_code);
    ADD_S("error_detail", g_st.error_detail);

#undef ADD_U
#undef ADD_B
#undef ADD_X
#undef ADD_T
#undef ADD_S

    sd_bus_message_open_container(reply, 'e', "sv");
    sd_bus_message_append_basic(reply, 's', "updates");
    sd_bus_message_open_container(reply, 'v', "a(ssstsss)");
    sd_bus_message_open_container(reply, 'a', "(ssstsss)");
    for (uint32_t i = 0; i < g_st.update_count && i < MAX_UPDATES; i++)
    {
        const struct update_item *u = &g_st.updates[i];
        sd_bus_message_append(reply, "(ssstsss)", u->name, u->current_version, u->new_version,
                              u->size_bytes, u->summary, u->notes, u->state);
    }
    sd_bus_message_close_container(reply);
    sd_bus_message_close_container(reply);
    sd_bus_message_close_container(reply);

    sd_bus_message_open_container(reply, 'e', "sv");
    sd_bus_message_append_basic(reply, 's', "history");
    sd_bus_message_open_container(reply, 'v', "a(xssss)");
    sd_bus_message_open_container(reply, 'a', "(xssss)");
    for (uint32_t i = 0; i < g_hist_count && i < MAX_HISTORY; i++)
    {
        const struct hist_item *h = &g_hist[i];
        sd_bus_message_append(reply, "(xssss)", h->ts, h->name, h->version, h->action, h->result);
    }
    sd_bus_message_close_container(reply);
    sd_bus_message_close_container(reply);
    sd_bus_message_close_container(reply);

    sd_bus_message_close_container(reply);
    r = sd_bus_send(g_bus, reply, NULL);
out:
    sd_bus_message_unref(reply);
    return r;
}

static int get_sender_uid_pid(sd_bus_message *msg, uid_t *out_uid, pid_t *out_pid)
{
    sd_bus_creds *creds = NULL;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    const char *sender = sd_bus_message_get_sender(msg);
    uint64_t mask = SD_BUS_CREDS_UID | (out_pid ? SD_BUS_CREDS_PID : 0);
    int r;

    if (!sender) return -EINVAL;
    r = sd_bus_query_sender_creds(msg, mask, &creds);
    if (r >= 0 && creds)
    {
        uid_t u = (uid_t)-1;
        pid_t p = 0;
        int ok = (sd_bus_creds_get_uid(creds, &u) >= 0);
        if (ok && out_pid) ok = (sd_bus_creds_get_pid(creds, &p) >= 0);
        sd_bus_creds_unref(creds);
        creds = NULL;
        if (ok)
        {
            if (out_uid) *out_uid = u;
            if (out_pid) *out_pid = p;
            return 0;
        }
    }
    if (creds) sd_bus_creds_unref(creds);

    /* Fallback for private dbus-daemon connections where credentials aren't pre-populated */
    {
        uint32_t u32 = 0;
        r = sd_bus_call_method(g_bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                               "org.freedesktop.DBus", "GetConnectionUnixUser",
                               &err, &reply, "s", sender);
        sd_bus_error_free(&err);
        if (r < 0) return r;
        r = sd_bus_message_read(reply, "u", &u32);
        sd_bus_message_unref(reply);
        reply = NULL;
        if (r < 0) return r;
        if (out_uid) *out_uid = (uid_t)u32;
    }
    if (out_pid)
    {
        uint32_t p32 = 0;
        r = sd_bus_call_method(g_bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                               "org.freedesktop.DBus", "GetConnectionUnixProcessID",
                               &err, &reply, "s", sender);
        sd_bus_error_free(&err);
        if (r < 0) return r;
        r = sd_bus_message_read(reply, "u", &p32);
        sd_bus_message_unref(reply);
        if (r < 0) return r;
        *out_pid = (pid_t)p32;
    }
    return 0;
}

static int check_session_for_pid(pid_t pid, uid_t expected_uid, int verify_uid)
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    const char *sess_path = NULL;
    char *cls = NULL;
    int active = 0, remote = 1, r;

    r = sd_bus_call_method(g_bus, LOGIN_DEST, LOGIN_PATH, LOGIN_IFACE, "GetSessionByPID",
                           &err, &reply, "u", (uint32_t)pid);
    if (r < 0)
    {
        sd_bus_error_free(&err);
        return 0;
    }
    r = sd_bus_message_read(reply, "o", &sess_path);
    if (r >= 0 && sess_path)
    {
        char copy[256];
        safe_copy(copy, sizeof(copy), sess_path);
        sd_bus_message_unref(reply);
        reply = NULL;
        r = sd_bus_get_property_trivial(g_bus, LOGIN_DEST, copy, "org.freedesktop.login1.Session",
                                        "Active", &err, 'b', &active);
        sd_bus_error_free(&err);
        if (r < 0 || !active) return 0;
        r = sd_bus_get_property_trivial(g_bus, LOGIN_DEST, copy, "org.freedesktop.login1.Session",
                                        "Remote", &err, 'b', &remote);
        sd_bus_error_free(&err);
        if (r < 0 || remote) return 0;
        /* Only sessions of class "user" (never a greeter, a lock screen or a manager). What cannot be read is no yes. */
        r = sd_bus_get_property_string(g_bus, LOGIN_DEST, copy, "org.freedesktop.login1.Session",
                                       "Class", &err, &cls);
        sd_bus_error_free(&err);
        if (r < 0 || !cls) return 0;
        r = strcmp(cls, "user");
        free(cls);
        if (r) return 0;
        /* C9: Compare session's User UID with caller UID to defend against PID reuse. */
        if (verify_uid)
        {
            uint32_t suid = (uint32_t)-1;
            const char *upath = NULL;
            int ok;

            r = sd_bus_get_property(g_bus, LOGIN_DEST, copy, "org.freedesktop.login1.Session",
                                    "User", &err, &reply, "(uo)");
            sd_bus_error_free(&err);
            if (r < 0 || !reply) return 0;
            ok = (sd_bus_message_read(reply, "(uo)", &suid, &upath) >= 0 && (uid_t)suid == expected_uid);
            sd_bus_message_unref(reply);
            if (!ok) return 0;
        }
        return 1;
    }
    sd_bus_message_unref(reply);
    return 0;
}

static int caller_is_active_local_session(sd_bus_message *msg, uid_t *out_uid)
{
    uid_t uid = (uid_t)-1;
    pid_t pid = 0;

    if (get_sender_uid_pid(msg, &uid, &pid) < 0 || pid <= 0)
        return 0;
    if (out_uid) *out_uid = uid;
    if (uid == 0 && !g_test_mode) return 1;
    return check_session_for_pid(pid, uid, 1);
}

static int parse_polkit_reply(sd_bus_message *reply, int *out_auth, int *out_chal, int *out_dismissed)
{
    int r;
    *out_auth = 0;
    *out_chal = 0;
    *out_dismissed = 0;
    if (sd_bus_message_is_method_error(reply, NULL))
        return -1;
    r = sd_bus_message_enter_container(reply, 'r', "bba{ss}");
    if (r < 0) return r;
    r = sd_bus_message_read(reply, "bb", out_auth, out_chal);
    if (r < 0) return r;
    r = sd_bus_message_enter_container(reply, 'a', "{ss}");
    if (r < 0) return r;
    while ((r = sd_bus_message_enter_container(reply, 'e', "ss")) > 0)
    {
        const char *k = NULL, *v = NULL;
        if (sd_bus_message_read(reply, "ss", &k, &v) >= 0 && k && v)
        {
            if (!strcmp(k, "polkit.dismissed") && !strcmp(v, "true"))
                *out_dismissed = 1;
        }
        sd_bus_message_exit_container(reply);
    }
    sd_bus_message_exit_container(reply);
    sd_bus_message_exit_container(reply);
    return 0;
}

static int polkit_cb(sd_bus_message *reply, void *userdata, sd_bus_error *ret_error)
{
    struct auth_req *req = userdata;
    int auth = 0, chal = 0, dismissed = 0;

    (void)ret_error;
    g_pending_polkit--;
    touch_activity();

    if (parse_polkit_reply(reply, &auth, &chal, &dismissed) < 0)
    {
        auth = 0;
        chal = 0;
        dismissed = 0;
    }

    if (req->is_status)
    {
        g_pending_status--;
        int can_cfg = auth || (chal && uid_in_admin_group(req->uid));
        reply_status(req->msg, can_cfg);
    }
    else
    {
        g_pending_set_settings = 0;
        if (!auth)
        {
            sd_bus_error err = SD_BUS_ERROR_NULL;
            sd_bus_error_set_const(&err,
                                   dismissed ? IFACE ".Error.Cancelled" : IFACE ".Error.NotAuthorized",
                                   dismissed ? "Authentication was cancelled."
                                             : "Administrator permission is required to change Automatic Updates settings.");
            sd_bus_reply_method_error(req->msg, &err);
            sd_bus_error_free(&err);
        }
        else if (!caller_is_active_local_session(req->msg, NULL))
        {
            /* C9: Re-verify active local user session and UID AFTER polkit returns. */
            sd_bus_error err = SD_BUS_ERROR_NULL;
            sd_bus_error_set_const(&err, IFACE ".Error.NotAuthorized",
                                   "Session is no longer active and local.");
            sd_bus_reply_method_error(req->msg, &err);
            sd_bus_error_free(&err);
        }
        else
        {
            int changed = (g_st.mode != req->mode || g_st.day != req->day || g_st.hour != req->hour);
            g_st.mode = req->mode;
            g_st.day = req->day;
            g_st.hour = req->hour;
            if (save_settings() != 0)
            {
                sd_bus_error err = SD_BUS_ERROR_NULL;
                sd_bus_error_set_const(&err, IFACE ".Error.Failed", "Could not save update settings.");
                sd_bus_reply_method_error(req->msg, &err);
                sd_bus_error_free(&err);
            }
            else
            {
                sd_bus_reply_method_return(req->msg, "");
                if (changed) emit_changed(1);
            }
        }
    }
    sd_bus_message_unref(req->msg);
    free(req);
    return 0;
}

static int start_polkit_check(sd_bus_message *msg, struct auth_req *req, int interactive, uint64_t timeout_us)
{
    sd_bus_message *call = NULL;
    const char *sender = sd_bus_message_get_sender(msg);
    int r;

    if (!sender) return -EINVAL;
    r = sd_bus_message_new_method_call(g_bus, &call, POLKIT_DEST, POLKIT_PATH, POLKIT_IFACE,
                                       "CheckAuthorization");
    if (r < 0) return r;
    r = sd_bus_message_open_container(call, 'r', "sa{sv}");
    if (r < 0) goto err;
    r = sd_bus_message_append_basic(call, 's', "system-bus-name");
    if (r < 0) goto err;
    r = sd_bus_message_open_container(call, 'a', "{sv}");
    if (r < 0) goto err;
    r = sd_bus_message_append(call, "{sv}", "name", "s", sender);
    if (r < 0) goto err;
    r = sd_bus_message_close_container(call);
    if (r < 0) goto err;
    r = sd_bus_message_close_container(call);
    if (r < 0) goto err;
    r = sd_bus_message_append(call, "sa{ss}us", POLKIT_ACTION, 0, interactive ? 1u : 0u, "");
    if (r < 0) goto err;

    g_pending_polkit++;
    r = sd_bus_call_async(g_bus, NULL, call, polkit_cb, req, timeout_us);
    sd_bus_message_unref(call);
    if (r < 0) g_pending_polkit--;
    return r;
err:
    sd_bus_message_unref(call);
    return r;
}

/* ------------------------------------------------------------------ power/network helpers */

static int check_battery_ok(void)
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    int on_battery = 0;
    double pct = 100.0;

    if (!g_bus) return 1;
    /* C11: OnBattery is on /org/freedesktop/UPower (matching src/dlls/wexhost/unixlib.c:713). */
    if (sd_bus_get_property_trivial(g_bus, UPOWER_DEST, UPOWER_ROOT, UPOWER_IFACE,
                                    "OnBattery", &err, 'b', &on_battery) < 0)
    {
        sd_bus_error_free(&err);
        return 1; /* desktop without battery / UPower absent */
    }
    if (!on_battery) return 1;
    if (sd_bus_get_property_trivial(g_bus, UPOWER_DEST, UPOWER_DISP, UPOWER_DEV_IF,
                                    "Percentage", &err, 'd', &pct) < 0)
    {
        sd_bus_error_free(&err);
        return 1;
    }
    return pct >= 30.0;
}

static int check_network_unmetered(void)
{
    sd_bus_error err = SD_BUS_ERROR_NULL;
    uint32_t metered = 0;

    if (!g_bus) return 1;
    if (sd_bus_get_property_trivial(g_bus, NM_DEST, NM_PATH, NM_IFACE,
                                    "Metered", &err, 'u', &metered) < 0)
    {
        sd_bus_error_free(&err);
        return 1;
    }
    /* NM_METERED_YES = 1, NM_METERED_GUESS_YES = 3 */
    return !(metered == 1 || metered == 3);
}

static int check_disk_space_ok(uint64_t dl_bytes, uint64_t inst_bytes)
{
    struct statvfs vfs;
    /* C12: Installed-Size + copy size, falling back to 4x download size. */
    uint64_t required = (inst_bytes > 0) ? (inst_bytes + dl_bytes) : (dl_bytes * 4);
    if (g_force_skip_space || required == 0) return 1;
    if (statvfs(g_state_dir, &vfs) != 0) return 0;
    uint64_t avail = (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
    return avail >= required;
}

/* ------------------------------------------------------------------ child process */

static void cleanup_child(void)
{
    if (g_io_src) { sd_event_source_unref(g_io_src); g_io_src = NULL; }
    if (g_err_io_src) { sd_event_source_unref(g_err_io_src); g_err_io_src = NULL; }
    if (g_child_src) { sd_event_source_unref(g_child_src); g_child_src = NULL; }
    if (g_timeout_src) { sd_event_source_unref(g_timeout_src); g_timeout_src = NULL; }
    if (g_kill_src) { sd_event_source_unref(g_kill_src); g_kill_src = NULL; }
    if (g_child_fd >= 0) { close(g_child_fd); g_child_fd = -1; }
    if (g_child_err_fd >= 0) { close(g_child_err_fd); g_child_err_fd = -1; }
    g_child_pid = -1;
    g_job = JOB_NONE;
    g_child_len = 0;
    g_child_err_len = 0;
    g_child_cancelled = 0;
    g_child_timed_out = 0;
}

static void classify_error(const char *output, char *code, size_t code_sz, char *detail, size_t det_sz)
{
    safe_copy(detail, det_sz, "");
    if (!output) { safe_copy(code, code_sz, "internal"); return; }
    if (strstr(output, "another run of wex-update-apt") || strstr(output, "Could not get lock"))
        safe_copy(code, code_sz, "apt_locked");
    else if (strstr(output, "signature rejected") || strstr(output, "NO_PUBKEY") || strstr(output, "BADSIG"))
        safe_copy(code, code_sz, "bad_signature");
    else if (strstr(output, "hash mismatch") || strstr(output, "Hash Sum mismatch"))
        safe_copy(code, code_sz, "hash_mismatch");
    else if (strstr(output, "expired"))
        safe_copy(code, code_sz, "expired_index");
    else if (strstr(output, "No space left") || strstr(output, "not have enough free space"))
        safe_copy(code, code_sz, "disk_full");
    else if (strstr(output, "Temporary failure resolving") || strstr(output, "Could not resolve") ||
             strstr(output, "Failed to fetch") || strstr(output, "Connection refused"))
        safe_copy(code, code_sz, "no_network");
    else if (strstr(output, "Debian's lists are the ones of the last time"))
        safe_copy(code, code_sz, "debian_mirror");
    else
        safe_copy(code, code_sz, "internal");

    const char *e = strstr(output, "ERROR:");
    if (e) sanitize_one_line(detail, det_sz, e + 6);
}

static int parse_list_json(const char *text)
{
    struct jcur c;
    char state[32] = "", reason[256] = "";
    struct update_item items[MAX_UPDATES];
    uint64_t inst_total = 0;
    uint32_t count = 0;

    c.p = text;
    c.end = text + strlen(text);
    while (c.p < c.end && *c.p != '{') c.p++;
    if (!jmatch(&c, '{')) return 0;
    if (!jmatch(&c, '}'))
    {
        for (;;)
        {
            char k[32];
            if (!jread_str(&c, k, sizeof(k)) || !jmatch(&c, ':')) return 0;
            if (!strcmp(k, "state")) { if (!jread_str(&c, state, sizeof(state))) return 0; }
            else if (!strcmp(k, "reason")) { if (!jread_str(&c, reason, sizeof(reason))) return 0; }
            else if (!strcmp(k, "packages"))
            {
                if (!jmatch(&c, '[')) return 0;
                if (!jmatch(&c, ']'))
                {
                    for (;;)
                    {
                        struct update_item u;
                        uint64_t u_inst = 0;
                        memset(&u, 0, sizeof(u));
                        safe_copy(u.state, sizeof(u.state), !strcmp(state, "later") ? "later" : (!strcmp(state, "held-back") ? "held-back" : "due"));
                        if (!jmatch(&c, '{')) return 0;
                        if (!jmatch(&c, '}'))
                        {
                            for (;;)
                            {
                                char pk[32];
                                if (!jread_str(&c, pk, sizeof(pk)) || !jmatch(&c, ':')) return 0;
                                if (!strcmp(pk, "package")) { if (!jread_str(&c, u.name, sizeof(u.name))) return 0; }
                                else if (!strcmp(pk, "installed")) { if (!jread_str(&c, u.current_version, sizeof(u.current_version))) return 0; }
                                else if (!strcmp(pk, "candidate")) { if (!jread_str(&c, u.new_version, sizeof(u.new_version))) return 0; }
                                else if (!strcmp(pk, "size")) { if (!jread_uint64(&c, &u.size_bytes)) return 0; }
                                else if (!strcmp(pk, "installed_size")) { if (!jread_uint64(&c, &u_inst)) return 0; }
                                else if (!strcmp(pk, "summary")) { if (!jread_str(&c, u.summary, sizeof(u.summary))) return 0; }
                                else if (!strcmp(pk, "notes")) { if (!jread_str(&c, u.notes, sizeof(u.notes))) return 0; }
                                else if (!strcmp(pk, "state")) { if (!jread_str(&c, u.state, sizeof(u.state))) return 0; }
                                else if (!jskip_val(&c, 2)) return 0;
                                if (jmatch(&c, '}')) break;
                                if (!jmatch(&c, ',')) return 0;
                            }
                        }
                        if (count < MAX_UPDATES)
                        {
                            sanitize_one_line(u.summary, sizeof(u.summary), u.summary);
                            items[count++] = u;
                            inst_total += u_inst;
                        }
                        if (jmatch(&c, ']')) break;
                        if (!jmatch(&c, ',')) return 0;
                    }
                }
            }
            else if (!jskip_val(&c, 1)) return 0;
            if (jmatch(&c, '}')) break;
            if (!jmatch(&c, ',')) return 0;
        }
    }

    /* C12: clear stale ready_to_install when the offered version list changes. */
    int same_set = (count == g_st.update_count);
    if (same_set)
    {
        for (uint32_t i = 0; i < count; i++)
            if (strcmp(items[i].name, g_st.updates[i].name) ||
                strcmp(items[i].new_version, g_st.updates[i].new_version))
                { same_set = 0; break; }
    }
    if (!same_set)
        g_st.ready_to_install = 0;

    g_st.update_count = count;
    g_st.total_bytes = 0;
    g_st.installed_size = inst_total;
    for (uint32_t i = 0; i < count; i++)
    {
        g_st.updates[i] = items[i];
        g_st.total_bytes += items[i].size_bytes;
    }
    if (!strcmp(state, "held-back"))
    {
        g_st.has_updates = (count > 0);
        g_st.ready_to_install = 0;
        safe_copy(g_st.error_code, sizeof(g_st.error_code), "held_back");
        sanitize_one_line(g_st.error_detail, sizeof(g_st.error_detail), reason);
        safe_copy(g_st.state, sizeof(g_st.state), "error");
    }
    else if (count > 0 && strcmp(state, "none") != 0)
    {
        g_st.has_updates = 1;
        safe_copy(g_st.state, sizeof(g_st.state), "available");
    }
    else
    {
        g_st.has_updates = 0;
        g_st.ready_to_install = 0;
        safe_copy(g_st.state, sizeof(g_st.state), "no_updates");
    }
    return 1;
}

static int start_child(enum job_kind kind, const char *arg);

/* The answer of InstallAtRestart. The window restarts the computer when it has it, so it comes when everything is on the disk. */
static void answer_install(const char *error, const char *text)
{
    sd_bus_message *msg = g_install_msg;

    if (!msg) return;
    g_install_msg = NULL;
    if (error)
    {
        sd_bus_error err = SD_BUS_ERROR_NULL;
        sd_bus_error_set_const(&err, error, text);
        sd_bus_reply_method_error(msg, &err);
        sd_bus_error_free(&err);
    }
    else sd_bus_reply_method_return(msg, "");
    sd_bus_message_unref(msg);
}

static void mark_items(const char *state)
{
    for (uint32_t i = 0; i < g_st.update_count; i++)
        safe_copy(g_st.updates[i].state, sizeof(g_st.updates[i].state), state);
}

/* The state is written before the link: a link without it only costs a restart, the other way round nothing is installed. */
static int schedule_install(void)
{
    g_st.restart_required = 1;
    g_st.error_code[0] = 0;
    g_st.error_detail[0] = 0;
    safe_copy(g_st.state, sizeof(g_st.state), "waiting_restart");
    safe_copy(g_st.step, sizeof(g_st.step), "staged");
    if (save_state() == 0 && create_our_sysupd() == 0) return 1;
    remove_our_sysupd();
    return 0;
}

static void install_failed(const char *output)
{
    g_st.restart_required = 0;
    g_st.ready_to_install = 0;
    g_st.install_mode[0] = 0;
    g_st.step[0] = 0;
    classify_error(output, g_st.error_code, sizeof(g_st.error_code), g_st.error_detail, sizeof(g_st.error_detail));
    if (output && strstr(output, "nothing to install any more"))
        safe_copy(g_st.error_code, sizeof(g_st.error_code), "update_changed");
    safe_copy(g_st.state, sizeof(g_st.state), "error");
    mark_items("failed");
}

static void parse_progress_line(const char *line)
{
    unsigned pct = 0;
    if (sscanf(line, "PROGRESS %u", &pct) == 1 && pct <= 100)
    {
        g_st.progress_percent = pct;
        if (g_st.total_bytes) g_st.downloaded_bytes = (g_st.total_bytes * pct) / 100;
        emit_changed(0);
        return;
    }
    const char *p = strstr(line, "ITEM ");
    if (p && p == line)
    {
        sanitize_one_line(g_st.current_item, sizeof(g_st.current_item), line + 5);
        emit_changed(0);
    }
}

static int on_child_err_io(sd_event_source *s, int fd, uint32_t revents, void *userdata)
{
    char tmp[4096];
    ssize_t n;
    (void)s; (void)revents; (void)userdata;
    while ((n = read(fd, tmp, sizeof(tmp) - 1)) > 0)
    {
        size_t copy = (size_t)n;
        if (g_child_err_len + copy >= sizeof(g_child_err_buf) - 1)
            copy = sizeof(g_child_err_buf) - 1 - g_child_err_len;
        if (copy > 0)
        {
            memcpy(g_child_err_buf + g_child_err_len, tmp, copy);
            g_child_err_len += copy;
            g_child_err_buf[g_child_err_len] = 0;
        }
    }
    if (n == 0 && g_err_io_src)
    {
        sd_event_source_unref(g_err_io_src);
        g_err_io_src = NULL;
    }
    return 0;
}

static int on_child_io(sd_event_source *s, int fd, uint32_t revents, void *userdata)
{
    char tmp[4096];
    ssize_t n;
    (void)s; (void)revents; (void)userdata;

    while ((n = read(fd, tmp, sizeof(tmp) - 1)) > 0)
    {
        tmp[n] = 0;
        /* S3: reset stall timeout on progress output during download. */
        if (g_job == JOB_DOWNLOAD && g_timeout_src)
        {
            sd_event_source_set_time_relative(g_timeout_src, (uint64_t)g_dl_timeout_s * 1000000ULL);
            sd_event_source_set_enabled(g_timeout_src, SD_EVENT_ONESHOT);
        }
        size_t copy = (size_t)n;
        if (g_child_len + copy >= sizeof(g_child_buf) - 1)
            copy = sizeof(g_child_buf) - 1 - g_child_len;
        if (copy > 0)
        {
            memcpy(g_child_buf + g_child_len, tmp, copy);
            g_child_len += copy;
            g_child_buf[g_child_len] = 0;
        }
        if (g_job == JOB_DOWNLOAD)
        {
            char *ls = tmp, *nl;
            while ((nl = strchr(ls, '\n')) != NULL)
            {
                *nl = 0;
                parse_progress_line(ls);
                ls = nl + 1;
            }
            if (*ls) parse_progress_line(ls);
        }
    }
    if (n == 0 && g_io_src)
    {
        sd_event_source_unref(g_io_src);
        g_io_src = NULL;
    }
    return 0;
}

static void signal_child(int sig)
{
    if (g_child_pid <= 0) return;
    if (kill(-g_child_pid, sig) < 0 && errno == ESRCH)
        kill(g_child_pid, sig);
}

static int on_kill_timer(sd_event_source *s, uint64_t usec, void *userdata)
{
    (void)s; (void)usec; (void)userdata;
    signal_child(SIGKILL);
    return 0;
}

static int on_child_timeout(sd_event_source *s, uint64_t usec, void *userdata)
{
    (void)s; (void)usec; (void)userdata;
    g_child_timed_out = 1;
    if (g_child_pid > 0)
    {
        signal_child(SIGTERM);
        sd_event_add_time_relative(g_event, &g_kill_src, CLOCK_MONOTONIC,
                                   (uint64_t)CANCEL_GRACE_S * 1000000ULL, 0,
                                   on_kill_timer, NULL);
    }
    return 0;
}

static int on_child_exit(sd_event_source *s, const siginfo_t *si, void *userdata)
{
    enum job_kind finished = g_job;
    int cancelled = g_child_cancelled;
    int timed_out = g_child_timed_out;
    int sched = g_scheduled_mode;
    int ok = (si->si_code == CLD_EXITED && si->si_status == 0);
    static char out_copy[MAX_CHILD_STDOUT];
    char err_copy[sizeof(g_child_err_buf)];

    (void)s; (void)userdata;
    touch_activity();
    if (g_child_fd >= 0) on_child_io(NULL, g_child_fd, EPOLLIN, NULL);
    if (g_child_err_fd >= 0) on_child_err_io(NULL, g_child_err_fd, EPOLLIN, NULL);
    safe_copy(out_copy, sizeof(out_copy), g_child_buf);
    safe_copy(err_copy, sizeof(err_copy), g_child_err_buf);
    cleanup_child();

    if (cancelled)
    {
        g_scheduled_mode = 0;
        safe_copy(g_st.error_code, sizeof(g_st.error_code), "cancelled");
        safe_copy(g_st.error_detail, sizeof(g_st.error_detail), "");
        safe_copy(g_st.state, sizeof(g_st.state),
                  g_st.ready_to_install ? "ready" : (g_st.has_updates ? "available" : "idle"));
        g_st.progress_percent = 0;
        g_st.downloaded_bytes = 0;
        g_st.current_item[0] = 0;
        if (g_install_msg) g_st.install_mode[0] = 0;
        save_state();
        emit_changed(1);
        answer_install(IFACE ".Error.Cancelled", "The installation was cancelled.");
        return 0;
    }

    /* InstallAtRestart: only a good new index can take the update away. Without a network, or when what answers is not our
     * server, it goes on with what was checked at the download. Refusing would gain nothing, because whoever can send a wrong
     * answer can also send none. */
    if (finished == JOB_RECHECK_FOR_INSTALL || finished == JOB_RELIST_FOR_INSTALL)
    {
        int listed = 0;
        if (ok && !timed_out && finished == JOB_RECHECK_FOR_INSTALL)
        {
            g_last_good_check_ms = now_mono_ms();
            g_st.last_check = g_st.last_release_ts = now_unix();
            if (start_child(JOB_RELIST_FOR_INSTALL, "list") == 0) return 0;
        }
        else if (ok && !timed_out) listed = parse_list_json(out_copy);
        if (listed && (!g_st.ready_to_install || !g_st.has_updates))
        {
            /* parse_list_json has already said what there is now: nothing, or another version that has to be downloaded */
            g_st.install_mode[0] = 0;
            safe_copy(g_st.error_code, sizeof(g_st.error_code), "update_changed");
            save_state();
            emit_changed(1);
            answer_install(IFACE ".Error.Failed", "This update is no longer offered. Check for updates again.");
            return 0;
        }
        safe_copy(g_st.state, sizeof(g_st.state), "ready");
        mark_items("ready");
        if (start_child(JOB_STAGE_FOR_INSTALL, "stage") == 0) return 0;
        install_failed(NULL);
        save_state();
        emit_changed(1);
        answer_install(IFACE ".Error.Failed", "The update could not be prepared.");
        return 0;
    }

    if (timed_out && finished == JOB_STAGE_FOR_INSTALL)
    {
        ok = 0;
        safe_copy(err_copy, sizeof(err_copy), "ERROR: The operation exceeded its time limit.");
    }
    else if (timed_out)
    {
        g_scheduled_mode = 0;
        safe_copy(g_st.error_code, sizeof(g_st.error_code), "internal");
        safe_copy(g_st.error_detail, sizeof(g_st.error_detail), "The operation exceeded its time limit.");
        safe_copy(g_st.state, sizeof(g_st.state), "error");
        save_state();
        emit_changed(1);
        return 0;
    }

    if (finished == JOB_CHECK)
    {
        if (ok)
        {
            g_last_good_check_ms = now_mono_ms();
            g_st.last_check = now_unix();
            g_st.last_release_ts = g_st.last_check;
            g_st.error_code[0] = 0;
            g_st.error_detail[0] = 0;
            if (strstr(err_copy, "Debian's lists are the ones of the last time") ||
                strstr(out_copy, "Debian's lists are the ones of the last time"))
                safe_copy(g_st.error_code, sizeof(g_st.error_code), "debian_mirror");
            save_state();
            if (start_child(JOB_LIST_AFTER_CHECK, "list") == 0)
            {
                emit_changed(1);
                return 0;
            }
            safe_copy(g_st.state, sizeof(g_st.state), "error");
            safe_copy(g_st.error_code, sizeof(g_st.error_code), "internal");
            g_scheduled_mode = 0;
        }
        else
        {
            g_scheduled_mode = 0;
            classify_error(err_copy[0] ? err_copy : out_copy, g_st.error_code, sizeof(g_st.error_code),
                           g_st.error_detail, sizeof(g_st.error_detail));
            safe_copy(g_st.state, sizeof(g_st.state), "error");
            add_history("Update check", "", "check", "failed");
        }
    }
    else if (finished == JOB_LIST_AFTER_CHECK)
    {
        if (ok && parse_list_json(out_copy))
        {
            add_history("Update check", "", "check", "ok");
            if (sched >= 2 && g_st.has_updates && !strcmp(g_st.state, "available"))
            {
                if (check_disk_space_ok(g_st.total_bytes, g_st.installed_size) &&
                    start_child(JOB_DOWNLOAD, "download") == 0)
                {
                    safe_copy(g_st.state, sizeof(g_st.state), "downloading");
                    save_state();
                    emit_changed(1);
                    return 0;
                }
            }
            g_scheduled_mode = 0;
        }
        else
        {
            g_scheduled_mode = 0;
            /* C12: never leave state stuck at "checking" when list fails to parse. */
            if (ok)
            {
                safe_copy(g_st.error_code, sizeof(g_st.error_code), "internal");
                safe_copy(g_st.error_detail, sizeof(g_st.error_detail), "Could not parse update list.");
            }
            else
            {
                classify_error(err_copy[0] ? err_copy : out_copy, g_st.error_code, sizeof(g_st.error_code),
                               g_st.error_detail, sizeof(g_st.error_detail));
            }
            safe_copy(g_st.state, sizeof(g_st.state), "error");
        }
    }
    else if (finished == JOB_DOWNLOAD)
    {
        if (ok)
        {
            g_st.current_item[0] = 0;
            /* C12: Download with nothing due must NEVER transition to "ready". */
            if (strstr(out_copy, "nothing to do") || !g_st.has_updates || g_st.update_count == 0)
            {
                g_scheduled_mode = 0;
                g_st.ready_to_install = 0;
                g_st.progress_percent = 0;
                g_st.downloaded_bytes = 0;
                safe_copy(g_st.state, sizeof(g_st.state), "no_updates");
                save_state();
                emit_changed(1);
                return 0;
            }
            g_st.progress_percent = 100;
            g_st.downloaded_bytes = g_st.total_bytes;
            if (start_child(JOB_VERIFY_AFTER_DL, "verify") == 0)
            {
                emit_changed(1);
                return 0;
            }
            g_scheduled_mode = 0;
        }
        else
        {
            g_scheduled_mode = 0;
            classify_error(err_copy[0] ? err_copy : out_copy, g_st.error_code, sizeof(g_st.error_code),
                           g_st.error_detail, sizeof(g_st.error_detail));
            safe_copy(g_st.state, sizeof(g_st.state), "error");
            for (uint32_t i = 0; i < g_st.update_count; i++)
                safe_copy(g_st.updates[i].state, sizeof(g_st.updates[i].state), "failed");
            g_st.current_item[0] = 0;
        }
    }
    else if (finished == JOB_VERIFY_AFTER_DL)
    {
        if (ok)
        {
            g_st.ready_to_install = 1;
            g_st.error_code[0] = 0;
            g_st.error_detail[0] = 0;
            safe_copy(g_st.state, sizeof(g_st.state), "ready");
            for (uint32_t i = 0; i < g_st.update_count; i++)
                if (!strcmp(g_st.updates[i].state, "due") || !strcmp(g_st.updates[i].state, "downloading"))
                    safe_copy(g_st.updates[i].state, sizeof(g_st.updates[i].state), "ready");
            if (sched == 3 && check_battery_ok() && !foreign_sysupd_present())
            {
                if (start_child(JOB_STAGE_FOR_INSTALL, "stage") == 0)
                {
                    safe_copy(g_st.install_mode, sizeof(g_st.install_mode), "restart");
                    emit_changed(1);
                    return 0;
                }
            }
            g_scheduled_mode = 0;
        }
        else
        {
            g_scheduled_mode = 0;
            g_st.ready_to_install = 0;
            classify_error(err_copy[0] ? err_copy : out_copy, g_st.error_code, sizeof(g_st.error_code),
                           g_st.error_detail, sizeof(g_st.error_detail));
            safe_copy(g_st.state, sizeof(g_st.state), "error");
        }
    }
    else if (finished == JOB_STAGE_FOR_INSTALL)
    {
        g_scheduled_mode = 0;
        if (ok && schedule_install())
        {
            emit_changed(1);
            answer_install(NULL, NULL);
            return 0;
        }
        install_failed(ok ? "ERROR: the update boot could not be prepared" : err_copy[0] ? err_copy : out_copy);
        save_state();
        emit_changed(1);
        answer_install(IFACE ".Error.Failed", "The update could not be prepared.");
        return 0;
    }

    save_state();
    emit_changed(1);
    return 0;
}

static int start_child(enum job_kind kind, const char *arg)
{
    int pfd[2], efd[2];
    pid_t pid;
    int timeout_s = (kind == JOB_DOWNLOAD) ? g_dl_timeout_s : (kind == JOB_RECHECK_FOR_INSTALL) ? RECHECK_TIMEOUT_S :
                    (kind == JOB_RELIST_FOR_INSTALL) ? RELIST_TIMEOUT_S : (kind == JOB_STAGE_FOR_INSTALL) ? STAGE_TIMEOUT_S : g_check_timeout_s;

    if (pipe2(pfd, O_CLOEXEC) != 0) return -1;
    if (pipe2(efd, O_CLOEXEC) != 0) { close(pfd[0]); close(pfd[1]); return -1; }
    fcntl(pfd[0], F_SETFL, O_NONBLOCK);
    fcntl(efd[0], F_SETFL, O_NONBLOCK);
    pid = fork();
    if (pid < 0)
    {
        close(pfd[0]); close(pfd[1]);
        close(efd[0]); close(efd[1]);
        return -1;
    }
    if (pid == 0)
    {
        int devnull;
        char *const envp[] = {
            (char *)"PATH=/usr/sbin:/usr/bin:/sbin:/bin",
            (char *)"LANG=C.UTF-8",
            (char *)"DEBIAN_FRONTEND=noninteractive",
            NULL
        };
        char *const argv[] = { (char *)g_apt_helper, (char *)arg, NULL };
        setpgid(0, 0);
        {
            sigset_t empty;
            sigemptyset(&empty);
            sigprocmask(SIG_SETMASK, &empty, NULL);
        }
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() == 1) _exit(127);
        devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) { dup2(devnull, 0); if (devnull > 2) close(devnull); }
        dup2(pfd[1], 1);
        dup2(efd[1], 2);
        close(pfd[0]); close(pfd[1]);
        close(efd[0]); close(efd[1]);
        execve(g_apt_helper, argv, envp);
        _exit(127);
    }
    setpgid(pid, pid);
    close(pfd[1]);
    close(efd[1]);
    g_child_pid = pid;
    g_child_fd = pfd[0];
    g_child_err_fd = efd[0];
    g_job = kind;
    g_child_len = 0;
    g_child_buf[0] = 0;
    g_child_err_len = 0;
    g_child_err_buf[0] = 0;
    g_child_cancelled = 0;
    g_child_timed_out = 0;

    sd_event_add_io(g_event, &g_io_src, g_child_fd, EPOLLIN, on_child_io, NULL);
    sd_event_add_io(g_event, &g_err_io_src, g_child_err_fd, EPOLLIN, on_child_err_io, NULL);
    sd_event_add_child(g_event, &g_child_src, pid, WEXITED, on_child_exit, NULL);
    sd_event_add_time_relative(g_event, &g_timeout_src, CLOCK_MONOTONIC,
                               (uint64_t)timeout_s * 1000000ULL, 0, on_child_timeout, NULL);
    return 0;
}

/* ------------------------------------------------------------------ D-Bus methods */

static int method_status(sd_bus_message *msg, void *userdata, sd_bus_error *ret_error)
{
    uid_t uid = (uid_t)-1;
    struct auth_req *req;

    (void)userdata;
    touch_activity();
    if (get_sender_uid_pid(msg, &uid, NULL) < 0)
        return sd_bus_error_set_const(ret_error, IFACE ".Error.NotAuthorized", "Cannot determine caller identity.");
    if (uid == 0 && !g_test_mode)
        return reply_status(msg, 1);

    if (g_pending_status >= MAX_PENDING_STATUS)
        return reply_status(msg, 0);

    req = calloc(1, sizeof(*req));
    if (!req) return -ENOMEM;
    req->msg = sd_bus_message_ref(msg);
    req->is_status = 1;
    req->uid = uid;
    g_pending_status++;
    if (start_polkit_check(msg, req, 0, POLKIT_STATUS_US) < 0)
    {
        g_pending_status--;
        sd_bus_message_unref(req->msg);
        free(req);
        /* Fail closed: polkit unavailable means can_configure = false. */
        return reply_status(msg, 0);
    }
    return 1;
}

static int method_check(sd_bus_message *msg, void *userdata, sd_bus_error *ret_error)
{
    (void)userdata;
    touch_activity();
    if (!caller_is_active_local_session(msg, NULL))
        return sd_bus_error_set_const(ret_error, IFACE ".Error.NotAuthorized", "An active local session is required to check for updates.");
    if (g_job != JOB_NONE)
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Busy", "Another update operation is already running.");
    /* C8: Ignore duplicate Check within 60 s after a good one. */
    if (!g_test_mode && g_last_good_check_ms > 0 && now_mono_ms() - g_last_good_check_ms < CHECK_COOLDOWN_MS)
        return sd_bus_reply_method_return(msg, "");
    if (start_child(JOB_CHECK, "check") != 0)
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Failed", "Could not start update check.");
    safe_copy(g_st.state, sizeof(g_st.state), "checking");
    g_st.error_code[0] = 0;
    g_st.error_detail[0] = 0;
    save_state();
    emit_changed(1);
    return sd_bus_reply_method_return(msg, "");
}

static int method_download(sd_bus_message *msg, void *userdata, sd_bus_error *ret_error)
{
    (void)userdata;
    touch_activity();
    if (!caller_is_active_local_session(msg, NULL))
        return sd_bus_error_set_const(ret_error, IFACE ".Error.NotAuthorized", "An active local session is required to download updates.");
    if (g_job != JOB_NONE)
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Busy", "Another update operation is already running.");
    if (!check_disk_space_ok(g_st.total_bytes, g_st.installed_size))
    {
        safe_copy(g_st.error_code, sizeof(g_st.error_code), "disk_full");
        safe_copy(g_st.state, sizeof(g_st.state), "error");
        save_state();
        emit_changed(1);
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Failed", "Not enough free disk space.");
    }
    if (start_child(JOB_DOWNLOAD, "download") != 0)
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Failed", "Could not start download.");
    safe_copy(g_st.state, sizeof(g_st.state), "downloading");
    g_st.progress_percent = 0;
    g_st.downloaded_bytes = 0;
    g_st.error_code[0] = 0;
    g_st.error_detail[0] = 0;
    for (uint32_t i = 0; i < g_st.update_count; i++)
        if (!strcmp(g_st.updates[i].state, "due"))
            safe_copy(g_st.updates[i].state, sizeof(g_st.updates[i].state), "downloading");
    save_state();
    emit_changed(1);
    return sd_bus_reply_method_return(msg, "");
}

static int method_install_at_restart(sd_bus_message *msg, void *userdata, sd_bus_error *ret_error)
{
    const char *action = NULL;
    int r;
    (void)userdata;
    touch_activity();
    r = sd_bus_message_read(msg, "s", &action);
    if (r < 0 || !action || (strcmp(action, "restart") != 0 && strcmp(action, "off") != 0))
        return sd_bus_error_set_const(ret_error, IFACE ".Error.InvalidArgs", "Action must be \"restart\" or \"off\".");
    if (!caller_is_active_local_session(msg, NULL))
        return sd_bus_error_set_const(ret_error, IFACE ".Error.NotAuthorized", "An active local session is required to schedule updates.");
    if (g_job != JOB_NONE)
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Busy", "Another update operation is already running.");
    if (!g_st.ready_to_install)
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Failed", "No verified updates are ready to install.");
    if (!check_battery_ok())
    {
        safe_copy(g_st.error_code, sizeof(g_st.error_code), "low_battery");
        save_state();
        emit_changed(1);
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Failed", "Connect AC power or charge battery above 30 percent.");
    }
    if (!check_disk_space_ok(g_st.total_bytes, g_st.installed_size))
    {
        safe_copy(g_st.error_code, sizeof(g_st.error_code), "disk_full");
        save_state();
        emit_changed(1);
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Failed", "Not enough free disk space.");
    }
    if (foreign_sysupd_present())
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Failed", "Another offline update is already scheduled.");

    /* The index is asked once more (docs/UPDATES_DESIGN.md section 5): a version that was stopped since the download is not
     * installed. Then the set for the update boot is made and the link set. The answer comes after all that: the window restarts
     * the computer when it has it, and what is not on the disk by then is not installed (on_child_exit, answer_install). */
    if (start_child(JOB_RECHECK_FOR_INSTALL, "check") != 0)
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Failed", "Could not prepare the update.");
    safe_copy(g_st.install_mode, sizeof(g_st.install_mode), action);
    g_st.error_code[0] = 0;
    g_st.error_detail[0] = 0;
    g_install_msg = sd_bus_message_ref(msg);
    save_state();
    emit_changed(1);
    return 1;
}

static int method_cancel(sd_bus_message *msg, void *userdata, sd_bus_error *ret_error)
{
    (void)userdata;
    touch_activity();
    if (!caller_is_active_local_session(msg, NULL))
        return sd_bus_error_set_const(ret_error, IFACE ".Error.NotAuthorized", "An active local session is required to cancel.");
    if (g_job != JOB_NONE && g_child_pid > 0)
    {
        g_child_cancelled = 1;
        signal_child(SIGTERM);
        if (!g_kill_src)
            sd_event_add_time_relative(g_event, &g_kill_src, CLOCK_MONOTONIC,
                                       (uint64_t)CANCEL_GRACE_S * 1000000ULL, 0,
                                       on_kill_timer, NULL);
        return sd_bus_reply_method_return(msg, "");
    }
    if (g_st.restart_required || our_sysupd_present())
    {
        remove_our_sysupd();
        g_st.restart_required = 0;
        g_st.install_mode[0] = 0;
        g_st.step[0] = 0;
        safe_copy(g_st.state, sizeof(g_st.state), g_st.ready_to_install ? "ready" : "idle");
        safe_copy(g_st.error_code, sizeof(g_st.error_code), "cancelled");
        save_state();
        emit_changed(1);
    }
    return sd_bus_reply_method_return(msg, "");
}

static int method_set_settings(sd_bus_message *msg, void *userdata, sd_bus_error *ret_error)
{
    uint32_t mode = 0, day = 0, hour = 0;
    int interactive = 0, r;
    struct auth_req *req;
    (void)userdata;
    touch_activity();

    r = sd_bus_message_read(msg, "uuub", &mode, &day, &hour, &interactive);
    if (r < 0 || mode > 3 || day > 7 || hour > 23)
        return sd_bus_error_set_const(ret_error, IFACE ".Error.InvalidArgs", "Invalid update settings.");
    if (!caller_is_active_local_session(msg, NULL))
        return sd_bus_error_set_const(ret_error, IFACE ".Error.NotAuthorized", "An active local session is required to change settings.");

    if (g_pending_set_settings)
        return sd_bus_error_set_const(ret_error, IFACE ".Error.Busy", "Another settings change is already waiting for approval.");

    req = calloc(1, sizeof(*req));
    if (!req) return -ENOMEM;
    req->msg = sd_bus_message_ref(msg);
    req->mode = mode;
    req->day = day;
    req->hour = hour;
    req->interactive = interactive ? 1 : 0;
    g_pending_set_settings = 1;
    if (start_polkit_check(msg, req, req->interactive, POLKIT_SET_US) < 0)
    {
        g_pending_set_settings = 0;
        sd_bus_message_unref(req->msg);
        free(req);
        return sd_bus_error_set_const(ret_error, IFACE ".Error.NotAuthorized", "Could not verify administrator permission.");
    }
    return 1;
}

static int method_scheduled_tick(sd_bus_message *msg, void *userdata, sd_bus_error *ret_error)
{
    uid_t uid = (uid_t)-1;
    time_t t;
    struct tm tm;
    (void)userdata;
    touch_activity();

    /* C10: root-only timer entry point so one daemon owns state, history, and staging. */
    if (get_sender_uid_pid(msg, &uid, NULL) < 0 || (uid != 0 && !g_test_mode))
        return sd_bus_error_set_const(ret_error, IFACE ".Error.NotAuthorized", "Only root may trigger scheduled checks.");
    if (g_st.mode == 0 || g_job != JOB_NONE)
        return sd_bus_reply_method_return(msg, "");
    t = (time_t)now_unix();
    localtime_r(&t, &tm);
    if (g_st.day > 0 && (uint32_t)(tm.tm_wday + 1) != g_st.day)
        return sd_bus_reply_method_return(msg, "");
    if ((uint32_t)tm.tm_hour != g_st.hour && (g_st.last_check > 0 && (int64_t)t - g_st.last_check < 86400LL))
        return sd_bus_reply_method_return(msg, "");
    if (!check_battery_ok() || !check_network_unmetered())
        return sd_bus_reply_method_return(msg, "");
    g_scheduled_mode = (int)g_st.mode;
    if (start_child(JOB_CHECK, "check") == 0)
    {
        safe_copy(g_st.state, sizeof(g_st.state), "checking");
        save_state();
        emit_changed(1);
    }
    else
        g_scheduled_mode = 0;
    return sd_bus_reply_method_return(msg, "");
}

static const sd_bus_vtable update_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Status", "", "a{sv}", method_status, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Check", "", "", method_check, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Download", "", "", method_download, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("InstallAtRestart", "s", "", method_install_at_restart, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Cancel", "", "", method_cancel, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SetSettings", "uuub", "", method_set_settings, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("ScheduledTick", "", "", method_scheduled_tick, 0),   /* the timer's, root only; the bus policy says so too */
    SD_BUS_SIGNAL("Changed", "", 0),
    SD_BUS_VTABLE_END
};

static int on_idle_timer(sd_event_source *s, uint64_t usec, void *userdata)
{
    (void)s; (void)usec; (void)userdata;
    if (!g_no_idle_exit && g_job == JOB_NONE && g_pending_polkit == 0)
    {
        if (now_mono_ms() - g_last_activity >= (int64_t)g_idle_sec * 1000LL)
        {
            sd_event_exit(g_event, 0);
            return 0;
        }
    }
    sd_event_source_set_time_relative(g_idle_src, 5 * 1000000ULL);
    sd_event_source_set_enabled(g_idle_src, SD_EVENT_ONESHOT);
    return 0;
}

static int verify_state_parents(void)
{
    /* S8: check parents of state dir are root-owned directories, not symlinks or group/other writable. */
    char cur[PATH_MAX], *slash;
    struct stat st;
    if (g_test_mode) return 0;
    safe_copy(cur, sizeof(cur), g_state_dir);
    for (;;)
    {
        if (lstat(cur, &st) == 0)
        {
            if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode) || st.st_uid != 0 || (st.st_mode & 0022) != 0)
            {
                logf_("refusing unsafe state directory path: %s", cur);
                return -1;
            }
        }
        slash = strrchr(cur, '/');
        if (!slash || slash == cur) break;
        *slash = 0;
    }
    return 0;
}

int main(int argc, char **argv)
{
    int r;
    sigset_t ss;

    for (int i = 1; i < argc; i++)
    {
#ifdef WEX_UPDATED_LAB_TEST
        if (!strcmp(argv[i], "--bus") && i + 1 < argc) { g_test_mode = 1; safe_copy(g_bus_addr, sizeof(g_bus_addr), argv[++i]); continue; }
        if (!strcmp(argv[i], "--state-dir") && i + 1 < argc) { g_test_mode = 1; safe_copy(g_state_dir, sizeof(g_state_dir), argv[++i]); continue; }
        if (!strcmp(argv[i], "--apt-helper") && i + 1 < argc) { g_test_mode = 1; safe_copy(g_apt_helper, sizeof(g_apt_helper), argv[++i]); continue; }
        if (!strcmp(argv[i], "--sysupd-link") && i + 1 < argc) { g_test_mode = 1; safe_copy(g_sysupd_link, sizeof(g_sysupd_link), argv[++i]); continue; }
        if (!strcmp(argv[i], "--stage-target") && i + 1 < argc) { g_test_mode = 1; safe_copy(g_stage_target, sizeof(g_stage_target), argv[++i]); continue; }
        if (!strcmp(argv[i], "--admin-members") && i + 1 < argc) { g_test_mode = 1; safe_copy(g_admin_members, sizeof(g_admin_members), argv[++i]); continue; }
        if (!strcmp(argv[i], "--idle-sec") && i + 1 < argc) { g_test_mode = 1; g_idle_sec = atoi(argv[++i]); continue; }
        if (!strcmp(argv[i], "--check-timeout") && i + 1 < argc) { g_test_mode = 1; g_check_timeout_s = atoi(argv[++i]); continue; }
        if (!strcmp(argv[i], "--dl-timeout") && i + 1 < argc) { g_test_mode = 1; g_dl_timeout_s = atoi(argv[++i]); continue; }
        if (!strcmp(argv[i], "--skip-space-check")) { g_test_mode = 1; g_force_skip_space = 1; continue; }
        if (!strcmp(argv[i], "--now") && i + 1 < argc) { g_test_mode = 1; g_mock_now = 1; g_mock_now_val = strtoll(argv[++i], NULL, 10); continue; }
        if (!strcmp(argv[i], "--no-idle-exit")) { g_test_mode = 1; g_no_idle_exit = 1; continue; }
#endif
        logf_("unknown option: %s", argv[i]);
        return 2;
    }

    umask(0022);

    if (!g_test_mode && geteuid() != 0)
    {
        logf_("must run as root");
        return 1;
    }
    if (verify_state_parents() != 0)
        return 1;

    load_state();
    load_settings();
    load_history();
    touch_activity();

    sigemptyset(&ss);
    sigaddset(&ss, SIGCHLD);
    sigaddset(&ss, SIGTERM);
    sigaddset(&ss, SIGINT);
    sigprocmask(SIG_BLOCK, &ss, NULL);

    r = sd_event_default(&g_event);
    if (r < 0) { logf_("sd_event_default: %s", strerror(-r)); return 1; }
    sd_event_add_signal(g_event, NULL, SIGTERM, NULL, NULL);
    sd_event_add_signal(g_event, NULL, SIGINT, NULL, NULL);

#ifdef WEX_UPDATED_LAB_TEST
    if (g_bus_addr[0])
    {
        r = sd_bus_new(&g_bus);
        if (r >= 0) r = sd_bus_set_address(g_bus, g_bus_addr);
        if (r >= 0) r = sd_bus_set_bus_client(g_bus, 1);
        if (r >= 0) r = sd_bus_start(g_bus);
    }
    else
#endif
        r = sd_bus_open_system(&g_bus);

    if (r < 0) { logf_("cannot connect to D-Bus: %s", strerror(-r)); return 1; }
    /* C7: Cap synchronous D-Bus helper calls (login1, UPower, NM) to 2 s instead of 25 s default. */
    sd_bus_set_method_call_timeout(g_bus, BUS_CALL_TIMEOUT_US);
    r = sd_bus_attach_event(g_bus, g_event, 0);
    if (r < 0) { logf_("sd_bus_attach_event: %s", strerror(-r)); return 1; }
    r = sd_bus_add_object_vtable(g_bus, &g_slot, OBJ_PATH, IFACE, update_vtable, NULL);
    if (r < 0) { logf_("sd_bus_add_object_vtable: %s", strerror(-r)); return 1; }
    r = sd_bus_request_name(g_bus, BUS_NAME, 0);
    if (r < 0) { logf_("sd_bus_request_name: %s", strerror(-r)); return 1; }

    sd_event_add_time_relative(g_event, &g_idle_src, CLOCK_MONOTONIC, 5 * 1000000ULL, 0, on_idle_timer, NULL);
    sd_notify(0, "READY=1");
    r = sd_event_loop(g_event);

    if (g_child_pid > 0) kill(-g_child_pid, SIGTERM);
    answer_install(IFACE ".Error.Failed", "The update service is ending.");
    cleanup_child();
    sd_bus_slot_unref(g_slot);
    sd_bus_unref(g_bus);
    sd_event_source_unref(g_idle_src);
    sd_event_unref(g_event);
    return (r < 0) ? 1 : 0;
}
