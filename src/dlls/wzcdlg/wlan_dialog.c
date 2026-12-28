/*
 * WineExplorer Desktop Environment - Wireless Quick Connect Dialog Implementation
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Implements the authentic Windows XP / Server 2003 "Connect to Wireless Network"
 * dialog (IDD_WZCQCFG) with available AP listing, signal strength metrics,
 * security warnings, and WPA/WPA2 key confirmation.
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
#include "wexhost.h"
#include "wexnet.h"
#include "wexwlan.h"

#include "wexres.h"

static HINSTANCE wlan_instance;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        wlan_instance = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

static WLAN_NETWORK_ENTRY g_scan_entries[MAX_NETWORKS];
static int g_scan_count = 0;
static int g_selected_idx = -1;
static int g_retry_saved_idx = -1;
static DWORD g_retry_saved_reason = 0;
static HIMAGELIST g_hImageList = NULL;

static void clear_key_fields(HWND hwnd)
{
    SetDlgItemTextW(hwnd, IDC_WZCQCFG_WEPK, L"");
    SetDlgItemTextW(hwnd, IDC_WZCQCFG_WEPK2, L"");
}

/* NetworkManager is given a network key (WPA, WPA2, WPA3). A network that asks for a user name, or uses WEP, which the
 * wireless service of Debian no longer has, cannot be joined from here. */
static const WCHAR *not_possible(const WLAN_NETWORK_ENTRY *entry)
{
    if (wcsstr(entry->security, L"Enterprise"))
        return L"This wireless network asks for a user name and a password or a certificate (802.1X). It cannot be joined with this dialog.";
    if (!wcscmp(entry->security, L"WEP"))
        return L"This wireless network uses WEP, which is not secure and which this computer no longer supports. Set the network to WPA2 or WPA3 to join it.";
    return NULL;
}

/* a WPA key is 8 to 63 characters or 64 hexadecimal digits; WPA3 alone takes any length */
static BOOL valid_key(const WLAN_NETWORK_ENTRY *entry, const WCHAR *key)
{
    size_t len = wcslen(key);

    if (!wcscmp(entry->security, L"WPA3")) return len > 0;
    return (len >= 8 && len <= 63) || (len == 64 && wcsspn(key, L"0123456789abcdefABCDEF") == 64);
}

