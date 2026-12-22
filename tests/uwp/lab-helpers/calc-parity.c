/*
 * WineExplorer UWP lab: drives the Store Calculator through one fixed script and captures its window after each step,
 * the same way on Windows and on Wine, so that the two runs can be compared picture by picture.
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

/*
 * usage: calc-parity.exe OUTDIR [step-ms] [width height [graph]]
 *
 * Waits for the Calculator's window (Windows: the top-level "ApplicationFrameWindow" titled Calculator; Wine: the
 * top-level CoreWindow), sizes it to width x height logical pixels (default 400 x 640), then runs the steps below with
 * the keyboard only (keys are the same on both systems; numpad operators so that the layout does not matter). After
 * each step it waits step-ms (default 2500) from the end of the step's keys (each key takes 300 ms) and writes
 * OUTDIR\NN-name.bmp (the window's visible bounds, from the screen) and a line in OUTDIR\steps.txt. While it waits it
 * reads the window's picture every 100 ms, and the line says when the picture was first and last seen changed and how
 * many pixels differ from the picture before the keys, or that it did not change. Every time in a line counts from the
 * moment before the step's first key; "keys took" says when the keys ended, and nothing is looked at before that, so a
 * first change at about that time may have come earlier. A page switch (Alt+digit) has its page when more than an
 * eighth of the window differs. If it has not step-ms after the keys, the step is watched 15 s longer: a page that
 * comes then gives a "LATE:" line and OUTDIR\NN-name-late.bmp, none gives a "LATE CHECK:" line; so a late page is told
 * from one that never came. A run with either line is not valid for comparing: run it again and report it. The -late pictures are
 * extra files: a comparison by the names of the reference run does not see them. At the end it goes back to Standard and restores the window's old size,
 * then posts WM_CLOSE. Nothing else on the system is changed.
 *
 * "graph" runs the graphing steps instead: the equation page, y = x^2, and its curve. They click, because the two
 * systems do not start with the same focus; positions are in logical pixels of the default 400 x 640 window.
 */

#include <windows.h>
#include <dwmapi.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HWND root, core;
static char outdir[MAX_PATH];
static FILE *steps;
static int step_ms = 2500, shot;
static BOOL on_windows;

static BOOL CALLBACK find_frame( HWND hwnd, LPARAM lparam )
{
    WCHAR cls[64], title[64];

    GetClassNameW( hwnd, cls, ARRAYSIZE(cls) );
    GetWindowTextW( hwnd, title, ARRAYSIZE(title) );
    if (!wcscmp( cls, L"ApplicationFrameWindow" ) && !wcscmp( title, L"Calculator" ) && IsWindowVisible( hwnd ))
    {
        *(HWND *)lparam = hwnd;
        return FALSE;
    }
    return TRUE;
}

static void step( const char *name, const char *what, WORD mod, WORD vk, const char *keys );

static void bounds( RECT *rc )
{
    if (FAILED(DwmGetWindowAttribute( root, DWMWA_EXTENDED_FRAME_BOUNDS, rc, sizeof(*rc) )))
        GetWindowRect( root, rc );
}

/* the window's picture, as capture() reads it */
static HBITMAP grab( RECT *rc, void **bits )
{
    BITMAPINFOHEADER bi = { sizeof(bi) };
    HDC screen, mem;
    HBITMAP bmp;
    int w, h;

    bounds( rc );
    w = rc->right - rc->left;
    h = rc->bottom - rc->top;
    bi.biWidth = w;
    bi.biHeight = -h;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    /* Windows: the screen (DWM composes the window; its own DC reads black). Wine: the window's own surface (the X
     * screen does not show what Uno draws, a window DC reads it back) */
    screen = on_windows ? GetDC( NULL ) : GetWindowDC( root );
    mem = CreateCompatibleDC( screen );
    bmp = CreateDIBSection( screen, (BITMAPINFO *)&bi, DIB_RGB_COLORS, bits, NULL, 0 );
    SelectObject( mem, bmp );
    if (on_windows) BitBlt( mem, 0, 0, w, h, screen, rc->left, rc->top, SRCCOPY );
    else BitBlt( mem, 0, 0, w, h, screen, 0, 0, SRCCOPY );
    GdiFlush();
    DeleteDC( mem );
    ReleaseDC( on_windows ? NULL : root, screen );
    return bmp;
}

