/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): partial and nested BeginDraw of a DirectComposition surface (BNPAD-9 review, C2). Which pixels
 * does EndDraw take: the first rectangle, both rectangles, or their bounding box; what do pixels in the box but in neither
 * rectangle become; is a Direct3D clear of the whole texture handed out confined to the rectangle?
 *
 * A 400x240 window (no activation, at 40,40) gets a desktop device's target and visual. Two kinds of 300x200 surface:
 *   kind d: IDCompositionDesktopDevice::CreateSurface
 *   kind f: a surface of IDCompositionDevice2::CreateSurfaceFactory(the DXGI device) (as Notepad's compositor)
 * Per case the surface is filled white (BeginDraw(NULL)), then BeginDraw(A = (20,20)-(100,100)) and A filled red, then:
 *   case 1: nested BeginDraw(B = (60,60)-(160,160)), B filled green
 *   case 2: nested BeginDraw(B), not drawn
 *   case 3: nested BeginDraw(NULL), not drawn
 *   case 4: no nested BeginDraw; ClearRenderTargetView of the whole texture to red instead of the fill
 * then EndDraw, Commit, and screen pixels in A only, the overlap, B only, the box corners in neither rectangle, outside the
 * box. Fills use ID3D11DeviceContext1::ClearView with the rectangle at the offset BeginDraw returned. Before the fill the
 * handed-out texture is read just outside A (white: the surface's own texture or a copy of it; 0: a texture of its own).
 * Case 5 is the sequence of Wine's test_surface_begin_end_Draw on a 640x480 factory surface with IDXGISurface.
 * Case 6 is a whole and then a partial and a nested BeginDraw on a surface of a version-1 device (DCompositionCreateDevice).
 * Usage: dcomp-nested-probe
 * Build (MSVC): cl /EHsc /O2 dcomp-nested-probe.cpp d3d11.lib dcomp.lib dxgi.lib dxguid.lib user32.lib gdi32.lib
 */
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <stdio.h>

static const int win_x = 40, win_y = 40;
static const RECT rect_a = {20, 20, 100, 100}, rect_b = {60, 60, 160, 160};

static ID3D11Device *d3d;
static ID3D11DeviceContext1 *context;
static IDCompositionDesktopDevice *dcomp;

static const char *colour_name(COLORREF c)
{
    if (c == RGB(255, 255, 255)) return "white";
    if (c == RGB(255, 0, 0)) return "red";
    if (c == RGB(0, 255, 0)) return "green";
    if (c == RGB(0, 0, 0)) return "black";
    return "other";
}

static void report(const char *name, int x, int y)
{
    HDC hdc = GetDC(NULL);
    COLORREF c = GetPixel(hdc, win_x + x, win_y + y);

    ReleaseDC(NULL, hdc);
    printf("    %-12s (%3d,%3d): %s\n", name, x, y, colour_name(c));
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(1);
    } while ((LONG)(end - GetTickCount()) > 0);
}

/* pixel (x, y) of a texture, through a staging copy; 0xdeadbeef if outside it or on failure */
static DWORD texture_pixel(ID3D11Texture2D *texture, int x, int y)
{
    D3D11_TEXTURE2D_DESC desc;
    D3D11_MAPPED_SUBRESOURCE map;
    ID3D11Texture2D *staging;
    DWORD value = 0xdeadbeef;

    texture->GetDesc(&desc);
    if (x < 0 || y < 0 || x >= (int)desc.Width || y >= (int)desc.Height) return value;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    if (FAILED(d3d->CreateTexture2D(&desc, NULL, &staging))) return value;
    context->CopyResource(staging, texture);
    if (SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &map)))
    {
        value = ((DWORD *)((BYTE *)map.pData + y * map.RowPitch))[x];
        context->Unmap(staging, 0);
    }
    staging->Release();
    return value;
}

/* ClearView of the w x h rectangle at offset of what BeginDraw handed out; whole texture with w == 0 */
static void fill(ID3D11Texture2D *texture, POINT offset, LONG w, LONG h, float r, float g, float b)
{
    const float colour[4] = {r, g, b, 1.0f};
    ID3D11RenderTargetView *rtv;
    D3D11_RECT rect = {offset.x, offset.y, offset.x + w, offset.y + h};

    if (FAILED(d3d->CreateRenderTargetView(texture, NULL, &rtv))) { printf("  rtv failed\n"); return; }
    if (w) context->ClearView(rtv, colour, &rect, 1);
    else context->ClearRenderTargetView(rtv, colour);
    rtv->Release();
}

static void describe(const char *name, ID3D11Texture2D *texture, POINT offset, HRESULT hr)
{
    D3D11_TEXTURE2D_DESC desc = {};

    if (texture) texture->GetDesc(&desc);
    printf("  %s: hr %#lx, texture %ux%u, offset %ld,%ld\n", name, hr, desc.Width, desc.Height, offset.x, offset.y);
}

