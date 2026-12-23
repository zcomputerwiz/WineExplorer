/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Tests the Network Connections backend through wexhost against scripts/net-fake-bus.py
 * (or against an empty private bus to verify the no-NetworkManager path).
 *
 * Usage: network-connections-probe.exe [online|deny|bad|no-reapply|offline|no-resolved]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "wexhost.h"

static int failures;

static DWORD (WINAPI *pWexNetList)(WEX_NET_CONNECTION *, DWORD, DWORD *);
static DWORD (WINAPI *pWexNetGetDetails)(const char *, WEX_NET_DETAILS *);
static DWORD (WINAPI *pWexNetGetIp)(const char *, WEX_NET_IP *);
static DWORD (WINAPI *pWexNetSetIp)(HWND, const char *, const WEX_NET_IP *, DWORD, char *, DWORD);
static DWORD (WINAPI *pWexNetAction)(HWND, const char *, DWORD, DWORD *, char *, DWORD);
static DWORD (WINAPI *pWexNetRename)(HWND, const char *, const char *, char *, DWORD);
static DWORD (WINAPI *pWexNetJoinWifi)(HWND, const char *, const char *, BOOL, DWORD *, char *, DWORD);
static DWORD (WINAPI *pWexNetScanWifi)(WEX_WIFI_AP *, DWORD, DWORD *);
static DWORD (WINAPI *pWexDnsFlush)(void);

static void check(int cond, const char *label)
{
    printf("%s %s\n", cond ? "PASS" : "FAIL", label);
    fflush(stdout);
    if (!cond) failures++;
}

static int load_wexhost(void)
{
    HMODULE mod = LoadLibraryW(L"wexhost.dll");
    if (!mod) return 0;
#define LOAD(n) p##n = (void *)GetProcAddress(mod, #n); if (!p##n) return 0
    LOAD(WexNetList);
    LOAD(WexNetGetDetails);
    LOAD(WexNetGetIp);
    LOAD(WexNetSetIp);
    LOAD(WexNetAction);
    LOAD(WexNetRename);
    LOAD(WexNetJoinWifi);
    LOAD(WexNetScanWifi);
    LOAD(WexDnsFlush);
#undef LOAD
    return 1;
}

static int find_con(const WEX_NET_CONNECTION *list, DWORD count, const char *key)
{
    DWORD i;
    for (i = 0; i < count; i++)
        if (!strcmp(list[i].key, key)) return (int)i;
    return -1;
}

static void run_offline(void)
{
    WEX_NET_CONNECTION list[8];
    DWORD count = 99, err;

    err = pWexNetList(list, 8, &count);
    check(err == ERROR_NOT_SUPPORTED && count == 0, "no NetworkManager: WexNetList returns ERROR_NOT_SUPPORTED");
    err = pWexDnsFlush();
    check(err == ERROR_NOT_SUPPORTED, "no resolved: WexDnsFlush returns ERROR_NOT_SUPPORTED");
}

static void run_no_resolved(void)
{
    DWORD err = pWexDnsFlush();
    check(err == ERROR_NOT_SUPPORTED, "without systemd-resolved: WexDnsFlush returns ERROR_NOT_SUPPORTED");
}

static void run_deny(void)
{
    WEX_NET_IP ip;
    char msg[512];
    DWORD err;

    memset(&ip, 0, sizeof(ip));
    ip.method = WEX_NET_IP_AUTO;
    err = pWexNetSetIp(NULL, "eth0", &ip, WEX_NET_SET_IP4, msg, sizeof(msg));
    check(err == ERROR_ACCESS_DENIED, "PermissionDenied maps to ERROR_ACCESS_DENIED");
}

static void run_bad(void)
{
    WEX_NET_IP ip;
    char msg[512];
    DWORD err;

    memset(&ip, 0, sizeof(ip));
    ip.method = WEX_NET_IP_MANUAL;
    strcpy(ip.addresses, "192.168.10.50/24");
    err = pWexNetSetIp(NULL, "eth0", &ip, WEX_NET_SET_IP4, msg, sizeof(msg));
    check(err != ERROR_SUCCESS && strstr(msg, "invalid prefix") != NULL,
          "InvalidProperty error preserves NetworkManager message");
}

