/*
 * WineExplorer Desktop Environment - Network Backend Implementation
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Connection state, Wi-Fi scanning and connecting go through NetworkManager's D-Bus API (wexhost); traffic
 * counters come from /proc, addresses from iphlpapi.  Nothing in here invents data: when the host does not
 * provide a value the field is left empty / zero and the UI hides it.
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>
#include <shellapi.h>
#include <iphlpapi.h>
#include <wexhost.h>

#include "wine/debug.h"
#include "wexnet.h"
#include "netcon.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

static char g_sae_only[MAX_NETWORKS][MAX_SSID_LEN];   /* SSIDs of the last scan that need WPA3 (SAE) */
static int g_sae_count;

/* ------------------------------------------------------------------ sysfs / procfs */

int signal_to_bars(int percent)
{
    if (percent <= 0) return 0;
    if (percent < 25) return 1;
    if (percent < 50) return 2;
    if (percent < 70) return 3;
    if (percent < 85) return 4;
    return 5;
}

static BOOL read_sysfs_line(const char *iface, const char *file, char *out, size_t size)
{
    char path[160];
    FILE *f;

    snprintf(path, sizeof(path), "/sys/class/net/%s/%s", iface, file);
    if (!(f = fopen(path, "r"))) return FALSE;
    out[0] = 0;
    if (fgets(out, (int)size, f)) out[strcspn(out, "\r\n")] = 0;
    fclose(f);
    return out[0] != 0;
}

/* Hardware description from the PCI ids database, e.g. "Intel Corporation 82540EM Gigabit Ethernet Controller". */
static BOOL pci_description(const char *iface, char *out, size_t size)
{
    static const char *const dbs[] = { "/usr/share/misc/pci.ids", "/usr/share/hwdata/pci.ids" };
    char vendor[16], device[16], line[256];
    unsigned vid, did;
    char vname[128] = "";
    FILE *f = NULL;
    size_t i;

    if (!read_sysfs_line(iface, "device/vendor", vendor, sizeof(vendor)) ||
        !read_sysfs_line(iface, "device/device", device, sizeof(device)) ||
        sscanf(vendor, "%x", &vid) != 1 || sscanf(device, "%x", &did) != 1)
        return FALSE;

    for (i = 0; i < ARRAY_SIZE(dbs) && !f; i++) f = fopen(dbs[i], "r");
    if (!f) return FALSE;

    while (fgets(line, sizeof(line), f))
    {
        unsigned id;
        char name[128];
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '#' || !line[0]) continue;
        if (line[0] != '\t')
        {
            if (vname[0]) break;                         /* passed our vendor without finding the device */
            if (sscanf(line, "%x %127[^\n]", &id, name) == 2 && id == vid) lstrcpynA(vname, name, sizeof(vname));
        }
        else if (vname[0] && line[1] != '\t')
        {
            if (sscanf(line + 1, "%x %127[^\n]", &id, name) == 2 && id == did)
            {
                snprintf(out, size, "%s %s", vname, name);
                fclose(f);
                return TRUE;
            }
        }
    }
    fclose(f);
    return FALSE;
}

/* Counters of one interface from /proc/net/dev; with no name, the busiest non-loopback interface (name returned). */
static BOOL read_interface_counters(char *iface, size_t size, ULONGLONG *rx_b, ULONGLONG *rx_p,
                                    ULONGLONG *tx_b, ULONGLONG *tx_p)
{
    FILE *f = fopen("/proc/net/dev", "r");
    char line[512];
    BOOL found = FALSE;
    BOOL want_named = iface[0] != 0;

    if (!f) return FALSE;
    while (fgets(line, sizeof(line), f))
    {
        char name[32] = "", *p = line, *colon = strchr(line, ':');
        ULONGLONG a, b, c, d;
        if (!colon) continue;
        while (*p == ' ') p++;
        lstrcpynA(name, p, min((int)sizeof(name), (int)(colon - p) + 1));
        if (!strcmp(name, "lo")) continue;
        if (want_named && strcmp(name, iface)) continue;
        if (sscanf(colon + 1, "%llu %llu %*u %*u %*u %*u %*u %*u %llu %llu", &a, &b, &c, &d) < 4) continue;
        if (!found || b + d > *rx_p + *tx_p)
        {
            if (!want_named) lstrcpynA(iface, name, (int)size);
            *rx_b = a; *rx_p = b; *tx_b = c; *tx_p = d;
            found = TRUE;
        }
    }
    fclose(f);
    return found;
}

