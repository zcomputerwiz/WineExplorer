/*
 * Windows Security (Ctrl+Alt+Delete in a session) and Change Password
 *
 * The shell's Ctrl+Alt+Delete hotkey calls security_attention. As on XP, the classic logon (Winlogon's LogonType 0) gives
 * this dialog and the Welcome screen gives Task Manager. X11 and Wayland have no secure attention sequence, and a virtual
 * machine's window may keep the keys, so every function is reachable without the dialog too: Lock with Windows+L and in
 * Task Manager's Shut Down menu, Log Off and Shut Down in the Start menu, Task Manager in the taskbar's menu, Change
 * Password in User Accounts (nusrmgr.cpl, which calls security_change_password).
 *
 * Change Password asks for the old password: the user's own change goes through PAM with both (wexhost's
 * WexPasswordChange), unlike the reset that Computer Management and User Accounts do for other users.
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

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include <windows.h>
#include <shellapi.h>

#include "wine/debug.h"
#include "wexdlgtext.h"
#include "wexhost.h"
#include "wexlogon.h"
#include "wexpower.h"
#include "wexshellpolicy.h"
#include "msgina_private.h"
#include "resource.h"

WINE_DEFAULT_DEBUG_CHANNEL(msgina);

#define WM_SEC_FILL  (WM_APP + 1)

/* "COMPUTER\user" or "DOMAIN\user" */
static void user_name( WCHAR *name, DWORD size )
{
    WCHAR domain[256], user[256];
    DWORD len = ARRAY_SIZE(domain), got;

    got = GetEnvironmentVariableW( L"USERDOMAIN", domain, len );
    if ((!got || got >= len) && !GetComputerNameW( domain, &len )) domain[0] = 0;
    len = ARRAY_SIZE(user);
    if (!GetUserNameW( user, &len )) user[0] = 0;
    /* a domain account's Unix name carries its domain already */
    if (!domain[0] || wcschr( user, '\\' )) lstrcpynW( name, user, size );
    else swprintf( name, size, L"%s\\%s", domain, user );
}

/* ---- Change Password ---- */

struct passwords
{
    WCHAR old_password[WEX_PASSWORD_CHARS + 1], new_password[WEX_PASSWORD_CHARS + 1], confirm[WEX_PASSWORD_CHARS + 1];
    char  old8[WEX_PASSWORD_UTF8_MAX], new8[WEX_PASSWORD_UTF8_MAX];
};

/* the machine's minimum password length, the policy that netapi32 applies to the passwords an administrator sets */
static DWORD minimum_length( void )
{
    DWORD value, size = sizeof(value);

    if (RegGetValueW( HKEY_LOCAL_MACHINE, L"Software\\WineExplorer\\Elevation", L"MinPasswordLength",
                      RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, NULL, &value, &size )) return 0;
    return min( value, WEX_PASSWORD_CHARS );
}

static void password_message( HWND dlg, UINT icon, UINT id, ... )
{
    WCHAR title[64], format[400], text[800];
    va_list args;

    LoadStringW( msgina_instance, IDS_PWD_TITLE, title, ARRAY_SIZE(title) );
    LoadStringW( msgina_instance, id, format, ARRAY_SIZE(format) );
    va_start( args, id );
    vswprintf( text, ARRAY_SIZE(text), format, args );
    va_end( args );
    MessageBoxW( dlg, text, title, MB_OK | icon );
}

/* clears the boxes from id on, and goes to the first of them */
static void retype( HWND dlg, int id )
{
    int i;

    for (i = id; i <= IDC_PWD_CONFIRM; i++) SetDlgItemTextW( dlg, i, L"" );
    SendMessageW( dlg, WM_NEXTDLGCTL, (WPARAM)GetDlgItem( dlg, id ), TRUE );
}

