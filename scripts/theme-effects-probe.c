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
 *       WM_DWMCOMPOSITIONCHANGED and WM_SETTINGCHANGE "ImmersiveColorSet" came; glass: a sheet of glass with
 *       Mica behind it, as Notepad's; it asks once, at its start
 *   press TITLE ID    clicks a control of a dialog
 *   state TITLE ID    "enabled 1 checked 0"
 *   gone TITLE        waits until the dialog is closed */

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

        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
        {
            if (msg.message == WM_QUIT) return 0;
            DispatchMessageW( &msg );
        }
        DwmIsCompositionEnabled( &on );
        RegGetValueW( HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                      RRF_RT_REG_DWORD, NULL, &light, &size );
        sprintf( line, "composition %d frame %d alpha %d light %lu changed %d colors %d\n", on, !!GetPropW( hwnd, L"__wine_dwm_frame" ),
                 !!GetPropW( hwnd, L"__wine_dwm_alpha" ), light, changed, colors );
        if (strcmp( line, old )) fputs( strcpy( old, line ), out );
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 100, QS_ALLINPUT );
    }
}

int wmain( int argc, WCHAR **argv )
{
    HWND dialog, control = 0;
    int i;

    if (argc > 4 && !wcscmp( argv[1], L"watch" )) return watch( argc, argv );
    if (argc < 3) return 2;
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
