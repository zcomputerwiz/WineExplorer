/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * BINT-26 follow-up (bint31): two windows on one thread, for the taskbar's thread rule (Windows 10 19045 keeps the taskbar lowered
 * while a window of the full-screen window's own thread is in front). Window "fs-twowin full" is a WS_POPUP over the whole
 * primary monitor, "fs-twowin second" a captioned window on the same thread. Commands are files in the directory named by
 * argv[1], each removed when taken: "second" gives the second window the foreground, "full" the full-screen one, "raise" sends it to the bottom and back to the top of the z-order (a restack as games do: HWND_TOP alone is no change to Wine when the window is on top), "caption" gives the full-screen window a caption in place (SetWindowLong + SWP_FRAMECHANGED, same rectangle), "shrink" makes
 * the full-screen window small (a caption-less 300x200 window), "kill" destroys it, "quit" ends the program.
 * Prints the thread of its console window (if any) next to its own thread. Build:
 *   x86_64-w64-mingw32-gcc -municode -mwindows -O2 -o fs-twowin.exe scripts/fs-twowin.c -luser32 -lgdi32 -lkernel32 */
#include <windows.h>
#include <stdio.h>

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static BOOL take( const WCHAR *dir, const WCHAR *name )
{
    WCHAR path[MAX_PATH];
    swprintf( path, MAX_PATH, L"%ls/%ls", dir, name );
    return DeleteFileW( path );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = { 0 };
    HWND full, second, console = GetConsoleWindow();
    int cx = GetSystemMetrics( SM_CXSCREEN ), cy = GetSystemMetrics( SM_CYSCREEN );
    DWORD tid = GetCurrentThreadId();
    const WCHAR *dir = argc > 1 ? argv[1] : L".";
    /* argv[2] "other": the program of the other-program rounds: no full-screen window (a 1x1 hidden one), titles "fs-other ...",
     * the second window at 600,300; its command "topmost" makes the second window topmost without activating it */
    BOOL other = argc > 2 && !wcscmp( argv[2], L"other" );
    BOOL alive = TRUE;
    MSG msg;

    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW( NULL );
    wc.lpszClassName = L"fs_twowin";
    wc.hbrBackground = (HBRUSH)GetStockObject( BLACK_BRUSH );
    RegisterClassW( &wc );
    full = CreateWindowW( L"fs_twowin", other ? L"fs-other full" : L"fs-twowin full", other ? WS_POPUP : WS_POPUP | WS_VISIBLE, 0, 0,
                          other ? 1 : cx, other ? 1 : cy, NULL, NULL, wc.hInstance, NULL );
    second = CreateWindowW( L"fs_twowin", other ? L"fs-other second" : L"fs-twowin second", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            other ? 600 : 100, other ? 300 : 100, 400, 300, NULL, NULL, wc.hInstance, NULL );
    if (!other) SetForegroundWindow( full );
    {
        WCHAR path[MAX_PATH];
        FILE *f;
        swprintf( path, MAX_PATH, L"%ls/info", dir );
        if ((f = _wfopen( path, L"w" )))
        {
            fprintf( f, "thread %lu console-window %p console-thread %lu\n", tid, console,
                     console ? GetWindowThreadProcessId( console, NULL ) : 0 );
            fclose( f );
        }
    }
    while (alive)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
        if (take( dir, L"second" )) SetForegroundWindow( second );
        if (take( dir, L"full" )) SetForegroundWindow( full );
        if (take( dir, L"hide" )) ShowWindow( second, SW_HIDE );   /* the foreground passes to the next window */
        if (take( dir, L"showtop" ))   /* topmost and shown without the foreground */
        {
            SetWindowPos( second, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW );
        }
        if (take( dir, L"topmost" )) SetWindowPos( second, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
        if (take( dir, L"raise" ))
        {
            SetWindowPos( full, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
            Sleep( 300 );
            SetWindowPos( full, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
        }
        if (take( dir, L"caption" ))
        {
            SetWindowLongW( full, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE );
            SetWindowPos( full, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
        }
        if (take( dir, L"shrink" )) SetWindowPos( full, NULL, 200, 200, 300, 200, SWP_NOZORDER );
        if (take( dir, L"kill" )) DestroyWindow( full );
        if (take( dir, L"quit" )) alive = FALSE;
        Sleep( 50 );
    }
    return 0;
}
