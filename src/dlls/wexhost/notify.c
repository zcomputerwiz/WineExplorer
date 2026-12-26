/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * org.freedesktop.Notifications server on the session bus (docs/DBUS_PLAN.md).
 * Serves Notify, CloseNotification, GetCapabilities, GetServerInformation, and
 * emits NotificationClosed and ActionInvoked. Everything arriving over D-Bus
 * is treated as untrusted: lengths, dimensions and queue depth are capped before
 * copying or decoding, markup is stripped in one linear pass, and the shell
 * thread never waits on a sender or a dead bus.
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
    X(dbus_connection_flush) \
    X(dbus_connection_get_unix_fd) \
    X(dbus_connection_get_dispatch_status) \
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

#define NOTIFY_BUS_NAME "org.freedesktop.Notifications"
#define NOTIFY_PATH     "/org/freedesktop/Notifications"
#define NOTIFY_IFACE    "org.freedesktop.Notifications"

#define NOTIFY_QUEUE_MAX        64
#define NOTIFY_MAX_IMG_DIM      512
#define NOTIFY_MAX_ACTIONS      32
#define NOTIFY_MAX_HINTS        64
#define NOTIFY_DEFAULT_MS       7000
#define NOTIFY_MIN_MS           1000
#define NOTIFY_MAX_MS           60000

static pthread_once_t dbus_once = PTHREAD_ONCE_INIT;
static BOOL dbus_loaded;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static DBusConnection *bus;
static int wake_fd = -1;
static BOOL stopping;
static DWORD next_id;
static WEX_NOTIFY_EVENT queue[NOTIFY_QUEUE_MAX];
static unsigned int queue_head, queue_count;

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

static void send_and_unref(DBusMessage *msg)
{
    if (!msg) return;
    if (bus && p_dbus_connection_get_is_connected(bus))
        p_dbus_connection_send(bus, msg, NULL);
    p_dbus_message_unref(msg);
}

static void emit_closed_locked(DWORD id, DWORD reason)
{
    DBusMessage *sig;
    dbus_uint32_t did = id, dreason = reason;

    if (!bus || !id || !p_dbus_connection_get_is_connected(bus)) return;
    if ((sig = p_dbus_message_new_signal(NOTIFY_PATH, NOTIFY_IFACE, "NotificationClosed")))
    {
        p_dbus_message_append_args(sig, DBUS_TYPE_UINT32, &did, DBUS_TYPE_UINT32, &dreason, DBUS_TYPE_INVALID);
        send_and_unref(sig);
    }
}

static void emit_action_locked(DWORD id, const char *action_key)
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

static void push_event_locked(const WEX_NOTIFY_EVENT *ev)
{
    if (queue_count >= NOTIFY_QUEUE_MAX)
    {
        if (ev->event == WEX_NOTIFY_EVENT_SHOW)
            emit_closed_locked(ev->id, WEX_NOTIFY_REASON_UNDEFINED);
        return;
    }
    queue[(queue_head + queue_count) % NOTIFY_QUEUE_MAX] = *ev;
    queue_count++;
    wake_locked();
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
        if (c < 0x20 && c != '\n' && c != '\t')
        {
            i++;
            continue;
        }
        if (c == 0x7f) { i++; continue; }
        /* Ensure we never truncate mid UTF-8 sequence. */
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
        if (strncmp(src, "/", 1) && !strncasecmp(src, "localhost/", 10)) src += 9;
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

    /* Validate dimensions and stride strictly before touching the pixel buffer. */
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
            unsigned int r = p[0], g = p[1], b = p[2];
            unsigned int a = has_alpha ? p[3] : 255;
            if (a < 255)
            {
                r = (r * a + 127) / 255;
                g = (g * a + 127) / 255;
                b = (b * a + 127) / 255;
            }
            ev->pixels[y * dw + x] = ((DWORD)a << 24) | (r << 16) | (g << 8) | b;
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
    BOOL has_image_data = FALSE;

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

    if (!has_image_data)
    {
        unsigned int w = 0, h = 0;
        if (image_path[0])
            tray_load_icon(image_path, WEX_NOTIFY_ICON_MAX, ev.pixels, &w, &h);
        if (!w && app_icon && app_icon[0] && strlen(app_icon) < 1024)
        {
            char path[1024];
            if (!strncmp(app_icon, "file://", 7))
            {
                if (decode_file_uri(app_icon, path, sizeof(path)))
                    tray_load_icon(path, WEX_NOTIFY_ICON_MAX, ev.pixels, &w, &h);
            }
            else if (app_icon[0] == '/' || !strchr(app_icon, '/'))
                tray_load_icon(app_icon, WEX_NOTIFY_ICON_MAX, ev.pixels, &w, &h);
        }
        ev.width = w;
        ev.height = h;
    }

    sender = p_dbus_message_get_sender(msg);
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

    if (replaces_id)
        out_id = replaces_id;
    else
    {
        if (!++next_id) next_id = 1;
        out_id = next_id;
    }
    ev.id = out_id;
    ev.replaces_id = replaces_id;

    if (!p_dbus_message_get_no_reply(msg) && (reply = p_dbus_message_new_method_return(msg)))
    {
        p_dbus_message_append_args(reply, DBUS_TYPE_UINT32, &out_id, DBUS_TYPE_INVALID);
        send_and_unref(reply);
    }
    push_event_locked(&ev);
}

