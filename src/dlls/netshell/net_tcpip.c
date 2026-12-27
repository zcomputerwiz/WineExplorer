/*
 * Network Connections: Internet Protocol (TCP/IP) Properties, its Advanced settings, and the same for TCP/IPv6
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The sheets work on a WEX_NET_IP and check it as Windows XP does. The connection's Properties write it with OK.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commctrl.h>
#include <prsht.h>
#include <wexhost.h>

#include "resource.h"
#include "module.h"
#include "netcon.h"

#define SIZE_ADDRESS 32   /* WCHARs for an IPv4 address, a mask or a metric in a list */
#define SIZE_MASK    32

enum field { FIELD_BLANK, FIELD_PARTIAL, FIELD_FULL };

static BOOL say(HWND hwnd, const WCHAR *text)
{
    MessageBoxW(hwnd, text, L"TCP/IP", MB_OK | MB_ICONEXCLAMATION);
    return FALSE;
}

/* ------------------------------------------------------------------ IPv4 numbers */

static void address_text(DWORD address, WCHAR *text)
{
    swprintf(text, SIZE_ADDRESS, L"%u.%u.%u.%u", (unsigned int)(address >> 24), (unsigned int)(address >> 16) & 255,
             (unsigned int)(address >> 8) & 255, (unsigned int)address & 255);
}

static BOOL parse_address(const WCHAR *text, DWORD *address)
{
    unsigned int a, b, c, d;
    int used = 0;

    *address = 0;
    if (swscanf(text, L"%u.%u.%u.%u%n", &a, &b, &c, &d, &used) != 4 || text[used] ||
        a > 255 || b > 255 || c > 255 || d > 255) return FALSE;
    *address = a << 24 | b << 16 | c << 8 | d;
    return TRUE;
}

static unsigned int mask_prefix(DWORD mask)
{
    unsigned int prefix = 0;

    for (; mask & 0x80000000; mask <<= 1) prefix++;
    return prefix;
}

/* the mask Windows fills in: the one of the address's class */
static DWORD default_mask(DWORD address)
{
    unsigned int first = address >> 24;

    return first < 128 ? 0xff000000 : first < 192 ? 0xffff0000 : 0xffffff00;
}

static enum field get_field(HWND hwnd, int id, DWORD *address)
{
    int filled;

    *address = 0;
    if (SendDlgItemMessageW(hwnd, id, IPM_ISBLANK, 0, 0)) return FIELD_BLANK;
    filled = SendDlgItemMessageW(hwnd, id, IPM_GETADDRESS, 0, (LPARAM)address);
    return filled == 4 ? FIELD_FULL : FIELD_PARTIAL;
}

static void set_field(HWND hwnd, int id, const WCHAR *text)
{
    DWORD address;

    if (parse_address(text, &address)) SendDlgItemMessageW(hwnd, id, IPM_SETADDRESS, 0, address);
    else SendDlgItemMessageW(hwnd, id, IPM_CLEARADDRESS, 0, 0);
}

static BOOL check_host(HWND hwnd, DWORD address)
{
    WCHAR text[200], number[SIZE_ADDRESS];
    unsigned int first = address >> 24;

    if (first >= 1 && first <= 223 && first != 127) return TRUE;
    address_text(address, number);
    if (first == 127) swprintf(text, ARRAY_SIZE(text), L"%ls is not a valid address: addresses that begin with 127 belong to the computer itself. Type a first number between 1 and 223 other than 127.", number);
    else swprintf(text, ARRAY_SIZE(text), L"%ls is not a valid address. Type a first number between 1 and 223.", number);
    return say(hwnd, text);
}

/* An address with its mask, as an IP address of the computer */
static BOOL check_address(HWND hwnd, DWORD address, DWORD mask)
{
    DWORD host = ~mask;

    if (!check_host(hwnd, address)) return FALSE;
    if (!mask || (host & (host + 1)))
        return say(hwnd, L"The subnet mask is not valid. It has to be contiguous: 255.255.255.0 is a mask, 255.0.255.0 is none.");
    if (host > 1 && !(address & host))
        return say(hwnd, L"The combination of IP address and subnet mask is not valid. All of the bits in the host address portion of the IP address are set to 0.");
    if (host > 1 && (address & host) == host)
        return say(hwnd, L"The combination of IP address and subnet mask is not valid. All of the bits in the host address portion of the IP address are set to 1.");
    return TRUE;
}

/* the mask gets the one of the address's class when it is reached empty */
static void fill_mask(HWND hwnd, int address_id, int mask_id)
{
    DWORD address, mask;

    if (get_field(hwnd, address_id, &address) == FIELD_FULL && get_field(hwnd, mask_id, &mask) == FIELD_BLANK)
        SendDlgItemMessageW(hwnd, mask_id, IPM_SETADDRESS, 0, default_mask(address));
}

/* Is every gateway in one of the connection's networks? */
static BOOL gateways_reachable(const WEX_NET_IP *ip)
{
    WCHAR text[64], mask_text[16];
    DWORD gateway, address, mask;
    unsigned int prefix;
    int i, j;

    for (i = 0; list_word(ip->gateways, i, text, ARRAY_SIZE(text), NULL); i++)
    {
        BOOL found = FALSE;

        parse_address(text, &gateway);
        for (j = 0; !found && list_word(ip->addresses, j, text, ARRAY_SIZE(text), &prefix); j++)
        {
            parse_address(text, &address);
            prefix_to_mask(prefix, mask_text);
            parse_address(mask_text, &mask);
            found = (address & mask) == (gateway & mask);
        }
        if (!found) return FALSE;
    }
    return TRUE;
}