/* ------------------------------------------------------------------ connections */

static const WCHAR options_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Network\\Connections";

static void from_utf8(const char *src, WCHAR *dst, int count)
{
    if (!MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, count)) dst[count - 1] = 0;
}

void netcon_key(const NETCON *con, char key[64])
{
    if (!WideCharToMultiByte(CP_UTF8, 0, con->key, -1, key, 64, NULL, NULL)) key[63] = 0;
}

/* The adapter's description. The database of PCI names is long, so what was found in it is kept. */
static void adapter_description(const char *ifname, const char *driver, WCHAR *out, int count)
{
    static struct { char ifname[32]; WCHAR text[128]; } known[16];
    static SRWLOCK lock = SRWLOCK_INIT;
    char text[160];
    unsigned int i;

    AcquireSRWLockExclusive(&lock);
    for (i = 0; i < ARRAY_SIZE(known) && known[i].ifname[0]; i++) if (!strcmp(known[i].ifname, ifname)) break;
    if (i < ARRAY_SIZE(known) && known[i].ifname[0]) lstrcpynW(out, known[i].text, count);
    else
    {
        if (!pci_description(ifname, text, sizeof(text)))
        {
            if (driver[0]) snprintf(text, sizeof(text), "Network adapter %s (%s)", ifname, driver);
            else snprintf(text, sizeof(text), "Network adapter %s", ifname);
        }
        from_utf8(text, out, count);
        if (i < ARRAY_SIZE(known))
        {
            lstrcpynA(known[i].ifname, ifname, sizeof(known[i].ifname));
            lstrcpynW(known[i].text, out, ARRAY_SIZE(known[i].text));
        }
    }
    ReleaseSRWLockExclusive(&lock);
}

static int __cdecl compare_connections(const void *a, const void *b)
{
    const WEX_NET_CONNECTION *x = a, *y = b;

    /* the adapters first, by their interface: "Local Area Connection 2" stays the same one */
    if (x->type != y->type) return x->type < y->type ? -1 : 1;
    return strcmp(x->type >= WEX_NET_VPN ? x->name : x->ifname, y->type >= WEX_NET_VPN ? y->name : y->ifname);
}

/* Windows XP's name of an adapter, unless the user gave it another */
static void adapter_name(NETCON *con, unsigned int number)
{
    const WCHAR *name = con->type == WEX_NET_WIFI ? L"Wireless Network Connection" : L"Local Area Connection";
    DWORD size = sizeof(con->name);
    WCHAR path[200];

    swprintf(path, ARRAY_SIZE(path), L"%ls\\%ls", options_key, con->key);
    if (!RegGetValueW(HKEY_CURRENT_USER, path, L"Name", RRF_RT_REG_SZ, NULL, con->name, &size) && con->name[0]) return;
    if (number == 1) lstrcpyW(con->name, name);
    else swprintf(con->name, ARRAY_SIZE(con->name), L"%ls %u", name, number);
}

