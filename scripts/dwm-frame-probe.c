/*
 * A plain window for x11-dwm-frame.sh: prints where its caption buttons are, then stays for a while
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <stdio.h>

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = { .lpfnWndProc = DefWindowProcW, .lpszClassName = L"dwm-frame-probe",
                     .hbrBackground = (HBRUSH)GetStockObject( WHITE_BRUSH ) };
    DWORD end, placed;
    HWND hwnd;
    RECT r;
    MSG msg;

    SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    wc.hCursor = LoadCursorW( 0, (WCHAR *)IDC_ARROW );
    RegisterClassW( &wc );
    hwnd = CreateWindowW( wc.lpszClassName, L"Frame", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 200, 600, 300, 0, 0, 0, 0 );
    SetForegroundWindow( hwnd );
    for (end = GetTickCount() + 3000; (int)(end - GetTickCount()) > 0; Sleep( 20 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    placed = HandleToUlong( GetPropW( hwnd, L"__wine_nc_buttons" ));  /* NCFRAME_BUTTONS() of Wine's winuser.h */
    GetWindowRect( hwnd, &r );
    printf( "dpi %u\nwindow %ld %ld %ld %ld\nclose %lu\nbutton %lu\nheight %lu\n", GetDpiForWindow( hwnd ), r.left, r.top, r.right,
            r.bottom, placed & 0xff, placed >> 8 & 0x7f, placed >> 26 & 0x3f );
    fflush( stdout );
    for (end = GetTickCount() + (argc > 1 ? _wtoi( argv[1] ) : 5) * 1000; (int)(end - GetTickCount()) > 0; Sleep( 20 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    return 0;
}