static BOOL accept_gateways(HWND hwnd, const WEX_NET_IP *ip)
{
    return gateways_reachable(ip) ||
           MessageBoxW(hwnd, L"Warning - The default gateway is not on the same network segment (subnet) that is defined by the IP address and subnet mask. Do you want to save this configuration?",
                       L"TCP/IP", MB_YESNO | MB_ICONEXCLAMATION) == IDYES;
}

/* Puts words in the place of the first ones of a list; the others stay behind them. */
static void replace_words(char *list, size_t size, int count, const WCHAR *first, const WCHAR *second)
{
    size_t old_len = strlen(list);
    char *old = malloc(old_len + 1);
    const char *rest;

    if (old) memcpy(old, list, old_len + 1);
    rest = old;

    list[0] = 0;
    if (first[0]) list_add(list, size, first);
    if (second && second[0]) list_add(list, size, second);
    while (rest && count--)
    {
        rest += strspn(rest, " ");
        rest += strcspn(rest, " ");
    }
    if (rest) rest += strspn(rest, " ");
    if (rest && rest[0] && strlen(list) + strlen(rest) + 2 <= size)
    {
        if (list[0]) strcat(list, " ");
        strcat(list, rest);
    }
    free(old);
}

/* ------------------------------------------------------------------ the small dialogs: one address, gateway, server or suffix */

struct ask
{
    int dialog;
    BOOL add;
    DWORD address, mask;
    unsigned int metric;    /* 0: automatic */
    WCHAR text[128];
};

static BOOL read_ask(HWND hwnd, struct ask *ask)
{
    const WCHAR *p;

    if (ask->dialog == IDD_ASK_SUFFIX)
    {
        GetDlgItemTextW(hwnd, IDC_ASK_TEXT, ask->text, ARRAY_SIZE(ask->text));
        for (p = ask->text; *p; p++)
            if (!iswalnum(*p) && *p != '-' && *p != '.' && *p != '_') break;
        if (*p || !ask->text[0] || ask->text[0] == '.' || wcsstr(ask->text, L".."))
            return say(hwnd, L"This is not a valid domain suffix. It consists of letters, numbers, hyphens and periods, as in example.com.");
        return TRUE;
    }
    if (get_field(hwnd, IDC_ASK_ADDRESS, &ask->address) != FIELD_FULL)
        return say(hwnd, L"Type an address of four numbers, as in 192.168.1.1.");
    if (ask->dialog != IDD_ASK_ADDRESS)
    {
        /* 127.x is a resolver on this computer, which Linux often has */
        if ((ask->dialog != IDD_ASK_SERVER || ask->address >> 24 != 127) && !check_host(hwnd, ask->address)) return FALSE;
        if (ask->dialog != IDD_ASK_GATEWAY) return TRUE;
        ask->metric = 0;
        if (IsDlgButtonChecked(hwnd, IDC_ASK_AUTOMETRIC)) return TRUE;
        ask->metric = GetDlgItemInt(hwnd, IDC_ASK_METRIC, NULL, FALSE);
        return ask->metric >= 1 && ask->metric <= 9999 ? TRUE : say(hwnd, L"Type a metric between 1 and 9999.");
    }
    fill_mask(hwnd, IDC_ASK_ADDRESS, IDC_ASK_MASK);
    if (get_field(hwnd, IDC_ASK_MASK, &ask->mask) != FIELD_FULL)
        return say(hwnd, L"Type a subnet mask of four numbers, as in 255.255.255.0.");
    return check_address(hwnd, ask->address, ask->mask);
}

static INT_PTR CALLBACK ask_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct ask *ask = (struct ask *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
        ask = (struct ask *)lparam;
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        if (ask->add) SetDlgItemTextW(hwnd, IDOK, L"&Add");
        if (ask->address) SendDlgItemMessageW(hwnd, IDC_ASK_ADDRESS, IPM_SETADDRESS, 0, ask->address);
        if (ask->mask) SendDlgItemMessageW(hwnd, IDC_ASK_MASK, IPM_SETADDRESS, 0, ask->mask);
        CheckDlgButton(hwnd, IDC_ASK_AUTOMETRIC, ask->metric ? BST_UNCHECKED : BST_CHECKED);
        if (ask->metric) SetDlgItemInt(hwnd, IDC_ASK_METRIC, ask->metric, FALSE);
        EnableWindow(GetDlgItem(hwnd, IDC_ASK_METRIC), ask->metric != 0);
        EnableWindow(GetDlgItem(hwnd, IDC_ASK_LBL_METRIC), ask->metric != 0);
        SetDlgItemTextW(hwnd, IDC_ASK_TEXT, ask->text);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_ASK_MASK:
            if (HIWORD(wparam) == EN_SETFOCUS) fill_mask(hwnd, IDC_ASK_ADDRESS, IDC_ASK_MASK);
            break;
        case IDC_ASK_AUTOMETRIC:
        {
            BOOL manual = !IsDlgButtonChecked(hwnd, IDC_ASK_AUTOMETRIC);

            EnableWindow(GetDlgItem(hwnd, IDC_ASK_METRIC), manual);
            EnableWindow(GetDlgItem(hwnd, IDC_ASK_LBL_METRIC), manual);
            break;
        }
        case IDOK:
            if (read_ask(hwnd, ask)) EndDialog(hwnd, IDOK);
            break;
        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            break;
        }
        return TRUE;
    }
    return FALSE;
}

static BOOL ask_user(HWND parent, struct ask *ask)
{
    return DialogBoxParamW(netshell_module(), MAKEINTRESOURCEW(ask->dialog), parent, ask_proc, (LPARAM)ask) == IDOK;
}

/* ------------------------------------------------------------------ Advanced TCP/IP Settings: IP Settings */

