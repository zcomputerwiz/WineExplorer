/*
 * screen-read-probe: what a program gets that copies from the screen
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

/* screen-read-probe.exe LOG RAW SECONDS: a window with a pattern on each monitor and one of another process, then reads the
 * screen. RAW gets the whole virtual screen (32 bits a pixel, top down), LOG "virtual X Y W H", a "monitor L T R B" for each
 * monitor, "PASS ..." or "FAIL ..." for what the program sees itself, and "done". The windows stay SECONDS more, for a
 * picture of the compositor's to compare with.
 * screen-read-probe.exe clip PPM: the picture on the clipboard as a file, then takes it off the clipboard. Prints "clip W H" (or
 * "no picture") and "bounds L T R B", the active window as it is seen.
 * screen-read-probe.exe cursor LOG: for 60 seconds, each new place of the mouse pointer (GetCursorPos) as a line "X Y"; no window.
 * screen-read-probe.exe hotkey LOG: has Print Screen as its own hot key for 20 seconds; LOG gets "registered 1" and "pressed".
 * Build: x86_64-w64-mingw32-gcc -municode -o screen-read-probe.exe screen-read-probe.c -lgdi32 -luser32 -ldwmapi */

#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>

static FILE *out;
static RECT monitors[8];
static int monitor_count;

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 10 );
    }
}

/* another colour everywhere, so that a turned, mirrored or moved picture shows */
static COLORREF pattern( int x, int y )
{
    return RGB( x & 255, y & 255, (x / 256 * 64 + 100) & 255 );
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint( hwnd, &ps );
        int x, y;

        if (GetWindowLongPtrW( hwnd, GWLP_ID )) FillRect( hdc, &ps.rcPaint, GetSysColorBrush( COLOR_HIGHLIGHT ) );
        else
        {
            BITMAPINFO info = {{ sizeof(BITMAPINFOHEADER), 300, -200, 1, 32, BI_RGB }};
            static DWORD bits[200][300];

            for (y = 0; y < 200; y++) for (x = 0; x < 300; x++)
            {
                COLORREF c = pattern( x, y );
                bits[y][x] = GetRValue( c ) << 16 | GetGValue( c ) << 8 | GetBValue( c );
            }
            SetDIBitsToDevice( hdc, 0, 0, 300, 200, 0, 0, 0, 200, bits, &info, DIB_RGB_COLORS );
        }
        EndPaint( hwnd, &ps );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static HWND make( int x, int y, BOOL plain )
{
    HWND hwnd = CreateWindowExW( WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"ScreenRead", L"ScreenRead", WS_POPUP, x, y, 300, 200, NULL, NULL,
                                 NULL, NULL );
    SetWindowLongPtrW( hwnd, GWLP_ID, plain );
    ShowWindow( hwnd, SW_SHOWNA );
    UpdateWindow( hwnd );
    return hwnd;
}

static BOOL CALLBACK monitor_proc( HMONITOR monitor, HDC hdc, RECT *rect, LPARAM lp )
{
    if (monitor_count < 8) monitors[monitor_count++] = *rect;
    return TRUE;
}

static void same( const char *what, COLORREF got, COLORREF expect )
{
    int d = max( abs( GetRValue( got ) - GetRValue( expect ) ), max( abs( GetGValue( got ) - GetGValue( expect ) ),
                 abs( GetBValue( got ) - GetBValue( expect ) )));
    fprintf( out, "%s %s (%06lx, expected %06lx)\n", d <= 2 && got != CLR_INVALID ? "PASS" : "FAIL", what, got, expect );
}

static int clip( const WCHAR *name )
{
    BITMAPINFO info = {{ sizeof(BITMAPINFOHEADER) }};
    unsigned char *bits;
    HBITMAP bitmap = NULL;
    BITMAP bm;
    RECT rect;
    FILE *ppm;
    HDC hdc;
    int i;

    DwmGetWindowAttribute( GetForegroundWindow(), DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect) );
    printf( "bounds %ld %ld %ld %ld\n", rect.left, rect.top, rect.right, rect.bottom );
    for (i = 0; i < 20 && !OpenClipboard( NULL ); i++) Sleep( 50 );
    if (!(bitmap = GetClipboardData( CF_BITMAP )) || !GetObjectW( bitmap, sizeof(bm), &bm ))
    {
        CloseClipboard();
        printf( "no picture\n" );
        return 1;
    }
    printf( "clip %ld %ld\n", bm.bmWidth, bm.bmHeight );
    info.bmiHeader.biWidth = bm.bmWidth;
    info.bmiHeader.biHeight = -bm.bmHeight;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    bits = malloc( bm.bmWidth * bm.bmHeight * 4 );
    hdc = GetDC( NULL );
    GetDIBits( hdc, bitmap, 0, bm.bmHeight, bits, &info, DIB_RGB_COLORS );
    ReleaseDC( NULL, hdc );
    if (!(ppm = _wfopen( name, L"wb" ))) return 2;
    fprintf( ppm, "P6\n%ld %ld\n255\n", bm.bmWidth, bm.bmHeight );
    for (i = 0; i < bm.bmWidth * bm.bmHeight; i++)
    {
        unsigned char rgb[3] = { bits[i * 4 + 2], bits[i * 4 + 1], bits[i * 4] };
        fwrite( rgb, 3, 1, ppm );
    }
    fclose( ppm );
    EmptyClipboard();
    CloseClipboard();
    return 0;
}