/* Without NetworkManager: the adapter the kernel shows, which cannot be changed from here */
static BOOL kernel_connection(NETCON *con)
{
    char iface[32] = "", tmp[160];
    ULONGLONG a, b, c, d;

    if (!read_interface_counters(iface, sizeof(iface), &a, &b, &c, &d)) return FALSE;
    memset(con, 0, sizeof(*con));
    from_utf8(iface, con->key, ARRAY_SIZE(con->key));
    from_utf8(iface, con->ifname, ARRAY_SIZE(con->ifname));
    snprintf(tmp, sizeof(tmp), "/sys/class/net/%s/wireless", iface);
    con->type = GetFileAttributesA(tmp) != INVALID_FILE_ATTRIBUTES ? WEX_NET_WIFI : WEX_NET_ETHERNET;
    con->state = read_sysfs_line(iface, "operstate", tmp, sizeof(tmp)) && !strcmp(tmp, "up") ?
                 WEX_NET_STATE_CONNECTED : con->type == WEX_NET_WIFI ? WEX_NET_STATE_DISCONNECTED : WEX_NET_STATE_UNPLUGGED;
    if (read_sysfs_line(iface, "speed", tmp, sizeof(tmp)) && atoi(tmp) > 0) con->speed_mbps = atoi(tmp);
    if (read_sysfs_line(iface, "address", tmp, sizeof(tmp))) from_utf8(tmp, con->hwaddr, ARRAY_SIZE(con->hwaddr));
    adapter_description(iface, "", con->device, ARRAY_SIZE(con->device));
    adapter_name(con, 1);
    return TRUE;
}

int netcon_list(NETCON *list, int max)
{
    WEX_NET_CONNECTION *raw = calloc(NETCON_MAX, sizeof(*raw));
    DWORD count = 0, i, numbers[2] = {0};
    int n = 0;

    if (!raw || max <= 0) { free(raw); return 0; }
    if (WexNetList(raw, NETCON_MAX, &count))
    {
        free(raw);
        return kernel_connection(list);
    }
    if (count > NETCON_MAX) count = NETCON_MAX;
    qsort(raw, count, sizeof(*raw), compare_connections);
    for (i = 0; i < count && n < max; i++)
    {
        NETCON *con = &list[n++];

        memset(con, 0, sizeof(*con));
        from_utf8(raw[i].key, con->key, ARRAY_SIZE(con->key));
        from_utf8(raw[i].ifname, con->ifname, ARRAY_SIZE(con->ifname));
        from_utf8(raw[i].ssid, con->ssid, ARRAY_SIZE(con->ssid));
        from_utf8(raw[i].hwaddr, con->hwaddr, ARRAY_SIZE(con->hwaddr));
        con->type = raw[i].type;
        con->state = raw[i].state;
        con->managed = raw[i].managed;
        con->has_profile = raw[i].has_profile;
        con->limited = raw[i].limited;
        con->signal = raw[i].signal;
        con->speed_mbps = raw[i].speed_mbps;
        if (con->type == WEX_NET_ETHERNET || con->type == WEX_NET_WIFI)
        {
            adapter_name(con, ++numbers[con->type == WEX_NET_WIFI]);
            adapter_description(raw[i].ifname, raw[i].driver, con->device, ARRAY_SIZE(con->device));
        }
        else
        {
            from_utf8(raw[i].name, con->name, ARRAY_SIZE(con->name));
            lstrcpyW(con->device, con->type == WEX_NET_VPN ? L"Virtual private network adapter" : L"Network bridge");
        }
    }
    free(raw);
    return n;
}

BOOL netcon_find(const WCHAR *key, NETCON *con)
{
    NETCON *list = calloc(NETCON_MAX, sizeof(*list));
    int count = list ? netcon_list(list, NETCON_MAX) : 0, i, pick = -1;

    for (i = 0; i < count; i++)
    {
        if (key && key[0])
        {
            if (!wcscmp(list[i].key, key)) { pick = i; break; }
        }
        else if (list[i].type != WEX_NET_ETHERNET && list[i].type != WEX_NET_WIFI) continue;
        else if (list[i].state == WEX_NET_STATE_CONNECTED) { pick = i; break; }
        else if (pick < 0) pick = i;
    }
    if (pick >= 0) *con = list[pick];
    else memset(con, 0, sizeof(*con));
    free(list);
    return pick >= 0;
}

