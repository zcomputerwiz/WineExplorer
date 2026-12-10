/*
 * dwm-effects-probe: windows with a rounded corner, a drop shadow and a system backdrop at known places, for the X11
 * composer's before/after pixel comparison (scripts/wexbuild-root/x11-effects-compare.sh)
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

/* Six 220x150 windows, nothing moving: row 1 (y 40): a rounded corner (x 40), a small rounded corner with Acrylic
 * (290), no rounding with Mica (540); row 2 (y 240): a red popup with a class drop shadow (40), the same with a
 * rounded corner (290), a dark framed window with rounded corners (540). The popups' client areas are solid red so
 * that the corners and the shadow are what differs. ARGUMENT: the seconds to stay (default 40).
 * Build: x86_64-w64-mingw32-gcc -municode -mwindows -o dwm-effects-probe.exe dwm-effects-probe.c
 *        -luser32 -lgdi32 -ldwmapi */

#include <windows.h>
#include <dwmapi.h>
#include <stdlib.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

int WINAPI wWinMain( HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show )
{
    static const struct { int x, y; BOOL popup, dark; DWORD corner, backdrop; } windows[] =
    {
        {  40,  40, FALSE, FALSE, 2, 0 },   /* DWMWCP_ROUND */
        { 290,  40, FALSE, FALSE, 3, 3 },   /* DWMWCP_ROUNDSMALL, Acrylic */
        { 540,  40, FALSE, FALSE, 1, 2 },   /* DWMWCP_DONOTROUND, Mica */
        {  40, 240, TRUE,  FALSE, 0, 0 },   /* a popup with CS_DROPSHADOW */
        { 290, 240, TRUE,  FALSE, 2, 0 },   /* the same, rounded */
        { 540, 240, FALSE, TRUE,  2, 0 },   /* dark, rounded */
    };
    MARGINS margins = { -1, -1, -1, -1 };
    WNDCLASSW frame = { 0 }, popup = { 0 };
    MSG msg;
    DWORD i, deadline = GetTickCount() + (cmdline && *cmdline ? _wtoi( cmdline ) : 40) * 1000;

    frame.lpfnWndProc   = DefWindowProcW;
    frame.hInstance     = inst;
    frame.hbrBackground = (HBRUSH)GetStockObject( BLACK_BRUSH );
    frame.lpszClassName = L"DwmEffectsProbe";
    RegisterClassW( &frame );
    popup = frame;
    popup.style         = CS_DROPSHADOW;
    popup.hbrBackground = CreateSolidBrush( RGB(255, 0, 0) );
    popup.lpszClassName = L"DwmEffectsProbePopup";
    RegisterClassW( &popup );
    for (i = 0; i < ARRAYSIZE(windows); i++)
    {
        HWND hwnd = CreateWindowExW( windows[i].popup ? WS_EX_TOOLWINDOW : 0,
                                     windows[i].popup ? popup.lpszClassName : frame.lpszClassName, L"effects",
                                     windows[i].popup ? WS_POPUP : WS_OVERLAPPEDWINDOW,
                                     windows[i].x, windows[i].y, 220, 150, NULL, NULL, inst, NULL );

        if (!windows[i].popup) DwmExtendFrameIntoClientArea( hwnd, &margins );
        if (windows[i].dark)
        {
            BOOL dark = TRUE;
            DwmSetWindowAttribute( hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark) );
        }
        if (windows[i].corner)
            DwmSetWindowAttribute( hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &windows[i].corner, sizeof(DWORD) );
        if (windows[i].backdrop)
            DwmSetWindowAttribute( hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &windows[i].backdrop, sizeof(DWORD) );
        ShowWindow( hwnd, SW_SHOWNORMAL );
        UpdateWindow( hwnd );
    }
    while (GetTickCount() < deadline)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 50 );
    }
    return 0;
}
