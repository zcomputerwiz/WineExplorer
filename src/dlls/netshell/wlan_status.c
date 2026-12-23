/*
 * WineExplorer Desktop Environment - Wireless Connection Status Dialog Implementation
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Implements the authentic Windows XP / Server 2003 "Wireless Network Connection Status"
 * dialog (IDD_STATMON_GENERAL_LAN) with General/Support tabs, duration timer,
 * 5-bar signal strength meter, and live packet/byte throughput meters.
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
#include <wctype.h>

#include <windows.h>
#include <commctrl.h>

#include "wine/debug.h"
#include "resource.h"
#include "wexnet.h"
#include "wexwlan.h"
#include "wlan_status.h"

#include "module.h"
#include "wexres.h"
#include "netcon.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define IDT_STATUS_TIMER   1001
#define IDT_STATUS_REFRESH 1002
#define WM_STATUS_CHANGED  (WM_APP + 1)

struct status
{
    WCHAR key[64];
    NETCON con;
    WEX_NET_DETAILS details;
    struct net_counters last;
    BOOL counted;            /* last is from this connection: the activity icon can compare with it */
    ULONGLONG start;         /* the tick count when the connection came up, 0 while there is none */
};

/* Format number with thousands separators e.g. 1,234,567 */
static void format_number_commas(ULONGLONG num, WCHAR *out, int max_len)
{
    WCHAR raw[32];
    int len, i, j = 0;

    wsprintfW(raw, L"%I64u", num);
    len = lstrlenW(raw);

    for (i = 0; i < len && j < max_len - 1; i++)
    {
        out[j++] = raw[i];
        if ((len - 1 - i) > 0 && (len - 1 - i) % 3 == 0)
        {
            out[j++] = L',';
        }
    }
    out[j] = L'\0';
}

/* Paint the authentic Windows 5-bar green signal meter */
static void paint_signal_bars(HWND hwnd, HDC hdc, int bars)
{
    RECT rc;
    int i;
    int bar_width = 8;
    int bar_gap = 4;
    int start_x = 2;

    GetClientRect(hwnd, &rc);
    FillRect(hdc, &rc, (HBRUSH)(COLOR_3DFACE + 1));

    for (i = 1; i <= 5; i++)
    {
        int h = 3 + (i * 2); /* 5, 7, 9, 11, 13 */
        int x = start_x + (i - 1) * (bar_width + bar_gap);
        int y = rc.bottom - 2 - h;
        RECT bar_rc = {x, y, x + bar_width, rc.bottom - 2};

        if (i <= bars)
        {
            /* Filled active signal bar */
            HBRUSH hGreen = CreateSolidBrush(RGB(0, 180, 0));
            HBRUSH hDarkGreen = CreateSolidBrush(RGB(0, 100, 0));
            FrameRect(hdc, &bar_rc, hDarkGreen);
            InflateRect(&bar_rc, -1, -1);
            FillRect(hdc, &bar_rc, hGreen);
            DeleteObject(hGreen);
            DeleteObject(hDarkGreen);
        }
        else
        {
            /* Inactive hollow/gray bar */
            HBRUSH hGray = CreateSolidBrush(RGB(180, 180, 180));
            FrameRect(hdc, &bar_rc, hGray);
            DeleteObject(hGray);
        }
    }
}