static void white(IDCompositionSurface *surface)
{
    ID3D11Texture2D *texture;
    POINT offset;

    if (SUCCEEDED(surface->BeginDraw(NULL, __uuidof(ID3D11Texture2D), (void **)&texture, &offset)))
    {
        fill(texture, offset, 300, 200, 1.0f, 1.0f, 1.0f);
        texture->Release();
        surface->EndDraw();
    }
    dcomp->Commit();
    pump(400);
}

static void run_case(IDCompositionSurface *surface, int test)
{
    static const char *names[] = {"", "A red, nested B green", "A red, nested B not drawn", "A red, nested NULL not drawn",
            "whole texture cleared red, no nesting"};
    ID3D11Texture2D *first = NULL, *second = NULL;
    POINT offset_a = {}, offset_b = {};
    HRESULT hr;

    white(surface);
    printf(" case %d: %s\n", test, names[test]);
    hr = surface->BeginDraw(&rect_a, __uuidof(ID3D11Texture2D), (void **)&first, &offset_a);
    describe("BeginDraw(A)", first, offset_a, hr);
    if (FAILED(hr)) return;
    printf("  handed-out texture just right of A: %08lx\n", texture_pixel(first, offset_a.x + 82, offset_a.y + 40));
    if (test == 4)
        fill(first, offset_a, 0, 0, 1.0f, 0.0f, 0.0f);
    else
        fill(first, offset_a, 80, 80, 1.0f, 0.0f, 0.0f);
    if (test != 4)
    {
        hr = surface->BeginDraw(test == 3 ? NULL : &rect_b, __uuidof(ID3D11Texture2D), (void **)&second, &offset_b);
        describe(test == 3 ? "nested BeginDraw(NULL)" : "nested BeginDraw(B)", second, offset_b, hr);
        if (SUCCEEDED(hr))
        {
            printf("  same object: %s\n", second == first ? "yes" : "no");
            if (test == 1) fill(second, offset_b, 100, 100, 0.0f, 1.0f, 0.0f);
            second->Release();
        }
    }
    first->Release();
    printf("  EndDraw %#lx\n", surface->EndDraw());
    dcomp->Commit();
    pump(400);
    report("A only", 40, 40);
    report("overlap", 80, 80);
    report("B only", 140, 140);
    report("corner A,B", 140, 40);
    report("corner B,A", 40, 140);
    report("outside box", 200, 100);
    report("far", 280, 190);
}

