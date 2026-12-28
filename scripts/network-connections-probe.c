/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Tests the Network Connections backend through wexhost against scripts/net-fake-bus.py
 * (or against an empty private bus to verify the no-NetworkManager path).
 *
 * Usage: network-connections-probe.exe [online|deny|bad|no-reapply|timeout-wifi|scan-only|offline|no-resolved]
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
    check(GetProcAddress(mod, "WexNetConnectWifi") == NULL, "WexNetConnectWifi export removed");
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

static void run_scan_only(void)
{
    WEX_WIFI_AP aps[16];
    DWORD count = 0, err;
    int home, eap, ap_mode, keyring;

    err = pWexNetScanWifi(aps, 16, &count);
    home = find_ap(aps, count, "HomeWifi");
    eap = find_ap(aps, count, "CorpEAP");
    ap_mode = find_ap(aps, count, "APSameName");
    keyring = find_ap(aps, count, "KeyringWifi");
    check(err == ERROR_SUCCESS && count >= 6, "WexNetScanWifi returns all APs");
    check(home >= 0 && !aps[home].saved, "HomeWifi is not saved before first join");
    check(eap >= 0 && aps[eap].saved, "CorpEAP client profile is marked saved");
    check(ap_mode >= 0 && !aps[ap_mode].saved, "APSameName mode=ap profile is not treated as saved");
    check(keyring >= 0 && aps[keyring].saved, "KeyringWifi client profile is marked saved");
}

static void run_timeout_wifi(void)
{
    char msg[512];
    DWORD err, reason = 0;

    err = pWexNetJoinWifi(NULL, "KeyringWifi", "wrongpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_TIMEOUT && reason == WEX_NET_FAIL_OTHER,
          "KeyringWifi join fails with ERROR_TIMEOUT when NM does not reply");

    /* W5: psk-flags=1 with unreadable secret clears psk on ANY failure (including timeout) */
    err = pWexNetJoinWifi(NULL, "KeyringNoSecWifi", "wrongpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_TIMEOUT && reason == WEX_NET_FAIL_OTHER,
          "W5: KeyringNoSecWifi join fails with ERROR_TIMEOUT");

    /* W5: psk-flags missing/0 with unreadable secret leaves new key in on non-KEY failure */
    err = pWexNetJoinWifi(NULL, "NoKeyWifi", "wrongpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_TIMEOUT && reason == WEX_NET_FAIL_OTHER,
          "W5: NoKeyWifi join fails with ERROR_TIMEOUT");
}

/* new passwords for two saved networks with WPA3, without the flag that says so: what the list of networks gives for the
 * stronger access point, which has WPA2 alone */
