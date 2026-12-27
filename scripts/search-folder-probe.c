/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* search-folder-probe: for x11-search-folder.sh (OS-16).
 *   find [FOLDER | mycomputer]   SHFindFiles with that folder, or with none; prints what it returns
 *   menu FOLDER [FOLDER2]        the first items of the shell's menu for it (for both), "*" at the default one
 *   run VERB FOLDER              the item with that verb in this menu
 *   exec VERB PATH               ShellExecute with this verb
 *   default                      the command that a program gets for a folder and for a drive without naming a verb
 *   close TITLE                  closes the window with this title
 *   look PATTERN                 waits for a Search window, says which page its Search Companion shows; on the page for all files it
 *                                searches for PATTERN and prints how many items there are. The window is closed. */
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <stdio.h>
#include <wchar.h>

enum { IDC_SEARCH = 201, IDC_NAME = 203, IDC_LOOK = 205 };   /* search_companion.c */

struct find { const WCHAR *class_name; int id; HWND found; };

static BOOL CALLBACK match( HWND hwnd, LPARAM lparam )
{
    struct find *find = (struct find *)lparam;
    WCHAR name[64];

    GetClassNameW( hwnd, name, 64 );
    if (find->class_name && wcscmp( name, find->class_name )) return TRUE;
    if (find->id && GetDlgCtrlID( hwnd ) != find->id) return TRUE;
    if (!IsWindowVisible( hwnd )) return TRUE;
    find->found = hwnd;
    return FALSE;
}

static HWND child( HWND parent, const WCHAR *class_name, int id )
{
    struct find find = { class_name, id };
    if (parent) EnumChildWindows( parent, match, (LPARAM)&find );
    return find.found;
}

static int look( const WCHAR *pattern )
{
    HWND top = NULL, pane = NULL, list;
    int i, last = -1, same = 0, count = 0;

    for (i = 0; i < 300 && !pane; i++, Sleep( 100 ))
        for (top = NULL; !pane && (top = FindWindowExW( NULL, top, L"CabinetWClass", NULL ));) pane = child( top, L"SearchCompanionPane", 0 );
    if (!pane) { wprintf( L"no Search window\n" ); return 1; }
    top = GetAncestor( pane, GA_ROOT );
    Sleep( 1500 );
    if (!child( pane, NULL, IDC_LOOK )) wprintf( L"page=start\n" );
    else
    {
        SendMessageW( child( pane, NULL, IDC_NAME ), WM_SETTEXT, 0, (LPARAM)pattern );
        SendMessageW( child( pane, NULL, IDC_SEARCH ), BM_CLICK, 0, 0 );
        /* until the number stays the same for 3 seconds */
        for (i = 0; i < 300 && same < 30; i++, Sleep( 100 ))
        {
            list = child( child( top, L"SearchResultsView", 0 ), WC_LISTVIEWW, 0 );
            count = list ? (int)SendMessageW( list, LVM_GETITEMCOUNT, 0, 0 ) : 0;
            same = count == last ? same + 1 : 0;
            last = count;
        }
        wprintf( L"page=all items=%d\n", count );
    }
    PostMessageW( top, WM_CLOSE, 0, 0 );
    for (i = 0; i < 100 && IsWindow( top ); i++) Sleep( 100 );
    return 0;
}

static IContextMenu *folder_menu( const WCHAR *first, const WCHAR *second, HMENU popup )
{
    ITEMIDLIST *pidl[2] = { ILCreateFromPathW( first ), second ? ILCreateFromPathW( second ) : NULL };
    const ITEMIDLIST *child[2];
    IContextMenu *menu = NULL;
    IShellFolder *parent;

    if (!pidl[0] || FAILED(SHBindToParent( pidl[0], &IID_IShellFolder, (void **)&parent, &child[0] ))) return NULL;
    if (second) child[1] = ILFindLastID( pidl[1] );
    if (SUCCEEDED(parent->lpVtbl->GetUIObjectOf( parent, NULL, second ? 2 : 1, child, &IID_IContextMenu, NULL, (void **)&menu )))
        menu->lpVtbl->QueryContextMenu( menu, popup, 0, 1, 0x7fff, CMF_NORMAL );
    return menu;
}