BOOL netcon_is_on(const NETCON *con)
{
    if (con->state == WEX_NET_STATE_DISABLED) return FALSE;
    /* a Wi-Fi adapter without a network is on; anything else that is not connected can be connected (tried again) */
    return con->state != WEX_NET_STATE_DISCONNECTED || con->type == WEX_NET_WIFI;
}

/* NetworkManager can neither connect nor disconnect an adapter without its cable */
BOOL netcon_can_switch(const NETCON *con)
{
    return con->managed && con->state != WEX_NET_STATE_UNPLUGGED;
}

const WCHAR *netcon_type_text(const NETCON *con)
{
    switch (con->type)
    {
    case WEX_NET_VPN:    return L"Virtual Private Network";
    case WEX_NET_BRIDGE: return L"Network Bridge";
    default:             return L"LAN or High-Speed Internet";
    }
}

const WCHAR *netcon_status_text(const NETCON *con)
{
    if (con->limited) return L"Limited or no connectivity";
    switch (con->state)
    {
    case WEX_NET_STATE_DISABLED:      return L"Disabled";
    case WEX_NET_STATE_UNPLUGGED:     return L"Network cable unplugged";
    case WEX_NET_STATE_CONNECTING:    return L"Connecting";
    case WEX_NET_STATE_ACQUIRING:     return L"Acquiring network address";
    case WEX_NET_STATE_CONNECTED:     return L"Connected";
    case WEX_NET_STATE_DISCONNECTING: return L"Disconnecting";
    default: return con->type == WEX_NET_VPN ? L"Disconnected" : L"Not connected";
    }
}

void netcon_speed_text(DWORD mbps, WCHAR text[32])
{
    if (!mbps) text[0] = 0;
    else if (mbps >= 1000) swprintf(text, 32, L"%lu.%lu Gbps", mbps / 1000, mbps % 1000 / 100);
    else swprintf(text, 32, L"%lu.0 Mbps", mbps);
}

void prefix_to_mask(unsigned int prefix, WCHAR mask[16])
{
    unsigned int bits = prefix ? ~0u << (32 - min(prefix, 32)) : 0;

    swprintf(mask, 16, L"%u.%u.%u.%u", bits >> 24, (bits >> 16) & 255, (bits >> 8) & 255, bits & 255);
}

BOOL list_word(const char *list, int index, WCHAR *word, int count, unsigned int *number)
{
    char text[128], *slash;
    size_t len;

    word[0] = 0;
    if (number) *number = 0;
    for (;;)
    {
        list += strspn(list, " ");
        if (!(len = strcspn(list, " "))) return FALSE;
        if (!index--) break;
        list += len;
    }
    snprintf(text, sizeof(text), "%.*s", (int)len, list);
    if ((slash = strchr(text, '/')))
    {
        *slash = 0;
        if (number) *number = strtoul(slash + 1, NULL, 10);
    }
    from_utf8(text, word, count);
    return TRUE;
}

void list_add(char *list, size_t size, const WCHAR *word)
{
    size_t len = strlen(list);
    char text[256];

    if (!WideCharToMultiByte(CP_UTF8, 0, word, -1, text, sizeof(text), NULL, NULL) || len + strlen(text) + 2 > size) return;
    snprintf(list + len, size - len, "%s%s", len ? " " : "", text);
}

