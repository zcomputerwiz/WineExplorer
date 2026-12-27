/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Native libdbus-1 stand-in for org.wineexplorer.Update1 on a private D-Bus.
 * Used by scripts/updates-window-check.sh when python3-dbus is not installed, and by scripts/updates-restart-check.sh, for which
 * it is logind as well: it can power off and restart, and only writes down that it was asked to.
 *
 * Usage: updates-fake-bus BUS_ADDRESS SCENARIO [LOGFILE]
 * Stdin commands while running (one per line):
 *   progress PCT
 *   state STATE
 *   vanish       (releases org.wineexplorer.Update1 and exits)
 *   quit
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <poll.h>
#include <dbus/dbus.h>

#define BUS_NAME "org.wineexplorer.Update1"
#define OBJ_PATH "/org/wineexplorer/Update1"
#define IFACE    "org.wineexplorer.Update1"

#define LOGIN_NAME  "org.freedesktop.login1"
#define LOGIN_PATH  "/org/freedesktop/login1"
#define LOGIN_IFACE "org.freedesktop.login1.Manager"

struct update_item
{
    const char *name;
    const char *cur;
    const char *next;
    uint64_t size;
    const char *summary;
    const char *notes;
    const char *state;
};

struct hist_item
{
    int64_t ts;
    const char *name;
    const char *ver;
    const char *action;
    const char *result;
};

struct svc_state
{
    uint32_t mode;
    uint32_t day;
    uint32_t hour;
    dbus_bool_t can_configure;
    int64_t last_check;
    char state[32];
    dbus_bool_t has_updates;
    dbus_bool_t index_stale;
    dbus_bool_t restart_required;
    dbus_bool_t ready_to_install;
    char install_mode[16];
    dbus_bool_t can_cancel;
    uint32_t progress_percent;
    uint64_t downloaded_bytes;
    uint64_t total_bytes;
    char current_item[96];
    char error_code[32];
    char error_detail[128];
    struct update_item updates[4];
    int update_count;
    struct hist_item history[4];
    int history_count;
};

static FILE *g_log = NULL;
static int g_hang = 0;
static int g_delay_ms = 0;

