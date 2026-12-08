/*
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
 * version. SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Black-box probe: what D2D1_UNIT_MODE_PIXELS changes on a 144-DPI device context (WARP device). Each case draws on a
 * cleared 128x128 bitmap target (144 DPI) in DIPS and in pixel unit mode, and prints the box of drawn pixels. The
 * bitmaps are 16x16, opaque, at 96 or 144 DPI; the brush bitmap has an opaque 8x8 square in its top-left corner.
 * usage: d2d-unitmode-probe
 */
#include <windows.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <stdio.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dxguid.lib")

static ID2D1DeviceContext *ctx;
static ID2D1Bitmap1 *target, *readback;

static void box(const char *name, HRESULT hr)
{
    D2D1_MAPPED_RECT map;
    D2D1_POINT_2U origin = {0, 0};
    D2D1_RECT_U all = {0, 0, 128, 128};
    int x, y, minx = 999, miny = 999, maxx = -1, maxy = -1;

    readback->CopyFromBitmap(&origin, target, &all);
    readback->Map(D2D1_MAP_OPTIONS_READ, &map);
    for (y = 0; y < 128; y++)
        for (x = 0; x < 128; x++)
            if (((UINT32 *)(map.bits + y * map.pitch))[x] >> 24 >= 0x80)
            {
                if (x < minx) minx = x;
                if (x > maxx) maxx = x;
                if (y < miny) miny = y;
                if (y > maxy) maxy = y;
            }
    readback->Unmap();
    if (maxx < 0) printf("  %-34s hr %#lx: nothing\n", name, hr);
    else printf("  %-34s hr %#lx: px %d,%d-%d,%d\n", name, hr, minx, miny, maxx + 1, maxy + 1);
}

int main(void)
{
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    D2D1_BITMAP_PROPERTIES1 props = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
    static UINT32 opaque[16 * 16], corner[16 * 16];
    ID2D1Bitmap1 *bmp96, *bmp144, *brushbmp;
    ID2D1SolidColorBrush *red;
    ID2D1BitmapBrush *bbrush;
    IDWriteFactory *dwrite;
    IDWriteTextFormat *format;
    ID2D1Layer *layer;
    ID3D11Device *d3d;
    IDXGIDevice *dxgi;
    ID2D1Factory1 *factory;
    ID2D1Device *device;
    float dx, dy;
    int mode, x, y;
    HRESULT hr;

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 1,
                           D3D11_SDK_VERSION, &d3d, NULL, NULL);
    if (FAILED(hr)) { printf("d3d %#lx\n", hr); return 1; }
    d3d->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi);
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), NULL, (void **)&factory);
    factory->CreateDevice(dxgi, &device);
    device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &ctx);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&dwrite);
    dwrite->CreateTextFormat(L"Arial", NULL, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                             DWRITE_FONT_STRETCH_NORMAL, 40.0f, L"", &format);

    props.dpiX = props.dpiY = 144.0f;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
    ctx->CreateBitmap(D2D1::SizeU(128, 128), NULL, 0, &props, &target);
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    ctx->CreateBitmap(D2D1::SizeU(128, 128), NULL, 0, &props, &readback);
    for (y = 0; y < 16; y++)
        for (x = 0; x < 16; x++)
        {
            opaque[y * 16 + x] = 0xffff0000;
            corner[y * 16 + x] = x < 8 && y < 8 ? 0xffff0000 : 0;
        }
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_NONE;
    ctx->CreateBitmap(D2D1::SizeU(16, 16), opaque, 16 * 4, &props, &bmp144);
    props.dpiX = props.dpiY = 96.0f;
    ctx->CreateBitmap(D2D1::SizeU(16, 16), opaque, 16 * 4, &props, &bmp96);
    ctx->CreateBitmap(D2D1::SizeU(16, 16), corner, 16 * 4, &props, &brushbmp);
    ctx->SetTarget(target);
    ctx->SetDpi(144.0f, 144.0f);
    ctx->GetDpi(&dx, &dy);
    printf("context dpi %g,%g\n", dx, dy);
    ctx->CreateSolidColorBrush(D2D1::ColorF(1, 0, 0, 1), &red);
    ctx->CreateBitmapBrush(brushbmp, &bbrush);
    ctx->CreateLayer(NULL, &layer);

    for (mode = 0; mode < 2; mode++)
    {
        D2D1_RECT_F all = {0, 0, 128, 128};

        ctx->SetUnitMode(mode ? D2D1_UNIT_MODE_PIXELS : D2D1_UNIT_MODE_DIPS);
        printf("unit mode %s\n", mode ? "pixels" : "dips");
#define CASE(name, ...) do { ctx->BeginDraw(); ctx->Clear(D2D1::ColorF(0, 0, 0, 0)); __VA_ARGS__; hr = ctx->EndDraw(); \
            box(name, hr); } while (0)
        CASE("fill rect 10,10-20,20", ctx->FillRectangle(D2D1::RectF(10, 10, 20, 20), red));
        CASE("line 10,30-50,30 width 4", ctx->DrawLine(D2D1::Point2F(10, 30), D2D1::Point2F(50, 30), red, 4.0f));
        CASE("draw bitmap 96 dpi, no dst", ctx->DrawBitmap(bmp96));
        CASE("draw bitmap 144 dpi, no dst", ctx->DrawBitmap(bmp144));
        CASE("draw bitmap 96 dpi, dst 10,10-20,20", ctx->DrawBitmap(bmp96, D2D1::RectF(10, 10, 20, 20)));
        CASE("draw bitmap 96 dpi, src 0,0-8,8", { D2D1_RECT_F src = {0, 0, 8, 8};
             ctx->DrawBitmap(bmp96, (const D2D1_RECT_F *)NULL, 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, &src,
                             (const D2D1_MATRIX_4X4_F *)NULL); });
        CASE("draw image bitmap 96 dpi at 10,10",
             ctx->DrawImage(bmp96, D2D1::Point2F(10, 10), D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR));
        CASE("bitmap brush fill (8x8 corner)", ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), bbrush));
        CASE("clip 10,10-20,20 then fill", { ctx->PushAxisAlignedClip(D2D1::RectF(10, 10, 20, 20),
             D2D1_ANTIALIAS_MODE_ALIASED); ctx->FillRectangle(all, red); ctx->PopAxisAlignedClip(); });
        CASE("layer bounds 10,10-20,20 then fill", { ctx->PushLayer(D2D1::LayerParameters(D2D1::RectF(10, 10, 20, 20)),
             layer); ctx->FillRectangle(all, red); ctx->PopLayer(); });
        CASE("text H 40 natural", ctx->DrawText(L"H", 1, format, D2D1::RectF(0, 0, 128, 128), red));
        CASE("text H 40 gdi classic", ctx->DrawText(L"H", 1, format, D2D1::RectF(0, 0, 128, 128), red,
             D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_GDI_CLASSIC));
#undef CASE
    }
    return 0;
}