static void add_columns(HWND list, const WCHAR *first, const WCHAR *second)
{
    LVCOLUMNW column = { LVCF_TEXT | LVCF_WIDTH };
    RECT rect;

    GetClientRect(list, &rect);
    column.cx = (rect.right - GetSystemMetrics(SM_CXVSCROLL)) / 2;
    column.pszText = (WCHAR *)first;
    SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM)&column);
    column.pszText = (WCHAR *)second;
    SendMessageW(list, LVM_INSERTCOLUMNW, 1, (LPARAM)&column);
    SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
}

static void set_row(HWND list, int row, const WCHAR *first, const WCHAR *second)
{
    LVITEMW item = { LVIF_TEXT };

    item.iItem = row;
    item.pszText = (WCHAR *)first;
    if (row >= (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0)) SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
    else SendMessageW(list, LVM_SETITEMTEXTW, row, (LPARAM)&item);
    item.iSubItem = 1;
    item.pszText = (WCHAR *)second;
    SendMessageW(list, LVM_SETITEMTEXTW, row, (LPARAM)&item);
}

static void get_cell(HWND list, int row, int column, WCHAR *text, int count)
{
    LVITEMW item = { .iSubItem = column, .pszText = text, .cchTextMax = count };

    text[0] = 0;
    SendMessageW(list, LVM_GETITEMTEXTW, row, (LPARAM)&item);
}

static int selected_row(HWND list)
{
    return SendMessageW(list, LVM_GETNEXTITEM, -1, LVNI_SELECTED);
}

static BOOL has_row(HWND list, const WCHAR *first, int except)
{
    int i, count = SendMessageW(list, LVM_GETITEMCOUNT, 0, 0);
    WCHAR text[SIZE_ADDRESS];

    for (i = 0; i < count; i++)
    {
        get_cell(list, i, 0, text, ARRAY_SIZE(text));
        if (i != except && !wcscmp(text, first)) return TRUE;
    }
    return FALSE;
}

static void metric_text(unsigned int metric, WCHAR *text)
{
    if (metric) swprintf(text, SIZE_MASK, L"%u", metric);
    else lstrcpyW(text, L"Automatic");
}

static void update_ip_buttons(HWND hwnd, const WEX_NET_IP *ip)
{
    /* with DHCP the addresses are the server's */
    BOOL manual = ip->method == WEX_NET_IP_MANUAL;
    int address = selected_row(GetDlgItem(hwnd, IDC_ADV_ADDRESSES)), gateway = selected_row(GetDlgItem(hwnd, IDC_ADV_GATEWAYS));

    EnableWindow(GetDlgItem(hwnd, IDC_ADV_ADDRESS_ADD), manual);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_ADDRESS_EDIT), manual && address >= 0);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_ADDRESS_REMOVE), manual && address >= 0);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_GATEWAY_ADD), manual);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_GATEWAY_EDIT), manual && gateway >= 0);
    EnableWindow(GetDlgItem(hwnd, IDC_ADV_GATEWAY_REMOVE), manual && gateway >= 0);
}

static void change_address(HWND hwnd, BOOL add)
{
    HWND list = GetDlgItem(hwnd, IDC_ADV_ADDRESSES);
    int row = add ? -1 : selected_row(list);
    struct ask ask = { IDD_ASK_ADDRESS, add };
    WCHAR address[SIZE_ADDRESS], mask[SIZE_MASK];

    if (!add)
    {
        if (row < 0) return;
        get_cell(list, row, 0, address, ARRAY_SIZE(address));
        get_cell(list, row, 1, mask, ARRAY_SIZE(mask));
        parse_address(address, &ask.address);
        parse_address(mask, &ask.mask);
    }
    if (!ask_user(hwnd, &ask)) return;
    address_text(ask.address, address);
    address_text(ask.mask, mask);
    if (has_row(list, address, row)) say(hwnd, L"This IP address is already in the list.");
    else set_row(list, add ? (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) : row, address, mask);
}

static void change_gateway(HWND hwnd, BOOL add)
{
    HWND list = GetDlgItem(hwnd, IDC_ADV_GATEWAYS);
    int row = add ? -1 : selected_row(list);
    struct ask ask = { IDD_ASK_GATEWAY, add };
    WCHAR address[SIZE_ADDRESS], metric[SIZE_MASK];

    if (!add)
    {
        if (row < 0) return;
        get_cell(list, row, 0, address, ARRAY_SIZE(address));
        get_cell(list, row, 1, metric, ARRAY_SIZE(metric));
        parse_address(address, &ask.address);
        ask.metric = wcstoul(metric, NULL, 10);
    }
    if (!ask_user(hwnd, &ask)) return;
    address_text(ask.address, address);
    metric_text(ask.metric, metric);
    if (has_row(list, address, row)) say(hwnd, L"This gateway is already in the list.");
    else set_row(list, add ? (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) : row, address, metric);
}

/* the lists as text again; an address with its prefix length, a gateway with its metric */
static void read_ip_page(HWND hwnd, WEX_NET_IP *ip)
{
    HWND list = GetDlgItem(hwnd, IDC_ADV_ADDRESSES);
    int i, count = SendMessageW(list, LVM_GETITEMCOUNT, 0, 0);
    WCHAR first[SIZE_ADDRESS], second[SIZE_MASK], word[80];
    DWORD mask;

    ip->addresses[0] = ip->gateways[0] = 0;
    for (i = 0; i < count; i++)
    {
        get_cell(list, i, 0, first, ARRAY_SIZE(first));
        get_cell(list, i, 1, second, ARRAY_SIZE(second));
        parse_address(second, &mask);
        swprintf(word, ARRAY_SIZE(word), L"%ls/%u", first, mask_prefix(mask));
        list_add(ip->addresses, sizeof(ip->addresses), word);
    }
    list = GetDlgItem(hwnd, IDC_ADV_GATEWAYS);
    count = SendMessageW(list, LVM_GETITEMCOUNT, 0, 0);
    for (i = 0; i < count; i++)
    {
        get_cell(list, i, 0, first, ARRAY_SIZE(first));
        get_cell(list, i, 1, second, ARRAY_SIZE(second));
        swprintf(word, ARRAY_SIZE(word), L"%ls/%u", first, (unsigned int)wcstoul(second, NULL, 10));
        list_add(ip->gateways, sizeof(ip->gateways), word);
    }
}

