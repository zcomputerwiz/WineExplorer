/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* A window at 100,100 (300 x 200) that says what reaches it: "click" and "key", then ends; "nothing" after 15 seconds.
 * For input-after-last-program.sh. */
#include <windows.h>
#include <stdio.h>

static BOOL clicked, pressed;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    switch (msg)
    {
    case WM_LBUTTONDOWN:
        if (!clicked) puts( "click" );
        clicked = TRUE;
        SetFocus( hwnd );
        break;
    case WM_KEYDOWN:
        if (!pressed) puts( "key" );
        pressed = TRUE;
        break;
    case WM_TIMER:
        if (!clicked && !pressed) puts( "nothing" );
        PostQuitMessage( 0 );
        return 0;
    default:
        return DefWindowProcA( hwnd, msg, wp, lp );
    }
    fflush( stdout );
    if (clicked && pressed) PostQuitMessage( 0 );
    return 0;
}

int main(void)
{
    WNDCLASSA class = { .lpfnWndProc = proc, .lpszClassName = "InputAfterLastProgram", .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1) };
    HWND hwnd;
    MSG msg;

    RegisterClassA( &class );
    hwnd = CreateWindowA( class.lpszClassName, "input", WS_POPUP | WS_VISIBLE, 100, 100, 300, 200, NULL, NULL, NULL, NULL );
    SetTimer( hwnd, 1, 15000, NULL );
    while (GetMessageA( &msg, NULL, 0, 0 ) > 0) DispatchMessageA( &msg );
    fflush( stdout );
    return !(clicked && pressed);
}
