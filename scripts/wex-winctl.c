/*
 * wex-winctl: show, move and report a top-level window by its title, for headless placement tests
 *
 * Copyright 2026 WineExplorer contributors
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/* wex-winctl monitors                 one line per monitor: left top right bottom (virtual-screen pixels)
 * wex-winctl tray-rect                the taskbar: left top right bottom
 * wex-winctl TITLE state              window and client rectangles, and min/max/normal; exit 1 if there is none
 * wex-winctl TITLE max | restore      ShowWindow(SW_MAXIMIZE / SW_RESTORE)
 * wex-winctl TITLE full | unfull      full screen as games do it (caption and thick frame off, SetWindowPos to its whole monitor) and back
 * wex-winctl TITLE click              where scale-window-probe.exe was clicked last (client area), "none"; forgets it
 * wex-winctl TITLE smax | srestore   PostMessage(WM_SYSCOMMAND, SC_MAXIMIZE / SC_RESTORE): what the caption buttons send
 * wex-winctl TITLE move X Y           SetWindowPos to X,Y (window rectangle, size kept)
 * wex-winctl TITLE grow DX DY         SetWindowPos larger by DX,DY at the same top left
 * wex-winctl TITLE place X Y DX DY    SetWindowPos to X,Y and larger by DX,DY at once
 * Build: x86_64-w64-mingw32-gcc -municode -O2 -o wex-winctl.exe scripts/wex-winctl.c -luser32 -ladvapi32 -lgdi32 */

#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdio.h>

static BOOL CALLBACK monitor_proc( HMONITOR mon, HDC hdc, RECT *rect, LPARAM lp )
{
    printf( "%ld %ld %ld %ld\n", rect->left, rect->top, rect->right, rect->bottom );
    return TRUE;
}

