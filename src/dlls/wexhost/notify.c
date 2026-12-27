/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * org.freedesktop.Notifications server on the session bus (docs/DBUS_PLAN.md).
 * Serves Notify, CloseNotification, GetCapabilities, GetServerInformation, and
 * emits NotificationClosed and ActionInvoked.
 *
 * Design notes:
 * - Only the bus thread touches the D-Bus connection. The shell pushes
 *   closed/action signals into a small ring buffer protected by sig_mutex and
 *   wakes wake_fd; the shell never flushes and never waits on any lock held
 *   during icon search, file I/O, or decoding.
 * - Loads icons via wex_load_named_icon() (tray.c), returning straight-alpha
 *   ARGB32 pixels at 48 px. parse_image_data also outputs straight alpha;
 *   toasts.c premultiplies in one place for GdiAlphaBlend.
 * - Resolves sender executable proof from GetConnectionUnixProcessID with a
 *   short timeout (150 ms) and bounded cache, reading /proc/PID/exe (fallback
 *   /proc/PID/comm).
 * - GetCapabilities omits "actions" (no buttons); click default stays.
 * - Non-zero replaces_id values are honored and tracked as active even when
 *   unknown; newly allocated IDs skip active IDs.
 */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <winerror.h>

#include "wexhost_unix.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

#ifdef SONAME_LIBDBUS_1
#include <dbus/dbus.h>

#define NOTIFY_DBUS_FUNCS \
    X(dbus_threads_init_default) \
    X(dbus_bus_get_private) \
    X(dbus_bus_request_name) \
    X(dbus_connection_set_exit_on_disconnect) \
    X(dbus_connection_get_is_connected) \
    X(dbus_connection_close) \
    X(dbus_connection_unref) \
    X(dbus_connection_read_write) \
    X(dbus_connection_pop_message) \
    X(dbus_connection_send) \
    X(dbus_connection_send_with_reply_and_block) \
    X(dbus_connection_flush) \
    X(dbus_connection_get_unix_fd) \
    X(dbus_connection_get_dispatch_status) \
    X(dbus_message_new_method_call) \
    X(dbus_message_new_method_return) \
    X(dbus_message_new_error) \
    X(dbus_message_new_signal) \
    X(dbus_message_unref) \
    X(dbus_message_append_args) \
    X(dbus_message_get_sender) \
    X(dbus_message_get_path) \
    X(dbus_message_get_interface) \
    X(dbus_message_get_member) \
    X(dbus_message_get_type) \
    X(dbus_message_get_no_reply) \
    X(dbus_message_iter_init) \
    X(dbus_message_iter_init_append) \
    X(dbus_message_iter_next) \
    X(dbus_message_iter_recurse) \
    X(dbus_message_iter_get_arg_type) \
    X(dbus_message_iter_get_basic) \
    X(dbus_message_iter_get_fixed_array) \
    X(dbus_message_iter_append_basic) \
    X(dbus_message_iter_open_container) \
    X(dbus_message_iter_close_container) \
    X(dbus_error_init) \
    X(dbus_error_free)

#define X(f) static typeof(f) *p_##f;
NOTIFY_DBUS_FUNCS
#undef X

#define NOTIFY_BUS_NAME       "org.freedesktop.Notifications"
#define NOTIFY_PATH           "/org/freedesktop/Notifications"
#define NOTIFY_IFACE          "org.freedesktop.Notifications"

#define NOTIFY_QUEUE_MAX      64
#define NOTIFY_SIG_MAX        128
#define NOTIFY_ACTIVE_MAX     256
#define NOTIFY_PID_CACHE_MAX  32
#define NOTIFY_MAX_IMG_DIM    1024
#define NOTIFY_MAX_ACTIONS    32
#define NOTIFY_MAX_HINTS      64
#define NOTIFY_DEFAULT_MS     7000
#define NOTIFY_MIN_MS         1000
#define NOTIFY_MAX_MS         60000
#define NOTIFY_PID_TIMEOUT_MS 150

struct sig_entry
{
    DWORD id;
    DWORD kind;     /* 1 = NotificationClosed, 2 = ActionInvoked */
    DWORD reason;
    char action[64];
};

struct sender_pid_entry
{
    char sender[128];
    char proof[128];
    unsigned int used;
};

static pthread_once_t dbus_once = PTHREAD_ONCE_INIT;
static BOOL dbus_loaded;

/* sig_mutex ONLY protects sig_queue, stopping, and wake_fd. It is NEVER held
 * during D-Bus I/O, icon search, file I/O, or image decoding. */
static pthread_mutex_t sig_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct sig_entry sig_queue[NOTIFY_SIG_MAX];
static unsigned int sig_head, sig_count;
static BOOL stopping;
static int wake_fd = -1;

/* Bus-thread-only state (never touched outside notify_start before thread launch,
 * notify_next on the bus thread, and notify_stop after the thread has exited). */
static DBusConnection *bus;
static DWORD next_id;
static DWORD active_ids[NOTIFY_ACTIVE_MAX];
static unsigned int active_count;
static WEX_NOTIFY_EVENT ev_queue[NOTIFY_QUEUE_MAX];
static unsigned int ev_head, ev_count;
static struct sender_pid_entry pid_cache[NOTIFY_PID_CACHE_MAX];
static unsigned int pid_serial;

