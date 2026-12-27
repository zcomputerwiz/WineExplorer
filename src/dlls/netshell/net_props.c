/*
 * WineExplorer Desktop Environment - Network Connection Properties Implementation
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Implements the authentic Windows XP / Server 2003 "Local Area Connection Properties"
 * dialog matching ground truth, with General/Advanced tabs, component checklist,
 * device configuration, and the "Show icon in notification area when connected" toggle.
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
#include <commctrl.h>

#include "wine/debug.h"
#include "resource.h"
#include "wexnet.h"
#include "net_props.h"

#include "module.h"
#include "wexres.h"
#include "netcon.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

/* the items of the list, as Windows XP orders them */
enum item { ITEM_CLIENT, ITEM_SERVER, ITEM_IP4, ITEM_IP6, ITEM_COUNT };

struct props
{
    NETCON con;
    WEX_NET_IP ip, old;      /* what the dialogs changed, and what NetworkManager has */
    BOOL has_ip;
    DWORD before4, before6;  /* the methods a check mark brings back (0: WEX_NET_IP_AUTO) */
    int items[ITEM_COUNT];   /* the item of each line, IPv6 is missing when the kernel has none */
    int count;
    BOOL ready;              /* the list is filled: a changed check mark is the user's */
};

static const WCHAR *item_name(int item)
{
    switch (item)
    {
    case ITEM_CLIENT: return L"Client for Microsoft Networks";
    case ITEM_SERVER: return L"File and Printer Sharing for Microsoft Networks";
    case ITEM_IP4:    return L"Internet Protocol (TCP/IP)";
    default:          return L"Internet Protocol Version 6 (TCP/IPv6)";
    }
}

/* The first two are Samba, a service of the whole computer and not of one connection: they have no check box, and their
 * description says what is there. */
static const WCHAR *item_description(const struct props *p, int item)
{
    switch (item)
    {
    case ITEM_CLIENT:
        return GetFileAttributesA("/usr/bin/smbclient") != INVALID_FILE_ATTRIBUTES ?
               L"Allows your computer to access resources on a Microsoft network. Samba's client is installed." :
               L"Allows your computer to access resources on a Microsoft network. Samba's client is not installed.";
    case ITEM_SERVER:
        if (GetFileAttributesA("/run/samba/smbd.pid") != INVALID_FILE_ATTRIBUTES)
            return L"Allows other computers to access resources on your computer using a Microsoft network. Samba's server is running, for all connections.";
        return GetFileAttributesA("/usr/sbin/smbd") != INVALID_FILE_ATTRIBUTES ?
               L"Allows other computers to access resources on your computer using a Microsoft network. Samba's server is not running." :
               L"Allows other computers to access resources on your computer using a Microsoft network. Samba's server is not installed.";
    case ITEM_IP4:
        if (!p->has_ip) return p->con.type == WEX_NET_WIFI ?
            L"Transmission Control Protocol/Internet Protocol. Its settings belong to the wireless network: connect to one to change them." :
            L"Transmission Control Protocol/Internet Protocol. NetworkManager has no settings for this connection.";
        return L"Transmission Control Protocol/Internet Protocol. The default wide area network protocol that provides communication across diverse interconnected networks.";
    default:
        if (!p->has_ip) return p->con.type == WEX_NET_WIFI ?
            L"TCP/IP version 6. Its settings belong to the wireless network: connect to one to change them." :
            L"TCP/IP version 6. NetworkManager has no settings for this connection.";
        return L"TCP/IP version 6. The latest version of the Internet protocol, which provides communication across diverse interconnected networks.";
    }
}

/* Can the protocol be turned on and off, and does it have settings to show? Shared and link-local connections are left alone. */
static BOOL can_change(const struct props *p, int item)
{
    if (!p->has_ip) return FALSE;
    if (item == ITEM_IP4) return p->old.method != WEX_NET_IP_OTHER;
    return item == ITEM_IP6 && p->old.method6 != WEX_NET_IP_OTHER;
}

