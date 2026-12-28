/*
 * User Accounts (nusrmgr.cpl): the applet and its window
 *
 * One window with a page at a time, as on XP: tasks are links, "Back" and "Home" lead back. A computer administrator sees the
 * list of accounts, a limited user the own account with its password and picture. The pages are made of ordinary controls
 * in a dialog that is only a frame, so Tab, Enter and Esc work as everywhere.
 *
 * Rights: a program that an administrator starts has a limited token here, so the first task that needs more opens the
 * window again through the elevation prompt, at that task (UserAccounts_RunDLL). The own picture and password need no
 * rights. The own password is changed with the old one (msgina's Change Password); another user's is a reset.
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
#include <string.h>

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <cpl.h>
#include <shellapi.h>
#include <lm.h>
#include <objbase.h>
#include <gdiplus.h>

#include "wine/debug.h"
#include "wexdlgtext.h"
#include "wexhost.h"
#include "wexlogon.h"
#include "wexres.h"
#include "wextheme.h"
#include "nusrmgr.h"
#include "resource.h"

WINE_DEFAULT_DEBUG_CHANNEL(nusrmgr);

#define WM_SHOW_PAGE  (WM_APP + 1)    /* wparam: the page. Posted: the control that asks for it is destroyed with its page */
#define LEFT          20              /* the pages' left edge, width and first line, in dialog units */
#define WIDTH         380
#define TOP           50
#define SAVED_PICTURE 96              /* the size of the picture that is kept */

/* also the first argument of UserAccounts_RunDLL */
enum page
{
    PAGE_HOME, PAGE_PICK, PAGE_ACCOUNT, PAGE_NAME, PAGE_PASSWORD, PAGE_NO_PASSWORD, PAGE_PICTURE, PAGE_TYPE, PAGE_DELETE,
    PAGE_DELETE_SURE, PAGE_NEW_NAME, PAGE_NEW_TYPE, PAGE_NEW_PASSWORD, PAGE_LOGON, PAGE_COUNT
};

HINSTANCE nusrmgr_instance;

static struct
{
    HWND dlg;
    enum page page;
    struct account *accounts;
    unsigned int count, current;      /* current: the account that is changed */
    BOOL admin;                       /* the user is a computer administrator */
    HFONT font, bold, heading, underlined;
    HWND hot;                         /* the link under the pointer */
    HIMAGELIST images;                /* of the page's list */
    BOOL delete_files;
    BOOL logon_typed;                 /* the new account's logon name no longer follows its full name */
    WCHAR new_full[FULL_NAME_MAX + 1], new_logon[LOGON_NAME_MAX + 1], browsed[MAX_PATH];
    BOOL new_admin;
    BOOL busy;                        /* the own password is being removed: the wait cursor over all of the window */
} ua;

const WCHAR *get_string( UINT id )
{
    static WCHAR buffer[8][600];
    static unsigned int next;
    WCHAR *text = buffer[next++ % ARRAY_SIZE(buffer)];

    if (!LoadStringW( nusrmgr_instance, id, text, ARRAY_SIZE(buffer[0]) )) text[0] = 0;
    return text;
}

static struct account *current( void )
{
    return &ua.accounts[ua.current];
}

static unsigned int own_index( void )
{
    unsigned int i;

    for (i = 0; i < ua.count; i++) if (ua.accounts[i].own) return i;
    return 0;
}

static void message( UINT icon, UINT id, ... )
{
    WCHAR text[1200];
    va_list args;

    va_start( args, id );
    vswprintf( text, ARRAY_SIZE(text), get_string( id ), args );
    va_end( args );
    MessageBoxW( ua.dlg, text, get_string( IDS_CPL_NAME ), MB_OK | icon );
}

static void go( enum page page )
{
    PostMessageW( ua.dlg, WM_SHOW_PAGE, page, 0 );
}

/* reads the accounts again; the account stays the current one when it is still there, else the own one is: ask is_current() before a page
 * goes on with it */
static DWORD reload( const WCHAR *name )
{
    struct account *accounts;
    unsigned int count, i;
    WCHAR keep[64];
    DWORD err;

    lstrcpynW( keep, name ? name : L"", ARRAY_SIZE(keep) );
    if ((err = accounts_load( &accounts, &count ))) return err;
    accounts_free( ua.accounts, ua.count );
    ua.accounts = accounts;
    ua.count = count;
    ua.current = own_index();
    ua.admin = current()->admin;
    for (i = 0; i < count; i++) if (!lstrcmpiW( accounts[i].name, keep )) ua.current = i;
    return ERROR_SUCCESS;
}

static BOOL is_current( const WCHAR *name )
{
    return !lstrcmpiW( current()->name, name );
}

/* the end of a change: the message for an error, the page to go on with when it was made */
static void finish( DWORD err, enum page page )
{
    WCHAR name[64];

    SetCursor( LoadCursorW( NULL, (const WCHAR *)IDC_ARROW ) );
    /* the password prompt or the elevation prompt was left with Cancel: nothing to say */
    if (err && err != ERROR_CANCELLED) message( MB_ICONERROR, IDS_MSG_FAILED, account_error_text( err ) );
    lstrcpyW( name, current()->name );
    reload( name );
    /* Somebody else has deleted the account, or it could not be read: the current one is another now. The page still shows the name of the
     * first, and what is typed there would be done to the other, a new password for example. */
    if (!is_current( name )) go( PAGE_HOME );
    else if (!err) go( page );
}

static void wait_cursor( void )
{
    SetCursor( LoadCursorW( NULL, (const WCHAR *)IDC_WAIT ) );
}

/* Explorer reads the user's name and picture again for the Start menu */
static void tell_shell( void )
{
    if (current()->own)
        SendMessageTimeoutW( HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"UserAccount", SMTO_ABORTIFHUNG, 1000, NULL );
}

/* ---- rights ---- */

/* what a change of the page needs. Pictures go through polkit, which asks by itself when it is another user's. */
static BOOL needs_rights( enum page page )
{
    return page != PAGE_HOME && page != PAGE_PICK && page != PAGE_ACCOUNT && page != PAGE_PICTURE;
}

/* a page that changes something: opened here with the rights for it, else in a new window through the elevation prompt */
static void start_task( enum page page )
{
    WCHAR program[MAX_PATH], arguments[MAX_PATH + 128];
    UINT len;

    if (!needs_rights( page ) || accounts_have_rights())
    {
        go( page );
        return;
    }
    /* the program of the system folder, not whatever the current directory has under that name */
    len = GetSystemDirectoryW( program, ARRAY_SIZE(program) - 16 );
    if (!len || len >= ARRAY_SIZE(program) - 16) return;
    swprintf( arguments, ARRAY_SIZE(arguments), L"\"%s\\nusrmgr.cpl\",UserAccounts_RunDLL %u %s", program, page, current()->name );
    lstrcpyW( program + len, L"\\rundll32.exe" );
    if ((INT_PTR)ShellExecuteW( ua.dlg, L"runas", program, arguments, NULL, SW_SHOWNORMAL ) > 32) EndDialog( ua.dlg, 0 );
}

/* ---- the pieces of a page; positions in dialog units ---- */