/* The addresses of a connection. Without NetworkManager they come from the Windows side, which knows less. */
BOOL netcon_details(const NETCON *con, WEX_NET_DETAILS *details)
{
    IP_ADAPTER_INFO adapters[16], *p;
    ULONG len = sizeof(adapters);
    char key[64], ifname[32];

    memset(details, 0, sizeof(*details));
    netcon_key(con, key);
    if (con->managed && !WexNetGetDetails(key, details)) return TRUE;
    WideCharToMultiByte(CP_UTF8, 0, con->ifname, -1, ifname, sizeof(ifname), NULL, NULL);
    if (con->state != WEX_NET_STATE_CONNECTED || GetAdaptersInfo(adapters, &len)) return FALSE;
    for (p = adapters; p; p = p->Next)
    {
        const char *ip = p->IpAddressList.IpAddress.String, *mask = p->IpAddressList.IpMask.String;
        unsigned int a, b, c, d, bits, prefix = 0;

        if (!ip[0] || !strcmp(ip, "0.0.0.0") || !strncmp(ip, "127.", 4) || strcmp(p->Description, ifname)) continue;
        if (sscanf(mask, "%u.%u.%u.%u", &a, &b, &c, &d) == 4)
            for (bits = a << 24 | b << 16 | c << 8 | d; bits & 0x80000000; bits <<= 1) prefix++;
        snprintf(details->addresses, sizeof(details->addresses), "%s/%u", ip, prefix);
        if (strcmp(p->GatewayList.IpAddress.String, "0.0.0.0"))
            lstrcpynA(details->gateway, p->GatewayList.IpAddress.String, sizeof(details->gateway));
        return TRUE;
    }
    return FALSE;
}

BOOL netcon_counters(const NETCON *con, struct net_counters *counters)
{
    char iface[32];

    memset(counters, 0, sizeof(*counters));
    if (!con->ifname[0] || !WideCharToMultiByte(CP_UTF8, 0, con->ifname, -1, iface, sizeof(iface), NULL, NULL)) return FALSE;
    return read_interface_counters(iface, sizeof(iface), &counters->bytes_received, &counters->packets_received,
                                   &counters->bytes_sent, &counters->packets_sent);
}

void netcon_error_text(DWORD err, DWORD reason, const char *message, WCHAR *text, int count)
{
    static const WCHAR *const reasons[] =
    {
        L"The connection could not be made.",
        L"The network key or password is missing or not correct.",
        L"The network did not give this computer an address.",
        L"The network did not answer in time.",
        L"The wireless network is not in range.",
        L"The network cable is unplugged.",
    };
    WCHAR detail[512];

    if (count <= 0) return;
    switch (err)
    {
    case ERROR_ACCESS_DENIED:
    case ERROR_CANCELLED:
        lstrcpynW(text, L"Changing network connections needs the permission of an administrator, and it was not given.", count);
        return;
    case ERROR_NOT_SUPPORTED:
        if (message && message[0])
        {
            from_utf8(message, text, count);
            return;
        }
        lstrcpynW(text, L"NetworkManager, the service that looks after the network, does not run on this computer.", count);
        return;
    case ERROR_NOT_FOUND:
        lstrcpynW(text, L"This connection does not exist any more, or it has no settings.", count);
        return;
    case ERROR_NOT_READY:
        lstrcpynW(text, L"The switch for wireless networks on this computer is off.", count);
        return;
    case ERROR_FILENAME_EXCED_RANGE:
        lstrcpynW(text, L"The name is too long. Type a shorter name.", count);
        return;
    case ERROR_TIMEOUT:
    case ERROR_CONNECTION_ABORTED:
        if (reason & WEX_NET_FAIL_UNSURE)
            lstrcpynW(text, L"The network did not accept the network key or password, or the signal is too weak.", count);
        else lstrcpynW(text, reasons[(reason & WEX_NET_FAIL_REASON_MASK) < ARRAY_SIZE(reasons) ? (reason & WEX_NET_FAIL_REASON_MASK) : 0], count);
        break;
    default:
        lstrcpynW(text, L"NetworkManager did not accept the change.", count);
        if (message && message[0])
        {
            from_utf8(message, detail, ARRAY_SIZE(detail));
            if (lstrlenW(text) + 3 < count)
            {
                int avail = count - lstrlenW(text) - 3;
                lstrcatW(text, L"\n\n");
                lstrcpynW(text + lstrlenW(text), detail, avail + 1);
            }
        }
        break;
    }
    if ((reason & WEX_NET_FAIL_RESTORE_FAILED) && lstrlenW(text) + 3 < count)
    {
        static const WCHAR restore_note[] =
            L"\n\nThe previous network key could not be restored. Type the network key to connect again.";
        int avail = count - lstrlenW(text) - 1;
        lstrcpynW(text + lstrlenW(text), restore_note, avail + 1);
    }
}

