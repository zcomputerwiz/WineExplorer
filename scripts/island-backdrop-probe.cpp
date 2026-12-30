/*
 * Probe of a WinUI window's bars: system backdrop, extended frame and child islands without a redirection bitmap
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

/* Does what Windows Notepad (WinUI 3) does with its window, without WinUI: DwmSetWindowAttribute 38 (system backdrop) =
 * ISLAND_BACKDROP (default 4, Mica Alt), 20 (dark mode) = ISLAND_DARK (default 0), DwmExtendFrameIntoClientArea top 75,
 * bottom 32, and a WM_PAINT that fills those strips with BLACK_BRUSH and the rest (the editor) with 0xf9f9f9. Two child
 * islands, WS_CHILD | WS_EX_NOREDIRECTIONBITMAP, each with a DirectComposition target whose visual shows a composition
 * swapchain cleared to transparent with an opaque dark-grey (0x404040) square in its middle, as XAML draws text on a
 * transparent bar: a menu row (1000x33 at 0,42) and a status bar (1000x32 at 0,bottom-32). Window 1016x600 at 40,40.
 *
 * What Windows shows: the strips are the backdrop (Mica Alt: about 0xf3f3f3 light, 0x202020 dark, with the wallpaper
 * tinting it), the islands' transparent pixels show the strip under them, the squares are dark grey. B-notepad-bars: on
 * Wine the strips and the islands are black, so the squares (the text) cannot be seen.
 *
 * Build: x86_64-w64-mingw32-g++ -O2 -municode -o island-backdrop-probe.exe island-backdrop-probe.cpp \
 *            -ld3d11 -ldxgi -ldcomp -ldwmapi -lcomctl32 -lgdi32 -luser32 -mwindows -static */

#include <windows.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <stdlib.h>
#include <stdio.h>
#include <commctrl.h>

#define WIDTH 1016
#define HEIGHT 600
#define TOP 75
#define BOTTOM 32

static ID3D11Device *device;
static ID3D11DeviceContext *context;
static IDCompositionDevice *dcomp;

/* ISLAND_FOCUS=1 (BINT-18): the owner has an edit control with the focus; popups that were not activated (a stock popup
 * shown with SW_SHOWNA, a WS_EX_NOACTIVATE tooltip, an open combo drop list) must leave the owner foreground and active
 * and the keyboard focus on the edit control. Timer 2 (8 s) and timer 3 (18 s, after the script typed "k" with wtype at
 * about 12 s) append the state to ISLAND_FOCUS_LOG (default Z:\tmp\ibfocus.log). */
static HWND focus_edit;
static void z_step( int step );
static int keys_seen, keys_to_edit;

/* counts the key presses the thread receives and where they go: wtype's virtual keyboard sends evdev codes of its own
 * keymap (Wine maps them by evdev code, so "k" arrives as another key), so the edit's text cannot be compared */
static LRESULT CALLBACK key_hook( int code, WPARAM wp, LPARAM lp )
{
    MSG *msg = (MSG *)lp;
    if (code >= 0 && wp == PM_REMOVE && msg->message == WM_KEYDOWN)
    {
        keys_seen++;
        if (msg->hwnd == focus_edit) keys_to_edit++;
    }
    return CallNextHookEx( NULL, code, wp, lp );
}

static void focus_log( HWND hwnd, const char *when )
{
    const char *path = getenv( "ISLAND_FOCUS_LOG" );
    FILE *f = fopen( path ? path : "Z:\\tmp\\ibfocus.log", "a" );
    WCHAR text[32] = {};
    if (!f) return;
    if (focus_edit) GetWindowTextW( focus_edit, text, 32 );
    fprintf( f, "%s: foreground_is_owner=%d active_is_owner=%d focus_is_edit=%d keys_seen=%d keys_to_edit=%d\n", when,
             GetForegroundWindow() == hwnd, GetActiveWindow() == hwnd, GetFocus() == focus_edit, keys_seen, keys_to_edit );
    fclose( f );
}