static HWND add( const WCHAR *class, const WCHAR *text, DWORD style, DWORD ex_style, int id, int x, int y, int w, int h )
{
    RECT rc = { x, y, x + w, y + h };
    HWND hwnd;

    MapDialogRect( ua.dlg, &rc );
    hwnd = CreateWindowExW( ex_style, class, text, WS_CHILD | WS_VISIBLE | style, rc.left, rc.top, rc.right - rc.left,
                            rc.bottom - rc.top, ua.dlg, (HMENU)(INT_PTR)id, nusrmgr_instance, NULL );
    SendMessageW( hwnd, WM_SETFONT, (WPARAM)ua.font, FALSE );
    return hwnd;
}

static HWND add_text( int x, int y, int w, int lines, HFONT font, UINT id, ... )
{
    WCHAR text[1200];
    va_list args;
    HWND hwnd;

    va_start( args, id );
    vswprintf( text, ARRAY_SIZE(text), get_string( id ), args );
    va_end( args );
    /* a heading is one line, however long the account's name is */
    hwnd = add( L"Static", text, SS_NOPREFIX | (font == ua.heading ? SS_ENDELLIPSIS : 0), 0, -1, x, y, w, lines * 8 + 1 );
    if (font) SendMessageW( hwnd, WM_SETFONT, (WPARAM)font, FALSE );
    return hwnd;
}

/* the page's heading; the text may have the current account's name in it */
static void add_heading( UINT id )
{
    add_text( LEFT, TOP, WIDTH, 2, ua.heading, id, current()->display );
}

static HWND add_link( int id, UINT text, int x, int y, int w )
{
    return add( L"Button", get_string( text ), BS_OWNERDRAW | WS_TABSTOP, 0, id, x, y, w, 12 );
}

static HWND add_edit( int id, DWORD style, int limit, int y )
{
    HWND hwnd = add( L"Edit", L"", ES_AUTOHSCROLL | WS_TABSTOP | style, WS_EX_CLIENTEDGE, id, LEFT, y, 200, 13 );

    SendMessageW( hwnd, EM_LIMITTEXT, limit, 0 );
    return hwnd;
}

/* the page's own button (Enter) and Cancel */
static void add_buttons( UINT ok_text )
{
    if (ok_text)
        add( L"Button", get_string( ok_text ), BS_DEFPUSHBUTTON | WS_TABSTOP, 0, IDOK, 420 - 20 - 60 - 6 - 100, 266, 100, 14 );
    add( L"Button", get_string( IDS_CANCEL ), BS_PUSHBUTTON | WS_TABSTOP, 0, IDCANCEL, 420 - 20 - 60, 266, 60, 14 );
}

/* the account's picture, name, type and whether it has a password, at the right of the page */
static void add_account( int x, int y )
{
    const struct account *account = current();
    int next = y + 11;

    add( L"Static", L"", SS_OWNERDRAW, 0, IDC_PICTURE, x, y, 34, 32 );
    SendMessageW( add( L"Static", account->display, SS_NOPREFIX | SS_ENDELLIPSIS, 0, -1, x + 40, y, 100, 9 ), WM_SETFONT,
                  (WPARAM)ua.bold, FALSE );
    add_text( x + 40, next, 100, 1, NULL, account->admin ? IDS_ADMIN : IDS_LIMITED );
    if (!account->blank) add_text( x + 40, next += 10, 100, 1, NULL, IDS_PROTECTED );
    if (lstrcmpW( account->display, account->name )) add_text( x + 40, next + 10, 100, 1, NULL, IDS_LOGON_NAME_IS, account->name );
}

static void new_images( int size )
{
    ua.images = ImageList_Create( size, size, ILC_COLOR32, 8, 8 );
}

static void insert_item( HWND list, int index, HBITMAP picture, const WCHAR *text, const WCHAR *second, LPARAM data )
{
    LVITEMW item = {0};

    item.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
    item.iItem = index;
    item.pszText = (WCHAR *)text;
    item.iImage = ImageList_Add( ua.images, picture, NULL );
    item.lParam = data;
    SendMessageW( list, LVM_INSERTITEMW, 0, (LPARAM)&item );
    if (!second) return;
    item.mask = LVIF_TEXT;
    item.iSubItem = 1;
    item.pszText = (WCHAR *)second;
    SendMessageW( list, LVM_SETITEMW, 0, (LPARAM)&item );
}

/* the data of the selected item, -1 for none */
static LPARAM selected_data( HWND list )
{
    LVITEMW item = {0};

    item.mask = LVIF_PARAM;
    item.iItem = (int)SendMessageW( list, LVM_GETNEXTITEM, -1, LVNI_SELECTED );
    if (item.iItem < 0 || !SendMessageW( list, LVM_GETITEMW, 0, (LPARAM)&item )) return -1;
    return item.lParam;
}

static void add_account_list( int y, int h )
{
    /* the image list is this file's to free */
    HWND list = add( WC_LISTVIEWW, L"", LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL | LVS_SHOWSELALWAYS |
                     LVS_SHAREIMAGELISTS | WS_TABSTOP, WS_EX_CLIENTEDGE, IDC_LIST, LEFT, y, WIDTH, h );
    LVCOLUMNW column = { LVCF_WIDTH | LVCF_SUBITEM };
    WCHAR second[160];
    unsigned int i;
    RECT rc;

    new_images( PICTURE_SIZE );
    SendMessageW( list, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)ua.images );
    SendMessageW( list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT );
    GetClientRect( list, &rc );
    rc.right -= GetSystemMetrics( SM_CXVSCROLL );
    for (i = 0; i < 2; i++)
    {
        column.cx = rc.right / 2;
        column.iSubItem = i;
        SendMessageW( list, LVM_INSERTCOLUMNW, i, (LPARAM)&column );
    }
    for (i = 0; i < ua.count; i++)
    {
        lstrcpyW( second, get_string( ua.accounts[i].admin ? IDS_ADMIN : IDS_LIMITED ) );
        if (!ua.accounts[i].blank)
        {
            lstrcatW( second, L", " );
            lstrcatW( second, get_string( IDS_PROTECTED ) );
        }
        insert_item( list, i, ua.accounts[i].picture, ua.accounts[i].display, second, i );
    }
}

/* ---- the pages ---- */

static void build_account( void )
{
    const struct account *account = current();
    UINT own = account->own ? IDS_OWN : 0;
    int y = TOP + 24;
    HWND link;

    add_heading( account->own ? IDS_PICK_TASK : IDS_WHAT_CHANGE );
    if (ua.admin)
    {
        add_link( IDC_ACC_NAME, IDS_ACC_NAME + own, LEFT, y, 200 );
        y += 17;
    }
    link = add_link( IDC_ACC_PASSWORD, (account->blank ? IDS_ACC_CREATE_PASSWORD : IDS_ACC_PASSWORD) + own, LEFT, y, 200 );
    y += 17;
    if (account->blank && !ua.admin)
    {
        /* passwd takes no blank old password, and a reset is an administrator's (docs/LOCAL_USERS_DESIGN.md) */
        EnableWindow( link, FALSE );
        add_text( LEFT + 14, y - 3, 200, 2, NULL, IDS_BLANK_LIMITED );
        y += 20;
    }
    if (!account->blank && ua.admin)
    {
        add_link( IDC_ACC_NO_PASSWORD, IDS_ACC_NO_PASSWORD + own, LEFT, y, 200 );
        y += 17;
    }
    add_link( IDC_ACC_PICTURE, IDS_ACC_PICTURE + own, LEFT, y, 200 );
    y += 17;
    if (ua.admin)
    {
        add_link( IDC_ACC_TYPE, IDS_ACC_TYPE + own, LEFT, y, 200 );
        y += 17;
        /* nobody deletes the own account, as on XP */
        if (!account->own) add_link( IDC_ACC_DELETE, IDS_ACC_DELETE, LEFT, y, 200 );
    }
    add_account( 250, TOP + 24 );
}