static INT_PTR CALLBACK advanced_ip_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    WEX_NET_IP *ip = (WEX_NET_IP *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND addresses = GetDlgItem(hwnd, IDC_ADV_ADDRESSES), gateways = GetDlgItem(hwnd, IDC_ADV_GATEWAYS);
        WCHAR text[64], second[SIZE_MASK];
        unsigned int number;
        int i;

        ip = (WEX_NET_IP *)((const PROPSHEETPAGEW *)lparam)->lParam;
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)ip);
        add_columns(addresses, L"IP address", L"Subnet mask");
        add_columns(gateways, L"Gateway", L"Metric");
        if (ip->method != WEX_NET_IP_MANUAL) set_row(addresses, 0, L"DHCP Enabled", L"");
        else
        {
            for (i = 0; list_word(ip->addresses, i, text, ARRAY_SIZE(text), &number); i++)
            {
                prefix_to_mask(number, second);
                set_row(addresses, i, text, second);
            }
            for (i = 0; list_word(ip->gateways, i, text, ARRAY_SIZE(text), &number); i++)
            {
                metric_text(number, second);
                set_row(gateways, i, text, second);
            }
        }
        CheckDlgButton(hwnd, IDC_ADV_AUTOMETRIC, BST_CHECKED);
        update_ip_buttons(hwnd, ip);
        return TRUE;
    }
    case WM_NOTIFY:
    {
        const NMHDR *hdr = (const NMHDR *)lparam;

        if (hdr->code == LVN_ITEMCHANGED || hdr->code == LVN_DELETEITEM) update_ip_buttons(hwnd, ip);
        else if (hdr->code == PSN_APPLY)
        {
            if (ip->method == WEX_NET_IP_MANUAL)
            {
                if (!SendDlgItemMessageW(hwnd, IDC_ADV_ADDRESSES, LVM_GETITEMCOUNT, 0, 0))
                {
                    say(hwnd, L"The connection needs at least one IP address. Add one, or have an address assigned automatically.");
                    SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_INVALID);
                    return TRUE;
                }
                read_ip_page(hwnd, ip);
            }
            SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_NOERROR);
            return TRUE;
        }
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_ADV_ADDRESS_ADD:  change_address(hwnd, TRUE); break;
        case IDC_ADV_ADDRESS_EDIT: change_address(hwnd, FALSE); break;
        case IDC_ADV_GATEWAY_ADD:  change_gateway(hwnd, TRUE); break;
        case IDC_ADV_GATEWAY_EDIT: change_gateway(hwnd, FALSE); break;
        case IDC_ADV_ADDRESS_REMOVE:
        {
            int row = selected_row(GetDlgItem(hwnd, IDC_ADV_ADDRESSES));
            if (row >= 0) SendDlgItemMessageW(hwnd, IDC_ADV_ADDRESSES, LVM_DELETEITEM, row, 0);
            break;
        }
        case IDC_ADV_GATEWAY_REMOVE:
        {
            int row = selected_row(GetDlgItem(hwnd, IDC_ADV_GATEWAYS));
            if (row >= 0) SendDlgItemMessageW(hwnd, IDC_ADV_GATEWAYS, LVM_DELETEITEM, row, 0);
            break;
        }
        default: return FALSE;
        }
        update_ip_buttons(hwnd, ip);
        return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------ Advanced TCP/IP Settings: DNS */

/* the two lists of the page, with their buttons in the order Add, Edit, Remove, Up, Down */
struct words { int list, buttons[5], dialog; };
static const struct words servers =
    { IDC_ADV_DNS, { IDC_ADV_DNS_ADD, IDC_ADV_DNS_EDIT, IDC_ADV_DNS_REMOVE, IDC_ADV_DNS_UP, IDC_ADV_DNS_DOWN }, IDD_ASK_SERVER };
static const struct words suffixes =
    { IDC_ADV_SUFFIXES, { IDC_ADV_SUFFIX_ADD, IDC_ADV_SUFFIX_EDIT, IDC_ADV_SUFFIX_REMOVE, IDC_ADV_SUFFIX_UP, IDC_ADV_SUFFIX_DOWN }, IDD_ASK_SUFFIX };

static void update_words(HWND hwnd, const struct words *words, BOOL on)
{
    int selected = SendDlgItemMessageW(hwnd, words->list, LB_GETCURSEL, 0, 0);
    int count = SendDlgItemMessageW(hwnd, words->list, LB_GETCOUNT, 0, 0);

    EnableWindow(GetDlgItem(hwnd, words->list), on);
    EnableWindow(GetDlgItem(hwnd, words->buttons[0]), on);
    EnableWindow(GetDlgItem(hwnd, words->buttons[1]), on && selected >= 0);
    EnableWindow(GetDlgItem(hwnd, words->buttons[2]), on && selected >= 0);
    EnableWindow(GetDlgItem(hwnd, words->buttons[3]), on && selected > 0);
    EnableWindow(GetDlgItem(hwnd, words->buttons[4]), on && selected >= 0 && selected < count - 1);
}

static void update_dns_page(HWND hwnd)
{
    update_words(hwnd, &servers, TRUE);
    update_words(hwnd, &suffixes, IsDlgButtonChecked(hwnd, IDC_ADV_SUFFIX_THESE));
}