static int show_menu( const WCHAR *first, const WCHAR *second )
{
    HMENU popup = CreatePopupMenu();
    WCHAR text[128];
    int i;

    if (!folder_menu( first, second, popup )) return 2;
    for (i = 0; i < GetMenuItemCount( popup ) && !(GetMenuState( popup, i, MF_BYPOSITION ) & MF_SEPARATOR); i++)
    {
        GetMenuStringW( popup, i, text, 128, MF_BYPOSITION );
        wprintf( L"%ls%ls%ls", i ? L"|" : L"", GetMenuDefaultItem( popup, TRUE, 0 ) == i ? L"*" : L"", text );
    }
    wprintf( L"\n" );
    return 0;
}

static int run_verb( const char *verb, const WCHAR *folder )
{
    HMENU popup = CreatePopupMenu();
    IContextMenu *menu = folder_menu( folder, NULL, popup );
    CMINVOKECOMMANDINFO info = { sizeof(info) };
    char name[64];
    int i;

    for (i = 0; menu && i < GetMenuItemCount( popup ); i++)
    {
        UINT id = GetMenuItemID( popup, i );
        if (!id || id == ~0u || FAILED(menu->lpVtbl->GetCommandString( menu, id - 1, GCS_VERBA, NULL, name, 64 )) || strcmp( name, verb )) continue;
        info.lpVerb = MAKEINTRESOURCEA(id - 1);
        info.nShow = SW_SHOWNORMAL;
        wprintf( L"run=%#lx\n", menu->lpVtbl->InvokeCommand( menu, &info ) );
        return 0;
    }
    wprintf( L"no such item\n" );
    return 1;
}

static int show_default( void )
{
    static const WCHAR * const classes[] = { L"Folder", L"Drive", L"Directory" };
    WCHAR command[512];
    DWORD size, i;

    for (i = 0; i < ARRAYSIZE(classes); i++)
    {
        size = ARRAYSIZE(command);
        if (FAILED(AssocQueryStringW( 0, ASSOCSTR_COMMAND, classes[i], NULL, command, &size ))) wcscpy( command, L"none" );
        wprintf( L"%ls: %ls\n", classes[i], StrStrIW( command, L"{E17D4FC0" ) ? L"SEARCH" : StrStrIW( command, L"explorer.exe" ) ? L"open" : command );
    }
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    BOOL (WINAPI *find_files)( const ITEMIDLIST *, const ITEMIDLIST * );
    ITEMIDLIST *pidl = NULL;

    if (argc == 3 && !wcscmp( argv[1], L"look" )) return look( argv[2] );
    CoInitialize( NULL );
    if (argc >= 3 && !wcscmp( argv[1], L"menu" )) return show_menu( argv[2], argc > 3 ? argv[3] : NULL );
    if (argc == 4 && !wcscmp( argv[1], L"run" ))
    {
        char verb[64];
        WideCharToMultiByte( CP_ACP, 0, argv[2], -1, verb, 64, NULL, NULL );
        return run_verb( verb, argv[3] );
    }
    if (argc == 4 && !wcscmp( argv[1], L"exec" ))
        return wprintf( L"exec=%d\n", (INT_PTR)ShellExecuteW( NULL, argv[2], argv[3], NULL, NULL, SW_SHOWNORMAL ) > 32 ) < 0;
    if (argc == 3 && !wcscmp( argv[1], L"close" )) return !PostMessageW( FindWindowW( NULL, argv[2] ), WM_CLOSE, 0, 0 );
    if (argc == 2 && !wcscmp( argv[1], L"default" )) return show_default();
    if (argc < 2 || wcscmp( argv[1], L"find" )) return 2;
    find_files = (void *)GetProcAddress( LoadLibraryW( L"shell32.dll" ), MAKEINTRESOURCEA(90) );
    if (argc == 3 && !wcscmp( argv[2], L"mycomputer" )) SHGetSpecialFolderLocation( NULL, CSIDL_DRIVES, &pidl );
    else if (argc == 3) pidl = ILCreateFromPathW( argv[2] );
    if (argc == 3 && !pidl) { wprintf( L"no such folder\n" ); return 2; }
    wprintf( L"SHFindFiles=%d\n", find_files( pidl, NULL ) );
    return 0;
}