static void run_no_reapply(void)
{
    WEX_NET_IP ip;
    char msg[512];
    DWORD err;

    memset(&ip, 0, sizeof(ip));
    ip.method = WEX_NET_IP_MANUAL;
    strcpy(ip.addresses, "192.168.10.60/24");
    strcpy(ip.gateways, "192.168.10.1/0");
    err = pWexNetSetIp(NULL, "eth0", &ip, WEX_NET_SET_IP4, msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "WexNetSetIp falls back to ActivateConnection when Reapply fails");
}

static int find_ap(const WEX_WIFI_AP *aps, DWORD count, const char *ssid)
{
    DWORD i;
    for (i = 0; i < count; i++)
        if (!strcmp(aps[i].ssid, ssid)) return (int)i;
    return -1;
}

static void run_online(void)
{
    static const char long_suffix[] =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.bbbbbbbbbbbbbbbbbbbbbbbbbbbbbb.cccccccccccccccccccccccccccccc.example";
    WEX_NET_CONNECTION list[16];
    WEX_WIFI_AP aps[16];
    WEX_NET_DETAILS det;
    WEX_NET_IP ip;
    DWORD count = 0, err, reason = 0;
    char msg[512];
    int eth, wifi, vpn, br, docker, ap;

    err = pWexNetList(list, 16, &count);
    check(err == ERROR_SUCCESS, "WexNetList succeeds");
    eth = find_con(list, count, "eth0");
    wifi = find_con(list, count, "wlan0");
    vpn = find_con(list, count, "11111111-1111-1111-1111-111111111111");
    br = find_con(list, count, "22222222-2222-2222-2222-222222222222");
    docker = find_con(list, count, "33333333-3333-3333-3333-333333333333");
    check(eth >= 0 && list[eth].type == WEX_NET_ETHERNET && list[eth].state == WEX_NET_STATE_CONNECTED,
          "Ethernet adapter listed as connected");
    check(wifi >= 0 && list[wifi].type == WEX_NET_WIFI && list[wifi].state == WEX_NET_STATE_DISCONNECTED,
          "Wi-Fi adapter listed as disconnected");
    check(vpn >= 0 && list[vpn].type == WEX_NET_VPN && !strcmp(list[vpn].name, "Work VPN"),
          "user VPN listed with profile name");
    check(br >= 0 && list[br].type == WEX_NET_BRIDGE && !strcmp(list[br].name, "Lab Bridge"),
          "user bridge listed");
    check(docker < 0, "NM-generated docker0 bridge hidden");

    err = pWexNetGetDetails("eth0", &det);
    check(err == ERROR_SUCCESS && det.dhcp && strstr(det.addresses, "192.168.10.25/24") != NULL,
          "WexNetGetDetails returns DHCP IPv4 address");
    check(!strcmp(det.gateway, "192.168.10.1") && !strcmp(det.dhcp_server, "192.168.10.1") &&
          det.lease_obtained > 0 && det.lease_expires > det.lease_obtained,
          "WexNetGetDetails returns gateway, DHCP server, and lease times");
    check(strstr(det.dns, "1.1.1.1") != NULL && strstr(det.addresses6, "2001:db8::25/64") != NULL,
          "WexNetGetDetails returns DNS and IPv6 addresses");

    err = pWexNetGetIp("22222222-2222-2222-2222-222222222222", &ip);
    check(err == ERROR_SUCCESS && ip.method == WEX_NET_IP_MANUAL && ip.method6 == WEX_NET_IP_DISABLED &&
          !strcmp(ip.addresses, "10.20.0.1/24"),
          "WexNetGetIp reads manual IPv4 and disabled IPv6 on bridge");

    ip.method = WEX_NET_IP_MANUAL;
    strcpy(ip.addresses, "192.168.10.50/24");
    strcpy(ip.gateways, "192.168.10.1/100");
    strcpy(ip.dns, "9.9.9.9 1.1.1.1");
    strcpy(ip.search, long_suffix);
    ip.method6 = WEX_NET_IP_MANUAL;
    strcpy(ip.addresses6, "2001:db8::50/64");
    strcpy(ip.gateway6, "2001:db8::1");
    strcpy(ip.dns6, "2001:4860:4860::8888");
    err = pWexNetSetIp(NULL, "eth0", &ip, WEX_NET_SET_IP4 | WEX_NET_SET_IP6, msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "WexNetSetIp writes IPv4/IPv6 settings and reapplies");

    memset(&ip, 0, sizeof(ip));
    err = pWexNetGetIp("eth0", &ip);
    check(err == ERROR_SUCCESS && ip.method == WEX_NET_IP_MANUAL &&
          !strcmp(ip.addresses, "192.168.10.50/24") && !strcmp(ip.gateways, "192.168.10.1/100") &&
          !strcmp(ip.dns, "9.9.9.9 1.1.1.1") && strlen(ip.search) == 100 && !strcmp(ip.search, long_suffix) &&
          ip.method6 == WEX_NET_IP_MANUAL && !strcmp(ip.addresses6, "2001:db8::50/64") &&
          !strcmp(ip.gateway6, "2001:db8::1") && !strcmp(ip.dns6, "2001:4860:4860::8888"),
          "WexNetGetIp reads back written IPv4 (100-char DNS suffix) and IPv6 settings");

    err = pWexNetRename(NULL, "11111111-1111-1111-1111-111111111111", "Office VPN", msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "WexNetRename updates VPN profile name");

    err = pWexNetAction(NULL, "eth0", WEX_NET_ACTION_RENEW, &reason, msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "WexNetAction renew succeeds");

    count = 0;
    err = pWexNetScanWifi(aps, 16, &count);
    ap = find_ap(aps, count, "HomeWifi");
    check(err == ERROR_SUCCESS && ap >= 0 && !aps[ap].saved, "HomeWifi is not saved before first join");

    err = pWexNetJoinWifi(NULL, "HomeWifi", "wrongpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_CONNECTION_ABORTED && reason == WEX_NET_FAIL_KEY,
          "WexNetJoinWifi reports wrong key instead of claiming success");

    err = pWexNetJoinWifi(NULL, "HomeWifi", "correctpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "WexNetJoinWifi succeeds with correct key");

    count = 0;
    err = pWexNetScanWifi(aps, 16, &count);
    ap = find_ap(aps, count, "HomeWifi");
    check(err == ERROR_SUCCESS && ap >= 0 && aps[ap].saved, "HomeWifi is marked saved after first join");

    err = pWexNetJoinWifi(NULL, "HomeWifi", "", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "second WexNetJoinWifi activates saved profile without a key");

    err = pWexNetJoinWifi(NULL, "HomeWifi", "wrongpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_CONNECTION_ABORTED && reason == WEX_NET_FAIL_KEY,
          "WexNetJoinWifi reports refused key on saved profile");

    err = pWexNetJoinWifi(NULL, "HomeWifi", "", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_CONNECTION_ABORTED && reason == WEX_NET_FAIL_KEY,
          "WexNetJoinWifi reports refused saved key without a new key");

    err = pWexNetJoinWifi(NULL, "HomeWifi", "correctpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "WexNetJoinWifi updates saved profile with right key");

    err = pWexDnsFlush();
    check(err == ERROR_SUCCESS, "WexDnsFlush succeeds when systemd-resolved is present");

    err = pWexNetGetIp("missing-uuid", &ip);
    check(err == ERROR_NOT_FOUND, "missing connection returns ERROR_NOT_FOUND");
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "online";

    check(load_wexhost(), "wexhost exports available");
    if (!failures)
    {
        if (!strcmp(mode, "offline")) run_offline();
        else if (!strcmp(mode, "no-resolved")) run_no_resolved();
        else if (!strcmp(mode, "deny")) run_deny();
        else if (!strcmp(mode, "bad")) run_bad();
        else if (!strcmp(mode, "no-reapply")) run_no_reapply();
        else run_online();
    }
    printf("COMPLETE: %d failures\n", failures);
    return failures != 0;
}
