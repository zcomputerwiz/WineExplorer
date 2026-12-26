/*
 * WineExplorer Desktop Environment - Network System Tray Notification Widget Implementation
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Implements the authentic Windows XP / Server 2003 system tray network monitor ("Connections Tray"),
 * providing animated signal strength for Wi-Fi, packet-level transmit/receive activity blinking for Ethernet,
 * rich connection tooltips, toggleable tray visibility matching Network Connection Properties,
 * double-click status dialog, and authentic right-click context menus.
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
#include <wexhost.h>

#include "wine/debug.h"
#include "resource.h"
#include "wexnet.h"
#include "nettray.h"

#include "module.h"
#include "wexres.h"
#include "netcon.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define WM_NETTRAY_NOTIFY  (WM_APP + 200)
/* WM_NETCON_CHANGED is WM_APP + 201 */
#define WM_NETTRAY_STATE   (WM_APP + 202)
#define IDT_NETTRAY_TIMER  101
#define LIMITED_DELAY      10000   /* a connection may be limited for a moment while it comes up */

#define IDM_NET_SWITCH           2001
#define IDM_NET_STATUS           2002
#define IDM_NET_REPAIR           2003
#define IDM_NET_VIEW_WIRELESS    2004
#define IDM_NET_OPEN_CONNECTIONS 2005
#define IDM_NET_PROPERTIES       2006

/* one icon for each connection, as on Windows XP; the id of the icon is its place here, counted from 1 */
struct tray_icon
{
    NETCON con;                 /* key empty: the place is free */
    BOOL shown;
    int picture;
    HICON icon;
    WCHAR tip[128];
    struct net_counters now, last;
    BOOL known;                 /* now could be read */
    BOOL counted;
    ULONGLONG limited_since;    /* 0: it is not limited */
    BOOL told;                  /* the balloon was shown */
};

static HWND g_hwnd_nettray = NULL;
static struct tray_icon g_icons[NETCON_MAX];

struct net_reading
{
    NETCON con;
    struct net_counters counters;
    BOOL counted;
};

/* The worker asks NetworkManager and reads the traffic: also /proc can wait, since Wine looks through its drives for the path. It
 * owns all it uses and keeps the module loaded, so the window can go without it when something does not answer. */
struct net_worker
{
    LONG refs;
    HANDLE stop, refresh, traffic;
    HWND window;
    HMODULE module;
    SRWLOCK lock;
    struct net_reading readings[NETCON_MAX];   /* with the lock */
    int count;
};

static struct net_worker *g_worker;
static HANDLE g_worker_thread;

static void release_worker(struct net_worker *worker)
{
    if (!worker || InterlockedDecrement(&worker->refs)) return;
    if (worker->stop) CloseHandle(worker->stop);
    if (worker->refresh) CloseHandle(worker->refresh);
    if (worker->traffic) CloseHandle(worker->traffic);
    free(worker);
}

static DWORD WINAPI net_worker_thread(void *arg)
{
    struct net_worker *worker = arg;
    HMODULE module = worker->module;
    HANDLE events[] = { worker->stop, worker->refresh, worker->traffic };
    NETCON *list = calloc(NETCON_MAX, sizeof(*list));
    struct net_reading *readings = calloc(NETCON_MAX, sizeof(*readings));
    int count = 0, i;
    DWORD event;

    while (list && readings)
    {
        event = WaitForMultipleObjects(ARRAY_SIZE(events), events, FALSE, INFINITE);
        if (event != WAIT_OBJECT_0 + 1 && event != WAIT_OBJECT_0 + 2) break;
        if (event == WAIT_OBJECT_0 + 1)
        {
            ResetEvent(worker->traffic);   /* read below as well */
            count = netcon_list(list, NETCON_MAX);
        }
        for (i = 0; i < count; i++)
        {
            readings[i].con = list[i];
            readings[i].counted = netcon_counters(&list[i], &readings[i].counters);
        }
        AcquireSRWLockExclusive(&worker->lock);
        memcpy(worker->readings, readings, count * sizeof(*readings));
        worker->count = count;
        ReleaseSRWLockExclusive(&worker->lock);
        /* the window can be gone by now, and its handle another window's */
        if (WaitForSingleObject(worker->stop, 0) == WAIT_OBJECT_0) break;
        PostMessageW(worker->window, WM_NETTRAY_STATE, 0, 0);
    }
    free(list);
    free(readings);
    release_worker(worker);
    FreeLibraryAndExitThread(module, 0);
}

