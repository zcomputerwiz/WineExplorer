/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * StatusNotifierWatcher/Host and dbusmenu. No GTK dependency or state polling.
 */
#if 0
#pragma makedep unix
#endif
#include "config.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <pthread.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <glob.h>
#include <unistd.h>
#ifndef O_PATH
#define O_PATH 010000000
#endif
#include <poll.h>
#include <errno.h>
#include <stdint.h>
#include <sys/eventfd.h>
#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <winerror.h>
#include "wexhost_unix.h"
#include "wine/debug.h"
WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

#ifdef SONAME_LIBDBUS_1
#include <dbus/dbus.h>
#define DBUS_FUNCS \
    X(dbus_threads_init_default) X(dbus_bus_get_private) X(dbus_bus_request_name) \
    X(dbus_bus_get_unique_name) X(dbus_bus_add_match) X(dbus_connection_set_exit_on_disconnect) \
    X(dbus_connection_close) X(dbus_connection_unref) X(dbus_connection_read_write) \
    X(dbus_connection_pop_message) X(dbus_connection_send) X(dbus_connection_flush) \
    X(dbus_connection_send_with_reply_and_block) X(dbus_message_new_method_call) \
    X(dbus_message_new_method_return) X(dbus_message_new_error) X(dbus_message_new_signal) \
    X(dbus_message_unref) X(dbus_message_append_args) X(dbus_message_get_sender) \
    X(dbus_message_get_path) X(dbus_message_get_interface) X(dbus_message_get_member) \
    X(dbus_message_get_type) X(dbus_message_set_no_reply) X(dbus_error_init) X(dbus_error_free) \
    X(dbus_message_iter_init) X(dbus_message_iter_init_append) X(dbus_message_iter_next) \
    X(dbus_message_iter_recurse) X(dbus_message_iter_get_arg_type) X(dbus_message_iter_get_basic) \
    X(dbus_message_iter_get_fixed_array) X(dbus_message_iter_append_basic) \
    X(dbus_message_iter_open_container) X(dbus_message_iter_close_container) \
    X(dbus_validate_bus_name) X(dbus_validate_path) X(dbus_connection_get_unix_fd) \
    X(dbus_connection_get_dispatch_status)
#define X(f) static typeof(f) *p_##f;
DBUS_FUNCS
#undef X
#define WATCHER "org.kde.StatusNotifierWatcher"
#define WATCH_PATH "/StatusNotifierWatcher"
#define ITEM_IFACE "org.kde.StatusNotifierItem"
#define PROPS "org.freedesktop.DBus.Properties"
#define MENU_IFACE "com.canonical.dbusmenu"
#define ITEM_MAX 128
struct item
{
    DWORD token;
    BOOL dirty, removed;
    char service[256], owner[256], path[256], menu[256];
    WEX_TRAY_ITEM data;
};
static struct item items[ITEM_MAX];
static DBusConnection *bus;
static int wake_fd = -1;
static BOOL stopping;
static BOOL watcher;
static DWORD next_token;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static void copy_string(char *dst, const char *src, size_t size)
{
    snprintf(dst, size, "%s", src ? src : "");
}
static const char *string_value(DBusMessageIter *it)
{
    const char *s = "";
    int type = p_dbus_message_iter_get_arg_type(it);
    if (type == DBUS_TYPE_STRING || type == DBUS_TYPE_OBJECT_PATH)
        p_dbus_message_iter_get_basic(it, &s);
    return s;
}
static int int_value(DBusMessageIter *it, int fallback)
{
    dbus_int32_t n;
    if (p_dbus_message_iter_get_arg_type(it) != DBUS_TYPE_INT32) return fallback;
    p_dbus_message_iter_get_basic(it, &n);
    return n;
}
static BOOL bool_value(DBusMessageIter *it, BOOL fallback)
{
    dbus_bool_t n;
    if (p_dbus_message_iter_get_arg_type(it) != DBUS_TYPE_BOOLEAN) return fallback;
    p_dbus_message_iter_get_basic(it, &n);
    return n;
}
static DBusMessage *call(DBusMessage *msg)
{
    DBusMessage *reply;
    DBusError error;
    if (!msg) return NULL;
    p_dbus_error_init(&error);
    reply = p_dbus_connection_send_with_reply_and_block(bus, msg, 1500, &error);
    if (!reply) TRACE("tray D-Bus: %s\n", error.message ? error.message : "no reply");
    p_dbus_error_free(&error);
    p_dbus_message_unref(msg);
    return reply;
}
static void send_message(DBusMessage *msg)
{
    if (!msg) return;
    p_dbus_connection_send(bus, msg, NULL);
    p_dbus_message_unref(msg);
}
static void signal_item(const char *member, struct item *item)
{
    DBusMessage *msg = p_dbus_message_new_signal(WATCH_PATH, WATCHER, member);
    char identity[520];
    const char *s = identity;
    snprintf(identity, sizeof(identity), "%s%s", item->service, item->path);
    if (msg) p_dbus_message_append_args(msg, DBUS_TYPE_STRING, &s, DBUS_TYPE_INVALID);
    send_message(msg);
}
static void register_item(const char *service, const char *sender)
{
    char dest[256], path[256];
    struct item *item = NULL;
    DBusMessage *msg, *reply;
    DBusMessageIter it;
    const char *arg;
    unsigned int i;
    if (!service || !sender) return;
    if (*service == '/')
    {
        copy_string(dest, sender, sizeof(dest));
        copy_string(path, service, sizeof(path));
    }
    else
    {
        const char *slash = strchr(service, '/');
        snprintf(dest, sizeof(dest), "%.*s", (int)(slash ? slash - service : strlen(service)), service);
        copy_string(path, slash ? slash : "/StatusNotifierItem", sizeof(path));
    }
    if (!p_dbus_validate_bus_name(dest, NULL) || !p_dbus_validate_path(path, NULL)) return;
    for (i = 0; i < ITEM_MAX; i++)
    {
        if (items[i].token && !strcmp(items[i].service, dest) && !strcmp(items[i].path, path)) return;
        if (!items[i].token && !item) item = &items[i];
    }
    if (!item) return;
    /* Bind lifetime and signal matching to the unique bus owner, never just a
     * reusable well-known name (libayatana normally registers such a name). */
    msg = p_dbus_message_new_method_call(DBUS_SERVICE_DBUS, DBUS_PATH_DBUS, DBUS_INTERFACE_DBUS, "GetNameOwner");
    arg = dest;
    if (msg) p_dbus_message_append_args(msg, DBUS_TYPE_STRING, &arg, DBUS_TYPE_INVALID);
    if (!(reply = call(msg))) return;
    if (p_dbus_message_iter_init(reply, &it)) copy_string(item->owner, string_value(&it), sizeof(item->owner));
    p_dbus_message_unref(reply);
    if (!item->owner[0]) return;
    item->token = ++next_token;
    copy_string(item->service, dest, sizeof(item->service));
    copy_string(item->path, path, sizeof(item->path));
    item->dirty = TRUE;
    if (watcher) signal_item("StatusNotifierItemRegistered", item);
}
static void append_property(DBusMessageIter *out, const char *name)
{
    DBusMessageIter array;
    dbus_bool_t yes = TRUE;
    dbus_int32_t version = 0;
    unsigned int i;
    if (!strcmp(name, "RegisteredStatusNotifierItems"))
    {
        p_dbus_message_iter_open_container(out, DBUS_TYPE_ARRAY, "s", &array);
        for (i = 0; i < ITEM_MAX; i++) if (items[i].token && !items[i].removed)
        {
            char identity[520];
            const char *s = identity;
            snprintf(identity, sizeof(identity), "%s%s", items[i].service, items[i].path);
            p_dbus_message_iter_append_basic(&array, DBUS_TYPE_STRING, &s);
        }
        p_dbus_message_iter_close_container(out, &array);
    }
    else if (!strcmp(name, "ProtocolVersion")) p_dbus_message_iter_append_basic(out, DBUS_TYPE_INT32, &version);
    else p_dbus_message_iter_append_basic(out, DBUS_TYPE_BOOLEAN, &yes);
}
static const char *property_signature(const char *name)
{
    if (!strcmp(name, "RegisteredStatusNotifierItems")) return "as";
    if (!strcmp(name, "ProtocolVersion")) return "i";
    if (!strcmp(name, "IsStatusNotifierHostRegistered")) return "b";
    return NULL;
}
static void watcher_method(DBusMessage *msg)
{
    const char *iface = p_dbus_message_get_interface(msg), *member = p_dbus_message_get_member(msg);
    DBusMessage *reply = NULL;
    DBusMessageIter it, out, var, array, dict;
    if (!iface || !member) return;
    if (!strcmp(iface, "org.freedesktop.DBus.Introspectable") && !strcmp(member, "Introspect"))
    {
        const char *xml = "<node><interface name='org.kde.StatusNotifierWatcher'>"
            "<method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method>"
            "<method name='RegisterStatusNotifierHost'><arg type='s' direction='in'/></method>"
            "<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
            "<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
            "<property name='ProtocolVersion' type='i' access='read'/>"
            "<signal name='StatusNotifierItemRegistered'><arg type='s'/></signal>"
            "<signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal>"
            "<signal name='StatusNotifierHostRegistered'/></interface>"
            "<interface name='org.freedesktop.DBus.Properties'>"
            "<method name='Get'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='out'/></method>"
            "<method name='GetAll'><arg type='s' direction='in'/><arg type='a{sv}' direction='out'/></method>"
            "</interface></node>";
        reply = p_dbus_message_new_method_return(msg);
        if (reply) p_dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
        send_message(reply); return;
    }
    if (!strcmp(iface, WATCHER) &&
        (!strcmp(member, "RegisterStatusNotifierItem") || !strcmp(member, "RegisterStatusNotifierHost")))
    {
        const char *service = NULL;
        if (p_dbus_message_iter_init(msg, &it) && p_dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING)
            service = string_value(&it);
        if (!service) { send_message(p_dbus_message_new_error(msg, DBUS_ERROR_INVALID_ARGS, "Expected service or object path")); return; }
        /* Registration reply precedes GetAll, so the client can dispatch our property calls. */
        send_message(p_dbus_message_new_method_return(msg));
        p_dbus_connection_flush(bus);
        if (!strcmp(member, "RegisterStatusNotifierItem")) register_item(service, p_dbus_message_get_sender(msg));
        return;
    }
    if (!strcmp(iface, PROPS) && p_dbus_message_iter_init(msg, &it) && !strcmp(string_value(&it), WATCHER))
    {
        if (!strcmp(member, "Get"))
        {
            const char *name, *signature;
            p_dbus_message_iter_next(&it);
            name = string_value(&it);
            if (!(signature = property_signature(name)))
                reply = p_dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_PROPERTY, "Unknown watcher property");
            else
            {
                reply = p_dbus_message_new_method_return(msg);
                p_dbus_message_iter_init_append(reply, &out);
                p_dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, signature, &var);
                append_property(&var, name);
                p_dbus_message_iter_close_container(&out, &var);
            }
        }
        else if (!strcmp(member, "GetAll"))
        {
            static const char *names[] = {"RegisteredStatusNotifierItems", "IsStatusNotifierHostRegistered", "ProtocolVersion"};
            unsigned int i;
            reply = p_dbus_message_new_method_return(msg);
            p_dbus_message_iter_init_append(reply, &out);
            p_dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "{sv}", &array);
            for (i = 0; i < ARRAY_SIZE(names); i++)
            {
                p_dbus_message_iter_open_container(&array, DBUS_TYPE_DICT_ENTRY, NULL, &dict);
                p_dbus_message_iter_append_basic(&dict, DBUS_TYPE_STRING, &names[i]);
                p_dbus_message_iter_open_container(&dict, DBUS_TYPE_VARIANT, property_signature(names[i]), &var);
                append_property(&var, names[i]);
                p_dbus_message_iter_close_container(&dict, &var);
                p_dbus_message_iter_close_container(&array, &dict);
            }
            p_dbus_message_iter_close_container(&out, &array);
        }
    }
    if (!reply) reply = p_dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_METHOD, "Unknown watcher method");
    send_message(reply);
}
static void handle_message(DBusMessage *msg)
{
    const char *member = p_dbus_message_get_member(msg), *iface = p_dbus_message_get_interface(msg);
    const char *sender = p_dbus_message_get_sender(msg), *path = p_dbus_message_get_path(msg);
    DBusMessageIter it;
    unsigned int i;
    if (!member || !iface) return;
    if (watcher && path && !strcmp(path, WATCH_PATH) && p_dbus_message_get_type(msg) == DBUS_MESSAGE_TYPE_METHOD_CALL)
    { watcher_method(msg); return; }
    if (p_dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_SIGNAL) return;
    if (!strcmp(iface, DBUS_INTERFACE_DBUS) && !strcmp(member, "NameOwnerChanged") && p_dbus_message_iter_init(msg, &it))
    {
        const char *name = string_value(&it), *old, *now;
        p_dbus_message_iter_next(&it); old = string_value(&it);
        p_dbus_message_iter_next(&it); now = string_value(&it);
        for (i = 0; i < ITEM_MAX; i++) if (items[i].token && !items[i].removed &&
            ((!strcmp(items[i].owner, name) && !*now) || (!strcmp(items[i].service, name) && strcmp(old, now))))
        {
            items[i].removed = TRUE;
            if (watcher) signal_item("StatusNotifierItemUnregistered", &items[i]);
        }
    }
    else if (!strcmp(iface, WATCHER) && !strcmp(member, "StatusNotifierItemRegistered") && !watcher && p_dbus_message_iter_init(msg, &it))
        register_item(string_value(&it), sender);
    else if (!strcmp(iface, WATCHER) && !strcmp(member, "StatusNotifierItemUnregistered") && !watcher && p_dbus_message_iter_init(msg, &it))
    {
        const char *identity = string_value(&it);
        for (i = 0; i < ITEM_MAX; i++) if (items[i].token)
        {
            char key[520];
            snprintf(key, sizeof(key), "%s%s", items[i].service, items[i].path);
            if (!strcmp(key, identity)) items[i].removed = TRUE;
        }
    }
    else if ((!strcmp(iface, ITEM_IFACE) || !strcmp(iface, PROPS)) && sender && path)
        for (i = 0; i < ITEM_MAX; i++) if (items[i].token && !strcmp(items[i].owner, sender) && !strcmp(items[i].path, path)) items[i].dirty = TRUE;
}
/* Prefer the smallest supplied pixmap at least 24 px wide, otherwise the
 * largest smaller one; reject inconsistent lengths before reading pixels. */
