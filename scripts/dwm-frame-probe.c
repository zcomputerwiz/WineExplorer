/*
 * Windows for x11-dwm-frame.sh: a plain one that prints where its caption buttons are, and stays for a while; or with
 * "round", "square" or "small" (corners) two with a glass frame over white, the first one inactive, and a popup of a class
 * with a shadow; "plain": the two as any program has them, nothing asked of DWM; "dark": so, with dark
 * titles; "large": the
 * first with a visible frame of 1000x700; "max": so, and
 * the first maximized; "own": the first has a frame of its own, WM_NCCALCSIZE leaves all to the client. "metrics" alone
 * writes the sizes of frames. With a third argument they come from other places, and the other one was active before
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>

static HWND own_frame;

static LRESULT CALLBACK window_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (msg == WM_NCCALCSIZE && hwnd == own_frame) return 0;
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = { .lpfnWndProc = window_proc, .lpszClassName = L"dwm-frame-probe",
                     .hbrBackground = (HBRUSH)GetStockObject( WHITE_BRUSH ) };
    DWORD end, placed;
    HWND hwnd, other = 0;
    RECT r;
    MSG msg;

    SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    if (argc > 1 && !wcscmp( argv[1], L"metrics" ))
    {
        /* frame, padding, caption, minimum size, and what a window, a dialog and two popups add to their client area */
        static const UINT dpis[] = { 96, 120, 144, 192 };
        static const DWORD styles[] = { WS_OVERLAPPEDWINDOW, WS_POPUP | WS_CAPTION | WS_SYSMENU, WS_POPUP | WS_DLGFRAME,
                                        WS_POPUP | WS_THICKFRAME };
        UINT i, j;
        for (i = 0; i < 4; i++)
        {
            printf( "%u: %d %d %d %d %d", dpis[i], GetSystemMetricsForDpi( SM_CXSIZEFRAME, dpis[i] ),
                    GetSystemMetricsForDpi( SM_CXPADDEDBORDER, dpis[i] ), GetSystemMetricsForDpi( SM_CYCAPTION, dpis[i] ),
                    GetSystemMetricsForDpi( SM_CXMINTRACK, dpis[i] ), GetSystemMetricsForDpi( SM_CYMINTRACK, dpis[i] ));
            for (j = 0; j < 4; j++)
            {
                SetRectEmpty( &r );
                AdjustWindowRectExForDpi( &r, styles[j], FALSE, 0, dpis[i] );
                printf( " %ld,%ld", r.right, -r.top );
            }
            printf( "\n" );
        }
        /* what the program itself sees: frame and padding, border and padding of the nonclient metrics, a dialog */
        {
            NONCLIENTMETRICSW ncm = { .cbSize = sizeof(ncm) };
            SystemParametersInfoW( SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0 );
            SetRectEmpty( &r );
            AdjustWindowRectEx( &r, WS_CAPTION | WS_SYSMENU, FALSE, 0 );
            printf( "own: %d %d %d %d %ld,%ld\n", GetSystemMetrics( SM_CXSIZEFRAME ), GetSystemMetrics( SM_CXPADDEDBORDER ),
                    ncm.iBorderWidth, ncm.iPaddedBorderWidth, r.right, -r.top );
        }
        return 0;
    }
    wc.hCursor = LoadCursorW( 0, (WCHAR *)IDC_ARROW );
    RegisterClassW( &wc );
    if (argc > 2)
    {
        MARGINS margins = { 0, 0, 40, 0 };
        DWORD corner = argv[2][0] == 'r' ? 2 : argv[2][1] == 'q' ? 1 : 3;   /* DWMWCP_* */

        CreateWindowExW( WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 0, 0, 1280, 760, 0, 0, 0, 0 );
        wc.style = CS_DROPSHADOW;
        wc.lpszClassName = L"dwm-frame-popup";
        RegisterClassW( &wc );
        CreateWindowExW( WS_EX_TOPMOST | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE,
                         1050, 450, 120, 100, 0, 0, 0, 0 );
        wc.lpszClassName = L"dwm-frame-probe";
        other = CreateWindowW( wc.lpszClassName, L"Inactive", WS_OVERLAPPEDWINDOW, 100, 450, 500, 200, 0, 0, 0, 0 );
        hwnd = CreateWindowW( wc.lpszClassName, L"Frame", WS_OVERLAPPEDWINDOW, 300, 100, 600, 250, 0, 0, 0, 0 );
        if (argv[2][0] == 'l') SetWindowPos( hwnd, 0, 100, 30, 1014, 707, SWP_NOZORDER | SWP_NOACTIVATE );
        if (argv[2][0] == 'o') own_frame = hwnd;
        if (argv[2][0] == 'f')
        {
            SetWindowLongW( hwnd, GWL_STYLE, WS_CAPTION | WS_SYSMENU );
            SetWindowPos( hwnd, 0, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER );
        }
        if (own_frame) SetWindowPos( hwnd, 0, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER );
        if (wcschr( L"rs", argv[2][0] ))
        {
            DwmExtendFrameIntoClientArea( other, &margins );
            DwmExtendFrameIntoClientArea( hwnd, &margins );
            DwmSetWindowAttribute( other, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner) );
            DwmSetWindowAttribute( hwnd, 33, &corner, sizeof(corner) );
        }
        if (argc > 3 && wcschr( L"po", argv[2][0] ))
        {
            DWORD color = wcstoul( argv[3], NULL, 16 );
            DwmSetWindowAttribute( hwnd, 34 /* DWMWA_BORDER_COLOR */, &color, sizeof(color) );
        }
        if (argv[2][0] == 'd')
        {
            BOOL dark = TRUE;
            DwmSetWindowAttribute( other, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark) );
            DwmSetWindowAttribute( hwnd, 20, &dark, sizeof(dark) );
        }
        ShowWindow( other, SW_SHOW );
        ShowWindow( hwnd, argv[2][0] == 'm' ? SW_MAXIMIZE : SW_SHOW );
        if (argc > 3 && argv[2][0] == 'r')
        {
            SetWindowPos( hwnd, 0, 390, 180, 0, 0, SWP_NOSIZE | SWP_NOZORDER );
            SetWindowPos( other, 0, 40, 420, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
            SetForegroundWindow( other );
            for (end = GetTickCount() + 2000; (int)(end - GetTickCount()) > 0; Sleep( 20 ))
                while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
            SetWindowPos( hwnd, 0, 300, 100, 0, 0, SWP_NOSIZE );
            SetWindowPos( other, 0, 100, 450, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
        }
    }
    else
    hwnd = CreateWindowW( wc.lpszClassName, L"Frame", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 200, 600, 300, 0, 0, 0, 0 );
    SetForegroundWindow( hwnd );
    for (end = GetTickCount() + 3000; (int)(end - GetTickCount()) > 0; Sleep( 20 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    placed = HandleToUlong( GetPropW( hwnd, L"__wine_nc_buttons" ));  /* NCFRAME_BUTTONS() of Wine's winuser.h */
    GetWindowRect( hwnd, &r );
    printf( "dpi %u\nwindow %ld %ld %ld %ld\nclose %lu\nbutton %lu\nheight %lu\n", GetDpiForWindow( hwnd ), r.left, r.top, r.right,
            r.bottom, placed & 0xff, placed >> 8 & 0x7f, placed >> 26 & 0x3f );
    if (SUCCEEDED( DwmGetWindowAttribute( hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r) )))
        printf( "bounds %ld %ld %ld %ld\n", r.left, r.top, r.right, r.bottom );
    if (SUCCEEDED( DwmGetWindowAttribute( hwnd, DWMWA_CAPTION_BUTTON_BOUNDS, &r, sizeof(r) )))
        printf( "buttons %ld %ld %ld %ld\n", r.left, r.top, r.right, r.bottom );
    fflush( stdout );
    for (end = GetTickCount() + (argc > 1 ? _wtoi( argv[1] ) : 5) * 1000; (int)(end - GetTickCount()) > 0; Sleep( 20 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    return 0;
}