static void load_dbus_once(void)
{
    void *lib = dlopen(SONAME_LIBDBUS_1, RTLD_NOW);
    if (!lib) return;
#define X(f) if (!(p_##f = dlsym(lib, #f))) return;
    NOTIFY_DBUS_FUNCS
#undef X
    p_dbus_threads_init_default();
    dbus_loaded = TRUE;
}

static void wake_locked(void)
{
    uint64_t one = 1;
    ssize_t ret;
    if (wake_fd >= 0)
        do ret = write(wake_fd, &one, sizeof(one)); while (ret < 0 && errno == EINTR);
}

static BOOL active_id_has(DWORD id)
{
    unsigned int i;
    if (!id) return FALSE;
    for (i = 0; i < active_count; i++)
        if (active_ids[i] == id) return TRUE;
    return FALSE;
}

static void active_id_add(DWORD id)
{
    if (!id || active_id_has(id)) return;
    if (active_count < ARRAY_SIZE(active_ids))
        active_ids[active_count++] = id;
    else
    {
        memmove(active_ids, active_ids + 1, (ARRAY_SIZE(active_ids) - 1) * sizeof(active_ids[0]));
        active_ids[ARRAY_SIZE(active_ids) - 1] = id;
    }
}

static void active_id_remove(DWORD id)
{
    unsigned int i;
    for (i = 0; i < active_count; i++)
    {
        if (active_ids[i] == id)
        {
            active_ids[i] = active_ids[--active_count];
            return;
        }
    }
}

static DWORD alloc_unused_id(void)
{
    unsigned int tries;
    for (tries = 0; tries < NOTIFY_ACTIVE_MAX + 16; tries++)
    {
        if (!++next_id) next_id = 1;
        if (!active_id_has(next_id)) return next_id;
    }
    if (!++next_id) next_id = 1;
    return next_id;
}

static void send_and_unref(DBusMessage *msg)
{
    if (!msg) return;
    if (bus && p_dbus_connection_get_is_connected(bus))
        p_dbus_connection_send(bus, msg, NULL);
    p_dbus_message_unref(msg);
}

static void emit_closed(DWORD id, DWORD reason)
{
    DBusMessage *sig;
    dbus_uint32_t did = id, dreason = reason;

    active_id_remove(id);
    if (!bus || !id || !p_dbus_connection_get_is_connected(bus)) return;
    if ((sig = p_dbus_message_new_signal(NOTIFY_PATH, NOTIFY_IFACE, "NotificationClosed")))
    {
        p_dbus_message_append_args(sig, DBUS_TYPE_UINT32, &did, DBUS_TYPE_UINT32, &dreason, DBUS_TYPE_INVALID);
        send_and_unref(sig);
    }
}

static void emit_action(DWORD id, const char *action_key)
{
    DBusMessage *sig;
    dbus_uint32_t did = id;
    const char *key = (action_key && action_key[0]) ? action_key : "default";

    if (!bus || !id || !p_dbus_connection_get_is_connected(bus)) return;
    if ((sig = p_dbus_message_new_signal(NOTIFY_PATH, NOTIFY_IFACE, "ActionInvoked")))
    {
        p_dbus_message_append_args(sig, DBUS_TYPE_UINT32, &did, DBUS_TYPE_STRING, &key, DBUS_TYPE_INVALID);
        send_and_unref(sig);
    }
}

static void push_event(const WEX_NOTIFY_EVENT *ev)
{
    if (ev_count >= NOTIFY_QUEUE_MAX)
    {
        if (ev->event == WEX_NOTIFY_EVENT_SHOW)
            emit_closed(ev->id, WEX_NOTIFY_REASON_UNDEFINED);
        return;
    }
    ev_queue[(ev_head + ev_count) % NOTIFY_QUEUE_MAX] = *ev;
    ev_count++;
}

static void drain_signals(void)
{
    struct sig_entry batch[32];
    unsigned int n = 0, i;

    for (;;)
    {
        n = 0;
        pthread_mutex_lock(&sig_mutex);
        while (sig_count && n < ARRAY_SIZE(batch))
        {
            batch[n++] = sig_queue[sig_head];
            sig_head = (sig_head + 1) % NOTIFY_SIG_MAX;
            sig_count--;
        }
        pthread_mutex_unlock(&sig_mutex);
        if (!n) break;
        for (i = 0; i < n; i++)
        {
            if (batch[i].kind == 1)
                emit_closed(batch[i].id, batch[i].reason);
            else if (batch[i].kind == 2)
                emit_action(batch[i].id, batch[i].action);
        }
    }
}

