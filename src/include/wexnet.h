/*
 * WineExplorer Desktop Environment - Linux Host NetworkManager / Network Backend Header
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Clean-room implementation for pairing Wine Explorer with Linux NetworkManager (nmcli)
 * and Win32 iphlpapi network status.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#ifndef __WINE_NET_BACKEND_H
#define __WINE_NET_BACKEND_H

#include <windows.h>

#define MAX_SSID_LEN 64
#define MAX_BSSID_LEN 32
#define MAX_SECURITY_LEN 64
#define MAX_NETWORKS 64

typedef enum {
    NET_TYPE_DISCONNECTED = 0,
    NET_TYPE_WIRELESS,
    NET_TYPE_ETHERNET
} NET_CONNECTION_TYPE;

typedef struct _WLAN_NETWORK_ENTRY {
    WCHAR ssid[MAX_SSID_LEN];
    char  bssid[MAX_BSSID_LEN];
    int   signal_percent;      /* 0 - 100 */
    int   signal_bars;         /* 0 - 5 */
    WCHAR security[MAX_SECURITY_LEN]; /* e.g. L"WPA2", L"WPA3", L"Open" */
    BOOL  is_secure;
    BOOL  is_connected;
    BOOL  is_adhoc;
    BOOL  is_saved;
} WLAN_NETWORK_ENTRY;

typedef struct _NET_STATUS_INFO {
    NET_CONNECTION_TYPE conn_type;
    BOOL  has_adapter;         /* FALSE when the host has no network interface at all */
    BOOL  is_connected;
    BOOL  is_enabled;
    WCHAR active_ssid[MAX_SSID_LEN];
    WCHAR active_device[32];
    WCHAR adapter_name[128];
    WCHAR ip_address[32];
    WCHAR subnet_mask[32];
    WCHAR default_gateway[32];
    int   signal_percent;      /* 0 - 100 */
    int   signal_bars;         /* 0 - 5 */
    DWORD speed_mbps;          /* 0 when the host does not report a link speed */
    DWORD duration_seconds;
    ULONGLONG bytes_sent;
    ULONGLONG bytes_received;
    ULONGLONG packets_sent;
    ULONGLONG packets_received;
} NET_STATUS_INFO;

void net_backend_init(void);
BOOL net_backend_get_status(NET_STATUS_INFO *info);
int  net_backend_scan_wireless(WLAN_NETWORK_ENTRY *entries, int max_entries);
/* both wait for the result with owner disabled; error gets the reason in plain words when they fail.
 * reason (may be NULL) receives WEX_NET_FAIL_* on failure (0 on success). */
BOOL net_backend_connect_wireless(HWND owner, const WCHAR *ssid, const WCHAR *passphrase, DWORD *reason, WCHAR *error, int count);
BOOL net_backend_disconnect(HWND owner, WCHAR *error, int count);

/* the dialogs of the connection in use */
void net_props_show(HWND parent);
void wlan_status_show(HWND parent);

#endif /* __WINE_NET_BACKEND_H */