static void build_password( void )
{
    const struct account *account = current();
    int y = TOP + 24;

    if (ua.page == PAGE_NEW_PASSWORD) add_heading( IDS_PW_HEAD_NEW );
    else if (account->own) add_heading( IDS_PW_HEAD_OWN );
    else add_heading( account->blank ? IDS_PW_HEAD_CREATE : IDS_PW_HEAD );
    if (ua.page == PAGE_PASSWORD && !account->blank)
    {
        add_text( LEFT, y, WIDTH, 4, NULL, IDS_PW_RESET_WARN );
        y += 40;
    }
    add_text( LEFT, y, WIDTH, 1, NULL, IDS_PW_ASK );
    add_edit( IDC_EDIT_PASSWORD, ES_PASSWORD, WEX_PASSWORD_CHARS, y + 11 );
    add_text( LEFT, y + 30, WIDTH, 1, NULL, IDS_PW_ASK_AGAIN );
    add_edit( IDC_EDIT_CONFIRM, ES_PASSWORD, WEX_PASSWORD_CHARS, y + 41 );
    add_text( LEFT, y + 60, WIDTH, 2, NULL, IDS_PW_NOTE );
    if (ua.page == PAGE_NEW_PASSWORD) add_buttons( IDS_NEW_BUTTON );
    else add_buttons( account->blank ? IDS_PW_BUTTON_CREATE : IDS_PW_BUTTON );
}

static void build_picture( void )
{
    HWND list;
    HBITMAP picture;
    unsigned int i;

    add_heading( current()->own ? IDS_PIC_HEAD_OWN : IDS_PIC_HEAD );
    add_text( LEFT, TOP + 18, WIDTH, 1, NULL, IDS_PIC_NOTE );
    list = add( WC_LISTVIEWW, L"", LVS_ICON | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_AUTOARRANGE | LVS_SHAREIMAGELISTS | WS_TABSTOP,
                WS_EX_CLIENTEDGE, IDC_LIST, LEFT, TOP + 32, WIDTH, 150 );
    new_images( PICTURE_SIZE );
    SendMessageW( list, LVM_SETIMAGELIST, LVSIL_NORMAL, (LPARAM)ua.images );
    for (i = 0; i < picture_default_count(); i++)
    {
        if (!(picture = picture_default( i, PICTURE_SIZE ))) continue;
        insert_item( list, i, picture, L"", NULL, i );
        DeleteObject( picture );
    }
    add( L"Button", get_string( IDS_PIC_BROWSE ), BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_BROWSE, LEFT, 266, 110, 14 );
    add_buttons( IDS_PIC_BUTTON );
    EnableWindow( GetDlgItem( ua.dlg, IDOK ), FALSE );   /* until one is chosen */
}

/* the only administrator among the accounts shown here. The hidden built-in Administrator does not count, as on XP; the
 * accounts helper has its own rule and the last word. */
static BOOL is_only_admin( const struct account *account )
{
    unsigned int i, admins = 0;

    for (i = 0; i < ua.count; i++) admins += ua.accounts[i].admin;
    return account->admin && admins < 2;
}

static void build_type( void )
{
    BOOL new_account = ua.page == PAGE_NEW_TYPE, admin = new_account ? ua.new_admin : current()->admin;
    int y = TOP + 24;

    if (new_account) add_heading( IDS_TYPE_HEAD_NEW );
    else add_heading( current()->own ? IDS_TYPE_HEAD_OWN : IDS_TYPE_HEAD );
    add( L"Button", get_string( IDS_ADMIN ), BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 0, IDC_TYPE_ADMIN, LEFT, y, 200, 10 );
    add( L"Button", get_string( IDS_LIMITED ), BS_AUTORADIOBUTTON, 0, IDC_TYPE_LIMITED, LEFT, y + 40, 200, 10 );
    add_text( LEFT + 12, y + 12, WIDTH - 12, 3, NULL, IDS_TYPE_ADMIN_TEXT );
    add_text( LEFT + 12, y + 52, WIDTH - 12, 3, NULL, IDS_TYPE_LIMITED_TEXT );
    CheckRadioButton( ua.dlg, IDC_TYPE_ADMIN, IDC_TYPE_LIMITED, admin ? IDC_TYPE_ADMIN : IDC_TYPE_LIMITED );
    if (!new_account && is_only_admin( current() ))
    {
        EnableWindow( GetDlgItem( ua.dlg, IDC_TYPE_LIMITED ), FALSE );
        add_text( LEFT, y + 86, WIDTH, 2, NULL, IDS_TYPE_ONLY_ADMIN );
    }
    add_buttons( new_account ? IDS_NEW_BUTTON : IDS_TYPE_BUTTON );
}

static void build_delete( void )
{
    const struct account *account = current();

    if (ua.page == PAGE_DELETE_SURE)
    {
        add_heading( IDS_DEL_SURE_HEAD );
        add_text( LEFT, TOP + 24, WIDTH, 2, NULL, ua.delete_files ? IDS_DEL_SURE_FILES : IDS_DEL_SURE_KEEP );
        add_buttons( IDS_DEL_BUTTON );
        return;
    }
    if (account->logged_on)
    {
        add_heading( IDS_DEL_SURE_HEAD );
        add_text( LEFT, TOP + 24, WIDTH, 2, NULL, IDS_DEL_LOGGED_ON, account->display );
        add_buttons( 0 );
        return;
    }
    add_heading( IDS_DEL_HEAD );
    add_text( LEFT, TOP + 24, WIDTH, 5, NULL, IDS_DEL_TEXT, account->name );
    add( L"Button", get_string( IDS_DEL_KEEP ), BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_KEEP_FILES, 194, 266, 70, 14 );
    add( L"Button", get_string( IDS_DEL_FILES ), BS_PUSHBUTTON | WS_TABSTOP, 0, IDC_DELETE_FILES, 268, 266, 68, 14 );
    add_buttons( 0 );
}