static void put_word(HWND list, int at, const WCHAR *text)
{
    at = SendMessageW(list, LB_INSERTSTRING, at, (LPARAM)text);
    SendMessageW(list, LB_SETCURSEL, at, 0);
}

static BOOL words_command(HWND hwnd, const struct words *words, int id)
{
    HWND list = GetDlgItem(hwnd, words->list);
    int selected = SendMessageW(list, LB_GETCURSEL, 0, 0), found;
    struct ask ask = { words->dialog, id == words->buttons[0] };
    WCHAR text[128] = L"";

    if (selected >= 0 && !ask.add && SendMessageW(list, LB_GETTEXTLEN, selected, 0) < ARRAY_SIZE(text))
        SendMessageW(list, LB_GETTEXT, selected, (LPARAM)text);
    if (id == words->buttons[0] || id == words->buttons[1])
    {
        parse_address(text, &ask.address);
        lstrcpyW(ask.text, text);
        if (!ask_user(hwnd, &ask)) return TRUE;
        if (words->dialog == IDD_ASK_SERVER) address_text(ask.address, ask.text);
        found = SendMessageW(list, LB_FINDSTRINGEXACT, -1, (LPARAM)ask.text);
        if (found >= 0 && (ask.add || found != selected)) return say(hwnd, L"This entry is already in the list.") || TRUE;
        if (!ask.add) SendMessageW(list, LB_DELETESTRING, selected, 0);
        put_word(list, ask.add ? -1 : selected, ask.text);
    }
    else if (id == words->buttons[2])
    {
        if (selected < 0) return TRUE;
        SendMessageW(list, LB_DELETESTRING, selected, 0);
        SendMessageW(list, LB_SETCURSEL, min(selected, (int)SendMessageW(list, LB_GETCOUNT, 0, 0) - 1), 0);
    }
    else if (id == words->buttons[3] || id == words->buttons[4])
    {
        int count = SendMessageW(list, LB_GETCOUNT, 0, 0);
        if (selected < 0 || !text[0]) return TRUE;
        if (id == words->buttons[3] && selected == 0) return TRUE;
        if (id == words->buttons[4] && selected >= count - 1) return TRUE;
        SendMessageW(list, LB_DELETESTRING, selected, 0);
        put_word(list, id == words->buttons[3] ? selected - 1 : selected + 1, text);
    }
    else return FALSE;
    return TRUE;
}

static void fill_words(HWND hwnd, const struct words *words, const char *text)
{
    WCHAR word[128];
    int i;

    for (i = 0; list_word(text, i, word, ARRAY_SIZE(word), NULL); i++)
        SendDlgItemMessageW(hwnd, words->list, LB_ADDSTRING, 0, (LPARAM)word);
}

static void read_words(HWND hwnd, const struct words *words, char *text, size_t size)
{
    int i, count = SendDlgItemMessageW(hwnd, words->list, LB_GETCOUNT, 0, 0);
    WCHAR word[128];

    text[0] = 0;
    for (i = 0; i < count; i++)
    {
        if (SendDlgItemMessageW(hwnd, words->list, LB_GETTEXTLEN, i, 0) >= ARRAY_SIZE(word)) continue;
        SendDlgItemMessageW(hwnd, words->list, LB_GETTEXT, i, (LPARAM)word);
        list_add(text, size, word);
    }
}

static INT_PTR CALLBACK advanced_dns_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    WEX_NET_IP *ip = (WEX_NET_IP *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
        ip = (WEX_NET_IP *)((const PROPSHEETPAGEW *)lparam)->lParam;
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)ip);
        fill_words(hwnd, &servers, ip->dns);
        fill_words(hwnd, &suffixes, ip->search);
        CheckRadioButton(hwnd, IDC_ADV_SUFFIX_PRIMARY, IDC_ADV_SUFFIX_THESE, ip->search[0] ? IDC_ADV_SUFFIX_THESE : IDC_ADV_SUFFIX_PRIMARY);
        update_dns_page(hwnd);
        return TRUE;

    case WM_NOTIFY:
        if (((const NMHDR *)lparam)->code != PSN_APPLY) break;
        read_words(hwnd, &servers, ip->dns, sizeof(ip->dns));
        if (IsDlgButtonChecked(hwnd, IDC_ADV_SUFFIX_THESE)) read_words(hwnd, &suffixes, ip->search, sizeof(ip->search));
        else ip->search[0] = 0;
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_NOERROR);
        return TRUE;

    case WM_COMMAND:
        if (HIWORD(wparam) == BN_CLICKED && !words_command(hwnd, &servers, LOWORD(wparam)))
            words_command(hwnd, &suffixes, LOWORD(wparam));
        update_dns_page(hwnd);
        return TRUE;
    }
    return FALSE;
}

/* WINS and Options: gray as a whole */
static INT_PTR CALLBACK gray_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    return msg == WM_INITDIALOG;
}

static BOOL show_sheet(HWND parent, const WCHAR *caption, const int *templates, const DLGPROC *procs, int count, void *data)
{
    INITCOMMONCONTROLSEX init = { sizeof(init), ICC_INTERNET_CLASSES | ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES };
    PROPSHEETHEADERW header = { sizeof(header) };
    PROPSHEETPAGEW pages[4];
    int i;

    InitCommonControlsEx(&init);
    memset(pages, 0, sizeof(pages));
    for (i = 0; i < count; i++)
    {
        pages[i].dwSize = sizeof(pages[i]);
        pages[i].hInstance = netshell_module();
        pages[i].pszTemplate = MAKEINTRESOURCEW(templates[i]);
        pages[i].pfnDlgProc = procs[i];
        pages[i].lParam = (LPARAM)data;
    }
    header.dwFlags = PSH_PROPSHEETPAGE | PSH_NOAPPLYNOW | PSH_NOCONTEXTHELP;
    header.hwndParent = parent;
    header.hInstance = netshell_module();
    header.pszCaption = caption;
    header.nPages = count;
    header.ppsp = pages;
    return PropertySheetW(&header) > 0;   /* OK */
}