static BOOL change_password( HWND dlg, struct passwords *p )
{
    WCHAR reason[256];
    char message[256];
    DWORD minimum = minimum_length();

    GetDlgItemTextW( dlg, IDC_PWD_OLD, p->old_password, ARRAY_SIZE(p->old_password) );
    GetDlgItemTextW( dlg, IDC_PWD_NEW, p->new_password, ARRAY_SIZE(p->new_password) );
    GetDlgItemTextW( dlg, IDC_PWD_CONFIRM, p->confirm, ARRAY_SIZE(p->confirm) );
    if (!p->old_password[0])
    {
        password_message( dlg, MB_ICONEXCLAMATION, IDS_PWD_WRONG );
        retype( dlg, IDC_PWD_OLD );
        return FALSE;
    }
    if (wcscmp( p->new_password, p->confirm ))
    {
        password_message( dlg, MB_ICONEXCLAMATION, IDS_PWD_MISMATCH );
        retype( dlg, IDC_PWD_NEW );
        return FALSE;
    }
    if (!p->new_password[0])
    {
        password_message( dlg, MB_ICONEXCLAMATION, IDS_PWD_EMPTY );
        retype( dlg, IDC_PWD_NEW );
        return FALSE;
    }
    if ((DWORD)lstrlenW( p->new_password ) < minimum)
    {
        password_message( dlg, MB_ICONEXCLAMATION, IDS_PWD_SHORT, minimum );
        retype( dlg, IDC_PWD_NEW );
        return FALSE;
    }
    /* one that is not valid Unicode is refused here: the logon screen would refuse it too */
    if (!wex_password_utf8( p->old_password, p->old8, sizeof(p->old8) ) ||
        !wex_password_utf8( p->new_password, p->new8, sizeof(p->new8) ))
    {
        password_message( dlg, MB_ICONERROR, IDS_PWD_REFUSED );
        retype( dlg, IDC_PWD_OLD );
        return FALSE;
    }
    switch (WexPasswordChange( dlg, p->old8, p->new8, message, sizeof(message) ))
    {
    case ERROR_SUCCESS:
        retype( dlg, IDC_PWD_OLD );
        password_message( dlg, MB_ICONINFORMATION, IDS_PWD_CHANGED );
        return TRUE;
    case ERROR_INVALID_PASSWORD:
        password_message( dlg, MB_ICONEXCLAMATION, IDS_PWD_WRONG );
        retype( dlg, IDC_PWD_OLD );
        return FALSE;
    case ERROR_PASSWORD_RESTRICTION:
        reason[0] = 0;
        MultiByteToWideChar( CP_UTF8, 0, message, -1, reason, ARRAY_SIZE(reason) );
        password_message( dlg, MB_ICONEXCLAMATION, reason[0] ? IDS_PWD_REFUSED_WHY : IDS_PWD_REFUSED, reason );
        retype( dlg, IDC_PWD_NEW );
        return FALSE;
    case ERROR_GEN_FAILURE:
        retype( dlg, IDC_PWD_OLD );
        password_message( dlg, MB_ICONWARNING, IDS_PWD_UNCERTAIN );
        return FALSE;
    default:
        password_message( dlg, MB_ICONERROR, IDS_PWD_NO_SERVICE );
        retype( dlg, IDC_PWD_OLD );
        return FALSE;
    }
}

static INT_PTR CALLBACK password_proc( HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam )
{
    WCHAR name[520];
    int i;

    switch (msg)
    {
    case WM_INITDIALOG:
        user_name( name, ARRAY_SIZE(name) );
        SetDlgItemTextW( dlg, IDC_PWD_USER, name );
        for (i = IDC_PWD_OLD; i <= IDC_PWD_CONFIRM; i++) SendDlgItemMessageW( dlg, i, EM_LIMITTEXT, WEX_PASSWORD_CHARS, 0 );
        SetFocus( GetDlgItem( dlg, IDC_PWD_OLD ) );
        return FALSE;

    case WM_DRAWITEM:
        if (wparam != IDC_LOGON_BANNER) break;
        logon_draw_banner( (const DRAWITEMSTRUCT *)lparam );
        return TRUE;

    case WM_COMMAND:
        if (LOWORD(wparam) == IDOK)
        {
            struct passwords p;
            BOOL changed;

            memset( &p, 0, sizeof(p) );
            changed = change_password( dlg, &p );
            SecureZeroMemory( &p, sizeof(p) );
            if (changed) EndDialog( dlg, IDOK );
            return TRUE;
        }
        if (LOWORD(wparam) == IDCANCEL)
        {
            retype( dlg, IDC_PWD_OLD );
            EndDialog( dlg, IDCANCEL );
            return TRUE;
        }
        break;
    }
    return FALSE;
}

INT_PTR __cdecl security_change_password( HWND owner )
{
    return DialogBoxParamW( msgina_instance, MAKEINTRESOURCEW( IDD_CHANGE_PASSWORD ), owner, password_proc, 0 );
}

/* ---- Windows Security ---- */

/* who is logged on since when, and what this system can do: asked for once the dialog is on the screen, because a system
 * service that does not answer must not keep it away */
