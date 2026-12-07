/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): a Direct2D Clear inside a partial DirectComposition BeginDraw. Notepad's compositor redraws one
 * button of its 1428x33 menu strip with BeginDraw(rect around the button), then draws through Direct2D on the surface it is
 * handed, starting with a Clear. Under Wine the rest of the strip is wiped (File stays, Edit, View and the toolbar are gone).
 * This checks what Windows does with a Clear that is not clipped by the caller: confined to the update rectangle, or not.
 *
 * A 640x160 window (no activation, at 40,40) gets a target, a visual and a 600x64 surface, drawn white. Then, per variant, a
 * BeginDraw of A = (20,16)-(120,48), a Direct2D Clear to red on the whole target, EndDraw, Commit; screen pixels at the centre
 * of A and at B = (220,16)-(320,48) (outside A) are read. Before EndDraw the handed-out texture is described and read back at
 * the offset and outside the update rectangle. The surface is drawn white again between variants.
 *   variant s: BeginDraw for IDXGISurface, a d2d bitmap on it
 *   variant t: BeginDraw for ID3D11Texture2D, IDXGIResource1::CreateSubresourceSurface(0), a d2d bitmap on that (as
 *              Notepad's compositor)
 * Usage: dcomp-clear-probe
 * Build (MSVC): cl /EHsc /O2 dcomp-clear-probe.cpp d3d11.lib d2d1.lib dcomp.lib dxgi.lib dxguid.lib user32.lib gdi32.lib
 */
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <stdio.h>

static const RECT region_a = {20, 16, 120, 48}, region_b = {220, 16, 320, 48}, all = {0, 0, 600, 64};
static const int win_x = 40, win_y = 40;

static ID3D11Device *d3d;
static ID2D1DeviceContext *dc;

static COLORREF screen_pixel(const RECT *region)
{
    HDC hdc = GetDC(NULL);
    COLORREF c = GetPixel(hdc, win_x + (region->left + region->right) / 2, win_y + (region->top + region->bottom) / 2);
    ReleaseDC(NULL, hdc);
    return c;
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
    ID3D11DeviceContext *context;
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
    d3d->GetImmediateContext(&context);
    context->CopyResource(staging, texture);
    if (SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &map)))
    {
        value = ((DWORD *)((BYTE *)map.pData + y * map.RowPitch))[x];
        context->Unmap(staging, 0);
    }
    context->Release();
    staging->Release();
    return value;
}

/* BeginDraw(rect), a Clear to colour on the whole d2d target (no clip), EndDraw */
static HRESULT clear_draw(IDCompositionSurface *surface, const RECT *rect, char variant, D2D1_COLOR_F colour, BOOL report)
{
    D2D1_BITMAP_PROPERTIES1 props = {};
    ID3D11Texture2D *texture = NULL;
    IDXGISurface *dxgi_surface = NULL;
    IDXGISurface2 *sub = NULL;
    IDXGIResource1 *resource;
    ID2D1Bitmap1 *bitmap;
    POINT offset;
    HRESULT hr;

    if (variant == 't')
    {
        if (FAILED(hr = surface->BeginDraw(rect, __uuidof(ID3D11Texture2D), (void **)&texture, &offset))) return hr;
        if (SUCCEEDED(hr = texture->QueryInterface(__uuidof(IDXGIResource1), (void **)&resource)))
        {
            hr = resource->CreateSubresourceSurface(0, &sub);
            resource->Release();
        }
        if (FAILED(hr)) { printf("  CreateSubresourceSurface %#lx\n", hr); texture->Release(); surface->EndDraw(); return hr; }
        dxgi_surface = sub;
    }
    else
    {
        if (FAILED(hr = surface->BeginDraw(rect, __uuidof(IDXGISurface), (void **)&dxgi_surface, &offset))) return hr;
        dxgi_surface->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&texture);
    }
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    props.dpiX = props.dpiY = 96.0f;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    if (SUCCEEDED(hr = dc->CreateBitmapFromDxgiSurface(dxgi_surface, &props, &bitmap)))
    {
        D2D1_SIZE_U size = bitmap->GetPixelSize();

        dc->SetTarget(bitmap);
        dc->BeginDraw();
        dc->Clear(colour);
        hr = dc->EndDraw();
        dc->SetTarget(NULL);
        if (report && texture)
        {
            D3D11_TEXTURE2D_DESC desc;
            int ox = offset.x, oy = offset.y, w = rect->right - rect->left, h = rect->bottom - rect->top;

            texture->GetDesc(&desc);
            printf("  handed out: texture %ux%u, d2d target %ux%u, offset %ld,%ld; EndDraw(d2d) %#lx\n", desc.Width,
                   desc.Height, size.width, size.height, offset.x, offset.y, hr);
            printf("  texture pixels: inside %08lx, right of it %08lx, below it %08lx, far right %08lx, origin %08lx\n",
                   texture_pixel(texture, ox + w / 2, oy + h / 2), texture_pixel(texture, ox + w + 4, oy + h / 2),
                   texture_pixel(texture, ox + w / 2, oy + h + 4), texture_pixel(texture, ox + 250, oy + h / 2),
                   texture_pixel(texture, 0, 0));
        }
        bitmap->Release();
    }
    if (texture) texture->Release();
    dxgi_surface->Release();
    surface->EndDraw();
    return hr;
}

