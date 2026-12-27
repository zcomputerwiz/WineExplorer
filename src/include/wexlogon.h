/*
 * The dialogs of msgina.dll that belong to the logon: "Log On to Windows", whose caller is the Welcome screen
 * (logonui.exe), Windows Security and Change Password; and Winlogon's settings, which several programs read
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef __WEX_LOGON_H
#define __WEX_LOGON_H

#include <windows.h>

#define WEX_LOGON_NAME_MAX 256

/* Private winex11.drv ExtEscape codes and output struct (must match dlls/winex11.drv/x11drv.h). */
#define WEX_X11DRV_ESCAPE          6789
#define WEX_X11DRV_RESET_KBD_GROUP 4
#define WEX_X11DRV_GET_KBD_GROUP   5

typedef struct WEX_KBD_GROUP
{
    UINT count;   /* number of XKB layouts installed */
    UINT group;   /* active XKB group (0-based) */
    UINT lang;    /* LANGID of the active group's layout, or 0 if unknown */
} WEX_KBD_GROUP;

/* As on XP, msgina.dll owns the dialog and the caller does the logon (here logonui.exe, which speaks LightDM's greeter
 * protocol). OK calls logon(); a result of 0 means the logon has started and the dialog waits, disabled, for
 * WM_WEX_LOGON_RESULT. Another result fails the logon at once (ERROR_LOGON_FAILURE: XP's "Logon Message").
 * Shut Down... opens msgina's own shutdown dialog. */
typedef struct WEX_LOGON_DIALOG
{
    DWORD size;                       /* sizeof(WEX_LOGON_DIALOG) */
    WCHAR user[WEX_LOGON_NAME_MAX];   /* in: the User name box's text (the last user, as Winlogon's DefaultUserName) */
    void *context;
    DWORD (CALLBACK *logon)( void *context, HWND dialog, const WCHAR *user, const WCHAR *password );
} WEX_LOGON_DIALOG;

/* posted to the dialog by the caller: wparam 0, the session is starting (the caller ends the dialog with its process
 * or by WM_QUIT); otherwise a Win32 error, which shows XP's message for it and lets the user try again */
#define WM_WEX_LOGON_RESULT (WM_APP + 0x40)

/* IDOK when the session started, IDCANCEL for Cancel (back to the Welcome screen) */
typedef INT_PTR (__cdecl *WEX_LOGON_SHOW_DIALOG)( HWND owner, WEX_LOGON_DIALOG *params );
INT_PTR __cdecl logon_show_dialog( HWND owner, WEX_LOGON_DIALOG *params );

/* Ctrl+Alt+Delete in a session: Windows Security with the classic logon, Task Manager with the Welcome screen, as on XP */
void __cdecl security_attention( HWND owner );
/* Change Password for the user who is logged on, with the old password. IDOK when it was changed. */
INT_PTR __cdecl security_change_password( HWND owner );

/* ---- Winlogon's settings. User Accounts writes the first two ("Change the way users log on or off"). ---- */

#define WEX_WINLOGON_KEY L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon"

static inline DWORD wex_winlogon_dword( const WCHAR *name, DWORD def )
{
    DWORD value, size = sizeof(value);

    if (RegGetValueW( HKEY_LOCAL_MACHINE, WEX_WINLOGON_KEY, name, RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, NULL, &value, &size ))
        return def;
    return value;
}

/* LogonType 0: the classic logon in place of the Welcome screen */
static inline BOOL wex_classic_logon( void ) { return !wex_winlogon_dword( L"LogonType", 1 ); }
/* AllowMultipleTSSessions 0: Fast User Switching is off, Log Off Windows offers no Switch User */
static inline BOOL wex_user_switching( void ) { return wex_winlogon_dword( L"AllowMultipleTSSessions", 1 ) != 0; }

/* An account that XP's Welcome screen and User Accounts leave out. A REG_DWORD named after the account in
 * SpecialAccounts\UserList decides: 0 hides it, 1 shows it. Without one, the built-in Administrator (the account named
 * administrator, docs/SAFE_MODE_WORKORDER.md C4) shows only in Safe Mode, as on XP Professional. */
static inline BOOL wex_account_hidden( const char *name, BOOL safe_mode )
{
    WCHAR wname[64];
    DWORD value = 1, size = sizeof(value);

    if (MultiByteToWideChar( CP_UTF8, 0, name, -1, wname, sizeof(wname) / sizeof(WCHAR) ) &&
        !RegGetValueW( HKEY_LOCAL_MACHINE, WEX_WINLOGON_KEY L"\\SpecialAccounts\\UserList", wname,
                       RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, NULL, &value, &size ))
        return value == 0;
    return !safe_mode && !lstrcmpiA( name, "administrator" );
}

#endif /* __WEX_LOGON_H */