/* what the picture did in a step; the times count from the moment before its first key. A page has come when more than
 * an eighth of the window differs from the picture before the keys: a key tip, a focus mark or a moved highlight is far
 * less, a page is a fifth and more */
static struct
{
    DWORD start;
    unsigned long long before, last;
    unsigned int *before_px;
    int size, differ, keys_ms, first_ms, last_ms, page_ms;
} watch;

static unsigned long long hash_of( const unsigned int *px, int n )
{
    unsigned long long hash = 1469598103934665603ull;
    int i;

    for (i = 0; i < n; i++) hash = (hash ^ (px[i] & 0xffffff)) * 1099511628211ull;
    return hash;
}

/* the picture's hash; sets watch.differ, the pixels that differ from the picture before the keys */
static unsigned long long picture_now(void)
{
    unsigned long long hash;
    const unsigned int *px;
    void *bits;
    HBITMAP bmp;
    RECT rc;
    int i, n, differ = 0;

    bmp = grab( &rc, &bits );
    px = bits;
    n = (rc.right - rc.left) * (rc.bottom - rc.top);
    hash = hash_of( px, n );
    if (n != watch.size) differ = max( n, watch.size );
    else for (i = 0; i < n; i++) if ((px[i] ^ watch.before_px[i]) & 0xffffff) differ++;
    watch.differ = differ;
    DeleteObject( bmp );
    return hash;
}

static void watch_start(void)
{
    void *bits;
    HBITMAP bmp;
    RECT rc;

    bmp = grab( &rc, &bits );
    watch.size = (rc.right - rc.left) * (rc.bottom - rc.top);
    free( watch.before_px );
    watch.before_px = malloc( watch.size * sizeof(*watch.before_px) );
    memcpy( watch.before_px, bits, watch.size * sizeof(*watch.before_px) );
    DeleteObject( bmp );
    watch.before = watch.last = hash_of( watch.before_px, watch.size );
    watch.keys_ms = watch.first_ms = watch.last_ms = watch.page_ms = -1;
    watch.differ = 0;
    watch.start = GetTickCount();
}

/* reads the picture every 100 ms until `until` ms after watch_start(); with stop_at_page, returns when a page has come */
static void watch_until( int until, BOOL stop_at_page )
{
    for (;;)
    {
        int now = GetTickCount() - watch.start;
        unsigned long long hash;

        if (now >= until) break;
        hash = picture_now();
        if (hash != watch.last)
        {
            now = GetTickCount() - watch.start;
            if (watch.first_ms < 0) watch.first_ms = now;
            watch.last_ms = now;
            watch.last = hash;
            if (watch.page_ms < 0 && watch.differ > watch.size / 8) watch.page_ms = now;
            if (stop_at_page && watch.page_ms >= 0) break;
        }
        now = GetTickCount() - watch.start;
        if (now < until) Sleep( min( 100, until - now ) );
    }
}

static void capture_as( const char *name, const char *what, const char *suffix );

static void capture( const char *name, const char *what )
{
    capture_as( name, what, NULL );
}

/* the step's wait, picture and line; a page switch whose page did not come is watched longer */
static void wait_capture( const char *name, const char *what, BOOL page_switch )
{
    char line[400], page[80] = "";

    watch.keys_ms = GetTickCount() - watch.start;
    watch_until( watch.keys_ms + step_ms, FALSE );
    if (page_switch && watch.page_ms >= 0) snprintf( page, sizeof(page), ", page after %d ms", watch.page_ms );
    if (watch.first_ms < 0)
        snprintf( line, sizeof(line), "%s; keys took %d ms, picture unchanged until %d ms after them",
                  what, watch.keys_ms, step_ms );
    else
        snprintf( line, sizeof(line), "%s; keys took %d ms, picture changed first after %d ms, last after %d ms%s, "
                  "%d of %d pixels differ%s", what, watch.keys_ms, watch.first_ms, watch.last_ms, page, watch.differ,
                  watch.size, watch.last == watch.before ? " (as before the keys)" : "" );
    capture( name, line );
    if (!page_switch || watch.page_ms >= 0) return;
    watch_until( watch.keys_ms + step_ms + 15000, TRUE );
    if (watch.page_ms < 0)
    {
        fprintf( steps, "%02d %s: LATE CHECK: no page in %d ms after the keys, %d of %d pixels differ\n", shot, name,
                 step_ms + 15000, watch.differ, watch.size );
        fflush( steps );
        return;
    }
    watch_until( watch.page_ms + 2000, FALSE );
    snprintf( line, sizeof(line), "LATE: page after %d ms, picture changed last after %d ms, %d of %d pixels differ",
              watch.page_ms, watch.last_ms, watch.differ, watch.size );
    capture_as( name, line, "-late" );
}

