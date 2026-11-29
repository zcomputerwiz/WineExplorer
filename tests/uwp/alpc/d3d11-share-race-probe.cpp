/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Wine; Windows does not deliver these updates to the second device at all, see d3d11-share-probe.cpp): XAML's text atlas
 * as Wine shares it with the compositor. Device A owns a 704x576 B8G8R8A8 texture shared through an NT handle and updates one
 * small rectangle after another the way XAML draws its text runs (d3d11 private slot 6 with the rectangle, Direct2D Clear and
 * fill, slot 7). Device B opened the texture; after each update (optionally after GAP ms) it reads the texture back and checks
 * every rectangle drawn so far: an earlier rectangle that reads empty or old means an update was lost on the way.
 * Usage: d3d11-share-race-probe [updates] [gap ms]   (default 200 updates, gap 0)
 * Build (mingw): x86_64-w64-mingw32-g++ -O2 -static -o d3d11-share-race-probe.exe d3d11-share-race-probe.cpp -ld3d11 -ld2d1
 *                -ldxgi -ldxguid -luuid
 */
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <stdio.h>
#include <stdlib.h>

static const GUID iid_private = {0x26c5dc23, 0xe49c, 0x4b0a, {0x8f, 0x79, 0xe7, 0xb1, 0xac, 0x80, 0x4d, 0x32}};
typedef HRESULT (STDMETHODCALLTYPE *slot6_fn)(void *, void *, const RECT *, void *);
typedef HRESULT (STDMETHODCALLTYPE *slot7_fn)(void *, void *, void *, void *);

static HRESULT make_device(ID3D11Device **dev, ID3D11DeviceContext **ctx)
{
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, dev, NULL, ctx);
    if (FAILED(hr)) hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, dev, NULL, ctx);
    return hr;
}

int main(int argc, char **argv)
{
    int updates = argc > 1 ? atoi(argv[1]) : 200, gap = argc > 2 ? atoi(argv[2]) : 0, lost = 0, checks = 0;
    D3D11_TEXTURE2D_DESC desc = {};
    D2D1_BITMAP_PROPERTIES1 props = {};
    ID3D11Device *a, *b;
    ID3D11Device1 *b1;
    ID3D11DeviceContext *actx, *bctx;
    ID3D11Texture2D *tex, *opened, *staging;
    IDXGIResource1 *res;
    IDXGISurface *surface;
    ID2D1Factory1 *factory;
    ID2D1Device *d2d;
    ID2D1DeviceContext *dc;
    ID2D1Bitmap1 *bitmap;
    ID2D1SolidColorBrush *brush;
    void *priv;
    HANDLE handle;
    RECT *rects;
    DWORD *colours;
    HRESULT hr;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (FAILED(make_device(&a, &actx)) || FAILED(make_device(&b, &bctx))) { printf("no devices\n"); return 1; }
    b->QueryInterface(__uuidof(ID3D11Device1), (void **)&b1);
    if (FAILED(a->QueryInterface(iid_private, &priv))) { printf("no private interface\n"); return 0; }

    desc.Width = 704; desc.Height = 576; desc.MipLevels = 1; desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    if (FAILED(hr = a->CreateTexture2D(&desc, NULL, &tex))) { printf("create %#lx\n", hr); return 1; }
    tex->QueryInterface(__uuidof(IDXGIResource1), (void **)&res);
    res->CreateSharedHandle(NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &handle);
    if (FAILED(hr = b1->OpenSharedResource1(handle, __uuidof(ID3D11Texture2D), (void **)&opened))) { printf("open %#lx\n", hr); return 1; }
    desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ; desc.MiscFlags = 0;
    b->CreateTexture2D(&desc, NULL, &staging);

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), NULL, (void **)&factory);
    {
        IDXGIDevice *dxgi;
        a->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi);
        factory->CreateDevice(dxgi, &d2d);
        dxgi->Release();
    }
    d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc);
    tex->QueryInterface(__uuidof(IDXGISurface), (void **)&surface);
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    props.dpiX = props.dpiY = 96.0f;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    dc->CreateBitmapFromDxgiSurface(surface, &props, &bitmap);
    dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &brush);

    rects = (RECT *)calloc(updates, sizeof(*rects));
    colours = (DWORD *)calloc(updates, sizeof(*colours));
    for (int i = 0; i < updates; i++)
    {
        /* rectangles 32x12 laid out like text runs: 20 per row, rows of 13 pixels */
        RECT r = {(i % 20) * 34, (i / 20) * 13, (i % 20) * 34 + 32, (i / 20) * 13 + 12};
        int red = 40 + (i * 37) % 200, green = 40 + (i * 91) % 200, blue = 40 + (i * 53) % 200;
        D3D11_MAPPED_SUBRESOURCE map;

        rects[i] = r;
        colours[i] = 0xff000000 | red << 16 | green << 8 | blue;
        ((slot6_fn)(*(void ***)priv)[6])(priv, tex, &r, NULL);
        dc->SetTarget(bitmap);
        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(0, 0, 0, 0));
        brush->SetColor(D2D1::ColorF(red / 255.0f, green / 255.0f, blue / 255.0f, 1.0f));
        dc->FillRectangle(D2D1::RectF((float)r.left, (float)r.top, (float)r.right, (float)r.bottom), brush);
        dc->EndDraw();
        dc->SetTarget(NULL);
        ((slot7_fn)(*(void ***)priv)[7])(priv, tex, NULL, NULL);

        if (gap) Sleep(gap);
        bctx->CopyResource(staging, opened);
        if (FAILED(bctx->Map(staging, 0, D3D11_MAP_READ, 0, &map))) { printf("map failed\n"); return 1; }
        for (int j = 0; j <= i; j++)
        {
            DWORD c = *(DWORD *)((char *)map.pData + (rects[j].top + 6) * map.RowPitch + (rects[j].left + 16) * 4);
            checks++;
            if (c != colours[j])
            {
                if (lost < 20) printf("after update %d: rectangle %d reads %08lx, drawn %08lx\n", i, j, c, colours[j]);
                lost++;
            }
        }
        bctx->Unmap(staging, 0);
    }
    printf("%d updates, gap %d ms: %d of %d checks wrong\n", updates, gap, lost, checks);
    return 0;
}
