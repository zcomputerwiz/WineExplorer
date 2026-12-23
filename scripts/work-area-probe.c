/*
 * The work area as this program sees it when it starts, and where its maximized window ends (x11-work-area.sh, BINT-74)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <stdio.h>

int wmain(void)
{
    RECT tray = {0}, work, window;
    HWND hwnd;
    HKEY key;
    LONG err;
    BOOL ok;
    int i;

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