/* Strip basic notification markup and decode the 5 XML entities in one O(n) pass. */
static void copy_clean_utf8(char *dst, size_t dst_size, const char *src, BOOL strip_markup)
{
    size_t out = 0, i = 0;

    if (!dst_size) return;
    dst[0] = 0;
    if (!src) return;

    while (src[i] && out + 1 < dst_size)
    {
        unsigned char c = (unsigned char)src[i];

        if (strip_markup && c == '<')
        {
            size_t j = i + 1;
            if (src[j] == '/' || (src[j] >= 'a' && src[j] <= 'z') || (src[j] >= 'A' && src[j] <= 'Z'))
            {
                while (src[j] && src[j] != '>' && j - i < 256) j++;
                if (src[j] == '>')
                {
                    if ((j - i == 3 && !strncasecmp(src + i, "<br>", 4)) ||
                        (j - i == 4 && !strncasecmp(src + i, "<br/>", 5)) ||
                        (j - i == 5 && !strncasecmp(src + i, "<br />", 6)))
                    {
                        dst[out++] = '\n';
                    }
                    i = j + 1;
                    continue;
                }
            }
        }
        if (strip_markup && c == '&')
        {
            if (!strncmp(src + i, "&lt;", 4)) { dst[out++] = '<'; i += 4; continue; }
            if (!strncmp(src + i, "&gt;", 4)) { dst[out++] = '>'; i += 4; continue; }
            if (!strncmp(src + i, "&amp;", 5)) { dst[out++] = '&'; i += 5; continue; }
            if (!strncmp(src + i, "&quot;", 6)) { dst[out++] = '"'; i += 6; continue; }
            if (!strncmp(src + i, "&apos;", 6)) { dst[out++] = '\''; i += 6; continue; }
        }
        if (c < 0x20 && c != '\n' && c != '\t') { i++; continue; }
        if (c == 0x7f) { i++; continue; }
        if (c >= 0x80)
        {
            size_t need = (c >= 0xf0) ? 4 : (c >= 0xe0) ? 3 : (c >= 0xc0) ? 2 : 0;
            size_t k;
            if (!need || out + need >= dst_size) break;
            for (k = 1; k < need; k++)
                if (((unsigned char)src[i + k] & 0xc0) != 0x80) { need = 0; break; }
            if (!need) { i++; continue; }
            memcpy(dst + out, src + i, need);
            out += need;
            i += need;
            continue;
        }
        dst[out++] = (char)c;
        i++;
    }
    dst[out] = 0;
}

static BOOL decode_file_uri(const char *src, char *out, size_t out_size)
{
    size_t i = 0, j = 0;

    if (!src || !*src || !out_size) return FALSE;
    if (!strncmp(src, "file://", 7))
    {
        src += 7;
        if (src[0] != '/' && !strncasecmp(src, "localhost/", 10)) src += 9;
    }
    if (src[0] != '/') return FALSE;

    while (src[i] && j + 1 < out_size)
    {
        if (src[i] == '%' && src[i + 1] && src[i + 2])
        {
            char hex[3] = { src[i + 1], src[i + 2], 0 };
            char *end = NULL;
            unsigned long v = strtoul(hex, &end, 16);
            if (end == hex + 2 && v > 0 && v < 256)
            {
                out[j++] = (char)v;
                i += 3;
                continue;
            }
        }
        out[j++] = src[i++];
    }
    if (src[i]) return FALSE;
    out[j] = 0;
    if (strstr(out, "/../")) return FALSE;
    return TRUE;
}

/* Resolve sender executable name via GetConnectionUnixProcessID with a short
 * timeout (150 ms) and bounded cache on the bus thread. */
static void resolve_sender_proof(const char *sender, char *proof, size_t proof_size)
{
    DBusMessage *msg, *reply;
    DBusError err;
    dbus_uint32_t pid = 0;
    char proc_path[64], exe_buf[512], comm_buf[128];
    const char *base = NULL;
    unsigned int i, slot = 0, oldest = ~0u;
    ssize_t n;

    if (!proof_size) return;
    proof[0] = 0;
    if (!sender || !sender[0])
    {
        snprintf(proof, proof_size, "unknown sender");
        return;
    }
    for (i = 0; i < ARRAY_SIZE(pid_cache); i++)
    {
        if (pid_cache[i].sender[0] && !strcmp(pid_cache[i].sender, sender))
        {
            pid_cache[i].used = ++pid_serial;
            snprintf(proof, proof_size, "%s", pid_cache[i].proof);
            return;
        }
        if (!pid_cache[i].sender[0]) slot = i;
        else if (pid_cache[i].used < oldest) { oldest = pid_cache[i].used; slot = i; }
    }

    if (bus && p_dbus_connection_get_is_connected(bus))
    {
        msg = p_dbus_message_new_method_call("org.freedesktop.DBus", "/org/freedesktop/DBus",
                                             "org.freedesktop.DBus", "GetConnectionUnixProcessID");
        if (msg)
        {
            p_dbus_message_append_args(msg, DBUS_TYPE_STRING, &sender, DBUS_TYPE_INVALID);
            p_dbus_error_init(&err);
            reply = p_dbus_connection_send_with_reply_and_block(bus, msg, NOTIFY_PID_TIMEOUT_MS, &err);
            p_dbus_message_unref(msg);
            if (reply)
            {
                DBusMessageIter it;
                if (p_dbus_message_iter_init(reply, &it) &&
                    p_dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_UINT32)
                    p_dbus_message_iter_get_basic(&it, &pid);
                p_dbus_message_unref(reply);
            }
            else p_dbus_error_free(&err);
        }
    }

    if (pid)
    {
        snprintf(proc_path, sizeof(proc_path), "/proc/%u/exe", pid);
        n = readlink(proc_path, exe_buf, sizeof(exe_buf) - 1);
        if (n > 0)
        {
            exe_buf[n] = 0;
            base = strrchr(exe_buf, '/');
            base = base ? base + 1 : exe_buf;
            if (!*base) base = NULL;
        }
        if (!base)
        {
            FILE *f;
            snprintf(proc_path, sizeof(proc_path), "/proc/%u/comm", pid);
            if ((f = fopen(proc_path, "r")))
            {
                if (fgets(comm_buf, sizeof(comm_buf), f))
                {
                    size_t len = strlen(comm_buf);
                    while (len && (comm_buf[len - 1] == '\n' || comm_buf[len - 1] == '\r'))
                        comm_buf[--len] = 0;
                    if (len) base = comm_buf;
                }
                fclose(f);
            }
        }
        if (base)
            snprintf(proof, proof_size, "%s", base);
        else
            snprintf(proof, proof_size, "pid %u", pid);
    }
    else
    {
        copy_clean_utf8(proof, proof_size, sender, FALSE);
    }

    if (strlen(sender) < sizeof(pid_cache[0].sender))
    {
        snprintf(pid_cache[slot].sender, sizeof(pid_cache[slot].sender), "%s", sender);
        snprintf(pid_cache[slot].proof, sizeof(pid_cache[slot].proof), "%s", proof);
        pid_cache[slot].used = ++pid_serial;
    }
}

