/*
 * The "Checking your Internet connectivity" page of the first start: the state of the network, and the wireless networks to join
 *
 * The page runs before anybody has an account (as wexsetup): NetworkManager gets the password and keeps the connection for all users,
 * and nothing here writes the name of a network or its password to a log or a file. Everything that waits for NetworkManager is done
 * in a thread, so the wizard can always go on without a network ("Skip").
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#define WIN32_LEAN_AND_MEAN
#define _WIN32_IE 0x0501
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wexhost.h"
#include "wexdlgtext.h"
#include "resource.h"
#include "oobe_wifi.h"

#define MAX_NETWORKS   64
#define REFRESH_TIMER  1
#define REFRESH_MS     5000
#define WM_WIFI_LOOKED (WM_APP + 1)     /* lparam: struct look */
#define WM_WIFI_JOINED (WM_APP + 2)     /* lparam: struct join */
#define WM_WIFI_ON     (WM_APP + 3)     /* wparam: the error of "Turn On" */
#define ID_WIZNEXT     0x3024           /* the wizard's Next button */

/* what a look at the network found */
struct look
{
    HWND page;
    LONG number;                /* only the last one that was begun is shown */
    DWORD err, wifi, count;
    WEX_NET_STATUS status;
    WEX_WIFI_AP aps[MAX_NETWORKS];
};

/* a network to join, from the dialog to the thread and back. key is only here. */
struct join
{
    HWND page;
    char ssid[64], key[WEX_PASSWORD_UTF8_MAX];
    BOOL secured;
    DWORD flags;                /* WEX_WIFI_JOIN_* */
    BOOL other, again;          /* the name is typed; the password was wrong */
    DWORD err, reason;
};

static struct look *shown;      /* what the page shows; NULL before the first look */
static LONG looks;
static BOOL active, looking, joining, connected;
static WCHAR next_text[64];

static void free_join( struct join *join )
{
    if (!join) return;
    SecureZeroMemory( join, sizeof(*join) );
    free( join );
}

static BOOL note_connected;   /* the note says that the computer is connected */

static void set_note( HWND hwnd, const char *text )
{
    char old[512];

    note_connected = FALSE;
    wex_get_dlg_text( hwnd, IDC_WIFI_NOTE, old, sizeof(old) );
    if (strcmp( old, text )) wex_set_dlg_text( hwnd, IDC_WIFI_NOTE, text );
}

static DWORD WINAPI look_thread( void *arg )
{
    struct look *look = arg;

    look->err = WexNetGetStatus( &look->status );
    if (WexNetWifiState( &look->wifi )) look->wifi = WEX_WIFI_NONE;
    if (look->wifi == WEX_WIFI_READY && WexNetScanWifi( look->aps, MAX_NETWORKS, &look->count )) look->count = 0;
    if (!PostMessageW( look->page, WM_WIFI_LOOKED, 0, (LPARAM)look )) free( look );
    return 0;
}

/* one at a time, unless what an earlier one finds is out of date */
static void look_again( HWND hwnd, BOOL now )
{
    struct look *look;
    HANDLE thread;

    if ((looking && !now) || !(look = calloc( 1, sizeof(*look) ))) return;
    look->page = hwnd;
    look->number = ++looks;
    if (!(thread = CreateThread( NULL, 0, look_thread, look, 0, NULL ))) { free( look ); return; }
    CloseHandle( thread );
    looking = TRUE;
}

static DWORD WINAPI join_thread( void *arg )
{
    struct join *join = arg;

    join->err = WexNetJoinWifi( NULL, join->ssid, join->key, join->flags, &join->reason, NULL, 0 );
    SecureZeroMemory( join->key, sizeof(join->key) );
    if (!PostMessageW( join->page, WM_WIFI_JOINED, 0, (LPARAM)join )) free_join( join );
    return 0;
}

static DWORD WINAPI turn_on_thread( void *arg )
{
    WEX_NET_CONNECTION *list = calloc( 32, sizeof(*list) );
    DWORD count = 0, i, reason, err = ERROR_NOT_FOUND;

    if (list) WexNetList( list, 32, &count );
    for (i = 0; i < count; i++)
    {
        if (list[i].type != WEX_NET_WIFI) continue;
        err = WexNetAction( NULL, list[i].key, WEX_NET_ACTION_ENABLE, &reason, NULL, 0 );
        break;
    }
    free( list );
    PostMessageW( arg, WM_WIFI_ON, err, 0 );
    return 0;
}