static void build_new_name( void )
{
    HWND full, logon;

    add_heading( IDS_NEW_HEAD );
    add_text( LEFT, TOP + 24, WIDTH, 1, NULL, IDS_NEW_ASK );
    full = add_edit( IDC_EDIT_NAME, 0, FULL_NAME_MAX, TOP + 35 );
    add_text( LEFT, TOP + 52, WIDTH, 1, NULL, IDS_NEW_NOTE );
    add_text( LEFT, TOP + 74, WIDTH, 1, NULL, IDS_NEW_LOGON );
    logon = add_edit( IDC_EDIT_LOGON, ES_LOWERCASE, LOGON_NAME_MAX, TOP + 85 );
    add_text( LEFT, TOP + 102, WIDTH, 3, NULL, IDS_NEW_LOGON_NOTE );
    SetWindowTextW( full, ua.new_full );
    if (ua.new_logon[0]) SetWindowTextW( logon, ua.new_logon );
    add_buttons( IDS_NEXT );
}

static void build_logon( void )
{
    BOOL welcome = !wex_classic_logon();

    add_heading( IDS_LOGON_HEAD );
    add( L"Button", get_string( IDS_LOGON_WELCOME ), BS_AUTOCHECKBOX | WS_TABSTOP, 0, IDC_WELCOME, LEFT, TOP + 24, WIDTH, 10 );
    add_text( LEFT + 12, TOP + 36, WIDTH - 12, 4, NULL, IDS_LOGON_WELCOME_TEXT );
    add( L"Button", get_string( IDS_LOGON_SWITCHING ), BS_AUTOCHECKBOX | WS_TABSTOP, 0, IDC_SWITCHING, LEFT, TOP + 80, WIDTH, 10 );
    add_text( LEFT + 12, TOP + 92, WIDTH - 12, 2, NULL, IDS_LOGON_SWITCH_TEXT );
    CheckDlgButton( ua.dlg, IDC_WELCOME, welcome );
    CheckDlgButton( ua.dlg, IDC_SWITCHING, welcome && wex_user_switching() );
    EnableWindow( GetDlgItem( ua.dlg, IDC_SWITCHING ), welcome );   /* it needs the Welcome screen, as on XP */
    add_buttons( IDS_LOGON_BUTTON );
}

static void show_page( enum page page )
{
    HWND child, next, first;
    BOOL visible = IsWindowVisible( ua.dlg );

    /* a limited user has the own account and nothing else */
    if (!ua.admin)
    {
        ua.current = own_index();
        if (page != PAGE_PICTURE) page = PAGE_ACCOUNT;
    }
    if (current()->own && (page == PAGE_DELETE || page == PAGE_DELETE_SURE)) page = PAGE_ACCOUNT;
    if (current()->blank && page == PAGE_NO_PASSWORD) page = PAGE_ACCOUNT;
    /* the own password is changed with the old one, never reset */
    if (current()->own && !current()->blank && page == PAGE_PASSWORD) page = PAGE_ACCOUNT;

    /* WM_SETREDRAW would show the window that is not on the screen yet */
    if (visible) SendMessageW( ua.dlg, WM_SETREDRAW, FALSE, 0 );
    for (child = GetWindow( ua.dlg, GW_CHILD ); child; child = next)
    {
        next = GetWindow( child, GW_HWNDNEXT );
        if (GetDlgCtrlID( child ) != IDC_BAND) DestroyWindow( child );
    }
    if (ua.images) ImageList_Destroy( ua.images );
    ua.images = NULL;
    ua.hot = NULL;
    ua.page = page;
    switch (page)
    {
    case PAGE_HOME:
        add_heading( IDS_PICK_TASK );
        add_link( IDC_TASK_CHANGE, IDS_TASK_CHANGE, LEFT, TOP + 20, 200 );
        add_link( IDC_TASK_CREATE, IDS_TASK_CREATE, LEFT, TOP + 35, 200 );
        add_link( IDC_TASK_LOGON, IDS_TASK_LOGON, LEFT, TOP + 50, 200 );
        add_text( LEFT, TOP + 72, WIDTH, 2, ua.heading, IDS_OR_PICK );
        add_account_list( TOP + 92, 138 );
        break;
    case PAGE_PICK:
        add_heading( IDS_PICK_ACCOUNT );
        add_account_list( TOP + 22, 208 );
        break;
    case PAGE_NAME:
        add_heading( current()->own ? IDS_NAME_HEAD_OWN : IDS_NAME_HEAD );
        add_text( LEFT, TOP + 24, WIDTH, 1, NULL, IDS_NAME_ASK );
        SetWindowTextW( add_edit( IDC_EDIT_NAME, 0, FULL_NAME_MAX, TOP + 35 ), current()->display );
        add_text( LEFT, TOP + 54, WIDTH, 2, NULL, IDS_NAME_NOTE, current()->name );
        add_buttons( IDS_NAME_BUTTON );
        break;
    case PAGE_NO_PASSWORD:
        add_heading( current()->own ? IDS_NOPW_HEAD_OWN : IDS_NOPW_HEAD );
        add_text( LEFT, TOP + 24, WIDTH, 3, NULL, IDS_NOPW_NOTE );
        if (current()->own)
        {
            add_text( LEFT, TOP + 56, WIDTH, 1, NULL, IDS_NOPW_ASK );
            add_edit( IDC_EDIT_OLD, ES_PASSWORD, WEX_PASSWORD_CHARS, TOP + 67 );
        }
        else add_text( LEFT, TOP + 56, WIDTH, 4, NULL, IDS_PW_RESET_WARN );
        add_buttons( IDS_NOPW_BUTTON );
        break;
    case PAGE_PASSWORD: case PAGE_NEW_PASSWORD: build_password(); break;
    case PAGE_PICTURE: build_picture(); break;
    case PAGE_TYPE: case PAGE_NEW_TYPE: build_type(); break;
    case PAGE_DELETE: case PAGE_DELETE_SURE: build_delete(); break;
    case PAGE_NEW_NAME: build_new_name(); break;
    case PAGE_LOGON: build_logon(); break;
    default: build_account(); break;
    }
    /* after the page's own controls, so that Tab comes to these last */
    if (ua.admin && page != PAGE_HOME)
    {
        add_link( IDC_BACK, IDS_BACK, LEFT, 32, 40 );
        add_link( IDC_HOME, IDS_HOME, LEFT + 44, 32, 40 );
    }
    if (visible)
    {
        SendMessageW( ua.dlg, WM_SETREDRAW, TRUE, 0 );
        /* the frame as well: under a window manager nothing of the window is left on the screen by now */
        RedrawWindow( ua.dlg, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN );
    }
    if ((first = GetNextDlgTabItem( ua.dlg, NULL, FALSE ))) SendMessageW( ua.dlg, WM_NEXTDLGCTL, (WPARAM)first, TRUE );
}

/* one step back; from the first page the window closes */
static void go_back( void )
{
    switch (ua.page)
    {
    case PAGE_HOME: EndDialog( ua.dlg, 0 ); break;
    case PAGE_ACCOUNT:
        if (ua.admin) go( PAGE_HOME );
        else EndDialog( ua.dlg, 0 );
        break;
    case PAGE_PICK: case PAGE_NEW_NAME: case PAGE_LOGON: go( PAGE_HOME ); break;
    case PAGE_NEW_TYPE: go( PAGE_NEW_NAME ); break;
    case PAGE_NEW_PASSWORD: go( PAGE_NEW_TYPE ); break;
    case PAGE_DELETE_SURE: go( PAGE_DELETE ); break;
    default: go( PAGE_ACCOUNT ); break;
    }
}