static int selected_item(HWND hwnd, const struct props *p)
{
    int line = SendDlgItemMessageW(hwnd, IDC_NETPROP_COMPLIST, LVM_GETNEXTITEM, -1, LVNI_SELECTED);

    return line >= 0 && line < p->count ? p->items[line] : -1;
}

static void show_check(HWND list, int line, const struct props *p)
{
    BOOL on = p->items[line] == ITEM_IP4 ? p->ip.method != WEX_NET_IP_DISABLED : p->ip.method6 != WEX_NET_IP_DISABLED;
    LVITEMW item = { .stateMask = LVIS_STATEIMAGEMASK };

    /* state image 0: no box */
    item.state = can_change(p, p->items[line]) ? INDEXTOSTATEIMAGEMASK(on ? 2 : 1) : 0;
    SendMessageW(list, LVM_SETITEMSTATE, line, (LPARAM)&item);
}

static void update_buttons(HWND hwnd, const struct props *p)
{
    int item = selected_item(hwnd, p);
    BOOL on = item == ITEM_IP4 ? p->ip.method != WEX_NET_IP_DISABLED : p->ip.method6 != WEX_NET_IP_DISABLED;

    SetDlgItemTextW(hwnd, IDC_NETPROP_DESC, item >= 0 ? item_description(p, item) : L"");
    EnableWindow(GetDlgItem(hwnd, IDC_NETPROP_PROPERTIES), item >= 0 && can_change(p, item) && on);
}

static void show_tab(HWND hwnd, int tab)
{
    static const int general_ids[] =
    {
        IDC_NETPROP_LBL_USING, IDC_NETPROP_ADAPTER_ICO, IDC_NETPROP_ADAPTER_NAME, IDC_NETPROP_CONFIGURE, IDC_NETPROP_LBL_ITEMS,
        IDC_NETPROP_COMPLIST, IDC_NETPROP_INSTALL, IDC_NETPROP_UNINSTALL, IDC_NETPROP_PROPERTIES,
        IDC_NETPROP_DESCGROUP, IDC_NETPROP_DESC, IDC_NETPROP_SHOWICON, IDC_NETPROP_NOTIFY
    };
    static const int advanced_ids[] =
    {
        IDC_NETPROP_FW_GROUP, IDC_NETPROP_FIREWALL, IDC_NETPROP_FW_LINK,
        IDC_NETPROP_ICS_GROUP, IDC_NETPROP_ICS_SHARE, IDC_NETPROP_ICS_BEACON, IDC_NETPROP_SETTINGS
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(general_ids); i++) ShowWindow(GetDlgItem(hwnd, general_ids[i]), tab ? SW_HIDE : SW_SHOW);
    for (i = 0; i < ARRAY_SIZE(advanced_ids); i++) ShowWindow(GetDlgItem(hwnd, advanced_ids[i]), tab ? SW_SHOW : SW_HIDE);
    InvalidateRect(hwnd, NULL, TRUE);
}