static void show_tab(HWND hwnd, int tab)
{
    static const int general_ids[] =
    {
        IDC_GRP_SM_CONN, IDC_LBL_SM_STATUS, IDC_TXT_SM_STATUS,
        IDC_LBL_SM_SSID, IDC_TXT_SM_SSID,
        IDC_LBL_SM_DUR, IDC_TXT_SM_DURATION,
        IDC_LBL_SM_SPEED, IDC_TXT_SM_SPEED,
        IDC_LBL_SM_SIGNAL, IDC_CTL_SM_SIGNAL,
        IDC_GRP_SM_ACT, IDC_LBL_SM_SENT, IDC_LBL_SM_DASH1, IDC_ICO_SM_ACTIVITY, IDC_LBL_SM_DASH2, IDC_LBL_SM_RCVD,
        IDC_LBL_SM_BYTES, IDC_TXT_SM_BYTES_TRANS, IDC_TXT_SM_BYTES_RCVD,
        IDC_LBL_SM_PKTS, IDC_TXT_SM_PKTS_TRANS, IDC_LBL_SM_DIVIDER, IDC_TXT_SM_PKTS_RCVD,
        IDC_BTN_SM_PROPERTIES, IDC_BTN_SM_DISABLE, IDC_BTN_SM_WIRELESS
    };
    static const int support_ids[] =
    {
        IDC_GRP_SM_SUPPORT, IDC_ICO_SM_SUPPORT,
        IDC_LBL_SM_TYPE, IDC_TXT_SM_DHCP,
        IDC_LBL_SM_IP, IDC_TXT_SM_IP,
        IDC_LBL_SM_SUBNET, IDC_TXT_SM_SUBNET,
        IDC_LBL_SM_GW, IDC_TXT_SM_GATEWAY,
        IDC_BTN_SM_DETAILS, IDC_TXT_SM_SUPPORT_NOTE, IDC_BTN_SM_REPAIR
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(general_ids); i++)
        ShowWindow(GetDlgItem(hwnd, general_ids[i]), tab ? SW_HIDE : SW_SHOW);
    for (i = 0; i < ARRAY_SIZE(support_ids); i++)
        ShowWindow(GetDlgItem(hwnd, support_ids[i]), tab ? SW_SHOW : SW_HIDE);
    InvalidateRect(hwnd, NULL, TRUE);
}

/* what changes every second */
static void update_activity(HWND hwnd, struct status *s)
{
    struct net_counters now;
    WCHAR text[64], number[32];
    int icon = IDI_NET_BLANK;
    ULONGLONG seconds;

    text[0] = 0;
    if (s->con.state == WEX_NET_STATE_CONNECTED && s->start)
    {
        seconds = (GetTickCount64() - s->start) / 1000;
        if (seconds >= 86400) swprintf(text, ARRAY_SIZE(text), L"%u day%ls ", (unsigned int)(seconds / 86400), seconds >= 172800 ? L"s" : L"");
        swprintf(number, ARRAY_SIZE(number), L"%02u:%02u:%02u", (unsigned int)(seconds / 3600 % 24),
                 (unsigned int)(seconds / 60 % 60), (unsigned int)(seconds % 60));
        lstrcatW(text, number);
    }
    SetDlgItemTextW(hwnd, IDC_TXT_SM_DURATION, text);

    if (netcon_counters(&s->con, &now))
    {
        BOOL sent = s->counted && now.packets_sent > s->last.packets_sent;
        BOOL received = s->counted && now.packets_received > s->last.packets_received;

        icon = sent && received ? IDI_NET_XMITRECV : sent ? IDI_NET_XMIT : received ? IDI_NET_RECV : IDI_NET_BLANK;
        s->last = now;
        s->counted = TRUE;
        format_number_commas(now.bytes_sent, number, ARRAY_SIZE(number));
        SetDlgItemTextW(hwnd, IDC_TXT_SM_BYTES_TRANS, number);
        format_number_commas(now.bytes_received, number, ARRAY_SIZE(number));
        SetDlgItemTextW(hwnd, IDC_TXT_SM_BYTES_RCVD, number);
        format_number_commas(now.packets_sent, number, ARRAY_SIZE(number));
        SetDlgItemTextW(hwnd, IDC_TXT_SM_PKTS_TRANS, number);
        format_number_commas(now.packets_received, number, ARRAY_SIZE(number));
        SetDlgItemTextW(hwnd, IDC_TXT_SM_PKTS_RCVD, number);
    }
    else
    {
        /* a VPN whose adapter is not known */
        static const int ids[] = { IDC_TXT_SM_BYTES_TRANS, IDC_TXT_SM_BYTES_RCVD, IDC_TXT_SM_PKTS_TRANS, IDC_TXT_SM_PKTS_RCVD };
        unsigned int i;

        for (i = 0; i < ARRAY_SIZE(ids); i++) SetDlgItemTextW(hwnd, ids[i], L"");
    }
    SendDlgItemMessageW(hwnd, IDC_ICO_SM_ACTIVITY, STM_SETICON, (WPARAM)LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(icon)), 0);
}