/* ---- the pages' own buttons ---- */

static BOOL name_is_used( const WCHAR *name, const struct account *except )
{
    unsigned int i;

    for (i = 0; i < ua.count; i++)
        if (&ua.accounts[i] != except && !lstrcmpiW( ua.accounts[i].display, name )) return TRUE;
    return FALSE;
}

/* the text without spaces at its ends */
static void get_name( int id, WCHAR *name, int size )
{
    WCHAR *start = name, *end;

    GetDlgItemTextW( ua.dlg, id, name, size );
    while (*start == ' ') start++;
    memmove( name, start, (lstrlenW( start ) + 1) * sizeof(WCHAR) );
    for (end = name + lstrlenW( name ); end > name && end[-1] == ' '; end--) end[-1] = 0;
}

static void apply_name( void )
{
    WCHAR name[FULL_NAME_MAX + 1];
    DWORD err;

    get_name( IDC_EDIT_NAME, name, ARRAY_SIZE(name) );
    if (!name[0]) { message( MB_ICONEXCLAMATION, IDS_MSG_NAME_EMPTY ); return; }
    if (name_is_used( name, current() )) { message( MB_ICONEXCLAMATION, IDS_MSG_NAME_USED, name ); return; }
    wait_cursor();
    if (!(err = account_set_full_name( current(), name ))) tell_shell();
    finish( err, PAGE_ACCOUNT );
}

/* creates the account that the pages before describe. A computer that takes no blank password asks for one first. */
static void create_account( const WCHAR *password )
{
    DWORD err;

    wait_cursor();
    err = account_create( ua.new_logon, ua.new_full, password );
    if (err == NERR_PasswordTooShort && !password[0])
    {
        SetCursor( LoadCursorW( NULL, (const WCHAR *)IDC_ARROW ) );
        go( PAGE_NEW_PASSWORD );
        return;
    }
    if (!err)
    {
        /* the account is there now, as a limited one, whatever the next step says */
        if (ua.new_admin) err = account_set_admin( ua.new_logon, TRUE );
        if (err) go( PAGE_HOME );
    }
    finish( err, PAGE_HOME );
}

static void apply_password( void )
{
    WCHAR password[WEX_PASSWORD_CHARS + 1], confirm[WEX_PASSWORD_CHARS + 1];
    BOOL same;

    GetDlgItemTextW( ua.dlg, IDC_EDIT_PASSWORD, password, ARRAY_SIZE(password) );
    GetDlgItemTextW( ua.dlg, IDC_EDIT_CONFIRM, confirm, ARRAY_SIZE(confirm) );
    SetDlgItemTextW( ua.dlg, IDC_EDIT_PASSWORD, L"" );
    SetDlgItemTextW( ua.dlg, IDC_EDIT_CONFIRM, L"" );
    same = !wcscmp( password, confirm );
    SecureZeroMemory( confirm, sizeof(confirm) );
    SetFocus( GetDlgItem( ua.dlg, IDC_EDIT_PASSWORD ) );
    if (!same) message( MB_ICONEXCLAMATION, IDS_MSG_MISMATCH );
    else if (!password[0]) message( MB_ICONEXCLAMATION, IDS_MSG_PW_EMPTY );
    else if (ua.page == PAGE_NEW_PASSWORD) create_account( password );
    else
    {
        wait_cursor();
        finish( account_set_password( current(), password ), PAGE_ACCOUNT );
    }
    SecureZeroMemory( password, sizeof(password) );
}

/* "Busy" has two meanings when a password is removed: it is gone and the logon screen does not know yet, or another change is going on
 * and nothing was done. The accounts service does not say which. */
static void finish_no_password( DWORD err )
{
    if (err == ERROR_BUSY)
    {
        SetCursor( LoadCursorW( NULL, (const WCHAR *)IDC_ARROW ) );
        message( MB_ICONINFORMATION, IDS_MSG_NOPW_BUSY );
        err = ERROR_CANCELLED;   /* it is said */
    }
    finish( err, PAGE_ACCOUNT );
}

static void set_busy( BOOL busy )
{
    ua.busy = busy;
    SetCursor( LoadCursorW( NULL, (const WCHAR *)(busy ? IDC_WAIT : IDC_ARROW) ) );
}

/* The own password is only removed by somebody who knows it, and what CryptProtectData keeps with it has to open without one
 * afterwards. The accounts service sets the empty password, which PAM does not see, so the data is prepared before (docs/
 * LOCAL_USERS_DESIGN.md, "Removing the own password"). Nothing may wait for the user between that and the change. */
static void remove_own_password( void )
{
    WCHAR password[WEX_PASSWORD_CHARS + 1];
    char utf8[WEX_PASSWORD_UTF8_MAX];
    BOOL prepared;
    DWORD err;

    memset( utf8, 0, sizeof(utf8) );
    GetDlgItemTextW( ua.dlg, IDC_EDIT_OLD, password, ARRAY_SIZE(password) );
    SetDlgItemTextW( ua.dlg, IDC_EDIT_OLD, L"" );
    set_busy( TRUE );
    /* passwd checks it and is left before it changes anything */
    if (password[0] && wex_password_utf8( password, utf8, sizeof(utf8) ))
        err = WexPasswordChange( ua.dlg, utf8, NULL, NULL, 0 );
    else
        err = ERROR_INVALID_PASSWORD;
    SecureZeroMemory( password, sizeof(password) );
    if (err)
    {
        set_busy( FALSE );
        message( MB_ICONEXCLAMATION, err == ERROR_INVALID_PASSWORD ? IDS_MSG_OLD_WRONG : IDS_MSG_OLD_UNCHECKED );
        SetFocus( GetDlgItem( ua.dlg, IDC_EDIT_OLD ) );
        goto done;
    }
    /* it has tried twice already */
    prepared = !WexPasswordProtectBlank( ua.dlg, utf8, FALSE );
    if (!prepared)
    {
        set_busy( FALSE );
        if (MessageBoxW( ua.dlg, get_string( IDS_MSG_DATA_CLOSES ), get_string( IDS_CPL_NAME ),
                         MB_YESNO | MB_DEFBUTTON2 | MB_ICONEXCLAMATION ) != IDYES)
        {
            SetFocus( GetDlgItem( ua.dlg, IDC_EDIT_OLD ) );
            goto done;
        }
        set_busy( TRUE );
    }
    err = account_set_password( current(), L"" );
    /* Taken back only when the password is there for certain: with an empty one after all the data would close at the next logon. The
     * accounts helper refuses with these two before it touches anything. Any other error can come when the password is gone already,
     * and WexAccountGet does not tell: it looks at the group nopasswdlogin, which follows later. Left as it is, the data is bound to
     * the password again by itself, at the next logons with it. */
    if (prepared && (err == ERROR_ACCESS_DENIED || err == NERR_PasswordTooShort) && WexPasswordProtectBlank( ua.dlg, utf8, TRUE ))
        WARN( "the protected data still opens without a password\n" );
    set_busy( FALSE );
    finish_no_password( err );
done:
    SecureZeroMemory( utf8, sizeof(utf8) );
}

