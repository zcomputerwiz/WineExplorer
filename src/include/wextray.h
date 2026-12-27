/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* An icon in the notification area that stays there: the shell's own icons (volume, power, updates, network) start with the
 * taskbar, and Shell_NotifyIcon fails when it is not there yet or does not answer. An icon counts as shown only when the taskbar
 * has taken it; until then it is tried again every two seconds, and once more when a new taskbar says that it is there.
 *
 * The window's procedure asks wex_tray_again about each message first and calls wex_tray_show when it says so: with what the icon
 * has, not after asking its service again, which may let the taskbar wait (every start of the shell comes with a "TaskbarCreated"). */
#ifndef __WEXTRAY_H
#define __WEXTRAY_H

#include <windows.h>
#include <shellapi.h>

#define WEX_TRAY_RETRY_MS 2000

struct wex_tray_icon
{
    NOTIFYICONDATAW nid;     /* hIcon and szTip are the caller's to set; hIcon stays the caller's */
    UINT_PTR        timer;   /* a timer of nid.hWnd for the retries */
    BOOL            wanted, added;   /* shown by us; taken by the taskbar */
};

static inline void wex_tray_init( struct wex_tray_icon *icon, HWND hwnd, UINT id, UINT message, UINT_PTR timer )
{
    memset( icon, 0, sizeof(*icon) );
    icon->nid.cbSize = sizeof(icon->nid);
    icon->nid.hWnd = hwnd;
    icon->nid.uID = id;
    icon->nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon->nid.uCallbackMessage = message;
    icon->timer = timer;
}

/* Shows the icon, or its new picture and tip. The other request follows a failed one: the taskbar can have lost an icon that we
 * have, and have one whose answer we did not get. */
static inline BOOL wex_tray_show( struct wex_tray_icon *icon )
{
    icon->wanted = TRUE;
    icon->added = Shell_NotifyIconW( icon->added ? NIM_MODIFY : NIM_ADD, &icon->nid ) ||
                  Shell_NotifyIconW( icon->added ? NIM_ADD : NIM_MODIFY, &icon->nid );
    if (icon->added) KillTimer( icon->nid.hWnd, icon->timer );
    else SetTimer( icon->nid.hWnd, icon->timer, WEX_TRAY_RETRY_MS, NULL );
    return icon->added;
}

/* the same with a balloon; TRUE when it was shown */
static inline BOOL wex_tray_balloon( struct wex_tray_icon *icon, const WCHAR *title, const WCHAR *text, DWORD flags )
{
    BOOL ret;

    icon->nid.uFlags |= NIF_INFO;
    icon->nid.dwInfoFlags = flags;
    icon->nid.uTimeout = 10000;
    lstrcpynW( icon->nid.szInfoTitle, title, ARRAYSIZE(icon->nid.szInfoTitle) );
    lstrcpynW( icon->nid.szInfo, text, ARRAYSIZE(icon->nid.szInfo) );
    ret = wex_tray_show( icon );
    icon->nid.uFlags &= ~NIF_INFO;
    return ret;
}

static inline void wex_tray_hide( struct wex_tray_icon *icon )
{
    KillTimer( icon->nid.hWnd, icon->timer );
    if (icon->added) Shell_NotifyIconW( NIM_DELETE, &icon->nid );
    icon->wanted = icon->added = FALSE;
}

/* TRUE when the icon has to be shown again: the time for another try, or a new taskbar */
static inline BOOL wex_tray_again( struct wex_tray_icon *icon, UINT msg, WPARAM wparam )
{
    static UINT created;

    if (!created) created = RegisterWindowMessageW( L"TaskbarCreated" );
    return icon->wanted && (msg == created || (msg == WM_TIMER && wparam == icon->timer));
}

#endif /* __WEXTRAY_H */