static void capture_as( const char *name, const char *what, const char *suffix )
{
    BITMAPFILEHEADER bf = { 0x4d42 };
    BITMAPINFOHEADER bi = { sizeof(bi) };
    char path[MAX_PATH];
    HBITMAP bmp;
    RECT rc;
    void *bits;
    FILE *f;
    int w, h;

    bmp = grab( &rc, &bits );
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    bi.biWidth = w;
    bi.biHeight = -h;
    bi.biPlanes = 1;
    bi.biBitCount = 32;
    /* a late picture keeps its step's number */
    if (!suffix) shot++;
    snprintf( path, sizeof(path), "%s\\%02d-%s%s.bmp", outdir, shot, name, suffix ? suffix : "" );
    if ((f = fopen( path, "wb" )))
    {
        bf.bfOffBits = sizeof(bf) + sizeof(bi);
        bf.bfSize = bf.bfOffBits + w * h * 4;
        fwrite( &bf, sizeof(bf), 1, f );
        fwrite( &bi, sizeof(bi), 1, f );
        fwrite( bits, 4, w * h, f );
        fclose( f );
    }
    fprintf( steps, "%02d %s%s: %s; window %ld,%ld %dx%d; foreground %s\n", shot, name, suffix ? suffix : "", what,
             rc.left, rc.top, w, h, GetForegroundWindow() == root ? "yes" : "no" );
    fflush( steps );
    printf( "%02d %s%s\n", shot, name, suffix ? suffix : "" );
    fflush( stdout );
    DeleteObject( bmp );
}

static void key( WORD vk, WORD mod )
{
    INPUT in[4];
    int n = 0;

    memset( in, 0, sizeof(in) );
    if (mod)
    {
        in[n].type = INPUT_KEYBOARD;
        in[n].ki.wVk = mod;
        in[n].ki.wScan = MapVirtualKeyW( mod, MAPVK_VK_TO_VSC );
        n++;
    }
    in[n].type = INPUT_KEYBOARD;
    in[n].ki.wVk = vk;
    in[n].ki.wScan = MapVirtualKeyW( vk, MAPVK_VK_TO_VSC );
    n++;
    in[n] = in[n - 1];
    in[n].ki.dwFlags = KEYEVENTF_KEYUP;
    n++;
    if (mod)
    {
        in[n] = in[0];
        in[n].ki.dwFlags = KEYEVENTF_KEYUP;
        n++;
    }
    SendInput( n, in, sizeof(INPUT) );
    Sleep( 300 );
}

/* a string of keys: digits and letters as themselves, + - * / as numpad keys, = as Enter, ^ as Shift+6,
 * ! as Escape, . as the period key */
static void type( const char *s )
{
    for (; *s; s++)
    {
        switch (*s)
        {
        case '+': key( VK_ADD, 0 ); break;
        case '-': key( VK_SUBTRACT, 0 ); break;
        case '*': key( VK_MULTIPLY, 0 ); break;
        case '/': key( VK_DIVIDE, 0 ); break;
        case '.': key( VK_OEM_PERIOD, 0 ); break;
        case '=': key( VK_RETURN, 0 ); break;
        case '!': key( VK_ESCAPE, 0 ); break;
        case '^': key( '6', VK_SHIFT ); break;
        default:  key( (WORD)toupper( (unsigned char)*s ), 0 ); break;
        }
    }
}

static void front(void)
{
    SetForegroundWindow( root );
    Sleep( 300 );
}

/* what is above the view in the window: nothing when it is extended into the title bar, else the system's caption */
static int view_top(void)
{
    POINT origin = { 0, 0 };
    RECT rc;

    if (on_windows) return 0;
    bounds( &rc );
    ClientToScreen( root, &origin );
    return origin.y - rc.top;
}