static void log_op(const char *fmt, ...)
{
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

static void init_state(struct svc_state *st, const char *scenario)
{
    int64_t now = (int64_t)time(NULL);
    memset(st, 0, sizeof(*st));
    st->mode = 3;
    st->day = 0;
    st->hour = 3;
    st->can_configure = TRUE;
    st->last_check = now - 300;
    strcpy(st->state, "no_updates");

    st->history[0] = (struct hist_item){ now - 86400 * 3, "WineExplorer desktop", "1271.0", "install", "ok" };
    st->history[1] = (struct hist_item){ now - 86400 * 10, "Vintner Boot", "0.9.4", "install", "ok" };
    st->history_count = 2;

    if (!strcmp(scenario, "hang"))
    {
        g_hang = 1;
        strcpy(st->state, "idle");
        return;
    }
    if (!strcmp(scenario, "delay"))
    {
        g_delay_ms = 3000;
        strcpy(st->state, "available");
        st->has_updates = TRUE;
        st->updates[0] = (struct update_item){
            "WineExplorer desktop", "1272.0", "1273.0", 15ULL * 1024 * 1024,
            "Delayed status response test.",
            "Used to test module lifetime on early dialog close.",
            "due"
        };
        st->update_count = 1;
        return;
    }
    if (!strcmp(scenario, "available"))
    {
        strcpy(st->state, "available");
        st->has_updates = TRUE;
        st->total_bytes = 17ULL * 1024 * 1024;
        st->updates[0] = (struct update_item){
            "WineExplorer desktop", "1272.0", "1273.0", 15ULL * 1024 * 1024,
            "Faster folder refresh and updated Automatic Updates window.",
            "Details:\r\n- Keeps the taskbar responsive while storage stalls.\r\n- Adds Automatic Updates in Control Panel and System Properties.",
            "due"
        };
        st->updates[1] = (struct update_item){
            "Vintner Boot", "0.9.4", "0.9.5", 2ULL * 1024 * 1024,
            "Improved offline update recovery reporting.",
            "Reports failed offline updates clearly in the recovery console.",
            "due"
        };
        st->updates[2] = (struct update_item){
            "WineExplorer data", "1272.0", "1273.0", 120ULL * 1024 * 1024,
            "Staged rollout begins tomorrow.",
            "Includes updated locale and timezone tables.",
            "later"
        };
        st->update_count = 3;
    }
    else if (!strcmp(scenario, "downloading"))
    {
        strcpy(st->state, "downloading");
        st->has_updates = TRUE;
        st->can_cancel = TRUE;
        st->progress_percent = 42;
        st->downloaded_bytes = 7ULL * 1024 * 1024;
        st->total_bytes = 17ULL * 1024 * 1024;
        strcpy(st->current_item, "WineExplorer desktop 1273.0");
        st->updates[0] = (struct update_item){
            "WineExplorer desktop", "1272.0", "1273.0", 15ULL * 1024 * 1024,
            "Faster folder refresh and Automatic Updates window.",
            "Downloading package data (plain text notes).",
            "downloading"
        };
        st->updates[1] = (struct update_item){
            "Vintner Boot", "0.9.4", "0.9.5", 2ULL * 1024 * 1024,
            "Improved offline update recovery reporting.",
            "Waiting in download queue.",
            "due"
        };
        st->update_count = 2;
    }
    else if (!strcmp(scenario, "ready"))
    {
        strcpy(st->state, "ready");
        st->has_updates = TRUE;
        st->ready_to_install = TRUE;
        st->progress_percent = 100;
        st->downloaded_bytes = 15ULL * 1024 * 1024;
        st->total_bytes = 15ULL * 1024 * 1024;
        st->updates[0] = (struct update_item){
            "WineExplorer desktop", "1272.0", "1273.0", 15ULL * 1024 * 1024,
            "Ready to install at your next restart or shut down.",
            "All files verified against the signed index.",
            "ready"
        };
        st->update_count = 1;
    }
    else if (!strcmp(scenario, "waiting_restart"))
    {
        strcpy(st->state, "waiting_restart");
        st->has_updates = TRUE;
        st->ready_to_install = TRUE;
        st->restart_required = TRUE;
        strcpy(st->install_mode, "restart");
        st->can_cancel = TRUE;
        st->progress_percent = 100;
        st->downloaded_bytes = 15ULL * 1024 * 1024;
        st->total_bytes = 15ULL * 1024 * 1024;
        st->updates[0] = (struct update_item){
            "WineExplorer desktop", "1272.0", "1273.0", 15ULL * 1024 * 1024,
            "Scheduled for installation at next restart.",
            "Click Cancel to undo staging.",
            "ready"
        };
        st->update_count = 1;
    }
    else if (!strcmp(scenario, "waiting_off"))
    {
        strcpy(st->state, "waiting_restart");
        st->has_updates = TRUE;
        st->ready_to_install = TRUE;
        st->restart_required = TRUE;
        strcpy(st->install_mode, "off");
        st->can_cancel = TRUE;
        st->progress_percent = 100;
        st->downloaded_bytes = 15ULL * 1024 * 1024;
        st->total_bytes = 15ULL * 1024 * 1024;
        st->updates[0] = (struct update_item){
            "WineExplorer desktop", "1272.0", "1273.0", 15ULL * 1024 * 1024,
            "Scheduled for installation at next shut down.",
            "Click Cancel to undo staging.",
            "ready"
        };
        st->update_count = 1;
    }
    else if (!strcmp(scenario, "idle_apt_locked"))
    {
        strcpy(st->state, "idle");
        strcpy(st->error_code, "apt_locked");
        strcpy(st->error_detail, "");
    }
    else if (!strcmp(scenario, "error"))
    {
        strcpy(st->state, "error");
        strcpy(st->error_code, "disk_full");
        strcpy(st->error_detail, "need 30 MB free");
        st->index_stale = TRUE;
        st->last_check = now - 86400 * 15;
        st->updates[0] = (struct update_item){
            "WineExplorer desktop", "1272.0", "1273.0", 15ULL * 1024 * 1024,
            "Update could not be prepared.",
            "Not enough free space on disk.",
            "failed"
        };
        st->update_count = 1;
    }
    else if (!strcmp(scenario, "no_rights"))
    {
        st->can_configure = FALSE;
        st->mode = 2;
        strcpy(st->state, "available");
        st->has_updates = TRUE;
        st->updates[0] = (struct update_item){
            "WineExplorer desktop", "1272.0", "1273.0", 15ULL * 1024 * 1024,
            "Updates available (standard user view).",
            "Administrator permission is required to change Automatic Updates settings.",
            "due"
        };
        st->update_count = 1;
    }
    else if (!strcmp(scenario, "off"))
    {
        st->mode = 0;
        strcpy(st->state, "no_updates");
    }
    else if (!strcmp(scenario, "stale"))
    {
        strcpy(st->state, "no_updates");
        st->index_stale = TRUE;
        st->last_check = now - 86400 * 15;
    }
}

static void dict_add_basic(DBusMessageIter *dict, const char *key, int type, const void *val)
{
    DBusMessageIter entry, var;
    char sig[2] = { (char)type, 0 };
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, sig, &var);
    dbus_message_iter_append_basic(&var, type, val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static void dict_add_str(DBusMessageIter *dict, const char *key, const char *val)
{
    dict_add_basic(dict, key, DBUS_TYPE_STRING, &val);
}

static void emit_changed(DBusConnection *conn)
{
    DBusMessage *sig = dbus_message_new_signal(OBJ_PATH, IFACE, "Changed");
    if (sig)
    {
        dbus_connection_send(conn, sig, NULL);
        dbus_connection_flush(conn);
        dbus_message_unref(sig);
    }
}

static void append_status(DBusMessage *reply, const struct svc_state *st)
{
    DBusMessageIter root, dict, entry, var, arr, item;
    const char *key;
    int i;

    dbus_message_iter_init_append(reply, &root);
    dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &dict);

    dict_add_basic(&dict, "mode", DBUS_TYPE_UINT32, &st->mode);
    dict_add_basic(&dict, "day", DBUS_TYPE_UINT32, &st->day);
    dict_add_basic(&dict, "hour", DBUS_TYPE_UINT32, &st->hour);
    dict_add_basic(&dict, "can_configure", DBUS_TYPE_BOOLEAN, &st->can_configure);
    dict_add_basic(&dict, "last_check", DBUS_TYPE_INT64, &st->last_check);
    dict_add_str(&dict, "state", st->state);
    dict_add_basic(&dict, "has_updates", DBUS_TYPE_BOOLEAN, &st->has_updates);
    dict_add_basic(&dict, "index_stale", DBUS_TYPE_BOOLEAN, &st->index_stale);
    dict_add_basic(&dict, "restart_required", DBUS_TYPE_BOOLEAN, &st->restart_required);
    dict_add_basic(&dict, "ready_to_install", DBUS_TYPE_BOOLEAN, &st->ready_to_install);
    dict_add_str(&dict, "install_mode", st->install_mode);
    dict_add_basic(&dict, "can_cancel", DBUS_TYPE_BOOLEAN, &st->can_cancel);
    dict_add_basic(&dict, "progress_percent", DBUS_TYPE_UINT32, &st->progress_percent);
    dict_add_basic(&dict, "downloaded_bytes", DBUS_TYPE_UINT64, &st->downloaded_bytes);
    dict_add_basic(&dict, "total_bytes", DBUS_TYPE_UINT64, &st->total_bytes);
    dict_add_str(&dict, "current_item", st->current_item);
    dict_add_str(&dict, "error_code", st->error_code);
    dict_add_str(&dict, "error_detail", st->error_detail);

    key = "updates";
    dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a(ssstsss)", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(ssstsss)", &arr);
    for (i = 0; i < st->update_count; i++)
    {
        const struct update_item *u = &st->updates[i];
        dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, NULL, &item);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &u->name);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &u->cur);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &u->next);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_UINT64, &u->size);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &u->summary);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &u->notes);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &u->state);
        dbus_message_iter_close_container(&arr, &item);
    }
    dbus_message_iter_close_container(&var, &arr);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(&dict, &entry);

    key = "history";
    dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a(xssss)", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(xssss)", &arr);
    for (i = 0; i < st->history_count; i++)
    {
        const struct hist_item *h = &st->history[i];
        dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, NULL, &item);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_INT64, &h->ts);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &h->name);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &h->ver);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &h->action);
        dbus_message_iter_append_basic(&item, DBUS_TYPE_STRING, &h->result);
        dbus_message_iter_close_container(&arr, &item);
    }
    dbus_message_iter_close_container(&var, &arr);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(&dict, &entry);

    dbus_message_iter_close_container(&root, &dict);
}

