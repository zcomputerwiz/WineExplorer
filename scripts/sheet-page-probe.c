/*
 * The name of the page that a property sheet shows, for scripts/wexbuild-root/desk-pages.sh: waits up to ten seconds for a sheet,
 * prints the text of its selected tab and closes it.
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>

static BOOL CALLBACK find_sheet( HWND hwnd, LPARAM lparam )
{
    char name[32];

    GetClassNameA( hwnd, name, sizeof(name) );
    if (strcmp( name, "#32770" ) || !IsWindowVisible( hwnd ) || !SendMessageW( hwnd, PSM_GETCURRENTPAGEHWND, 0, 0 )) return TRUE;
    *(HWND *)lparam = hwnd;
    return FALSE;
}

int wmain(void)
{
    HWND sheet = 0, page;
    char text[128] = "";
    int i;

    for (i = 0; i < 100 && !sheet; i++)
    {
        Sleep( 100 );
        EnumWindows( find_sheet, (LPARAM)&sheet );
    }
    if (!sheet) return 1;
    Sleep( 500 );
    page = (HWND)SendMessageW( sheet, PSM_GETCURRENTPAGEHWND, 0, 0 );
    GetWindowTextA( page, text, sizeof(text) );   /* a page keeps its caption, which is the tab's text */
    printf( "%s\n", text );
    PostMessageW( sheet, WM_COMMAND, IDCANCEL, 0 );
    for (i = 0; i < 50 && IsWindow( sheet ); i++) Sleep( 100 );
    return 0;
}