BOOL netcon_enable(HWND owner, const NETCON *con, BOOL enable)
{
    char key[64], message[512];
    WCHAR why[700], text[900];
    DWORD err, reason;
    HCURSOR old = SetCursor(LoadCursorW(NULL, (const WCHAR *)IDC_WAIT));

    netcon_key(con, key);
    err = WexNetAction(owner, key, enable ? WEX_NET_ACTION_ENABLE : WEX_NET_ACTION_DISABLE, &reason, message, sizeof(message));
    SetCursor(old);
    if (!err) return TRUE;
    netcon_error_text(err, reason, message, why, ARRAY_SIZE(why));
    swprintf(text, ARRAY_SIZE(text), L"%ls could not be %ls.\n\n%ls", con->name,
             con->type == WEX_NET_VPN ? (enable ? L"connected" : L"disconnected") : (enable ? L"enabled" : L"disabled"), why);
    MessageBoxW(owner, text, L"Network Connections", MB_OK | MB_ICONERROR);
    return FALSE;
}

BOOL netcon_rename(HWND owner, const NETCON *con, const WCHAR *name)
{
    NETCON *list = calloc(NETCON_MAX, sizeof(*list));
    char key[64], utf8[128], message[512];
    int count = list ? netcon_list(list, NETCON_MAX) : 0, i;
    WCHAR why[700], text[900], path[200];
    BOOL used = FALSE;
    DWORD err;

    for (i = 0; i < count; i++) if (wcscmp(list[i].key, con->key) && !wcsicmp(list[i].name, name)) used = TRUE;
    free(list);
    if (used || wcslen(name) >= ARRAY_SIZE(con->name))
    {
        swprintf(text, ARRAY_SIZE(text), used ? L"There is already a connection with the name \"%.200ls\". Type another name." :
                 L"The name \"%.200ls...\" is too long. Type another name.", name);
        MessageBoxW(owner, text, L"Network Connections", MB_OK | MB_ICONERROR);
        return FALSE;
    }
    if (con->type == WEX_NET_ETHERNET || con->type == WEX_NET_WIFI)
    {
        /* an adapter has no name in NetworkManager: this one is the user's own */
        swprintf(path, ARRAY_SIZE(path), L"%ls\\%ls", options_key, con->key);
        err = RegSetKeyValueW(HKEY_CURRENT_USER, path, L"Name", REG_SZ, name, (wcslen(name) + 1) * sizeof(WCHAR));
        if (!err)
        {
            netcon_changed();
            return TRUE;
        }
        swprintf(text, ARRAY_SIZE(text), L"%ls could not be renamed.\n\nThe new name could not be saved.", con->name);
        MessageBoxW(owner, text, L"Network Connections", MB_OK | MB_ICONERROR);
        return FALSE;
    }
    netcon_key(con, key);
    if (!WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, sizeof(utf8), NULL, NULL)) err = ERROR_FILENAME_EXCED_RANGE;
    else err = WexNetRename(owner, key, utf8, message, sizeof(message));
    if (!err) return TRUE;
    netcon_error_text(err, 0, message, why, ARRAY_SIZE(why));
    swprintf(text, ARRAY_SIZE(text), L"%ls could not be renamed.\n\n%ls", con->name, why);
    MessageBoxW(owner, text, L"Network Connections", MB_OK | MB_ICONERROR);
    return FALSE;
}

BOOL netcon_get_option(const WCHAR *key, const WCHAR *option)
{
    WCHAR path[200];
    DWORD value, size = sizeof(value);

    swprintf(path, ARRAY_SIZE(path), L"%ls\\%ls", options_key, key);
    if (!RegGetValueW(HKEY_CURRENT_USER, path, option, RRF_RT_REG_DWORD, NULL, &value, &size)) return value != 0;
    /* one setting for all connections, as it was before there were several */
    size = sizeof(value);
    if (!RegGetValueW(HKEY_CURRENT_USER, options_key, option, RRF_RT_REG_DWORD, NULL, &value, &size)) return value != 0;
    return TRUE;
}

