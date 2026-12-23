/*
 * Takes pictures of cx-probe's acrylic patches (LocalState\looks.txt with "acrylic") on a computer that somebody uses.
 * It waits until there was no input for a while, starts the probe, puts an opaque window of its own right behind it, and
 * takes the probe's rectangle only, and only while nothing else covers it: over white, black and stripes, the probe
 * active, then over stripes and white with a small window of its own active. It sends no input and changes no setting; any
 * input of the user ends it at once and closes the probe. About 12 s in all.
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * usage: looks-host.exe OUT PROBELOG APPID [IDLESECONDS [WAITMINUTES]]
 * OUT: 'LOOKSHST', then for each picture: 16 bytes name, int width, height, the pixels.
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -o looks-host.exe looks-host.c -lgdi32 -lshell32
 */
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MARGIN 160   /* of the window behind; the blur reaches about 90 px */

static int paint;    /* 0 white, 1 black, 2 stripes */
static DWORD input_at;
static HWND probe, back, own;

static DWORD last_input(void)
{
    LASTINPUTINFO info = { sizeof(info) };
    GetLastInputInfo( &info );
    return info.dwTime;
}

static LRESULT CALLBACK back_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        RECT rc, r;
        HDC dc = BeginPaint( hwnd, &ps );
        int y;

        GetClientRect( hwnd, &rc );
        FillRect( dc, &rc, GetStockObject( paint == 1 ? BLACK_BRUSH : WHITE_BRUSH ) );
        for (y = 0; paint == 2 && y < rc.right; y += 80)
        {
            SetRect( &r, y, 0, y + 40, rc.bottom );
            FillRect( dc, &r, GetStockObject( BLACK_BRUSH ) );
        }
        EndPaint( hwnd, &ps );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static BOOL CALLBACK find_probe( HWND hwnd, LPARAM lp )
{
    WCHAR cls[64], title[128];

    if (!IsWindowVisible( hwnd )) return TRUE;
    GetClassNameW( hwnd, cls, ARRAYSIZE(cls) );
    GetWindowTextW( hwnd, title, ARRAYSIZE(title) );
    if (wcscmp( cls, L"ApplicationFrameWindow" ) || wcscmp( title, L"XamlProbe" )) return TRUE;
    *(HWND *)lp = hwnd;
    return FALSE;
}

static BOOL log_has( const WCHAR *path, const char *what )
{
    static char text[1 << 18];
    HANDLE f = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL );
    DWORD got = 0;

    if (f == INVALID_HANDLE_VALUE) return FALSE;
    ReadFile( f, text, sizeof(text) - 1, &got, NULL );
    CloseHandle( f );
    text[got] = 0;
    return strstr( text, what ) != NULL;
}

static void stop( const char *why, int code )
{
    if (own) DestroyWindow( own );
    if (probe) PostMessageW( probe, WM_CLOSE, 0, 0 );
    Sleep( 300 );
    if (back) DestroyWindow( back );
    printf( "%s\n", why );
    exit( code );
}

static void run( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        if (last_input() != input_at) stop( "STOPPED: input", 3 );
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 20, QS_ALLINPUT );
    } while ((int)(end - GetTickCount()) > 0);
}

/* the probe's rectangle, when nothing but the probe is at any of 20 x 20 points of it */
static void take( FILE *out, const char *name, const RECT *rc )
{
    int w = rc->right - rc->left, h = rc->bottom - rc->top, x, y;
    BITMAPINFO bi = { { sizeof(bi.bmiHeader), w, -h, 1, 32 } };
    char tag[16] = { 0 };
    HDC screen, mem;
    HBITMAP bmp;
    void *bits;

    for (y = 0; y < 20; y++) for (x = 0; x < 20; x++)
    {
        POINT pt = { rc->left + 9 + (w - 18) * x / 19, rc->top + 3 + (h - 12) * y / 19 };
        HWND hit = WindowFromPoint( pt );
        if (!hit || GetAncestor( hit, GA_ROOT ) != probe) stop( "STOPPED: something else is over the probe", 4 );
    }
    screen = GetDC( NULL );
    mem = CreateCompatibleDC( screen );
    bmp = CreateDIBSection( screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0 );
    SelectObject( mem, bmp );
    BitBlt( mem, 0, 0, w, h, screen, rc->left, rc->top, SRCCOPY );
    GdiFlush();
    strncpy( tag, name, sizeof(tag) - 1 );
    fwrite( tag, sizeof(tag), 1, out );
    fwrite( &w, 4, 1, out );
    fwrite( &h, 4, 1, out );
    fwrite( bits, 4, w * h, out );
    DeleteDC( mem );
    DeleteObject( bmp );
    ReleaseDC( NULL, screen );
    printf( "%-16s probe in front %d\n", name, GetForegroundWindow() == probe );
}