/* Parse D-Bus image-data/icon_data into straight-alpha ARGB32 (matching wex_load_named_icon;
 * premultiplication happens in one place in toasts.c). */
static BOOL parse_image_data(DBusMessageIter *val, WEX_NOTIFY_EVENT *ev)
{
    DBusMessageIter st, arr;
    dbus_int32_t w = 0, h = 0, stride = 0, bps = 0, ch = 0;
    dbus_bool_t has_alpha = FALSE;
    const unsigned char *bytes = NULL;
    int len = 0;
    size_t min_bytes;
    unsigned int dw, dh, x, y;

    if (p_dbus_message_iter_get_arg_type(val) != DBUS_TYPE_STRUCT) return FALSE;
    p_dbus_message_iter_recurse(val, &st);

    if (p_dbus_message_iter_get_arg_type(&st) != DBUS_TYPE_INT32) return FALSE;
    p_dbus_message_iter_get_basic(&st, &w);
    if (!p_dbus_message_iter_next(&st) || p_dbus_message_iter_get_arg_type(&st) != DBUS_TYPE_INT32) return FALSE;
    p_dbus_message_iter_get_basic(&st, &h);
    if (!p_dbus_message_iter_next(&st) || p_dbus_message_iter_get_arg_type(&st) != DBUS_TYPE_INT32) return FALSE;
    p_dbus_message_iter_get_basic(&st, &stride);
    if (!p_dbus_message_iter_next(&st) || p_dbus_message_iter_get_arg_type(&st) != DBUS_TYPE_BOOLEAN) return FALSE;
    p_dbus_message_iter_get_basic(&st, &has_alpha);
    if (!p_dbus_message_iter_next(&st) || p_dbus_message_iter_get_arg_type(&st) != DBUS_TYPE_INT32) return FALSE;
    p_dbus_message_iter_get_basic(&st, &bps);
    if (!p_dbus_message_iter_next(&st) || p_dbus_message_iter_get_arg_type(&st) != DBUS_TYPE_INT32) return FALSE;
    p_dbus_message_iter_get_basic(&st, &ch);
    if (!p_dbus_message_iter_next(&st) || p_dbus_message_iter_get_arg_type(&st) != DBUS_TYPE_ARRAY) return FALSE;

    if (w <= 0 || h <= 0 || w > NOTIFY_MAX_IMG_DIM || h > NOTIFY_MAX_IMG_DIM) return FALSE;
    if (bps != 8 || (ch != 3 && ch != 4)) return FALSE;
    if (has_alpha && ch != 4) return FALSE;
    if (stride < w * ch || stride > NOTIFY_MAX_IMG_DIM * 4 + 64) return FALSE;

    p_dbus_message_iter_recurse(&st, &arr);
    if (p_dbus_message_iter_get_arg_type(&arr) != DBUS_TYPE_BYTE) return FALSE;
    p_dbus_message_iter_get_fixed_array(&arr, &bytes, &len);
    min_bytes = (size_t)(h - 1) * (size_t)stride + (size_t)w * (size_t)ch;
    if (!bytes || len <= 0 || (size_t)len < min_bytes) return FALSE;

    if (w >= h)
    {
        dw = (unsigned int)(w > WEX_NOTIFY_ICON_MAX ? WEX_NOTIFY_ICON_MAX : w);
        dh = (unsigned int)((unsigned long long)h * dw / (unsigned int)w);
        if (!dh) dh = 1;
    }
    else
    {
        dh = (unsigned int)(h > WEX_NOTIFY_ICON_MAX ? WEX_NOTIFY_ICON_MAX : h);
        dw = (unsigned int)((unsigned long long)w * dh / (unsigned int)h);
        if (!dw) dw = 1;
    }

    ev->width = dw;
    ev->height = dh;
    for (y = 0; y < dh; y++)
    {
        unsigned int sy = (unsigned int)((unsigned long long)y * (unsigned int)h / dh);
        const unsigned char *row = bytes + (size_t)sy * (size_t)stride;
        for (x = 0; x < dw; x++)
        {
            unsigned int sx = (unsigned int)((unsigned long long)x * (unsigned int)w / dw);
            const unsigned char *p = row + (size_t)sx * (size_t)ch;
            unsigned int a = has_alpha ? p[3] : 255;
            ev->pixels[y * dw + x] = ((DWORD)a << 24) | ((DWORD)p[0] << 16) | ((DWORD)p[1] << 8) | p[2];
        }
    }
    return TRUE;
}

