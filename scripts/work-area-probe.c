/*
 * The work area as this program sees it when it starts, and where its maximized window ends (x11-work-area.sh, BINT-74).
 * With the argument "dialog": the taskbar's properties, opened from its menu; "Auto-hide" is ticked and applied, then unticked
 * and applied: the taskbar and the work area follow at once (BINT-122).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <stdio.h>

static HWND check;   /* "Auto-hide the taskbar" */

static BOOL CALLBACK find_check( HWND hwnd, LPARAM lparam )
{
    HWND item = GetDlgItem( hwnd, 1102 /* IDC_AUTOHIDETASKBAR */ );

    if (item && IsWindowVisible( item )) check = item;
    return !check;
}

static BOOL CALLBACK find_sheet( HWND hwnd, LPARAM lparam )
{
    if (IsWindowVisible( hwnd )) EnumChildWindows( hwnd, find_check, 0 );
    return !check;
}

static int dialog(void)
{
    RECT tray, work;
    HWND bar = NULL, sheet;
    int i, on, failed = 0;

    for (i = 0; i < 60 && !((bar = FindWindowW( L"Shell_TrayWnd", NULL )) && GetWindowRect( bar, &tray ) && tray.top); i++) Sleep( 500 );
    Sleep( 3000 );
    SetCursorPos( 300, 300 );   /* not over the taskbar, which would keep it there */
    PostMessageW( bar, WM_CONTEXTMENU, (WPARAM)bar, MAKELPARAM( tray.right / 2, tray.top + 5 ) );
    Sleep( 1500 );
    PostMessageW( bar, WM_KEYDOWN, VK_UP, 0 );   /* the last item: Properties */
    PostMessageW( bar, WM_KEYDOWN, VK_RETURN, 0 );
    for (i = 0; i < 20 && !check; i++)
    {
        Sleep( 500 );
        EnumWindows( find_sheet, 0 );
    }
    if (!check) { printf( "FAIL the taskbar's properties did not open\n" ); return 1; }
    sheet = GetAncestor( check, GA_ROOT );
    for (on = 1; on >= 0; on--)
    {
        SendMessageW( check, BM_CLICK, 0, 0 );
        SendMessageW( sheet, WM_COMMAND, 0x3021 /* Apply */, 0 );
        SetForegroundWindow( sheet );
        Sleep( 1500 );
        GetWindowRect( bar, &tray );
        SystemParametersInfoW( SPI_GETWORKAREA, 0, &work, 0 );
        i = GetSystemMetrics( SM_CYSCREEN );
        if (on ? work.bottom != i || tray.top < i - 4 : work.bottom >= i || tray.top != work.bottom) failed = 1;
        printf( "%s auto-hide %s applied: taskbar at %ld, work area to %ld of %d\n",
                (on ? work.bottom != i || tray.top < i - 4 : work.bottom >= i || tray.top != work.bottom) ? "FAIL" : "PASS",
                on ? "on" : "off", tray.top, work.bottom, i );
    }
    SendMessageW( sheet, WM_COMMAND, IDCANCEL, 0 );
    return failed;
}

int wmain( int argc, WCHAR **argv )
{
    RECT tray = {0}, work, window;
    HWND hwnd;
    HKEY key;
    LONG err;
    BOOL ok;
    int i;

    if (argc > 1) return dialog();

    /* the work area is asked for only when the taskbar has had time to set it: the first answer counts */
    for (i = 0; i < 60 && (!GetWindowRect( FindWindowW( L"Shell_TrayWnd", NULL ), &tray ) || !tray.top); i++) Sleep( 500 );
    Sleep( 3000 );
    SystemParametersInfoW( SPI_GETWORKAREA, 0, &work, 0 );
    hwnd = CreateWindowW( L"Static", L"work area", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_MAXIMIZE, 50, 50, 300, 200, 0, 0, 0, 0 );
    ShowWindow( hwnd, SW_MAXIMIZE );
    GetClientRect( hwnd, &window );
    MapWindowPoints( hwnd, 0, (POINT *)&window, 2 );
    /* a limited user, as on an installed system, has no right to make keys there */
    err = RegCreateKeyExW( HKEY_LOCAL_MACHINE, L"Software\\Wine\\WorkAreaProbe", 0, NULL, REG_OPTION_VOLATILE, KEY_WRITE, NULL, &key, NULL );
    ok = tray.top > 0 && work.bottom == tray.top && window.bottom <= tray.top;
    printf( "%s %d bit: taskbar at %ld, work area to %ld, a maximized window's inside to %ld (keys below HKLM\\Software\\Wine: %s)\n", ok ? "PASS" : "FAIL",
            (int)sizeof(void *) * 8, tray.top, work.bottom, window.bottom,
            err ? "not writable" : "writable" );
    return !ok;
}