static void handle_call(DBusConnection *conn, DBusMessage *msg, struct svc_state *st)
{
    DBusMessage *reply = NULL;
    const char *member = dbus_message_get_member(msg);
    const char *iface = dbus_message_get_interface(msg);
    const char *path = dbus_message_get_path(msg);

    if (!member || !iface || !path) return;
    if (!strcmp(path, LOGIN_PATH))
    {
        const char *yes = "yes";

        if (strcmp(iface, LOGIN_IFACE)) reply = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_METHOD, "unknown interface");
        else if (!strncmp(member, "Can", 3))
        {
            reply = dbus_message_new_method_return(msg);
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &yes, DBUS_TYPE_INVALID);
        }
        else if (!strcmp(member, "Reboot") || !strcmp(member, "PowerOff"))
        {
            log_op("login1 %s", member);
            reply = dbus_message_new_method_return(msg);
        }
        else reply = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_METHOD, "unknown method");
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        dbus_connection_flush(conn);
        return;
    }
    if (strcmp(path, OBJ_PATH) || strcmp(iface, IFACE)) return;

    if (g_hang)
    {
        log_op("HANG %s", member);
        return;   /* never reply: simulates a 60s+ wedged service */
    }
    if (g_delay_ms > 0)
    {
        log_op("DELAY %d %s", g_delay_ms, member);
        usleep((useconds_t)g_delay_ms * 1000u);
    }
    if (!strcmp(member, "Status"))
    {
        log_op("Status");
        reply = dbus_message_new_method_return(msg);
        append_status(reply, st);
    }
    else if (!strcmp(member, "Check"))
    {
        log_op("Check");
        st->last_check = (int64_t)time(NULL);
        reply = dbus_message_new_method_return(msg);
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        dbus_connection_flush(conn);
        emit_changed(conn);
        return;
    }
    else if (!strcmp(member, "Download"))
    {
        log_op("Download");
        strcpy(st->state, "downloading");
        st->can_cancel = TRUE;
        st->progress_percent = 25;
        st->downloaded_bytes = 4ULL * 1024 * 1024;
        if (!st->total_bytes) st->total_bytes = 17ULL * 1024 * 1024;
        strcpy(st->current_item, "WineExplorer desktop 1273.0");
        reply = dbus_message_new_method_return(msg);
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        dbus_connection_flush(conn);
        emit_changed(conn);
        return;
    }
    else if (!strcmp(member, "InstallAtRestart"))
    {
        DBusError err;
        const char *action = NULL;
        dbus_error_init(&err);
        if (!dbus_message_get_args(msg, &err, DBUS_TYPE_STRING, &action, DBUS_TYPE_INVALID) ||
            (strcmp(action, "restart") && strcmp(action, "off")))
        {
            dbus_error_free(&err);
            reply = dbus_message_new_error(msg, IFACE ".Error.InvalidArgs", "invalid action");
        }
        else
        {
            log_op("InstallAtRestart %s", action);
            strcpy(st->state, "waiting_restart");
            st->restart_required = TRUE;
            st->ready_to_install = TRUE;
            strcpy(st->install_mode, action);
            st->can_cancel = TRUE;
            reply = dbus_message_new_method_return(msg);
            dbus_connection_send(conn, reply, NULL);
            dbus_message_unref(reply);
            dbus_connection_flush(conn);
            emit_changed(conn);
            return;
        }
    }
    else if (!strcmp(member, "Cancel"))
    {
        log_op("Cancel");
        st->can_cancel = FALSE;
        if (!strcmp(st->state, "waiting_restart"))
        {
            strcpy(st->state, "ready");
            st->restart_required = FALSE;
            st->install_mode[0] = 0;
        }
        else if (!strcmp(st->state, "downloading"))
        {
            strcpy(st->state, "available");
            st->progress_percent = 0;
            st->downloaded_bytes = 0;
        }
        reply = dbus_message_new_method_return(msg);
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        dbus_connection_flush(conn);
        emit_changed(conn);
        return;
    }
    else if (!strcmp(member, "SetSettings"))
    {
        DBusError err;
        uint32_t mode = 0, day = 0, hour = 0;
        dbus_bool_t interactive = FALSE;
        dbus_error_init(&err);
        if (!dbus_message_get_args(msg, &err, DBUS_TYPE_UINT32, &mode, DBUS_TYPE_UINT32, &day,
                                   DBUS_TYPE_UINT32, &hour, DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID))
        {
            dbus_error_free(&err);
            reply = dbus_message_new_error(msg, IFACE ".Error.InvalidArgs", "bad arguments");
        }
        else if (!st->can_configure)
        {
            log_op("SetSettings DENIED");
            reply = dbus_message_new_error(msg, IFACE ".Error.NotAuthorized", "not authorized");
        }
        else if (mode > 3 || day > 7 || hour > 23)
        {
            log_op("SetSettings INVALID %u %u %u", mode, day, hour);
            reply = dbus_message_new_error(msg, IFACE ".Error.InvalidArgs", "out of range");
        }
        else
        {
            int changed = (st->mode != mode || st->day != day || st->hour != hour);
            log_op("SetSettings %u %u %u changed=%d", mode, day, hour, changed);
            st->mode = mode;
            st->day = day;
            st->hour = hour;
            reply = dbus_message_new_method_return(msg);
            dbus_connection_send(conn, reply, NULL);
            dbus_message_unref(reply);
            dbus_connection_flush(conn);
            if (changed) emit_changed(conn);
            return;
        }
    }
    else
    {
        reply = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_METHOD, "unknown method");
    }

    if (reply)
    {
        dbus_connection_send(conn, reply, NULL);
        dbus_message_unref(reply);
        dbus_connection_flush(conn);
    }
}

