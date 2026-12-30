/*
 * hook-key-order: a slow low-level keyboard hook and quick keys
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/* hook-key-order.exe LOG SECONDS: a window with the focus and a low-level keyboard hook that takes 100 ms for each key, as one
 * of a busy shell does. LOG gets "ready", then a line for each key: "hook MSG VKEY FLAGS" and "window MSG VKEY".
 * Build: x86_64-w64-mingw32-gcc -municode -o hook-key-order.exe hook-key-order.c -lgdi32 -luser32 */

#include <windows.h>
#include <stdio.h>

static FILE *out;

static DWORD WINAPI hook_thread( void *arg );

static LRESULT CALLBACK hook_proc( int code, WPARAM wp, LPARAM lp )
{
    const KBDLLHOOKSTRUCT *kb = (const KBDLLHOOKSTRUCT *)lp;

    if (code == HC_ACTION)
    {
        Sleep( 100 );
        fprintf( out, "hook %Ix %lx %lx\n", wp, kb->vkCode, kb->flags );
        fflush( out );
    }
    return CallNextHookEx( NULL, code, wp, lp );
}

static DWORD WINAPI hook_thread( void *arg )
{
    MSG msg;

    SetWindowsHookExW( WH_KEYBOARD_LL, hook_proc, GetModuleHandleW( NULL ), 0 );
    SetEvent( arg );
    while (GetMessageW( &msg, NULL, 0, 0 )) DispatchMessageW( &msg );
    return 0;
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)
    {
        fprintf( out, "window %x %Ix\n", msg, wp );
        fflush( out );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

int wmain( int argc, WCHAR **argv )
{
    HANDLE event = CreateEventW( NULL, TRUE, FALSE, NULL );
    WNDCLASSW wc = { 0 };
    DWORD end;
    HWND hwnd;
    MSG msg;

    if (argc < 3 || !(out = _wfopen( argv[1], L"w" ))) return 2;
    CloseHandle( CreateThread( NULL, 0, hook_thread, event, 0, NULL ));
    WaitForSingleObject( event, INFINITE );
    wc.lpfnWndProc = proc;
    wc.hbrBackground = GetSysColorBrush( COLOR_WINDOW );
    wc.lpszClassName = L"HookKeyOrder";
    RegisterClassW( &wc );
    hwnd = CreateWindowExW( 0, L"HookKeyOrder", L"HookKeyOrder", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 300, 200, 400, 300, NULL, NULL,
                            NULL, NULL );
    SetForegroundWindow( hwnd );
    end = GetTickCount() + _wtoi( argv[2] ) * 1000;
    fprintf( out, "ready\n" );
    fflush( out );
    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 5 );
    }
    return 0;
}
