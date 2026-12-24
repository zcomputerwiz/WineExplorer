/*
 * WineExplorer Desktop Environment - scroll bar hover probe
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

/* Shows two windows with both standard scroll bars and a scroll bar control in the first, moves the mouse over them and reads
 * how thick each thumb is drawn. With the Fluent style a thumb is a thin line, and thick while the mouse is on its bar.
 * Writes one line for each check into the file named by the argument, and "FAILED n" or "PASSED" at the end; exit code n.
 *
 * Build: x86_64-w64-mingw32-gcc -municode -mwindows -o scroll-hover-probe.exe scroll-hover-probe.c -lgdi32 -luser32 -lcomctl32 */

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>

static FILE *out;
static int failures;
static HWND first, second, control;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_VSCROLL && LOWORD(wp) == SB_THUMBTRACK) SetScrollPos( hwnd, SB_VERT, HIWORD(wp), TRUE );
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void pump( int ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
        {
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
        Sleep( 10 );
    } while ((int)(end - GetTickCount()) > 0);
}

static SCROLLBARINFO bar_info( HWND hwnd, int bar )
{
    SCROLLBARINFO info = { sizeof(info) };
    GetScrollBarInfo( hwnd, bar == SB_CTL ? OBJID_CLIENT : bar == SB_VERT ? OBJID_VSCROLL : OBJID_HSCROLL, &info );
    return info;
}

/* the middle of the thumb, on the screen */
static POINT thumb_point( HWND hwnd, int bar )
{
    SCROLLBARINFO info = bar_info( hwnd, bar );
    int along = (info.xyThumbTop + info.xyThumbBottom) / 2;
    POINT pt;

    if (bar == SB_HORZ)
    {
        pt.x = info.rcScrollBar.left + along;
        pt.y = (info.rcScrollBar.top + info.rcScrollBar.bottom) / 2;
    }
    else
    {
        pt.x = (info.rcScrollBar.left + info.rcScrollBar.right) / 2;
        pt.y = info.rcScrollBar.top + along;
    }
    return pt;
}

/* how many pixels across the bar have the colour of the thumb */
static int thickness( HWND hwnd, int bar )
{
    SCROLLBARINFO info = bar_info( hwnd, bar );
    POINT pt = thumb_point( hwnd, bar );
    HDC dc = GetWindowDC( hwnd );
    RECT rect;
    int i, n = 0;

    GetWindowRect( hwnd, &rect );
    if (bar == SB_HORZ)
        for (i = info.rcScrollBar.top; i < info.rcScrollBar.bottom; i++)
            n += GetPixel( dc, pt.x - rect.left, i - rect.top ) == RGB(0x85,0x85,0x85);
    else
        for (i = info.rcScrollBar.left; i < info.rcScrollBar.right; i++)
            n += GetPixel( dc, i - rect.left, pt.y - rect.top ) == RGB(0x85,0x85,0x85);
    ReleaseDC( hwnd, dc );
    return n;
}

static void move( int x, int y )
{
    /* two steps, as from a real mouse */
    SetCursorPos( x + 1, y + 1 );
    pump( 50 );
    SetCursorPos( x, y );
    pump( 250 );
}

static void button( DWORD flag )
{
    INPUT input = { INPUT_MOUSE };
    input.mi.dwFlags = flag;
    SendInput( 1, &input, sizeof(input) );
}

static void check( const char *what, HWND hwnd, int bar, int expected )
{
    int found = thickness( hwnd, bar );
    BOOL ok = found == expected;

    if (!ok) failures++;
    fprintf( out, "%s %s: %d, expected %d\n", ok ? "ok  " : "FAIL", what, found, expected );
    fflush( out );
}

static HWND make_window( HINSTANCE instance, const WCHAR *title, int x )
{
    HWND hwnd = CreateWindowExW( WS_EX_TOPMOST, L"ScrollHoverProbe", title, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL, x, 60, 360, 320,
                                 NULL, NULL, instance, NULL );
    SCROLLINFO info = { sizeof(info), SIF_ALL, 0, 100, 40, 20 };

    SetScrollInfo( hwnd, SB_VERT, &info, TRUE );
    SetScrollInfo( hwnd, SB_HORZ, &info, TRUE );
    return hwnd;
}

/* moves the held mouse while the scroll bar has its own message loop */
static DWORD WINAPI dragger( void *arg )
{
    POINT pt = *(POINT *)arg;

    Sleep( 400 );
    SetCursorPos( pt.x, pt.y + 15 );
    Sleep( 400 );
    check( "held thumb", first, SB_VERT, 6 );
    check( "the other bar of its window", first, SB_HORZ, 2 );
    check( "the bar of another window", second, SB_VERT, 2 );
    SetCursorPos( pt.x - 60, pt.y + 20 );
    Sleep( 400 );
    check( "held thumb, mouse beside the bar", first, SB_VERT, 6 );
    button( MOUSEEVENTF_LEFTUP );
    return 0;
}

