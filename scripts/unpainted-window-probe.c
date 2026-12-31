/*
 * unpainted-window-probe.c: what the screen shows of a window that has been shown and has not painted yet (BGFX-73). A green window lies
 * behind; over it comes a popup that takes WM_ERASEBKGND and WM_PAINT without drawing, as Chromium's menus do before they become
 * layered windows. The colour in its middle after some times; then it is made a layered one, and gets a half transparent red picture.
 * Also with a class that has a brush, and with a program that paints only a corner. Windows 11 (2026-12-31) shows what lies behind until
 * something is drawn; a window with a title bar is white there at first. PASS or FAIL for each case, by that.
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

static BOOL own_erase;     /* the popup takes WM_ERASEBKGND itself */
static int failed;

static void verdict( BOOL ok )
{
    printf( " %s\n", ok ? "PASS" : "FAIL" );
    fflush( stdout );
    if (!ok) failed++;
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_ERASEBKGND && own_erase && GetWindow( hwnd, GW_OWNER )) return 1;
    if (msg == WM_PAINT) { ValidateRect( hwnd, NULL ); return 0; }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 1 );
    } while ((int)(end - GetTickCount()) > 0);
}

static COLORREF screen( int x, int y )
{
    HDC dc = GetDC( NULL );
    COLORREF color = GetPixel( dc, x, y );
    ReleaseDC( NULL, dc );
    return color;
}

int main( void )
{
    static const struct { const char *name; int brush; BOOL own; } cases[] =
        { { "no brush, takes the erase", -1, TRUE }, { "black brush, takes the erase", BLACK_BRUSH, TRUE }, { "black brush, default erase", BLACK_BRUSH, FALSE },
          { "no brush, default erase", -1, FALSE } };
    WNDCLASSW cls = { 0, proc, 0, 0, GetModuleHandleW( NULL ) };
    HBRUSH green = CreateSolidBrush( RGB( 0, 200, 0 ) );
    HWND back, popup;
    WCHAR name[20];
    int i, k, x = 40, y = 40;
    COLORREF behind, color;
    BOOL ok;

    cls.hbrBackground = green; cls.lpszClassName = L"unpainted back"; RegisterClassW( &cls );
    back = CreateWindowExW( WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls.lpszClassName, NULL, WS_POPUP, x, y, 160, 160, NULL, NULL, cls.hInstance, NULL );
    ShowWindow( back, SW_SHOWNOACTIVATE );
    pump( 150 );
    printf( "behind: %06lx\n", behind = screen( x + 80, y + 80 ) );
    for (i = 0; i < ARRAYSIZE(cases); i++)
    {
        BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        BITMAPINFO info = { { sizeof(info.bmiHeader), 100, -100, 1, 32, BI_RGB } };
        POINT zero = { 0, 0 }, pos = { x + 30, y + 30 };
        SIZE size = { 100, 100 };
        HDC dc = CreateCompatibleDC( NULL );
        DWORD *bits;

        own_erase = cases[i].own;
        swprintf( name, ARRAYSIZE(name), L"unpainted %d", i );
        cls.hbrBackground = cases[i].brush < 0 ? NULL : GetStockObject( cases[i].brush ); cls.lpszClassName = name; RegisterClassW( &cls );
        popup = CreateWindowExW( WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, name, NULL, WS_POPUP, pos.x, pos.y, 100, 100, back, NULL, cls.hInstance, NULL );
        ShowWindow( popup, SW_SHOWNOACTIVATE );
        printf( "%-30s", cases[i].name );
        ok = TRUE;
        for (k = 0; k < 8; k++)
        {
            pump( k < 4 ? 8 : 25 );
            printf( " %06lx", color = screen( x + 80, y + 80 ) );
            /* the black one may come a moment later */
            if (color != behind && !(i == 2 && !color)) ok = FALSE;
        }
        if (i == 2 && color) ok = FALSE;
        SelectObject( dc, CreateDIBSection( dc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 ) );
        for (k = 0; k < 10000; k++) bits[k] = 0x80800000;
        SetWindowLongW( popup, GWL_EXSTYLE, GetWindowLongW( popup, GWL_EXSTYLE ) | WS_EX_LAYERED );
        printf( " | layered" );
        for (k = 0; k < 3; k++) { pump( 12 ); printf( " %06lx", screen( x + 80, y + 80 ) ); }
        UpdateLayeredWindow( popup, NULL, &pos, &size, dc, &zero, 0, &blend, ULW_ALPHA );
        printf( " | its picture" );
        for (k = 0; k < 3; k++) { pump( 15 ); printf( " %06lx", screen( x + 80, y + 80 ) ); }
        verdict( ok );
        DestroyWindow( popup );
        pump( 60 );
    }
    /* a window that has painted a corner: what its other parts show, with and without a title bar */
    own_erase = TRUE;
    for (i = 0; i < 2; i++)
    {
        HDC dc;
        RECT corner = { 0, 0, 20, 20 };

        popup = CreateWindowExW( WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"unpainted 0", NULL, WS_POPUP | (i ? WS_CAPTION : 0), x + 10, y + 10, 130, 130, back, NULL, cls.hInstance, NULL );
        ShowWindow( popup, SW_SHOWNOACTIVATE );
        pump( 60 );
        printf( "%s: unpainted %06lx", i ? "with a title bar" : "without", color = screen( x + 100, y + 100 ) );
        ok = color == (i ? 0xffffff : behind);
        dc = GetDC( popup ); FillRect( dc, &corner, GetStockObject( GRAY_BRUSH ) ); ReleaseDC( popup, dc ); GdiFlush();
        pump( 60 );
        /* elsewhere Windows goes on showing what lies behind the one without a title bar; Wine shows it white from here on */
        printf( ", a corner painted: corner %06lx, elsewhere %06lx", color = screen( x + (i ? 20 : 15), y + (i ? 42 : 15) ), screen( x + 100, y + 100 ) );
        verdict( ok && color == 0x808080 );
        DestroyWindow( popup );
        pump( 60 );
    }
    printf( "%s unpainted windows\n", failed ? "FAIL" : "PASS" );
    return failed;
}