static void reply_error(DBusMessage *msg, const char *name, const char *text)
{
    if (p_dbus_message_get_no_reply(msg)) return;
    send_and_unref(p_dbus_message_new_error(msg, name, text));
}

static void handle_notify(DBusMessage *msg)
{
    DBusMessageIter it, arr, entry, val;
    DBusMessage *reply;
    WEX_NOTIFY_EVENT ev;
    const char *app_name = "", *app_icon = "", *summary = "", *body = "", *sender;
    char image_path[1024] = "";
    dbus_uint32_t replaces_id = 0, out_id;
    dbus_int32_t expire_timeout = -1;
    unsigned int urgency = 1, count = 0;
    BOOL has_image_data = FALSE, replacing = FALSE;

    memset(&ev, 0, sizeof(ev));
    if (!p_dbus_message_iter_init(msg, &it) || p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING)
    {
        reply_error(msg, DBUS_ERROR_INVALID_ARGS, "Expected app_name");
        return;
    }
    p_dbus_message_iter_get_basic(&it, &app_name);

    if (!p_dbus_message_iter_next(&it) || p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_UINT32)
    {
        reply_error(msg, DBUS_ERROR_INVALID_ARGS, "Expected replaces_id");
        return;
    }
    p_dbus_message_iter_get_basic(&it, &replaces_id);

    if (!p_dbus_message_iter_next(&it) || p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING)
    {
        reply_error(msg, DBUS_ERROR_INVALID_ARGS, "Expected app_icon");
        return;
    }
    p_dbus_message_iter_get_basic(&it, &app_icon);

    if (!p_dbus_message_iter_next(&it) || p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING)
    {
        reply_error(msg, DBUS_ERROR_INVALID_ARGS, "Expected summary");
        return;
    }
    p_dbus_message_iter_get_basic(&it, &summary);

    if (!p_dbus_message_iter_next(&it) || p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING)
    {
        reply_error(msg, DBUS_ERROR_INVALID_ARGS, "Expected body");
        return;
    }
    p_dbus_message_iter_get_basic(&it, &body);

    if (!p_dbus_message_iter_next(&it) || p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY)
    {
        reply_error(msg, DBUS_ERROR_INVALID_ARGS, "Expected actions array");
        return;
    }
    p_dbus_message_iter_recurse(&it, &arr);
    while (p_dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRING && count < NOTIFY_MAX_ACTIONS)
    {
        const char *s = "";
        p_dbus_message_iter_get_basic(&arr, &s);
        if ((count % 2) == 0 && s && !strcmp(s, "default"))
            ev.flags |= WEX_NOTIFY_FLAG_DEFAULT_ACTION;
        count++;
        if (!p_dbus_message_iter_next(&arr)) break;
    }

    if (!p_dbus_message_iter_next(&it) || p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY)
    {
        reply_error(msg, DBUS_ERROR_INVALID_ARGS, "Expected hints dict");
        return;
    }
    p_dbus_message_iter_recurse(&it, &arr);
    count = 0;
    while (p_dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY && count < NOTIFY_MAX_HINTS)
    {
        const char *key = "";
        count++;
        p_dbus_message_iter_recurse(&arr, &entry);
        if (p_dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_STRING)
        {
            p_dbus_message_iter_get_basic(&entry, &key);
            if (p_dbus_message_iter_next(&entry) && p_dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT)
            {
                p_dbus_message_iter_recurse(&entry, &val);
                if (!strcmp(key, "urgency") && p_dbus_message_iter_get_arg_type(&val) == DBUS_TYPE_BYTE)
                {
                    unsigned char u = 1;
                    p_dbus_message_iter_get_basic(&val, &u);
                    if (u <= 2) urgency = u;
                }
                else if (!has_image_data &&
                         (!strcmp(key, "image-data") || !strcmp(key, "image_data") || !strcmp(key, "icon_data")))
                {
                    has_image_data = parse_image_data(&val, &ev);
                }
                else if (!image_path[0] &&
                         (!strcmp(key, "image-path") || !strcmp(key, "image_path")) &&
                         p_dbus_message_iter_get_arg_type(&val) == DBUS_TYPE_STRING)
                {
                    const char *p = "";
                    p_dbus_message_iter_get_basic(&val, &p);
                    if (p && strlen(p) < sizeof(image_path))
                        decode_file_uri(p, image_path, sizeof(image_path));
                }
            }
        }
        if (!p_dbus_message_iter_next(&arr)) break;
    }

    if (!p_dbus_message_iter_next(&it) || p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_INT32)
    {
        reply_error(msg, DBUS_ERROR_INVALID_ARGS, "Expected expire_timeout");
        return;
    }
    p_dbus_message_iter_get_basic(&it, &expire_timeout);

    /* Load icons via shared wex_load_named_icon (48 px for balloons, straight alpha).
     * Runs on the bus thread with sig_mutex unlocked so the taskbar thread never waits. */
    if (!has_image_data)
    {
        UINT w = 0, h = 0;
        if (image_path[0])
            wex_load_named_icon(image_path, "", 48, ev.pixels, WEX_NOTIFY_ICON_MAX, &w, &h);
        if (!w && app_icon && app_icon[0] && strlen(app_icon) < 1024)
        {
            char path[1024];
            if (!strncmp(app_icon, "file://", 7))
            {
                if (decode_file_uri(app_icon, path, sizeof(path)))
                    wex_load_named_icon(path, "", 48, ev.pixels, WEX_NOTIFY_ICON_MAX, &w, &h);
            }
            else if (app_icon[0] == '/' || !strchr(app_icon, '/'))
                wex_load_named_icon(app_icon, "", 48, ev.pixels, WEX_NOTIFY_ICON_MAX, &w, &h);
        }
        ev.width = w;
        ev.height = h;
    }

    sender = p_dbus_message_get_sender(msg);
    resolve_sender_proof(sender, ev.proof, sizeof(ev.proof));

    ev.event = WEX_NOTIFY_EVENT_SHOW;
    ev.urgency = urgency;
    if (urgency == 2)
    {
        ev.flags |= WEX_NOTIFY_FLAG_CRITICAL;
        ev.timeout_ms = 0;
    }
    else if (expire_timeout == 0)
        ev.timeout_ms = 0;
    else if (expire_timeout < 0)
        ev.timeout_ms = NOTIFY_DEFAULT_MS;
    else if (expire_timeout < NOTIFY_MIN_MS)
        ev.timeout_ms = NOTIFY_MIN_MS;
    else if (expire_timeout > NOTIFY_MAX_MS)
        ev.timeout_ms = NOTIFY_MAX_MS;
    else
        ev.timeout_ms = (DWORD)expire_timeout;

    copy_clean_utf8(ev.sender, sizeof(ev.sender), sender ? sender : "", FALSE);
    copy_clean_utf8(ev.app_name, sizeof(ev.app_name), app_name, FALSE);
    copy_clean_utf8(ev.summary, sizeof(ev.summary), summary, TRUE);
    copy_clean_utf8(ev.body, sizeof(ev.body), body, TRUE);

    /* Per the Desktop Notifications specification, honor any non-zero replaces_id
     * even when unknown (e.g. scripts calling notify-send -r with a fixed id),
     * and keep it in active_ids so newly allocated ids avoid it. */
    if (replaces_id)
    {
        out_id = replaces_id;
        replacing = active_id_has(replaces_id);
        if (!replacing) active_id_add(replaces_id);
    }
    else
    {
        out_id = alloc_unused_id();
        active_id_add(out_id);
    }
    ev.id = out_id;
    ev.replaces_id = replacing ? replaces_id : 0;

    if (!p_dbus_message_get_no_reply(msg) && (reply = p_dbus_message_new_method_return(msg)))
    {
        p_dbus_message_append_args(reply, DBUS_TYPE_UINT32, &out_id, DBUS_TYPE_INVALID);
        send_and_unref(reply);
    }
    push_event(&ev);
}

