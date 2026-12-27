/*
 * What a running program sees when a theme turns the desktop effects on or off (scripts/wexbuild-root/theme-effects.sh).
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

/* theme-effects-probe.exe watch OUT.txt X Y [glass]   a window of 300 x 200; a line whenever something changes:
 *       composition, frame (the DWM draws the frame), alpha (glass), light (programs shall be light), and how often
 *       WM_DWMCOMPOSITIONCHANGED and WM_SETTINGCHANGE "ImmersiveColorSet" came, and the lower edge of the visible window (a theme
 *       with a higher title bar makes an open window higher); glass: a sheet of glass with
 *       Mica behind it, as Notepad's; it asks once, at its start
 *   press TITLE ID    clicks a control of a dialog
 *   state TITLE ID    "enabled 1 checked 0"
 *   gone TITLE        waits until the dialog is closed
 *   heavy SECONDS     six large sheets of blurred glass one above the other; the uppermost moves
 *   count WHAT N      N times WHAT, with the thread's number before it: "query" (DwmIsCompositionEnabled), "caption" (a window's
 *       frame painted) or "none"; the log of "wineserver -d" then has the requests of that thread */

#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>

static int changed, colors;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_DWMCOMPOSITIONCHANGED) changed++;
    if (msg == WM_SETTINGCHANGE && lp && !wcscmp( (WCHAR *)lp, L"ImmersiveColorSet" )) colors++;
    if (msg == WM_DESTROY) PostQuitMessage( 0 );
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static int watch( int argc, WCHAR **argv )
{
    WNDCLASSW cls = { 0, proc, 0, 0, NULL, NULL, LoadCursorW( NULL, (WCHAR *)IDC_ARROW ), (HBRUSH)(COLOR_WINDOW + 1), NULL, L"effects probe" };
    char line[200], old[200] = "";
    MSG msg;
    HWND hwnd;
    FILE *out;

    if (!(out = _wfopen( argv[2], L"w" ))) return 1;
    setvbuf( out, NULL, _IONBF, 0 );
    if (argc > 5) cls.hbrBackground = GetStockObject( BLACK_BRUSH );
    RegisterClassW( &cls );
    hwnd = CreateWindowW( cls.lpszClassName, L"effects probe", WS_OVERLAPPEDWINDOW, _wtoi( argv[3] ), _wtoi( argv[4] ), 300, 200, 0, 0, 0, NULL );
    if (argc > 5)
    {
        MARGINS margins = { -1, -1, -1, -1 };
        DWORD mica = 2;   /* DWMSBT_MAINWINDOW */
        DwmExtendFrameIntoClientArea( hwnd, &margins );
        DwmSetWindowAttribute( hwnd, 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &mica, sizeof(mica) );
    }
    ShowWindow( hwnd, SW_SHOWNOACTIVATE );
    for (;;)
    {
        DWORD light = 9, size = sizeof(light);
        BOOL on = FALSE;
        RECT rect;

        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
        {
            if (msg.message == WM_QUIT) return 0;
            DispatchMessageW( &msg );
        }
        DwmIsCompositionEnabled( &on );
        RegGetValueW( HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                      RRF_RT_REG_DWORD, NULL, &light, &size );
        if (DwmGetWindowAttribute( hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect) )) GetWindowRect( hwnd, &rect );
        sprintf( line, "composition %d frame %d alpha %d light %lu changed %d colors %d bottom %ld\n", on, !!GetPropW( hwnd, L"__wine_dwm_frame" ),
                 !!GetPropW( hwnd, L"__wine_dwm_alpha" ), light, changed, colors, rect.bottom );
        if (strcmp( line, old )) fputs( strcpy( old, line ), out );
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 100, QS_ALLINPUT );
    }
}

