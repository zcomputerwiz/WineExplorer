/*
 * A window in front whose X window is made again: the program extends its frame into the client area while it has the
 * foreground, takes that back, and gives its window a picture with alpha (x11-remade-focus.sh)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_KEYDOWN) printf( "key %c\n", (int)wp );
    return DefWindowProcW( hwnd, msg, wp, lp );
}

/* prints the step and the X window, then waits for keys: 4 seconds a step */
static void step( HWND hwnd, const char *name )
{
    DWORD end = GetTickCount() + 1000;
    BOOL told = FALSE;
    MSG msg;

    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 10 );
        if (!told && (int)(end - GetTickCount()) < 500)
        {
            printf( "step %s x %Ix foreground %d\n", name, (ULONG_PTR)GetPropW( hwnd, L"__wine_x11_whole_window" ),
                    GetForegroundWindow() == hwnd );
            told = TRUE;
            end += 3000;
        }
    }
}

/* no DWM setting is needed for this one */
static void layer( HWND hwnd )
{
    BITMAPINFO info = {{ sizeof(info.bmiHeader), 600, 300, 1, 32 }};
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    SIZE size = { 600, 300 };
    POINT pos = { 0, 0 };
    HDC dc = CreateCompatibleDC( 0 );
    void *bits;
    HBITMAP bitmap = CreateDIBSection( 0, &info, DIB_RGB_COLORS, &bits, NULL, 0 );

    memset( bits, 0xc0, 600 * 300 * 4 );
    SelectObject( dc, bitmap );
    SetWindowLongW( hwnd, GWL_EXSTYLE, GetWindowLongW( hwnd, GWL_EXSTYLE ) | WS_EX_LAYERED );
    if (!UpdateLayeredWindow( hwnd, 0, NULL, &size, dc, &pos, 0, &blend, ULW_ALPHA )) puts( "not layered" );
    DeleteDC( dc );
    DeleteObject( bitmap );
}

int main(void)
{
    static const MARGINS on = { 0, 0, 40, 0 }, off = { 0, 0, 0, 0 };
    WNDCLASSW wc = { 0, proc };
    HWND hwnd;

    setvbuf( stdout, NULL, _IONBF, 0 );
    wc.lpszClassName = L"remade-window";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW( &wc );
    hwnd = CreateWindowW( wc.lpszClassName, L"Remade", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 200, 600, 300, 0, 0, 0, 0 );
    SetForegroundWindow( hwnd );
    step( hwnd, "plain" );
    DwmExtendFrameIntoClientArea( hwnd, &on );
    step( hwnd, "extended" );
    DwmExtendFrameIntoClientArea( hwnd, &off );
    step( hwnd, "taken-back" );
    layer( hwnd );
    step( hwnd, "layered" );
    puts( "end" );
    return 0;
}
