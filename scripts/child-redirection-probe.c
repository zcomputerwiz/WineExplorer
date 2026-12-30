/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* child-redirection-probe.c: what a child window with WS_EX_LAYERED and/or WS_EX_NOREDIRECTIONBITMAP shows of its own GDI painting. A small white
 * window with four children whose class brush is red; the screen's pixel in the middle of each. Own window only, one second. */
#include <windows.h>
#include <stdio.h>
#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000
#endif

static void pump( int ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    do { while (PeekMessageA( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageA( &msg ); Sleep( 5 ); } while ((int)(end - GetTickCount()) > 0);
}

int main(void)
{
    static const struct { DWORD ex; BOOL attr; const char *name; } t[] =
    {
        { 0, FALSE, "plain child" },
        { WS_EX_NOREDIRECTIONBITMAP, FALSE, "NOREDIRECTIONBITMAP" },
        { WS_EX_LAYERED, TRUE, "LAYERED, opaque attributes" },
        { WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP, FALSE, "LAYERED | NOREDIRECTIONBITMAP" },
        { WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP, TRUE, "LAYERED | NOREDIRECTIONBITMAP, opaque attributes" },
        { WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOPARENTNOTIFY, FALSE, "Chromium's styles" },
    };
    WNDCLASSA wc = { .lpfnWndProc = DefWindowProcA, .lpszClassName = "nr_parent", .hbrBackground = GetStockObject( WHITE_BRUSH ) };
    WNDCLASSA cc = { .lpfnWndProc = DefWindowProcA, .lpszClassName = "nr_child" };
    HWND top, child[6];
    HDC dc;
    int i;

    cc.hbrBackground = CreateSolidBrush( RGB(255,0,0) );
    RegisterClassA( &wc );
    RegisterClassA( &cc );
    top = CreateWindowExA( WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, "nr_parent", "", WS_POPUP, 60, 60, 260, 60, 0, 0, 0, 0 );
    for (i = 0; i < 6; i++)
    {
        child[i] = CreateWindowExA( t[i].ex, "nr_child", "", WS_CHILD | WS_VISIBLE, 5 + i * 42, 10, 36, 40, top, 0, 0, 0 );
        if (t[i].attr) SetLayeredWindowAttributes( child[i], 0, 255, LWA_ALPHA );
    }
    ShowWindow( top, SW_SHOWNOACTIVATE );
    UpdateWindow( top );
    pump( 500 );
    for (i = 0; i < 6; i++)
    {
        HDC own;
        dc = GetDC( 0 );
        printf( "%-50s ex %08lx screen %06lx", t[i].name, (DWORD)GetWindowLongA( child[i], GWL_EXSTYLE ), GetPixel( dc, 60 + 5 + i * 42 + 18, 60 + 30 ) );
        ReleaseDC( 0, dc );
        own = GetDC( child[i] );
        printf( " own DC %06lx\n", GetPixel( own, 18, 20 ) );
        ReleaseDC( child[i], own );
    }
    DestroyWindow( top );
    return 0;
}
