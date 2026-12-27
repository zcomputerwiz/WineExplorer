/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The connections of Network Connections: the folder, the tray icons and the dialogs all work with these.
 */
#ifndef __NETSHELL_NETCON_H
#define __NETSHELL_NETCON_H

#include <windows.h>
#include <wexhost.h>

#define NETCON_MAX 32

/* the classes of the windows that are told when a name or an option changed (netcon_changed) */
#define NETTRAY_CLASS_NAME  L"Connections Tray"
#define NETMON_CLASS_NAME   L"Connections Folder Monitor"
#define WM_NETCON_CHANGED   (WM_APP + 201)

typedef struct
{
    WCHAR key[64];          /* names it to wexhost and in the registry: an adapter's interface, a profile's UUID */
    DWORD type;             /* WEX_NET_* */
    DWORD state;            /* WEX_NET_STATE_* */
    BOOL  managed;          /* can be enabled, disabled and repaired */
    BOOL  has_profile;      /* has TCP/IP settings */
    BOOL  limited;
    DWORD signal, speed_mbps;
    WCHAR name[128];        /* "Local Area Connection", or the user's own name */
    WCHAR device[128];      /* the adapter */
    WCHAR ifname[32], ssid[64], hwaddr[24];
} NETCON;

struct net_counters { ULONGLONG bytes_sent, bytes_received, packets_sent, packets_received; };

int  netcon_list(NETCON *list, int max);
BOOL netcon_find(const WCHAR *key, NETCON *con);    /* key NULL or empty: the connection in use */
BOOL netcon_details(const NETCON *con, WEX_NET_DETAILS *details);
BOOL netcon_counters(const NETCON *con, struct net_counters *counters);
int signal_to_bars(int percent);                    /* 0 to 5 */
const WCHAR *netcon_type_text(const NETCON *con);
const WCHAR *netcon_status_text(const NETCON *con);
BOOL netcon_is_on(const NETCON *con);               /* the menu offers Disable, otherwise Enable */
BOOL netcon_can_switch(const NETCON *con);          /* whichever of the two it is, it can be done */
void netcon_key(const NETCON *con, char key[64]);
void netcon_speed_text(DWORD mbps, WCHAR text[32]); /* empty when it is not known */

/* What went wrong, in plain words. message is NetworkManager's own text, shown when we have none. */
void netcon_error_text(DWORD err, DWORD reason, const char *message, WCHAR *text, int count);
/* Enable or disable, with a message when it fails. */
BOOL netcon_enable(HWND owner, const NETCON *con, BOOL enable);
/* The user's own name; FALSE after a message. */
BOOL netcon_rename(HWND owner, const NETCON *con, const WCHAR *name);

/* the two options of a connection (HKCU), on until the user turns them off */
#define NETCON_SHOW_ICON      L"ShowIcon"
#define NETCON_NOTIFY_LIMITED L"NotifyLimited"
BOOL netcon_get_option(const WCHAR *key, const WCHAR *option);
void netcon_set_option(const WCHAR *key, const WCHAR *option, BOOL on);
void netcon_changed(void);

/* Opens a dialog of a connection in a process of its own: the caller is the shell, which stays usable, or a folder window,
 * whose process ends when it is closed. what: "status", "properties", "repair", "enable" or "disable", or "wireless" with an empty
 * key, the wireless networks in range. */
void netcon_open(HWND owner, const WCHAR *what, const WCHAR *key);

/* the dialogs themselves, modal to parent */
void netcon_status_dialog(HWND parent, const WCHAR *key);
void netcon_properties_dialog(HWND parent, const WCHAR *key);
void netcon_repair_dialog(HWND parent, const WCHAR *key);
/* TCP/IP: TRUE when ip was changed; it is not written */
BOOL tcpip_dialog(HWND parent, WEX_NET_IP *ip);
BOOL tcpip6_dialog(HWND parent, WEX_NET_IP *ip);

/* the words of a list separated by spaces (wexhost.h): the one at index, with what follows its slash */
BOOL list_word(const char *list, int index, WCHAR *word, int count, unsigned int *number);
void list_add(char *list, size_t size, const WCHAR *word);
void prefix_to_mask(unsigned int prefix, WCHAR mask[16]);

/* netfolder.c */
HRESULT netfolder_create(REFIID iid, void **out);
extern LONG module_objects;

#endif