/* The connection's state and addresses, read again; FALSE when it is gone or was disabled: the dialog closes, as on Windows. */
static BOOL read_connection(HWND hwnd, struct status *s)
{
    WCHAR text[200], address[64] = L"", mask[16] = L"", gateway[32] = L"";
    unsigned int prefix;

    if (!netcon_find(s->key, &s->con) || s->con.state == WEX_NET_STATE_DISABLED) return FALSE;
    lstrcpyW(s->key, s->con.key);
    netcon_details(&s->con, &s->details);
    if (s->con.state != WEX_NET_STATE_CONNECTED)
    {
        s->start = 0;
        s->counted = FALSE;
    }
    else if (s->details.duration) s->start = GetTickCount64() - (ULONGLONG)s->details.duration * 1000;
    else if (!s->start) s->start = GetTickCount64();

    swprintf(text, ARRAY_SIZE(text), L"%ls Status", s->con.name);
    SetWindowTextW(hwnd, text);
    SetDlgItemTextW(hwnd, IDC_TXT_SM_STATUS, netcon_status_text(&s->con));
    SetDlgItemTextW(hwnd, IDC_TXT_SM_SSID, s->con.ssid);
    netcon_speed_text(s->con.speed_mbps, text);
    SetDlgItemTextW(hwnd, IDC_TXT_SM_SPEED, text);
    InvalidateRect(GetDlgItem(hwnd, IDC_CTL_SM_SIGNAL), NULL, TRUE);

    if (list_word(s->details.addresses, 0, address, ARRAY_SIZE(address), &prefix)) prefix_to_mask(prefix, mask);
    list_word(s->details.gateway, 0, gateway, ARRAY_SIZE(gateway), NULL);
    SetDlgItemTextW(hwnd, IDC_TXT_SM_DHCP, !address[0] ? L"" : !wcsncmp(address, L"169.254.", 8) ? L"Automatic Private Address" :
                    s->details.dhcp ? L"Assigned by DHCP" : s->con.managed ? L"Manually Configured" : L"");
    SetDlgItemTextW(hwnd, IDC_TXT_SM_IP, address);
    SetDlgItemTextW(hwnd, IDC_TXT_SM_SUBNET, mask);
    SetDlgItemTextW(hwnd, IDC_TXT_SM_GATEWAY, gateway);
    SetDlgItemTextW(hwnd, IDC_TXT_SM_SUPPORT_NOTE, s->con.limited ?
                    L"This connection has limited or no connectivity. You might not be able to reach the Internet or some network resources. Click Repair to try to solve the problem." :
                    L"Windows did not detect problems with this connection. If you cannot connect, click Repair.");

    EnableWindow(GetDlgItem(hwnd, IDC_BTN_SM_DISABLE), netcon_can_switch(&s->con) && netcon_is_on(&s->con));
    EnableWindow(GetDlgItem(hwnd, IDC_BTN_SM_REPAIR), s->con.managed && s->con.has_profile);
    EnableWindow(GetDlgItem(hwnd, IDC_BTN_SM_DETAILS), s->con.state == WEX_NET_STATE_CONNECTED);
    update_activity(hwnd, s);
    return TRUE;
}

static void add_detail(HWND list, const WCHAR *name, const WCHAR *value)
{
    LVITEMW item = { LVIF_TEXT };

    item.iItem = SendMessageW(list, LVM_GETITEMCOUNT, 0, 0);
    item.pszText = (WCHAR *)name;
    item.iItem = SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
    item.iSubItem = 1;
    item.pszText = (WCHAR *)value;
    SendMessageW(list, LVM_SETITEMTEXTW, item.iItem, (LPARAM)&item);
}

/* each address of a list in a line of its own, the name before the first */
static void add_details(HWND list, const WCHAR *name, const char *values)
{
    WCHAR value[80];
    int i;

    for (i = 0; list_word(values, i, value, ARRAY_SIZE(value), NULL); i++) add_detail(list, i ? L"" : name, value);
    if (!i) add_detail(list, name, L"");
}