int main(int argc, char **argv)
{
    DBusError err;
    DBusConnection *conn;
    struct svc_state st;
    struct pollfd pfds[2];
    int dbus_fd = -1;
    int running = 1;

    if (argc < 3)
    {
        fprintf(stderr, "usage: %s BUS_ADDRESS SCENARIO [LOGFILE]\n", argv[0]);
        return 2;
    }
    if (argc >= 4) g_log = fopen(argv[3], "a");
    init_state(&st, argv[2]);

    dbus_error_init(&err);
    conn = dbus_connection_open_private(argv[1], &err);
    if (!conn || !dbus_bus_register(conn, &err))
    {
        fprintf(stderr, "connect failed: %s\n", err.message ? err.message : "unknown");
        return 1;
    }
    if (dbus_bus_request_name(conn, BUS_NAME, DBUS_NAME_FLAG_REPLACE_EXISTING, &err) !=
        DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER)
    {
        fprintf(stderr, "request_name failed: %s\n", err.message ? err.message : "unknown");
        return 1;
    }
    if (dbus_bus_request_name(conn, LOGIN_NAME, 0, &err) < 0) dbus_error_free(&err);
    dbus_connection_get_unix_fd(conn, &dbus_fd);
    printf("READY\n");
    fflush(stdout);

    while (running)
    {
        while (dbus_connection_get_dispatch_status(conn) == DBUS_DISPATCH_DATA_REMAINS)
        {
            DBusMessage *msg = dbus_connection_pop_message(conn);
            if (!msg) break;
            if (dbus_message_get_type(msg) == DBUS_MESSAGE_TYPE_METHOD_CALL)
                handle_call(conn, msg, &st);
            dbus_message_unref(msg);
        }
        pfds[0].fd = dbus_fd;
        pfds[0].events = POLLIN;
        pfds[1].fd = 0;
        pfds[1].events = POLLIN;
        if (poll(pfds, 2, 200) < 0) break;
        if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR))
        {
            if (!dbus_connection_read_write(conn, 0)) break;
            if (!dbus_connection_get_is_connected(conn)) break;
        }
        if (pfds[1].revents & POLLIN)
        {
            char line[128];
            if (!fgets(line, sizeof(line), stdin)) break;
            if (!strncmp(line, "progress ", 9))
            {
                uint32_t pct = (uint32_t)atoi(line + 9);
                if (pct > 100) pct = 100;
                st.progress_percent = pct;
                st.downloaded_bytes = (st.total_bytes * pct) / 100;
                emit_changed(conn);
            }
            else if (!strncmp(line, "state ", 6))
            {
                char *nl = strchr(line + 6, '\n');
                if (nl) *nl = 0;
                init_state(&st, line + 6);
                emit_changed(conn);
            }
            else if (!strncmp(line, "vanish", 6))
            {
                dbus_bus_release_name(conn, BUS_NAME, &err);
                dbus_connection_flush(conn);
                running = 0;
            }
            else if (!strncmp(line, "quit", 4))
            {
                running = 0;
            }
        }
    }

    dbus_connection_close(conn);
    dbus_connection_unref(conn);
    if (g_log) fclose(g_log);
    return 0;
}
