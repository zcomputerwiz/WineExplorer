/*
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
 * version. SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Black-box probe: what ID2D1DeviceContext draws for layers (PushLayer/PopLayer with a geometric mask, content bounds,
 * opacity, a target change while a layer is pushed, an unpopped layer at EndDraw) and for the primitive blend modes
 * (WARP device, 64x64 B8G8R8A8 premultiplied targets); layers on a target that ignores alpha (6), clips and layers
 * nested (7), DrawImage of a shadow effect (8). Each case prints the runs of equal pixels on a row.
 * usage: d2d-layers-probe [case]
 */
#include <windows.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <stdio.h>
#include <stdlib.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dxguid.lib")

static ID2D1Factory1 *factory;
static ID2D1DeviceContext *ctx;
static ID2D1Bitmap1 *target_a, *target_b, *readback, *readback_ignore;
static ID2D1SolidColorBrush *red, *green;

static void row(const char *name, ID2D1Bitmap1 *bitmap, HRESULT hr, int y)
{
    D2D1_MAPPED_RECT map;
    D2D1_POINT_2U origin = {0, 0};
    D2D1_RECT_U all = {0, 0, 64, 64};
    UINT32 prev = 0, p;
    int x, start = 0;
    ID2D1Bitmap1 *readback = bitmap->GetPixelFormat().alphaMode == D2D1_ALPHA_MODE_IGNORE ? readback_ignore : ::readback;

    readback->CopyFromBitmap(&origin, bitmap, &all);
    readback->Map(D2D1_MAP_OPTIONS_READ, &map);
    printf("== %s hr %#lx row %d:", name, hr, y);
    for (x = 0; x <= 64; x++)
    {
        p = x < 64 ? ((UINT32 *)(map.bits + y * map.pitch))[x] : ~prev;
        if (x && p != prev)
        {
            printf(" %d..%d:%08x", start, x - 1, prev);
            start = x;
        }
        prev = p;
    }
    printf("\n");
    readback->Unmap();
}

static ID2D1Geometry *square(float l, float t, float r, float b)
{
    ID2D1RectangleGeometry *g;
    factory->CreateRectangleGeometry(D2D1::RectF(l, t, r, b), &g);
    return g;
}

static void begin(ID2D1Bitmap1 *target, D2D1_COLOR_F clear)
{
    ctx->SetTarget(target);
    ctx->BeginDraw();
    ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    ctx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    ctx->Clear(clear);
}