static void run_sae(void)
{
    char msg[512];
    DWORD err, reason = 0;

    err = pWexNetJoinWifi(NULL, "Guarded", "correctpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "Guarded is joined with a new password");
    err = pWexNetJoinWifi(NULL, "Moved", "correctpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "Moved is joined with a new password");
}

static void run_deny_restore(void)
{
    char msg[512];
    DWORD err, reason = 0;

    err = pWexNetJoinWifi(NULL, "KeyringWifi", "wrongpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_CONNECTION_ABORTED && (reason & WEX_NET_FAIL_KEY) &&
          (reason & WEX_NET_FAIL_RESTORE_FAILED),
          "W6: refused restore sets WEX_NET_FAIL_RESTORE_FAILED");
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

    /* W5: after the refused key on HomeWifi, the old valid key must be restored! */
    err = pWexNetJoinWifi(NULL, "HomeWifi", "", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_SUCCESS,
          "WexNetJoinWifi keeps old valid key after refused key update");

    err = pWexNetJoinWifi(NULL, "HomeWifi", "correctpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "WexNetJoinWifi updates saved profile with right key");

    /* W1: 802.1X profile must refuse a new plain key with ERROR_NOT_SUPPORTED */
    msg[0] = 0;
    err = pWexNetJoinWifi(NULL, "CorpEAP", "wrongpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_NOT_SUPPORTED && strstr(msg, "key management") != NULL,
          "W1: CorpEAP 802.1X profile refuses a new plain key");

    /* W1: mode=ap profile with same SSID must not be reused or updated */
    err = pWexNetJoinWifi(NULL, "APSameName", "correctpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_SUCCESS, "W1: APSameName creates a client profile instead of modifying mode=ap");

    /* W1 + W5: KeyringWifi (psk-flags=1) sets psk-flags=0 on update, restores old key and psk-flags=1 on failure */
    err = pWexNetJoinWifi(NULL, "KeyringWifi", "wrongpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_CONNECTION_ABORTED && reason == WEX_NET_FAIL_KEY,
          "W1/W5: KeyringWifi reports refused key");
    err = pWexNetJoinWifi(NULL, "KeyringWifi", "", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_SUCCESS,
          "W5: KeyringWifi old key works again after refused key");

    /* W5: profile with no key and psk-flags missing/0 clears psk on WEX_NET_FAIL_KEY */
    err = pWexNetJoinWifi(NULL, "NoKeyWifi", "wrongpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_CONNECTION_ABORTED && reason == (WEX_NET_FAIL_KEY | WEX_NET_FAIL_RESTORE_FAILED),
          "W5: NoKeyWifi reports refused key, and that no saved one is left");

    /* W5: profile with psk-flags=1 and unreadable secret clears psk and restores psk-flags=1 */
    err = pWexNetJoinWifi(NULL, "KeyringNoSecWifi", "wrongpass", FALSE, &reason, msg, sizeof(msg));
    check(err == ERROR_CONNECTION_ABORTED && reason == WEX_NET_FAIL_KEY,
          "W5: KeyringNoSecWifi reports refused key");

    err = pWexDnsFlush();
    check(err == ERROR_SUCCESS, "WexDnsFlush succeeds when systemd-resolved is present");

    err = pWexNetGetIp("missing-uuid", &ip);
    check(err == ERROR_NOT_FOUND, "missing connection returns ERROR_NOT_FOUND");
}

/* the texts of a dialog of another process: is there room for each label, and for the columns of the list? */
static BOOL CALLBACK label_fits(HWND hwnd, LPARAM lparam)
{
    WCHAR text[512], class[16];
    HDC dc = (HDC)lparam;
    RECT rect, need;

    GetClassNameW(hwnd, class, ARRAYSIZE(class));
    if (wcsicmp(class, L"Static") || !IsWindowVisible(hwnd) || (GetWindowLongW(hwnd, GWL_STYLE) & SS_TYPEMASK) != SS_LEFT) return TRUE;
    if (!SendMessageW(hwnd, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text)) return TRUE;
    GetClientRect(hwnd, &rect);
    need = rect;
    DrawTextW(dc, text, -1, &need, DT_CALCRECT | DT_WORDBREAK);
    if (need.bottom > rect.bottom || need.right > rect.right)
    {
        printf("FAIL cut off: \"%ls\" needs %ldx%ld and has %ldx%ld\n", text, need.right, need.bottom, rect.right, rect.bottom);
        failures++;
    }
    return TRUE;
}

static int check_fits(const char *title)
{
    static const WCHAR *const widest[] = { L"Wireless Network", L"Signal", L"WPA2/WPA3-PSK" };
    HWND dialog = FindWindowA("#32770", title), list;
    HDC dc = GetDC(NULL);
    LOGFONTW lf = {0};
    unsigned int i;
    int sum = 0;
    RECT client;

    if (!dialog) { printf("FAIL no window \"%s\"\n", title); return 1; }
    lf.lfHeight = -MulDiv(8, GetDeviceCaps(dc, LOGPIXELSY), 72);
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy(lf.lfFaceName, L"MS Shell Dlg");
    SelectObject(dc, CreateFontIndirectW(&lf));
    EnumChildWindows(dialog, label_fits, (LPARAM)dc);
    if ((list = FindWindowExW(dialog, NULL, L"SysListView32", NULL)))
    {
        for (i = 0; i < ARRAYSIZE(widest); i++)
        {
            int width = SendMessageW(list, 0x1000 + 29 /* LVM_GETCOLUMNWIDTH */, i, 0);
            SIZE size;

            GetTextExtentPoint32W(dc, widest[i], wcslen(widest[i]), &size);
            sum += width;
            if (width >= size.cx + 16) continue;
            printf("FAIL cut off: column %u needs %ld for \"%ls\" and has %d\n", i, size.cx + 16, widest[i], width);
            failures++;
        }
        GetClientRect(list, &client);
        if (sum > client.right) { printf("FAIL the columns are %d wide, the list %ld\n", sum, client.right); failures++; }
    }
    printf("COMPLETE: %d failures\n", failures);
    return failures != 0;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "online";

    if (argc > 2 && !strcmp(mode, "fits")) return check_fits(argv[2]);
    check(load_wexhost(), "wexhost exports available");
    if (!failures)
    {
        if (!strcmp(mode, "offline")) run_offline();
        else if (!strcmp(mode, "no-resolved")) run_no_resolved();
        else if (!strcmp(mode, "deny")) run_deny();
        else if (!strcmp(mode, "bad")) run_bad();
        else if (!strcmp(mode, "no-reapply")) run_no_reapply();
        else if (!strcmp(mode, "timeout-wifi")) run_timeout_wifi();
        else if (!strcmp(mode, "deny-restore")) run_deny_restore();
        else if (!strcmp(mode, "scan-only")) run_scan_only();
        else if (!strcmp(mode, "sae")) run_sae();
        else run_online();
    }
    printf("COMPLETE: %d failures\n", failures);
    return failures != 0;
}