int wmain( int argc, WCHAR **argv )
{
    RECT win, client;
    POINT origin = {0, 0};
    HWND hwnd;

    /* physical pixels, as the screenshots are */
    SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    if (argc >= 2 && !wcscmp( argv[1], L"settings" ))
    {
        /* every display device: its state flags and its current and registry modes (position and size) */
        DISPLAY_DEVICEW dev = { sizeof(dev) };
        DWORD i;
        for (i = 0; EnumDisplayDevicesW( NULL, i, &dev, 0 ); i++)
        {
            DEVMODEW cur = { .dmSize = sizeof(cur) }, reg = { .dmSize = sizeof(reg) };
            BOOL a = EnumDisplaySettingsW( dev.DeviceName, ENUM_CURRENT_SETTINGS, &cur );
            BOOL b = EnumDisplaySettingsW( dev.DeviceName, ENUM_REGISTRY_SETTINGS, &reg );
            printf( "%ls flags %#lx current %d at %ld,%ld %lux%lu registry %d at %ld,%ld %lux%lu\n", dev.DeviceName, dev.StateFlags,
                    a, cur.dmPosition.x, cur.dmPosition.y, cur.dmPelsWidth, cur.dmPelsHeight,
                    b, reg.dmPosition.x, reg.dmPosition.y, reg.dmPelsWidth, reg.dmPelsHeight );
        }
        return 0;
    }
    if (argc >= 3 && !wcscmp( argv[1], L"resetmode" ))
    {
        /* resetmode DEVICE: ChangeDisplaySettingsEx( DEVICE, NULL, 0 ), back to the saved mode */
        LONG ret = ChangeDisplaySettingsExW( argv[2], NULL, NULL, 0, NULL );
        printf( "resetmode %ld\n", ret );
        return ret != DISP_CHANGE_SUCCESSFUL;
    }
    if (argc >= 5 && !wcscmp( argv[1], L"setmode" ))
    {
        /* setmode DEVICE W H: a mode of the device (dynamic, not saved), as an application changing the resolution */
        DEVMODEW dm = { .dmSize = sizeof(dm) };
        LONG ret;
        dm.dmPelsWidth = wcstoul( argv[3], NULL, 10 );
        dm.dmPelsHeight = wcstoul( argv[4], NULL, 10 );
        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
        /* optional 5th argument "save": CDS_UPDATEREGISTRY */
        ret = ChangeDisplaySettingsExW( argv[2], &dm, NULL, argc >= 6 && !wcscmp( argv[5], L"save" ) ? CDS_UPDATEREGISTRY : 0, NULL );
        printf( "setmode %ld\n", ret );
        return ret != DISP_CHANGE_SUCCESSFUL;
    }
    if (argc >= 2 && !wcscmp( argv[1], L"monitors" ))
    {
        EnumDisplayMonitors( NULL, NULL, monitor_proc, 0 );
        return 0;
    }
    if (argc >= 2 && !wcscmp( argv[1], L"tray-rect" ))
    {
        /* 30 pixels high with a visual style that draws the taskbar, 28 without one */
        if (!(hwnd = FindWindowW( L"Shell_TrayWnd", NULL )) || !GetWindowRect( hwnd, &win )) { printf( "none\n" ); return 1; }
        printf( "%ld %ld %ld %ld\n", win.left, win.top, win.right, win.bottom );
        return 0;
    }
    if (argc >= 2 && !wcscmp( argv[1], L"tray" ))
    {
        /* how long the taskbar's thread takes to answer (KNOWN_BUGS B209 F1: it must not wait for a hung program) */
        HWND tray = FindWindowW( L"Shell_TrayWnd", NULL );
        DWORD start = GetTickCount();
        DWORD_PTR result;
        BOOL ok;
        if (!tray) { printf( "tray none\n" ); return 1; }
        ok = !!SendMessageTimeoutW( tray, WM_NULL, 0, 0, SMTO_NORMAL, 5000, &result );
        printf( "tray %s %lu ms\n", ok ? "answered" : "timeout", GetTickCount() - start );
        return ok ? 0 : 1;
    }
    if (argc >= 2 && (!wcscmp( argv[1], L"tray-hide" ) || !wcscmp( argv[1], L"tray-show" )))
    {
        /* the taskbar hidden and shown again, as do_hide_systray / do_show_systray do */
        HWND tray = FindWindowW( L"Shell_TrayWnd", NULL );
        if (!tray) { printf( "tray none\n" ); return 1; }
        ShowWindow( tray, !wcscmp( argv[1], L"tray-hide" ) ? SW_HIDE : SW_SHOWNA );
        printf( "tray %s\n", IsWindowVisible( tray ) ? "visible" : "hidden" );
        return 0;
    }
    if (argc >= 4 && !wcscmp( argv[1], L"tray-setting" ))
    {
        /* tray-setting NAME 0|1: a taskbar setting (AutoHide, AlwaysOnTop) written as the properties dialog does, then
         * WM_SETTINGCHANGE to the taskbar (sent: a message with a pointer cannot be posted) */
        HWND tray = FindWindowW( L"Shell_TrayWnd", NULL );
        HKEY key;
        DWORD value = _wtoi( argv[3] );
        if (RegCreateKeyExW( HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Taskbar", 0, NULL, 0,
                             KEY_WRITE, NULL, &key, NULL )) return 1;
        RegSetValueExW( key, argv[2], 0, REG_DWORD, (BYTE *)&value, sizeof(value) );
        RegCloseKey( key );
        if (tray) SendMessageTimeoutW( tray, WM_SETTINGCHANGE, 0, 0, SMTO_ABORTIFHUNG, 5000, NULL );
        return tray ? 0 : 1;
    }
    if (argc >= 2 && !wcscmp( argv[1], L"desk-click" ))
    {
        /* a click on the desktop activates the desktop view: it must stay below every program window (a raise on activation must
         * not bring it up). Prints "desk-below N" (N visible program windows above it, or "desk-top" when none). */
        HWND view = FindWindowW( L"SHELLDLL_DefView", NULL ), w;
        unsigned int above = 0;
        if (!view) { printf( "desk none\n" ); return 1; }
        SetForegroundWindow( view );
        Sleep( 700 );
        for (w = GetTopWindow( NULL ); w && w != view; w = GetWindow( w, GW_HWNDNEXT ))
        {
            WCHAR cls[64] = L"";
            GetClassNameW( w, cls, 64 );
            if (IsWindowVisible( w ) && !(GetWindowLongW( w, GWL_EXSTYLE ) & WS_EX_TOOLWINDOW) && !wcscmp( cls, L"fs_twowin" )) above++;
        }
        if (above) printf( "desk-below %u\n", above ); else printf( "desk-top\n" );
        return 0;
    }
    if (argc >= 2 && !wcscmp( argv[1], L"tray-fsdump" ))
    {
        /* the taskbar's ring of full-screen evaluations (BINT-37), written by the shell on the private message and printed here */
        HWND tray = FindWindowW( L"Shell_TrayWnd", NULL );
        HANDLE file;
        char buf[4096];
        DWORD n;
        WCHAR path[MAX_PATH + 16];
        if (!tray) { printf( "tray none\n" ); return 1; }
        if (!GetTempPathW( MAX_PATH, path )) return 1;
        wcscat( path, L"wex-fs-ring.txt" );
        DeleteFileW( path );
        PostMessageW( tray, 0x8000 + 33, 0xD0D0, 0 );
        Sleep( 700 );
        file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL );
        if (file == INVALID_HANDLE_VALUE) { printf( "no ring file (error %lu)\n", GetLastError() ); return 1; }
        while (ReadFile( file, buf, sizeof(buf), &n, NULL ) && n) fwrite( buf, 1, n, stdout );
        CloseHandle( file );
        return 0;
    }
    if (argc >= 2 && (!wcscmp( argv[1], L"tray-z" ) || !wcscmp( argv[1], L"tray-activate" )))
    {
        /* BINT-26 follow-up: tray-z: whether the taskbar is topmost, whether it is below the foreground window, and the
         * foreground window's title; tray-activate: the taskbar takes the foreground (the Win key, the Start button) */
        HWND tray = FindWindowW( L"Shell_TrayWnd", NULL ), fg = GetForegroundWindow(), w;
        BOOL below = FALSE;
        WCHAR title[128] = L"";
        if (!tray) { printf( "tray none\n" ); return 1; }
        if (!wcscmp( argv[1], L"tray-activate" ))
        {
            SetForegroundWindow( tray );
            Sleep( 500 );
            fg = GetForegroundWindow();
        }
        if (fg != tray) for (w = fg; w; w = GetWindow( w, GW_HWNDNEXT )) if (w == tray) { below = TRUE; break; }
        if (fg) GetWindowTextW( fg, title, sizeof(title) / sizeof(title[0]) );
        printf( "tray %s %s foreground \"%ls\"\n", (GetWindowLongW( tray, GWL_EXSTYLE ) & WS_EX_TOPMOST) ? "topmost" : "notopmost",
                below ? "below" : "above", title );
        return 0;
    }
    if (argc >= 2 && !wcscmp( argv[1], L"tray-alone" ))
    {
        /* no topmost window but the taskbar and what it owns (its tooltips): the state in which a taskbar that wants to be topmost
         * again stayed behind (B408) */
        HWND tray = FindWindowW( L"Shell_TrayWnd", NULL ), w, list[64];
        int n = 0, i;
        for (w = GetTopWindow( NULL ); w && n < 64; w = GetWindow( w, GW_HWNDNEXT ))
            if (w != tray && GetWindow( w, GW_OWNER ) != tray && (GetWindowLongW( w, GWL_EXSTYLE ) & WS_EX_TOPMOST)) list[n++] = w;
        for (i = 0; i < n; i++) SetWindowPos( list[i], HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
        printf( "%d windows are not topmost any more\n", n );
        return 0;
    }
    if (argc >= 3 && !wcscmp( argv[2], L"activate" ))
    {
        HWND target = FindWindowW( NULL, argv[1] );
        if (!target) { printf( "none\n" ); return 1; }
        if (IsIconic( target )) ShowWindow( target, SW_RESTORE );
        SetForegroundWindow( target );
        Sleep( 500 );
        { WCHAR t[128] = L""; HWND f = GetForegroundWindow(); if (f) GetWindowTextW( f, t, 128 ); printf( "foreground \"%ls\"\n", t ); }
        return 0;
    }
    if (argc < 3)
    {
        fprintf( stderr, "usage: wex-winctl monitors | TITLE state | TITLE max | TITLE restore | TITLE min | TITLE move X Y"
                 " | TITLE grow DX DY | TITLE place X Y DX DY\n" );
        return 2;
    }
    if (!(hwnd = FindWindowW( NULL, argv[1] ))) { printf( "none\n" ); return 1; }

    if (!wcscmp( argv[2], L"max" )) ShowWindow( hwnd, SW_MAXIMIZE );
    else if (!wcscmp( argv[2], L"restore" )) ShowWindow( hwnd, SW_RESTORE );
    else if (!wcscmp( argv[2], L"min" )) ShowWindow( hwnd, SW_MINIMIZE );
    else if (!wcscmp( argv[2], L"full" ))
    {
        /* full screen as a game does it (BINT-23): no caption and no thick frame, then the whole screen, so the window covers
         * the monitor and its client area is the whole window; the style is kept for "unfull" */
        LONG_PTR style = GetWindowLongPtrW( hwnd, GWL_STYLE );
        RECT before;
        GetWindowRect( hwnd, &before );
        SetPropW( hwnd, L"wexfsl", (HANDLE)(LONG_PTR)before.left );
        SetPropW( hwnd, L"wexfst", (HANDLE)(LONG_PTR)before.top );
        SetPropW( hwnd, L"wexfsr", (HANDLE)(LONG_PTR)before.right );
        SetPropW( hwnd, L"wexfsb", (HANDLE)(LONG_PTR)before.bottom );
        SetPropW( hwnd, L"wexfs", (HANDLE)(style | 1) );   /* | 1 so that a style of 0 is not "no property" */
        SetWindowLongPtrW( hwnd, GWL_STYLE, style & ~(LONG_PTR)(WS_CAPTION | WS_THICKFRAME) );
        /* as tests/uwp/lab-helpers/fullscreen-control.c does: the window is put on the whole screen by SetWindowPos, it is
         * not maximized again. The screen is the monitor it is on. */
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST ), &mi );
        SetWindowPos( hwnd, NULL, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                      mi.rcMonitor.bottom - mi.rcMonitor.top,
                      SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED );
    }
    else if (!wcscmp( argv[2], L"unfull" ))
    {
        /* back from "full": the style again, and maximized as before */
        LONG_PTR style = (LONG_PTR)GetPropW( hwnd, L"wexfs" );
        RECT saved = { (LONG)(LONG_PTR)GetPropW( hwnd, L"wexfsl" ), (LONG)(LONG_PTR)GetPropW( hwnd, L"wexfst" ),
                       (LONG)(LONG_PTR)GetPropW( hwnd, L"wexfsr" ), (LONG)(LONG_PTR)GetPropW( hwnd, L"wexfsb" ) };
        if (style)
        {
            RemovePropW( hwnd, L"wexfs" );
            SetWindowLongPtrW( hwnd, GWL_STYLE, style & ~(LONG_PTR)1 );
            /* as the helper does: the rectangle from before, the window stays in the maximized state it was in */
            SetWindowPos( hwnd, NULL, saved.left, saved.top, saved.right - saved.left, saved.bottom - saved.top,
                          SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED );
        }
    }
    else if (!wcscmp( argv[2], L"topmost" ) || !wcscmp( argv[2], L"notopmost" ))
        SetWindowPos( hwnd, !wcscmp( argv[2], L"topmost" ) ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                      SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
    else if (!wcscmp( argv[2], L"switch" ))
    {
        /* as Alt+Tab does: the window gets the foreground from another process */
        unsigned int before = 0, after = 0;
        HWND w;
        for (w = GetWindow( hwnd, GW_HWNDPREV ); w; w = GetWindow( w, GW_HWNDPREV ))
            if (IsWindowVisible( w ) && !(GetWindowLongW( w, GWL_EXSTYLE ) & WS_EX_TOPMOST)) before++;
        SwitchToThisWindow( hwnd, TRUE );
        Sleep( 700 );
        for (w = GetWindow( hwnd, GW_HWNDPREV ); w; w = GetWindow( w, GW_HWNDPREV ))
            if (IsWindowVisible( w ) && !(GetWindowLongW( w, GWL_EXSTYLE ) & WS_EX_TOPMOST)) after++;
        printf( "switch: visible non-topmost windows above the target: before %u, after %u, foreground %s\n", before, after,
                GetForegroundWindow() == hwnd ? "target" : "other" );
        return 0;
    }
    else if (!wcscmp( argv[2], L"exstyle" ))
    {
        printf( "%s\n", (GetWindowLongW( hwnd, GWL_EXSTYLE ) & WS_EX_TOPMOST) ? "topmost" : "notopmost" );
        return 0;
    }
    else if (!wcscmp( argv[2], L"smax" )) PostMessageW( hwnd, WM_SYSCOMMAND, SC_MAXIMIZE, 0 );
    else if (!wcscmp( argv[2], L"srestore" )) PostMessageW( hwnd, WM_SYSCOMMAND, SC_RESTORE, 0 );
    else if (!wcscmp( argv[2], L"click" ))
    {
        DWORD pos = (DWORD)(ULONG_PTR)RemovePropW( hwnd, L"wexclick" );
        if (pos) printf( "%lu %lu\n", pos & 0x7fff, pos >> 16 & 0x7fff );
        else printf( "none\n" );
    }
    else if (!wcscmp( argv[2], L"move" ) && argc >= 5)
        SetWindowPos( hwnd, NULL, _wtoi( argv[3] ), _wtoi( argv[4] ), 0, 0,
                      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
    else if (!wcscmp( argv[2], L"grow" ) && argc >= 5)
    {
        /* a program's own resize by DX, DY pixels at the same top left (RESNAP: the intent and the untagged answer) */
        GetWindowRect( hwnd, &win );
        SetWindowPos( hwnd, NULL, 0, 0, win.right - win.left + _wtoi( argv[3] ), win.bottom - win.top + _wtoi( argv[4] ),
                      SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE );
    }
    else if (!wcscmp( argv[2], L"place" ) && argc >= 7)
    {
        /* a move to X,Y and a resize by DX, DY in one SetWindowPos (RESNAP review G1: a stale size at the new place) */
        GetWindowRect( hwnd, &win );
        SetWindowPos( hwnd, NULL, _wtoi( argv[3] ), _wtoi( argv[4] ), win.right - win.left + _wtoi( argv[5] ),
                      win.bottom - win.top + _wtoi( argv[6] ), SWP_NOZORDER | SWP_NOACTIVATE );
    }
    else if (wcscmp( argv[2], L"state" )) { fprintf( stderr, "unknown command\n" ); return 2; }

    GetWindowRect( hwnd, &win );
    GetClientRect( hwnd, &client );
    ClientToScreen( hwnd, &origin );
    printf( "window %ld %ld %ld %ld client %ld %ld %ld %ld %s\n", win.left, win.top, win.right, win.bottom,
            origin.x, origin.y, origin.x + client.right, origin.y + client.bottom,
            IsIconic( hwnd ) ? "min" : IsZoomed( hwnd ) ? "max" : "normal" );
    return 0;
}