static void browse_picture( void )
{
    HWND list = GetDlgItem( ua.dlg, IDC_LIST );
    WCHAR file[MAX_PATH] = L"", filter[256], *p;
    OPENFILENAMEW ofn = { sizeof(ofn) };
    LVITEMW item = {0};
    HBITMAP picture;

    lstrcpynW( filter, get_string( IDS_PIC_FILTER ), ARRAY_SIZE(filter) - 1 );
    filter[lstrlenW( filter ) + 1] = 0;
    for (p = filter; *p; p++) if (*p == '|') *p = 0;
    ofn.hwndOwner = ua.dlg;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = ARRAY_SIZE(file);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW( &ofn )) return;
    if (!(picture = wexres_account_picture( file, PICTURE_SIZE )))
    {
        message( MB_ICONEXCLAMATION, IDS_MSG_NOT_A_PICTURE, file );
        return;
    }
    lstrcpyW( ua.browsed, file );
    /* one item for the file chosen last, after the pictures of the list */
    item.iItem = picture_default_count();
    SendMessageW( list, LVM_DELETEITEM, item.iItem, 0 );
    insert_item( list, item.iItem, picture, L"", NULL, picture_default_count() );
    DeleteObject( picture );
    item.stateMask = item.state = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW( list, LVM_SETITEMSTATE, item.iItem, (LPARAM)&item );
    SendMessageW( list, LVM_ENSUREVISIBLE, item.iItem, FALSE );
}

static void apply_picture( void )
{
    LPARAM index = selected_data( GetDlgItem( ua.dlg, IDC_LIST ) );
    HBITMAP picture;
    DWORD err;

    if (index < 0) return;
    if (index < (LPARAM)picture_default_count()) picture = picture_default( index, SAVED_PICTURE );
    else picture = wexres_account_picture( ua.browsed, SAVED_PICTURE );
    if (!picture) { message( MB_ICONEXCLAMATION, IDS_MSG_NOT_A_PICTURE, ua.browsed ); return; }
    err = picture_set( ua.dlg, current(), picture );
    DeleteObject( picture );
    if (!err) tell_shell();
    finish( err, PAGE_ACCOUNT );
}

static void apply_new_name( void )
{
    unsigned int i;

    get_name( IDC_EDIT_NAME, ua.new_full, ARRAY_SIZE(ua.new_full) );
    get_name( IDC_EDIT_LOGON, ua.new_logon, ARRAY_SIZE(ua.new_logon) );
    if (!ua.new_full[0]) { message( MB_ICONEXCLAMATION, IDS_MSG_NAME_EMPTY ); return; }
    if (name_is_used( ua.new_full, NULL )) { message( MB_ICONEXCLAMATION, IDS_MSG_NAME_USED, ua.new_full ); return; }
    if (!account_name_valid( ua.new_logon )) { message( MB_ICONEXCLAMATION, IDS_MSG_LOGON_EMPTY ); return; }
    for (i = 0; i < ua.count; i++)
        if (!lstrcmpW( ua.accounts[i].name, ua.new_logon )) { message( MB_ICONEXCLAMATION, IDS_MSG_NAME_USED, ua.new_logon ); return; }
    go( PAGE_NEW_TYPE );
}

static void apply_logon( void )
{
    DWORD welcome = IsDlgButtonChecked( ua.dlg, IDC_WELCOME ) == BST_CHECKED;
    DWORD switching = IsDlgButtonChecked( ua.dlg, IDC_SWITCHING ) == BST_CHECKED;
    DWORD err;
    HKEY key;

    if (!(err = RegCreateKeyExW( HKEY_LOCAL_MACHINE, WEX_WINLOGON_KEY, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, NULL, &key, NULL )))
    {
        err = RegSetValueExW( key, L"LogonType", 0, REG_DWORD, (BYTE *)&welcome, sizeof(welcome) );
        if (!err) err = RegSetValueExW( key, L"AllowMultipleTSSessions", 0, REG_DWORD, (BYTE *)&switching, sizeof(switching) );
        RegCloseKey( key );
    }
    finish( err, PAGE_HOME );
}

static void apply_page( void )
{
    switch (ua.page)
    {
    case PAGE_NAME: apply_name(); break;
    case PAGE_PASSWORD: case PAGE_NEW_PASSWORD: apply_password(); break;
    case PAGE_NO_PASSWORD:
        if (current()->own) remove_own_password();
        else
        {
            wait_cursor();
            finish_no_password( account_set_password( current(), L"" ) );
        }
        break;
    case PAGE_PICTURE: apply_picture(); break;
    case PAGE_TYPE:
    {
        BOOL admin = IsDlgButtonChecked( ua.dlg, IDC_TYPE_ADMIN ) == BST_CHECKED;

        wait_cursor();
        finish( admin == current()->admin ? ERROR_SUCCESS : account_set_admin( current()->name, admin ), PAGE_ACCOUNT );
        break;
    }
    case PAGE_DELETE_SURE:
    {
        WCHAR deleted[64];
        DWORD err;

        wait_cursor();
        lstrcpynW( deleted, current()->name, ARRAY_SIZE(deleted) );
        err = account_delete( ua.dlg, current(), ua.delete_files );
        if (err == ERROR_IO_PENDING)
        {
            unsigned int i;

            SetCursor( LoadCursorW( NULL, (const WCHAR *)IDC_ARROW ) );
            message( MB_ICONINFORMATION, IDS_MSG_DEL_PENDING, current()->display );
            if (reload( NULL ))
            {
                /* AccountsService may be blocked while userdel runs: drop the deleted account locally */
                for (i = 0; i < ua.count; i++)
                {
                    if (lstrcmpiW( ua.accounts[i].name, deleted )) continue;
                    DeleteObject( ua.accounts[i].picture );
                    memmove( &ua.accounts[i], &ua.accounts[i + 1], (ua.count - i - 1) * sizeof(ua.accounts[0]) );
                    ua.count--;
                    break;
                }
                ua.current = own_index();
            }
            go( PAGE_HOME );
            break;
        }
        finish( err, PAGE_HOME );
        break;
    }
    case PAGE_NEW_NAME: apply_new_name(); break;
    case PAGE_NEW_TYPE:
        ua.new_admin = IsDlgButtonChecked( ua.dlg, IDC_TYPE_ADMIN ) == BST_CHECKED;
        create_account( L"" );
        break;
    case PAGE_LOGON: apply_logon(); break;
    default: break;
    }
}

/* ---- the window ---- */

static BOOL is_link( HWND hwnd )
{
    int id = GetDlgCtrlID( hwnd );

    return id >= IDC_FIRST_LINK && id <= IDC_LAST_LINK;
}

