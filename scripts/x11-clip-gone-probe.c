/*
 * Copyright 2026 WineExplorer contributors
 *
 * x11-clip-gone-probe.c: programs that confine the cursor on a desktop whose manager (explorer.exe) has gone (B278)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty
 * of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * x11-clip-gone-probe.exe stays|closed|killed thread|program|stored: makes a desktop, whose manager comes with the first
 * window. "stays": the manager still runs; "closed": the last window has gone and the manager with it; "killed": it is ended.
 * Then a window is shown and the cursor confined and let go: by another thread, by another program, or ("stored") by the
 * first thread, which knows the clip window from before, while another program shows a window. x11-clip-gone.sh looks at the X
 * windows in the meantime; each line of the output that begins with "at " is a time to look, 1.5 seconds long.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HDESK handles[3];
static HANDLE manager, ready, go_on;

static void say( const char *text )
{
    printf( "%s\n", text );
    fflush( stdout );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 10 );
    }
}

static HWND show( HDESK desktop, int x, BOOL activate )
{
    HWND hwnd;

    if (!SetThreadDesktop( desktop )) { printf( "FAIL SetThreadDesktop %lu\n", GetLastError() ); return 0; }
    hwnd = CreateWindowExW( WS_EX_TOPMOST | (activate ? 0 : WS_EX_NOACTIVATE), L"static", L"clip gone", WS_POPUP, x, 0,
                            200, 200, 0, 0, 0, NULL );
    ShowWindow( hwnd, activate ? SW_SHOW : SW_SHOWNOACTIVATE );
    SwitchDesktop( desktop );
    if (activate) SetForegroundWindow( hwnd );
    pump( 300 );
    printf( "window %p clip %p\n", GetPropW( hwnd, L"__wine_x11_whole_window" ),
            GetPropW( GetDesktopWindow(), L"__wine_x11_clip_window" ) );
    fflush( stdout );
    return hwnd;
}

static void clip( HWND hwnd )
{
    RECT rect = { 10, 10, 60, 70 };

    SetForegroundWindow( hwnd );
    say( "at focus" );  /* no window manager here: the script gives the X window the focus */
    pump( 1500 );
    ClipCursor( &rect );
    say( "at clipped" );
    pump( 1500 );
    ClipCursor( NULL );
    say( "at released" );
    pump( 1500 );
}

static DWORD WINAPI first( void *stored )
{
    HWND hwnd = show( handles[0], 0, TRUE );
    DWORD pid = 0;

    GetWindowThreadProcessId( GetDesktopWindow(), &pid );
    if (!(manager = OpenProcess( SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid ))) printf( "FAIL no manager: %lu\n", GetLastError() );
    if (stored)
    {
        SetEvent( ready );
        while (MsgWaitForMultipleObjects( 1, &go_on, FALSE, INFINITE, QS_ALLINPUT ) == WAIT_OBJECT_0 + 1) pump( 10 );
        clip( hwnd );
    }
    DestroyWindow( hwnd );
    return 0;
}

static DWORD WINAPI second( void *arg )
{
    HWND hwnd = show( handles[1], 0, TRUE );

    if (hwnd) clip( hwnd );
    DestroyWindow( hwnd );
    return 0;
}

int main( int argc, char **argv )
{
    HDESK old = GetThreadDesktop( GetCurrentThreadId() );
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 50], exe[MAX_PATH];
    BOOL stored;
    HANDLE thread;
    DWORD code = 0;
    WCHAR name[40];
    int i;

    if (argc < 3) return 2;
    if (!strcmp( argv[1], "child" ) || !strcmp( argv[1], "quiet" ))  /* the other program; it has the desktop's handle */
    {
        handles[1] = (HDESK)(ULONG_PTR)strtoul( argv[2], NULL, 16 );
        if (!strcmp( argv[1], "child" )) second( NULL );
        else if (show( handles[1], 300, FALSE )) pump( 6000 );
        say( "END program" );
        return 0;
    }
    stored = !strcmp( argv[2], "stored" );
    ready = CreateEventW( NULL, FALSE, FALSE, NULL );
    go_on = CreateEventW( NULL, FALSE, FALSE, NULL );
    wsprintfW( name, L"clipgone%lu", GetCurrentProcessId() );
    handles[2] = CreateDesktopW( name, NULL, NULL, 0, GENERIC_ALL, NULL );
    for (i = 0; i < 2; i++) handles[i] = OpenDesktopW( name, 0, FALSE, GENERIC_ALL );
    if (!handles[0] || !handles[1]) { say( "FAIL no desktop" ); return 1; }

    thread = CreateThread( NULL, 0, first, stored ? &stored : NULL, 0, NULL );
    WaitForSingleObject( stored ? ready : thread, INFINITE );
    if (!strcmp( argv[1], "killed" )) TerminateProcess( manager, 1 );
    if (strcmp( argv[1], "stays" ))
    {
        if (WaitForSingleObject( manager, 10000 )) { say( "FAIL the manager is still there" ); return 1; }
        Sleep( 500 );  /* and the X server knows */
    }
    if (!strcmp( argv[2], "thread" ))
        WaitForSingleObject( CreateThread( NULL, 0, second, NULL, 0, NULL ), INFINITE );
    else
    {
        GetModuleFileNameA( NULL, exe, MAX_PATH );
        sprintf( cmd, "\"%s\" %s %lx", exe, stored ? "quiet" : "child", (DWORD)(ULONG_PTR)handles[1] );
        SetHandleInformation( handles[1], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT );
        if (!CreateProcessA( NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi )) { say( "FAIL no program" ); return 1; }
        if (stored)
        {
            Sleep( 2000 );
            SetEvent( go_on );
            WaitForSingleObject( thread, 20000 );
        }
        WaitForSingleObject( pi.hProcess, 20000 );
        GetExitCodeProcess( pi.hProcess, &code );
    }
    SwitchDesktop( old );
    printf( "END code %lu\n", code );
    fflush( stdout );
    return code;
}
