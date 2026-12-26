/*
 * Drives Event Viewer from another process, for eventvwr-check.sh: one command a run, the answer on the output.
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/* The ids are those of src/dlls/compmgmt/resource.h. DIALOG is the title of a dialog box or property sheet, ID a control
 * anywhere in it, PATH the places of a tree entry from the root down ("0 2" is the third entry below the root).
 *
 *   window TITLE               is there a window with the title
 *   dialog DIALOG              is there a dialog box with the title
 *   header | reason            the line above the list | the text that stands in place of the list
 *   names PATH                 the entries below a tree entry
 *   tree PATH                  select it
 *   rows | row N | select N    the number of rows | the columns of one, with "|" between them | select one
 *   command ID                 a menu command
 *   text|enabled|click|check DIALOG ID, set|choose DIALOG ID TEXT
 *   file DIALOG PATH           a file dialog's name, then its button
 *   answer DIALOG ID           a button of a message box or a dialog, by its id
 *
 * The status is 0 when the window or control was there (for "enabled" and "check": when the answer is yes). */

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HWND frame, pane, list, tree;

static HWND find_child( HWND parent, const WCHAR *class, BOOL visible )
{
    HWND child = NULL;

    while ((child = FindWindowExW( parent, child, class, NULL )))
        if (!visible || (GetWindowLongW( child, GWL_STYLE ) & WS_VISIBLE)) return child;
    return NULL;
}

static void find_console( void )
{
    if (!(frame = FindWindowW( L"MMCMainFrame", NULL ))) return;
    tree = find_child( frame, WC_TREEVIEWW, FALSE );
    pane = find_child( frame, L"WexEventPane", FALSE );
    list = find_child( pane, WC_LISTVIEWW, FALSE );
}

static HWND find_dialog( const WCHAR *title )
{
    HWND dialog = NULL;

    while ((dialog = FindWindowExW( NULL, dialog, L"#32770", title ))) if (IsWindowVisible( dialog )) return dialog;
    return NULL;
}

struct search { int id; const WCHAR *class; HWND found; };

static BOOL CALLBACK check_control( HWND hwnd, LPARAM lparam )
{
    struct search *search = (struct search *)lparam;
    WCHAR class[64];

    if (search->class)
    {
        GetClassNameW( hwnd, class, ARRAYSIZE(class) );
        if (lstrcmpiW( class, search->class ) || !IsWindowVisible( hwnd )) return TRUE;
    }
    else if (GetDlgCtrlID( hwnd ) != search->id) return TRUE;
    search->found = hwnd;
    return FALSE;
}

/* a control of a dialog or of one of its pages */
static HWND find_control( const WCHAR *title, int id )
{
    struct search search = { id };
    HWND dialog = find_dialog( title );

    /* its own first: the up and down arrows of a time field have OK's number */
    if (dialog && id && (search.found = GetDlgItem( dialog, id ))) return search.found;
    if (dialog) EnumChildWindows( dialog, check_control, (LPARAM)&search );
    return search.found;
}

static void print( const WCHAR *text )
{
    char utf8[16384];

    WideCharToMultiByte( CP_UTF8, 0, text, -1, utf8, sizeof(utf8), NULL, NULL );
    utf8[sizeof(utf8) - 1] = 0;
    printf( "%s", utf8 );
}

static int print_window( HWND hwnd )
{
    static WCHAR text[16384];

    if (!hwnd) return 1;
    SendMessageW( hwnd, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text );
    print( text );
    printf( "\n" );
    return 0;
}

/* list and tree messages with pointers need memory of the other process: the item, then its text */
static BYTE *remote;
static HANDLE process;
#define REMOTE_TEXT 256
#define REMOTE_CHARS 512

static BOOL open_remote( void )
{
    DWORD pid;

    GetWindowThreadProcessId( frame, &pid );
    process = OpenProcess( PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, pid );
    remote = process ? VirtualAllocEx( process, NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE ) : NULL;
    return remote != NULL;
}

static void close_remote( void )
{
    if (remote) VirtualFreeEx( process, remote, 0, MEM_RELEASE );
    if (process) CloseHandle( process );
}

static HTREEITEM tree_item( int argc, WCHAR **argv )
{
    HTREEITEM item = (HTREEITEM)SendMessageW( tree, TVM_GETNEXTITEM, TVGN_ROOT, 0 );
    int i, n;

    for (i = 0; i < argc && item; i++)
    {
        item = (HTREEITEM)SendMessageW( tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)item );
        for (n = _wtoi( argv[i] ); n && item; n--) item = (HTREEITEM)SendMessageW( tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)item );
    }
    return item;
}

static int print_names( HTREEITEM item )
{
    WCHAR text[REMOTE_CHARS];
    TVITEMW tv = {0};

    if (!item || !open_remote()) return 1;
    for (item = (HTREEITEM)SendMessageW( tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)item ); item;
         item = (HTREEITEM)SendMessageW( tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)item ))
    {
        tv.mask = TVIF_TEXT;
        tv.hItem = item;
        tv.pszText = (WCHAR *)(remote + REMOTE_TEXT);
        tv.cchTextMax = REMOTE_CHARS;
        WriteProcessMemory( process, remote, &tv, sizeof(tv), NULL );
        SendMessageW( tree, TVM_GETITEMW, 0, (LPARAM)remote );
        ReadProcessMemory( process, remote + REMOTE_TEXT, text, sizeof(text), NULL );
        text[REMOTE_CHARS - 1] = 0;
        print( text );
        printf( "\n" );
    }
    close_remote();
    return 0;
}