/* a click at logical pixels from the window's right (x < 0) or left edge, and from the top of the view */
static void click( int x, int y, int dpi )
{
    INPUT in[2];
    RECT rc;

    bounds( &rc );
    x = x < 0 ? rc.right + MulDiv( x, dpi, 96 ) : rc.left + MulDiv( x, dpi, 96 );
    SetCursorPos( x, rc.top + view_top() + MulDiv( y, dpi, 96 ) );
    Sleep( 200 );
    memset( in, 0, sizeof(in) );
    in[0].type = in[1].type = INPUT_MOUSE;
    in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput( 2, in, sizeof(INPUT) );
    Sleep( 500 );
}

static void graph_steps( int dpi )
{
    step( "graphing", "Alt+3", VK_MENU, '3', NULL );
    front(); click( -27, 57, dpi ); Sleep( step_ms ); capture( "equations", "click the equation switch" );
    front(); click( 180, 110, dpi ); Sleep( step_ms ); capture( "equation-box", "click the first equation" );
    step( "equation-typed", "x^2", 0, 0, "x^2" );
    step( "equation-entered", "Enter", 0, 0, "=" );
    front(); click( -60, 57, dpi ); Sleep( step_ms ); capture( "curve", "click the graph switch" );
}

static void button( DWORD flags )
{
    INPUT in;

    memset( &in, 0, sizeof(in) );
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flags;
    SendInput( 1, &in, sizeof(in) );
    Sleep( 300 );
}

/* moves the mouse there in steps, as a hand would (SetCursorPos alone makes no pointer message on Wine) */
static void move( int x, int y )
{
    int i, width = GetSystemMetrics( SM_CXSCREEN ), height = GetSystemMetrics( SM_CYSCREEN );
    POINT from;
    INPUT in;

    GetCursorPos( &from );
    memset( &in, 0, sizeof(in) );
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
    for (i = 1; i <= 10; i++)
    {
        in.mi.dx = ((from.x + (x - from.x) * i / 10) * 65536 + 32768) / width;
        in.mi.dy = ((from.y + (y - from.y) * i / 10) * 65536 + 32768) / height;
        SendInput( 1, &in, sizeof(in) );
        Sleep( 30 );
    }
}

static void state( const char *what )
{
    RECT rc;

    GetWindowRect( root, &rc );
    fprintf( steps, "%s: window %ld,%ld %ldx%ld, zoomed %d, iconic %d, view top %d\n", what, rc.left, rc.top,
             rc.right - rc.left, rc.bottom - rc.top, IsZoomed( root ), IsIconic( root ), view_top() );
    fflush( steps );
}

/* the caption buttons and the drag area of the extended title bar, with the mouse; the window closes at the end */
static void title_bar_steps( int dpi )
{
    RECT rc;
    int i;

    front();
    SetWindowPos( root, NULL, 120, 60, 0, 0, SWP_NOSIZE | SWP_NOZORDER );
    Sleep( 1000 );
    state( "start" );
    capture( "caption", "as it is" );
    bounds( &rc );
    move( rc.right - MulDiv( 23, dpi, 96 ), rc.top + MulDiv( 16, dpi, 96 ) );
    Sleep( 1000 ); capture( "close-hover", "the mouse over Close" );
    move( rc.right - MulDiv( 115, dpi, 96 ), rc.top + MulDiv( 16, dpi, 96 ) );
    Sleep( 1000 ); capture( "minimize-hover", "the mouse over Minimize" );
    move( rc.left + MulDiv( 200, dpi, 96 ), rc.top + MulDiv( 120, dpi, 96 ) );
    Sleep( 1000 ); capture( "no-hover", "the mouse in the content" );

    SetCursorPos( rc.left + MulDiv( 150, dpi, 96 ), rc.top + MulDiv( 16, dpi, 96 ) );
    Sleep( 300 );
    button( MOUSEEVENTF_LEFTDOWN );
    for (i = 1; i <= 6; i++)
    {
        SetCursorPos( rc.left + MulDiv( 150, dpi, 96 ) + 10 * i, rc.top + MulDiv( 16, dpi, 96 ) + 5 * i );
        Sleep( 100 );
    }
    button( MOUSEEVENTF_LEFTUP );
    Sleep( 1000 ); state( "dragged by 60,30" );

    click( -69, 16, dpi ); Sleep( 2500 ); state( "maximize button" ); capture( "maximized", "the Maximize button" );
    click( -69, 16, dpi ); Sleep( 2500 ); state( "restore button" ); capture( "restored", "the Restore button" );
    click( -115, 16, dpi ); Sleep( 2500 ); state( "minimize button" );
    ShowWindow( root, SW_RESTORE ); Sleep( 2500 ); state( "restored by the test" ); capture( "back", "after minimizing" );
    click( -23, 16, dpi ); Sleep( 4000 );
    fprintf( steps, "close button: window %s\n", IsWindow( root ) && IsWindowVisible( root ) ? "still there" : "closed" );
}