int main(void)
{
    IDCompositionSurfaceFactory *factory;
    IDCompositionSurface *surface;
    IDCompositionTarget *target;
    IDCompositionVisual2 *visual;
    ID3D11DeviceContext *immediate;
    IDXGIDevice *dxgi;
    WNDCLASSW cls = {};
    HWND hwnd;
    HRESULT hr;

    setvbuf(stdout, NULL, _IONBF, 0);
    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.lpszClassName = L"dcomp_nested_probe";
    RegisterClassW(&cls);
    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, cls.lpszClassName,
            L"dcomp nested probe", WS_POPUP, win_x, win_y, 400, 240, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
            D3D11_SDK_VERSION, &d3d, NULL, &immediate);
    if (FAILED(hr)) hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
            D3D11_SDK_VERSION, &d3d, NULL, &immediate);
    if (FAILED(hr)) { printf("d3d11 %#lx\n", hr); return 1; }
    immediate->QueryInterface(__uuidof(ID3D11DeviceContext1), (void **)&context);
    immediate->Release();
    d3d->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi);

    if (FAILED(hr = DCompositionCreateDevice2(dxgi, __uuidof(IDCompositionDesktopDevice), (void **)&dcomp)))
    { printf("device %#lx\n", hr); return 1; }
    if (FAILED(hr = dcomp->CreateTargetForHwnd(hwnd, TRUE, &target))) { printf("target %#lx\n", hr); return 1; }
    dcomp->CreateVisual(&visual);
    target->SetRoot(visual);
    if (FAILED(hr = dcomp->CreateSurfaceFactory(dxgi, &factory))) { printf("factory %#lx\n", hr); return 1; }

    for (int kind = 0; kind < 2; kind++)
    {
        hr = kind ? factory->CreateSurface(300, 200, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface)
                : dcomp->CreateSurface(300, 200, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
        printf("kind %c (%s): CreateSurface %#lx\n", kind ? 'f' : 'd', kind ? "surface factory" : "desktop device", hr);
        if (FAILED(hr)) continue;
        visual->SetContent(surface);
        for (int test = 1; test <= 4; test++) run_case(surface, test);
        visual->SetContent(NULL);
        dcomp->Commit();
        surface->Release();
    }

    /* case 5: the sequence of Wine's test_surface_begin_end_Draw */
    {
        static const RECT r1 = {10, 10, 640, 480}, r2 = {0, 0, 100, 100}, r3 = {50, 50, 150, 150};
        IDXGISurface *s1 = NULL, *s2 = NULL;
        IDCompositionSurface *big;
        POINT offset = {};

        printf("case 5: Wine's test sequence (640x480 factory surface, IDXGISurface)\n");
        if (SUCCEEDED(hr = factory->CreateSurface(640, 480, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_IGNORE, &big)))
        {
            hr = big->BeginDraw(NULL, __uuidof(IDXGISurface), (void **)&s1, &offset);
            printf("  BeginDraw(NULL): hr %#lx, offset %ld,%ld\n", hr, offset.x, offset.y);
            hr = big->BeginDraw(NULL, __uuidof(IDXGISurface), (void **)&s2, &offset);
            printf("  nested BeginDraw(NULL): hr %#lx, same %s, offset %ld,%ld\n", hr, s2 && s2 == s1 ? "yes" : "no", offset.x, offset.y);
            if (s2) { s2->Release(); s2 = NULL; }
            hr = big->BeginDraw(&r1, __uuidof(IDXGISurface), (void **)&s2, &offset);
            printf("  nested BeginDraw((10,10)-(640,480)): hr %#lx, same %s, offset %ld,%ld\n", hr, s2 && s2 == s1 ? "yes" : "no", offset.x, offset.y);
            if (s2) { s2->Release(); s2 = NULL; }
            if (s1) { s1->Release(); s1 = NULL; }
            printf("  EndDraw %#lx\n", big->EndDraw());
            hr = big->BeginDraw(&r2, __uuidof(IDXGISurface), (void **)&s1, &offset);
            printf("  BeginDraw((0,0)-(100,100)): hr %#lx, offset %ld,%ld\n", hr, offset.x, offset.y);
            hr = big->BeginDraw(&r3, __uuidof(IDXGISurface), (void **)&s2, &offset);
            printf("  nested BeginDraw((50,50)-(150,150)): hr %#lx, same %s, offset %ld,%ld\n", hr, s2 && s2 == s1 ? "yes" : "no", offset.x, offset.y);
            if (s2) s2->Release();
            if (s1) s1->Release();
            printf("  EndDraw %#lx\n", big->EndDraw());
            big->Release();
        }
        else printf("  CreateSurface %#lx\n", hr);
    }

    /* case 6: the same partial and nested BeginDraw on a version-1 device (DCompositionCreateDevice) */
    {
        static const RECT r2 = {0, 0, 100, 100}, r3 = {50, 50, 150, 150};
        IDCompositionDevice *v1;
        IDCompositionSurface *v1_surface;
        IDXGISurface *s1 = NULL, *s2 = NULL;
        POINT offset = {};

        printf("case 6: version-1 device, 640x480 surface\n");
        if (FAILED(hr = DCompositionCreateDevice(dxgi, __uuidof(IDCompositionDevice), (void **)&v1)))
            printf("  DCompositionCreateDevice %#lx\n", hr);
        else
        {
            if (SUCCEEDED(hr = v1->CreateSurface(640, 480, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_IGNORE, &v1_surface)))
            {
                hr = v1_surface->BeginDraw(NULL, __uuidof(IDXGISurface), (void **)&s1, &offset);
                printf("  BeginDraw(NULL): hr %#lx\n", hr);
                if (s1) { s1->Release(); s1 = NULL; }
                printf("  EndDraw %#lx\n", v1_surface->EndDraw());
                hr = v1_surface->BeginDraw(&r2, __uuidof(IDXGISurface), (void **)&s1, &offset);
                printf("  BeginDraw((0,0)-(100,100)): hr %#lx, offset %ld,%ld\n", hr, offset.x, offset.y);
                hr = v1_surface->BeginDraw(&r3, __uuidof(IDXGISurface), (void **)&s2, &offset);
                printf("  nested BeginDraw((50,50)-(150,150)): hr %#lx, same %s, offset %ld,%ld\n", hr, s2 && s2 == s1 ? "yes" : "no", offset.x, offset.y);
                if (s2) s2->Release();
                if (s1) s1->Release();
                printf("  EndDraw %#lx\n", v1_surface->EndDraw());
                v1_surface->Release();
            }
            else printf("  CreateSurface %#lx\n", hr);
            v1->Release();
        }
    }

    factory->Release();
    visual->Release();
    target->Release();
    dcomp->Release();
    context->Release();
    dxgi->Release();
    d3d->Release();
    DestroyWindow(hwnd);
    return 0;
}