static BOOL start_worker(HWND hwnd)
{
    struct net_worker *worker = calloc(1, sizeof(*worker));

    if (!worker) return FALSE;
    worker->refs = 1;
    worker->window = hwnd;
    InitializeSRWLock(&worker->lock);
    if ((worker->stop = CreateEventW(NULL, TRUE, FALSE, NULL)) && (worker->refresh = CreateEventW(NULL, FALSE, FALSE, NULL)) &&
        (worker->traffic = CreateEventW(NULL, FALSE, FALSE, NULL)) &&
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)net_worker_thread, &worker->module))
    {
        InterlockedIncrement(&worker->refs);
        if ((g_worker_thread = CreateThread(NULL, 0, net_worker_thread, worker, 0, NULL)))
        {
            g_worker = worker;
            return TRUE;
        }
        InterlockedDecrement(&worker->refs);
        FreeLibrary(worker->module);
    }
    release_worker(worker);
    return FALSE;
}

static void stop_worker(void)
{
    if (!g_worker) return;
    SetEvent(g_worker->stop);
    if (WaitForSingleObject(g_worker_thread, 2000)) WARN("the worker waits for an answer and is left behind\n");
    CloseHandle(g_worker_thread);
    g_worker_thread = NULL;
    release_worker(g_worker);
    g_worker = NULL;
}

static const WCHAR *get_signal_strength_str(int bars)
{
    switch (bars)
    {
    case 5: return L"Excellent";
    case 4: return L"Very Good";
    case 3: return L"Good";
    case 2: return L"Low";
    case 1: return L"Very Low";
    default: return L"No Signal";
    }
}

static void tray_message(DWORD message, struct tray_icon *icon, const WCHAR *balloon)
{
    NOTIFYICONDATAW nid = { sizeof(nid) };

    nid.hWnd = g_hwnd_nettray;
    nid.uID = icon - g_icons + 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_NETTRAY_NOTIFY;
    nid.hIcon = icon->icon;
    lstrcpynW(nid.szTip, icon->tip, ARRAY_SIZE(nid.szTip));
    if (balloon)
    {
        nid.uFlags |= NIF_INFO;
        nid.dwInfoFlags = NIIF_WARNING;
        lstrcpynW(nid.szInfoTitle, icon->con.name, ARRAY_SIZE(nid.szInfoTitle));
        lstrcpynW(nid.szInfo, balloon, ARRAY_SIZE(nid.szInfo));
    }
    Shell_NotifyIconW(message, &nid);
}

static void hide_icon(struct tray_icon *icon)
{
    if (icon->shown) tray_message(NIM_DELETE, icon, NULL);
    if (icon->icon) DestroyIcon(icon->icon);
    icon->icon = NULL;
    icon->shown = FALSE;
    icon->picture = 0;
    icon->counted = FALSE;
}

/* the lights of the two computers: packets sent and received since the last look */
static int activity_picture(struct tray_icon *icon)
{
    BOOL sent, received;

    if (!icon->known) return IDI_NET_BLANK;
    sent = icon->counted && icon->now.packets_sent > icon->last.packets_sent;
    received = icon->counted && icon->now.packets_received > icon->last.packets_received;
    icon->last = icon->now;
    icon->counted = TRUE;
    return sent && received ? IDI_NET_XMITRECV : sent ? IDI_NET_XMIT : received ? IDI_NET_RECV : IDI_NET_BLANK;
}

