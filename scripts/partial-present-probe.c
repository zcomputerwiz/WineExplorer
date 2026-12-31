/*
 * partial-present-probe.c: a Direct3D 9 window that shows its picture in parts, as WPF programs do (BGFX-76): the swap effect
 * COPY, one present of the whole window, then presents of a rectangle each. What was shown before has to stay, the rectangle has to
 * come, and what was drawn elsewhere and not presented must not be seen. Reads the pixels from the screen, so it runs where
 * GetPixel() on the screen works (X11, and the Wayland session with the compositor's screen reader); with the argument "wait" it
 * prints "ready" and stays for ten seconds, for a picture from outside. PASS or FAIL for each point; the exit code is the number
 * of failures.
 *
 * x86_64-w64-mingw32-gcc -O2 -o partial-present-probe.exe partial-present-probe.c -ld3d9 -lgdi32 -luser32
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <string.h>

#define RED   0x000000ff   /* COLORREF */
#define GREEN 0x0000ff00
#define BLUE  0x00ff0000

static IDirect3DDevice9 *device;
static HWND window;
static int failed;

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 10 );
    }
}

static void fill( int left, int top, int right, int bottom, COLORREF colour )
{
    D3DRECT rect = { left, top, right, bottom };
    IDirect3DDevice9_Clear( device, 1, &rect, D3DCLEAR_TARGET, D3DCOLOR_XRGB( GetRValue(colour), GetGValue(colour), GetBValue(colour) ), 0, 0 );
}

static void present( int left, int top, int right, int bottom )
{
    RECT rect = { left, top, right, bottom };
    HRESULT hr = IDirect3DDevice9_Present( device, right ? &rect : NULL, right ? &rect : NULL, NULL, NULL );
    if (FAILED(hr)) { printf( "FAIL Present: %#lx\n", hr ); failed++; }
}

static void check( const char *what, int x, int y, COLORREF want )
{
    HDC screen = GetDC( 0 );
    POINT pos = { x, y };
    COLORREF got;

    ClientToScreen( window, &pos );
    got = GetPixel( screen, pos.x, pos.y );
    ReleaseDC( 0, screen );
    printf( "%s %s: %06lx", got == want ? "PASS" : "FAIL", what, got );
    if (got != want) { printf( ", expected %06lx", want ); failed++; }
    printf( "\n" );
    fflush( stdout );
}

int main( int argc, char **argv )
{
    WNDCLASSW wc = { 0, DefWindowProcW, 0, 0, GetModuleHandleW( NULL ), 0, 0, 0, NULL, L"partial present" };
    D3DPRESENT_PARAMETERS params = { 400, 300, D3DFMT_X8R8G8B8, 1 };
    IDirect3D9 *d3d = Direct3DCreate9( D3D_SDK_VERSION );
    HRESULT hr;

    RegisterClassW( &wc );
    window = CreateWindowExW( WS_EX_TOPMOST, wc.lpszClassName, L"partial present", WS_POPUP | WS_VISIBLE, 200, 150, 400, 300, 0, 0, wc.hInstance, NULL );
    params.SwapEffect = D3DSWAPEFFECT_COPY;
    params.hDeviceWindow = window;
    params.Windowed = TRUE;
    params.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    if (!d3d || FAILED(hr = IDirect3D9_CreateDevice( d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &params, &device )))
    {
        printf( "SKIP no Direct3D 9 device\n" );
        return 0;
    }
    pump( 300 );

    fill( 0, 0, 400, 300, RED );
    present( 0, 0, 0, 0 );
    pump( 300 );
    if (argc < 2) check( "the whole window", 200, 150, RED );

    fill( 100, 100, 200, 150, GREEN );
    present( 100, 100, 200, 150 );
    pump( 300 );
    if (argc < 2) check( "a part that was presented", 150, 125, GREEN );
    if (argc < 2) check( "beside it", 300, 250, RED );

    /* drawn in two places, shown in one */
    fill( 0, 0, 50, 50, BLUE );
    fill( 300, 200, 400, 300, BLUE );
    present( 300, 200, 400, 300 );
    pump( 300 );
    if (argc >= 2) { printf( "ready\n" ); fflush( stdout ); pump( 10000 ); }
    else
    {
        check( "a second part", 350, 250, BLUE );
        check( "the first part is still there", 150, 125, GREEN );
        check( "what was drawn and not presented", 25, 25, RED );
        check( "the rest", 200, 20, RED );
        present( 0, 0, 0, 0 );
        pump( 300 );
        check( "the whole again", 25, 25, BLUE );
        fill( 0, 250, 50, 300, GREEN );
        present( 0, 250, 50, 300 );
        pump( 300 );
        check( "a part after the whole", 25, 275, GREEN );
        check( "beside it", 25, 25, BLUE );
    }
    IDirect3DDevice9_Release( device );
    IDirect3D9_Release( d3d );
    printf( "%s partial present\n", failed ? "FAIL" : "PASS" );
    return failed;
}