/* ISLAND_LATER=1 (BGFX-34): the strips are red from 2 s on; every island shows the new colour in its transparent pixels.
 * Two more islands: one in the top strip (200x30 at 700,4) whose opaque content covers its left half only, and the newest
 * one (100x40 at 700,200), whose window is destroyed just before the change while its target still exists.
 * ISLAND_LATER=2: the islands are made in another, hidden window and moved here with SetParent. */
static BOOL later;
static HWND gone;

static LRESULT CALLBACK main_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint( hwnd, &ps );
        HBRUSH editor = CreateSolidBrush( RGB(0xf9, 0xf9, 0xf9) );
        /* ISLAND_RED_STRIPS=1 (diagnosis): red strips instead of black, so the islands' transparent pixels show */
        HBRUSH strip = getenv( "ISLAND_RED_STRIPS" ) || later ? CreateSolidBrush( RGB(255, 0, 0) ) :
                       (HBRUSH)GetStockObject( BLACK_BRUSH );
        RECT client, rect;
        GetClientRect( hwnd, &client );
        SetRect( &rect, 0, 0, client.right, TOP );
        FillRect( hdc, &rect, strip );
        SetRect( &rect, 0, client.bottom - BOTTOM, client.right, client.bottom );
        FillRect( hdc, &rect, strip );
        SetRect( &rect, 0, TOP, client.right, client.bottom - BOTTOM );
        FillRect( hdc, &rect, editor );
        DeleteObject( editor );
        EndPaint( hwnd, &ps );
        return 0;
    }
    case WM_TIMER:
        if (wp >= 5 && wp <= 8) { KillTimer( hwnd, wp ); z_step( (int)wp - 5 ); return 0; }
        if (wp == 9) { KillTimer( hwnd, 9 ); later = TRUE; DestroyWindow( gone ); InvalidateRect( hwnd, NULL, FALSE ); return 0; }
        if (wp == 4) { KillTimer( hwnd, 4 ); SetFocus( focus_edit ); return 0; }   /* once the window is up and active */
        if (wp == 2 || wp == 3) { focus_log( hwnd, wp == 2 ? "after popups" : "after key" ); return 0; }
        PostQuitMessage( 0 );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

/* The islands' class paints nothing, as WinUI's. ISLAND_STATIC=1: a static control, which fills itself with the face
 * colour: a child's own GDI painting goes into the top-level window's surface whatever its style is, on Windows as well,
 * and shows through the composition's transparent pixels. */
static const WCHAR *island_class(void)
{
    static WNDCLASSW wc;

    if (getenv( "ISLAND_STATIC" )) return L"Static";
    if (!wc.lpszClassName)
    {
        wc.lpfnWndProc = DefWindowProcW;
        wc.lpszClassName = L"IslandBackdropIsland";
        RegisterClassW( &wc );
    }
    return wc.lpszClassName;
}

/* a composition swapchain on a DirectComposition target for the island: transparent, with an opaque square */
static HWND make_island( HWND parent, int x, int y, int cx, int cy, BOOL opaque_half = FALSE )
{
    HWND island = CreateWindowExW( WS_EX_NOREDIRECTIONBITMAP, island_class(), NULL, WS_CHILD | WS_VISIBLE,
                                   x, y, cx, cy, parent, NULL, NULL, NULL );
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    IDXGIDevice *dxgi;
    IDXGIAdapter *adapter;
    IDXGIFactory2 *factory;
    IDXGISwapChain1 *swapchain;
    ID3D11Texture2D *buffer;
    ID3D11RenderTargetView *view;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;
    const float clear[4] = { 0, 0, 0, 0 };
    if (opaque_half) cx /= 2;
    /* the square is written with UpdateSubresource (Wine's ClearView with rectangles is a stub) */
    D3D11_BOX square = { (UINT)(cx / 2 - cy / 2), 4, 0, (UINT)(cx / 2 + cy / 2), (UINT)(cy - 4), 1 };
    UINT square_w = square.right - square.left, square_h = square.bottom - square.top;
    UINT *pixels = (UINT *)malloc( square_w * square_h * 4 );

    device->QueryInterface( __uuidof(IDXGIDevice), (void **)&dxgi );
    dxgi->GetAdapter( &adapter );
    adapter->GetParent( __uuidof(IDXGIFactory2), (void **)&factory );
    desc.Width = cx;
    desc.Height = cy;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = opaque_half ? DXGI_ALPHA_MODE_IGNORE : DXGI_ALPHA_MODE_PREMULTIPLIED;
    if (FAILED(factory->CreateSwapChainForComposition( device, &desc, NULL, &swapchain ))) return island;
    swapchain->GetBuffer( 0, __uuidof(ID3D11Texture2D), (void **)&buffer );
    device->CreateRenderTargetView( buffer, NULL, &view );
    context->ClearRenderTargetView( view, clear );
    for (UINT i = 0; i < square_w * square_h; i++) pixels[i] = 0xff404040;   /* opaque dark grey, BGRA */
    context->UpdateSubresource( buffer, 0, &square, pixels, square_w * 4, 0 );
    free( pixels );
    swapchain->Present( 0, 0 );

    dcomp->CreateTargetForHwnd( island, TRUE, &target );
    dcomp->CreateVisual( &visual );
    visual->SetContent( swapchain );
    target->SetRoot( visual );
    dcomp->Commit();
    return island;
}

