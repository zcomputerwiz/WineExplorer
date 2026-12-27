/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* late-move-probe.c: a program that starts the move loop only after the pointer has gone 20 pixels with the button down (SC_MOVE or
 * WM_NCLBUTTONDOWN from WM_MOUSEMOVE, as programs with a title bar of their own do). Does its window go as far as the pointer went
 * since the press, or since the loop began (BINT-121)? The pointer goes 10, 20, 40 and 70 pixels to the right of the press. With
 * SendInput by itself; "late-move-probe wait" waits for a pointer from outside (Wayland), prints the place of the press and ends
 * after four drags.
 * x86_64-w64-mingw32-gcc -municode -O2 -o late-move-probe.exe late-move-probe.c -luser32 -lgdi32 */
#include <windows.h>
#include <stdio.h>
#include <wchar.h>

static int way;                     /* how the loop is started */
static POINT press, begin;
static BOOL down;
static HANDLE done;
static const char *ways[] = { "SC_MOVE + 2, lParam 0", "SC_MOVE + 2, lParam the present place", "WM_NCLBUTTONDOWN, present place",
                              "WM_NCLBUTTONDOWN, place of the press" };

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    POINT pt;
    switch (msg)
    {
    case WM_LBUTTONDOWN:
        GetCursorPos( &press );
        down = TRUE;
        SetCapture( hwnd );
        return 0;
    case WM_MOUSEMOVE:
        GetCursorPos( &pt );
        if (!down || abs( pt.x - press.x ) < 20) return 0;
        down = FALSE;
        begin = pt;
        ReleaseCapture();
        switch (way)
        {
        case 0: SendMessageW( hwnd, WM_SYSCOMMAND, SC_MOVE + HTCAPTION, 0 ); break;
        case 1: SendMessageW( hwnd, WM_SYSCOMMAND, SC_MOVE + HTCAPTION, MAKELPARAM( pt.x, pt.y )); break;
        case 2: SendMessageW( hwnd, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM( pt.x, pt.y )); break;
        case 3: SendMessageW( hwnd, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM( press.x, press.y )); break;
        }
        SetEvent( done );
        return 0;
    case WM_DESTROY:
        PostQuitMessage( 0 );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void mouse( int x, int y, DWORD flags )
{
    INPUT input = { INPUT_MOUSE };
    input.mi.dx = (x * 65536 + 32768) / GetSystemMetrics( SM_CXSCREEN );
    input.mi.dy = (y * 65536 + 32768) / GetSystemMetrics( SM_CYSCREEN );
    input.mi.dwFlags = flags | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE;
    SendInput( 1, &input, sizeof(input) );
    Sleep( 150 );
}

static DWORD CALLBACK drag( void *arg )
{
    HWND hwnd = arg;
    static const int steps[] = { 10, 20, 40, 70 };
    RECT rect;
    int i;
    GetWindowRect( hwnd, &rect );
    mouse( rect.left + 100, rect.top + 100, 0 );
    mouse( rect.left + 100, rect.top + 100, MOUSEEVENTF_LEFTDOWN );
    for (i = 0; i < 4; i++) mouse( rect.left + 100 + steps[i], rect.top + 100, 0 );
    mouse( rect.left + 170, rect.top + 100, MOUSEEVENTF_LEFTUP );
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    BOOL wait = argc > 1 && !wcscmp( argv[1], L"wait" );
    WNDCLASSW wc = { 0, proc, 0, 0, GetModuleHandleW( NULL ), 0, LoadCursorW( NULL, (const WCHAR *)IDC_ARROW ),
                     CreateSolidBrush( RGB( 0, 0, 255 )), NULL, L"late move" };
    RECT before, after;
    HWND hwnd;
    MSG msg;

    setvbuf( stdout, NULL, _IONBF, 0 );
    RegisterClassW( &wc );
    done = CreateEventW( NULL, FALSE, FALSE, NULL );
    hwnd = CreateWindowExW( wait ? 0 : WS_EX_TOPMOST, L"late move", L"late move", WS_POPUP | WS_VISIBLE | WS_SYSMENU, 200, 200, 400, 300,
                            NULL, NULL, wc.hInstance, NULL );
    SetForegroundWindow( hwnd );
    for (way = 0; way < 4; way++)
    {
        DWORD end = GetTickCount() + (wait ? 30000 : 6000), tid;
        SetWindowPos( hwnd, 0, 200, 200, 0, 0, SWP_NOSIZE | SWP_NOZORDER );
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        GetWindowRect( hwnd, &before );
        down = FALSE;
        printf( "ready %d\n", way );
        if (!wait) CloseHandle( CreateThread( NULL, 0, drag, hwnd, 0, &tid ));
        while (WaitForSingleObject( done, 0 ) && (int)(end - GetTickCount()) > 0)
        {
            MsgWaitForMultipleObjects( 0, NULL, FALSE, 50, QS_ALLINPUT );
            while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        }
        for (end = GetTickCount() + 800; (int)(end - GetTickCount()) > 0; Sleep( 20 ))
            while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        GetWindowRect( hwnd, &after );
        printf( "%s: press at %ld,%ld, loop began at %ld,%ld, window moved by %ld,%ld\n", ways[way], press.x, press.y, begin.x, begin.y,
                after.left - before.left, after.top - before.top );
    }
    printf( "end\n" );
    return 0;
}
