/*
 * A window whose class has a large icon, a green one, and nothing else: no small icon, none of the window's own
 * (scripts/wexbuild-root/taskbar-icons.sh, BINT-176). Ends after ten minutes.
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>

static LRESULT CALLBACK window_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (msg == WM_DESTROY || msg == WM_TIMER) PostQuitMessage( 0 );
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

int wmain(void)
{
    HINSTANCE instance = GetModuleHandleW( NULL );
    static DWORD color[32 * 32];
    static BYTE mask[32 * 4];
    WNDCLASSW class = { 0, window_proc, 0, 0, instance };
    ICONINFO info = { TRUE };
    HWND hwnd;
    MSG msg;
    int i;

    for (i = 0; i < 32 * 32; i++) color[i] = 0xff00c000;
    info.hbmMask = CreateBitmap( 32, 32, 1, 1, mask );
    info.hbmColor = CreateBitmap( 32, 32, 1, 32, color );
    class.hIcon = CreateIconIndirect( &info );
    class.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    class.lpszClassName = L"class-icon-client";
    RegisterClassW( &class );
    hwnd = CreateWindowW( class.lpszClassName, L"Class icon", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 200, 300, 200, 0, 0, instance, NULL );
    SetTimer( hwnd, 1, 600000, NULL );
    while (GetMessageW( &msg, 0, 0, 0 ) > 0) DispatchMessageW( &msg );
    return 0;
}