static void update_security_pane(HWND hwnd, int selected_idx)
{
    BOOL is_connected = FALSE;
    BOOL is_secure = TRUE;
    HWND hWarningIco = GetDlgItem(hwnd, IDC_WZCQCFG_ICO_WARN);
    HWND hWarningLbl = GetDlgItem(hwnd, IDC_WZCQCFG_LBL_NOWKINFO);
    HWND hUnsecureChk = GetDlgItem(hwnd, IDC_WZCQCFG_CHK_NOWK);
    HWND hKeyInfoLbl = GetDlgItem(hwnd, IDC_WZCQCFG_LBL_WKINFO);
    HWND hKeyLbl = GetDlgItem(hwnd, IDC_WZCQCFG_LBL_WEPK);
    HWND hKeyEdit = GetDlgItem(hwnd, IDC_WZCQCFG_WEPK);
    HWND hKey2Lbl = GetDlgItem(hwnd, IDC_WZCQCFG_LBL_WEPK2);
    HWND hKey2Edit = GetDlgItem(hwnd, IDC_WZCQCFG_WEPK2);
    HWND hShowPwdChk = GetDlgItem(hwnd, IDC_WZCQCFG_CHK_SHOWPWD);
    HWND hConnectBtn = GetDlgItem(hwnd, IDC_WZCQCFG_CONNECT);

    if (selected_idx != g_selected_idx)
    {
        clear_key_fields(hwnd);
        CheckDlgButton(hwnd, IDC_WZCQCFG_CHK_NOWK, BST_UNCHECKED);
        g_selected_idx = selected_idx;
        g_retry_saved_idx = -1;
        g_retry_saved_reason = 0;
    }

    if (selected_idx >= 0 && selected_idx < g_scan_count)
    {
        is_connected = g_scan_entries[selected_idx].is_connected;
        is_secure = g_scan_entries[selected_idx].is_secure;
    }

    if (is_connected)
    {
        /* Already connected to this network */
        SetWindowTextW(hConnectBtn, L"&Disconnect");
        EnableWindow(hConnectBtn, TRUE);

        ShowWindow(hWarningIco, SW_HIDE);
        ShowWindow(hWarningLbl, SW_HIDE);
        ShowWindow(hUnsecureChk, SW_HIDE);

        SetWindowTextW(hKeyInfoLbl, L"You are currently connected to this network. To disconnect, click Disconnect.");
        ShowWindow(hKeyInfoLbl, SW_SHOW);
        ShowWindow(hKeyLbl, SW_HIDE);
        ShowWindow(hKeyEdit, SW_HIDE);
        ShowWindow(hKey2Lbl, SW_HIDE);
        ShowWindow(hKey2Edit, SW_HIDE);
        ShowWindow(hShowPwdChk, SW_HIDE);
    }
    else if (selected_idx < 0 || selected_idx >= g_scan_count || not_possible(&g_scan_entries[selected_idx]))
    {
        /* nothing to connect to: say why Connect is gray */
        SetWindowTextW(hConnectBtn, L"&Connect");
        EnableWindow(hConnectBtn, FALSE);
        SetWindowTextW(hKeyInfoLbl, selected_idx >= 0 && selected_idx < g_scan_count ?
                       not_possible(&g_scan_entries[selected_idx]) : L"No wireless network was found. Click Refresh to look again.");
        ShowWindow(hKeyInfoLbl, SW_SHOW);
        ShowWindow(hWarningIco, SW_HIDE);
        ShowWindow(hWarningLbl, SW_HIDE);
        ShowWindow(hUnsecureChk, SW_HIDE);
        ShowWindow(hKeyLbl, SW_HIDE);
        ShowWindow(hKeyEdit, SW_HIDE);
        ShowWindow(hKey2Lbl, SW_HIDE);
        ShowWindow(hKey2Edit, SW_HIDE);
        ShowWindow(hShowPwdChk, SW_HIDE);
    }
    else if (!is_secure)
    {
        /* Unsecured Network */
        SetWindowTextW(hConnectBtn, L"&Connect");
        ShowWindow(hKeyInfoLbl, SW_HIDE);
        ShowWindow(hKeyLbl, SW_HIDE);
        ShowWindow(hKeyEdit, SW_HIDE);
        ShowWindow(hKey2Lbl, SW_HIDE);
        ShowWindow(hKey2Edit, SW_HIDE);
        ShowWindow(hShowPwdChk, SW_HIDE);

        ShowWindow(hWarningIco, SW_SHOW);
        ShowWindow(hWarningLbl, SW_SHOW);
        ShowWindow(hUnsecureChk, SW_SHOW);

        /* Connect button enabled only if unsecure checkbox is checked */
        EnableWindow(hConnectBtn, SendMessageW(hUnsecureChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
    }
    else if (g_scan_entries[selected_idx].is_saved && g_retry_saved_idx != selected_idx)
    {
        /* Saved profile: ask for the key only after a failed attempt */
        SetWindowTextW(hConnectBtn, L"&Connect");
        EnableWindow(hConnectBtn, TRUE);

        ShowWindow(hWarningIco, SW_HIDE);
        ShowWindow(hWarningLbl, SW_HIDE);
        ShowWindow(hUnsecureChk, SW_HIDE);

        SetWindowTextW(hKeyInfoLbl, L"This wireless network is saved on this computer. Click Connect to join it.");
        ShowWindow(hKeyInfoLbl, SW_SHOW);
        ShowWindow(hKeyLbl, SW_HIDE);
        ShowWindow(hKeyEdit, SW_HIDE);
        ShowWindow(hKey2Lbl, SW_HIDE);
        ShowWindow(hKey2Edit, SW_HIDE);
        ShowWindow(hShowPwdChk, SW_HIDE);
    }
    else if (g_scan_entries[selected_idx].is_saved)
    {
        /* Saved profile after any failure: offer the key fields, with empty keeping the saved key */
        SetWindowTextW(hConnectBtn, L"&Connect");
        EnableWindow(hConnectBtn, TRUE);

        ShowWindow(hWarningIco, SW_HIDE);
        ShowWindow(hWarningLbl, SW_HIDE);
        ShowWindow(hUnsecureChk, SW_HIDE);

        SetWindowTextW(hKeyInfoLbl, g_retry_saved_reason == WEX_NET_FAIL_KEY ?
                       L"The network key was not accepted. Type a new key, or leave these boxes empty to try the saved key again." :
                       L"Could not connect to this saved network. Leave these boxes empty to use the saved key, or type a new key to replace it.");
        ShowWindow(hKeyInfoLbl, SW_SHOW);
        ShowWindow(hKeyLbl, SW_SHOW);
        ShowWindow(hKeyEdit, SW_SHOW);
        ShowWindow(hKey2Lbl, SW_SHOW);
        ShowWindow(hKey2Edit, SW_SHOW);
        ShowWindow(hShowPwdChk, SW_SHOW);
    }
    else
    {
        /* Protected Network */
        SetWindowTextW(hConnectBtn, L"&Connect");
        EnableWindow(hConnectBtn, TRUE);

        ShowWindow(hWarningIco, SW_HIDE);
        ShowWindow(hWarningLbl, SW_HIDE);
        ShowWindow(hUnsecureChk, SW_HIDE);

        SetWindowTextW(hKeyInfoLbl, L"This wireless network requires the use of a network key. To access this network, type the key, then click Connect.");
        ShowWindow(hKeyInfoLbl, SW_SHOW);
        ShowWindow(hKeyLbl, SW_SHOW);
        ShowWindow(hKeyEdit, SW_SHOW);
        ShowWindow(hKey2Lbl, SW_SHOW);
        ShowWindow(hKey2Edit, SW_SHOW);
        ShowWindow(hShowPwdChk, SW_SHOW);
    }
}

static void refresh_network_list(HWND hwnd)
{
    HWND hList = GetDlgItem(hwnd, IDC_WZCQCFG_NETWORKS);
    int i, select_idx = 0;

    SendMessageW(hList, LVM_DELETEALLITEMS, 0, 0);
    g_selected_idx = -1;
    g_retry_saved_idx = -1;
    g_retry_saved_reason = 0;
    clear_key_fields(hwnd);
    CheckDlgButton(hwnd, IDC_WZCQCFG_CHK_NOWK, BST_UNCHECKED);
    g_scan_count = net_backend_scan_wireless(g_scan_entries, MAX_NETWORKS);

    for (i = 0; i < g_scan_count; i++)
    {
        LVITEMW item = {0};
        WCHAR display_name[MAX_SSID_LEN + 16];
        WCHAR sig_str[32];

        if (g_scan_entries[i].is_connected)
        {
            wsprintfW(display_name, L"%s (Connected)", g_scan_entries[i].ssid);
            select_idx = i;
        }
        else
        {
            lstrcpyW(display_name, g_scan_entries[i].ssid);
        }

        item.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
        item.iItem = i;
        item.iSubItem = 0;
        item.pszText = display_name;
        item.iImage = g_scan_entries[i].signal_bars;
        item.lParam = (LPARAM)i;

        SendMessageW(hList, LVM_INSERTITEMW, 0, (LPARAM)&item);

        /* Subitem 1: Signal strength text */
        wsprintfW(sig_str, L"%d%%", g_scan_entries[i].signal_percent);
        ListView_SetItemTextW(hList, i, 1, sig_str);

        /* Subitem 2: Security mode */
        ListView_SetItemTextW(hList, i, 2, g_scan_entries[i].security);
    }

    if (!g_scan_count) select_idx = -1;
    if (g_scan_count > 0)
    {
        LVITEMW lvi;
        memset(&lvi, 0, sizeof(lvi));
        lvi.state = LVIS_SELECTED | LVIS_FOCUSED;
        lvi.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageW(hList, LVM_SETITEMSTATE, (WPARAM)select_idx, (LPARAM)&lvi);
        SendMessageW(hList, LVM_ENSUREVISIBLE, select_idx, FALSE);
    }

    update_security_pane(hwnd, select_idx);
}

/* Joins the chosen network or leaves it, and says how it went. TRUE: joined, the dialog can close. */
static BOOL connect_or_disconnect(HWND hwnd, WLAN_NETWORK_ENTRY *entry, int idx)
{
    WCHAR key[128] = {0}, again[128] = {0}, info[200], error[700], text[900];
    DWORD reason = WEX_NET_FAIL_OTHER;
    HCURSOR old;
    BOOL ok, show_keys = entry->is_secure && (!entry->is_saved || idx == g_retry_saved_idx);

    if (entry->is_connected)
    {
        old = SetCursor(LoadCursorW(NULL, (const WCHAR *)IDC_WAIT));
        ok = net_backend_disconnect(hwnd, error, ARRAY_SIZE(error));
        SetCursor(old);
        if (!ok) MessageBoxW(hwnd, error, L"Wireless Network Connection", MB_OK | MB_ICONERROR);
        refresh_network_list(hwnd);
        return FALSE;
    }

    if (show_keys)
    {
        GetDlgItemTextW(hwnd, IDC_WZCQCFG_WEPK, key, ARRAY_SIZE(key));
        GetDlgItemTextW(hwnd, IDC_WZCQCFG_WEPK2, again, ARRAY_SIZE(again));
        ok = !wcscmp(key, again);
        SecureZeroMemory(again, sizeof(again));
        if (!entry->is_saved || key[0] || !ok)
        {
            if ((!entry->is_saved || key[0]) && !valid_key(entry, key))
            {
                SecureZeroMemory(key, sizeof(key));
                MessageBoxW(hwnd, L"The network key needs to have 8 to 63 characters, or 64 characters using only 0-9 and A-F.",
                            L"Wireless Configuration", MB_OK | MB_ICONEXCLAMATION);
                SetFocus(GetDlgItem(hwnd, IDC_WZCQCFG_WEPK));
                return FALSE;
            }
            if (!ok)
            {
                SecureZeroMemory(key, sizeof(key));
                MessageBoxW(hwnd, L"The network keys you typed do not match. Please reenter the network key in the confirmation text box.",
                            L"Wireless Configuration", MB_OK | MB_ICONEXCLAMATION);
                SetFocus(GetDlgItem(hwnd, IDC_WZCQCFG_WEPK2));
                return FALSE;
            }
        }
    }

    GetDlgItemTextW(hwnd, IDC_WZCQCFG_LBL_INFO, info, ARRAY_SIZE(info));
    swprintf(text, ARRAY_SIZE(text), L"Please wait while Windows connects to the network \"%ls\"...", entry->ssid);
    SetDlgItemTextW(hwnd, IDC_WZCQCFG_LBL_INFO, text);
    UpdateWindow(hwnd);
    old = SetCursor(LoadCursorW(NULL, (const WCHAR *)IDC_WAIT));
    ok = net_backend_connect_wireless(hwnd, entry->ssid, key, &reason, error, ARRAY_SIZE(error));
    SetCursor(old);
    SecureZeroMemory(key, sizeof(key));
    SetDlgItemTextW(hwnd, IDC_WZCQCFG_LBL_INFO, info);
    if (ok)
    {
        clear_key_fields(hwnd);
        g_retry_saved_idx = -1;
        g_retry_saved_reason = 0;
        return TRUE;
    }
    swprintf(text, ARRAY_SIZE(text), L"Windows was unable to connect to the network \"%ls\".\n\n%ls", entry->ssid, error);
    MessageBoxW(hwnd, text, L"Wireless Network Connection", MB_OK | MB_ICONERROR);
    if (entry->is_secure)
    {
        if (entry->is_saved)
        {
            if (reason & WEX_NET_FAIL_RESTORE_FAILED)
            {
                entry->is_saved = FALSE;
                if (idx >= 0 && idx < g_scan_count && !wcscmp(g_scan_entries[idx].ssid, entry->ssid))
                    g_scan_entries[idx].is_saved = FALSE;
                g_retry_saved_idx = -1;
                g_retry_saved_reason = 0;
            }
            else
            {
                g_retry_saved_idx = idx;
                g_retry_saved_reason = reason & WEX_NET_FAIL_REASON_MASK;
            }
            update_security_pane(hwnd, idx);
        }
        if (IsWindowVisible(GetDlgItem(hwnd, IDC_WZCQCFG_WEPK)))
            SetFocus(GetDlgItem(hwnd, IDC_WZCQCFG_WEPK));
    }
    return FALSE;
}

static INT_PTR CALLBACK WlanSelectDlgProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HWND hList = GetDlgItem(hwnd, IDC_WZCQCFG_NETWORKS);
        HWND hWarnIco = GetDlgItem(hwnd, IDC_WZCQCFG_ICO_WARN);
        LVCOLUMNW col = {0};
        RECT width = {83, 0, 34, 0};    /* of the name and of the signal, in dialog units */
        RECT client;
        HICON hIconMain;
        int i;

        /* Set Dialog and Warning Icons */
        hIconMain = LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(IDI_NET_WIRELESS));
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIconMain);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIconMain);

        SendMessageW(hWarnIco, STM_SETICON, (LPARAM)LoadIconW(NULL, (const WCHAR *)IDI_WARNING), 0);

        /* Configure List View */
        SendMessageW(hList, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);

        MapDialogRect(hwnd, &width);
        GetClientRect(hList, &client);
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.cx = width.left;
        col.pszText = (LPWSTR)L"Network Name";
        SendMessageW(hList, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);

        col.cx = width.right;
        col.pszText = (LPWSTR)L"Signal";
        SendMessageW(hList, LVM_INSERTCOLUMNW, 1, (LPARAM)&col);

        col.cx = client.right - GetSystemMetrics(SM_CXVSCROLL) - width.left - width.right;
        col.pszText = (LPWSTR)L"Security";
        SendMessageW(hList, LVM_INSERTCOLUMNW, 2, (LPARAM)&col);

        /* Initialize 16x16 Signal ImageList */
        g_hImageList = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 6, 1);
        for (i = 0; i <= 5; i++)
        {
            HICON hSig = LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(IDI_NET_SIG0 + i));
            ImageList_AddIcon(g_hImageList, hSig ? hSig : hIconMain);
        }
        SendMessageW(hList, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)g_hImageList);

        refresh_network_list(hwnd);
        return TRUE;
    }

    case WM_NOTIFY:
    {
        NMHDR *hdr = (NMHDR*)lparam;
        if (hdr->idFrom == IDC_WZCQCFG_NETWORKS && hdr->code == LVN_ITEMCHANGED)
        {
            NMLISTVIEW *nmlv = (NMLISTVIEW*)lparam;
            if (nmlv->uNewState & LVIS_SELECTED)
            {
                update_security_pane(hwnd, nmlv->iItem);
            }
        }
        break;
    }

    case WM_COMMAND:
    {
        WORD cmd = LOWORD(wparam);
        switch (cmd)
        {
        case IDC_WZCQCFG_CHK_NOWK:
        {
            HWND hUnsecureChk = GetDlgItem(hwnd, IDC_WZCQCFG_CHK_NOWK);
            HWND hConnectBtn = GetDlgItem(hwnd, IDC_WZCQCFG_CONNECT);
            EnableWindow(hConnectBtn, SendMessageW(hUnsecureChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            break;
        }

        case IDC_WZCQCFG_CHK_SHOWPWD:
        {
            HWND hShowPwdChk = GetDlgItem(hwnd, IDC_WZCQCFG_CHK_SHOWPWD);
            HWND hKeyEdit = GetDlgItem(hwnd, IDC_WZCQCFG_WEPK);
            HWND hKey2Edit = GetDlgItem(hwnd, IDC_WZCQCFG_WEPK2);
            BOOL show = (SendMessageW(hShowPwdChk, BM_GETCHECK, 0, 0) == BST_CHECKED);
            WCHAR ch = show ? 0 : L'*';

            SendMessageW(hKeyEdit, EM_SETPASSWORDCHAR, (WPARAM)ch, 0);
            SendMessageW(hKey2Edit, EM_SETPASSWORDCHAR, (WPARAM)ch, 0);
            InvalidateRect(hKeyEdit, NULL, TRUE);
            InvalidateRect(hKey2Edit, NULL, TRUE);
            break;
        }

        case IDC_WZCQCFG_REFRESH:
            refresh_network_list(hwnd);
            break;

        case IDC_WZCQCFG_ADVANCED:
            wlan_status_show(hwnd);
            break;

        case IDC_WZCQCFG_CONNECT:
        {
            HWND hList = GetDlgItem(hwnd, IDC_WZCQCFG_NETWORKS);
            int sel = (int)SendMessageW(hList, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
            if (sel >= 0 && sel < g_scan_count)
            {
                /* a copy: the list is read again when the network is left */
                WLAN_NETWORK_ENTRY entry = g_scan_entries[sel];

                if (connect_or_disconnect(hwnd, &entry, sel)) EndDialog(hwnd, IDOK);
            }
            break;
        }

        case IDCANCEL:
            EndDialog(hwnd, IDCANCEL);
            break;
        }
        return TRUE;
    }

    case WM_DESTROY:
        clear_key_fields(hwnd);
        g_selected_idx = -1;
        g_retry_saved_idx = -1;
        g_retry_saved_reason = 0;
        if (g_hImageList)
        {
            ImageList_Destroy(g_hImageList);
            g_hImageList = NULL;
        }
        break;
    }

    return FALSE;
}

void wlan_dialog_show(HWND parent)
{
    DialogBoxParamW(wlan_instance, MAKEINTRESOURCEW(IDD_WZCQCFG), parent, WlanSelectDlgProc, 0);
}
