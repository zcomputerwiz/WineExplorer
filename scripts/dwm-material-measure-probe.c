/*
 * dwm-material-measure-probe: Mica and Mica Alt windows over flat wallpapers on a Windows desktop, stepped by the host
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

/* dwm-material-measure-probe LOGFILE FLAGFILE RESTORE_WALLPAPER: for each of five flat wallpapers (black, white, gray,
 * red, blue), light and dark, and for Mica (2), Mica Alt (4) and Acrylic (3), one 320x220 window at (200,150) whose whole client
 * area is the backdrop (frame extended with margins -1). The window is shown and active; the probe appends
 *     state N wall R G B dark D type T
 * to LOGFILE and waits until FLAGFILE exists (then deletes it and goes on, 30 s at most). The host reads the pixel at
 * the middle of the window (360,260) from the virtual machine's own framebuffer, which is what is really displayed
 * (a read inside the guest, BitBlt with CAPTUREBLT, gave other values than the screen). Acrylic (3) is included; on a
 * VM without a GPU path its window hung the compositor. With the arguments WALL DARK TYPE only that state is shown
 * (one process per state); "RESTORE_WALLPAPER restore" only sets the wallpaper again.
 * Build: x86_64-w64-mingw32-gcc -municode -mwindows -O2 -o dwm-material-measure-probe.exe
 *        dwm-material-measure-probe.c -luser32 -lgdi32 -ldwmapi */

#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <dwmapi.h>
#include <share.h>
#include <stdio.h>
#include <wchar.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

static void write_flat_bmp( const WCHAR *path, int r, int g, int b )
{
    BITMAPFILEHEADER fh = { 0 };
    BITMAPINFOHEADER ih = { sizeof(ih), 16, 16, 1, 24, BI_RGB, 16 * 16 * 3 };
    BYTE row[16 * 3];
    FILE *f;
    int i;

    fh.bfType = 0x4d42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + 16 * 16 * 3;
    for (i = 0; i < 16; i++) { row[i * 3] = b; row[i * 3 + 1] = g; row[i * 3 + 2] = r; }
    if (!(f = _wfopen( path, L"wb" ))) return;
    fwrite( &fh, sizeof(fh), 1, f );
    fwrite( &ih, sizeof(ih), 1, f );
    for (i = 0; i < 16; i++) fwrite( row, sizeof(row), 1, f );
    fclose( f );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    while (GetTickCount() < end)
    {
        /* bounded by the time too: with transparency on a flood of paint messages must not keep the loop here */
        while (GetTickCount() < end && PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 20 );
    }
}

/* wait until the host has taken its screenshot (it creates FLAGFILE), keeping the window's messages going */
static void wait_for_host( const WCHAR *flag )
{
    DWORD end = GetTickCount() + 30000;
    MSG msg;
    while (GetTickCount() < end && GetFileAttributesW( flag ) == INVALID_FILE_ATTRIBUTES)
    {
        while (GetTickCount() < end && PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 20 );
    }
    DeleteFileW( flag );
}

int wmain( int argc, WCHAR **argv )
{
    static const int walls[][3] = { {0, 0, 0}, {255, 255, 255}, {128, 128, 128}, {255, 0, 0}, {0, 0, 255} };
    static const int types[] = { 2, 4, 3 };
    WCHAR bmp_path[MAX_PATH];
    WNDCLASSW wc = { 0 };
    MARGINS margins = { -1, -1, -1, -1 };
    FILE *out;
    int w, dark, t, state = 0;

    int only_w = -1, only_d = 0, only_t = 0;

    if (argc == 1)
    {
        /* started by a scheduled task without a console: the arguments are on the first line of C:\probe\args.txt */
        static WCHAR line[1024], *args[16];
        FILE *f = _wfopen( L"C:\\probe\\args.txt", L"rb" );
        char buf[1024];
        int n = 0;

        if (!f) return 2;
        if (!fgets( buf, sizeof(buf), f )) { fclose( f ); return 2; }
        fclose( f );
        MultiByteToWideChar( CP_ACP, 0, buf, -1, line, (int)(sizeof(line) / sizeof(line[0])) );
        args[n++] = argv[0];
        for (WCHAR *p = wcstok( line, L" \r\n" ); p && n < 16; p = wcstok( NULL, L" \r\n" )) args[n++] = p;
        argc = n;
        argv = args;
    }
    if (argc < 4) return 2;
    if (argc == 5 && !wcscmp( argv[4], L"restore" ))
    {
        SystemParametersInfoW( SPI_SETDESKWALLPAPER, 0, argv[3], SPIF_SENDCHANGE );
        return 0;
    }
    if (argc >= 7)
    {
        /* one state per process: the second window of one process stalled the message pump of the reference VM */
        only_w = _wtoi( argv[4] );
        only_d = _wtoi( argv[5] );
        only_t = _wtoi( argv[6] );
    }
    if ((out = _wfsopen( argv[1], L"a", _SH_DENYNO ))) { fprintf( out, "start\n" ); fclose( out ); }
    GetTempPathW( MAX_PATH, bmp_path );
    wcscat( bmp_path, L"flat-wallpaper.bmp" );
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW( NULL );
    wc.hbrBackground = (HBRUSH)GetStockObject( BLACK_BRUSH );
    wc.lpszClassName = L"DwmMaterialMeasure";
    RegisterClassW( &wc );
    for (w = 0; w < 5; w++)
    {
        if (only_w >= 0 && w != only_w) continue;
        write_flat_bmp( bmp_path, walls[w][0], walls[w][1], walls[w][2] );
        SystemParametersInfoW( SPI_SETDESKWALLPAPER, 0, bmp_path, SPIF_SENDCHANGE );
        pump( 3000 );   /* the wallpaper fades in */
        for (dark = 0; dark < 2; dark++)
            for (t = 0; t < 3; t++)
            {
                BOOL d = dark;
                DWORD type = types[t];
                HWND hwnd;

                if (only_w >= 0 && (dark != only_d || (int)type != only_t)) continue;
                hwnd = CreateWindowExW( 0, wc.lpszClassName, L"material", WS_OVERLAPPEDWINDOW, 200, 150, 320, 220,
                                             NULL, NULL, wc.hInstance, NULL );

                DwmExtendFrameIntoClientArea( hwnd, &margins );
                DwmSetWindowAttribute( hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &d, sizeof(d) );
                DwmSetWindowAttribute( hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &type, sizeof(type) );
                ShowWindow( hwnd, SW_SHOWNORMAL );
                keybd_event( VK_MENU, 0, 0, 0 );   /* lets SetForegroundWindow through from a background process */
                keybd_event( VK_MENU, 0, KEYEVENTF_KEYUP, 0 );
                SetForegroundWindow( hwnd );
                pump( 1500 );
                /* shared access: the host copies the file out while the probe is still appending to it */
                if ((out = _wfsopen( argv[1], L"a", _SH_DENYNO )))
                {
                    fprintf( out, "state %d wall %d %d %d dark %d type %lu\n", ++state, walls[w][0], walls[w][1],
                             walls[w][2], dark, type );
                    fclose( out );
                }
                wait_for_host( argv[2] );
                DestroyWindow( hwnd );
                pump( 300 );
            }
    }
    if (only_w < 0) SystemParametersInfoW( SPI_SETDESKWALLPAPER, 0, argv[3], SPIF_SENDCHANGE );
    DeleteFileW( bmp_path );
    if ((out = _wfsopen( argv[1], L"a", _SH_DENYNO ))) { fprintf( out, "done\n" ); fclose( out ); }
    return 0;
}