/* ISLAND_POPUP=1 (BINT-18, Notepad's context menu): an owned top-level popup, WS_EX_NOREDIRECTIONBITMAP |
 * WS_EX_NOACTIVATE, with an opaque magenta DirectComposition swapchain, over the main window's lower edge and so over
 * the status bar island. What Windows shows: the popup entirely over the window and its islands. */
/* ISLAND_ZORDER=1 (BINT-20): three islands of the same rectangle, opaque red (a), green (b) and blue (c) in this stacking
 * order (c on top), then SetWindowPos z-order changes: at 3 s a to the top, at 6 s b to the top, at 9 s b to the bottom.
 * Each step appends "step N" to ISLAND_FOCUS_LOG once it is done; what is on top after step 0 to 3 is blue, red, green,
 * red (Win32 z-order). */
static HWND z_island[5];
static const char z_names[] = "abcde";

static HWND make_color_island( HWND parent, int x, int y, int cx, int cy, const float color[4] )
{
    HWND island = CreateWindowExW( WS_EX_NOREDIRECTIONBITMAP, L"Static", NULL, WS_CHILD | WS_VISIBLE,
                                   x, y, cx, cy, parent, NULL, NULL, NULL );
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    IDXGIDevice *dxgi;
    IDXGIAdapter *adapter;
    IDXGIFactory2 *factory;
    IDXGISwapChain1 *swapchain;
    ID3D11Texture2D *buffer;
    ID3D11RenderTargetView *view;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;

    device->QueryInterface( __uuidof(IDXGIDevice), (void **)&dxgi );
    dxgi->GetAdapter( &adapter );
    adapter->GetParent( __uuidof(IDXGIFactory2), (void **)&factory );
    desc.Width = cx;
    desc.Height = cy;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    if (FAILED(factory->CreateSwapChainForComposition( device, &desc, NULL, &swapchain ))) return island;
    swapchain->GetBuffer( 0, __uuidof(ID3D11Texture2D), (void **)&buffer );
    device->CreateRenderTargetView( buffer, NULL, &view );
    context->ClearRenderTargetView( view, color );
    swapchain->Present( 0, 0 );
    dcomp->CreateTargetForHwnd( island, TRUE, &target );
    dcomp->CreateVisual( &visual );
    visual->SetContent( swapchain );
    target->SetRoot( visual );
    dcomp->Commit();
    return island;
}