static const char *strength_text( DWORD strength )
{
    if (strength >= 80) return "Excellent";
    if (strength >= 60) return "Very good";
    if (strength >= 40) return "Good";
    if (strength >= 20) return "Low";
    return "Very low";
}

static const char *security_text( const WEX_WIFI_AP *ap )
{
    return ap->secured ? ap->security : "Not secured";
}

/* why a network cannot be joined here */
static const char *not_possible( const WEX_WIFI_AP *ap )
{
    if (strstr( ap->security, "Enterprise" ))
        return "This network asks for a user name or a certificate. Setup cannot join it; do that after Setup, or choose another network.";
    if (!strcmp( ap->security, "WEP" ))
        return "This network uses WEP, which is not secure and which this computer does not support. Choose another network.";
    return NULL;
}

static const char *failure_text( DWORD err, DWORD reason )
{
    if (err == ERROR_ACCESS_DENIED || err == ERROR_CANCELLED) return "Setup is not allowed to change the network connections.";
    switch (reason & WEX_NET_FAIL_REASON_MASK)
    {
    case WEX_NET_FAIL_KEY:       return reason & WEX_NET_FAIL_UNSURE ? "The network did not accept the password, or the signal is too weak."
                                                                     : "The network did not accept the password.";
    case WEX_NET_FAIL_ADDRESS:   return "The network did not give this computer an address.";
    case WEX_NET_FAIL_TIMEOUT:   return "The network did not answer in time.";
    case WEX_NET_FAIL_NOT_FOUND: return "The network was not found. It may be too far away, or its name may be different.";
    default:                     return "The connection could not be made.";
    }
}

/* the text of a cell, set only when it is another one: the list does not flicker while it is refreshed */
static void set_cell( HWND list, int row, int column, const char *utf8 )
{
    WCHAR text[128], old[128] = L"";
    LVITEMW item = { 0 };

    if (!MultiByteToWideChar( CP_UTF8, 0, utf8, -1, text, ARRAYSIZE(text) )) return;
    item.iSubItem = column;
    item.pszText = old;
    item.cchTextMax = ARRAYSIZE(old);
    SendMessageW( list, LVM_GETITEMTEXTW, row, (LPARAM)&item );
    if (!wcscmp( text, old )) return;
    item.pszText = text;
    SendMessageW( list, LVM_SETITEMTEXTW, row, (LPARAM)&item );
}

static int selected_row( HWND hwnd )
{
    return SendDlgItemMessageW( hwnd, IDC_WIFI_LIST, LVM_GETNEXTITEM, -1, LVNI_SELECTED );
}

static int compare_networks( const void *a, const void *b )
{
    const WEX_WIFI_AP *left = a, *right = b;

    if (left->connected != right->connected) return left->connected ? -1 : 1;
    if (left->strength / 20 != right->strength / 20) return left->strength > right->strength ? -1 : 1;
    return strcmp( left->ssid, right->ssid );
}

static void update_buttons( HWND hwnd )
{
    int row = selected_row( hwnd );
    DWORD wifi = shown ? shown->wifi : WEX_WIFI_NONE;
    BOOL ready = wifi == WEX_WIFI_READY && !joining;

    EnableWindow( GetDlgItem( hwnd, IDC_WIFI_CONNECT ),
                  ready && row >= 0 && row < (int)shown->count && !shown->aps[row].connected );
    EnableWindow( GetDlgItem( hwnd, IDC_WIFI_OTHER ), ready );
    EnableWindow( GetDlgItem( hwnd, IDC_WIFI_REFRESH ), !joining );
    SetDlgItemTextW( hwnd, IDC_WIFI_REFRESH, wifi == WEX_WIFI_OFF ? L"&Turn On" : L"&Refresh" );
}

static void update_next( HWND hwnd )
{
    if (active) SetDlgItemTextW( GetParent( hwnd ), ID_WIZNEXT, connected ? next_text : L"&Skip >" );
}