static BOOL advanced_dialog(HWND parent, WEX_NET_IP *ip)
{
    static const int templates[] = { IDD_TCP_ADV_IP, IDD_TCP_ADV_DNS, IDD_TCP_ADV_WINS, IDD_TCP_ADV_OPTIONS };
    static const DLGPROC procs[] = { advanced_ip_proc, advanced_dns_proc, gray_proc, gray_proc };

    return show_sheet(parent, L"Advanced TCP/IP Settings", templates, procs, ARRAY_SIZE(templates), ip);
}

/* ------------------------------------------------------------------ Internet Protocol (TCP/IP) Properties */

/* the fields follow the radio buttons, for both versions of the dialog */
static void update_fields(HWND hwnd)
{
    static const int address_ids[] = { IDC_TCP_ADDRESS, IDC_TCP_MASK, IDC_TCP_GATEWAY, IDC_TCP_LBL_ADDRESS, IDC_TCP_LBL_MASK, IDC_TCP_LBL_GATEWAY };
    static const int dns_ids[] = { IDC_TCP_DNS1, IDC_TCP_DNS2, IDC_TCP_LBL_DNS1, IDC_TCP_LBL_DNS2 };
    BOOL manual = IsDlgButtonChecked(hwnd, IDC_TCP_MANUAL);
    unsigned int i;

    /* DNS servers come with an address from DHCP only */
    if (manual) CheckRadioButton(hwnd, IDC_TCP_DNS_AUTO, IDC_TCP_DNS_MANUAL, IDC_TCP_DNS_MANUAL);
    EnableWindow(GetDlgItem(hwnd, IDC_TCP_DNS_AUTO), !manual);
    for (i = 0; i < ARRAY_SIZE(address_ids); i++) EnableWindow(GetDlgItem(hwnd, address_ids[i]), manual);
    for (i = 0; i < ARRAY_SIZE(dns_ids); i++)
        EnableWindow(GetDlgItem(hwnd, dns_ids[i]), IsDlgButtonChecked(hwnd, IDC_TCP_DNS_MANUAL));
}

static void fill_general(HWND hwnd, const WEX_NET_IP *ip)
{
    BOOL manual = ip->method == WEX_NET_IP_MANUAL;
    WCHAR address[64] = L"", mask[16] = L"", gateway[64] = L"", dns[2][64];
    unsigned int prefix;

    if (manual && list_word(ip->addresses, 0, address, ARRAY_SIZE(address), &prefix)) prefix_to_mask(prefix, mask);
    if (manual) list_word(ip->gateways, 0, gateway, ARRAY_SIZE(gateway), NULL);
    list_word(ip->dns, 0, dns[0], ARRAY_SIZE(dns[0]), NULL);
    list_word(ip->dns, 1, dns[1], ARRAY_SIZE(dns[1]), NULL);
    CheckRadioButton(hwnd, IDC_TCP_AUTO, IDC_TCP_MANUAL, manual ? IDC_TCP_MANUAL : IDC_TCP_AUTO);
    CheckRadioButton(hwnd, IDC_TCP_DNS_AUTO, IDC_TCP_DNS_MANUAL, manual || ip->dns[0] ? IDC_TCP_DNS_MANUAL : IDC_TCP_DNS_AUTO);
    set_field(hwnd, IDC_TCP_ADDRESS, address);
    set_field(hwnd, IDC_TCP_MASK, mask);
    set_field(hwnd, IDC_TCP_GATEWAY, gateway);
    set_field(hwnd, IDC_TCP_DNS1, dns[0]);
    set_field(hwnd, IDC_TCP_DNS2, dns[1]);
    update_fields(hwnd);
}