static void z_step( int step )
{
    const char *path = getenv( "ISLAND_FOCUS_LOG" );
    FILE *f;
    if (step == 1) SetWindowPos( z_island[0], HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
    if (step == 2) SetWindowPos( z_island[1], HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
    if (step == 3) SetWindowPos( z_island[1], HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
    if ((f = fopen( path ? path : "Z:\\tmp\\ibfocus.log", "a" )))
    {
        HWND child;
        fprintf( f, "step %d\n", step );
        /* the Win32 order, topmost first: a, b, c are the three islands, other is one of the others */
        fprintf( f, "z-order:" );
        for (child = GetWindow( GetParent( z_island[0] ), GW_CHILD ); child; child = GetWindow( child, GW_HWNDNEXT ))
        {
            int i;
            for (i = 0; i < 5 && z_island[i] != child; i++) {}
            fprintf( f, " %c(%p)", i < 5 ? z_names[i] : 'o', child );   /* o: another window */
        }
        fprintf( f, "\n" );
        fclose( f );
    }
}

static void make_popup( HWND owner )
{
    RECT rect;
    HWND popup;
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    IDXGIDevice *dxgi;
    IDXGIAdapter *adapter;
    IDXGIFactory2 *factory;
    IDXGISwapChain1 *swapchain;
    ID3D11Texture2D *buffer;
    ID3D11RenderTargetView *view;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;
    const float magenta[4] = { 1, 0, 1, 1 };
    int cx = 362, cy = 457;
    WNDCLASSW wc = {};

    /* Notepad's PopupHost: class PopupWindowSiteBridge, WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS, exstyle 0x08200000 */
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"PopupWindowSiteBridge";
    RegisterClassW( &wc );

    GetWindowRect( owner, &rect );
    popup = CreateWindowExW( WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE, L"PopupWindowSiteBridge", NULL,
                             WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS, 390, 298, cx, cy, owner, NULL, NULL, NULL );
    device->QueryInterface( __uuidof(IDXGIDevice), (void **)&dxgi );
    dxgi->GetAdapter( &adapter );
    adapter->GetParent( __uuidof(IDXGIFactory2), (void **)&factory );
    desc.Width = cx;
    desc.Height = cy;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    if (FAILED(factory->CreateSwapChainForComposition( device, &desc, NULL, &swapchain ))) return;
    swapchain->GetBuffer( 0, __uuidof(ID3D11Texture2D), (void **)&buffer );
    device->CreateRenderTargetView( buffer, NULL, &view );
    context->ClearRenderTargetView( view, magenta );
    swapchain->Present( 0, 0 );
    dcomp->CreateTargetForHwnd( popup, TRUE, &target );
    dcomp->CreateVisual( &visual );
    visual->SetContent( swapchain );
    target->SetRoot( visual );
    dcomp->Commit();
    SetWindowPos( popup, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
    if (getenv( "ISLAND_SHOWNA" ))
    {
        /* WinUI hides its PopupHost and shows it again without activating it (BINT-18): the driver then no longer
         * manages the window (SWP_NOACTIVATE) and makes it a subsurface of its owner */
        Sleep( 2000 );
        ShowWindow( popup, SW_HIDE );
        Sleep( 1000 );
        ShowWindow( popup, SW_SHOWNA );
    }
}

/* ISLAND_OWNED (see its block): also callable without Direct3D (ISLAND_NOD3D=1, a compositor that cannot import dmabufs) */
static void make_owned_popups( HWND hwnd )
{
            if (getenv( "ISLAND_OWNED" ))
            {
                /* ISLAND_OWNED=1: six small owned popups (magenta, 24x18, SW_SHOWNA, so subsurfaces of the owner) at
                 * offsets from the owner's top left of (100+k, 100+30k+k%3) for k = 0..5, which covers every fractional
                 * part of the offset at 150%. Each offset is appended to ISLAND_FOCUS_LOG ("owned k dx dy", in the
                 * window's own pixels); the checker compares them with the compositor's output (the popup's place
                 * against the owner's, at a fractional scale, by a rounding that is not the frame's own). */
                WNDCLASSW oc = {};
                RECT wr, pr;
                int k;
                const char *path = getenv( "ISLAND_FOCUS_LOG" );
                oc.lpfnWndProc = DefWindowProcW;
                oc.hbrBackground = CreateSolidBrush( RGB(255, 0, 255) );
                oc.lpszClassName = L"IslandOwnedPopup";
                RegisterClassW( &oc );
                GetWindowRect( hwnd, &wr );
                for (k = 0; k < 6; k++)
                {
                    HWND owned = CreateWindowExW( 0, L"IslandOwnedPopup", NULL, WS_POPUP, wr.left + 100 + k,
                                                  wr.top + 100 + 30 * k + k % 3, 24, 18, hwnd, NULL, NULL, NULL );
                    FILE *f;
                    ShowWindow( owned, SW_SHOWNA );
                    GetWindowRect( owned, &pr );
                    if ((f = fopen( path ? path : "Z:\\tmp\\ibfocus.log", "a" )))
                    {
                        fprintf( f, "owned %d %d %d\n", k, (int)(pr.left - wr.left), (int)(pr.top - wr.top) );
                        fclose( f );
                    }
                }
                if (atoi( getenv( "ISLAND_OWNED" ) ) == 2)
                {
                    /* ISLAND_OWNED=2: a popup flush with the owner's right edge (left = owner right) and one flush with
                     * its bottom edge (top = owner bottom); "flush right|bottom dx dy w h" gives each offset from the
                     * owner's top left and the owner's size. Win32: no gap, no overlap. ISLAND_SIZE=w,h changes the
                     * owner's size, so the fractional part of its width at 150% */
                    for (k = 0; k < 2; k++)
                    {
                        HWND owned = CreateWindowExW( 0, L"IslandOwnedPopup", NULL, WS_POPUP, k ? wr.left + 100 : wr.right,
                                                      k ? wr.bottom : wr.top + 100, 24, 18, hwnd, NULL, NULL, NULL );
                        FILE *f;
                        ShowWindow( owned, SW_SHOWNA );
                        GetWindowRect( owned, &pr );
                        if ((f = fopen( path ? path : "Z:\\tmp\\ibfocus.log", "a" )))
                        {
                            fprintf( f, "flush %s %d %d %d %d\n", k ? "bottom" : "right", (int)(pr.left - wr.left),
                                     (int)(pr.top - wr.top), (int)(wr.right - wr.left), (int)(wr.bottom - wr.top) );
                            fclose( f );
                        }
                    }
                }
            }
}

int WINAPI wWinMain( HINSTANCE instance, HINSTANCE prev, WCHAR *cmdline, int show )
{
    WNDCLASSW cls = {};
    const char *backdrop_env = getenv( "ISLAND_BACKDROP" ), *dark_env = getenv( "ISLAND_DARK" );
    const char *seconds = getenv( "ISLAND_SECONDS" );
    DWORD backdrop = backdrop_env ? atoi( backdrop_env ) : 4, dark = dark_env ? atoi( dark_env ) : 0;
    MARGINS margins = { 0, 0, TOP, BOTTOM };
    IDXGIDevice *dxgi;
    HWND hwnd;
    RECT client;
    MSG msg;

    cls.lpfnWndProc = main_proc;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW( NULL, (const WCHAR *)IDC_ARROW );
    cls.lpszClassName = L"IslandBackdropProbe";
    if (getenv( "ISLAND_BRUSH" )) cls.hbrBackground = (HBRUSH)GetStockObject( WHITE_BRUSH );
    RegisterClassW( &cls );
    hwnd = CreateWindowExW( 0, L"IslandBackdropProbe", L"Island backdrop probe", WS_OVERLAPPEDWINDOW,
                            getenv( "ISLAND_POS" ) ? atoi( getenv( "ISLAND_POS" ) ) : 40,
                            getenv( "ISLAND_POS" ) && strchr( getenv( "ISLAND_POS" ), ',' ) ? atoi( strchr( getenv( "ISLAND_POS" ), ',' ) + 1 ) : 40,
                            getenv( "ISLAND_SIZE" ) ? atoi( getenv( "ISLAND_SIZE" ) ) : WIDTH,
                            getenv( "ISLAND_SIZE" ) && strchr( getenv( "ISLAND_SIZE" ), ',' ) ?
                                atoi( strchr( getenv( "ISLAND_SIZE" ), ',' ) + 1 ) : HEIGHT,
                            NULL, NULL, instance, NULL );
    /* ISLAND_NODWM=1: none of the DWM calls (no backdrop, no extended frame), to tell the window's own painting from them */
    if (!getenv( "ISLAND_NODWM" ))
    {
        DwmSetWindowAttribute( hwnd, 20, &dark, sizeof(dark) );       /* DWMWA_USE_IMMERSIVE_DARK_MODE */
        DwmSetWindowAttribute( hwnd, 38, &backdrop, sizeof(backdrop) ); /* DWMWA_SYSTEMBACKDROP_TYPE */
    }
    if (getenv( "ISLAND_SHEET" )) margins.cxLeftWidth = margins.cxRightWidth = margins.cyTopHeight = margins.cyBottomHeight = -1;
    if (!getenv( "ISLAND_NODWM" )) DwmExtendFrameIntoClientArea( hwnd, &margins );
    if (getenv( "ISLAND_LAYERED" ))   /* a layered window: its alpha is its own (BINT-21) */
    {
        SetWindowLongW( hwnd, GWL_EXSTYLE, GetWindowLongW( hwnd, GWL_EXSTYLE ) | WS_EX_LAYERED );
        SetLayeredWindowAttributes( hwnd, 0, 255, LWA_ALPHA );
    }
    ShowWindow( hwnd, SW_SHOW );
    UpdateWindow( hwnd );

    if (getenv( "ISLAND_NOD3D" ))
    {
        /* ISLAND_NOD3D=1: no Direct3D, no islands (a compositor without dmabuf import ends the Wayland connection at
         * the first swapchain); the window's own painting and the owned popups only */
        if (getenv( "ISLAND_OWNED" )) make_owned_popups( hwnd );
    }
    else if (SUCCEEDED(D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                                     D3D11_SDK_VERSION, &device, NULL, &context )))
    {
        device->QueryInterface( __uuidof(IDXGIDevice), (void **)&dxgi );
        if (SUCCEEDED(DCompositionCreateDevice( dxgi, __uuidof(IDCompositionDevice), (void **)&dcomp )))
        {
            GetClientRect( hwnd, &client );
            HWND home = hwnd, child;
            BOOL moved = getenv( "ISLAND_LATER" ) && atoi( getenv( "ISLAND_LATER" ) ) == 2;
            if (moved) home = CreateWindowExW( 0, L"Static", NULL, WS_POPUP, 0, 0, client.right, client.bottom, NULL, NULL, instance, NULL );
            make_island( home, 0, 42, client.right, 33 );
            make_island( home, 0, client.bottom - BOTTOM, client.right, BOTTOM );
            if (getenv( "ISLAND_LATER" ))
            {
                make_island( home, 700, 4, 200, 30, TRUE );
                gone = make_island( home, 700, 200, 100, 40 );
            }
            while (moved && (child = GetWindow( home, GW_CHILD ))) SetParent( child, hwnd );
            if (getenv( "ISLAND_FOCUS" ))
            {
                INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_WIN95_CLASSES };
                HWND tip;
                TOOLINFOW ti = {};
                RECT wr;
                InitCommonControlsEx( &icc );
                SetWindowsHookExW( WH_GETMESSAGE, key_hook, NULL, GetCurrentThreadId() );
                GetWindowRect( hwnd, &wr );
                focus_edit = CreateWindowExW( 0, L"Edit", NULL, WS_CHILD | WS_VISIBLE | WS_BORDER, 100, 200, 300, 24, hwnd,
                                              NULL, NULL, NULL );
                SetFocus( focus_edit );
                tip = CreateWindowExW( WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"tooltips_class32", NULL, WS_POPUP | TTS_NOPREFIX,
                                       0, 0, 0, 0, hwnd, NULL, NULL, NULL );
                ti.cbSize = sizeof(ti);
                ti.uFlags = TTF_TRACK | TTF_ABSOLUTE;
                ti.hwnd = hwnd;
                ti.uId = 1;
                ti.lpszText = (WCHAR *)L"a tooltip";
                SendMessageW( tip, TTM_ADDTOOLW, 0, (LPARAM)&ti );
                SendMessageW( tip, TTM_TRACKPOSITION, 0, MAKELONG( wr.left + 420, wr.bottom - 120 ) );
                SendMessageW( tip, TTM_TRACKACTIVATE, TRUE, (LPARAM)&ti );
                SetTimer( hwnd, 4, 3000, NULL );
                SetTimer( hwnd, 2, 8000, NULL );
                SetTimer( hwnd, 3, 18000, NULL );
            }
            if (getenv( "ISLAND_ZORDER" ))
            {
                /* ISLAND_LAYERS=n (3 to 5): n islands, red, green, blue, yellow, cyan, the last on top (BINT-22 probe
                 * cases); ISLAND_ZCHILD=1: they are children of a child window of the main window, not of the main one */
                static const float colors[5][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { 1, 1, 0, 1 }, { 0, 1, 1, 1 } };
                const char *layers = getenv( "ISLAND_LAYERS" );
                int i, n = layers ? atoi( layers ) : 3, ox = 100, oy = 200;
                HWND parent = hwnd;
                if (n < 3) n = 3;
                if (n > 5) n = 5;
                if (getenv( "ISLAND_ZCHILD" ))
                {
                    parent = CreateWindowExW( 0, L"Static", NULL, WS_CHILD | WS_VISIBLE, 60, 150, 480, 330, hwnd, NULL, NULL, NULL );
                    ox = 40;
                    oy = 50;
                }
                for (i = 0; i < n; i++) z_island[i] = make_color_island( parent, ox, oy, 300, 200, colors[i] );
                SetTimer( hwnd, 5, 2000, NULL );
                SetTimer( hwnd, 6, 5000, NULL );
                SetTimer( hwnd, 7, 8000, NULL );
                SetTimer( hwnd, 8, 11000, NULL );
            }
            if (getenv( "ISLAND_STOCK" ))
            {
                /* ISLAND_STOCK=1 (BINT-18): stock owned popups that extend past the owner's bottom edge: a gray
                 * static popup shown with SW_SHOWNA (x 100..300, 150 high, 60 px past the owner), and a combo box
                 * whose drop list (x 600) opens past it. Win32 never clips a popup to its owner. */
                RECT wr;
                HWND combo, stock;
                GetWindowRect( hwnd, &wr );
                stock = CreateWindowExW( 0, L"Static", NULL, WS_POPUP | 5 /* SS_GRAYRECT */, wr.left + 100, wr.bottom - 90,
                                         200, 150, hwnd, NULL, NULL, NULL );
                ShowWindow( stock, SW_SHOWNA );
                combo = CreateWindowExW( 0, L"ComboBox", NULL, WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                         600, client.bottom - 80, 160, 200, hwnd, NULL, NULL, NULL );
                for (int i = 0; i < 8; i++) SendMessageW( combo, CB_ADDSTRING, 0, (LPARAM)L"item" );
                SendMessageW( combo, CB_SETCURSEL, 0, 0 );
                /* ISLAND_FOCUS=1 leaves the drop list closed (it takes the focus legitimately); ISLAND_FOCUS=2 opens it */
                if (!getenv( "ISLAND_FOCUS" ) || atoi( getenv( "ISLAND_FOCUS" ) ) == 2)
                    SendMessageW( combo, CB_SHOWDROPDOWN, TRUE, 0 );
                /* ISLAND_STOCK=2: the popup is raised again (WinUI does it on each update); a subsurface of the owner is
                 * then re-placed directly above the owner, below the islands that are already above it */
                if (atoi( getenv( "ISLAND_STOCK" ) ) == 2)
                    SetWindowPos( stock, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
            }
            if (getenv( "ISLAND_OWNED" )) make_owned_popups( hwnd );
            if (getenv( "ISLAND_POPUP" ))
            {
                /* ISLAND_POPUP=2: XAML's light-dismiss layer, a full-client island created when the menu opens (Notepad
                 * gets a new subsurface at (0,0) of its window then), before the popup */
                if (atoi( getenv( "ISLAND_POPUP" ) ) == 2) make_island( hwnd, 0, 0, client.right, client.bottom );
                make_popup( hwnd );
            }
        }
    }
    if (getenv( "ISLAND_LATER" )) SetTimer( hwnd, 9, 2000, NULL );
    SetTimer( hwnd, 1, (seconds ? atoi( seconds ) : 60) * 1000, NULL );
    while (GetMessageW( &msg, NULL, 0, 0 ))
    {
        TranslateMessage( &msg );
        DispatchMessageW( &msg );
    }
    return 0;
}