static void init_dialog(HWND hwnd, struct props *p)
{
    HWND tab = GetDlgItem(hwnd, IDC_NETPROP_TAB), list = GetDlgItem(hwnd, IDC_NETPROP_COMPLIST);
    BOOL wifi = p->con.type == WEX_NET_WIFI;
    HICON icon = LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(wifi ? IDI_NET_WIRELESS : IDI_NET_LAN));
    static const int icons[] = { IDI_NET_CLIENT, IDI_NET_SERVICE, IDI_NET_PROTOCOL };
    LVCOLUMNW column = { LVCF_WIDTH };
    TCITEMW page = { TCIF_TEXT };
    HIMAGELIST images;
    WCHAR text[200];
    RECT rect;
    int i;

    swprintf(text, ARRAY_SIZE(text), L"%ls Properties", p->con.name);
    SetWindowTextW(hwnd, text);
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
    SendDlgItemMessageW(hwnd, IDC_NETPROP_ADAPTER_ICO, STM_SETICON,
                        (WPARAM)LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(IDI_NET_ADAPTER)), 0);
    SetDlgItemTextW(hwnd, IDC_NETPROP_ADAPTER_NAME, p->con.device);
    page.pszText = (WCHAR *)L"General";
    SendMessageW(tab, TCM_INSERTITEMW, 0, (LPARAM)&page);
    page.pszText = (WCHAR *)L"Advanced";
    SendMessageW(tab, TCM_INSERTITEMW, 1, (LPARAM)&page);

    SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
    images = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, ARRAY_SIZE(icons), 1);
    for (i = 0; i < (int)ARRAY_SIZE(icons); i++)
        ImageList_AddIcon(images, LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(icons[i])));
    SendMessageW(list, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)images);
    GetClientRect(list, &rect);
    column.cx = rect.right - GetSystemMetrics(SM_CXVSCROLL) - 4;
    SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM)&column);

    for (i = 0; i < ITEM_COUNT; i++)
    {
        LVITEMW item = { LVIF_TEXT | LVIF_IMAGE };

        if (i == ITEM_IP6 && GetFileAttributesA("/proc/net/if_inet6") == INVALID_FILE_ATTRIBUTES) continue;
        item.iItem = p->count;
        item.iImage = min(i, ITEM_IP4);
        item.pszText = (WCHAR *)item_name(i);
        SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
        p->items[p->count] = i;
        show_check(list, p->count++, p);
    }
    p->ready = TRUE;
    {
        LVITEMW item = { .state = LVIS_SELECTED | LVIS_FOCUSED, .stateMask = LVIS_SELECTED | LVIS_FOCUSED };
        int row = 0;

        for (i = 0; i < p->count; i++) if (p->items[i] == ITEM_IP4) { row = i; break; }
        SendMessageW(list, LVM_SETITEMSTATE, row, (LPARAM)&item);
        SendMessageW(list, LVM_ENSUREVISIBLE, row, FALSE);
    }

    CheckDlgButton(hwnd, IDC_NETPROP_SHOWICON, netcon_get_option(p->con.key, NETCON_SHOW_ICON) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd, IDC_NETPROP_NOTIFY, netcon_get_option(p->con.key, NETCON_NOTIFY_LIMITED) ? BST_CHECKED : BST_UNCHECKED);
    show_tab(hwnd, 0);
    update_buttons(hwnd, p);
}

/* OK: FALSE when NetworkManager refused, the dialog stays open then */
static BOOL apply(HWND hwnd, struct props *p)
{
    char key[64], message[512];
    WCHAR why[700], text[900];
    DWORD which = 0, err;
    WEX_NET_IP old = p->old;

    /* the IPv4 half ends where the IPv6 one begins, apart from the two methods */
    if (p->ip.method != old.method || strcmp(p->ip.addresses, old.addresses) || strcmp(p->ip.gateways, old.gateways) ||
        strcmp(p->ip.dns, old.dns) || strcmp(p->ip.search, old.search)) which |= WEX_NET_SET_IP4;
    if (p->ip.method6 != old.method6 || strcmp(p->ip.addresses6, old.addresses6) || strcmp(p->ip.gateway6, old.gateway6) ||
        strcmp(p->ip.dns6, old.dns6)) which |= WEX_NET_SET_IP6;
    if (p->has_ip && which)
    {
        HCURSOR cursor = SetCursor(LoadCursorW(NULL, (const WCHAR *)IDC_WAIT));

        netcon_key(&p->con, key);
        err = WexNetSetIp(hwnd, key, &p->ip, which, message, sizeof(message));
        SetCursor(cursor);
        if (err)
        {
            netcon_error_text(err, 0, message, why, ARRAY_SIZE(why));
            swprintf(text, ARRAY_SIZE(text), L"The settings of %ls could not be changed.\n\n%ls", p->con.name, why);
            MessageBoxW(hwnd, text, L"Network Connections", MB_OK | MB_ICONERROR);
            return FALSE;
        }
    }
    netcon_set_option(p->con.key, NETCON_SHOW_ICON, IsDlgButtonChecked(hwnd, IDC_NETPROP_SHOWICON) == BST_CHECKED);
    netcon_set_option(p->con.key, NETCON_NOTIFY_LIMITED, IsDlgButtonChecked(hwnd, IDC_NETPROP_NOTIFY) == BST_CHECKED);
    netcon_changed();
    return TRUE;
}