static void pixmap(DBusMessageIter *value, WEX_TRAY_ITEM *data)
{
    DBusMessageIter array, entry, bytes;
    int score = 0x7fffffff;
    if (p_dbus_message_iter_get_arg_type(value) != DBUS_TYPE_ARRAY) return;
    p_dbus_message_iter_recurse(value, &array);
    while (p_dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_STRUCT)
    {
        const unsigned char *pixels;
        int width, height, length, rank;
        unsigned int x, y;
        p_dbus_message_iter_recurse(&array, &entry);
        width = int_value(&entry, 0); p_dbus_message_iter_next(&entry);
        height = int_value(&entry, 0); p_dbus_message_iter_next(&entry);
        if (width > 0 && height > 0 && width <= 1024 && height <= 1024 && p_dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_ARRAY)
        {
            p_dbus_message_iter_recurse(&entry, &bytes);
            pixels = NULL; length = 0;
            if (p_dbus_message_iter_get_arg_type(&bytes) == DBUS_TYPE_BYTE)
                p_dbus_message_iter_get_fixed_array(&bytes, &pixels, &length);
            rank = width >= 24 ? width - 24 : 2048 - width;
            if (length == width * height * 4 && rank < score)
            {
                score = rank;
                data->width = min(width, 64); data->height = min(height, 64);
                for (y = 0; y < data->height; y++) for (x = 0; x < data->width; x++)
                {
                    const unsigned char *p = pixels + 4 * ((y * height / data->height) * width + x * width / data->width);
                    data->pixels[y * data->width + x] = ((DWORD)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
                }
            }
        }
        p_dbus_message_iter_next(&array);
    }
}

/* Shared safe icon loader for tray icons, notifications, and Linux Start menu entries (N2, S4, S6):
 * - Opens each candidate ONCE with O_PATH | O_CLOEXEC, checks fstat S_ISREG and size <= 4 MiB,
 *   reopens that exact descriptor via /proc/self/fd/N, verifies device/inode match, reads at most
 *   4 MiB into memory, and decodes strictly from memory.
 * - Checks dimensions before decoding (<= 1024 x 1024 for raster and intrinsic SVG sizes).
 * - Renders SVGs with librsvg directly into a bounded Cairo ARGB32 surface with no base URI and
 *   no external references, XML entities, DOCTYPE, XInclude, @import, or non-fragment url()/href.
 * - Searches icon theme size directories ordered by the requested target_size (24 preserves the
 *   tray's original order; 48 prefers 48x48 first).
 * - Remembers missing bare icon names for 30 seconds in a bounded negative cache.
 * Output pixels are straight-alpha ARGB32 (matching WEX_TRAY_ITEM and wex_icon_from_argb). */
#define WEX_ICON_MAX_BYTES      (4 * 1024 * 1024)
#define WEX_ICON_MAX_SOURCE_DIM 1024
#define WEX_ICON_MISS_MAX       64
#define WEX_ICON_MISS_TTL_SEC   30

static pthread_once_t pixbuf_once = PTHREAD_ONCE_INIT;
static void *(*p_gdk_pixbuf_loader_new)(void);
static int (*p_gdk_pixbuf_loader_write)(void *, const unsigned char *, size_t, void **);
static int (*p_gdk_pixbuf_loader_close)(void *, void **);
static void (*p_gdk_pixbuf_loader_set_size)(void *, int, int);
static void *(*p_gdk_pixbuf_loader_get_pixbuf)(void *);
static void *(*p_gdk_pixbuf_loader_get_format)(void *);
static char *(*p_gdk_pixbuf_format_get_name)(void *);
static int (*p_gdk_pixbuf_width)(void *), (*p_gdk_pixbuf_height)(void *);
static int (*p_gdk_pixbuf_stride)(void *), (*p_gdk_pixbuf_channels)(void *);
static unsigned char *(*p_gdk_pixbuf_pixels)(void *);
static void (*p_g_object_unref_pb)(void *), (*p_g_error_free_pb)(void *), (*p_g_free_pb)(void *);
static unsigned long (*p_g_signal_connect_data)(void *, const char *, void (*)(void), void *, void *, int);

static void load_pixbuf_once(void)
{
    void *pb = dlopen("libgdk_pixbuf-2.0.so.0", RTLD_NOW);
    void *gobj = dlopen("libgobject-2.0.so.0", RTLD_NOW);
    if (!pb || !gobj) return;
    p_gdk_pixbuf_loader_new = dlsym(pb, "gdk_pixbuf_loader_new");
    p_gdk_pixbuf_loader_write = dlsym(pb, "gdk_pixbuf_loader_write");
    p_gdk_pixbuf_loader_close = dlsym(pb, "gdk_pixbuf_loader_close");
    p_gdk_pixbuf_loader_set_size = dlsym(pb, "gdk_pixbuf_loader_set_size");
    p_gdk_pixbuf_loader_get_pixbuf = dlsym(pb, "gdk_pixbuf_loader_get_pixbuf");
    p_gdk_pixbuf_loader_get_format = dlsym(pb, "gdk_pixbuf_loader_get_format");
    p_gdk_pixbuf_format_get_name = dlsym(pb, "gdk_pixbuf_format_get_name");
    p_gdk_pixbuf_width = dlsym(pb, "gdk_pixbuf_get_width");
    p_gdk_pixbuf_height = dlsym(pb, "gdk_pixbuf_get_height");
    p_gdk_pixbuf_stride = dlsym(pb, "gdk_pixbuf_get_rowstride");
    p_gdk_pixbuf_channels = dlsym(pb, "gdk_pixbuf_get_n_channels");
    p_gdk_pixbuf_pixels = dlsym(pb, "gdk_pixbuf_get_pixels");
    p_g_object_unref_pb = dlsym(gobj, "g_object_unref");
    p_g_signal_connect_data = dlsym(gobj, "g_signal_connect_data");
    p_g_error_free_pb = dlsym(pb, "g_error_free");
    {
        void *glib = dlopen("libglib-2.0.so.0", RTLD_NOW);
        if (glib)
        {
            if (!p_g_error_free_pb) p_g_error_free_pb = dlsym(glib, "g_error_free");
            p_g_free_pb = dlsym(glib, "g_free");
        }
    }
}

struct wex_rsvg_rect { double x, y, width, height; };
static pthread_once_t rsvg_once = PTHREAD_ONCE_INIT;
static void *(*p_rsvg_new_from_data)(const unsigned char *, size_t, void **);
static void (*p_rsvg_set_base_uri)(void *, const char *);
static int (*p_rsvg_get_intrinsic_size)(void *, double *, double *);
static int (*p_rsvg_render_document)(void *, void *, const struct wex_rsvg_rect *, void **);
static void *(*p_cairo_image_surface_create)(int, int, int);
static void (*p_cairo_surface_flush)(void *);
static unsigned char *(*p_cairo_image_surface_get_data)(void *);
static int (*p_cairo_image_surface_get_stride)(void *);
static void (*p_cairo_surface_destroy)(void *);
static void *(*p_cairo_create)(void *);
static void (*p_cairo_destroy)(void *);
static void (*p_rsvg_g_object_unref)(void *);
static void (*p_rsvg_g_error_free)(void *);

static void load_rsvg_once(void)
{
    void *rsvg = dlopen("librsvg-2.so.2", RTLD_NOW);
    void *cairo = dlopen("libcairo.so.2", RTLD_NOW);
    void *gobj = dlopen("libgobject-2.0.so.0", RTLD_NOW);
    void *glib = dlopen("libglib-2.0.so.0", RTLD_NOW);
    if (!rsvg || !cairo || !gobj || !glib) return;
    p_rsvg_new_from_data = dlsym(rsvg, "rsvg_handle_new_from_data");
    p_rsvg_set_base_uri = dlsym(rsvg, "rsvg_handle_set_base_uri");
    p_rsvg_get_intrinsic_size = dlsym(rsvg, "rsvg_handle_get_intrinsic_size_in_pixels");
    p_rsvg_render_document = dlsym(rsvg, "rsvg_handle_render_document");
    p_cairo_image_surface_create = dlsym(cairo, "cairo_image_surface_create");
    p_cairo_surface_flush = dlsym(cairo, "cairo_surface_flush");
    p_cairo_image_surface_get_data = dlsym(cairo, "cairo_image_surface_get_data");
    p_cairo_image_surface_get_stride = dlsym(cairo, "cairo_image_surface_get_stride");
    p_cairo_surface_destroy = dlsym(cairo, "cairo_surface_destroy");
    p_cairo_create = dlsym(cairo, "cairo_create");
    p_cairo_destroy = dlsym(cairo, "cairo_destroy");
    p_rsvg_g_object_unref = dlsym(gobj, "g_object_unref");
    p_rsvg_g_error_free = dlsym(glib, "g_error_free");
}

static BOOL is_ident_char(unsigned char c)
{
    return isalnum(c) || c == '-' || c == '_' || c == ':';
}

static BOOL match_ci(const unsigned char *buf, size_t len, size_t pos, const char *lit)
{
    size_t k = 0;
    while (lit[k])
    {
        if (pos + k >= len) return FALSE;
        if (tolower(buf[pos + k]) != tolower((unsigned char)lit[k])) return FALSE;
        k++;
    }
    return TRUE;
}

static BOOL svg_looks_like(const unsigned char *buf, size_t len)
{
    size_t i = 0, limit;
    if (len >= 3 && buf[0] == 0xef && buf[1] == 0xbb && buf[2] == 0xbf) i = 3;
    limit = len < 1024 ? len : 1024;
    while (i < limit)
    {
        while (i < limit && isspace(buf[i])) i++;
        if (i + 4 <= len && !memcmp(buf + i, "<!--", 4))
        {
            const unsigned char *end = memmem(buf + i + 4, len - (i + 4), "-->", 3);
            if (!end) return FALSE;
            i = (size_t)(end - buf) + 3;
            continue;
        }
        if (match_ci(buf, len, i, "<svg") || match_ci(buf, len, i, "<?xml") ||
            match_ci(buf, len, i, "<!doctype svg")) return TRUE;
        return FALSE;
    }
    return FALSE;
}

/* C1: reject XML entities, DOCTYPE with an internal subset ('[' before '>'),
 * XInclude, foreignObject, CSS @import, non-fragment url(...), and non-fragment
 * href/xlink:href/src attribute values. Plain "<!DOCTYPE svg PUBLIC ...>" lines
 * without '[' and xmlns namespace URIs are allowed. */
static BOOL svg_has_forbidden_ref(const unsigned char *buf, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++)
    {
        unsigned char c = buf[i];
        if (c == '<')
        {
            if (match_ci(buf, len, i, "<!entity") ||
                match_ci(buf, len, i, "<xi:include") ||
                match_ci(buf, len, i, "<foreignobject"))
                return TRUE;
            if (match_ci(buf, len, i, "<!doctype"))
            {
                size_t j = i + 9;
                while (j < len && buf[j] != '>')
                {
                    if (buf[j] == '[') return TRUE;
                    j++;
                }
                if (j >= len) return TRUE;
            }
        }
        else if (c == '@' && match_ci(buf, len, i, "@import"))
        {
            return TRUE;
        }
        else if ((c == 'u' || c == 'U') && match_ci(buf, len, i, "url(") &&
                 (i == 0 || (!isalnum(buf[i - 1]) && buf[i - 1] != '-' && buf[i - 1] != '_')))
        {
            size_t j = i + 4;
            while (j < len && isspace(buf[j])) j++;
            if (j < len && (buf[j] == '"' || buf[j] == '\'')) j++;
            while (j < len && isspace(buf[j])) j++;
            if (j >= len || buf[j] != '#') return TRUE;
        }
        else if (i > 0 && !is_ident_char(buf[i - 1]) &&
                 (c == 'h' || c == 'H' || c == 'x' || c == 'X' || c == 's' || c == 'S'))
        {
            size_t name_len = 0;
            if (match_ci(buf, len, i, "xlink:href")) name_len = 10;
            else if (match_ci(buf, len, i, "href")) name_len = 4;
            else if (match_ci(buf, len, i, "src")) name_len = 3;
            if (name_len)
            {
                size_t j = i + name_len;
                while (j < len && isspace(buf[j])) j++;
                if (j < len && buf[j] == '=')
                {
                    j++;
                    while (j < len && isspace(buf[j])) j++;
                    if (j < len && (buf[j] == '"' || buf[j] == '\'')) j++;
                    while (j < len && isspace(buf[j])) j++;
                    if (j >= len || buf[j] != '#') return TRUE;
                }
            }
        }
    }
    return FALSE;
}