static void draw_band( const DRAWITEMSTRUCT *item )
{
    BOOL contrast = theme_is_high_contrast();
    RECT rc = item->rcItem;
    TRIVERTEX v[2] = { { rc.left, rc.top, 0x0000, 0x3000, 0x9c00, 0 }, { rc.right, rc.bottom, 0x5a00, 0x7e00, 0xdc00, 0 } };
    GRADIENT_RECT rect = { 0, 1 };
    HGDIOBJ old = SelectObject( item->hDC, ua.heading );

    if (contrast) FillRect( item->hDC, &rc, GetSysColorBrush( COLOR_HIGHLIGHT ) );
    else GdiGradientFill( item->hDC, v, 2, &rect, 1, GRADIENT_FILL_RECT_H );
    SetBkMode( item->hDC, TRANSPARENT );
    SetTextColor( item->hDC, contrast ? GetSysColor( COLOR_HIGHLIGHTTEXT ) : RGB(255, 255, 255) );
    rc.left += 16;
    DrawTextW( item->hDC, get_string( IDS_CPL_NAME ), -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE );
    SelectObject( item->hDC, old );
}

static void draw_picture( const DRAWITEMSTRUCT *item )
{
    HDC mem = CreateCompatibleDC( item->hDC );
    HGDIOBJ old = SelectObject( mem, current()->picture );
    int size = min( item->rcItem.right, item->rcItem.bottom );

    SetStretchBltMode( item->hDC, HALFTONE );
    StretchBlt( item->hDC, 0, 0, size, size, mem, 0, 0, PICTURE_SIZE, PICTURE_SIZE, SRCCOPY );
    SelectObject( mem, old );
    DeleteDC( mem );
}

/* Windows XP's blue, which is not the system's colour for links; that one, or another, where the blue cannot be read */
static COLORREF link_color(void)
{
    COLORREF back = GetSysColor( COLOR_WINDOW ), blue = RGB(0, 51, 153);

    return theme_is_high_contrast() || !theme_readable( blue, back ) ? theme_link_color( back ) : blue;
}