static void add_time(HWND list, const WCHAR *name, DWORD unix_time)
{
    ULONGLONG ticks = ((ULONGLONG)unix_time + 11644473600ULL) * 10000000;
    FILETIME utc = { (DWORD)ticks, ticks >> 32 }, local;
    WCHAR text[160] = L"", time[64];
    SYSTEMTIME st;

    if (unix_time && FileTimeToLocalFileTime(&utc, &local) && FileTimeToSystemTime(&local, &st))
    {
        GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &st, NULL, text, 80);
        GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &st, NULL, time, ARRAY_SIZE(time));
        lstrcatW(text, L" ");
        lstrcatW(text, time);
    }
    add_detail(list, name, text);
}

static INT_PTR CALLBACK details_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        const struct status *s = (const struct status *)lparam;
        const WEX_NET_DETAILS *d = &s->details;
        HWND list = GetDlgItem(hwnd, IDC_DETAILS_LIST);
        LVCOLUMNW column = { LVCF_TEXT | LVCF_WIDTH };
        WCHAR value[80], mask[16];
        unsigned int prefix;
        RECT rect;
        int i;

        GetClientRect(list, &rect);
        rect.right -= GetSystemMetrics(SM_CXVSCROLL);
        column.pszText = (WCHAR *)L"Property";
        column.cx = rect.right * 2 / 5;
        SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM)&column);
        column.pszText = (WCHAR *)L"Value";
        column.cx = rect.right - column.cx;
        SendMessageW(list, LVM_INSERTCOLUMNW, 1, (LPARAM)&column);
        SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);

        lstrcpynW(value, s->con.hwaddr, ARRAY_SIZE(value));
        for (i = 0; value[i]; i++) value[i] = value[i] == ':' ? '-' : towupper(value[i]);
        add_detail(list, L"Physical Address", value);
        for (i = 0; list_word(d->addresses, i, value, ARRAY_SIZE(value), &prefix); i++)
        {
            prefix_to_mask(prefix, mask);
            add_detail(list, L"IP Address", value);
            add_detail(list, L"Subnet Mask", mask);
        }
        add_details(list, L"Default Gateway", d->gateway);
        if (d->dhcp)
        {
            add_details(list, L"DHCP Server", d->dhcp_server);
            add_time(list, L"Lease Obtained", d->lease_obtained);
            add_time(list, L"Lease Expires", d->lease_expires);
        }
        add_details(list, L"DNS Servers", d->dns);
        add_details(list, L"WINS Server", d->wins);
        if (d->addresses6[0]) add_details(list, L"IPv6 Address", d->addresses6);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wparam) == IDCANCEL || LOWORD(wparam) == IDOK) EndDialog(hwnd, 0);
        return TRUE;
    }
    return FALSE;
}

