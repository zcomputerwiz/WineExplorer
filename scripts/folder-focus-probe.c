/*
 * Which window has the keyboard, for scripts/wexbuild-root/folder-focus.sh (BINT-178):
 *   focus               the class of the window in front, and the class of its control that has the keyboard,
 *                       for a list also its parent's (files or search results);
 *                       "(in a menu)" when a menu takes the keys
 *   place CLASS         the middle of the first visible control of that class in the folder window
 *   place CLASS OUTER   the same in the first visible control of the class OUTER
 *   selected            how many files are selected in the folder window
 *   text                the text of the control that has the keyboard
 *   title               the title of the window in front
 *   marked              the middle of the marked folder's icon in the folder tree
 *   show SW             ShowWindow() for the folder window
 *   press ID            a command for the folder window
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static HWND found;

static BOOL CALLBACK find_control( HWND hwnd, LPARAM lparam )
{
    WCHAR name[64];

    GetClassNameW( hwnd, name, ARRAYSIZE(name) );
    if (wcscmp( name, (const WCHAR *)lparam ) || !IsWindowVisible( hwnd )) return TRUE;
    found = hwnd;
    return FALSE;
}

int wmain( int argc, WCHAR **argv )
{
    HWND folder = FindWindowW( L"CabinetWClass", NULL );
    WCHAR name[64] = L"none", focus[64] = L"none", parent[64] = L"";
    GUITHREADINFO info = { sizeof(info) };
    RECT rect;

    if (argc == 2 && !wcscmp( argv[1], L"focus" ))
    {
        HWND front = GetForegroundWindow();

        if (front) GetClassNameW( front, name, ARRAYSIZE(name) );
        if (GetGUIThreadInfo( 0, &info ) && info.hwndFocus)
        {
            GetClassNameW( info.hwndFocus, focus, ARRAYSIZE(focus) );
            if (!wcscmp( focus, L"SysListView32" )) GetClassNameW( GetParent( info.hwndFocus ), parent, ARRAYSIZE(parent) );
        }
        printf( "%ls %ls%s%ls%s\n", name, focus, *parent ? " in " : "", parent, info.flags & GUI_INMENUMODE ? " (in a menu)" : "" );
        return 0;
    }
    if (argc == 2 && !wcscmp( argv[1], L"title" ))
    {
        GetWindowTextW( GetForegroundWindow(), name, ARRAYSIZE(name) );
        printf( "%ls\n", name );
        return 0;
    }
    if (argc == 2 && !wcscmp( argv[1], L"text" ))
    {
        if (!GetGUIThreadInfo( 0, &info ) || !SendMessageW( info.hwndFocus, WM_GETTEXT, ARRAYSIZE(name), (LPARAM)name )) return 1;
        printf( "%ls\n", name );
        return 0;
    }
    if (argc == 2 && !wcscmp( argv[1], L"marked" ) && folder)
    {
        /* only messages without a pointer: the tree is in another process */
        LRESULT item, marked, height, indent, row = 0, level = 1;
        POINT pt;
        RECT rc;

        EnumChildWindows( folder, find_control, (LPARAM)WC_TREEVIEWW );
        if (!found || !(marked = SendMessageW( found, TVM_GETNEXTITEM, TVGN_CARET, 0 ))) return 1;
        height = SendMessageW( found, TVM_GETITEMHEIGHT, 0, 0 );
        indent = SendMessageW( found, TVM_GETINDENT, 0, 0 );
        for (item = SendMessageW( found, TVM_GETNEXTITEM, TVGN_FIRSTVISIBLE, 0 ); item && item != marked; row++)
            item = SendMessageW( found, TVM_GETNEXTITEM, TVGN_NEXTVISIBLE, item );
        if (!item) return 1;
        while ((item = SendMessageW( found, TVM_GETNEXTITEM, TVGN_PARENT, item ))) level++;
        pt.x = level * indent + GetSystemMetrics( SM_CXSMICON ) / 2;
        pt.y = row * height + height / 2;
        GetClientRect( found, &rc );
        if (pt.y >= rc.bottom) return 1;
        ClientToScreen( found, &pt );
        printf( "%ld %ld\n", pt.x, pt.y );
        return 0;
    }
    if (argc == 2 && !wcscmp( argv[1], L"selected" ) && folder)
    {
        EnumChildWindows( folder, find_control, (LPARAM)L"SHELLDLL_DefView" );
        folder = found;
        found = 0;
        EnumChildWindows( folder, find_control, (LPARAM)L"SysListView32" );
        printf( "%d\n", (int)SendMessageW( found, LVM_GETSELECTEDCOUNT, 0, 0 ) );
        return 0;
    }
    if (argc < 3 || !folder) return 1;
    if (!wcscmp( argv[1], L"place" ))
    {
        if (argc > 3 && EnumChildWindows( folder, find_control, (LPARAM)argv[3] ), found) folder = found;
        EnumChildWindows( folder, find_control, (LPARAM)argv[2] );
        if (!found || !GetWindowRect( found, &rect )) return 1;
        printf( "%ld %ld\n", (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2 );
        return 0;
    }
    if (!wcscmp( argv[1], L"show" )) return !ShowWindow( folder, _wtoi( argv[2] ) );
    if (!wcscmp( argv[1], L"press" )) return !PostMessageW( folder, WM_COMMAND, _wtoi( argv[2] ), 0 );
    return 1;
}
