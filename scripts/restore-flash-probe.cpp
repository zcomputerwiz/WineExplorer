/*
 * Probe of BXAML-72: does a window whose content is a DirectComposition tree show its plain background when it is restored?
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

/* A window of 700x500 at 100,100 with a white class brush; its client area is covered by an opaque blue (0x2040c0) swap
 * chain, presented once, of a DirectComposition target: "child" (default) a child window's, as WinUI and Chromium do,
 * "top" the window's own. After 2 s it is minimized for 400 ms and restored for 600 ms, FLASH_COUNT (8) times, and stays
 * FLASH_STAY (0) ms longer. What is on the screen meanwhile is for a watcher outside (restore-flash-watch.c): the desktop,
 * then blue, never white or black.
 *
 * Build: x86_64-w64-mingw32-g++ -O2 -municode -mwindows -static -o restore-flash-probe.exe restore-flash-probe.cpp \
 *            -ld3d11 -ldxgi -ldcomp -luser32 -lgdi32 */

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <stdlib.h>

static BOOL make_content( HWND hwnd, UINT cx, UINT cy )
{
    const float blue[4] = { 0x20 / 255.0f, 0x40 / 255.0f, 0xc0 / 255.0f, 1.0f };
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    IDXGIDevice *dxgi;
    IDXGIAdapter *adapter;
    IDXGIFactory2 *factory;
    IDXGISwapChain1 *swapchain;
    ID3D11Texture2D *buffer;
    ID3D11RenderTargetView *view;
    IDCompositionDevice *dcomp;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;

    if (FAILED(D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                                  D3D11_SDK_VERSION, &device, NULL, &context ))) return FALSE;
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
    if (FAILED(factory->CreateSwapChainForComposition( device, &desc, NULL, &swapchain ))) return FALSE;
    swapchain->GetBuffer( 0, __uuidof(ID3D11Texture2D), (void **)&buffer );
    device->CreateRenderTargetView( buffer, NULL, &view );
    context->ClearRenderTargetView( view, blue );
    swapchain->Present( 0, 0 );
    if (FAILED(DCompositionCreateDevice( dxgi, __uuidof(IDCompositionDevice), (void **)&dcomp ))) return FALSE;
    dcomp->CreateTargetForHwnd( hwnd, TRUE, &target );
    dcomp->CreateVisual( &visual );
    visual->SetContent( swapchain );
    target->SetRoot( visual );
    return SUCCEEDED(dcomp->Commit());
}

int WINAPI wWinMain( HINSTANCE instance, HINSTANCE prev, WCHAR *cmdline, int show )
{
    int count = getenv( "FLASH_COUNT" ) ? atoi( getenv( "FLASH_COUNT" ) ) : 8, step = 0;
    int stay = getenv( "FLASH_STAY" ) ? atoi( getenv( "FLASH_STAY" ) ) : 0;
    WNDCLASSW wc = {};
    HWND hwnd, target;
    RECT rect;
    MSG msg;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = L"RestoreFlashTarget";
    RegisterClassW( &wc );
    wc.hbrBackground = (HBRUSH)GetStockObject( WHITE_BRUSH );
    wc.lpszClassName = L"RestoreFlashProbe";
    RegisterClassW( &wc );
    hwnd = target = CreateWindowExW( 0, L"RestoreFlashProbe", L"Restore flash probe", WS_OVERLAPPEDWINDOW, 100, 100, 700, 500,
                                     NULL, NULL, instance, NULL );
    ShowWindow( hwnd, SW_SHOW );
    UpdateWindow( hwnd );
    GetClientRect( hwnd, &rect );
    if (!wcsstr( cmdline, L"top" ))
        target = CreateWindowExW( WS_EX_NOREDIRECTIONBITMAP, L"RestoreFlashTarget", NULL, WS_CHILD | WS_VISIBLE,
                                  0, 0, rect.right, rect.bottom, hwnd, NULL, instance, NULL );
    if (!make_content( target, rect.right, rect.bottom )) return 1;

    SetTimer( NULL, 0, 2000, NULL );
    while (GetMessageW( &msg, NULL, 0, 0 ))
    {
        DispatchMessageW( &msg );
        if (msg.message != WM_TIMER || msg.hwnd) continue;
        KillTimer( NULL, msg.wParam );
        if (step == 2 * count) break;
        ShowWindow( hwnd, step & 1 ? SW_RESTORE : SW_MINIMIZE );
        SetTimer( NULL, 0, step & 1 ? 600 + (step == 2 * count - 1 ? stay : 0) : 400, NULL );
        step++;
    }
    return 0;
}
