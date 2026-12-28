/*
 * secure-pointer: a window on a desktop with the name of the secure desktop, for the pointer's picture there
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

/* secure-pointer.exe SECONDS [secure]: a window of 400x200 at 200,200 with an arrow, and in it at 100,50 an edit field of 200x100.
 * With "secure" it is shown by a second process on the desktop "Winlogon", which is made for it and gets the input: the X11 driver
 * covers the screen there, as for the administrator's prompt. Only without the enforcement of an installed system.
 * Build: x86_64-w64-mingw32-gcc -municode -o secure-pointer.exe secure-pointer.c -lgdi32 -luser32 */

#include <windows.h>
#include <stdio.h>

static int secure( const WCHAR *seconds )
{
    static WCHAR name[] = L"Winlogon";
    HDESK old = GetThreadDesktop( GetCurrentThreadId() ), desktop;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR exe[MAX_PATH], cmd[MAX_PATH + 40];

    if (!(desktop = CreateDesktopW( name, NULL, NULL, 0, GENERIC_ALL, NULL ))) return printf( "no desktop, error %lu\n", GetLastError() );
    GetModuleFileNameW( NULL, exe, MAX_PATH );
    wsprintfW( cmd, L"\"%s\" %s", exe, seconds );
    si.lpDesktop = name;
    if (!SwitchDesktop( desktop )) return printf( "no switch, error %lu\n", GetLastError() );
    if (!CreateProcessW( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return printf( "no process, error %lu\n", GetLastError() );
    WaitForSingleObject( pi.hProcess, INFINITE );
    SwitchDesktop( old );
    CloseDesktop( desktop );
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    DWORD end = GetTickCount() + (argc > 1 ? _wtoi( argv[1] ) : 20) * 1000;
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    MSG msg;

    if (argc > 2) return secure( argv[1] );
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"SecurePointer";
    wc.hCursor = LoadCursorW( NULL, (const WCHAR *)IDC_ARROW );
    wc.hbrBackground = GetStockObject( WHITE_BRUSH );
    RegisterClassW( &wc );
    hwnd = CreateWindowExW( WS_EX_TOPMOST, wc.lpszClassName, L"Secure pointer", WS_POPUP | WS_VISIBLE, 200, 200, 400, 200, NULL, NULL, NULL, NULL );
    CreateWindowExW( 0, L"Edit", L"text", WS_CHILD | WS_VISIBLE | WS_BORDER, 100, 50, 200, 100, hwnd, NULL, NULL, NULL );
    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 20 );
    }
    return 0;
}
