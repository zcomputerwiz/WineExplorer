/*
 * hung-program-probe.c: a program that does not answer must not stop the desktop (BGFX-72). Its window is minimized or not when it stops
 * answering for five seconds; then its button in the taskbar is clicked, Alt+Tab goes to it, "Show Desktop" is asked for.
 * Each time the Start menu has to open meanwhile; and, without the Start menu in between, the window has to come up (or go) when the
 * program answers again. One line for each check, "end" last. "hang" as the argument: the program itself.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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
#include <windows.h>
#include <stdio.h>

#define HANG_MS 5000

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_APP) { Sleep( HANG_MS ); return 0; }
    if (msg == WM_DESTROY) PostQuitMessage( 0 );
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static int hang( void )
{
    WNDCLASSW cls = { 0, proc, 0, 0, GetModuleHandleW( NULL ), NULL, NULL, (HBRUSH)(COLOR_WINDOW + 1), NULL, L"hung probe" };
    MSG msg;

    RegisterClassW( &cls );
    CreateWindowW( cls.lpszClassName, L"hung probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 150, 400, 300, NULL, NULL, cls.hInstance, NULL );
    while (GetMessageW( &msg, NULL, 0, 0 )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
    return 0;
}

static HWND tray, target;

static void report( BOOL ok, const char *what, DWORD ms )
{
    printf( "%s %s (%lu ms)\n", ok ? "PASS" : "FAIL", what, ms );
    fflush( stdout );
}

static void key( WORD vk, BOOL up )
{
    INPUT in = { INPUT_KEYBOARD };
    in.ki.wVk = vk; in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    SendInput( 1, &in, sizeof(in) );
    Sleep( 60 );
}

static BOOL CALLBACK find_list( HWND hwnd, LPARAM list )
{
    WCHAR name[40];

    GetClassNameW( hwnd, name, ARRAYSIZE(name) );
    if (!wcscmp( name, L"MSTaskListWClass" )) *(HWND *)list = hwnd;
    return !*(HWND *)list;
}

static void click( int x, int y )
{
    INPUT in = { INPUT_MOUSE };

    SetCursorPos( x, y );
    Sleep( 200 );
    in.mi.dwFlags = MOUSEEVENTF_LEFTDOWN; SendInput( 1, &in, sizeof(in) );
    Sleep( 60 );
    in.mi.dwFlags = MOUSEEVENTF_LEFTUP; SendInput( 1, &in, sizeof(in) );
}

/* its button is the only one: the first in the list of windows */
static void click_button( void )
{
    HWND list = NULL;
    RECT rect;

    EnumChildWindows( tray, find_list, (LPARAM)&list );
    if (!list || !GetWindowRect( list, &rect )) { printf( "FAIL no list of windows in the taskbar\n" ); return; }
    click( rect.left + 40, (rect.top + rect.bottom) / 2 );
}

static void alt_tab( void ) { key( VK_MENU, FALSE ); key( VK_TAB, FALSE ); key( VK_TAB, TRUE ); key( VK_MENU, TRUE ); }
static void show_desktop( void ) { key( VK_LWIN, FALSE ); key( 'D', FALSE ); key( 'D', TRUE ); key( VK_LWIN, TRUE ); }

static BOOL start_menu(void)
{
    HWND menu = FindWindowW( L"WineStartMenuWnd", NULL );
    return menu && IsWindowVisible( menu );
}

static void one( const char *what, void (*act)(void), BOOL iconic, BOOL menu )
{
    DWORD start, ms;
    DWORD_PTR res;
    char text[200];
    int i;

    ShowWindow( target, iconic ? SW_MINIMIZE : SW_RESTORE );
    Sleep( 500 );
    if (!iconic)         /* active, as a user makes it so */
    {
        RECT rect;
        GetWindowRect( target, &rect );
        click( (rect.left + rect.right) / 2, rect.bottom - 30 );
    }
    Sleep( 500 );
    if (!iconic && GetForegroundWindow() != target) printf( "FAIL %s: the window is not the active one at the start\n", what );
    PostMessageW( target, WM_APP, 0, 0 );
    Sleep( 200 );
    start = GetTickCount();
    act();
    if (menu)
    {
        Sleep( 700 );        /* the shell has the input now */
        /* A program that waits for another still answers messages that are sent to it, but takes no input: so the Start menu has to open. */
        key( VK_LWIN, FALSE ); key( VK_LWIN, TRUE );
        while (!start_menu() && GetTickCount() - start < 20000) Sleep( 20 );
        ms = GetTickCount() - start;
        key( VK_ESCAPE, FALSE ); key( VK_ESCAPE, TRUE );
        snprintf( text, sizeof(text), "%s: the Start menu opens while the program hangs", what );
        report( ms < 3500, text, ms );
        SendMessageTimeoutW( target, WM_NULL, 0, 0, SMTO_NORMAL, 20000, &res );
        Sleep( 500 );
        return;
    }
    /* the program goes on: what was asked for happens */
    SendMessageTimeoutW( target, WM_NULL, 0, 0, SMTO_NORMAL, 20000, &res );
    for (i = 0; i < 40 && (!IsIconic( target )) != iconic; i++) Sleep( 50 );
    snprintf( text, sizeof(text), "%s: afterwards the window is %s", what, iconic ? "up" : "minimized" );
    report( (!IsIconic( target )) == iconic, text, GetTickCount() - start );
    if (iconic)
    {
        for (i = 0; i < 40 && GetForegroundWindow() != target; i++) Sleep( 50 );
        snprintf( text, sizeof(text), "%s: and it is the active one", what );
        report( GetForegroundWindow() == target, text, GetTickCount() - start );
    }
}

static void check( const char *what, void (*act)(void), BOOL iconic )
{
    one( what, act, iconic, FALSE );
    one( what, act, iconic, TRUE );
}

int wmain( int argc, WCHAR **argv )
{
    WCHAR path[MAX_PATH], line[MAX_PATH + 20];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    int i;

    if (argc > 1) return hang();
    GetModuleFileNameW( NULL, path, MAX_PATH );
    swprintf( line, ARRAYSIZE(line), L"\"%ls\" hang", path );
    CreateProcessW( NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
    for (i = 0; i < 100 && !(target = FindWindowW( L"hung probe", NULL )); i++) Sleep( 100 );
    tray = FindWindowW( L"Shell_TrayWnd", NULL );
    if (!target || !tray) { printf( "FAIL no window (%p) or no taskbar (%p)\nend\n", target, tray ); return 1; }
    Sleep( 1500 );
    check( "taskbar button, minimized", click_button, TRUE );
    check( "taskbar button, active", click_button, FALSE );
    check( "Alt+Tab", alt_tab, TRUE );
    check( "Show Desktop", show_desktop, FALSE );
    TerminateProcess( pi.hProcess, 0 );
    puts( "end" );
    return 0;
}