int main(int argc, char **argv)
{
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    D2D1_BITMAP_PROPERTIES1 props = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
    D2D1_COLOR_F none = {0, 0, 0, 0}, blue = {0, 0, 1, 1};
    D2D1_LAYER_PARAMETERS1 lp;
    ID3D11Device *d3d;
    IDXGIDevice *dxgi;
    ID2D1Device *device;
    ID2D1Geometry *mask;
    int which = argc > 1 ? atoi(argv[1]) : 0;
    HRESULT hr;

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 1,
                           D3D11_SDK_VERSION, &d3d, NULL, NULL);
    if (FAILED(hr)) { printf("d3d %#lx\n", hr); return 1; }
    d3d->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi);
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), NULL, (void **)&factory);
    factory->CreateDevice(dxgi, &device);
    device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &ctx);
    ctx->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);

    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
    ctx->CreateBitmap(D2D1::SizeU(64, 64), NULL, 0, &props, &target_a);
    ctx->CreateBitmap(D2D1::SizeU(64, 64), NULL, 0, &props, &target_b);
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    ctx->CreateBitmap(D2D1::SizeU(64, 64), NULL, 0, &props, &readback);
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_IGNORE;
    ctx->CreateBitmap(D2D1::SizeU(64, 64), NULL, 0, &props, &readback_ignore);
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    ctx->CreateSolidColorBrush(D2D1::ColorF(1, 0, 0, 1), &red);
    ctx->CreateSolidColorBrush(D2D1::ColorF(0, 1, 0, 1), &green);

    mask = square(16, 16, 48, 48);
    lp = D2D1::LayerParameters1(D2D1::InfiniteRect(), mask, D2D1_ANTIALIAS_MODE_ALIASED,
                                D2D1::Matrix3x2F::Translation(4, 0), 1.0f, NULL, D2D1_LAYER_OPTIONS1_NONE);

    if (!which || which == 1)
    {
        begin(target_a, blue);
        ctx->PushLayer(lp, NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("mask translated 4, red over blue", target_a, hr, 32);

        begin(target_a, blue);
        ctx->SetTransform(D2D1::Matrix3x2F::Translation(-8, 0));
        ctx->PushLayer(lp, NULL);
        ctx->SetTransform(D2D1::Matrix3x2F::Identity());
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("mask in the push transform (-8), red over blue", target_a, hr, 32);

        lp.opacity = 0.5f;
        begin(target_a, none);
        ctx->PushLayer(lp, NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("mask, opacity 0.5, red over none", target_a, hr, 32);
        lp.opacity = 1.0f;
    }
    if (!which || which == 2)
    {
        D2D1_LAYER_PARAMETERS1 bounds = D2D1::LayerParameters1(D2D1::RectF(8, 8, 24, 24));

        begin(target_a, blue);
        ctx->PushLayer(bounds, NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("content bounds 8-24, red over blue", target_a, hr, 16);

        begin(target_a, blue);
        ctx->PushLayer(lp, NULL);
        ctx->Clear(D2D1::ColorF(0, 1, 0, 1));
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("mask, Clear green inside", target_a, hr, 32);

        begin(target_a, blue);
        ctx->PushLayer(lp, NULL);
        ctx->Clear(none);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("mask, Clear transparent inside", target_a, hr, 32);
    }
    if (!which || which == 3)
    {
        /* the lifted compositor's pattern: a target change while a layer is pushed */
        begin(target_b, none);
        hr = ctx->EndDraw();
        begin(target_a, blue);
        ctx->PushLayer(lp, NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->SetTarget(target_b);
        ctx->FillRectangle(D2D1::RectF(0, 0, 32, 64), green);
        ctx->SetTarget(target_a);
        ctx->FillRectangle(D2D1::RectF(0, 0, 24, 64), green);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("target change in a layer: A", target_a, hr, 32);
        row("target change in a layer: B", target_b, hr, 32);

        begin(target_a, blue);
        ctx->PushLayer(lp, NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->SetTarget(target_b);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("pop with another target set: A", target_a, hr, 32);
        row("pop with another target set: B", target_b, hr, 32);
    }
    if (!which || which == 4)
    {
        begin(target_a, blue);
        ctx->PushLayer(lp, NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        hr = ctx->EndDraw();
        row("unpopped layer", target_a, hr, 32);
        begin(target_a, blue);
        hr = ctx->EndDraw();
        row("next frame", target_a, hr, 32);
        begin(target_a, blue);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("pop without push", target_a, hr, 32);
    }
    if (!which || which == 5)
    {
        static const D2D1_PRIMITIVE_BLEND modes[] = {D2D1_PRIMITIVE_BLEND_SOURCE_OVER, D2D1_PRIMITIVE_BLEND_COPY,
                D2D1_PRIMITIVE_BLEND_MIN, D2D1_PRIMITIVE_BLEND_ADD, D2D1_PRIMITIVE_BLEND_MAX};
        ID2D1SolidColorBrush *half;
        char name[64];
        unsigned int i;

        ctx->CreateSolidColorBrush(D2D1::ColorF(1, 0, 0, 0.5f), &half);
        for (i = 0; i < 5; i++)
        {
            begin(target_a, D2D1::ColorF(0, 0, 1, 0.75f));
            ctx->SetPrimitiveBlend(modes[i]);
            ctx->FillRectangle(D2D1::RectF(16, 16, 48, 48), half);
            hr = ctx->EndDraw();
            sprintf(name, "primitive blend %u, red 0.5 over blue 0.75", modes[i]);
            row(name, target_a, hr, 32);
        }
        begin(target_a, blue);
        ctx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        ctx->PushLayer(lp, NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), half);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("copy, mask layer, red 0.5 over blue", target_a, hr, 32);
        half->Release();
    }
    if (!which || which == 6)
    {
        /* a target that ignores alpha, as window targets do */
        D2D1_BITMAP_PROPERTIES1 ignore = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE}, 96, 96};
        ID2D1Bitmap1 *target_i;

        ignore.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
        hr = ctx->CreateBitmap(D2D1::SizeU(64, 64), NULL, 0, &ignore, &target_i);
        printf("ignore-alpha target %#lx\n", hr);
        begin(target_i, blue);
        ctx->PushLayer(lp, NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("ignore-alpha target, mask, red over blue", target_i, hr, 32);

        lp.opacity = 0.5f;
        begin(target_i, blue);
        ctx->PushLayer(lp, NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("ignore-alpha target, mask, opacity 0.5, red over blue", target_i, hr, 32);
        lp.opacity = 1.0f;

        begin(target_i, blue);
        ctx->PushLayer(D2D1::LayerParameters1(D2D1::RectF(8, 8, 24, 24)), NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("ignore-alpha target, content bounds 8-24", target_i, hr, 16);
        target_i->Release();
    }
    if (!which || which == 7)
    {
        /* clips and layers */
        begin(target_a, blue);
        ctx->PushLayer(lp, NULL);
        ctx->PushAxisAlignedClip(D2D1::RectF(0, 0, 32, 64), D2D1_ANTIALIAS_MODE_ALIASED);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("clip pushed in a layer, layer popped first", target_a, hr, 32);
        begin(target_a, blue);
        hr = ctx->EndDraw();
        row("next frame", target_a, hr, 32);

        begin(target_a, blue);
        ctx->PushLayer(lp, NULL);
        ctx->PushAxisAlignedClip(D2D1::RectF(0, 0, 32, 64), D2D1_ANTIALIAS_MODE_ALIASED);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopAxisAlignedClip();
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("clip pushed and popped in a layer", target_a, hr, 32);

        begin(target_a, blue);
        ctx->PushAxisAlignedClip(D2D1::RectF(0, 0, 32, 64), D2D1_ANTIALIAS_MODE_ALIASED);
        ctx->PushLayer(lp, NULL);
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopLayer();
        ctx->PopAxisAlignedClip();
        hr = ctx->EndDraw();
        row("layer in a clip 0-32", target_a, hr, 32);

        begin(target_a, blue);
        ctx->PushAxisAlignedClip(D2D1::RectF(0, 0, 32, 64), D2D1_ANTIALIAS_MODE_ALIASED);
        ctx->PushLayer(lp, NULL);
        ctx->PopAxisAlignedClip();
        ctx->FillRectangle(D2D1::RectF(0, 0, 64, 64), red);
        ctx->PopLayer();
        hr = ctx->EndDraw();
        row("clip popped inside the layer it encloses", target_a, hr, 32);
    }
    if (!which || which == 8)
    {
        /* DrawImage of a shadow effect: a 16x16 opaque red square at 24-40 */
        D2D1_BITMAP_PROPERTIES1 src_props = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
        static UINT32 pixels[64 * 64];
        ID2D1Bitmap1 *source;
        ID2D1Effect *shadow;
        int x, y;

        for (y = 24; y < 40; y++)
            for (x = 24; x < 40; x++)
                pixels[y * 64 + x] = 0xffff0000;
        hr = ctx->CreateBitmap(D2D1::SizeU(64, 64), pixels, 64 * 4, &src_props, &source);
        printf("source %#lx\n", hr);
        hr = ctx->CreateEffect(CLSID_D2D1Shadow, &shadow);
        printf("shadow %#lx\n", hr);
        shadow->SetInput(0, source);

        shadow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 0.0f);
        begin(target_a, none);
        ctx->DrawImage(shadow);
        hr = ctx->EndDraw();
        row("shadow, deviation 0, black", target_a, hr, 32);

        shadow->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0, 0, 1, 0.5f));
        begin(target_a, none);
        ctx->DrawImage(shadow, D2D1::Point2F(4, 0));
        hr = ctx->EndDraw();
        row("shadow, deviation 0, blue 0.5, offset 4", target_a, hr, 32);

        shadow->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0, 0, 0, 1));
        shadow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 2.0f);
        begin(target_a, none);
        ctx->DrawImage(shadow);
        hr = ctx->EndDraw();
        row("shadow, deviation 2, black", target_a, hr, 32);
        shadow->Release();
        source->Release();
    }
    return 0;
}