/* a check mark was changed: the protocol is turned on or off with OK */
static void switch_protocol(struct props *p, int item, BOOL on)
{
    DWORD *method = item == ITEM_IP4 ? &p->ip.method : &p->ip.method6, *before = item == ITEM_IP4 ? &p->before4 : &p->before6;

    if (on) *method = *before;   /* what it was when it was turned off here, else automatic */
    else if (*method != WEX_NET_IP_DISABLED)
    {
        *before = *method;
        *method = WEX_NET_IP_DISABLED;
    }
}

static INT_PTR CALLBACK properties_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct props *p = (struct props *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        init_dialog(hwnd, (struct props *)lparam);
        return TRUE;

    case WM_NOTIFY:
    {
        const NMHDR *hdr = (const NMHDR *)lparam;
        const NMLISTVIEW *change = (const NMLISTVIEW *)lparam;

        if (hdr->idFrom == IDC_NETPROP_TAB && hdr->code == TCN_SELCHANGE)
            show_tab(hwnd, (int)SendMessageW(hdr->hwndFrom, TCM_GETCURSEL, 0, 0));
        else if (hdr->idFrom == IDC_NETPROP_COMPLIST && hdr->code == NM_DBLCLK)
        {
            if (IsWindowEnabled(GetDlgItem(hwnd, IDC_NETPROP_PROPERTIES)))
                PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_NETPROP_PROPERTIES, BN_CLICKED), 0);
        }
        else if (hdr->idFrom == IDC_NETPROP_COMPLIST && hdr->code == LVN_ITEMCHANGED && p && p->ready &&
                 change->iItem >= 0 && change->iItem < p->count)
        {
            if ((change->uNewState ^ change->uOldState) & LVIS_STATEIMAGEMASK)
            {
                if (can_change(p, p->items[change->iItem]))
                    switch_protocol(p, p->items[change->iItem], (change->uNewState & LVIS_STATEIMAGEMASK) == INDEXTOSTATEIMAGEMASK(2));
                else if (change->uNewState & LVIS_STATEIMAGEMASK)
                {
                    p->ready = FALSE;
                    show_check(hdr->hwndFrom, change->iItem, p);
                    p->ready = TRUE;
                }
            }
            update_buttons(hwnd, p);
        }
        break;
    }

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDOK:
            if (apply(hwnd, p)) EndDialog(hwnd, IDOK);
            return TRUE;
        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        case IDC_NETPROP_PROPERTIES:
            /* the values are kept until OK, as on Windows XP */
            if (selected_item(hwnd, p) == ITEM_IP4) tcpip_dialog(hwnd, &p->ip);
            else if (selected_item(hwnd, p) == ITEM_IP6) tcpip6_dialog(hwnd, &p->ip);
            return TRUE;
        }
        break;

    case WM_DESTROY:
        ImageList_Destroy((HIMAGELIST)SendDlgItemMessageW(hwnd, IDC_NETPROP_COMPLIST, LVM_GETIMAGELIST, LVSIL_SMALL, 0));
        break;
    }
    return FALSE;
}

void netcon_properties_dialog(HWND parent, const WCHAR *key)
{
    INITCOMMONCONTROLSEX init = { sizeof(init), ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES };
    struct props *p = calloc(1, sizeof(*p));
    char id[64];

    if (!p) return;
    InitCommonControlsEx(&init);
    if (netcon_find(key, &p->con))
    {
        netcon_key(&p->con, id);
        p->has_ip = p->con.has_profile && !WexNetGetIp(id, &p->old);
        p->ip = p->old;
        DialogBoxParamW(netshell_module(), MAKEINTRESOURCEW(IDD_LAN_PROPERTIES), parent, properties_proc, (LPARAM)p);
    }
    free(p);
}

void net_props_show(HWND parent)
{
    netcon_properties_dialog(parent, NULL);
}