static void update_icon(struct tray_icon *icon)
{
    const NETCON *con = &icon->con;
    BOOL adapter = con->type == WEX_NET_ETHERNET || con->type == WEX_NET_WIFI, connected = con->state == WEX_NET_STATE_CONNECTED;
    BOOL notify = con->limited && netcon_get_option(con->key, NETCON_NOTIFY_LIMITED);
    int picture, bars = signal_to_bars(con->signal);
    WCHAR tip[300], speed[32];

    if (!con->limited)
    {
        icon->limited_since = 0;
        icon->told = FALSE;
    }
    else if (!icon->limited_since) icon->limited_since = GetTickCount64();

    /* as on Windows XP a disabled connection has no icon, and a limited one is shown when it is to be told of */
    if (con->state == WEX_NET_STATE_DISABLED ||
        (!notify && (!netcon_get_option(con->key, NETCON_SHOW_ICON) || (!adapter && !connected))))
    {
        hide_icon(icon);
        return;
    }

    if (con->limited || con->state == WEX_NET_STATE_UNPLUGGED || con->state == WEX_NET_STATE_DISCONNECTED) picture = IDI_NET_DISCONNECT;
    else if (con->type == WEX_NET_WIFI) picture = IDI_NET_SIG0 + bars;
    else if (connected) picture = activity_picture(icon);
    else picture = IDI_NET_BLANK;

    if (con->type == WEX_NET_WIFI && connected)
        swprintf(tip, ARRAY_SIZE(tip), L"%.40ls (%ls)\nSignal Strength: %ls\nStatus: %ls", con->name, con->ssid,
                 get_signal_strength_str(bars), netcon_status_text(con));
    else if (connected && con->speed_mbps)
    {
        netcon_speed_text(con->speed_mbps, speed);
        swprintf(tip, ARRAY_SIZE(tip), L"%.60ls\nSpeed: %ls\nStatus: %ls", con->name, speed, netcon_status_text(con));
    }
    else if (con->type == WEX_NET_WIFI && con->state == WEX_NET_STATE_DISCONNECTED)
        swprintf(tip, ARRAY_SIZE(tip), L"%.60ls\nNot connected. Click here to view the available networks.", con->name);
    else swprintf(tip, ARRAY_SIZE(tip), L"%.60ls\nStatus: %ls", con->name, netcon_status_text(con));
    tip[ARRAY_SIZE(icon->tip) - 1] = 0;

    if (!icon->shown || picture != icon->picture || wcscmp(tip, icon->tip))
    {
        HICON old = icon->icon;

        icon->icon = CopyIcon(LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(picture)));
        icon->picture = picture;
        lstrcpyW(icon->tip, tip);
        tray_message(icon->shown ? NIM_MODIFY : NIM_ADD, icon, NULL);
        icon->shown = TRUE;
        if (old) DestroyIcon(old);
    }
    if (notify && !icon->told && GetTickCount64() - icon->limited_since >= LIMITED_DELAY)
    {
        icon->told = TRUE;
        tray_message(NIM_MODIFY, icon, L"This connection has limited or no connectivity. You might not be able to reach the Internet or some network resources. For more information, click this message.");
    }
}

static void update_icons(HWND hwnd)
{
    BOOL follow = FALSE;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(g_icons); i++)
    {
        if (!g_icons[i].con.key[0]) continue;
        update_icon(&g_icons[i]);
        if (g_icons[i].shown && (g_icons[i].con.state == WEX_NET_STATE_CONNECTED || (g_icons[i].limited_since && !g_icons[i].told))) follow = TRUE;
    }
    /* This timer has the worker read traffic only; NetworkManager is not asked. */
    if (follow) SetTimer(hwnd, IDT_NETTRAY_TIMER, 2000, NULL);
    else KillTimer(hwnd, IDT_NETTRAY_TIMER);
}

/* the connections as the worker read them: each keeps its place */
static void take_snapshot(void)
{
    static struct net_reading readings[NETCON_MAX];   /* a copy: Shell_NotifyIcon must not run under the worker's lock */
    unsigned int i;
    int j, count;

    AcquireSRWLockShared(&g_worker->lock);
    count = g_worker->count;
    memcpy(readings, g_worker->readings, count * sizeof(*readings));
    ReleaseSRWLockShared(&g_worker->lock);
    for (i = 0; i < ARRAY_SIZE(g_icons); i++)
    {
        if (!g_icons[i].con.key[0]) continue;
        for (j = 0; j < count; j++) if (!wcscmp(readings[j].con.key, g_icons[i].con.key)) break;
        if (j < count) continue;
        hide_icon(&g_icons[i]);
        memset(&g_icons[i], 0, sizeof(g_icons[i]));
    }
    for (j = 0; j < count; j++)
    {
        const struct net_reading *reading = &readings[j];
        struct tray_icon *place = NULL;

        for (i = 0; i < ARRAY_SIZE(g_icons); i++)
        {
            if (!wcscmp(reading->con.key, g_icons[i].con.key)) break;
            if (!place && !g_icons[i].con.key[0]) place = &g_icons[i];
        }
        if (i < ARRAY_SIZE(g_icons)) place = &g_icons[i];
        if (!place) continue;
        place->con = reading->con;
        place->now = reading->counters;
        place->known = reading->counted;
    }
}

static struct tray_icon *find_icon(UINT id)
{
    if (id >= 1 && id <= ARRAY_SIZE(g_icons) && g_icons[id - 1].con.key[0]) return &g_icons[id - 1];
    return NULL;
}

