/*
 * What a program gets from the mouse when it, or something else, moves the pointer
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * mouse-echo-probe.exe echo|watch|appear|warp|raw|rawclip SECONDS [LOG]
 *   echo:    SetCursorPos several times in a row, with messages posted between: each has the position of its moment (100 rounds)
 *   watch:   a window over 800x600 prints each WM_MOUSEMOVE position that differs from the last one
 *   appear:  windows appear under a mouse that stands still at 400,300: which messages do they get
 *   warp:    a game's loop without raw input: each frame (10 ms) reads the way from the middle and puts the mouse back there
 *   raw:     the same warping, but the way comes from WM_INPUT; rawclip: with ClipCursor around the middle as well
 * The way is printed at the end, to be compared with the way the test moved the mouse; without such a move it has to be 0.
 * Test: scripts/wexbuild-root/x11-mouse-echo.sh
 * Build: x86_64-w64-mingw32-gcc -o mouse-echo-probe.exe mouse-echo-probe.c -mwindows (a console window would lie over it)
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#define MX 400
#define MY 300

static int moves, off, sum_x, sum_y, cursors, hits, inputs, empty, in_x, in_y;
static int last_x = -1, last_y = -1, watch;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
    RAWINPUT raw;
    UINT size = sizeof(raw);

    switch (msg)
    {
    case WM_MOUSEMOVE:
        ClientToScreen( hwnd, &pt );
        moves++;
        if (watch && (pt.x != last_x || pt.y != last_y)) printf( "at %ld,%ld\n", pt.x, pt.y );
        last_x = pt.x; last_y = pt.y;
        break;
    case WM_SETCURSOR: cursors++; break;
    case WM_NCHITTEST: hits++; break;
    case WM_INPUT:
        if (GetRawInputData( (HRAWINPUT)lp, RID_INPUT, &raw, &size, sizeof(raw.header) ) != (UINT)-1 && raw.header.dwType == RIM_TYPEMOUSE)
        {
            inputs++;
            if (!raw.data.mouse.lLastX && !raw.data.mouse.lLastY) empty++;
            in_x += raw.data.mouse.lLastX; in_y += raw.data.mouse.lLastY;
        }
        break;
    }
    return DefWindowProcA( hwnd, msg, wp, lp );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageA( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
        Sleep( 1 );
    }
    while ((int)(end - GetTickCount()) > 0);
}

static HWND window( int x, int y, int w, int h )
{
    HWND hwnd = CreateWindowA( "mouse-echo", "mouse-echo", WS_POPUP | WS_VISIBLE, x, y, w, h, 0, 0, 0, NULL );

    SetForegroundWindow( hwnd );
    UpdateWindow( hwnd );
    return hwnd;
}

int main( int argc, char **argv )
{
    const char *mode = argc > 1 ? argv[1] : "watch";
    DWORD end = (argc > 2 ? atoi( argv[2] ) : 5) * 1000, frames = 0;
    WNDCLASSA wc = { 0, proc };
    HWND hwnd;

    /* a program that explorer starts in its desktop has no standard output */
    if (argc > 3 && !freopen( argv[3], "w", stdout )) return 1;
    setvbuf( stdout, NULL, _IONBF, 0 );
    wc.lpszClassName = "mouse-echo";
    wc.hCursor = LoadCursorA( 0, (LPCSTR)IDC_CROSS );
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassA( &wc );

    if (!strcmp( mode, "echo" ))
    {
        static const POINT want[3] = {{ 340, 320 }, { 350, 330 }, { 320, 340 }};
        int i, k, wrong[3] = { 0 };
        MSG msg;

        for (i = 0; i < 100; i++)
        {
            hwnd = CreateWindowA( "button", "echo", WS_POPUP | WS_VISIBLE, 100, 100, 100, 100, 0, 0, 0, NULL );
            SetCursorPos( 120, 140 );
            pump( 100 );
            for (k = 0; k < 3; k++)
            {
                SetCursorPos( want[k].x, want[k].y );
                PostMessageA( hwnd, WM_APP + k, 0, 0 );
            }
            for (k = 0; k < 3; k++)
            {
                GetMessageA( &msg, hwnd, WM_APP + k, WM_APP + k );
                if (msg.pt.x != want[k].x || msg.pt.y != want[k].y) wrong[k]++;
            }
            DestroyWindow( hwnd );
            pump( 20 );
        }
        printf( "RESULT echo: rounds 100, wrong %d %d %d\n", wrong[0], wrong[1], wrong[2] );
        return 0;
    }

    if (!strcmp( mode, "appear" ))
    {
        int i, with_move = 0, with_cursor = 0;

        SetCursorPos( MX, MY );
        pump( 500 );
        for (i = 0; i < 20; i++)
        {
            moves = cursors = hits = 0;
            hwnd = window( 200, 150, 400, 300 );
            pump( 300 );
            with_move += !!moves; with_cursor += !!cursors;
            DestroyWindow( hwnd );
            pump( 100 );
        }
        printf( "RESULT appear: windows 20, with WM_MOUSEMOVE %d, with WM_SETCURSOR %d\n", with_move, with_cursor );
        return 0;
    }

    hwnd = window( 0, 0, 800, 600 );
    pump( 500 );
    if (!strncmp( mode, "raw", 3 ))
    {
        RAWINPUTDEVICE dev = { 1, 2, 0, 0 };
        if (!RegisterRawInputDevices( &dev, 1, sizeof(dev) )) printf( "RegisterRawInputDevices failed %lu\n", GetLastError() );
    }
    if (!strcmp( mode, "watch" )) watch = 1;
    else SetCursorPos( MX, MY );
    pump( 500 );
    if (!strcmp( mode, "rawclip" ))
    {
        RECT rect = { MX - 50, MY - 50, MX + 50, MY + 50 };
        ClipCursor( &rect );
        pump( 200 );
    }
    moves = inputs = empty = in_x = in_y = 0;
    printf( "READY\n" );
    if (watch) pump( end );
    else for (end += GetTickCount(); (int)(end - GetTickCount()) > 0; frames++)
    {
        int before = moves;

        pump( 10 );
        if (moves == before) continue;
        if (last_x == MX && last_y == MY) continue;
        off++;
        sum_x += last_x - MX; sum_y += last_y - MY;
        last_x = MX; last_y = MY;
        SetCursorPos( MX, MY );
    }
    printf( "RESULT %s: frames %lu, off the middle %d, way %d,%d, WM_INPUT %d (empty %d), way %d,%d\n", mode, frames, off,
            sum_x, sum_y, inputs, empty, in_x, in_y );
    ClipCursor( NULL );
    return 0;
}