int main(void)
{
    static const char variants[] = {'s', 't'};
    IDCompositionSurface *surface;
    IDCompositionDevice *dcomp;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;
    ID2D1Factory1 *factory;
    IDXGIDevice *dxgi;
    ID2D1Device *d2d;
    WNDCLASSW cls = {};
    HWND hwnd;
    HRESULT hr;

    setvbuf(stdout, NULL, _IONBF, 0);
    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.lpszClassName = L"dcomp_clear_probe";
    RegisterClassW(&cls);
    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, cls.lpszClassName, L"dcomp clear probe",
                           WS_POPUP, win_x, win_y, 640, 160, NULL, NULL, cls.hInstance, NULL);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &d3d, NULL, NULL);
    if (FAILED(hr)) hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &d3d, NULL, NULL);
    if (FAILED(hr)) { printf("d3d11 %#lx\n", hr); return 1; }
    d3d->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi);
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), NULL, (void **)&factory);
    factory->CreateDevice(dxgi, &d2d);
    d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc);

    if (FAILED(hr = DCompositionCreateDevice(dxgi, __uuidof(IDCompositionDevice), (void **)&dcomp))) { printf("device %#lx\n", hr); return 1; }
    if (FAILED(hr = dcomp->CreateTargetForHwnd(hwnd, TRUE, &target))) { printf("target %#lx\n", hr); return 1; }
    dcomp->CreateVisual(&visual);
    if (FAILED(hr = dcomp->CreateSurface(600, 64, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface)))
    { printf("surface %#lx\n", hr); return 1; }
    visual->SetContent(surface);
    target->SetRoot(visual);

    for (unsigned int v = 0; v < ARRAYSIZE(variants); v++)
    {
        COLORREF a, b;

        hr = clear_draw(surface, &all, 's', D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), FALSE);
        dcomp->Commit();
        pump(400);
        printf("variant %c: white %#lx, screen A %06lx B %06lx\n", variants[v], hr, screen_pixel(&region_a), screen_pixel(&region_b));
        hr = clear_draw(surface, &region_a, variants[v], D2D1::ColorF(1.0f, 0.0f, 0.0f, 1.0f), TRUE);
        dcomp->Commit();
        pump(400);
        a = screen_pixel(&region_a);
        b = screen_pixel(&region_b);
        printf("  partial Clear %#lx: screen A %06lx (%s), B %06lx (%s)\n", hr, a, a == RGB(255, 0, 0) ? "red" : "not red",
               b, b == RGB(255, 255, 255) ? "white: confined" : b == RGB(255, 0, 0) ? "red: NOT confined" : "other");
    }

    surface->Release();
    visual->Release();
    target->Release();
    dcomp->Release();
    dc->Release();
    d2d->Release();
    factory->Release();
    dxgi->Release();
    d3d->Release();
    DestroyWindow(hwnd);
    return 0;
}