static int count( const WCHAR *what, int n )
{
    WNDCLASSW cls = { 0, proc, 0, 0, NULL, NULL, NULL, (HBRUSH)(COLOR_WINDOW + 1), NULL, L"effects probe" };
    DWORD start;
    BOOL on;
    HWND hwnd;
    MSG msg;

    RegisterClassW( &cls );
    hwnd = CreateWindowW( cls.lpszClassName, L"effects probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 300, 200, 0, 0, 0, NULL );
    for (start = GetTickCount(); GetTickCount() - start < 3000; Sleep( 10 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    printf( "%04lx\n", GetCurrentThreadId() );
    fflush( stdout );
    SetLastError( 0 );
    for (start = GetTickCount(); n > 0; n--)
    {
        if (!wcscmp( what, L"query" )) DwmIsCompositionEnabled( &on );
        else if (!wcscmp( what, L"caption" )) RedrawWindow( hwnd, NULL, 0, RDW_FRAME | RDW_INVALIDATE | RDW_NOCHILDREN | RDW_UPDATENOW );
    }
    printf( "%lu ms\n", GetTickCount() - start );
    fflush( stdout );
    TerminateProcess( GetCurrentProcess(), 0 );
    return 0;
}

static int heavy( int seconds )
{
    WNDCLASSW cls = { 0, proc, 0, 0, NULL, NULL, NULL, GetStockObject( BLACK_BRUSH ), NULL, L"effects probe" };
    DWORD start, acrylic = 3;   /* DWMSBT_TRANSIENTWINDOW */
    MARGINS margins = { -1, -1, -1, -1 };
    HWND hwnd = 0;
    MSG msg;
    int i;

    RegisterClassW( &cls );
    for (i = 0; i < 6; i++)
    {
        hwnd = CreateWindowW( cls.lpszClassName, L"effects probe", WS_OVERLAPPEDWINDOW, 40 + 10 * i, 40 + 10 * i, 1100, 600, 0, 0, 0, NULL );
        DwmExtendFrameIntoClientArea( hwnd, &margins );
        DwmSetWindowAttribute( hwnd, 38 /* DWMWA_SYSTEMBACKDROP_TYPE */, &acrylic, sizeof(acrylic) );
        ShowWindow( hwnd, SW_SHOWNOACTIVATE );
    }
    for (start = GetTickCount(), i = 0; GetTickCount() - start < seconds * 1000; Sleep( 10 ), i++)
    {
        if (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        SetWindowPos( hwnd, 0, 60 + i % 60, 100, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
    }
    TerminateProcess( GetCurrentProcess(), 0 );
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    HWND dialog, control = 0;
    int i;

    if (argc > 4 && !wcscmp( argv[1], L"watch" )) return watch( argc, argv );
    if (argc < 3) return 2;
    if (!wcscmp( argv[1], L"heavy" )) return heavy( _wtoi( argv[2] ) );
    if (!wcscmp( argv[1], L"count" )) return count( argv[2], argc > 3 ? _wtoi( argv[3] ) : 0 );
    for (i = 0; i < 60; i++, Sleep( 250 ))
    {
        dialog = FindWindowW( (WCHAR *)WC_DIALOG, argv[2] );
        if (!wcscmp( argv[1], L"gone" )) { if (!dialog) return 0; continue; }
        if (!dialog || argc < 4) continue;
        if (!(control = GetDlgItem( dialog, _wtoi( argv[3] ) )))   /* on a page of a property sheet */
        {
            HWND page = 0;
            while (!control && (page = FindWindowExW( dialog, page, (WCHAR *)WC_DIALOG, NULL )))
                if (IsWindowVisible( page )) control = GetDlgItem( page, _wtoi( argv[3] ) );
        }
        if (control) break;
    }
    if (!control) { printf( "none\n" ); return 1; }
    if (!wcscmp( argv[1], L"press" )) PostMessageW( control, BM_CLICK, 0, 0 );
    else printf( "enabled %d checked %d\n", IsWindowEnabled( control ), (int)SendMessageW( control, BM_GETCHECK, 0, 0 ) );
    return 0;
}
