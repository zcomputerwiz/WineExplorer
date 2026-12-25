/*
 * A program that loads neither uxtheme nor comctl32 itself, for x11-high-contrast.sh: a window with a caption and a
 * sizing frame, 300 x 200, at X, Y. Who draws its frame in high contrast?
 * Usage: plain-frame-probe.exe X Y SECONDS
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -mwindows -o plain-frame-probe.exe plain-frame-probe.c -lgdi32 -luser32
 *        -Wl,--major-subsystem-version,6,--minor-subsystem-version,0
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>

static LRESULT CALLBACK window_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (msg == WM_TIMER || msg == WM_DESTROY)
    {
        PostQuitMessage( 0 );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

int WINAPI wWinMain( HINSTANCE instance, HINSTANCE prev, WCHAR *cmdline, int show )
{
    WNDCLASSW wc = { .lpfnWndProc = window_proc, .hInstance = instance, .lpszClassName = L"plain-frame" };
    HWND hwnd;
    MSG msg;

    if (__argc < 4) return 1;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hCursor = LoadCursorW( 0, (WCHAR *)IDC_ARROW );
    RegisterClassW( &wc );
    hwnd = CreateWindowExW( 0, L"plain-frame", L"Plain", WS_OVERLAPPEDWINDOW | WS_VISIBLE, _wtoi( __wargv[1] ), _wtoi( __wargv[2] ),
                            300, 200, 0, 0, instance, 0 );
    SetTimer( hwnd, 1, _wtoi( __wargv[3] ) * 1000, NULL );
    while (GetMessageW( &msg, 0, 0, 0 ) > 0) DispatchMessageW( &msg );
    return 0;
}