static DWORD WINAPI clicker( void *arg )
{
    Sleep( 400 );
    button( MOUSEEVENTF_LEFTUP );
    return 0;
}

int WINAPI wWinMain( HINSTANCE instance, HINSTANCE prev, WCHAR *cmdline, int show )
{
    WNDCLASSW cls = { 0, proc, 0, 0, instance, NULL, NULL, (HBRUSH)(COLOR_WINDOW + 1), NULL, L"ScrollHoverProbe" };
    SCROLLINFO info = { sizeof(info), SIF_ALL, 0, 100, 40, 20 };
    HANDLE thread;
    RECT rect;
    POINT pt;

    if (!(out = _wfopen( cmdline, L"w" ))) return 99;
    InitCommonControls();
    cls.hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW );
    RegisterClassW( &cls );
    second = make_window( instance, L"Second", 480 );
    first = make_window( instance, L"First", 60 );
    control = CreateWindowExW( 0, L"SCROLLBAR", NULL, WS_CHILD | WS_VISIBLE | SBS_VERT, 40, 20, 17, 200, first, NULL, instance, NULL );
    SetScrollInfo( control, SB_CTL, &info, TRUE );
    GetWindowRect( first, &rect );
    move( rect.left + 150, rect.top + 150 );
    pump( 500 );

    check( "standard bar", first, SB_VERT, 2 );
    check( "horizontal bar", first, SB_HORZ, 2 );
    check( "scroll bar control", control, SB_CTL, 2 );

    pt = thumb_point( first, SB_VERT );
    move( pt.x, pt.y );
    check( "standard bar, mouse on the thumb", first, SB_VERT, 6 );
    check( "horizontal bar meanwhile", first, SB_HORZ, 2 );
    SetScrollPos( first, SB_VERT, 30, TRUE );
    pump( 200 );
    check( "scrolled under a resting mouse", first, SB_VERT, 6 );
    RedrawWindow( first, NULL, NULL, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW );
    check( "painted again under a resting mouse", first, SB_VERT, 6 );
    SetScrollPos( first, SB_VERT, 40, TRUE );
    move( pt.x, bar_info( first, SB_VERT ).rcScrollBar.top + 5 );
    check( "standard bar, mouse on the arrow", first, SB_VERT, 6 );

    /* from the bar to the caption: no message says that the mouse has left the bar */
    move( rect.left + 150, rect.top + 10 );
    check( "mouse on the caption", first, SB_VERT, 2 );
    pt = thumb_point( first, SB_HORZ );
    move( pt.x, pt.y );
    check( "horizontal bar, mouse on the thumb", first, SB_HORZ, 6 );
    check( "vertical bar meanwhile", first, SB_VERT, 2 );
    move( rect.left + 150, rect.top + 150 );
    check( "mouse in the window", first, SB_HORZ, 2 );

    pt = thumb_point( control, SB_CTL );
    move( pt.x, pt.y );
    check( "control, mouse on the thumb", control, SB_CTL, 6 );
    SetScrollPos( control, SB_CTL, 30, TRUE );
    pump( 200 );
    check( "control, scrolled under a resting mouse", control, SB_CTL, 6 );
    move( rect.left + 150, rect.top + 150 );
    check( "control, mouse beside it", control, SB_CTL, 2 );

    pt = thumb_point( first, SB_VERT );
    move( pt.x, pt.y );
    thread = CreateThread( NULL, 0, dragger, &pt, 0, NULL );
    button( MOUSEEVENTF_LEFTDOWN );
    pump( 2600 );
    WaitForSingleObject( thread, 5000 );
    pump( 300 );
    check( "released beside the bar", first, SB_VERT, 2 );

    /* released on the bar, and then away in one step */
    pt = thumb_point( first, SB_VERT );
    move( pt.x, pt.y );
    thread = CreateThread( NULL, 0, clicker, NULL, 0, NULL );
    button( MOUSEEVENTF_LEFTDOWN );
    pump( 800 );
    WaitForSingleObject( thread, 5000 );
    check( "released on the bar", first, SB_VERT, 6 );
    SetCursorPos( rect.left + 150, rect.top + 150 );
    pump( 400 );
    check( "away after the release", first, SB_VERT, 2 );

    EnableWindow( control, FALSE );
    pump( 200 );
    check( "disabled control has no thumb", control, SB_CTL, 0 );

    if (failures) fprintf( out, "FAILED %d\n", failures );
    else fprintf( out, "PASSED\n" );
    fclose( out );
    return failures;
}