static void show_menu(HWND hwnd, const NETCON *shown)
{
    NETCON con = *shown;   /* the icons can change while the menu is open */
    BOOL on = netcon_is_on(&con);
    HMENU menu = CreatePopupMenu();
    UINT command;
    POINT pt;

    AppendMenuW(menu, netcon_can_switch(&con) ? MF_STRING : MF_STRING | MF_GRAYED, IDM_NET_SWITCH,
                con.type == WEX_NET_VPN ? (on ? L"Disc&onnect" : L"C&onnect") : on ? L"&Disable" : L"&Enable");
    AppendMenuW(menu, MF_STRING, IDM_NET_STATUS, L"&Status");
    AppendMenuW(menu, con.managed && con.has_profile && con.state != WEX_NET_STATE_DISABLED ? MF_STRING : MF_STRING | MF_GRAYED,
                IDM_NET_REPAIR, L"Re&pair");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    if (con.type == WEX_NET_WIFI)
    {
        AppendMenuW(menu, MF_STRING, IDM_NET_VIEW_WIRELESS, L"&View Available Wireless Networks");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    }
    AppendMenuW(menu, MF_STRING, IDM_NET_OPEN_CONNECTIONS, L"&Open Network Connections");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_NET_PROPERTIES, L"P&roperties");
    SetMenuDefaultItem(menu, IDM_NET_STATUS, FALSE);

    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    command = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(menu);
    switch (command)
    {
    /* in a process of its own: it waits for polkit and NetworkManager, the shell does not */
    case IDM_NET_SWITCH:           netcon_open(NULL, on ? L"disable" : L"enable", con.key); break;
    case IDM_NET_STATUS:           netcon_open(NULL, L"status", con.key); break;
    case IDM_NET_REPAIR:           netcon_open(NULL, L"repair", con.key); break;
    case IDM_NET_PROPERTIES:       netcon_open(NULL, L"properties", con.key); break;
    case IDM_NET_VIEW_WIRELESS:    netcon_open(NULL, L"wireless", L""); break;
    case IDM_NET_OPEN_CONNECTIONS: ShellExecuteW(NULL, L"open", L"control.exe", L"ncpa.cpl", NULL, SW_SHOWNORMAL); break;
    }
}

static LRESULT CALLBACK NetTrayWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    unsigned int i;

    switch (msg)
    {
    case WM_CREATE:
    {
        net_backend_init();
        g_hwnd_nettray = hwnd;
        /* Subscribe after the worker is there. A change during its reading leaves the auto-reset
         * refresh event signaled for another pass. */
        if (!start_worker(hwnd) || WexHostSubscribe(hwnd, WM_NETCON_CHANGED, WEX_HOST_CHANGE_NETWORK))
        {
            stop_worker();
            g_hwnd_nettray = NULL;
            return -1;
        }
        SetEvent(g_worker->refresh);
        return 0;
    }

    /* NetworkManager told of a change, or a dialog changed a name or an option (netcon_changed) */
    case WM_NETCON_CHANGED:
        if (g_worker) SetEvent(g_worker->refresh);
        return 0;

    case WM_NETTRAY_STATE:
        if (!g_worker) return 0;
        take_snapshot();
        update_icons(hwnd);
        return 0;

    case WM_TIMER:
        if (wparam == IDT_NETTRAY_TIMER && g_worker) SetEvent(g_worker->traffic);   /* it posts WM_NETTRAY_STATE */
        return 0;

    case WM_NETTRAY_NOTIFY:
    {
        const struct tray_icon *icon = find_icon(wparam);

        if (!icon) return 0;
        switch (LOWORD(lparam))
        {
        case NIN_BALLOONUSERCLICK:
            netcon_open(NULL, L"status", icon->con.key);
            break;

        case WM_LBUTTONUP:
            /* Single click: wireless opens available networks list */
            if (icon->con.type == WEX_NET_WIFI) netcon_open(NULL, L"wireless", L"");
            break;

        case WM_LBUTTONDBLCLK:
            if (icon->con.type != WEX_NET_WIFI) netcon_open(NULL, L"status", icon->con.key);
            break;

        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            show_menu(hwnd, &icon->con);
            break;
        }
        return 0;
    }

    case WM_DESTROY:
        WexHostUnsubscribe(hwnd);
        stop_worker();
        KillTimer(hwnd, IDT_NETTRAY_TIMER);
        for (i = 0; i < ARRAY_SIZE(g_icons); i++) hide_icon(&g_icons[i]);
        memset(g_icons, 0, sizeof(g_icons));
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

BOOL nettray_init(HWND hwnd_tray)
{
    WNDCLASSEXW wc = {0};
    HINSTANCE hInst = netshell_module();

    if (g_hwnd_nettray) return TRUE;

    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = NetTrayWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = NETTRAY_CLASS_NAME;

    RegisterClassExW(&wc);

    g_hwnd_nettray = CreateWindowExW(0, NETTRAY_CLASS_NAME, L"Network Tray Window",
                                     WS_POPUP, 0, 0, 0, 0,
                                     NULL, NULL, hInst, NULL);

    TRACE("NetTray initialized with hwnd %p\n", g_hwnd_nettray);
    return (g_hwnd_nettray != NULL);
}

void nettray_shutdown(void)
{
    if (g_hwnd_nettray)
    {
        DestroyWindow(g_hwnd_nettray);
        g_hwnd_nettray = NULL;
        UnregisterClassW(NETTRAY_CLASS_NAME, netshell_module());
    }
}