static void show_list( HWND hwnd, const char *selected )
{
    HWND list = GetDlgItem( hwnd, IDC_WIFI_LIST );
    int rows = SendMessageW( list, LVM_GETITEMCOUNT, 0, 0 ), row = -1;
    LVITEMW item = { LVIF_TEXT };
    DWORD i;

    qsort( shown->aps, shown->count, sizeof(shown->aps[0]), compare_networks );
    while (rows > (int)shown->count) SendMessageW( list, LVM_DELETEITEM, --rows, 0 );
    for (i = 0; i < shown->count; i++)
    {
        const WEX_WIFI_AP *ap = &shown->aps[i];

        if ((int)i >= rows)
        {
            item.iItem = i;
            item.pszText = (WCHAR *)L"";
            SendMessageW( list, LVM_INSERTITEMW, 0, (LPARAM)&item );
        }
        set_cell( list, i, 0, ap->ssid );
        set_cell( list, i, 1, strength_text( ap->strength ) );
        set_cell( list, i, 2, ap->connected ? "Connected" : security_text( ap ) );
        if (!strcmp( ap->ssid, selected )) row = i;
    }
    if (row != selected_row( hwnd ))
    {
        item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageW( list, LVM_SETITEMSTATE, -1, (LPARAM)&item );
        item.state = LVIS_SELECTED | LVIS_FOCUSED;
        if (row >= 0) SendMessageW( list, LVM_SETITEMSTATE, row, (LPARAM)&item );
    }
}

static void show_look( HWND hwnd, struct look *look )
{
    int row = selected_row( hwnd );
    const WEX_NET_STATUS *status = &look->status;
    char selected[64] = "", text[384], old[384];

    if (shown && row >= 0 && row < (int)shown->count) strcpy( selected, shown->aps[row].ssid );
    free( shown );
    shown = look;
    connected = !look->err && status->connected;
    if (!connected && note_connected) set_note( hwnd, "" );

    if (look->err)
        strcpy( text, "Setup could not look at the network. Click Skip to go on without the Internet." );
    else if (connected && status->type == WEX_NET_WIFI && status->ssid[0])
        snprintf( text, sizeof(text), "Connected to the wireless network \"%s\".", status->ssid );
    else if (connected && status->type == WEX_NET_ETHERNET && status->ifname[0])
        snprintf( text, sizeof(text), "Connected via Ethernet (%s).", status->ifname );
    else if (connected)
        strcpy( text, "Network connection is active." );
    else switch (look->wifi)
    {
    case WEX_WIFI_READY:
        strcpy( text, "This computer is not connected to the Internet. Connect a network cable, or choose a wireless network and click Connect." );
        break;
    case WEX_WIFI_OFF:
        strcpy( text, "This computer is not connected to the Internet, and its wireless adapter is turned off. To use it, click Turn On." );
        break;
    case WEX_WIFI_SWITCH:
        strcpy( text, "This computer is not connected to the Internet. Its wireless adapter is turned off by a switch or a key on the computer; turn it on there." );
        break;
    case WEX_WIFI_NO_DRIVER:
        strcpy( text, "This computer is not connected to the Internet. It has a wireless adapter, but the driver or the firmware for it is not installed. Connect a network cable, or click Skip." );
        break;
    default:
        strcpy( text, status->present ? "This computer is not connected to the Internet, and it has no wireless adapter. Connect a network cable, or click Skip."
                                      : "No network adapter was found. Click Skip to go on without the Internet." );
        break;
    }
    wex_get_dlg_text( hwnd, IDC_NET_STATUS, old, sizeof(old) );
    if (strcmp( old, text )) wex_set_dlg_text( hwnd, IDC_NET_STATUS, text );
    show_list( hwnd, selected );
    update_buttons( hwnd );
    update_next( hwnd );
}

/* ---- the dialog for one network ---- */

/* a WPA key is 8 to 63 characters or 64 hexadecimal digits; WPA3 alone takes any length */
static BOOL valid_key( const char *key, BOOL sae )
{
    size_t len = strlen( key );

    if (sae) return len > 0;
    return (len >= 8 && len <= 63) || (len == 64 && strspn( key, "0123456789abcdefABCDEF" ) == 64);
}

