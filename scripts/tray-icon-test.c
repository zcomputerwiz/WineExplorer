/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * tray-icon-test: src/include/wextray.h, which keeps the shell's icons in the notification area, against a taskbar of the test's
 * own that is late, refuses, loses its icons or starts again (scripts/tray-icon-check.sh).
 */
#include <stdio.h>
#include "wextray.h"

#define WM_ICON (WM_APP + 1)
#define TIMER   77

static struct wex_tray_icon icon;
static int failures, refuse, asked, have, balloons, updates;
static DWORD last_message;

static void check( BOOL ok, const char *what )
{
    printf( "%s %s (have %d, asked %d, added %d)\n", ok ? "PASS" : "FAIL", what, have, asked, icon.added );
    if (!ok) failures++;
}

/* the taskbar: an icon is added once, and only one that is there can be changed */
static LRESULT CALLBACK taskbar_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    const COPYDATASTRUCT *data = (const COPYDATASTRUCT *)lparam;

    if (msg != WM_COPYDATA) return DefWindowProcW( hwnd, msg, wparam, lparam );
    asked++;
    last_message = data->dwData;
    if (refuse > 0) { refuse--; return FALSE; }
    switch (data->dwData)
    {
    case NIM_ADD:    if (have) return FALSE; have = 1; break;
    case NIM_MODIFY: if (!have) return FALSE; break;
    case NIM_DELETE: if (!have) return FALSE; have = 0; break;
    }
    return TRUE;
}

static LRESULT CALLBACK owner_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (wex_tray_again( &icon, msg, wparam ))
    {
        updates++;
        wex_tray_show( &icon );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 50, QS_ALLINPUT );
    }
}

int main( void )
{
    WNDCLASSW bar = { .lpfnWndProc = taskbar_proc, .lpszClassName = L"Shell_TrayWnd" };
    WNDCLASSW owner = { .lpfnWndProc = owner_proc, .lpszClassName = L"WexTrayTest" };
    HWND hwnd, taskbar;

    setvbuf( stdout, NULL, _IONBF, 0 );
    RegisterClassW( &bar );
    RegisterClassW( &owner );
    taskbar = CreateWindowExW( WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"Shell_TrayWnd", NULL, WS_POPUP | WS_VISIBLE, 0, 0, 10, 10, NULL, NULL, NULL, NULL );
    hwnd = CreateWindowW( L"WexTrayTest", NULL, WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, NULL, NULL );
    if (FindWindowW( L"Shell_TrayWnd", NULL ) != taskbar) { printf( "SKIP another taskbar is in front\n" ); return 2; }
    wex_tray_init( &icon, hwnd, 1, WM_ICON, TIMER );
    icon.nid.hIcon = LoadIconW( NULL, (const WCHAR *)IDI_APPLICATION );
    lstrcpyW( icon.nid.szTip, L"tip" );

    refuse = 4;   /* the first add, and the first retry's */
    check( !wex_tray_show( &icon ) && !icon.added, "a refused icon does not count as shown" );
    pump( 1000 );
    check( !updates, "it is not tried again at once" );
    pump( 4000 );
    check( have && icon.added && updates == 2, "it is tried again until the taskbar takes it" );
    asked = 0;
    pump( 2500 );
    check( !asked, "and then no more" );
    lstrcpyW( icon.nid.szTip, L"another" );
    check( wex_tray_show( &icon ) && asked == 1 && last_message == NIM_MODIFY, "a new tip changes it" );
    have = 0;
    check( wex_tray_show( &icon ) && have, "an icon that the taskbar has lost is added again" );
    have = 0;
    SendMessageW( hwnd, RegisterWindowMessageW( L"TaskbarCreated" ), 0, 0 );
    check( have && icon.added, "a new taskbar gets it" );
    SendMessageW( hwnd, RegisterWindowMessageW( L"TaskbarCreated" ), 0, 0 );
    check( have && icon.added, "a taskbar that has it already keeps it" );
    refuse = 2;
    balloons += wex_tray_balloon( &icon, L"title", L"text", NIIF_INFO );
    check( !balloons && !(icon.nid.uFlags & NIF_INFO), "a balloon that was not shown is told" );
    check( wex_tray_balloon( &icon, L"title", L"text", NIIF_INFO ), "and one that was" );
    wex_tray_hide( &icon );
    check( !have && !icon.added, "hidden" );
    refuse = 2;
    wex_tray_show( &icon );
    wex_tray_hide( &icon );
    updates = 0;
    pump( 2500 );
    SendMessageW( hwnd, RegisterWindowMessageW( L"TaskbarCreated" ), 0, 0 );
    check( !updates && !have, "a hidden icon does not come back" );
    printf( "tray-icon-test=%s\n", failures ? "FAIL" : "PASS" );
    return failures != 0;
}
