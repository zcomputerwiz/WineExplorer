/*
 * placement-probe: GetWindowPlacement on a window of another process (B144), and the same inside the owner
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

/* placement-probe owner FILE [STATE]: creates a window at (150,100) 320x220, puts it in STATE (max, min or normal;
 *     default max), writes its handle and its own GetWindowPlacement to FILE, and stays until FILE.stop exists or 30 s pass.
 * placement-probe query FILE: reads the handle from FILE, calls GetWindowPlacement on it from this (another) process, and
 *     appends the result to FILE.
 * Both print: showCmd, flags, rcNormalPosition, ptMinPosition, ptMaxPosition, and the window rectangle.
 * placement-probe seq FILE: like query, but first drives the window through the steps of test_other_process_window
 *     (normal, maximize, minimize, restore) with ShowWindow and reports after each.
 * Build: x86_64-w64-mingw32-gcc -municode -mwindows -O2 -o placement-probe.exe placement-probe.c -luser32 */

#include <windows.h>
#include <stdio.h>
#include <wchar.h>

static void report( FILE *f, const char *who, HWND hwnd )
{
    WINDOWPLACEMENT wp = { sizeof(wp) };
    RECT r = {0};
    BOOL ok = GetWindowPlacement( hwnd, &wp );
    GetWindowRect( hwnd, &r );
    fprintf( f, "%s: ok %d showCmd %u flags %#x normal (%ld,%ld)-(%ld,%ld) minpos (%ld,%ld) maxpos (%ld,%ld) window (%ld,%ld)-(%ld,%ld) zoomed %d iconic %d\n",
             who, ok, wp.showCmd, wp.flags, wp.rcNormalPosition.left, wp.rcNormalPosition.top, wp.rcNormalPosition.right,
             wp.rcNormalPosition.bottom, wp.ptMinPosition.x, wp.ptMinPosition.y, wp.ptMaxPosition.x, wp.ptMaxPosition.y,
             r.left, r.top, r.right, r.bottom, IsZoomed( hwnd ), IsIconic( hwnd ) );
}

int wmain( int argc, WCHAR **argv )
{
    FILE *f;
    WCHAR stop[MAX_PATH + 8];
    int i;

    if (argc < 3) return 2;
    if (!wcscmp( argv[1], L"owner" ))
    {
        WNDCLASSW wc = { 0 };
        HWND hwnd;
        int cmd = SW_MAXIMIZE;
        MSG msg;

        if (argc > 3 && !wcscmp( argv[3], L"min" )) cmd = SW_MINIMIZE;
        if (argc > 3 && !wcscmp( argv[3], L"normal" )) cmd = SW_SHOWNORMAL;
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW( NULL );
        wc.lpszClassName = L"PlacementProbe";
        RegisterClassW( &wc );
        hwnd = CreateWindowExW( 0, wc.lpszClassName, L"placement probe", WS_OVERLAPPEDWINDOW, 150, 100, 320, 220,
                                NULL, NULL, wc.hInstance, NULL );
        ShowWindow( hwnd, SW_SHOWNORMAL );
        UpdateWindow( hwnd );
        if (cmd != SW_SHOWNORMAL) ShowWindow( hwnd, cmd );
        for (i = 0; i < 20; i++) { while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg ); Sleep( 50 ); }
        if (!(f = _wfopen( argv[2], L"w" ))) return 2;
        fprintf( f, "%p\n", hwnd );
        report( f, "owner  ", hwnd );
        fclose( f );
        swprintf( stop, ARRAYSIZE(stop), L"%ls.stop", argv[2] );
        for (i = 0; i < 600; i++)
        {
            while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
            if (GetFileAttributesW( stop ) != INVALID_FILE_ATTRIBUTES) break;
            Sleep( 50 );
        }
        DestroyWindow( hwnd );
        return 0;
    }
    if (!wcscmp( argv[1], L"seq" ))
    {
        /* the sequence of user32/tests/win.c test_other_process_window (normal, maximize, minimize, restore), driven from
         * this second process, with GetWindowPlacement after each step */
        static const struct { const char *name; int cmd; } steps[] =
        {
            { "normal  ", SW_SHOWNORMAL }, { "maximize", SW_SHOWMAXIMIZED },
            { "minimize", SW_SHOWMINIMIZED }, { "restore ", SW_RESTORE },
        };
        void *ptr = NULL;
        if (!(f = _wfopen( argv[2], L"r" ))) return 2;
        if (fscanf( f, "%p", &ptr ) != 1) { fclose( f ); return 2; }
        fclose( f );
        for (i = 0; i < ARRAYSIZE(steps); i++)
        {
            if (steps[i].cmd != SW_SHOWNORMAL) ShowWindow( (HWND)ptr, steps[i].cmd );
            Sleep( 700 );
            if (!(f = _wfopen( argv[2], L"a" ))) return 2;
            report( f, steps[i].name, (HWND)ptr );
            fclose( f );
        }
        return 0;
    }
    if (!wcscmp( argv[1], L"query" ))
    {
        void *ptr = NULL;
        if (!(f = _wfopen( argv[2], L"r" ))) return 2;
        if (fscanf( f, "%p", &ptr ) != 1) { fclose( f ); return 2; }
        fclose( f );
        if (!(f = _wfopen( argv[2], L"a" ))) return 2;
        report( f, "other  ", (HWND)ptr );
        fclose( f );
        return 0;
    }
    return 2;
}
