/*
 * small-damage-probe: a window that changes a square of 10x10 pixels five times a second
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

/* small-damage-probe SECONDS: a window of 600x400 at 200,150. Prints "ready" once it has been drawn.
 * Build: x86_64-w64-mingw32-gcc -municode -o small-damage-probe.exe small-damage-probe.c -lgdi32 -luser32 */

#include <windows.h>
#include <stdio.h>

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = { .lpfnWndProc = DefWindowProcW, .lpszClassName = L"small-damage-probe" };
    DWORD end = GetTickCount() + (argc > 1 ? _wtoi( argv[1] ) : 60) * 1000, start = GetTickCount();
    HBRUSH brushes[2];
    BOOL told = FALSE;
    int step = 0;
    HWND hwnd;
    MSG msg;

    SetProcessDPIAware();
    setvbuf( stdout, NULL, _IONBF, 0 );
    brushes[0] = CreateSolidBrush( RGB( 255, 0, 0 ));
    brushes[1] = CreateSolidBrush( RGB( 0, 0, 255 ));
    wc.hInstance = GetModuleHandleW( NULL );
    wc.hCursor = LoadCursorW( NULL, (const WCHAR *)IDC_ARROW );
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW( &wc );
    hwnd = CreateWindowW( wc.lpszClassName, L"Small damage", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 150, 600, 400, 0, 0, wc.hInstance, 0 );
    SetForegroundWindow( hwnd );
    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        if (GetTickCount() - start > 3000)
        {
            RECT rect = { 200, 150, 210, 160 };
            HDC hdc = GetDC( hwnd );

            FillRect( hdc, &rect, brushes[step++ & 1] );
            ReleaseDC( hwnd, hdc );
            GdiFlush();
            if (!told) printf( "ready\n" );
            told = TRUE;
        }
        Sleep( 200 );
    }
    return 0;
}
