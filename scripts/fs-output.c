/*
 * fs-output: a full-screen window of one colour on a given monitor, which then moves to the other one
 *
 * Copyright 2026 WineExplorer contributors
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

/* fs-output.exe MONITOR SECONDS: a caption-less window in 0xc03060 that covers MONITOR (1: the one at the origin, 2: another one)
 * for SECONDS, then the other monitor for SECONDS. For wayland-placement-cases.sh CASE=fs-output.
 * fs-output.exe MONITOR SECONDS early: a small window on MONITOR that becomes full screen there, moves to the other monitor before it has
 * painted anything in that size, and paints then; it stays for SECONDS. */

#include <windows.h>
#include <stdlib.h>

static RECT monitors[2];

static BOOL CALLBACK add_monitor( HMONITOR monitor, HDC hdc, RECT *rect, LPARAM lparam )
{
    monitors[rect->left || rect->top] = *rect;
    return TRUE;
}

static BOOL no_picture;

static LRESULT CALLBACK window_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (no_picture && msg == WM_ERASEBKGND) return 1;
    if (no_picture && msg == WM_PAINT)
    {
        ValidateRect( hwnd, NULL );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

static void cover( HWND hwnd, const RECT *r )
{
    SetWindowPos( hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE );
}

static void run( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 10 );
    }
}

int wmain( int argc, WCHAR **argv )
{
    int first = argc > 1 ? _wtoi( argv[1] ) - 1 : 0, seconds = argc > 2 ? _wtoi( argv[2] ) : 5;
    BOOL early = argc > 3 && !wcscmp( argv[3], L"early" );
    WNDCLASSW wc = { 0 };
    RECT *r;
    HWND hwnd;

    if (first < 0 || first > 1) return 2;
    EnumDisplayMonitors( NULL, NULL, add_monitor, 0 );
    if (IsRectEmpty( &monitors[1] )) return 3;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = GetModuleHandleW( NULL );
    wc.lpszClassName = L"fs_output";
    wc.hbrBackground = CreateSolidBrush( RGB( 0xc0, 0x30, 0x60 ) );
    RegisterClassW( &wc );
    r = &monitors[first];
    hwnd = CreateWindowW( L"fs_output", L"fs-output", WS_POPUP | WS_VISIBLE, r->left + (early ? 100 : 0), r->top + (early ? 100 : 0),
                          early ? 300 : r->right - r->left, early ? 200 : r->bottom - r->top, NULL, NULL, wc.hInstance, NULL );
    SetForegroundWindow( hwnd );
    if (early)
    {
        run( 1000 );
        no_picture = TRUE;
        cover( hwnd, r );
        run( 1500 );
        cover( hwnd, &monitors[!first] );
        run( 1000 );
        no_picture = FALSE;
        InvalidateRect( hwnd, NULL, TRUE );
        run( seconds * 1000 );
        return 0;
    }
    run( seconds * 1000 );
    cover( hwnd, &monitors[!first] );
    run( seconds * 1000 );
    return 0;
}