/* The fields back into ip. With check a wrong or missing value is told and nothing changes; without, it is left out. */
static BOOL read_general(HWND hwnd, WEX_NET_IP *ip, BOOL check)
{
    WCHAR first[SIZE_ADDRESS] = L"", second[SIZE_ADDRESS] = L"", word[64] = L"", old[64];
    DWORD address, mask, gateway;
    enum field state;
    unsigned int metric;
    WEX_NET_IP new = *ip;

    if (IsDlgButtonChecked(hwnd, IDC_TCP_AUTO))
    {
        if (ip->method != WEX_NET_IP_AUTO) new.addresses[0] = new.gateways[0] = 0;
        new.method = WEX_NET_IP_AUTO;
    }
    else
    {
        fill_mask(hwnd, IDC_TCP_ADDRESS, IDC_TCP_MASK);
        state = get_field(hwnd, IDC_TCP_ADDRESS, &address);
        if (check && state != FIELD_FULL)
        {
            SetFocus(GetDlgItem(hwnd, IDC_TCP_ADDRESS));
            return say(hwnd, state == FIELD_BLANK ? L"The connection needs an IP address. Type one, or have an address assigned automatically." :
                       L"The IP address is not complete. It consists of four numbers, as in 192.168.1.5.");
        }
        if (get_field(hwnd, IDC_TCP_MASK, &mask) != FIELD_FULL)
        {
            if (check)
            {
                SetFocus(GetDlgItem(hwnd, IDC_TCP_MASK));
                return say(hwnd, L"The connection needs a subnet mask. It consists of four numbers, as in 255.255.255.0.");
            }
            mask = default_mask(address);
        }
        if (check && !check_address(hwnd, address, mask))
        {
            SetFocus(GetDlgItem(hwnd, IDC_TCP_ADDRESS));
            return FALSE;
        }
        if (state == FIELD_FULL)
        {
            address_text(address, first);
            swprintf(word, ARRAY_SIZE(word), L"%ls/%u", first, mask_prefix(mask));
        }
        replace_words(new.addresses, sizeof(new.addresses), 1, word, NULL);

        state = get_field(hwnd, IDC_TCP_GATEWAY, &gateway);
        if (check && state == FIELD_PARTIAL)
        {
            SetFocus(GetDlgItem(hwnd, IDC_TCP_GATEWAY));
            return say(hwnd, L"The default gateway is not complete. It consists of four numbers, as in 192.168.1.1, or is left empty.");
        }
        if (check && state == FIELD_FULL && !check_host(hwnd, gateway))
        {
            SetFocus(GetDlgItem(hwnd, IDC_TCP_GATEWAY));
            return FALSE;
        }
        word[0] = 0;
        if (state == FIELD_FULL)
        {
            address_text(gateway, first);
            /* the metric stays with the gateway it was given for */
            if (!list_word(new.gateways, 0, old, ARRAY_SIZE(old), &metric) || wcscmp(old, first)) metric = 0;
            swprintf(word, ARRAY_SIZE(word), L"%ls/%u", first, metric);
        }
        replace_words(new.gateways, sizeof(new.gateways), 1, word, NULL);
        new.method = WEX_NET_IP_MANUAL;
    }

    if (IsDlgButtonChecked(hwnd, IDC_TCP_DNS_AUTO)) new.dns[0] = 0;
    else
    {
        static const int ids[] = { IDC_TCP_DNS1, IDC_TCP_DNS2 };
        WCHAR *texts[] = { first, second };
        unsigned int i;

        for (i = 0; i < ARRAY_SIZE(ids); i++)
        {
            texts[i][0] = 0;
            state = get_field(hwnd, ids[i], &address);
            if (check && state == FIELD_PARTIAL)
            {
                SetFocus(GetDlgItem(hwnd, ids[i]));
                return say(hwnd, L"The address of the DNS server is not complete. It consists of four numbers, as in 192.168.1.1.");
            }
            /* 127.0.0.1 is a resolver on this computer, which Linux often has */
            if (check && state == FIELD_FULL && address >> 24 != 127 && !check_host(hwnd, address))
            {
                SetFocus(GetDlgItem(hwnd, ids[i]));
                return FALSE;
            }
            if (state == FIELD_FULL) address_text(address, texts[i]);
        }
        replace_words(new.dns, sizeof(new.dns), 2, first, second);
    }
    if (check && new.method == WEX_NET_IP_MANUAL && !accept_gateways(hwnd, &new)) return FALSE;
    *ip = new;
    return TRUE;
}

static INT_PTR CALLBACK general_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    WEX_NET_IP *ip = (WEX_NET_IP *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
        ip = (WEX_NET_IP *)((const PROPSHEETPAGEW *)lparam)->lParam;
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)ip);
        fill_general(hwnd, ip);
        return TRUE;

    case WM_NOTIFY:
        if (((const NMHDR *)lparam)->code != PSN_APPLY) break;
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, read_general(hwnd, ip, TRUE) ? PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_TCP_AUTO:
        case IDC_TCP_MANUAL:
            /* back to automatic: the DNS servers too, as on Windows */
            if (HIWORD(wparam) == BN_CLICKED && LOWORD(wparam) == IDC_TCP_AUTO)
                CheckRadioButton(hwnd, IDC_TCP_DNS_AUTO, IDC_TCP_DNS_MANUAL,
                                 ip->method == WEX_NET_IP_AUTO && ip->dns[0] ? IDC_TCP_DNS_MANUAL : IDC_TCP_DNS_AUTO);
            /* fall through */
        case IDC_TCP_DNS_AUTO:
        case IDC_TCP_DNS_MANUAL:
            if (HIWORD(wparam) == BN_CLICKED) update_fields(hwnd);
            break;
        case IDC_TCP_MASK:
            if (HIWORD(wparam) == EN_SETFOCUS) fill_mask(hwnd, IDC_TCP_ADDRESS, IDC_TCP_MASK);
            break;
        case IDC_TCP_ADVANCED:
        {
            WEX_NET_IP copy = *ip;

            read_general(hwnd, &copy, FALSE);
            if (advanced_dialog(hwnd, &copy))
            {
                *ip = copy;
                fill_general(hwnd, ip);
            }
            break;
        }
        }
        return TRUE;
    }
    return FALSE;
}

BOOL tcpip_dialog(HWND parent, WEX_NET_IP *ip)
{
    static const int templates[] = { IDD_TCP_GENERAL };
    static const DLGPROC procs[] = { general_proc };
    WEX_NET_IP copy = *ip;

    if (!show_sheet(parent, L"Internet Protocol (TCP/IP) Properties", templates, procs, 1, &copy)) return FALSE;
    *ip = copy;
    return TRUE;
}

/* ------------------------------------------------------------------ Internet Protocol Version 6 (TCP/IPv6) Properties */