static void enable_key( HWND hwnd, const struct join *join )
{
    BOOL secured = join->other ? SendDlgItemMessageW( hwnd, IDC_WIFI_SECURITY, CB_GETCURSEL, 0, 0 ) > 0 : TRUE;

    EnableWindow( GetDlgItem( hwnd, IDC_WIFI_KEY ), secured );
    EnableWindow( GetDlgItem( hwnd, IDC_WIFI_SHOW ), secured );
}

static BOOL read_join( HWND hwnd, struct join *join )
{
    int focus = 0;
    const WCHAR *error = NULL;

    if (join->other)
    {
        int security = SendDlgItemMessageW( hwnd, IDC_WIFI_SECURITY, CB_GETCURSEL, 0, 0 );

        join->secured = security > 0;
        join->flags = WEX_WIFI_JOIN_HIDDEN | (security == 2 ? WEX_WIFI_JOIN_SAE : 0);
        if (!wex_get_dlg_text( hwnd, IDC_WIFI_NAME, join->ssid, sizeof(join->ssid) ) || !join->ssid[0] || strlen( join->ssid ) > 32)
        {
            error = L"Type the name of the network as it is set in the network. It has 1 to 32 characters; letters outside A to Z count as more than one.";
            focus = IDC_WIFI_NAME;
        }
    }
    if (!error && join->secured && (!wex_get_dlg_text( hwnd, IDC_WIFI_KEY, join->key, sizeof(join->key) ) ||
                                    strlen( join->key ) > WEX_PASSWORD_CHARS || !valid_key( join->key, join->flags & WEX_WIFI_JOIN_SAE )))
    {
        error = L"The password of a wireless network has 8 to 63 characters, or 64 characters using only 0-9 and A-F.";
        if (join->flags & WEX_WIFI_JOIN_SAE) error = L"Type the password of the network.";
        focus = IDC_WIFI_KEY;
    }
    if (!error) return TRUE;
    SecureZeroMemory( join->key, sizeof(join->key) );
    MessageBoxW( hwnd, error, L"Wireless Network Connection", MB_OK | MB_ICONEXCLAMATION );
    SetFocus( GetDlgItem( hwnd, focus ) );
    return FALSE;
}