static void fit_icon_size(double sw, double sh, int target_size, UINT max_dim, UINT *dw, UINT *dh)
{
    double scale, w, h;
    if (sw <= 0 || sh <= 0) { *dw = *dh = 0; return; }
    if (target_size > (int)max_dim) target_size = (int)max_dim;
    scale = (sw >= sh) ? ((double)target_size / sw) : ((double)target_size / sh);
    w = sw * scale;
    h = sh * scale;
    if (w < 1.0) w = 1.0;
    if (h < 1.0) h = 1.0;
    if (w > (double)max_dim) w = (double)max_dim;
    if (h > (double)max_dim) h = (double)max_dim;
    *dw = (UINT)(w + 0.5);
    *dh = (UINT)(h + 0.5);
    if (!*dw) *dw = 1;
    if (!*dh) *dh = 1;
}

static BOOL decode_svg_mem(const unsigned char *buf, size_t len, int target_size,
                           DWORD *pixels_out, UINT max_dim, UINT *out_w, UINT *out_h)
{
    void *handle, *surface, *cr, *err = NULL;
    double sw = 0, sh = 0;
    UINT dw = (UINT)target_size, dh = (UINT)target_size, x, y;
    struct wex_rsvg_rect vp;
    unsigned char *data;
    int stride;

    if (svg_has_forbidden_ref(buf, len)) return FALSE;
    pthread_once(&rsvg_once, load_rsvg_once);
    if (!p_rsvg_new_from_data || !p_rsvg_set_base_uri || !p_rsvg_get_intrinsic_size ||
        !p_rsvg_render_document || !p_cairo_image_surface_create || !p_cairo_surface_flush ||
        !p_cairo_image_surface_get_data || !p_cairo_image_surface_get_stride ||
        !p_cairo_surface_destroy || !p_cairo_create || !p_cairo_destroy ||
        !p_rsvg_g_object_unref || !p_rsvg_g_error_free)
        return FALSE;

    handle = p_rsvg_new_from_data(buf, len, &err);
    if (err) { p_rsvg_g_error_free(err); err = NULL; }
    if (!handle) return FALSE;
    /* rsvg_handle_new_from_data leaves base_uri unset (calling set_base_uri(NULL) triggers a CRITICAL in librsvg). */

    if (p_rsvg_get_intrinsic_size(handle, &sw, &sh))
    {
        /* C1: SVG is always rendered into a surface of at most 64x64, so any finite positive size is safe. */
        if (!isfinite(sw) || !isfinite(sh) || sw <= 0.0 || sh <= 0.0)
        {
            p_rsvg_g_object_unref(handle);
            return FALSE;
        }
        fit_icon_size(sw, sh, target_size, max_dim, &dw, &dh);
    }
    if (!dw || !dh || dw > max_dim || dh > max_dim)
    {
        p_rsvg_g_object_unref(handle);
        return FALSE;
    }

    surface = p_cairo_image_surface_create(0 /* CAIRO_FORMAT_ARGB32 */, (int)dw, (int)dh);
    cr = surface ? p_cairo_create(surface) : NULL;
    if (!surface || !cr)
    {
        if (cr) p_cairo_destroy(cr);
        if (surface) p_cairo_surface_destroy(surface);
        p_rsvg_g_object_unref(handle);
        return FALSE;
    }

    vp.x = 0.0;
    vp.y = 0.0;
    vp.width = (double)dw;
    vp.height = (double)dh;
    if (!p_rsvg_render_document(handle, cr, &vp, &err))
    {
        if (err) p_rsvg_g_error_free(err);
        p_cairo_destroy(cr);
        p_cairo_surface_destroy(surface);
        p_rsvg_g_object_unref(handle);
        return FALSE;
    }
    if (err) p_rsvg_g_error_free(err);
    p_cairo_surface_flush(surface);
    data = p_cairo_image_surface_get_data(surface);
    stride = p_cairo_image_surface_get_stride(surface);
    if (!data || stride <= 0)
    {
        p_cairo_destroy(cr);
        p_cairo_surface_destroy(surface);
        p_rsvg_g_object_unref(handle);
        return FALSE;
    }
    for (y = 0; y < dh; y++)
    {
        const uint32_t *row = (const uint32_t *)(data + (size_t)y * (size_t)stride);
        for (x = 0; x < dw; x++)
        {
            uint32_t px = row[x];
            unsigned int a = (px >> 24) & 0xff;
            unsigned int r = (px >> 16) & 0xff;
            unsigned int g = (px >> 8) & 0xff;
            unsigned int b = px & 0xff;
            if (a > 0 && a < 255)
            {
                r = (r * 255 + a / 2) / a; if (r > 255) r = 255;
                g = (g * 255 + a / 2) / a; if (g > 255) g = 255;
                b = (b * 255 + a / 2) / a; if (b > 255) b = 255;
            }
            pixels_out[y * dw + x] = ((DWORD)a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    *out_w = dw;
    *out_h = dh;
    p_cairo_destroy(cr);
    p_cairo_surface_destroy(surface);
    p_rsvg_g_object_unref(handle);
    return TRUE;
}

/* C2: allow only PNG and XPM for theme icons, plus GIF, BMP and JPEG for an
 * explicit absolute path given by a program. Check magic bytes AND header
 * dimensions strictly before gdk-pixbuf ever creates a loader (so TIFF, ICNS,
 * ANI, TGA, etc. are never handed to any loader module). */
static BOOL check_raster_format_and_dims(const unsigned char *buf, size_t len, BOOL allow_extra)
{
    /* PNG: 8-byte signature + length(4) + "IHDR"(4) + width(4 BE) + height(4 BE) */
    if (len >= 24 && !memcmp(buf, "\x89PNG\r\n\x1a\n", 8) && !memcmp(buf + 12, "IHDR", 4))
    {
        uint32_t w = ((uint32_t)buf[16] << 24) | ((uint32_t)buf[17] << 16) | ((uint32_t)buf[18] << 8) | buf[19];
        uint32_t h = ((uint32_t)buf[20] << 24) | ((uint32_t)buf[21] << 16) | ((uint32_t)buf[22] << 8) | buf[23];
        return w > 0 && h > 0 && w <= WEX_ICON_MAX_SOURCE_DIM && h <= WEX_ICON_MAX_SOURCE_DIM;
    }
    /* XPM: leading XPM header comment (after optional whitespace), check "<w> <h> <colors> <cpp>" */
    {
        size_t i = 0;
        while (i < len && isspace(buf[i])) i++;
        if (i + 9 <= len && !memcmp(buf + i, "/* XPM */", 9))
        {
            const unsigned char *q = memchr(buf + i + 9, '"', len - (i + 9));
            int w = 0, h = 0, colors = 0, cpp = 0;
            if (!q) return FALSE;
            q++;
            {
                char hdr[128];
                size_t avail = len - (size_t)(q - buf);
                if (avail >= sizeof(hdr)) avail = sizeof(hdr) - 1;
                memcpy(hdr, q, avail);
                hdr[avail] = 0;
                if (sscanf(hdr, "%d %d %d %d", &w, &h, &colors, &cpp) != 4) return FALSE;
            }
            return w > 0 && h > 0 && w <= WEX_ICON_MAX_SOURCE_DIM && h <= WEX_ICON_MAX_SOURCE_DIM &&
                   colors > 0 && colors <= 65536 && cpp > 0 && cpp <= 8;
        }
    }
    if (!allow_extra) return FALSE;

    /* GIF: "GIF87a" / "GIF89a" + width(2 LE) + height(2 LE) */
    if (len >= 10 && (!memcmp(buf, "GIF87a", 6) || !memcmp(buf, "GIF89a", 6)))
    {
        uint32_t w = (uint32_t)buf[6] | ((uint32_t)buf[7] << 8);
        uint32_t h = (uint32_t)buf[8] | ((uint32_t)buf[9] << 8);
        return w > 0 && h > 0 && w <= WEX_ICON_MAX_SOURCE_DIM && h <= WEX_ICON_MAX_SOURCE_DIM;
    }
    /* BMP: "BM" + ... + DIB header size(4) + width(4 LE) + height(4 LE) */
    if (len >= 26 && buf[0] == 'B' && buf[1] == 'M')
    {
        uint32_t dib = (uint32_t)buf[14] | ((uint32_t)buf[15] << 8) | ((uint32_t)buf[16] << 16) | ((uint32_t)buf[17] << 24);
        if (dib >= 40)
        {
            int32_t w = (int32_t)((uint32_t)buf[18] | ((uint32_t)buf[19] << 8) | ((uint32_t)buf[20] << 16) | ((uint32_t)buf[21] << 24));
            int32_t h = (int32_t)((uint32_t)buf[22] | ((uint32_t)buf[23] << 8) | ((uint32_t)buf[24] << 16) | ((uint32_t)buf[25] << 24));
            return w > 0 && h != 0 && w <= WEX_ICON_MAX_SOURCE_DIM &&
                   h != INT32_MIN && (h < 0 ? -h : h) <= WEX_ICON_MAX_SOURCE_DIM;
        }
        return FALSE;
    }
    /* JPEG: SOI (FF D8), scan markers until SOFn for height/width. */
    if (len >= 4 && buf[0] == 0xff && buf[1] == 0xd8)
    {
        size_t pos = 2;
        while (pos + 2 <= len)
        {
            unsigned char m;
            uint32_t seg_len;
            if (buf[pos] != 0xff) return FALSE;
            while (pos < len && buf[pos] == 0xff) pos++;
            if (pos >= len) return FALSE;
            m = buf[pos++];
            if (m == 0xd9 || m == 0xda) return FALSE; /* EOI or SOS before SOF */
            if ((m >= 0xd0 && m <= 0xd7) || m == 0x01 || m == 0x00) continue;
            if (pos + 2 > len) return FALSE;
            seg_len = ((uint32_t)buf[pos] << 8) | buf[pos + 1];
            if (seg_len < 2 || pos + seg_len > len) return FALSE;
            if ((m >= 0xc0 && m <= 0xc3) || (m >= 0xc5 && m <= 0xc7) ||
                (m >= 0xc9 && m <= 0xcb) || (m >= 0xcd && m <= 0xcf))
            {
                uint32_t h, w;
                if (seg_len < 7) return FALSE;
                h = ((uint32_t)buf[pos + 3] << 8) | buf[pos + 4];
                w = ((uint32_t)buf[pos + 5] << 8) | buf[pos + 6];
                return w > 0 && h > 0 && w <= WEX_ICON_MAX_SOURCE_DIM && h <= WEX_ICON_MAX_SOURCE_DIM;
            }
            pos += seg_len;
        }
        return FALSE;
    }
    return FALSE;
}

struct icon_loader_ctx
{
    int target_size;
    UINT max_dim;
    BOOL saw_size;
    BOOL rejected;
};

static void on_icon_size_prepared(void *loader, int width, int height, void *user_data)
{
    struct icon_loader_ctx *ctx = user_data;
    void *fmt;
    char *fmt_name = NULL;
    UINT dw = 0, dh = 0;

    ctx->saw_size = TRUE;
    if (p_gdk_pixbuf_loader_get_format && p_gdk_pixbuf_format_get_name &&
        (fmt = p_gdk_pixbuf_loader_get_format(loader)))
    {
        fmt_name = p_gdk_pixbuf_format_get_name(fmt);
        if (fmt_name)
        {
            BOOL is_svg = !strcasecmp(fmt_name, "svg");
            if (p_g_free_pb) p_g_free_pb(fmt_name);
            if (is_svg)
            {
                ctx->rejected = TRUE;
                p_gdk_pixbuf_loader_set_size(loader, 1, 1);
                return;
            }
        }
    }
    if (width <= 0 || height <= 0 || width > WEX_ICON_MAX_SOURCE_DIM || height > WEX_ICON_MAX_SOURCE_DIM)
    {
        ctx->rejected = TRUE;
        p_gdk_pixbuf_loader_set_size(loader, 1, 1);
        return;
    }
    fit_icon_size((double)width, (double)height, ctx->target_size, ctx->max_dim, &dw, &dh);
    p_gdk_pixbuf_loader_set_size(loader, (int)dw, (int)dh);
}

static BOOL decode_raster_mem(const unsigned char *buf, size_t len, int target_size,
                              DWORD *pixels_out, UINT max_dim, UINT *out_w, UINT *out_h, BOOL allow_extra)
{
    struct icon_loader_ctx ctx = { target_size, max_dim, FALSE, FALSE };
    void *loader, *image, *error = NULL;
    size_t offset = 0;
    unsigned int x, y, w, h, row, n;
    unsigned char *bytes;
    BOOL ok = TRUE;

    if (!check_raster_format_and_dims(buf, len, allow_extra)) return FALSE;
    pthread_once(&pixbuf_once, load_pixbuf_once);
    if (!p_gdk_pixbuf_loader_new || !p_gdk_pixbuf_loader_write || !p_gdk_pixbuf_loader_close ||
        !p_gdk_pixbuf_loader_set_size || !p_gdk_pixbuf_loader_get_pixbuf ||
        !p_gdk_pixbuf_width || !p_gdk_pixbuf_height || !p_gdk_pixbuf_stride ||
        !p_gdk_pixbuf_channels || !p_gdk_pixbuf_pixels || !p_g_object_unref_pb ||
        !p_g_signal_connect_data || !p_g_error_free_pb)
        return FALSE;

    if (!(loader = p_gdk_pixbuf_loader_new())) return FALSE;
    p_g_signal_connect_data(loader, "size-prepared", (void (*)(void))on_icon_size_prepared, &ctx, NULL, 0);

    while (offset < len)
    {
        size_t chunk = len - offset;
        if (chunk > 4096) chunk = 4096;
        if (!p_gdk_pixbuf_loader_write(loader, buf + offset, chunk, &error))
        {
            ok = FALSE;
            break;
        }
        offset += chunk;
        if (ctx.rejected)
        {
            ok = FALSE;
            break;
        }
    }
    if (error) { p_g_error_free_pb(error); error = NULL; }
    if (!p_gdk_pixbuf_loader_close(loader, &error)) ok = FALSE;
    if (error) p_g_error_free_pb(error);
    if (!ok || !ctx.saw_size || ctx.rejected)
    {
        p_g_object_unref_pb(loader);
        return FALSE;
    }

    image = p_gdk_pixbuf_loader_get_pixbuf(loader);
    if (!image) { p_g_object_unref_pb(loader); return FALSE; }
    w = p_gdk_pixbuf_width(image);
    h = p_gdk_pixbuf_height(image);
    row = p_gdk_pixbuf_stride(image);
    n = p_gdk_pixbuf_channels(image);
    bytes = p_gdk_pixbuf_pixels(image);
    if (!w || !h || w > max_dim || h > max_dim || (n != 3 && n != 4))
    {
        p_g_object_unref_pb(loader);
        return FALSE;
    }
    *out_w = w;
    *out_h = h;
    for (y = 0; y < h; y++) for (x = 0; x < w; x++)
    {
        const unsigned char *p = bytes + (size_t)y * row + (size_t)x * n;
        pixels_out[y * w + x] = ((DWORD)(n == 4 ? p[3] : 255) << 24) | (p[0] << 16) | (p[1] << 8) | p[2];
    }
    p_g_object_unref_pb(loader);
    return TRUE;
}

static BOOL decode_icon_file(const char *path, int target_size, DWORD *pixels_out,
                             UINT max_dim, UINT *out_w, UINT *out_h, BOOL allow_extra)
{
    struct stat st, st2;
    char fdpath[64];
    int path_fd, fd;
    unsigned char *buf = NULL;
    size_t cap, total = 0;
    BOOL ok = FALSE;

    if (!path || path[0] != '/' || !pixels_out || !out_w || !out_h || !max_dim) return FALSE;
    if (strstr(path, "/../") || (strlen(path) >= 3 && !strcmp(path + strlen(path) - 3, "/.."))) return FALSE;
    if (max_dim > 64) max_dim = 64;
    if (target_size < 8) target_size = 8;
    if ((UINT)target_size > max_dim) target_size = (int)max_dim;

    /* N2: open once with O_PATH | O_CLOEXEC, verify regular file & <= 4 MiB, reopen that exact fd. */
    path_fd = open(path, O_PATH | O_CLOEXEC);
    if (path_fd < 0) return FALSE;
    if (fstat(path_fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > WEX_ICON_MAX_BYTES)
    {
        close(path_fd);
        return FALSE;
    }
    snprintf(fdpath, sizeof(fdpath), "/proc/self/fd/%d", path_fd);
    fd = open(fdpath, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    close(path_fd);
    if (fd < 0) return FALSE;
    if (fstat(fd, &st2) != 0 || !S_ISREG(st2.st_mode) ||
        st2.st_dev != st.st_dev || st2.st_ino != st.st_ino ||
        st2.st_size <= 0 || st2.st_size > WEX_ICON_MAX_BYTES)
    {
        close(fd);
        return FALSE;
    }

    cap = (size_t)st2.st_size + 1;
    if (!(buf = malloc(cap))) { close(fd); return FALSE; }
    while (total < cap)
    {
        ssize_t n = read(fd, buf + total, cap - total);
        if (n < 0)
        {
            if (errno == EINTR) continue;
            goto done;
        }
        if (n == 0) break;
        total += (size_t)n;
        if (total > WEX_ICON_MAX_BYTES) goto done;
    }
    close(fd);
    fd = -1;
    if (!total || total > WEX_ICON_MAX_BYTES) goto done;

    if (svg_looks_like(buf, total))
        ok = decode_svg_mem(buf, total, target_size, pixels_out, max_dim, out_w, out_h);
    else
        ok = decode_raster_mem(buf, total, target_size, pixels_out, max_dim, out_w, out_h, allow_extra);

done:
    if (fd >= 0) close(fd);
    free(buf);
    return ok;
}

/* S6: bounded negative cache for missing bare icon names with a 30-second TTL. */
struct icon_miss_entry
{
    char name[256];
    char custom[512];
    time_t expires;
    unsigned int used;
};

static pthread_mutex_t miss_lock = PTHREAD_MUTEX_INITIALIZER;
static struct icon_miss_entry miss_cache[WEX_ICON_MISS_MAX];
static unsigned int miss_serial;

static time_t mono_seconds(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return ts.tv_sec;
}

static BOOL miss_cache_has(const char *name, const char *custom)
{
    time_t now = mono_seconds();
    unsigned int i;
    BOOL hit = FALSE;

    pthread_mutex_lock(&miss_lock);
    for (i = 0; i < ARRAY_SIZE(miss_cache); i++)
    {
        if (!miss_cache[i].name[0]) continue;
        if (now >= miss_cache[i].expires) { miss_cache[i].name[0] = 0; continue; }
        if (!strcmp(miss_cache[i].name, name) && !strcmp(miss_cache[i].custom, custom))
        {
            miss_cache[i].used = ++miss_serial;
            hit = TRUE;
            break;
        }
    }
    pthread_mutex_unlock(&miss_lock);
    return hit;
}

static void miss_cache_add(const char *name, const char *custom)
{
    time_t now = mono_seconds();
    unsigned int i, slot = 0, oldest = ~0u;

    if (strlen(name) >= sizeof(miss_cache[0].name) || strlen(custom) >= sizeof(miss_cache[0].custom))
        return;
    pthread_mutex_lock(&miss_lock);
    for (i = 0; i < ARRAY_SIZE(miss_cache); i++)
    {
        if (!miss_cache[i].name[0] || now >= miss_cache[i].expires ||
            (!strcmp(miss_cache[i].name, name) && !strcmp(miss_cache[i].custom, custom)))
        {
            slot = i;
            break;
        }
        if (miss_cache[i].used < oldest) { oldest = miss_cache[i].used; slot = i; }
    }
    snprintf(miss_cache[slot].name, sizeof(miss_cache[slot].name), "%s", name);
    snprintf(miss_cache[slot].custom, sizeof(miss_cache[slot].custom), "%s", custom);
    miss_cache[slot].expires = now + WEX_ICON_MISS_TTL_SEC;
    miss_cache[slot].used = ++miss_serial;
    pthread_mutex_unlock(&miss_lock);
}

void wex_icon_clear_misses(void)
{
    pthread_mutex_lock(&miss_lock);
    memset(miss_cache, 0, sizeof(miss_cache));
    pthread_mutex_unlock(&miss_lock);
}

/* S4, S2: search size directories in the order matching target_size.
 * For tray (24px), 24x24 and 16x16 keep the exact original priority order.
 * For 32 and 48: exact size, scalable, next larger, then smaller. */
static BOOL search_icon_buf(const char *root, const char *name, int target_size,
                            DWORD *pixels_out, UINT max_dim, UINT *out_w, UINT *out_h)
{
    static const char *const patterns_16[] = {
        "%s/%s",
        "%s/16x16/*/%s", "%s/24x24/*/%s", "%s/32x32/*/%s", "%s/48x48/*/%s", "%s/scalable/*/%s",
        "%s/*/16x16/*/%s", "%s/*/24x24/*/%s", "%s/*/32x32/*/%s", "%s/*/48x48/*/%s", "%s/*/scalable/*/%s",
        "%s/*/*/%s", "%s/*/*/*/%s"
    };
    static const char *const patterns_24[] = {
        "%s/%s",
        "%s/24x24/*/%s", "%s/16x16/*/%s",
        "%s/*/24x24/*/%s", "%s/*/16x16/*/%s",
        "%s/32x32/*/%s", "%s/*/32x32/*/%s",
        "%s/48x48/*/%s", "%s/*/48x48/*/%s",
        "%s/scalable/*/%s", "%s/*/scalable/*/%s",
        "%s/*/*/%s", "%s/*/*/*/%s"
    };
    static const char *const patterns_32[] = {
        "%s/%s",
        "%s/32x32/*/%s", "%s/scalable/*/%s", "%s/48x48/*/%s", "%s/64x64/*/%s", "%s/24x24/*/%s", "%s/16x16/*/%s",
        "%s/*/32x32/*/%s", "%s/*/scalable/*/%s", "%s/*/48x48/*/%s", "%s/*/64x64/*/%s", "%s/*/24x24/*/%s", "%s/*/16x16/*/%s",
        "%s/*/*/%s", "%s/*/*/*/%s"
    };
    static const char *const patterns_48[] = {
        "%s/%s",
        "%s/48x48/*/%s", "%s/scalable/*/%s", "%s/64x64/*/%s", "%s/32x32/*/%s", "%s/24x24/*/%s", "%s/16x16/*/%s",
        "%s/*/48x48/*/%s", "%s/*/scalable/*/%s", "%s/*/64x64/*/%s", "%s/*/32x32/*/%s", "%s/*/24x24/*/%s", "%s/*/16x16/*/%s",
        "%s/*/*/%s", "%s/*/*/*/%s"
    };
    static const char *const suffixes[] = {"", ".png", ".svg", ".xpm"};
    const char *const *patterns;
    unsigned int count, a, b;
    size_t j;

    if (target_size <= 20) { patterns = patterns_16; count = ARRAY_SIZE(patterns_16); }
    else if (target_size <= 28) { patterns = patterns_24; count = ARRAY_SIZE(patterns_24); }
    else if (target_size <= 36) { patterns = patterns_32; count = ARRAY_SIZE(patterns_32); }
    else { patterns = patterns_48; count = ARRAY_SIZE(patterns_48); }

    for (a = 0; a < count; a++) for (b = 0; b < ARRAY_SIZE(suffixes); b++)
    {
        char pattern[4096], file[512];
        glob_t matches = {0};
        snprintf(file, sizeof(file), "%s%s", name, suffixes[b]);
        snprintf(pattern, sizeof(pattern), patterns[a], root, file);
        if (!glob(pattern, 0, NULL, &matches)) for (j = 0; j < matches.gl_pathc; j++)
            if (decode_icon_file(matches.gl_pathv[j], target_size, pixels_out, max_dim, out_w, out_h, FALSE))
            {
                globfree(&matches);
                return TRUE;
            }
        globfree(&matches);
    }
    return FALSE;
}

/* C3: wex_load_named_icon can block indefinitely on a dead filesystem mount.
 * NEVER call it from the taskbar or menu thread, and NEVER while holding a lock
 * that such a thread takes. Output pixels are straight-alpha ARGB32. */
BOOL wex_load_named_icon(const char *name, const char *custom, int target_size,
                         DWORD *pixels_out, UINT max_dim, UINT *out_w, UINT *out_h)
{
    const char *home = getenv("HOME"), *xdg = getenv("XDG_DATA_HOME"), *dirs = getenv("XDG_DATA_DIRS");
    char root[4096], *paths, *part, *save;
    BOOL found = FALSE;

    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!name || !*name || !pixels_out || !out_w || !out_h || !max_dim || strpbrk(name, "*?[]")) return FALSE;
    if (*name == '/')
    {
        if (strlen(name) >= 1024) return FALSE;
        return decode_icon_file(name, target_size, pixels_out, max_dim, out_w, out_h, TRUE);
    }
    if (strlen(name) >= 256 || strchr(name, '/')) return FALSE;

    /* Treat the theme path as empty if it is unsafe. */
    if (!custom) custom = "";
    if (*custom && (*custom != '/' || strpbrk(custom, "*?[]") || strstr(custom, "/../") ||
                    (strlen(custom) >= 3 && !strcmp(custom + strlen(custom) - 3, "/.."))))
        custom = "";

    if (miss_cache_has(name, custom)) return FALSE;

    if (*custom && search_icon_buf(custom, name, target_size, pixels_out, max_dim, out_w, out_h))
        return TRUE;
    if (home)
    {
        snprintf(root, sizeof(root), "%s/.icons", home);
        if (search_icon_buf(root, name, target_size, pixels_out, max_dim, out_w, out_h)) return TRUE;
        if (xdg && *xdg) snprintf(root, sizeof(root), "%s/icons", xdg);
        else snprintf(root, sizeof(root), "%s/.local/share/icons", home);
        if (search_icon_buf(root, name, target_size, pixels_out, max_dim, out_w, out_h)) return TRUE;
    }
    if (!(paths = strdup(dirs && *dirs ? dirs : "/usr/local/share:/usr/share"))) return FALSE;
    for (part = strtok_r(paths, ":", &save); part; part = strtok_r(NULL, ":", &save))
    {
        if (*part != '/') continue;
        snprintf(root, sizeof(root), "%s/icons", part);
        if (search_icon_buf(root, name, target_size, pixels_out, max_dim, out_w, out_h)) { found = TRUE; break; }
        snprintf(root, sizeof(root), "%s/pixmaps", part);
        if (search_icon_buf(root, name, target_size, pixels_out, max_dim, out_w, out_h)) { found = TRUE; break; }
    }
    free(paths);
    if (!found) miss_cache_add(name, custom);
    return found;
}

static void named_icon(const char *name, const char *custom, WEX_TRAY_ITEM *data)
{
    UINT w = 0, h = 0;
    if (wex_load_named_icon(name, custom, 24, data->pixels, 64, &w, &h))
    {
        data->width = w;
        data->height = h;
    }
}
static struct item *find_item(DWORD token);

/* S3: load named icons with mutex released so a dead icon mount never freezes
 * tray_action/tray_menu on the taskbar thread; re-lookup item by token afterwards. */
static void refresh(struct item *item)
{
    DBusMessage *msg, *reply;
    DBusMessageIter it, array, entry, value, tooltip;
    const char *iface = ITEM_IFACE;
    WEX_TRAY_ITEM attention = {0}, loaded_icon = {0};
    char name[256] = "", attention_name[256] = "", theme_path[1024] = "";
    DWORD token = item->token;
    BOOL need_icon, need_att, has_att_flag;
    memset(&item->data, 0, sizeof(item->data));
    item->data.token = item->token; item->data.event = WEX_TRAY_CHANGED;
    /* libappindicator/libayatana can omit both ItemIsMenu and Activate.
     * Default to menu-only, as other SNI hosts do; a complete SNI item
     * explicitly supplies FALSE when it supports normal activation. */
    item->data.flags = WEX_TRAY_ITEM_MENU;
    item->menu[0] = 0;
    msg = p_dbus_message_new_method_call(item->service, item->path, PROPS, "GetAll");
    if (msg) p_dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID);
    reply = call(msg);
    if (!reply) { item->removed = TRUE; return; }
    if (p_dbus_message_iter_init(reply, &it) && p_dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY)
    {
        p_dbus_message_iter_recurse(&it, &array);
        while (p_dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_DICT_ENTRY)
        {
            const char *key;
            p_dbus_message_iter_recurse(&array, &entry);
            key = string_value(&entry);
            p_dbus_message_iter_next(&entry);
            if (p_dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_VARIANT) break;
            p_dbus_message_iter_recurse(&entry, &value);
            if (!strcmp(key, "Id")) copy_string(item->data.id, string_value(&value), sizeof(item->data.id));
            else if (!strcmp(key, "Title")) copy_string(item->data.title, string_value(&value), sizeof(item->data.title));
            else if (!strcmp(key, "Menu")) copy_string(item->menu, string_value(&value), sizeof(item->menu));
            else if (!strcmp(key, "ItemIsMenu"))
            {
                if (!bool_value(&value, TRUE)) item->data.flags &= ~WEX_TRAY_ITEM_MENU;
            }
            else if (!strcmp(key, "Status"))
            {
                if (!strcmp(string_value(&value), "Passive")) item->data.flags |= WEX_TRAY_PASSIVE;
                if (!strcmp(string_value(&value), "NeedsAttention")) item->data.flags |= WEX_TRAY_ATTENTION;
            }
            else if (!strcmp(key, "IconPixmap")) pixmap(&value, &item->data);
            else if (!strcmp(key, "AttentionIconPixmap")) pixmap(&value, &attention);
            else if (!strcmp(key, "IconName")) copy_string(name, string_value(&value), sizeof(name));
            else if (!strcmp(key, "AttentionIconName")) copy_string(attention_name, string_value(&value), sizeof(attention_name));
            else if (!strcmp(key, "IconThemePath")) copy_string(theme_path, string_value(&value), sizeof(theme_path));
            else if (!strcmp(key, "ToolTip") && p_dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_STRUCT)
            {
                const char *title, *description;
                p_dbus_message_iter_recurse(&value, &tooltip);
                p_dbus_message_iter_next(&tooltip); p_dbus_message_iter_next(&tooltip);
                title = string_value(&tooltip); p_dbus_message_iter_next(&tooltip);
                description = string_value(&tooltip);
                snprintf(item->data.tooltip, sizeof(item->data.tooltip), "%s%s%s", title, *title && *description ? "\n" : "", description);
            }
            p_dbus_message_iter_next(&array);
        }
    }
    p_dbus_message_unref(reply);
    if (item->menu[0] && !p_dbus_validate_path(item->menu, NULL)) item->menu[0] = 0;
    has_att_flag = (item->data.flags & WEX_TRAY_ATTENTION) != 0;
    need_icon = !item->data.width && name[0];
    need_att = has_att_flag && !attention.width && attention_name[0];
    if (has_att_flag && attention.width)
    {
        item->data.width = attention.width; item->data.height = attention.height;
        memcpy(item->data.pixels, attention.pixels, sizeof(attention.pixels));
    }
    item->dirty = FALSE;

    if (need_icon || need_att)
    {
        pthread_mutex_unlock(&mutex);
        if (need_icon) named_icon(name, theme_path, &loaded_icon);
        if (need_att) named_icon(attention_name, theme_path, &attention);
        pthread_mutex_lock(&mutex);
        if (stopping) return;
        if (!(item = find_item(token))) return;
        if (!item->data.width && loaded_icon.width)
        {
            item->data.width = loaded_icon.width;
            item->data.height = loaded_icon.height;
            memcpy(item->data.pixels, loaded_icon.pixels, sizeof(loaded_icon.pixels));
        }
        if ((item->data.flags & WEX_TRAY_ATTENTION) && attention.width)
        {
            item->data.width = attention.width;
            item->data.height = attention.height;
            memcpy(item->data.pixels, attention.pixels, sizeof(attention.pixels));
        }
        item->data.event = WEX_TRAY_CHANGED;
    }
}
static struct item *find_item(DWORD token)
{
    unsigned int i;
    for (i = 0; i < ITEM_MAX; i++) if (items[i].token == token && !items[i].removed) return &items[i];
    return NULL;
}
NTSTATUS tray_start(void *args)
{
    struct init_params *params = args;
    static BOOL loaded;
    void *lib;
    DBusError error;
    DBusMessage *msg, *reply;
    DBusMessageIter it, array;
    const char *iface = WATCHER, *prop = "RegisteredStatusNotifierItems", *host;
    static const char *const matches[] = {
        "type='signal',interface='org.freedesktop.DBus',member='NameOwnerChanged'",
        "type='signal',interface='org.kde.StatusNotifierItem'",
        "type='signal',interface='org.freedesktop.DBus.Properties'",
        "type='signal',interface='org.kde.StatusNotifierWatcher'"
    };
    unsigned int i;
    int result;
    params->err = ERROR_NOT_SUPPORTED;
    pthread_mutex_lock(&mutex);
    if (bus) { params->err = ERROR_ALREADY_EXISTS; goto done; }
    if (!loaded)
    {
        if (!(lib = dlopen(SONAME_LIBDBUS_1, RTLD_NOW))) goto done;
#define X(f) if (!(p_##f = dlsym(lib, #f))) goto done;
        DBUS_FUNCS
#undef X
        p_dbus_threads_init_default(); loaded = TRUE;
    }
    p_dbus_error_init(&error);
    bus = p_dbus_bus_get_private(DBUS_BUS_SESSION, &error);
    p_dbus_error_free(&error);
    if (!bus) goto done;
    if ((wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) < 0)
    {
        p_dbus_connection_close(bus); p_dbus_connection_unref(bus); bus = NULL;
        params->err = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    stopping = FALSE;
    p_dbus_connection_set_exit_on_disconnect(bus, FALSE);
    p_dbus_error_init(&error);
    result = p_dbus_bus_request_name(bus, WATCHER, DBUS_NAME_FLAG_DO_NOT_QUEUE, &error);
    p_dbus_error_free(&error);
    watcher = result == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER;
    for (i = 0; i < ARRAY_SIZE(matches); i++)
    {
        p_dbus_error_init(&error);
        p_dbus_bus_add_match(bus, matches[i], &error);
        if (error.name)
        {
            p_dbus_error_free(&error);
            p_dbus_connection_close(bus); p_dbus_connection_unref(bus); bus = NULL;
            close(wake_fd); wake_fd = -1;
            goto done;
        }
    }
    if (watcher)
        send_message(p_dbus_message_new_signal(WATCH_PATH, WATCHER, "StatusNotifierHostRegistered"));
    else
    {
        host = p_dbus_bus_get_unique_name(bus);
        msg = p_dbus_message_new_method_call(WATCHER, WATCH_PATH, WATCHER, "RegisterStatusNotifierHost");
        if (msg) p_dbus_message_append_args(msg, DBUS_TYPE_STRING, &host, DBUS_TYPE_INVALID);
        if ((reply = call(msg))) p_dbus_message_unref(reply);
        msg = p_dbus_message_new_method_call(WATCHER, WATCH_PATH, PROPS, "Get");
        if (msg) p_dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
        if ((reply = call(msg)))
        {
            if (p_dbus_message_iter_init(reply, &it) && p_dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT)
            {
                p_dbus_message_iter_recurse(&it, &array);
                if (p_dbus_message_iter_get_arg_type(&array) == DBUS_TYPE_ARRAY)
                {
                    p_dbus_message_iter_recurse(&array, &it);
                    while (p_dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING)
                    { register_item(string_value(&it), WATCHER); p_dbus_message_iter_next(&it); }
                }
            }
            p_dbus_message_unref(reply);
        }
    }
    p_dbus_connection_flush(bus);
    params->err = 0;
done:
    pthread_mutex_unlock(&mutex);
    return STATUS_SUCCESS;
}
NTSTATUS tray_next(void *args)
{
    struct tray_params *params = args;
    DBusMessage *msg;
    struct pollfd fds[3];
    uint64_t wake;
    unsigned int i;
    int ret;
    memset(&params->item, 0, sizeof(params->item));
    params->err = 0;
    for (;;)
    {
        pthread_mutex_lock(&mutex);
        if (stopping) { params->err = ERROR_CANCELLED; goto done; }
        if (wake_fd >= 0 && read(wake_fd, &wake, sizeof(wake)) < 0) {}
        if (!bus || !p_dbus_connection_read_write(bus, 0)) { params->err = ERROR_BROKEN_PIPE; goto done; }
        /* Drain libdbus's userspace queue before looking at its socket. Calls
         * from actions/refresh may have read signals into that queue already. */
        for (i = 0; i < 64 && p_dbus_connection_get_dispatch_status(bus) == DBUS_DISPATCH_DATA_REMAINS &&
             (msg = p_dbus_connection_pop_message(bus)); i++)
        { handle_message(msg); p_dbus_message_unref(msg); }
        for (i = 0; i < ITEM_MAX; i++) if (items[i].token)
        {
            DWORD tok = items[i].token;
            struct item *cur = &items[i];
            if (cur->dirty && !cur->removed)
            {
                refresh(cur);
                if (stopping) { params->err = ERROR_CANCELLED; goto done; }
                if (!(cur = find_item(tok))) continue;
            }
            if (cur->removed)
            {
                params->item.token = cur->token; params->item.event = WEX_TRAY_REMOVED;
                memset(cur, 0, sizeof(*cur)); break;
            }
            if (cur->data.event)
            { params->item = cur->data; cur->data.event = 0; break; }
        }
        if (!params->item.event) tray_x11_next(&params->item);
        p_dbus_connection_flush(bus);
        if (params->item.event) goto done;
        /* XSync/GetImage can queue more X events during capture. The next
         * call drains them too, even when the X socket is no longer readable. */
        if (tray_x11_pending() || p_dbus_connection_get_dispatch_status(bus) == DBUS_DISPATCH_DATA_REMAINS)
        { pthread_mutex_unlock(&mutex); continue; }
        fds[0].fd = wake_fd;
        fds[1].fd = -1;
        if (!p_dbus_connection_get_unix_fd(bus, &fds[1].fd))
        { params->err = ERROR_BROKEN_PIPE; goto done; }
        fds[2].fd = tray_x11_fd();
        fds[0].events = fds[1].events = fds[2].events = POLLIN;
        fds[0].revents = fds[1].revents = fds[2].revents = 0;
        pthread_mutex_unlock(&mutex);
        ret = poll(fds, ARRAY_SIZE(fds), -1);
        if (ret < 0 && errno == EINTR) continue;
        if (ret < 0 || ((fds[0].revents | fds[1].revents | fds[2].revents) & (POLLERR | POLLHUP | POLLNVAL)))
        { params->err = ERROR_BROKEN_PIPE; return STATUS_SUCCESS; }
    }
done:
    pthread_mutex_unlock(&mutex);
    return STATUS_SUCCESS;
}
/* Also wake after a command: synchronous D-Bus/Xlib calls may have consumed fd
 * readiness while leaving events in their userspace queues. Holds mutex. */
static void wake_tray(void)
{
    uint64_t one = 1;
    ssize_t ret;
    if (wake_fd >= 0)
        do ret = write(wake_fd, &one, sizeof(one)); while (ret < 0 && errno == EINTR);
}
NTSTATUS tray_wake(void *args)
{
    pthread_mutex_lock(&mutex);
    stopping = TRUE;
    wake_tray();
    pthread_mutex_unlock(&mutex);
    ((struct init_params *)args)->err = 0;
    return STATUS_SUCCESS;
}
NTSTATUS tray_stop(void *args)
{
    pthread_mutex_lock(&mutex);
    tray_x11_stop();
    if (bus) { p_dbus_connection_close(bus); p_dbus_connection_unref(bus); bus = NULL; }
    if (wake_fd >= 0) close(wake_fd);
    wake_fd = -1;
    memset(items, 0, sizeof(items));
    ((struct init_params *)args)->err = 0;
    pthread_mutex_unlock(&mutex);
    return STATUS_SUCCESS;
}
NTSTATUS tray_action(void *args)
{
    struct tray_action_params *params = args;
    struct item *item;
    DBusMessage *msg = NULL;
    dbus_int32_t x = params->x, y = params->y, value = params->value;
    pthread_mutex_lock(&mutex);
    params->err = ERROR_NOT_FOUND;
    if (tray_x11_action(params)) goto done;
    if (!bus || !(item = find_item(params->token))) goto done;
    switch (params->action)
    {
    case WEX_TRAY_ACTIVATE: case WEX_TRAY_SECONDARY: case WEX_TRAY_CONTEXT:
        msg = p_dbus_message_new_method_call(item->service, item->path, ITEM_IFACE,
            params->action == WEX_TRAY_ACTIVATE ? "Activate" : params->action == WEX_TRAY_SECONDARY ? "SecondaryActivate" : "ContextMenu");
        if (msg) p_dbus_message_append_args(msg, DBUS_TYPE_INT32, &x, DBUS_TYPE_INT32, &y, DBUS_TYPE_INVALID);
        break;
    case WEX_TRAY_SCROLL: case WEX_TRAY_SCROLL_HORIZONTAL:
    {
        const char *orientation = params->action == WEX_TRAY_SCROLL_HORIZONTAL ? "horizontal" : "vertical";
        msg = p_dbus_message_new_method_call(item->service, item->path, ITEM_IFACE, "Scroll");
        if (msg) p_dbus_message_append_args(msg, DBUS_TYPE_INT32, &value, DBUS_TYPE_STRING, &orientation, DBUS_TYPE_INVALID);
        break;
    }
    case WEX_TRAY_CLICK_MENU:
    {
        DBusMessageIter out, var;
        const char *event = "clicked";
        dbus_uint32_t timestamp = params->x;
        dbus_int32_t zero = 0;
        if (!item->menu[0]) break;
        msg = p_dbus_message_new_method_call(item->service, item->menu, MENU_IFACE, "Event");
        if (!msg) break;
        p_dbus_message_iter_init_append(msg, &out);
        p_dbus_message_iter_append_basic(&out, DBUS_TYPE_INT32, &value);
        p_dbus_message_iter_append_basic(&out, DBUS_TYPE_STRING, &event);
        p_dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "i", &var);
        p_dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &zero);
        p_dbus_message_iter_close_container(&out, &var);
        p_dbus_message_iter_append_basic(&out, DBUS_TYPE_UINT32, &timestamp);
        break;
    }
    }
    params->err = msg ? 0 : ERROR_NOT_SUPPORTED;
    if (msg) { p_dbus_message_set_no_reply(msg, TRUE); send_message(msg); p_dbus_connection_flush(bus); }
done:
    wake_tray();
    pthread_mutex_unlock(&mutex);
    return STATUS_SUCCESS;
}
static void parse_menu(DBusMessageIter *node, WEX_TRAY_MENU *menu, INT parent, unsigned int depth)
{
    DBusMessageIter it, properties, entry, value, children, child;
    WEX_TRAY_MENU_ENTRY *out;
    INT id;
    if (depth > 16 || menu->count == WEX_TRAY_MENU_MAX || p_dbus_message_iter_get_arg_type(node) != DBUS_TYPE_STRUCT) return;
    p_dbus_message_iter_recurse(node, &it);
    id = int_value(&it, -1);
    if (id < 0) return;
    out = &menu->entries[menu->count++];
    out->id = id; out->parent = parent; out->enabled = out->visible = TRUE;
    p_dbus_message_iter_next(&it);
    if (p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) return;
    p_dbus_message_iter_recurse(&it, &properties);
    while (p_dbus_message_iter_get_arg_type(&properties) == DBUS_TYPE_DICT_ENTRY)
    {
        const char *key;
        p_dbus_message_iter_recurse(&properties, &entry); key = string_value(&entry);
        p_dbus_message_iter_next(&entry);
        if (p_dbus_message_iter_get_arg_type(&entry) != DBUS_TYPE_VARIANT) break;
        p_dbus_message_iter_recurse(&entry, &value);
        if (!strcmp(key, "label")) copy_string(out->label, string_value(&value), sizeof(out->label));
        else if (!strcmp(key, "enabled")) out->enabled = bool_value(&value, TRUE);
        else if (!strcmp(key, "visible")) out->visible = bool_value(&value, TRUE);
        else if (!strcmp(key, "type")) out->separator = !strcmp(string_value(&value), "separator");
        else if (!strcmp(key, "toggle-type")) out->toggle = !strcmp(string_value(&value), "radio") ? 2 : !strcmp(string_value(&value), "checkmark");
        else if (!strcmp(key, "toggle-state")) out->checked = int_value(&value, 0) > 0;
        p_dbus_message_iter_next(&properties);
    }
    p_dbus_message_iter_next(&it);
    if (p_dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) return;
    p_dbus_message_iter_recurse(&it, &children);
    while (p_dbus_message_iter_get_arg_type(&children) == DBUS_TYPE_VARIANT)
    {
        p_dbus_message_iter_recurse(&children, &child);
        parse_menu(&child, menu, id, depth + 1);
        p_dbus_message_iter_next(&children);
    }
}
NTSTATUS tray_menu(void *args)
{
    struct tray_menu_params *params = args;
    struct item *item;
    DBusMessage *msg, *reply;
    DBusMessageIter it, array;
    dbus_int32_t root = params->root, depth = -1;
    pthread_mutex_lock(&mutex);
    memset(&params->menu, 0, sizeof(params->menu));
    params->err = ERROR_NOT_FOUND;
    if (!bus || !(item = find_item(params->token)) || !item->menu[0]) goto done;
    msg = p_dbus_message_new_method_call(item->service, item->menu, MENU_IFACE, "AboutToShow");
    if (msg) p_dbus_message_append_args(msg, DBUS_TYPE_INT32, &root, DBUS_TYPE_INVALID);
    if ((reply = call(msg))) p_dbus_message_unref(reply);
    msg = p_dbus_message_new_method_call(item->service, item->menu, MENU_IFACE, "GetLayout");
    if (msg)
    {
        p_dbus_message_iter_init_append(msg, &it);
        p_dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &root);
        p_dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &depth);
        p_dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &array);
        p_dbus_message_iter_close_container(&it, &array);
    }
    if ((reply = call(msg)))
    {
        if (p_dbus_message_iter_init(reply, &it)) { p_dbus_message_iter_next(&it); parse_menu(&it, &params->menu, -1, 0); }
        p_dbus_message_unref(reply);
        params->err = params->menu.count ? 0 : ERROR_INVALID_DATA;
    }
done:
    wake_tray();
    pthread_mutex_unlock(&mutex);
    return STATUS_SUCCESS;
}
#else
#define STUB(name, type) NTSTATUS name(void *args) { ((type *)args)->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
STUB(tray_start, struct init_params)
STUB(tray_stop, struct init_params)
STUB(tray_wake, struct init_params)
STUB(tray_next, struct tray_params)
STUB(tray_action, struct tray_action_params)
STUB(tray_menu, struct tray_menu_params)
BOOL wex_load_named_icon(const char *name, const char *custom, int target_size,
                         DWORD *pixels_out, UINT max_dim, UINT *out_w, UINT *out_h)
{
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    return FALSE;
}
void wex_icon_clear_misses(void) {}
#endif