void netcon_set_option(const WCHAR *key, const WCHAR *option, BOOL on)
{
    DWORD value = on != 0;
    WCHAR path[200];

    swprintf(path, ARRAY_SIZE(path), L"%ls\\%ls", options_key, key);
    RegSetKeyValueW(HKEY_CURRENT_USER, path, option, REG_DWORD, &value, sizeof(value));
}

/* A name or an option is the registry's, about which NetworkManager says nothing: the tray and the open folders are told. */
void netcon_changed(void)
{
    static const WCHAR *const classes[] = { NETTRAY_CLASS_NAME, NETMON_CLASS_NAME };
    unsigned int i;
    HWND hwnd;

    for (i = 0; i < ARRAY_SIZE(classes); i++)
        for (hwnd = NULL; (hwnd = FindWindowExW(NULL, hwnd, classes[i], NULL)); ) PostMessageW(hwnd, WM_NETCON_CHANGED, 0, 0);
}

void netcon_open(HWND owner, const WCHAR *what, const WCHAR *key)
{
    WCHAR param[160];

    /* without the W: rundll32 adds it, and hands an ANSI command line to a function that it finds by its full name */
    swprintf(param, ARRAY_SIZE(param), L"netshell.dll,NetConnections_RunDLL %ls %ls", what, key);
    ShellExecuteW(owner, L"open", L"rundll32.exe", param, NULL, SW_SHOWNORMAL);
}

/* ------------------------------------------------------------------ the connection in use, for the shell */

void net_backend_init(void)
{
}

BOOL net_backend_get_status(NET_STATUS_INFO *info)
{
    struct net_counters counters;
    WEX_NET_DETAILS details;
    unsigned int prefix;
    NETCON con;

    if (!info) return FALSE;
    memset(info, 0, sizeof(*info));
    info->is_enabled = TRUE;
    if (!netcon_find(NULL, &con)) return TRUE;

    info->has_adapter = TRUE;
    info->conn_type = con.type == WEX_NET_WIFI ? NET_TYPE_WIRELESS : NET_TYPE_ETHERNET;
    info->is_connected = con.state == WEX_NET_STATE_CONNECTED;
    info->is_enabled = con.state != WEX_NET_STATE_DISABLED;
    info->speed_mbps = con.speed_mbps;
    info->signal_percent = con.signal;
    info->signal_bars = signal_to_bars(con.signal);
    lstrcpynW(info->active_ssid, con.ssid[0] ? con.ssid : con.name, ARRAY_SIZE(info->active_ssid));
    lstrcpynW(info->active_device, con.ifname, ARRAY_SIZE(info->active_device));
    lstrcpynW(info->adapter_name, con.device, ARRAY_SIZE(info->adapter_name));
    if (netcon_counters(&con, &counters))
    {
        info->bytes_sent = counters.bytes_sent;
        info->bytes_received = counters.bytes_received;
        info->packets_sent = counters.packets_sent;
        info->packets_received = counters.packets_received;
    }
    if (netcon_details(&con, &details))
    {
        info->duration_seconds = details.duration;
        if (list_word(details.addresses, 0, info->ip_address, ARRAY_SIZE(info->ip_address), &prefix))
            prefix_to_mask(prefix, info->subnet_mask);
        from_utf8(details.gateway, info->default_gateway, ARRAY_SIZE(info->default_gateway));
    }
    return TRUE;
}

