/*
 * Records the screen while cx-probe's looks session runs: takes the probe's window again and again and keeps each picture
 * that differs from the one before, with the time of the performance counter in milliseconds, the clock of the probe's
 * log. Windows and Wine (there the picture is the X screen's). At "looks inactive" in the probe's log it opens a window
 * of its own for 3 s, so that the probe's is inactive.
 *
 * Copyright 2026 WineExplorer contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * usage: looks-rec.exe OUT PROBELOG [SECONDS]
 * OUT: "LOOKSREC", then for each picture: double time, int x, y, width, height, zero-runs-packed pixels (see pack()).
 * At the end it prints how many pictures it took and kept, and the median and longest time between two looks: a change
 * shorter than that can be missed.
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -o looks-rec.exe looks-rec.c -lgdi32
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double now(void)
{
    LARGE_INTEGER count, frequency;

    QueryPerformanceCounter( &count );
    QueryPerformanceFrequency( &frequency );
    return count.QuadPart * 1000.0 / frequency.QuadPart;
}

static BOOL CALLBACK find_probe( HWND hwnd, LPARAM lp )
{
    WCHAR cls[64], title[128];

    GetClassNameW( hwnd, cls, ARRAYSIZE(cls) );
    GetWindowTextW( hwnd, title, ARRAYSIZE(title) );
    if (!IsWindowVisible( hwnd )) return TRUE;
    if ((!wcscmp( cls, L"ApplicationFrameWindow" ) || !wcscmp( cls, L"Windows.UI.Core.CoreWindow" )) && wcsstr( title, L"XamlProbe" ))
    {
        *(HWND *)lp = hwnd;
        return FALSE;
    }
    return TRUE;
}

/* the picture as differences to the last one: pairs of "equal pixels" and "different pixels", the latter with their values */
static size_t pack( const UINT *px, const UINT *last, int n, UINT *out )
{
    size_t o = 0;
    int i = 0, start, equal;

    while (i < n)
    {
        for (start = i; i < n && last && px[i] == last[i]; i++) ;
        equal = i - start;
        for (start = i; i < n && !(last && px[i] == last[i]); i++) ;
        out[o++] = equal;
        out[o++] = i - start;
        memcpy( out + o, px + start, (i - start) * sizeof(UINT) );
        o += i - start;
    }
    return o;
}

static BOOL log_has( const WCHAR *path, const char *what )
{
    static char text[1 << 20];
    HANDLE f = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL );
    DWORD got = 0;

    if (f == INVALID_HANDLE_VALUE) return FALSE;
    ReadFile( f, text, sizeof(text) - 1, &got, NULL );
    CloseHandle( f );
    text[got] = 0;
    return strstr( text, what ) != NULL;
}

static int compare( const void *a, const void *b )
{
    double d = *(const double *)a - *(const double *)b;
    return d < 0 ? -1 : d > 0;
}

int wmain( int argc, WCHAR **argv )
{
    BITMAPINFO bi = { { sizeof(bi.bmiHeader) } };
    double *gaps, end, t, before = 0, checked = 0, away_until = 0;
    HWND probe = NULL, own = NULL;
    UINT *px, *last, *packed;
    int w, h, n, taken = 0, kept = 0, place[4];
    BOOL first = TRUE, away = FALSE;
    HDC screen, mem;
    HBITMAP bmp;
    void *bits;
    RECT rc;
    FILE *out;
    size_t size;

    if (argc < 3) return 2;
    timeBeginPeriod( 1 );
    if (!(out = _wfopen( argv[1], L"wb" ))) return 1;
    fwrite( "LOOKSREC", 8, 1, out );
    for (n = 0; n < 600 && !log_has( argv[2], "looks ready" ); n++) Sleep( 50 );
    EnumWindows( find_probe, (LPARAM)&probe );
    if (!probe) { printf( "no probe window\n" ); return 1; }
    GetWindowRect( probe, &rc );
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    printf( "window %ld,%ld %dx%d\n", rc.left, rc.top, w, h );
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    screen = GetDC( NULL );
    mem = CreateCompatibleDC( screen );
    bmp = CreateDIBSection( screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0 );
    SelectObject( mem, bmp );
    n = w * h;
    px = bits;
    last = malloc( n * sizeof(UINT) );
    packed = malloc( n * 3 * sizeof(UINT) + 64 );
    gaps = malloc( 200000 * sizeof(double) );
    end = now() + 1000.0 * (argc > 3 ? _wtoi( argv[3] ) : 60);
    while ((t = now()) < end)
    {
        MSG msg;

        BitBlt( mem, 0, 0, w, h, screen, rc.left, rc.top, SRCCOPY );
        GdiFlush();
        if (taken && taken < 200000) gaps[taken - 1] = t - before;
        before = t;
        taken++;
        if (first || memcmp( px, last, n * sizeof(UINT) ))
        {
            size = pack( px, first ? NULL : last, n, packed );
            place[0] = rc.left; place[1] = rc.top; place[2] = w; place[3] = h;
            fwrite( &t, sizeof(t), 1, out );
            fwrite( place, sizeof(place), 1, out );
            fwrite( &size, 4, 1, out );
            fwrite( packed, sizeof(UINT), size, out );
            memcpy( last, px, n * sizeof(UINT) );
            first = FALSE;
            kept++;
        }
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        if (t - checked > 200)
        {
            checked = t;
            if (!away && log_has( argv[2], "looks inactive" ))
            {
                /* beside the probe's window, so that nothing of it is covered */
                own = CreateWindowW( L"STATIC", L"looks-rec", WS_OVERLAPPEDWINDOW | WS_VISIBLE, rc.right + 10, rc.top, 200, 150, 0, 0, 0, 0 );
                keybd_event( VK_MENU, 0, 0, 0 );   /* a key of its own gives a process the right to the foreground */
                SetForegroundWindow( own );
                keybd_event( VK_MENU, 0, KEYEVENTF_KEYUP, 0 );
                printf( "own window at %.1f, in front %d\n", now(), GetForegroundWindow() == own );
                away = TRUE;
                away_until = t + 3000;
            }
            if (own && t > away_until)
            {
                DestroyWindow( own );
                own = NULL;
                SetForegroundWindow( probe );
                printf( "own window gone at %.1f\n", now() );
            }
            if (!IsWindow( probe )) break;
        }
        Sleep( 1 );
    }
    fclose( out );
    n = min( taken - 1, 200000 );
    qsort( gaps, n, sizeof(double), compare );
    printf( "%d taken, %d kept, between two: median %.1f ms, 95%% %.1f ms, longest %.1f ms\n", taken, kept,
            n > 0 ? gaps[n / 2] : 0, n > 0 ? gaps[n * 95 / 100] : 0, n > 0 ? gaps[n - 1] : 0 );
    return 0;
}