static void show( int what, DWORD ms )
{
    paint = what;
    InvalidateRect( back, NULL, FALSE );
    UpdateWindow( back );
    run( ms );
}

int wmain( int argc, WCHAR **argv )
{
    int idle = argc > 4 ? _wtoi( argv[4] ) : 60, minutes = argc > 5 ? _wtoi( argv[5] ) : 60, i;
    WNDCLASSW wc = { 0 };
    WCHAR app[256];
    DWORD thread;
    FILE *out;
    RECT rc;

    if (argc < 4) return 2;
    setvbuf( stdout, NULL, _IONBF, 0 );
    SetProcessDPIAware();
    for (i = 0; GetTickCount() - last_input() < idle * 1000u; i++)
    {
        if (i > minutes * 60) { printf( "NOT RUN: never %d s without input\n", idle ); return 1; }
        Sleep( 1000 );
    }
    input_at = last_input();
    if (!(out = _wfopen( argv[1], L"wb" ))) return 1;
    fwrite( "LOOKSHST", 8, 1, out );
    wc.lpfnWndProc = back_proc;
    wc.lpszClassName = L"looks_host_back";
    wc.hCursor = LoadCursorW( NULL, (WCHAR *)IDC_ARROW );
    RegisterClassW( &wc );

    swprintf( app, ARRAYSIZE(app), L"shell:AppsFolder\\%ls", argv[3] );
    ShellExecuteW( NULL, NULL, app, NULL, NULL, SW_SHOWNORMAL );
    for (i = 0; i < 200 && !log_has( argv[2], "looks ready" ); i++) run( 50 );
    EnumWindows( find_probe, (LPARAM)&probe );
    if (!probe) stop( "no probe window", 1 );
    GetWindowRect( probe, &rc );
    printf( "window %ld,%ld %ldx%ld, dpi %u, in front %d\n", rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
            GetDpiForWindow( probe ), GetForegroundWindow() == probe );
    back = CreateWindowExW( WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"looks_host_back", L"looks-host", WS_POPUP, rc.left - MARGIN,
                            rc.top - MARGIN, rc.right - rc.left + 2 * MARGIN, rc.bottom - rc.top + 2 * MARGIN, 0, 0, 0, 0 );
    SetWindowPos( back, probe, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW );
    show( 0, 1500 ); take( out, "active white", &rc );
    show( 1, 1200 ); take( out, "active black", &rc );
    show( 2, 1200 ); take( out, "active stripes", &rc );

    /* a small window beside the probe, over the one behind it, takes the foreground */
    own = CreateWindowExW( WS_EX_TOOLWINDOW, L"looks_host_back", L"looks-host", WS_POPUP | WS_VISIBLE, rc.right + 20, rc.top, 60, 40, back, 0, 0, 0 );
    thread = GetWindowThreadProcessId( GetForegroundWindow(), NULL );
    AttachThreadInput( GetCurrentThreadId(), thread, TRUE );
    SetForegroundWindow( own );
    AttachThreadInput( GetCurrentThreadId(), thread, FALSE );
    SetWindowPos( back, probe, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
    printf( "own window in front %d\n", GetForegroundWindow() == own );
    run( 1500 ); take( out, "inactive stripes", &rc );
    show( 0, 1200 ); take( out, "inactive white", &rc );
    fclose( out );
    stop( "done", 0 );
    return 0;
}