/* maximized and restored by the window manager's functions, with a capture soon after and one later */
static void maximize_steps(void)
{
    front();
    ShowWindow( root, SW_MAXIMIZE ); Sleep( 2500 ); state( "maximized" ); capture( "maximized", "ShowWindow" );
    Sleep( 5000 ); capture( "maximized-later", "5 s later" );
    ShowWindow( root, SW_RESTORE ); Sleep( 2500 ); state( "restored" ); capture( "restored", "ShowWindow" );
    SetWindowPos( root, NULL, 0, 0, 900, 700, SWP_NOMOVE | SWP_NOZORDER );
    Sleep( 2500 ); state( "sized to 900x700" ); capture( "sized", "SetWindowPos" );
    /* as large as the lab's screen, and a line less */
    SetWindowPos( root, NULL, 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ) - 1, SWP_NOZORDER );
    Sleep( 2500 ); state( "a line less than the screen" ); capture( "almost-screen", "SetWindowPos" );
    SetWindowPos( root, NULL, 0, 0, 900, 700, SWP_NOMOVE | SWP_NOZORDER );
    Sleep( 2500 );
    SetWindowPos( root, NULL, 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ), SWP_NOZORDER );
    Sleep( 2500 ); state( "as large as the screen" ); capture( "screen", "SetWindowPos" );

    /* maximized with the sizing borders beyond the work area, as the shell's Wayland compositor has it */
    ShowWindow( root, SW_MAXIMIZE ); Sleep( 2500 );
    {
        RECT rect, client;

        SystemParametersInfoW( SPI_GETWORKAREA, 0, &rect, 0 );
        AdjustWindowRectEx( &rect, WS_THICKFRAME | WS_BORDER, FALSE, 0 );
        SetWindowPos( root, NULL, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                      SWP_NOZORDER | SWP_NOSENDCHANGING | SWP_FRAMECHANGED );
        Sleep( 2500 ); state( "maximized with borders outside" );
        GetClientRect( root, &client ); MapWindowPoints( root, NULL, (POINT *)&client, 2 );
        fprintf( steps, "client %ld,%ld %ldx%ld\n", client.left, client.top, client.right - client.left,
                 client.bottom - client.top );
        capture( "maximized-borders", "SetWindowPos" );

        /* a pixel smaller, as a fractional scale may round it */
        SetWindowPos( root, NULL, rect.left, rect.top, rect.right - rect.left - 1, rect.bottom - rect.top - 1,
                      SWP_NOZORDER | SWP_NOSENDCHANGING | SWP_FRAMECHANGED );
        Sleep( 2500 ); state( "a pixel smaller" );
        GetClientRect( root, &client ); MapWindowPoints( root, NULL, (POINT *)&client, 2 );
        fprintf( steps, "client %ld,%ld %ldx%ld\n", client.left, client.top, client.right - client.left,
                 client.bottom - client.top );
        capture( "maximized-borders-1", "SetWindowPos" );
    }
}

static void step( const char *name, const char *what, WORD mod, WORD vk, const char *keys )
{
    front();
    watch_start();
    if (vk) key( vk, mod );
    if (keys) type( keys );
    wait_capture( name, what, vk && mod == VK_MENU );
}