static int cursor( const WCHAR *name )
{
    DWORD end = GetTickCount() + 60000;
    POINT pt, last = { -30000, -30000 };

    if (!(out = _wfopen( name, L"w" ))) return 2;
    while ((LONG)(end - GetTickCount()) > 0)
    {
        if (GetCursorPos( &pt ) && (pt.x != last.x || pt.y != last.y))
        {
            fprintf( out, "%ld %ld\n", pt.x, pt.y );
            fflush( out );
            last = pt;
        }
        Sleep( 50 );
    }
    return 0;
}

static int hotkey( const WCHAR *name )
{
    DWORD end = GetTickCount() + 20000;
    MSG msg;

    if (!(out = _wfopen( name, L"w" ))) return 2;
    fprintf( out, "registered %d\n", RegisterHotKey( NULL, 1, 0, VK_SNAPSHOT ) );
    fflush( out );
    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
            if (msg.message == WM_HOTKEY) { fprintf( out, "pressed\n" ); fflush( out ); }
        Sleep( 10 );
    }
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = { 0 };
    int vx = GetSystemMetrics( SM_XVIRTUALSCREEN ), vy = GetSystemMetrics( SM_YVIRTUALSCREEN );
    int vw = GetSystemMetrics( SM_CXVIRTUALSCREEN ), vh = GetSystemMetrics( SM_CYVIRTUALSCREEN ), i;
    BITMAPINFO info = {{ sizeof(BITMAPINFOHEADER), vw, -vh, 1, 32, BI_RGB }};
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR cmd[MAX_PATH + 16];
    HDC screen, mem, window;
    DWORD start, *bits;
    HWND other;
    BOOL ret;
    FILE *raw;

    wc.lpfnWndProc = proc;
    wc.hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW );
    wc.lpszClassName = L"ScreenRead";
    RegisterClassW( &wc );
    if (argc == 3 && !wcscmp( argv[1], L"clip" )) return clip( argv[2] );
    if (argc == 3 && !wcscmp( argv[1], L"hotkey" )) return hotkey( argv[2] );
    if (argc == 3 && !wcscmp( argv[1], L"cursor" )) return cursor( argv[2] );
    if (argc == 2)   /* the other process */
    {
        SetWindowTextW( make( 500, 60, TRUE ), L"ScreenReadOther" );
        pump( 60000 );
        return 0;
    }
    if (argc < 4 || !(out = _wfopen( argv[1], L"w" )) || !(raw = _wfopen( argv[2], L"wb" ))) return 2;

    EnumDisplayMonitors( NULL, NULL, monitor_proc, 0 );
    fprintf( out, "virtual %d %d %d %d\n", vx, vy, vw, vh );
    for (i = 0; i < monitor_count; i++)
    {
        fprintf( out, "monitor %ld %ld %ld %ld\n", monitors[i].left, monitors[i].top, monitors[i].right, monitors[i].bottom );
        make( monitors[i].left + 50, monitors[i].top + 60, FALSE );
    }
    GetModuleFileNameW( NULL, cmd, MAX_PATH );
    lstrcatW( cmd, L" other" );
    CreateProcessW( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
    pump( 4000 );
    other = FindWindowW( L"ScreenRead", L"ScreenReadOther" );

    screen = GetDC( NULL );
    mem = CreateCompatibleDC( screen );
    SelectObject( mem, CreateDIBSection( mem, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 ));
    ret = BitBlt( mem, 0, 0, vw, vh, screen, vx, vy, SRCCOPY );
    fprintf( out, "%s BitBlt of the whole screen\n", ret ? "PASS" : "FAIL" );
    GdiFlush();
    fwrite( bits, 4, vw * vh, raw );
    fclose( raw );

    for (i = 0; i < monitor_count; i++)
    {
        same( "GetPixel in a window", GetPixel( screen, monitors[i].left + 50 + 20, monitors[i].top + 60 + 150 ), pattern( 20, 150 ));
        same( "GetPixel in its corner", GetPixel( screen, monitors[i].left + 50 + 299, monitors[i].top + 60 + 199 ), pattern( 299, 199 ));
    }
    same( "the window of another process on the screen", GetPixel( screen, 600, 100 ), GetSysColor( COLOR_HIGHLIGHT ));
    window = GetDC( other );
    same( "the window of another process by its own DC", GetPixel( window, 10, 10 ), GetSysColor( COLOR_HIGHLIGHT ));
    ReleaseDC( other, window );
    window = GetWindowDC( GetDesktopWindow() );
    same( "the desktop window's DC", GetPixel( window, monitors[0].left + 70, monitors[0].top + 210 ), pattern( 20, 150 ));
    ReleaseDC( GetDesktopWindow(), window );
    window = CreateDCW( L"DISPLAY", NULL, NULL, NULL );
    same( "the DC of the display", GetPixel( window, 70, 210 ), pattern( 20, 150 ));
    DeleteDC( window );

    SetStretchBltMode( mem, COLORONCOLOR );
    StretchBlt( mem, 0, 0, 150, 100, screen, 50, 60, 300, 200, SRCCOPY );
    same( "StretchBlt to the half", GetPixel( mem, 40, 50 ), GetPixel( screen, 50 + 80, 60 + 100 ));
    BitBlt( mem, 0, 0, 10, 10, screen, 50, 60, SRCCOPY );
    same( "a small part", GetPixel( mem, 5, 9 ), pattern( 5, 9 ));

    start = GetTickCount();
    for (i = 0; i < 50; i++) GetPixel( screen, 70, 210 );
    fprintf( out, "50 times GetPixel: %lu ms\n", GetTickCount() - start );
    ReleaseDC( NULL, screen );
    fprintf( out, "done\n" );
    fclose( out );
    pump( _wtoi( argv[3] ) * 1000 );
    TerminateProcess( pi.hProcess, 0 );
    return 0;
}