/* Visible Wi-Fi networks (empty when there is no Wi-Fi device or NetworkManager). */
int net_backend_scan_wireless(WLAN_NETWORK_ENTRY *entries, int max_entries)
{
    WEX_WIFI_AP aps[MAX_NETWORKS];
    DWORD count = 0, i;
    int n = 0;

    if (!entries || max_entries <= 0) return 0;
    memset(entries, 0, sizeof(WLAN_NETWORK_ENTRY) * max_entries);
    g_sae_count = 0;

    if (WexNetScanWifi(aps, ARRAY_SIZE(aps), &count)) return 0;

    for (i = 0; i < count && n < max_entries; i++)
    {
        WLAN_NETWORK_ENTRY *e = &entries[n++];
        MultiByteToWideChar(CP_UTF8, 0, aps[i].ssid, -1, e->ssid, MAX_SSID_LEN);
        e->signal_percent = min(100, aps[i].strength);
        e->signal_bars = signal_to_bars(e->signal_percent);
        e->is_connected = aps[i].connected;
        e->is_secure = aps[i].secured;
        e->is_saved = aps[i].saved;
        if (aps[i].secured)
            MultiByteToWideChar(CP_UTF8, 0, aps[i].security, -1, e->security, MAX_SECURITY_LEN);
        else
            lstrcpyW(e->security, L"Open (Unsecured)");
        if (aps[i].sae_only && g_sae_count < MAX_NETWORKS)
            lstrcpynA(g_sae_only[g_sae_count++], aps[i].ssid, MAX_SSID_LEN);
    }
    return n;
}

/* Joins a network and waits for the result; error gets the reason in plain words when it fails,
 * and reason (may be NULL) receives WEX_NET_FAIL_*. */
BOOL net_backend_connect_wireless(HWND owner, const WCHAR *ssid, const WCHAR *passphrase, DWORD *reason, WCHAR *error, int count)
{
    char a_ssid[MAX_SSID_LEN * 4] = "", a_pwd[256] = "", message[512];
    DWORD err, join_reason = WEX_NET_FAIL_OTHER;
    BOOL sae = FALSE;
    int i;

    error[0] = 0;
    if (reason) *reason = WEX_NET_FAIL_OTHER;
    /* text that is no valid UTF-16 is refused, not repaired: a repaired key would only be a wrong one */
    if (!ssid || !ssid[0] || !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, ssid, -1, a_ssid, sizeof(a_ssid), NULL, NULL))
    {
        lstrcpynW(error, L"The wireless network name is too long or not valid.", count);
        return FALSE;
    }
    if (passphrase && passphrase[0] && !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, passphrase, -1, a_pwd, sizeof(a_pwd), NULL, NULL))
    {
        SecureZeroMemory(a_pwd, sizeof(a_pwd));
        lstrcpynW(error, L"The network key is too long or not valid.", count);
        return FALSE;
    }
    for (i = 0; i < g_sae_count; i++) if (!strcmp(g_sae_only[i], a_ssid)) sae = TRUE;

    err = WexNetJoinWifi(owner, a_ssid, a_pwd, sae, &join_reason, message, sizeof(message));
    SecureZeroMemory(a_pwd, sizeof(a_pwd));
    TRACE("Connecting to Wi-Fi SSID %s: %lu\n", debugstr_a(a_ssid), err);
    if (reason) *reason = err ? join_reason : 0;
    if (err) netcon_error_text(err, join_reason, message, error, count);
    return !err;
}

/* Leaves the wireless network; the adapter stays on. */
BOOL net_backend_disconnect(HWND owner, WCHAR *error, int count)
{
    NETCON *list = calloc(NETCON_MAX, sizeof(*list));
    int n = list ? netcon_list(list, NETCON_MAX) : 0, i, pick = -1;
    DWORD err = ERROR_NOT_FOUND, reason = 0;
    char key[64], message[512] = "";

    error[0] = 0;
    for (i = 0; i < n; i++)
    {
        if (list[i].type != WEX_NET_WIFI) continue;
        if (list[i].state == WEX_NET_STATE_CONNECTED) { pick = i; break; }
        if (pick < 0) pick = i;
    }
    if (pick >= 0)
    {
        netcon_key(&list[pick], key);
        err = WexNetAction(owner, key, WEX_NET_ACTION_LEAVE, &reason, message, sizeof(message));
    }
    free(list);
    if (err) netcon_error_text(err, reason, message, error, count);
    return !err;
}
