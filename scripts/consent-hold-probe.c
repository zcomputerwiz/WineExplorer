/*
 * A stand-in for the elevation broker and its prompt, for wayland-consent.sh (BINT-103). Without enforced elevation any
 * program may make the desktop WinSta0\Winlogon.
 *
 *   consent-hold-probe.exe program       a window with a blue client area on the user's desktop
 *   consent-hold-probe.exe broker        makes the desktop, switches to it, starts "prompt" on it, and switches back when that has ended
 *   consent-hold-probe.exe broker start  the same, and then starts "started" on the user's desktop, as after a "Yes"
 *   consent-hold-probe.exe prompt        a window with a red client area, on the desktop it was started on
 *   consent-hold-probe.exe started       a window with a green client area
 *
 * Each window writes its keys, clicks and activations as lines, to the file named after its role if there is one, and ends with the key Q.
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -o consent-hold-probe.exe consent-hold-probe.c -lgdi32 -luser32
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include <stdio.h>

static const WCHAR *who;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    switch (msg)
    {
    case WM_CHAR:
        printf( "%ls: key %c\n", who, (int)wp );
        if (wp == 'q') DestroyWindow( hwnd );
        return 0;
    case WM_LBUTTONDOWN: printf( "%ls: click\n", who ); break;
    case WM_ACTIVATE: printf( "%ls: %s\n", who, LOWORD(wp) ? "active" : "not active" ); break;
    case WM_DESTROY: PostQuitMessage( 0 ); return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static int window( COLORREF color, int x, int y, int width, int height )
{
    WNDCLASSW wc = { .lpfnWndProc = proc, .lpszClassName = L"consent-hold", .hbrBackground = CreateSolidBrush( color ) };
    MSG msg;

    wc.hCursor = LoadCursorW( 0, (const WCHAR *)IDC_ARROW );
    RegisterClassW( &wc );
    CreateWindowExW( 0, L"consent-hold", who, WS_CAPTION | WS_SYSMENU | WS_VISIBLE, x, y, width, height, 0, 0, 0, 0 );
    while (GetMessageW( &msg, 0, 0, 0 ) > 0)
    {
        TranslateMessage( &msg );
        DispatchMessageW( &msg );
    }
    printf( "%ls: end\n", who );
    return 0;
}

static int broker( BOOL start )
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR path[MAX_PATH], cmd[MAX_PATH + 16];
    HDESK desktop, before = OpenInputDesktop( 0, FALSE, DESKTOP_SWITCHDESKTOP );

    if (!(desktop = CreateDesktopW( L"Winlogon", NULL, NULL, 0, DESKTOP_SWITCHDESKTOP | DESKTOP_READOBJECTS, NULL )))
    {
        printf( "broker: no desktop, error %lu\n", GetLastError() );
        return 1;
    }
    GetModuleFileNameW( 0, path, MAX_PATH );
    swprintf( cmd, MAX_PATH + 16, L"\"%ls\" prompt", path );
    si.lpDesktop = (WCHAR *)L"WinSta0\\Winlogon";
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle( STD_INPUT_HANDLE );
    si.hStdOutput = GetStdHandle( STD_OUTPUT_HANDLE );
    si.hStdError = GetStdHandle( STD_ERROR_HANDLE );
    if (!SwitchDesktop( desktop )) printf( "broker: no switch, error %lu\n", GetLastError() );   /* first, as the real one */
    if (!CreateProcessW( path, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi )) return 1;
    WaitForSingleObject( pi.hProcess, 60000 );
    if (!SwitchDesktop( before )) printf( "broker: no switch back, error %lu\n", GetLastError() );
    if (start)   /* at once, as the real one */
    {
        swprintf( cmd, MAX_PATH + 16, L"\"%ls\" started", path );
        si.lpDesktop = (WCHAR *)L"WinSta0\\Default";
        if (!CreateProcessW( path, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi )) return 1;
        WaitForSingleObject( pi.hProcess, 60000 );
    }
    printf( "broker: end\n" );
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    setvbuf( stdout, NULL, _IONBF, 0 );
    who = argc > 1 ? argv[1] : L"";
    /* an elevated program has no output of its caller's */
    if (argc > 2 && wcscmp( who, L"broker" ) && !_wfreopen( argv[2], L"w", stdout )) return 3;
    setvbuf( stdout, NULL, _IONBF, 0 );
    if (!wcscmp( who, L"program" )) return window( RGB( 64, 96, 128 ), 150, 120, 600, 400 );
    if (!wcscmp( who, L"prompt" )) return window( RGB( 192, 32, 32 ), 700, 300, 400, 240 );
    if (!wcscmp( who, L"started" )) return window( RGB( 32, 160, 32 ), 100, 480, 300, 200 );
    if (!wcscmp( who, L"broker" )) return broker( argc > 2 && !wcscmp( argv[2], L"start" ) );
    printf( "program, broker, prompt or started\n" );
    return 2;
}
