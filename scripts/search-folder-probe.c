/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* search-folder-probe: for x11-search-folder.sh (OS-16).
 *   find [FOLDER | mycomputer]   SHFindFiles with that folder, or with none; prints what it returns
 *   look PATTERN                 waits for a Search window, says which page its Search Companion shows; on the page for all files it
 *                                searches for PATTERN and prints how many items there are. The window is closed. */
#include <windows.h>
#include <shlobj.h>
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

int wmain( int argc, WCHAR **argv )
{
    BOOL (WINAPI *find_files)( const ITEMIDLIST *, const ITEMIDLIST * );
    ITEMIDLIST *pidl = NULL;

    if (argc == 3 && !wcscmp( argv[1], L"look" )) return look( argv[2] );
    if (argc < 2 || wcscmp( argv[1], L"find" )) return 2;
    CoInitialize( NULL );
    find_files = (void *)GetProcAddress( LoadLibraryW( L"shell32.dll" ), MAKEINTRESOURCEA(90) );
    if (argc == 3 && !wcscmp( argv[2], L"mycomputer" )) SHGetSpecialFolderLocation( NULL, CSIDL_DRIVES, &pidl );
    else if (argc == 3) pidl = ILCreateFromPathW( argv[2] );
    if (argc == 3 && !pidl) { wprintf( L"no such folder\n" ); return 2; }
    wprintf( L"SHFindFiles=%d\n", find_files( pidl, NULL ) );
    return 0;
}