static INT_PTR CALLBACK status_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct status *s = (struct status *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND tab = GetDlgItem(hwnd, IDC_STATMON_TAB);
        TCITEMW item = { TCIF_TEXT };
        HICON icon;

        s = (struct status *)lparam;
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        icon = LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(s->con.type == WEX_NET_WIFI ? IDI_NET_WIRELESS : IDI_NET_LAN));
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
        SendDlgItemMessageW(hwnd, IDC_ICO_SM_SUPPORT, STM_SETICON, (WPARAM)icon, 0);
        item.pszText = (WCHAR *)L"General";
        SendMessageW(tab, TCM_INSERTITEMW, 0, (LPARAM)&item);
        item.pszText = (WCHAR *)L"Support";
        SendMessageW(tab, TCM_INSERTITEMW, 1, (LPARAM)&item);
        if (s->con.type == WEX_NET_VPN) SetDlgItemTextW(hwnd, IDC_BTN_SM_DISABLE, L"&Disconnect");
        show_tab(hwnd, 0);
        read_connection(hwnd, s);
        SetTimer(hwnd, IDT_STATUS_TIMER, 1000, NULL);
        /* without this the dialog still counts; it only learns of changes when it is opened again */
        WexHostSubscribe(hwnd, WM_STATUS_CHANGED, WEX_HOST_CHANGE_NETWORK);
        return TRUE;
    }

    case WM_STATUS_CHANGED:
        /* NetworkManager sends many of them for one change */
        SetTimer(hwnd, IDT_STATUS_REFRESH, 300, NULL);
        return TRUE;

    case WM_TIMER:
        if (wparam == IDT_STATUS_TIMER) update_activity(hwnd, s);
        else if (wparam == IDT_STATUS_REFRESH)
        {
            KillTimer(hwnd, IDT_STATUS_REFRESH);
            /* not under a dialog of its own (Properties, Repair), which would lose its owner */
            if (!read_connection(hwnd, s) && IsWindowEnabled(hwnd)) EndDialog(hwnd, IDCANCEL);
        }
        return TRUE;

    case WM_NOTIFY:
        if (((NMHDR *)lparam)->idFrom == IDC_STATMON_TAB && ((NMHDR *)lparam)->code == TCN_SELCHANGE)
            show_tab(hwnd, (int)SendDlgItemMessageW(hwnd, IDC_STATMON_TAB, TCM_GETCURSEL, 0, 0));
        break;

    case WM_DRAWITEM:
    {
        const DRAWITEMSTRUCT *dis = (const DRAWITEMSTRUCT *)lparam;

        if (dis->CtlID != IDC_CTL_SM_SIGNAL) break;
        paint_signal_bars(dis->hwndItem, dis->hDC, signal_to_bars(s->con.signal));
        return TRUE;
    }

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_BTN_SM_DISABLE:
            if (netcon_enable(hwnd, &s->con, FALSE)) EndDialog(hwnd, IDOK);
            break;
        case IDC_BTN_SM_REPAIR:
            netcon_repair_dialog(hwnd, s->key);
            if (!read_connection(hwnd, s)) EndDialog(hwnd, IDCANCEL);
            break;
        case IDC_BTN_SM_DETAILS:
            DialogBoxParamW(netshell_module(), MAKEINTRESOURCEW(IDD_NET_DETAILS), hwnd, details_proc, (LPARAM)s);
            break;
        case IDC_BTN_SM_PROPERTIES:
            netcon_properties_dialog(hwnd, s->key);
            if (!read_connection(hwnd, s)) EndDialog(hwnd, IDCANCEL);
            break;
        case IDC_BTN_SM_WIRELESS:
            wlan_dialog_show(hwnd);
            if (!read_connection(hwnd, s)) EndDialog(hwnd, IDCANCEL);
            break;
        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            break;
        }
        return TRUE;

    case WM_DESTROY:
        WexHostUnsubscribe(hwnd);
        KillTimer(hwnd, IDT_STATUS_TIMER);
        KillTimer(hwnd, IDT_STATUS_REFRESH);
        break;
    }
    return FALSE;
}

void netcon_status_dialog(HWND parent, const WCHAR *key)
{
    INITCOMMONCONTROLSEX init = { sizeof(init), ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES };
    struct status *s = calloc(1, sizeof(*s));

    if (!s) return;
    InitCommonControlsEx(&init);
    if (netcon_find(key, &s->con) && s->con.state != WEX_NET_STATE_DISABLED)
    {
        lstrcpyW(s->key, s->con.key);
        DialogBoxParamW(netshell_module(), MAKEINTRESOURCEW(s->con.type == WEX_NET_WIFI ? IDD_STATMON_GENERAL_WLAN : IDD_STATMON_GENERAL_LAN),
                        parent, status_proc, (LPARAM)s);
    }
    free(s);
}

/* for the shell and the wireless dialog: a connection that is disabled has no status, its Properties are shown then */
void wlan_status_show(HWND parent)
{
    NETCON con;

    if (!netcon_find(NULL, &con))
        MessageBoxW(parent, L"This computer has no network adapter.", L"Network Connections", MB_OK | MB_ICONINFORMATION);
    else if (con.state == WEX_NET_STATE_DISABLED) netcon_properties_dialog(parent, con.key);
    else netcon_status_dialog(parent, con.key);
}