static void fill_general6(HWND hwnd, const WEX_NET_IP *ip)
{
    BOOL manual = ip->method6 == WEX_NET_IP_MANUAL;
    WCHAR text[64] = L"";
    unsigned int prefix = 0;

    CheckRadioButton(hwnd, IDC_TCP_AUTO, IDC_TCP_MANUAL, manual ? IDC_TCP_MANUAL : IDC_TCP_AUTO);
    CheckRadioButton(hwnd, IDC_TCP_DNS_AUTO, IDC_TCP_DNS_MANUAL, manual || ip->dns6[0] ? IDC_TCP_DNS_MANUAL : IDC_TCP_DNS_AUTO);
    if (manual && list_word(ip->addresses6, 0, text, ARRAY_SIZE(text), &prefix))
    {
        SetDlgItemTextW(hwnd, IDC_TCP_ADDRESS, text);
        SetDlgItemInt(hwnd, IDC_TCP_MASK, prefix, FALSE);
        list_word(ip->gateway6, 0, text, ARRAY_SIZE(text), NULL);
        SetDlgItemTextW(hwnd, IDC_TCP_GATEWAY, text);
    }
    list_word(ip->dns6, 0, text, ARRAY_SIZE(text), NULL);
    SetDlgItemTextW(hwnd, IDC_TCP_DNS1, text);
    list_word(ip->dns6, 1, text, ARRAY_SIZE(text), NULL);
    SetDlgItemTextW(hwnd, IDC_TCP_DNS2, text);
    update_fields(hwnd);
}

/* An IPv6 address in the usual form; empty is allowed when it is not needed. */
static BOOL get_address6(HWND hwnd, int id, BOOL needed, BOOL allow_loopback, WCHAR *text)
{
    WCHAR raw[64], *p;
    IN6_ADDR address;
    size_t len;

    GetDlgItemTextW(hwnd, id, raw, ARRAY_SIZE(raw));
    p = raw;
    while (*p == ' ' || *p == '\t') p++;
    lstrcpynW(text, p, 64);
    for (len = wcslen(text); len && (text[len - 1] == ' ' || text[len - 1] == '\t'); ) text[--len] = 0;
    if (!text[0] && !needed) return TRUE;
    if (InetPtonW(AF_INET6, text, &address) == 1 && !IN6_IS_ADDR_UNSPECIFIED(&address) &&
        !IN6_IS_ADDR_MULTICAST(&address) && (allow_loopback || !IN6_IS_ADDR_LOOPBACK(&address)))
    {
        InetNtopW(AF_INET6, &address, text, 64);
        return TRUE;
    }
    SetFocus(GetDlgItem(hwnd, id));
    return say(hwnd, text[0] ? L"This is not a valid IPv6 address. An address looks like 2001:db8::5." :
                               L"The connection needs an IPv6 address. Type one, or have an address assigned automatically.");
}

static BOOL read_general6(HWND hwnd, WEX_NET_IP *ip)
{
    WCHAR first[64], second[64], word[80];
    WEX_NET_IP new = *ip;
    unsigned int prefix;

    if (IsDlgButtonChecked(hwnd, IDC_TCP_AUTO))
    {
        if (ip->method6 != WEX_NET_IP_AUTO) new.addresses6[0] = new.gateway6[0] = 0;
        new.method6 = WEX_NET_IP_AUTO;
    }
    else
    {
        if (!get_address6(hwnd, IDC_TCP_ADDRESS, TRUE, FALSE, first)) return FALSE;
        prefix = GetDlgItemInt(hwnd, IDC_TCP_MASK, NULL, FALSE);
        if (!GetWindowTextLengthW(GetDlgItem(hwnd, IDC_TCP_MASK))) prefix = 64;   /* a network's usual length */
        if (prefix < 1 || prefix > 128)
        {
            SetFocus(GetDlgItem(hwnd, IDC_TCP_MASK));
            return say(hwnd, L"Type a subnet prefix length between 1 and 128.");
        }
        swprintf(word, ARRAY_SIZE(word), L"%ls/%u", first, prefix);
        replace_words(new.addresses6, sizeof(new.addresses6), 1, word, NULL);
        if (!get_address6(hwnd, IDC_TCP_GATEWAY, FALSE, FALSE, first)) return FALSE;
        new.gateway6[0] = 0;
        if (first[0]) list_add(new.gateway6, sizeof(new.gateway6), first);
        new.method6 = WEX_NET_IP_MANUAL;
    }
    if (IsDlgButtonChecked(hwnd, IDC_TCP_DNS_AUTO)) new.dns6[0] = 0;
    else
    {
        if (!get_address6(hwnd, IDC_TCP_DNS1, FALSE, TRUE, first) || !get_address6(hwnd, IDC_TCP_DNS2, FALSE, TRUE, second)) return FALSE;
        replace_words(new.dns6, sizeof(new.dns6), 2, first, second);
    }
    *ip = new;
    return TRUE;
}

static INT_PTR CALLBACK general6_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    WEX_NET_IP *ip = (WEX_NET_IP *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
        ip = (WEX_NET_IP *)((const PROPSHEETPAGEW *)lparam)->lParam;
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)ip);
        fill_general6(hwnd, ip);
        return TRUE;

    case WM_NOTIFY:
        if (((const NMHDR *)lparam)->code != PSN_APPLY) break;
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, read_general6(hwnd, ip) ? PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE);
        return TRUE;

    case WM_COMMAND:
        if (HIWORD(wparam) != BN_CLICKED) break;
        if (LOWORD(wparam) == IDC_TCP_AUTO)
            CheckRadioButton(hwnd, IDC_TCP_DNS_AUTO, IDC_TCP_DNS_MANUAL,
                             ip->method6 == WEX_NET_IP_AUTO && ip->dns6[0] ? IDC_TCP_DNS_MANUAL : IDC_TCP_DNS_AUTO);
        update_fields(hwnd);
        return TRUE;
    }
    return FALSE;
}

BOOL tcpip6_dialog(HWND parent, WEX_NET_IP *ip)
{
    static const int templates[] = { IDD_TCP6_GENERAL };
    static const DLGPROC procs[] = { general6_proc };
    WEX_NET_IP copy = *ip;

    if (!show_sheet(parent, L"Internet Protocol Version 6 (TCP/IPv6) Properties", templates, procs, 1, &copy)) return FALSE;
    *ip = copy;
    return TRUE;
}
