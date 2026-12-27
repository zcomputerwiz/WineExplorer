/*
 * WineExplorer Desktop Environment - the rings around the pointer (Mouse Properties)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

/* "Show location of pointer when I press the CTRL key": when CTRL was pressed and released alone, rings close in on the pointer. */

#include "explorer_private.h"
#include "pointer_rings.h"

#define RINGS_STEP_MS  25
#define RINGS_STEPS    24
#define RINGS          3
#define RINGS_RADIUS   100   /* at 96 dpi, as the others */
#define RINGS_DISTANCE 18
#define RINGS_WIDTH    4     /* a white line with a black edge, for every background */
#define RINGS_HOLE     10    /* no ring smaller than this: the pointer stays in the open */

static HWND rings_hwnd;
static int rings_step;

static int scaled( int value )
{
    return MulDiv( value, GetDpiForSystem(), 96 );
}

/* the radius of a ring in this step; 0: it is not there (any more) */
static int ring_radius( int ring )
{
    int radius = RINGS_RADIUS - RINGS_RADIUS * rings_step / RINGS_STEPS + ring * RINGS_DISTANCE;

    return radius > RINGS_RADIUS || radius < RINGS_HOLE ? 0 : scaled( radius );
}

/* around the pointer, wherever it is by now */
static void place_rings(void)
{
    int i, radius, size = 2 * scaled( RINGS_RADIUS ), middle = size / 2, width = scaled( RINGS_WIDTH );
    HRGN region = CreateRectRgn( 0, 0, 0, 0 ), outer, inner;
    POINT pt;

    for (i = 0; i < RINGS; i++)
    {
        if (!(radius = ring_radius( i ))) continue;
        outer = CreateEllipticRgn( middle - radius, middle - radius, middle + radius + 1, middle + radius + 1 );
        radius -= width;
        inner = CreateEllipticRgn( middle - radius, middle - radius, middle + radius + 1, middle + radius + 1 );
        CombineRgn( outer, outer, inner, RGN_DIFF );
        CombineRgn( region, region, outer, RGN_OR );
        DeleteObject( outer );
        DeleteObject( inner );
    }
    GetCursorPos( &pt );
    SetWindowRgn( rings_hwnd, region, FALSE );   /* the region is the window's now */
    SetWindowPos( rings_hwnd, HWND_TOPMOST, pt.x - middle, pt.y - middle, size, size, SWP_NOACTIVATE | SWP_SHOWWINDOW );
    RedrawWindow( rings_hwnd, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW );
}

static void paint_rings( HWND hwnd )
{
    int i, radius, middle = scaled( RINGS_RADIUS ), width = scaled( RINGS_WIDTH );
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint( hwnd, &ps );
    HPEN pen = CreatePen( PS_SOLID, max( width / 2, 1 ), RGB( 255, 255, 255 ) );
    HGDIOBJ old_pen = SelectObject( hdc, pen ), old_brush = SelectObject( hdc, GetStockObject( NULL_BRUSH ) );

    FillRect( hdc, &ps.rcPaint, GetStockObject( BLACK_BRUSH ) );
    for (i = 0; i < RINGS; i++)
    {
        if (!(radius = ring_radius( i ))) continue;
        radius -= width / 2;
        Ellipse( hdc, middle - radius, middle - radius, middle + radius + 1, middle + radius + 1 );
    }
    SelectObject( hdc, old_brush );
    SelectObject( hdc, old_pen );
    DeleteObject( pen );
    EndPaint( hwnd, &ps );
}

static LRESULT CALLBACK rings_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    switch (msg)
    {
    case WM_TIMER:
        if (++rings_step < RINGS_STEPS) place_rings();
        else DestroyWindow( hwnd );
        return 0;
    case WM_PAINT:
        paint_rings( hwnd );
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_NCDESTROY:
        rings_hwnd = NULL;
        break;
    }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

static void CALLBACK show_rings( HWND hwnd, UINT msg, UINT_PTR id, DWORD time )
{
    static ATOM atom;

    KillTimer( NULL, id );
    if (!atom)
    {
        WNDCLASSW class = { 0 };
        class.lpfnWndProc   = rings_proc;
        class.hInstance     = GetModuleHandleW( NULL );
        class.lpszClassName = L"WexPointerRings";
        atom = RegisterClassW( &class );
    }
    if (!rings_hwnd)
        rings_hwnd = CreateWindowExW( WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
                                      L"WexPointerRings", L"WexPointerRings", WS_POPUP, 0, 0, 1, 1, NULL, NULL,
                                      GetModuleHandleW( NULL ), NULL );
    if (!rings_hwnd) return;
    SetLayeredWindowAttributes( rings_hwnd, 0, 255, LWA_ALPHA );
    rings_step = 0;
    place_rings();
    SetTimer( rings_hwnd, 1, RINGS_STEP_MS, NULL );
}

/* a mouse button is down, or was since the last call */
static BOOL button_used(void)
{
    BOOL used = GetAsyncKeyState( VK_LBUTTON ) != 0;

    used |= GetAsyncKeyState( VK_RBUTTON ) != 0;
    used |= GetAsyncKeyState( VK_MBUTTON ) != 0;
    return used;
}

void pointer_rings_key( DWORD vk, BOOL down )
{
    static BOOL ctrl_down, alone;
    BOOL show = FALSE;

    if (vk != VK_CONTROL && vk != VK_LCONTROL && vk != VK_RCONTROL)
    {
        if (down) alone = FALSE;
        return;
    }
    if (!down)
    {
        if (ctrl_down && alone && !button_used() &&
            SystemParametersInfoW( SPI_GETMOUSESONAR, 0, &show, 0 ) && show)
            SetTimer( NULL, 0, USER_TIMER_MINIMUM, show_rings );   /* after the hook: every key waits for that */
        ctrl_down = FALSE;
    }
    else if (!ctrl_down)
    {
        ctrl_down = TRUE;
        button_used();
        alone = GetAsyncKeyState( VK_SHIFT ) >= 0 && GetAsyncKeyState( VK_MENU ) >= 0 &&
                GetAsyncKeyState( VK_LWIN ) >= 0 && GetAsyncKeyState( VK_RWIN ) >= 0;
    }
}