static void fill_security( HWND dlg )
{
    WCHAR format[200], date[64], time[64], when[132], text[400];
    WEX_ACCOUNT account;
    DWORD can;

    if (!WexAccountGet( NULL, &account ))
    {
        /* a blank password cannot be changed here: passwd takes no blank old password, an administrator gives the first one */
        EnableWindow( GetDlgItem( dlg, IDC_SEC_PASSWORD ), !account.blank );
        if (account.logon_time)
        {
            ULONGLONG ticks = account.logon_time * 10 + 116444736000000000ull;   /* 1970 as a FILETIME */
            FILETIME ft = { (DWORD)ticks, (DWORD)(ticks >> 32) };
            SYSTEMTIME utc, local;

            if (FileTimeToSystemTime( &ft, &utc ) && SystemTimeToTzSpecificLocalTime( NULL, &utc, &local ) &&
                GetDateFormatW( LOCALE_USER_DEFAULT, DATE_SHORTDATE, &local, NULL, date, ARRAY_SIZE(date) ) &&
                GetTimeFormatW( LOCALE_USER_DEFAULT, 0, &local, NULL, time, ARRAY_SIZE(time) ))
            {
                LoadStringW( msgina_instance, IDS_SEC_SINCE, format, ARRAY_SIZE(format) );
                swprintf( when, ARRAY_SIZE(when), L"%s %s", date, time );
                swprintf( text, ARRAY_SIZE(text), format, when );
                SetDlgItemTextW( dlg, IDC_SEC_SINCE, text );
            }
        }
    }
    if (WexPowerCan( WEX_POWER_LOCK, &can ) || can == WEX_POWER_NO) EnableWindow( GetDlgItem( dlg, IDC_SEC_LOCK ), FALSE );
}

static INT_PTR CALLBACK security_proc( HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam )
{
    WCHAR name[520], format[200], text[720];

    switch (msg)
    {
    case WM_INITDIALOG:
        *(HWND *)lparam = dlg;
        user_name( name, ARRAY_SIZE(name) );
        LoadStringW( msgina_instance, IDS_SEC_USER, format, ARRAY_SIZE(format) );
        swprintf( text, ARRAY_SIZE(text), format, name );
        SetDlgItemTextW( dlg, IDC_SEC_USER, text );
        /* the Group Policy settings that take these commands off the Start menu take them away here too, as on XP */
        EnableWindow( GetDlgItem( dlg, IDC_SEC_LOGOFF ), !wex_shell_restricted( L"NoLogoff" ) );
        EnableWindow( GetDlgItem( dlg, IDC_SEC_SHUTDOWN ), !wex_shell_restricted( L"NoClose" ) );
        SetForegroundWindow( dlg );
        PostMessageW( dlg, WM_SEC_FILL, 0, 0 );
        return TRUE;

    case WM_SEC_FILL:
        UpdateWindow( dlg );
        fill_security( dlg );
        /* a button that is grayed while it has the focus leaves the dialog without one: no key works then, not even Esc */
        if (GetForegroundWindow() == dlg && !GetFocus())
            SendMessageW( dlg, WM_NEXTDLGCTL, (WPARAM)GetNextDlgTabItem( dlg, NULL, FALSE ), TRUE );
        return TRUE;

    case WM_DRAWITEM:
        if (wparam != IDC_LOGON_BANNER) break;
        logon_draw_banner( (const DRAWITEMSTRUCT *)lparam );
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_SEC_PASSWORD:
            security_change_password( dlg );   /* the dialog stays, as on XP */
            return TRUE;
        case IDC_SEC_LOCK: case IDC_SEC_LOGOFF: case IDC_SEC_SHUTDOWN: case IDC_SEC_TASKMGR: case IDCANCEL:
            EndDialog( dlg, LOWORD(wparam) );
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static void start_task_manager( void )
{
    ShellExecuteW( NULL, L"open", L"taskmgr.exe", NULL, NULL, SW_SHOWNORMAL );
}

void __cdecl security_attention( HWND owner )
{
    static HWND shown;   /* the shell calls from one thread */
    INT_PTR choice;

    if (shown)
    {
        SetForegroundWindow( GetLastActivePopup( shown ) );
        return;
    }
    if (!wex_classic_logon())
    {
        start_task_manager();
        return;
    }
    choice = DialogBoxParamW( msgina_instance, MAKEINTRESOURCEW( IDD_SECURITY ), owner, security_proc, (LPARAM)&shown );
    shown = NULL;
    TRACE( "choice %Id\n", choice );
    switch (choice)
    {
    case IDC_SEC_LOCK:     power_mgmt_execute_action( POWER_ACTION_LOCK ); break;
    case IDC_SEC_LOGOFF:   power_mgmt_show_logoff_dialog( owner ); break;
    case IDC_SEC_SHUTDOWN: power_mgmt_show_shutdown_dialog( owner ); break;
    case IDC_SEC_TASKMGR:  start_task_manager(); break;
    }
}
