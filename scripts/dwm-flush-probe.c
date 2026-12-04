/*
 * dwm-flush-probe: DwmFlush and the composition timing info against the frame clock, idle and busy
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/* dwm-flush-probe MODE [CALLS]: calls DwmFlush CALLS times (default 120) and reads DwmGetCompositionTimingInfo after each.
 *   idle   nothing is drawn: the compositor sends no frames, DwmFlush must still return at the next refresh (Windows 11:
 *          idle calls take one refresh period, median 16.7 ms at 60 Hz); the median must not exceed one period
 *   busy   a window is repainted before every call, so every call has a frame to wait for
 * Prints one summary line and PASS or FAIL; exit status 0 on PASS. Checks: no call takes longer than three refresh
 * periods (a hang), a frame clock is published (a refresh period), in busy mode the frame counter advances on at least
 * a tenth of the calls and never goes back, qpcCompose never goes back and is never ahead of the QPC read
 * after it, and is less than a second old when the frame counter has just advanced.
 * Build: x86_64-w64-mingw32-gcc -municode -mwindows -O2 -o dwm-flush-probe.exe dwm-flush-probe.c -luser32 -lgdi32 -ldwmapi
 * With -mwindows the result goes to the file named by the environment variable DWM_FLUSH_OUT (default: stdout). */

#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static int cmp_double( const void *a, const void *b )
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

int wmain( int argc, WCHAR **argv )
{
    BOOL busy = argc > 1 && !wcscmp( argv[1], L"busy" );
    int calls = argc > 2 ? _wtoi( argv[2] ) : 120, i, advanced = 0, bad = 0;
    LARGE_INTEGER freq, t0, t1, qpc;
    double *flush_ms, *lag_ms, period_ms = 0;
    UINT64 frame_first = 0, frame_last = 0, frame_prev = 0;
    INT64 compose_prev = 0;
    HWND hwnd = NULL;
    WCHAR out[MAX_PATH];
    FILE *f = stdout;
    const char *why = "";

    if (GetEnvironmentVariableW( L"DWM_FLUSH_OUT", out, MAX_PATH ) && !(f = _wfopen( out, L"w" ))) return 2;
    if (calls < 1 || calls > 100000) return 2;
    flush_ms = calloc( calls, sizeof(double) );
    lag_ms = calloc( calls, sizeof(double) );
    QueryPerformanceFrequency( &freq );
    if (busy)
    {
        WNDCLASSW wc = { 0 };
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW( NULL );
        wc.lpszClassName = L"DwmFlushProbe";
        RegisterClassW( &wc );
        hwnd = CreateWindowExW( 0, wc.lpszClassName, L"flush probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 320, 240,
                                NULL, NULL, wc.hInstance, NULL );
        Sleep( 1000 );
    }
    for (i = 0; i < calls; i++)
    {
        DWM_TIMING_INFO ti = { sizeof(ti) };
        double lag;
        if (hwnd)
        {
            HDC dc = GetDC( hwnd );
            HBRUSH brush = CreateSolidBrush( RGB( (i * 7) & 255, (i * 13) & 255, (i * 29) & 255 ) );
            RECT rc = { 0, 0, 320, 240 };
            FillRect( dc, &rc, brush );
            DeleteObject( brush );
            ReleaseDC( hwnd, dc );
        }
        QueryPerformanceCounter( &t0 );
        DwmFlush();
        QueryPerformanceCounter( &t1 );
        flush_ms[i] = (t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart;
        if (DwmGetCompositionTimingInfo( NULL, &ti ) != S_OK) { bad++; why = "DwmGetCompositionTimingInfo failed"; continue; }
        QueryPerformanceCounter( &qpc );
        if (ti.qpcRefreshPeriod) period_ms = ti.qpcRefreshPeriod * 1000.0 / freq.QuadPart;
        if (i == 0) frame_first = ti.cFrame;
        if (ti.cFrame > frame_prev && i) advanced++;
        if (ti.cFrame < frame_prev) { bad++; why = "the frame counter went back"; }
        if ((INT64)ti.qpcCompose < compose_prev) { bad++; why = "qpcCompose went back"; }
        lag = ti.qpcCompose ? (qpc.QuadPart - (INT64)ti.qpcCompose) * 1000.0 / freq.QuadPart : 1e9;
        lag_ms[i] = lag;
        if (ti.qpcCompose && lag < -1.0) { bad++; why = "qpcCompose is ahead of the clock"; }
        /* a stamp is stale when no frame came (idle); one that has just advanced must be recent */
        if (ti.qpcCompose && i && ti.cFrame > frame_prev && lag > 1000.0) { bad++; why = "qpcCompose is more than a second old"; }
        frame_prev = frame_last = ti.cFrame;
        compose_prev = ti.qpcCompose;
    }
    qsort( flush_ms, calls, sizeof(double), cmp_double );
    qsort( lag_ms, calls, sizeof(double), cmp_double );
    if (period_ms <= 0) { bad++; why = "no refresh period (no frame clock is published)"; period_ms = 16.7; }
    if (flush_ms[calls - 1] > 3 * period_ms + 20) { bad++; why = "a DwmFlush call took longer than three refresh periods"; }
    if (!busy && flush_ms[calls / 2] > period_ms + 2) { bad++; why = "idle: DwmFlush takes longer than one refresh period"; }
    if (busy && advanced < calls / 10) { bad++; why = "busy: the frame counter advanced on fewer than a tenth of the calls"; }
    fprintf( f, "%s: %d calls, period %.1f ms; DwmFlush ms min %.1f median %.1f max %.1f; frames %llu -> %llu (advanced on %d); "
             "qpcCompose lag ms min %.1f median %.1f max %.1f\n", busy ? "busy" : "idle", calls, period_ms, flush_ms[0],
             flush_ms[calls / 2], flush_ms[calls - 1], (unsigned long long)frame_first, (unsigned long long)frame_last,
             advanced, lag_ms[0], lag_ms[calls / 2], lag_ms[calls - 1] );
    fprintf( f, "%s %s%s\n", bad ? "FAIL" : "PASS", bad ? why : "", bad ? "" : "no hang, the clock is monotonic and not ahead" );
    if (f != stdout) fclose( f );
    return bad ? 1 : 0;
}