int main( int argc, char **argv )
{
    int lw = argc > 4 ? atoi( argv[3] ) : 400, lh = argc > 4 ? atoi( argv[4] ) : 640, i, dpi = 96;
    char path[MAX_PATH];
    HMODULE user32 = GetModuleHandleA( "user32.dll" );
    BOOL (WINAPI *set_ctx)(DPI_AWARENESS_CONTEXT) = (void *)GetProcAddress( user32, "SetProcessDpiAwarenessContext" );
    UINT (WINAPI *dpi_for)(HWND) = (void *)GetProcAddress( user32, "GetDpiForWindow" );
    RECT old, rc;

    if (argc < 2)
    {
        printf( "usage: calc-parity.exe OUTDIR [step-ms] [width height]\n" );
        return 2;
    }
    if (set_ctx) set_ctx( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    snprintf( outdir, sizeof(outdir), "%s", argv[1] );
    CreateDirectoryA( outdir, NULL );
    if (argc > 2) step_ms = atoi( argv[2] );
    snprintf( path, sizeof(path), "%s\\steps.txt", outdir );
    if (!(steps = fopen( path, "w" ))) return 1;

    for (i = 0; i < 1200 && !root; i++)
    {
        EnumWindows( find_frame, (LPARAM)&root );
        if (root) on_windows = TRUE;
        else if ((core = FindWindowW( L"Windows.UI.Core.CoreWindow", NULL )) && IsWindowVisible( core ))
            root = GetAncestor( core, GA_ROOT );
        if (!root) Sleep( 100 );
    }
    if (!root)
    {
        fprintf( steps, "no Calculator window\n" );
        printf( "no Calculator window\n" );
        return 1;
    }
    if (dpi_for) dpi = dpi_for( root );
    /* a window that is still opening reports a small rect; the size to restore is the one it settles at */
    for (i = 0; i < 100; i++)
    {
        GetWindowRect( root, &old );
        if (old.right - old.left >= 200 && old.bottom - old.top >= 200) break;
        Sleep( 100 );
    }
    if (old.right - old.left < 200 || old.bottom - old.top < 200) SetRect( &old, 200, 120, 536, 664 );
    fprintf( steps, "system %s, window %p, dpi %d, old rect %ld,%ld-%ld,%ld, size %dx%d logical, step %d ms\n",
             on_windows ? "Windows" : "Wine", root, dpi, old.left, old.top, old.right, old.bottom, lw, lh, step_ms );
    Sleep( 3000 );
    front();
    SetWindowPos( root, NULL, 0, 0, MulDiv( lw, dpi, 96 ), MulDiv( lh, dpi, 96 ), SWP_NOMOVE | SWP_NOZORDER );
    Sleep( 1500 );
    bounds( &rc );
    fprintf( steps, "sized to %ldx%ld\n", rc.right - rc.left, rc.bottom - rc.top );

    if (argc > 5 && !strcmp( argv[5], "graph" ))
    {
        graph_steps( dpi );
        goto done;
    }

    if (argc > 5 && !strcmp( argv[5], "titlebar" ))
    {
        title_bar_steps( dpi );
        goto done;
    }
    if (argc > 5 && !strcmp( argv[5], "maximize" ))
    {
        maximize_steps();
        goto done;
    }

    /* the window shows Standard already: not a page switch */
    front(); watch_start(); key( '1', VK_MENU ); type( "!" ); wait_capture( "standard", "Alt+1, Escape", FALSE );
    step( "add", "7 + 5 =", 0, 0, "7+5=" );
    step( "divide", "Escape, 1 / 3 =", 0, 0, "!1/3=" );
    step( "chain", "Escape, 12.5 * 4 - 8 =", 0, 0, "!12.5*4-8=" );
    step( "history", "Ctrl+H", VK_CONTROL, 'H', NULL );
    step( "history-closed", "Escape", 0, 0, "!" );
    step( "memory-store", "Escape, 42, Ctrl+M", 0, 0, "!42" );
    front(); watch_start(); key( 'M', VK_CONTROL ); wait_capture( "memory-stored", "Ctrl+M", FALSE );
    step( "memory-recall", "Escape, Ctrl+R", 0, 0, "!" );
    front(); watch_start(); key( 'R', VK_CONTROL ); wait_capture( "memory-recalled", "Ctrl+R", FALSE );
    step( "scientific", "Alt+2, Escape", VK_MENU, '2', "!" );
    step( "power", "2 ^ 10 =", 0, 0, "2^10=" );
    step( "sine", "Escape, 30 s", 0, 0, "!30s" );
    step( "programmer", "Alt+4, Escape", VK_MENU, '4', "!" );
    step( "prog-255", "255", 0, 0, "255" );
    step( "date", "Alt+5", VK_MENU, '5', NULL );
    step( "graphing", "Alt+3", VK_MENU, '3', NULL );
    step( "back", "Alt+1, Escape", VK_MENU, '1', "!" );

done:
    SetWindowPos( root, NULL, old.left, old.top, old.right - old.left, old.bottom - old.top, SWP_NOZORDER );
    fprintf( steps, "done\n" );
    fclose( steps );
    PostMessageW( root, WM_CLOSE, 0, 0 );
    return 0;
}