static void handle_message(DBusMessage *msg)
{
    const char *path, *iface, *member;
    DBusMessage *reply;

    if (p_dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_METHOD_CALL) return;
    path = p_dbus_message_get_path(msg);
    iface = p_dbus_message_get_interface(msg);
    member = p_dbus_message_get_member(msg);
    if (!path || !member) return;

    if (iface && !strcmp(iface, "org.freedesktop.DBus.Peer") && !strcmp(member, "Ping"))
    {
        if (!p_dbus_message_get_no_reply(msg))
            send_and_unref(p_dbus_message_new_method_return(msg));
        return;
    }
    if (iface && !strcmp(iface, "org.freedesktop.DBus.Introspectable") && !strcmp(member, "Introspect") &&
        !strcmp(path, NOTIFY_PATH))
    {
        static const char xml[] =
            "<node>"
            "  <interface name='org.freedesktop.Notifications'>"
            "    <method name='GetCapabilities'><arg type='as' direction='out'/></method>"
            "    <method name='GetServerInformation'>"
            "      <arg type='s' direction='out'/><arg type='s' direction='out'/>"
            "      <arg type='s' direction='out'/><arg type='s' direction='out'/>"
            "    </method>"
            "    <method name='CloseNotification'><arg type='u' direction='in'/></method>"
            "    <method name='Notify'>"
            "      <arg type='s' direction='in'/><arg type='u' direction='in'/>"
            "      <arg type='s' direction='in'/><arg type='s' direction='in'/>"
            "      <arg type='s' direction='in'/><arg type='as' direction='in'/>"
            "      <arg type='a{sv}' direction='in'/><arg type='i' direction='in'/>"
            "      <arg type='u' direction='out'/>"
            "    </method>"
            "    <signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal>"
            "    <signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal>"
            "  </interface>"
            "</node>";
        const char *s = xml;
        if (!p_dbus_message_get_no_reply(msg) && (reply = p_dbus_message_new_method_return(msg)))
        {
            p_dbus_message_append_args(reply, DBUS_TYPE_STRING, &s, DBUS_TYPE_INVALID);
            send_and_unref(reply);
        }
        return;
    }
    if (strcmp(path, NOTIFY_PATH) || (iface && strcmp(iface, NOTIFY_IFACE)))
    {
        reply_error(msg, DBUS_ERROR_UNKNOWN_METHOD, "Unknown object or interface");
        return;
    }

    if (!strcmp(member, "GetCapabilities"))
    {
        /* Omit "actions" because no action buttons are built; default click stays. */
        static const char *const caps[] = { "body", "icon-static" };
        DBusMessageIter it, arr;
        unsigned int i;

        if (!p_dbus_message_get_no_reply(msg) && (reply = p_dbus_message_new_method_return(msg)))
        {
            p_dbus_message_iter_init_append(reply, &it);
            p_dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &arr);
            for (i = 0; i < ARRAY_SIZE(caps); i++)
                p_dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &caps[i]);
            p_dbus_message_iter_close_container(&it, &arr);
            send_and_unref(reply);
        }
    }
    else if (!strcmp(member, "GetServerInformation"))
    {
        const char *name = "WineExplorer", *vendor = "WineExplorer", *version = "1.0", *spec = "1.2";
        if (!p_dbus_message_get_no_reply(msg) && (reply = p_dbus_message_new_method_return(msg)))
        {
            p_dbus_message_append_args(reply, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &vendor,
                                       DBUS_TYPE_STRING, &version, DBUS_TYPE_STRING, &spec, DBUS_TYPE_INVALID);
            send_and_unref(reply);
        }
    }
    else if (!strcmp(member, "CloseNotification"))
    {
        DBusMessageIter it;
        dbus_uint32_t id = 0;
        WEX_NOTIFY_EVENT ev;

        if (!p_dbus_message_iter_init(msg, &it) || p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_UINT32)
        {
            reply_error(msg, DBUS_ERROR_INVALID_ARGS, "Expected notification id");
            return;
        }
        p_dbus_message_iter_get_basic(&it, &id);
        if (!id || !active_id_has(id))
        {
            reply_error(msg, "org.freedesktop.DBus.Error.Failed", "Notification not found");
            return;
        }
        active_id_remove(id);
        if (!p_dbus_message_get_no_reply(msg))
            send_and_unref(p_dbus_message_new_method_return(msg));
        memset(&ev, 0, sizeof(ev));
        ev.event = WEX_NOTIFY_EVENT_CLOSE;
        ev.id = id;
        push_event(&ev);
    }
    else if (!strcmp(member, "Notify"))
    {
        handle_notify(msg);
    }
    else
    {
        reply_error(msg, DBUS_ERROR_UNKNOWN_METHOD, "Unknown method");
    }
}

