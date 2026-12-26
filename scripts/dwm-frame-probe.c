/*
 * Windows for x11-dwm-frame.sh: a plain one that prints where its caption buttons are, and stays for a while; or with
 * "round", "square" or "small" (corners) two with a glass frame over white, the first one inactive, and a popup of a class
 * with a shadow; "plain": the two as any program has them, nothing asked of DWM; "dark": so, with dark
 * titles; "large": the
 * first with a visible frame of 1000x700; "max": so, and
 * the first maximized; "own": the first has a frame of its own, WM_NCCALCSIZE leaves all to the client. "metrics" alone
 * writes the sizes of frames. "watch SECONDS MODE FILE" writes what becomes of a window while the themes change, each
 * second: see watch(). "colors" writes which messages the program gets for the attributes that change its frame.
 * With a third argument they come from other places, and the other one was active before
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>

static HWND own_frame;
static BOOL deaf, counting, color_in_paint;
static int depth, deepest, moved, painted, nc_painted;

static void set_color( HWND hwnd, DWORD attribute, DWORD color )
{
    DwmSetWindowAttribute( hwnd, attribute, &color, sizeof(color) );
}

static LRESULT CALLBACK window_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    LRESULT ret;

    if (msg == WM_NCCALCSIZE && hwnd == own_frame) return 0;
    if (deaf && (msg == WM_THEMECHANGED || msg == WM_SETTINGCHANGE)) return 0;
    if (counting && (msg == WM_WINDOWPOSCHANGING || msg == WM_NCCALCSIZE || msg == WM_WINDOWPOSCHANGED)) moved++;
    if (counting && (msg == WM_PAINT || msg == WM_ERASEBKGND)) painted++;
    if (msg != WM_NCPAINT) return DefWindowProcW( hwnd, msg, wparam, lparam );
    nc_painted++;
    if (++depth > deepest) deepest = depth;
    if (color_in_paint) set_color( hwnd, 35 /* DWMWA_CAPTION_COLOR */, 0x204060 );
    ret = depth < 20 ? DefWindowProcW( hwnd, msg, wparam, lparam ) : 0;   /* an endless one is seen in deepest */
    depth--;
    return ret;
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    for (; (int)(end - GetTickCount()) > 0; Sleep( 20 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
}

/* Paints the frame twice a second; a line for each: the kind of its frame, whether uxtheme asked for it, whether it has
 * alpha, its top margin, and how deep WM_NCPAINT was nested. MODE: "glass" the program extends the frame by 40,
 * "zero" by 0, "plain" not at all; "deaf" plain, and it keeps the messages of a new theme to itself. */
static int watch( HWND hwnd, int seconds, const WCHAR *mode, const WCHAR *path )
{
    MARGINS margins = { 0, 0, mode[0] == 'g' ? 40 : 0, 0 };
    FILE *f = _wfopen( path, L"w" );
    int i, j;

    if (!f) return 2;
    if (mode[0] == 'g' || mode[0] == 'z') DwmExtendFrameIntoClientArea( hwnd, &margins );
    deaf = mode[0] == 'd';
    for (i = 0; i < seconds; i++)
    {
        deepest = 0;
        for (j = 0; j < 2; j++)
        {
            RedrawWindow( hwnd, NULL, 0, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW );
            pump( 500 );
        }
        fprintf( f, "frame %lu asked %d alpha %d top %d deep %s\n", HandleToUlong( GetPropW( hwnd, L"__wine_dwm_frame" )),
                 GetPropW( hwnd, L"__wine_aero_asked" ) != 0, GetPropW( hwnd, L"__wine_dwm_alpha" ) != 0,
                 (int)HandleToUlong( GetPropW( hwnd, L"__wine_dwm_margin_top" )) - 1, deepest < 5 ? "no" : "yes" );
        fflush( f );
    }
    fclose( f );
    return 0;
}

/* 20 dark mode, 34 border, 35 caption, 36 text: new, then the same again. How many messages of a move, paints of the
 * client area and paints of the frame */
static int colors( HWND hwnd )
{
    static const DWORD attributes[] = { 20, 34, 35, 36 };
    UINT i, j;

    counting = TRUE;
    for (i = 0; i < 4; i++)
        for (j = 0; j < 2; j++)
        {
            moved = painted = nc_painted = 0;
            set_color( hwnd, attributes[i], attributes[i] == 20 ? 1 : 0x2020c0 );
            pump( 500 );
            printf( "%lu %s: %d %d %d\n", attributes[i], j ? "again" : "new", moved, painted, nc_painted );
        }
    /* a program that sets its colour each time it paints its frame */
    color_in_paint = TRUE;
    RedrawWindow( hwnd, NULL, 0, RDW_INVALIDATE | RDW_FRAME );
    pump( 1000 );
    nc_painted = 0;
    pump( 1000 );
    printf( "at rest: %d\n", nc_painted );
    return 0;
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
    if (argc > 2 && wcscmp( argv[1], L"watch" ))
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
    if (argc > 4 && !wcscmp( argv[1], L"watch" )) return watch( hwnd, _wtoi( argv[2] ), argv[3], argv[4] );
    SetForegroundWindow( hwnd );
    for (end = GetTickCount() + 3000; (int)(end - GetTickCount()) > 0; Sleep( 20 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    if (argc > 1 && !wcscmp( argv[1], L"colors" )) return colors( hwnd );
    placed = HandleToUlong( GetPropW( hwnd, L"__wine_nc_buttons" ));  /* NCFRAME_BUTTONS() of Wine's winuser.h */
    GetWindowRect( hwnd, &r );
    printf( "dpi %u\nwindow %ld %ld %ld %ld\nclose %lu\nbutton %lu\nheight %lu\n", GetDpiForWindow( hwnd ), r.left, r.top, r.right,
            r.bottom, placed & 0xff, placed >> 8 & 0x7f, placed >> 26 & 0x3f );
    {
        /* the lowest and the first row of the close button, in its middle */
        POINT pt = { 0, 0 };
        ClientToScreen( hwnd, &pt );
        pt.x = r.right - (placed >> 15 & 0x3f) - (placed & 0xff) / 2;
        printf( "hits %ld %ld\n", (long)SendMessageW( hwnd, WM_NCHITTEST, 0, MAKELPARAM( pt.x, pt.y - 2 )),
                (long)SendMessageW( hwnd, WM_NCHITTEST, 0, MAKELPARAM( pt.x, r.top + 3 )));
    }
    if (SUCCEEDED( DwmGetWindowAttribute( hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r) )))
        printf( "bounds %ld %ld %ld %ld\n", r.left, r.top, r.right, r.bottom );
    if (SUCCEEDED( DwmGetWindowAttribute( hwnd, DWMWA_CAPTION_BUTTON_BOUNDS, &r, sizeof(r) )))
        printf( "buttons %ld %ld %ld %ld\n", r.left, r.top, r.right, r.bottom );
    fflush( stdout );
    for (end = GetTickCount() + (argc > 1 ? _wtoi( argv[1] ) : 5) * 1000; (int)(end - GetTickCount()) > 0; Sleep( 20 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    return 0;
}