static INT_PTR CALLBACK wifi_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    static const WCHAR *const security[] = { L"None (open network)", L"WPA or WPA2 with a password", L"WPA3 with a password" };
    struct join *join = (struct join *)GetWindowLongPtrW( hwnd, DWLP_USER );
    unsigned int i;

    switch (msg)
    {
    case WM_INITDIALOG:
        join = (struct join *)lparam;
        SetWindowLongPtrW( hwnd, DWLP_USER, lparam );
        SetDlgItemTextW( hwnd, IDC_WIFI_INFO, join->again && (join->reason & WEX_NET_FAIL_UNSURE) ?
                         L"The network did not accept the password, or the signal is too weak. Check the password and type it again." :
                         join->again ?
                         L"The network did not accept the password. Check it and type it again; capital and small letters are different." :
                         join->other ? L"Type the name of the network, and choose how it is secured." :
                         L"This network needs a password. Type it and click Connect." );
        wex_set_dlg_text( hwnd, IDC_WIFI_NAME, join->ssid );
        SendDlgItemMessageW( hwnd, IDC_WIFI_NAME, EM_SETREADONLY, !join->other, 0 );
        SendDlgItemMessageW( hwnd, IDC_WIFI_NAME, EM_LIMITTEXT, 32, 0 );
        SendDlgItemMessageW( hwnd, IDC_WIFI_KEY, EM_LIMITTEXT, WEX_PASSWORD_CHARS, 0 );
        for (i = 0; i < ARRAYSIZE(security); i++) SendDlgItemMessageW( hwnd, IDC_WIFI_SECURITY, CB_ADDSTRING, 0, (LPARAM)security[i] );
        SendDlgItemMessageW( hwnd, IDC_WIFI_SECURITY, CB_SETCURSEL,
                             join->flags & WEX_WIFI_JOIN_SAE ? 2 : 1, 0 );
        EnableWindow( GetDlgItem( hwnd, IDC_WIFI_SECURITY ), join->other );
        enable_key( hwnd, join );
        SetFocus( GetDlgItem( hwnd, join->other && !join->again ? IDC_WIFI_NAME : IDC_WIFI_KEY ) );
        return FALSE;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_WIFI_SECURITY:
            if (HIWORD(wparam) == CBN_SELCHANGE) enable_key( hwnd, join );
            return TRUE;
        case IDC_WIFI_SHOW:
            SendDlgItemMessageW( hwnd, IDC_WIFI_KEY, EM_SETPASSWORDCHAR, IsDlgButtonChecked( hwnd, IDC_WIFI_SHOW ) ? 0 : '*', 0 );
            InvalidateRect( GetDlgItem( hwnd, IDC_WIFI_KEY ), NULL, TRUE );
            return TRUE;
        case IDOK:
            if (!read_join( hwnd, join )) return TRUE;
            /* fall through */
        case IDCANCEL:
            SetDlgItemTextW( hwnd, IDC_WIFI_KEY, L"" );
            EndDialog( hwnd, LOWORD(wparam) );
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* ---- the page ---- */

/* takes join; ask: the dialog first */
static void start_join( HWND hwnd, struct join *join, BOOL ask )
{
    HANDLE thread;
    char text[160];

    if (ask && DialogBoxParamW( GetModuleHandleW( NULL ), MAKEINTRESOURCEW(IDD_OOBE_WIFI), GetParent( hwnd ), wifi_proc,
                                (LPARAM)join ) != IDOK)
    {
        free_join( join );
        return;
    }
    snprintf( text, sizeof(text), "Connecting to \"%s\"...", join->ssid );
    join->page = hwnd;
    joining = TRUE;
    if ((thread = CreateThread( NULL, 0, join_thread, join, 0, NULL ))) CloseHandle( thread );
    else
    {
        joining = FALSE;
        strcpy( text, "The connection could not be made." );
        free_join( join );
    }
    set_note( hwnd, text );
    update_buttons( hwnd );
}

static void connect_selected( HWND hwnd )
{
    int row = selected_row( hwnd );
    const WEX_WIFI_AP *ap;
    struct join *join;
    const char *why;
    BOOL ask;

    if (joining || !shown || row < 0 || row >= (int)shown->count) return;
    ap = &shown->aps[row];
    if (ap->connected) return;
    if ((why = not_possible( ap )))
    {
        set_note( hwnd, why );
        return;
    }
    if (!(join = calloc( 1, sizeof(*join) ))) return;
    strcpy( join->ssid, ap->ssid );
    join->secured = ap->secured;
    if (ap->sae_only) join->flags = WEX_WIFI_JOIN_SAE;
    ask = ap->secured && !ap->saved;
    set_note( hwnd, "" );
    /* (the page goes on looking behind the question, and ap is gone with the next list) */
    if (!ap->secured && !ap->saved &&
        MessageBoxW( GetParent( hwnd ), L"This network is not secured: others may see what you send and receive over it. Do you want to connect to it?",
                     L"Wireless Network Connection", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 ) != IDYES)
    {
        free_join( join );
        return;
    }
    start_join( hwnd, join, ask );
}

static void joined( HWND hwnd, struct join *join )
{
    char text[256];

    joining = FALSE;
    if (!join->err)
    {
        snprintf( text, sizeof(text), "This computer is connected to \"%s\". All users can use this connection.", join->ssid );
        set_note( hwnd, text );
        note_connected = TRUE;
        LogOobe( "Wi-Fi: connected" );
        free_join( join );
        look_again( hwnd, TRUE );
        return;
    }
    snprintf( text, sizeof(text), "Wi-Fi: not connected (error %lu, reason %lu)", join->err, join->reason );
    LogOobe( text );
    snprintf( text, sizeof(text), "Could not connect to \"%s\". %s", join->ssid, failure_text( join->err, join->reason ) );
    set_note( hwnd, text );
    update_buttons( hwnd );
    /* a wrong password is asked for again, unless the user has gone on to another page */
    if (active && join->secured && (join->reason & WEX_NET_FAIL_REASON_MASK) == WEX_NET_FAIL_KEY)
    {
        join->again = TRUE;
        start_join( hwnd, join, TRUE );
    }
    else free_join( join );
    look_again( hwnd, TRUE );
}

static void init_page( HWND hwnd )
{
    static const struct { const WCHAR *name; int width; } columns[] = { { L"Network name", 42 }, { L"Signal", 21 }, { L"Security", 37 } };
    HWND list = GetDlgItem( hwnd, IDC_WIFI_LIST );
    LVCOLUMNW col = { LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM };
    RECT rect;
    int width;

    GetClientRect( list, &rect );
    width = rect.right - GetSystemMetrics( SM_CXVSCROLL );
    SendMessageW( list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT );
    for (col.iSubItem = 0; col.iSubItem < (int)ARRAYSIZE(columns); col.iSubItem++)
    {
        col.pszText = (WCHAR *)columns[col.iSubItem].name;
        col.cx = width * columns[col.iSubItem].width / 100;
        SendMessageW( list, LVM_INSERTCOLUMNW, col.iSubItem, (LPARAM)&col );
    }
    update_buttons( hwnd );
}

static void leave_page( HWND hwnd )
{
    KillTimer( hwnd, REFRESH_TIMER );
    if (active) SetDlgItemTextW( GetParent( hwnd ), ID_WIZNEXT, next_text );
    active = FALSE;
}

INT_PTR CALLBACK OobeConnectivityProc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    const NMHDR *hdr = (const NMHDR *)lparam;
    struct join *join;
    HANDLE thread;

    switch (msg)
    {
    case WM_INITDIALOG:
        init_page( hwnd );
        return TRUE;

    case WM_NOTIFY:
        if (hdr->idFrom == IDC_WIFI_LIST)
        {
            if (hdr->code == LVN_ITEMCHANGED) update_buttons( hwnd );
            else if (hdr->code == NM_DBLCLK) connect_selected( hwnd );
            return FALSE;
        }
        switch (hdr->code)
        {
        case PSN_SETACTIVE:
            SendMessageW( GetParent( hwnd ), PSM_SETWIZBUTTONS, 0, PSWIZB_BACK | PSWIZB_NEXT );
            if (!active) GetDlgItemTextW( GetParent( hwnd ), ID_WIZNEXT, next_text, ARRAYSIZE(next_text) );
            active = TRUE;
            update_next( hwnd );
            SetTimer( hwnd, REFRESH_TIMER, REFRESH_MS, NULL );
            look_again( hwnd, TRUE );
            return TRUE;
        case PSN_KILLACTIVE:
            leave_page( hwnd );
            return FALSE;
        }
        return FALSE;

    case WM_TIMER:
        /* not while the network is joined: a scan can take the radio away from it */
        if (wparam == REFRESH_TIMER && !joining) look_again( hwnd, FALSE );
        return TRUE;

    case WM_WIFI_LOOKED:
        if (((struct look *)lparam)->number != looks) free( (void *)lparam );
        else
        {
            looking = FALSE;
            show_look( hwnd, (struct look *)lparam );
        }
        return TRUE;

    case WM_WIFI_JOINED:
        joined( hwnd, (struct join *)lparam );
        return TRUE;

    case WM_WIFI_ON:
        joining = FALSE;
        set_note( hwnd, wparam ? "The wireless adapter could not be turned on." : "" );
        update_buttons( hwnd );
        look_again( hwnd, TRUE );
        return TRUE;

    case WM_COMMAND:
        if (HIWORD(wparam) != BN_CLICKED || joining) return FALSE;
        switch (LOWORD(wparam))
        {
        case IDC_WIFI_CONNECT:
            connect_selected( hwnd );
            return TRUE;
        case IDC_WIFI_OTHER:
            set_note( hwnd, "" );
            if (!(join = calloc( 1, sizeof(*join) ))) return TRUE;
            join->other = join->secured = TRUE;
            start_join( hwnd, join, TRUE );
            return TRUE;
        case IDC_WIFI_REFRESH:
            set_note( hwnd, "" );
            if (!shown || shown->wifi != WEX_WIFI_OFF)
            {
                look_again( hwnd, TRUE );
                return TRUE;
            }
            joining = TRUE;     /* the buttons wait for this one too */
            if ((thread = CreateThread( NULL, 0, turn_on_thread, hwnd, 0, NULL ))) CloseHandle( thread );
            else joining = FALSE;
            update_buttons( hwnd );
            return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}