NTSTATUS notify_start(void *args)
{
    struct init_params *params = args;
    DBusError err;
    int result;

    params->err = ERROR_NOT_SUPPORTED;
    pthread_once(&dbus_once, load_dbus_once);
    if (!dbus_loaded) return STATUS_SUCCESS;

    if (bus) { params->err = ERROR_ALREADY_EXISTS; return STATUS_SUCCESS; }
    p_dbus_error_init(&err);
    bus = p_dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    p_dbus_error_free(&err);
    if (!bus) return STATUS_SUCCESS;
    p_dbus_connection_set_exit_on_disconnect(bus, FALSE);

    p_dbus_error_init(&err);
    result = p_dbus_bus_request_name(bus, NOTIFY_BUS_NAME, DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
    p_dbus_error_free(&err);
    if (result != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER)
    {
        p_dbus_connection_close(bus);
        p_dbus_connection_unref(bus);
        bus = NULL;
        params->err = (result == DBUS_REQUEST_NAME_REPLY_EXISTS) ? ERROR_ALREADY_EXISTS : ERROR_GEN_FAILURE;
        return STATUS_SUCCESS;
    }

    pthread_mutex_lock(&sig_mutex);
    if ((wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) < 0)
    {
        pthread_mutex_unlock(&sig_mutex);
        p_dbus_connection_close(bus);
        p_dbus_connection_unref(bus);
        bus = NULL;
        params->err = ERROR_NOT_ENOUGH_MEMORY;
        return STATUS_SUCCESS;
    }
    stopping = FALSE;
    sig_head = sig_count = 0;
    pthread_mutex_unlock(&sig_mutex);

    ev_head = ev_count = 0;
    active_count = 0;
    memset(pid_cache, 0, sizeof(pid_cache));
    p_dbus_connection_flush(bus);
    params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

NTSTATUS notify_next(void *args)
{
    struct notify_params *params = args;
    DBusMessage *msg;
    struct pollfd fds[2];
    uint64_t wake;
    unsigned int i;
    int ret;

    memset(&params->event, 0, sizeof(params->event));
    params->err = ERROR_SUCCESS;

    for (;;)
    {
        BOOL stop_now;
        int wfd;

        pthread_mutex_lock(&sig_mutex);
        stop_now = stopping;
        wfd = wake_fd;
        if (wfd >= 0 && read(wfd, &wake, sizeof(wake)) < 0) {}
        pthread_mutex_unlock(&sig_mutex);

        if (stop_now) { params->err = ERROR_CANCELLED; return STATUS_SUCCESS; }
        drain_signals();
        if (ev_count)
        {
            params->event = ev_queue[ev_head];
            ev_head = (ev_head + 1) % NOTIFY_QUEUE_MAX;
            ev_count--;
            if (bus && p_dbus_connection_get_is_connected(bus))
                p_dbus_connection_flush(bus);
            return STATUS_SUCCESS;
        }
        if (!bus || !p_dbus_connection_read_write(bus, 0))
        {
            params->err = ERROR_BROKEN_PIPE;
            return STATUS_SUCCESS;
        }
        for (i = 0; i < 64 && p_dbus_connection_get_dispatch_status(bus) == DBUS_DISPATCH_DATA_REMAINS &&
             (msg = p_dbus_connection_pop_message(bus)); i++)
        {
            handle_message(msg);
            p_dbus_message_unref(msg);
        }
        drain_signals();
        p_dbus_connection_flush(bus);
        if (ev_count)
        {
            params->event = ev_queue[ev_head];
            ev_head = (ev_head + 1) % NOTIFY_QUEUE_MAX;
            ev_count--;
            return STATUS_SUCCESS;
        }
        if (p_dbus_connection_get_dispatch_status(bus) == DBUS_DISPATCH_DATA_REMAINS)
            continue;

        fds[0].fd = wfd;
        fds[1].fd = -1;
        if (!p_dbus_connection_get_unix_fd(bus, &fds[1].fd))
        {
            params->err = ERROR_BROKEN_PIPE;
            return STATUS_SUCCESS;
        }
        fds[0].events = fds[1].events = POLLIN;
        fds[0].revents = fds[1].revents = 0;

        ret = poll(fds, ARRAY_SIZE(fds), -1);
        if (ret < 0 && errno == EINTR) continue;
        if (ret < 0 || ((fds[0].revents | fds[1].revents) & (POLLERR | POLLHUP | POLLNVAL)))
        {
            params->err = ERROR_BROKEN_PIPE;
            return STATUS_SUCCESS;
        }
    }
}

NTSTATUS notify_wake(void *args)
{
    pthread_mutex_lock(&sig_mutex);
    stopping = TRUE;
    wake_locked();
    pthread_mutex_unlock(&sig_mutex);
    ((struct init_params *)args)->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

NTSTATUS notify_stop(void *args)
{
    if (bus) { p_dbus_connection_close(bus); p_dbus_connection_unref(bus); bus = NULL; }
    pthread_mutex_lock(&sig_mutex);
    if (wake_fd >= 0) { close(wake_fd); wake_fd = -1; }
    sig_head = sig_count = 0;
    pthread_mutex_unlock(&sig_mutex);
    ev_head = ev_count = 0;
    active_count = 0;
    ((struct init_params *)args)->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

/* Only enqueues into sig_queue and wakes the bus thread; never flushes, never
 * touches D-Bus, and never waits on any lock held during I/O or decoding. */
NTSTATUS notify_signal(void *args)
{
    struct notify_signal_params *params = args;

    pthread_mutex_lock(&sig_mutex);
    if (wake_fd < 0 || stopping)
    {
        params->err = ERROR_NOT_CONNECTED;
        pthread_mutex_unlock(&sig_mutex);
        return STATUS_SUCCESS;
    }
    if (sig_count < NOTIFY_SIG_MAX)
    {
        struct sig_entry *e = &sig_queue[(sig_head + sig_count) % NOTIFY_SIG_MAX];
        e->id = params->id;
        e->kind = params->kind;
        e->reason = params->reason;
        memcpy(e->action, params->action, sizeof(e->action));
        e->action[sizeof(e->action) - 1] = 0;
        sig_count++;
        wake_locked();
        params->err = ERROR_SUCCESS;
    }
    else
    {
        params->err = ERROR_BUSY;
    }
    pthread_mutex_unlock(&sig_mutex);
    return STATUS_SUCCESS;
}

#else
#define STUB(name, type) NTSTATUS name(void *args) { ((type *)args)->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
STUB(notify_start, struct init_params)
STUB(notify_next, struct notify_params)
STUB(notify_wake, struct init_params)
STUB(notify_stop, struct init_params)
STUB(notify_signal, struct notify_signal_params)
#endif