/* a task: a green button with an arrow and the text, which is underlined while the pointer is on it */
static void draw_link( const DRAWITEMSTRUCT *item )
{
    HDC hdc = item->hDC;
    RECT rc = item->rcItem, text_rc;
    BOOL contrast = theme_is_high_contrast(), disabled = item->itemState & ODS_DISABLED, task = item->CtlID != IDC_BACK && item->CtlID != IDC_HOME;
    HGDIOBJ old_font;
    WCHAR text[200];

    FillRect( hdc, &rc, GetSysColorBrush( COLOR_WINDOW ) );
    if (task)
    {
        int size = min( rc.bottom - rc.top, 16 ), y = (rc.top + rc.bottom - size) / 2, middle = y + size / 2;
        COLORREF color = disabled ? GetSysColor( COLOR_GRAYTEXT ) : contrast ? link_color() : RGB(60, 150, 60);
        POINT arrow[3] = { { rc.left + size * 3 / 8, y + size / 4 }, { rc.left + size * 6 / 8, middle },
                           { rc.left + size * 3 / 8, y + size - size / 4 } };
        HBRUSH brush = CreateSolidBrush( color );
        HPEN pen = CreatePen( PS_SOLID, 1, color );
        HGDIOBJ old_brush = SelectObject( hdc, brush ), old_pen = SelectObject( hdc, pen );

        RoundRect( hdc, rc.left, y, rc.left + size, y + size, 5, 5 );
        SelectObject( hdc, contrast ? GetSysColorBrush( COLOR_WINDOW ) : GetStockObject( WHITE_BRUSH ) );
        SelectObject( hdc, contrast ? GetStockObject( NULL_PEN ) : GetStockObject( WHITE_PEN ) );
        Polygon( hdc, arrow, 3 );
        SelectObject( hdc, old_brush );
        SelectObject( hdc, old_pen );
        DeleteObject( brush );
        DeleteObject( pen );
        rc.left += size + 6;
    }
    GetWindowTextW( item->hwndItem, text, ARRAY_SIZE(text) );
    old_font = SelectObject( hdc, item->hwndItem == ua.hot && !disabled ? ua.underlined : ua.font );
    SetBkMode( hdc, TRANSPARENT );
    SetTextColor( hdc, disabled ? GetSysColor( COLOR_GRAYTEXT ) : link_color() );
    DrawTextW( hdc, text, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS );
    if ((item->itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS)
    {
        text_rc = rc;
        DrawTextW( hdc, text, -1, &text_rc, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_CALCRECT );
        rc.left -= 2;
        rc.right = min( text_rc.right + 2, rc.right );
        DrawFocusRect( hdc, &rc );
    }
    SelectObject( hdc, old_font );
}

static void init_fonts( void )
{
    LOGFONTW lf;
    LONG height;

    ua.font = (HFONT)SendMessageW( ua.dlg, WM_GETFONT, 0, 0 );
    if (!GetObjectW( ua.font, sizeof(lf), &lf )) return;
    height = lf.lfHeight;
    lf.lfUnderline = TRUE;
    ua.underlined = CreateFontIndirectW( &lf );
    lf.lfUnderline = FALSE;
    lf.lfHeight = height * 3 / 2;
    ua.heading = CreateFontIndirectW( &lf );
    lf.lfHeight = height;
    lf.lfWeight = FW_BOLD;
    ua.bold = CreateFontIndirectW( &lf );
}

static void account_chosen( LPARAM index )
{
    if (index < 0 || index >= (LPARAM)ua.count) return;
    ua.current = index;
    go( PAGE_ACCOUNT );
}

static void command( UINT id, UINT code )
{
    HWND focus = GetFocus();

    switch (id)
    {
    case IDOK:
        /* Enter on a link or in the list of accounts is meant for it, not for the page's button */
        if (is_link( focus ) && GetParent( focus ) == ua.dlg) command( GetDlgCtrlID( focus ), BN_CLICKED );
        else if (ua.page == PAGE_HOME || ua.page == PAGE_PICK) account_chosen( selected_data( GetDlgItem( ua.dlg, IDC_LIST ) ) );
        else if (IsWindowEnabled( GetDlgItem( ua.dlg, IDOK ) )) apply_page();
        break;
    case IDCANCEL: case IDC_BACK: go_back(); break;
    case IDC_HOME: go( PAGE_HOME ); break;
    case IDC_TASK_CHANGE: go( PAGE_PICK ); break;
    case IDC_TASK_CREATE:
        ua.new_full[0] = ua.new_logon[0] = 0;
        ua.logon_typed = FALSE;
        start_task( PAGE_NEW_NAME );
        break;
    case IDC_TASK_LOGON: start_task( PAGE_LOGON ); break;
    case IDC_ACC_NAME: start_task( PAGE_NAME ); break;
    case IDC_ACC_PASSWORD:
        /* the own password: with the old one, and no administrator needed */
        if (current()->own && !current()->blank) security_change_password( ua.dlg );
        else start_task( PAGE_PASSWORD );
        break;
    case IDC_ACC_NO_PASSWORD: start_task( PAGE_NO_PASSWORD ); break;
    case IDC_ACC_PICTURE: start_task( PAGE_PICTURE ); break;
    case IDC_ACC_TYPE: start_task( PAGE_TYPE ); break;
    case IDC_ACC_DELETE: start_task( PAGE_DELETE ); break;
    case IDC_BROWSE: browse_picture(); break;
    case IDC_KEEP_FILES: case IDC_DELETE_FILES:
        ua.delete_files = id == IDC_DELETE_FILES;
        go( PAGE_DELETE_SURE );
        break;
    case IDC_WELCOME:
    {
        BOOL welcome = IsDlgButtonChecked( ua.dlg, IDC_WELCOME ) == BST_CHECKED;

        EnableWindow( GetDlgItem( ua.dlg, IDC_SWITCHING ), welcome );
        if (!welcome) CheckDlgButton( ua.dlg, IDC_SWITCHING, BST_UNCHECKED );
        break;
    }
    case IDC_EDIT_LOGON:
        if (code == EN_CHANGE && focus == GetDlgItem( ua.dlg, IDC_EDIT_LOGON ) && focus) ua.logon_typed = TRUE;
        break;
    case IDC_EDIT_NAME:
        if (code == EN_CHANGE && ua.page == PAGE_NEW_NAME && !ua.logon_typed)
        {
            WCHAR full[FULL_NAME_MAX + 1], logon[LOGON_NAME_MAX + 1];

            GetDlgItemTextW( ua.dlg, IDC_EDIT_NAME, full, ARRAY_SIZE(full) );
            account_suggest_name( full, ua.accounts, ua.count, logon );
            SetDlgItemTextW( ua.dlg, IDC_EDIT_LOGON, logon );
        }
        break;
    }
}

static INT_PTR CALLBACK frame_proc( HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam )
{
    switch (msg)
    {
    case WM_INITDIALOG:
        ua.dlg = dlg;
        init_fonts();
        SendMessageW( dlg, WM_SETICON, ICON_BIG, (LPARAM)LoadIconW( nusrmgr_instance, MAKEINTRESOURCEW( IDI_APPLET ) ) );
        show_page( lparam );
        return FALSE;   /* the page has set the focus */

    case WM_SHOW_PAGE:
        show_page( wparam );
        return TRUE;

    case WM_COMMAND:
        command( LOWORD(wparam), HIWORD(wparam) );
        return TRUE;

    case WM_NOTIFY:
    {
        const NMHDR *hdr = (const NMHDR *)lparam;

        if (hdr->idFrom != IDC_LIST) break;
        if (ua.page == PAGE_PICTURE)
        {
            if (hdr->code == LVN_ITEMCHANGED) EnableWindow( GetDlgItem( dlg, IDOK ), selected_data( hdr->hwndFrom ) >= 0 );
        }
        else if (hdr->code == NM_CLICK) account_chosen( ((const NMITEMACTIVATE *)lparam)->iItem );
        return TRUE;
    }

    case WM_DRAWITEM:
        if (wparam == IDC_BAND) draw_band( (const DRAWITEMSTRUCT *)lparam );
        else if (wparam == IDC_PICTURE) draw_picture( (const DRAWITEMSTRUCT *)lparam );
        else draw_link( (const DRAWITEMSTRUCT *)lparam );
        return TRUE;

    case WM_SETCURSOR:
    {
        HWND link = is_link( (HWND)wparam ) && IsWindowEnabled( (HWND)wparam ) ? (HWND)wparam : NULL, old = ua.hot;

        if (ua.busy)
        {
            SetCursor( LoadCursorW( NULL, (const WCHAR *)IDC_WAIT ) );
            SetWindowLongPtrW( dlg, DWLP_MSGRESULT, TRUE );
            return TRUE;
        }
        if (link != old)
        {
            ua.hot = link;
            if (old) InvalidateRect( old, NULL, FALSE );
            if (link) InvalidateRect( link, NULL, FALSE );
        }
        if (!link) break;
        SetCursor( LoadCursorW( NULL, (const WCHAR *)IDC_HAND ) );
        SetWindowLongPtrW( dlg, DWLP_MSGRESULT, TRUE );
        return TRUE;
    }

    case WM_CTLCOLORDLG: case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN:
        SetBkMode( (HDC)wparam, TRANSPARENT );
        SetTextColor( (HDC)wparam, GetSysColor( COLOR_WINDOWTEXT ) );
        return (INT_PTR)GetSysColorBrush( COLOR_WINDOW );

    case WM_CLOSE:
        EndDialog( dlg, 0 );
        return TRUE;
    }
    return FALSE;
}

static void run( HWND owner, enum page page, const WCHAR *name )
{
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    struct GdiplusStartupInput input = { 1 };
    ULONG_PTR token = 0;
    DWORD err;

    if (ua.dlg) return;
    ua.new_admin = TRUE;   /* what XP's page for a new account has chosen */
    InitCommonControlsEx( &icc );
    GdiplusStartup( &token, &input, NULL );
    wait_cursor();
    err = reload( name );
    SetCursor( LoadCursorW( NULL, (const WCHAR *)IDC_ARROW ) );
    if (!err && name && *name && !is_current( name )) page = PAGE_HOME;   /* as in finish() */
    /* (only read: a call that broke off is the same here as nobody being there) */
    if (err) message( MB_ICONERROR, IDS_MSG_NO_ACCOUNTS, account_error_text( err == RPC_S_CALL_FAILED ? RPC_S_SERVER_UNAVAILABLE : err ) );
    else DialogBoxParamW( nusrmgr_instance, MAKEINTRESOURCEW( IDD_FRAME ), owner, frame_proc, page );

    accounts_free( ua.accounts, ua.count );
    if (ua.images) ImageList_Destroy( ua.images );
    DeleteObject( ua.underlined );
    DeleteObject( ua.heading );
    DeleteObject( ua.bold );
    memset( &ua, 0, sizeof(ua) );
    GdiplusShutdown( token );
}

/***********************************************************************
 *              UserAccounts_RunDLLW (NUSRMGR.@)
 *
 * "PAGE NAME": the window opens at a page for an account. How the applet opens itself again with more rights.
 */
void WINAPI UserAccounts_RunDLLW( HWND owner, HINSTANCE instance, const WCHAR *command_line, INT show )
{
    WCHAR name[64] = L"";
    unsigned int page = PAGE_HOME;

    TRACE( "%s\n", debugstr_w( command_line ) );
    if (!command_line || swscanf( command_line, L"%u %63ls", &page, name ) < 1 || page >= PAGE_COUNT) page = PAGE_HOME;
    /* a step in the middle of a task has nothing before it here */
    if (page == PAGE_DELETE_SURE) page = PAGE_DELETE;
    if (page == PAGE_NEW_TYPE || page == PAGE_NEW_PASSWORD) page = PAGE_NEW_NAME;
    run( owner, page, name );
}

LONG CALLBACK CPlApplet( HWND hwnd, UINT msg, LPARAM applet, LPARAM lparam )
{
    switch (msg)
    {
    case CPL_INIT:
        return TRUE;

    case CPL_GETCOUNT:
        return 1;

    case CPL_INQUIRE:
    {
        CPLINFO *info = (CPLINFO *)lparam;

        info->idIcon = IDI_APPLET;
        info->idName = IDS_CPL_NAME;
        info->idInfo = IDS_CPL_INFO;
        info->lData = 0;
        return 0;
    }

    case CPL_DBLCLK:
        run( hwnd, PAGE_HOME, NULL );
        return 0;
    }
    return 0;
}

BOOL WINAPI DllMain( HINSTANCE instance, DWORD reason, void *reserved )
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        nusrmgr_instance = instance;
        DisableThreadLibraryCalls( instance );
    }
    return TRUE;
}