static int print_row( int row )
{
    int i, columns = (int)SendMessageW( (HWND)SendMessageW( list, LVM_GETHEADER, 0, 0 ), HDM_GETITEMCOUNT, 0, 0 );
    WCHAR text[REMOTE_CHARS];
    LVITEMW item = {0};

    if (row >= (int)SendMessageW( list, LVM_GETITEMCOUNT, 0, 0 ) || !open_remote()) return 1;
    for (i = 0; i < columns; i++)
    {
        item.iSubItem = i;
        item.pszText = (WCHAR *)(remote + REMOTE_TEXT);
        item.cchTextMax = REMOTE_CHARS;
        WriteProcessMemory( process, remote, &item, sizeof(item), NULL );
        SendMessageW( list, LVM_GETITEMTEXTW, row, (LPARAM)remote );
        ReadProcessMemory( process, remote + REMOTE_TEXT, text, sizeof(text), NULL );
        text[REMOTE_CHARS - 1] = 0;
        if (i) printf( "|" );
        print( text );
    }
    printf( "\n" );
    close_remote();
    return 0;
}

static int select_row( int row )
{
    LVITEMW item = {0};

    if (row >= (int)SendMessageW( list, LVM_GETITEMCOUNT, 0, 0 ) || !open_remote()) return 1;
    item.state = item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    WriteProcessMemory( process, remote, &item, sizeof(item), NULL );
    SendMessageW( list, LVM_SETITEMSTATE, row, (LPARAM)remote );
    close_remote();
    return 0;
}

static int control_command( const WCHAR *command, HWND control, const WCHAR *text )
{
    HWND parent = GetParent( control );
    int id = GetDlgCtrlID( control );

    if (!control) return 1;
    if (!wcscmp( command, L"text" )) return print_window( control );
    if (!wcscmp( command, L"enabled" )) return !IsWindowEnabled( control );
    if (!wcscmp( command, L"check" )) return SendMessageW( control, BM_GETCHECK, 0, 0 ) != BST_CHECKED;
    if (!wcscmp( command, L"click" ))
    {
        if (!IsWindowEnabled( control )) return 1;
        PostMessageW( control, BM_CLICK, 0, 0 );
        return 0;
    }
    if (!text) return 2;
    if (!wcscmp( command, L"set" )) return !SendMessageW( control, WM_SETTEXT, 0, (LPARAM)text );
    if (!wcscmp( command, L"choose" ))
    {
        if (SendMessageW( control, CB_SELECTSTRING, -1, (LPARAM)text ) == CB_ERR) return 1;
        SendMessageW( parent, WM_COMMAND, MAKEWPARAM( id, CBN_SELCHANGE ), (LPARAM)control );
        return 0;
    }
    return 2;
}

int wmain( int argc, WCHAR **argv )
{
    const WCHAR *command = argc > 1 ? argv[1] : L"";

    find_console();
    if (!wcscmp( command, L"window" ) && argc == 3) return !FindWindowW( NULL, argv[2] );
    if (!wcscmp( command, L"dialog" ) && argc == 3) return !find_dialog( argv[2] );
    if (argc >= 4 && (!wcscmp( command, L"text" ) || !wcscmp( command, L"enabled" ) || !wcscmp( command, L"click" ) ||
                      !wcscmp( command, L"check" ) || !wcscmp( command, L"set" ) || !wcscmp( command, L"choose" )))
        return control_command( command, find_control( argv[2], _wtoi( argv[3] ) ), argc > 4 ? argv[4] : NULL );
    if (!wcscmp( command, L"file" ) && argc == 4)
    {
        struct search search = { 0, L"Edit" };
        HWND dialog = find_dialog( argv[2] );

        if (!dialog) return 1;
        EnumChildWindows( dialog, check_control, (LPARAM)&search );
        if (!search.found) return 1;
        SendMessageW( search.found, WM_SETTEXT, 0, (LPARAM)argv[3] );
        PostMessageW( GetDlgItem( dialog, IDOK ), BM_CLICK, 0, 0 );
        return 0;
    }
    if (!wcscmp( command, L"answer" ) && argc == 4)
    {
        HWND dialog = find_dialog( argv[2] );

        return !dialog || !PostMessageW( dialog, WM_COMMAND, _wtoi( argv[3] ), (LPARAM)GetDlgItem( dialog, _wtoi( argv[3] ) ) );
    }
    if (!pane || !list || !tree) return 1;
    if (!wcscmp( command, L"header" )) return print_window( find_child( pane, L"Static", FALSE ) );
    if (!wcscmp( command, L"reason" ))
    {
        HWND text = FindWindowExW( pane, find_child( pane, L"Static", FALSE ), L"Static", NULL );

        return !(GetWindowLongW( text, GWL_STYLE ) & WS_VISIBLE) || print_window( text );
    }
    if (!wcscmp( command, L"names" )) return print_names( tree_item( argc - 2, argv + 2 ) );
    if (!wcscmp( command, L"tree" ))
    {
        HTREEITEM item = tree_item( argc - 2, argv + 2 );

        return !item || !SendMessageW( tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)item );
    }
    if (!wcscmp( command, L"rows" ))
    {
        printf( "%d\n", (int)SendMessageW( list, LVM_GETITEMCOUNT, 0, 0 ) );
        return 0;
    }
    if (!wcscmp( command, L"row" ) && argc == 3) return print_row( _wtoi( argv[2] ) );
    if (!wcscmp( command, L"select" ) && argc == 3) return select_row( _wtoi( argv[2] ) );
    if (!wcscmp( command, L"command" ) && argc == 3) return !PostMessageW( frame, WM_COMMAND, _wtoi( argv[2] ), 0 );
    return 2;
}