static void handle_message_locked(DBusMessage *msg)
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
        static const char *const caps[] = { "body", "actions", "icon-static" };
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
        if (!p_dbus_message_get_no_reply(msg))
            send_and_unref(p_dbus_message_new_method_return(msg));
        if (id)
        {
            memset(&ev, 0, sizeof(ev));
            ev.event = WEX_NOTIFY_EVENT_CLOSE;
            ev.id = id;
            push_event_locked(&ev);
        }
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

    pthread_mutex_lock(&mutex);
    if (bus) { params->err = ERROR_ALREADY_EXISTS; goto done; }
    p_dbus_error_init(&err);
    bus = p_dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    p_dbus_error_free(&err);
    if (!bus) goto done;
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
        goto done;
    }
    if ((wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) < 0)
    {
        p_dbus_connection_close(bus);
        p_dbus_connection_unref(bus);
        bus = NULL;
        params->err = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    stopping = FALSE;
    queue_head = queue_count = 0;
    p_dbus_connection_flush(bus);
    params->err = ERROR_SUCCESS;
done:
    pthread_mutex_unlock(&mutex);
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
        pthread_mutex_lock(&mutex);
        if (stopping) { params->err = ERROR_CANCELLED; goto done; }
        if (wake_fd >= 0 && read(wake_fd, &wake, sizeof(wake)) < 0) {}
        if (queue_count)
        {
            params->event = queue[queue_head];
            queue_head = (queue_head + 1) % NOTIFY_QUEUE_MAX;
            queue_count--;
            goto done;
        }
        if (!bus || !p_dbus_connection_read_write(bus, 0))
        {
            params->err = ERROR_BROKEN_PIPE;
            goto done;
        }
        for (i = 0; i < 64 && p_dbus_connection_get_dispatch_status(bus) == DBUS_DISPATCH_DATA_REMAINS &&
             (msg = p_dbus_connection_pop_message(bus)); i++)
        {
            handle_message_locked(msg);
            p_dbus_message_unref(msg);
        }
        p_dbus_connection_flush(bus);
        if (queue_count)
        {
            params->event = queue[queue_head];
            queue_head = (queue_head + 1) % NOTIFY_QUEUE_MAX;
            queue_count--;
            goto done;
        }
        if (p_dbus_connection_get_dispatch_status(bus) == DBUS_DISPATCH_DATA_REMAINS)
        {
            pthread_mutex_unlock(&mutex);
            continue;
        }
        fds[0].fd = wake_fd;
        fds[1].fd = -1;
        if (!p_dbus_connection_get_unix_fd(bus, &fds[1].fd))
        {
            params->err = ERROR_BROKEN_PIPE;
            goto done;
        }
        fds[0].events = fds[1].events = POLLIN;
        fds[0].revents = fds[1].revents = 0;
        pthread_mutex_unlock(&mutex);

        ret = poll(fds, ARRAY_SIZE(fds), -1);
        if (ret < 0 && errno == EINTR) continue;
        if (ret < 0 || ((fds[0].revents | fds[1].revents) & (POLLERR | POLLHUP | POLLNVAL)))
        {
            params->err = ERROR_BROKEN_PIPE;
            return STATUS_SUCCESS;
        }
    }
done:
    pthread_mutex_unlock(&mutex);
    return STATUS_SUCCESS;
}

NTSTATUS notify_wake(void *args)
{
    pthread_mutex_lock(&mutex);
    stopping = TRUE;
    wake_locked();
    pthread_mutex_unlock(&mutex);
    ((struct init_params *)args)->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

NTSTATUS notify_stop(void *args)
{
    pthread_mutex_lock(&mutex);
    if (bus) { p_dbus_connection_close(bus); p_dbus_connection_unref(bus); bus = NULL; }
    if (wake_fd >= 0) { close(wake_fd); wake_fd = -1; }
    queue_head = queue_count = 0;
    ((struct init_params *)args)->err = ERROR_SUCCESS;
    pthread_mutex_unlock(&mutex);
    return STATUS_SUCCESS;
}

NTSTATUS notify_signal(void *args)
{
    struct notify_signal_params *params = args;

    pthread_mutex_lock(&mutex);
    if (!bus || !p_dbus_connection_get_is_connected(bus))
    {
        params->err = ERROR_NOT_CONNECTED;
        pthread_mutex_unlock(&mutex);
        return STATUS_SUCCESS;
    }
    if (params->kind == 1)
        emit_closed_locked(params->id, params->reason);
    else if (params->kind == 2)
        emit_action_locked(params->id, params->action);
    p_dbus_connection_flush(bus);
    params->err = ERROR_SUCCESS;
    pthread_mutex_unlock(&mutex);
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
