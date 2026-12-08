/*
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
 * version. SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Black-box probe: what ID2D1DeviceContext::DrawImage draws for the built-in 2D affine transform, Shadow and Gaussian
 * blur effects (WARP device). A 32x32 input with an opaque white 16x16 square at (8,8); each case is drawn into a
 * cleared 128x128 target at an offset and one row and one column through the result are printed as premultiplied BGRA,
 * with the effect's local bounds. Case 5 is the d2d1 Wine test's case (shadow and blur of a red square on a 64x64
 * target, row 32). Case 6 is DPI: a 144-DPI target with 96- and 144-DPI inputs. usage: d2d-effects-probe [case]
 */
#include <windows.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <stdio.h>
#include <stdlib.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dxguid.lib")

static ID2D1DeviceContext *ctx;
static ID2D1Bitmap1 *target, *readback, *input;

static void dump(const char *name, ID2D1Image *image, D2D1_POINT_2F offset, const D2D1_RECT_F *rect)
{
    D2D1_RECT_F bounds;
    D2D1_MAPPED_RECT map;
    D2D1_POINT_2U origin = {0, 0};
    D2D1_RECT_U all = {0, 0, 128, 128};
    int x, y;
    HRESULT hr;

    ctx->GetImageLocalBounds(image, &bounds);
    ctx->SetTarget(target);
    ctx->BeginDraw();
    ctx->Clear(D2D1::ColorF(0, 0, 0, 0));
    ctx->DrawImage(image, &offset, rect, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
    hr = ctx->EndDraw();
    readback->CopyFromBitmap(&origin, target, &all);
    readback->Map(D2D1_MAP_OPTIONS_READ, &map);
    printf("== %s hr %#lx bounds %g,%g-%g,%g offset %g,%g\n", name, hr, bounds.left, bounds.top, bounds.right,
           bounds.bottom, offset.x, offset.y);
    for (y = 0; y < 128; y++)
    {
        int first = -1, last = -1;
        for (x = 0; x < 128; x++)
            if (((UINT32 *)(map.bits + y * map.pitch))[x]) { if (first < 0) first = x; last = x; }
        if (first >= 0) printf("row %3d: %d..%d\n", y, first, last);
    }
    /* the middle row and column of the square, as drawn at the offset */
    y = (int)offset.y + 16 - (rect ? (int)rect->top : 0);
    printf("row %d:", y);
    for (x = 0; x < 128; x++)
    {
        UINT32 p = ((UINT32 *)(map.bits + y * map.pitch))[x];
        if (p) printf(" %d:%08x", x, p);
    }
    printf("\n");
    readback->Unmap();
}

int main(int argc, char **argv)
{
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    D2D1_BITMAP_PROPERTIES1 props = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
    ID3D11Device *d3d;
    IDXGIDevice *dxgi;
    ID2D1Factory1 *factory;
    ID2D1Device *device;
    ID2D1Effect *effect, *effect2;
    ID2D1Image *out;
    static UINT32 pixels[32 * 32];
    int x, y, which = argc > 1 ? atoi(argv[1]) : 0;
    HRESULT hr;

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 1,
                           D3D11_SDK_VERSION, &d3d, NULL, NULL);
    if (FAILED(hr)) { printf("d3d %#lx\n", hr); return 1; }
    d3d->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi);
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), NULL, (void **)&factory);
    factory->CreateDevice(dxgi, &device);
    device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &ctx);
    ctx->SetUnitMode(D2D1_UNIT_MODE_PIXELS);

    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
    ctx->CreateBitmap(D2D1::SizeU(128, 128), NULL, 0, &props, &target);
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    ctx->CreateBitmap(D2D1::SizeU(128, 128), NULL, 0, &props, &readback);
    for (y = 8; y < 24; y++) for (x = 8; x < 24; x++) pixels[y * 32 + x] = 0xffffffff;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_NONE;
    ctx->CreateBitmap(D2D1::SizeU(32, 32), pixels, 32 * 4, &props, &input);

    if (!which || which == 1)
    {
        ctx->CreateEffect(CLSID_D2D1Shadow, &effect);
        effect->SetInput(0, input);
        effect->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 2.0f);
        effect->GetOutput(&out);
        dump("shadow sd 2 black", out, D2D1::Point2F(40, 40), NULL);
        effect->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(1.0f, 0.0f, 0.0f, 0.5f));
        dump("shadow sd 2 red 0.5", out, D2D1::Point2F(40, 40), NULL);
        effect->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 17.0f / 3.0f);
        effect->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0.0f, 0.0f, 0.0f, 0.137255f));
        D2D1_RECT_F r = {-17, -17, 49, 49};
        dump("shadow sd 5.667 notepad", out, D2D1::Point2F(30, 38), &r);
        out->Release();
        effect->Release();
    }
    if (!which || which == 2)
    {
        ctx->CreateEffect(CLSID_D2D1GaussianBlur, &effect);
        effect->SetInput(0, input);
        effect->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 3.0f);
        effect->GetOutput(&out);
        dump("blur sd 3 soft", out, D2D1::Point2F(40, 40), NULL);
        effect->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
        dump("blur sd 3 hard", out, D2D1::Point2F(40, 40), NULL);
        out->Release();
        effect->Release();
    }
    if (!which || which == 3)
    {
        D2D1_MATRIX_3X2_F m = D2D1::Matrix3x2F(2.0f, 0.0f, 0.0f, 1.0f, 0.5f, 0.0f);
        ctx->CreateEffect(CLSID_D2D12DAffineTransform, &effect);
        effect->SetInput(0, input);
        effect->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, m);
        effect->GetOutput(&out);
        dump("affine x2 +0.5 linear soft", out, D2D1::Point2F(40, 40), NULL);
        effect->SetValue(D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE, D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        dump("affine x2 +0.5 nearest soft", out, D2D1::Point2F(40, 40), NULL);
        out->Release();
        effect->Release();
    }
    if (!which || which == 4)
    {
        /* Notepad's chain: identity affine, shadow, identity affine */
        ctx->CreateEffect(CLSID_D2D12DAffineTransform, &effect);
        effect->SetInput(0, input);
        ctx->CreateEffect(CLSID_D2D1Shadow, &effect2);
        effect->GetOutput(&out);
        effect2->SetInputEffect(0, effect);
        effect2->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, 17.0f / 3.0f);
        effect2->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0.0f, 0.0f, 0.0f, 0.137255f));
        out->Release();
        effect2->GetOutput(&out);
        dump("chain affine shadow", out, D2D1::Point2F(40, 40), NULL);
        out->Release();
        effect2->Release();
        effect->Release();
    }
    if (!which || which == 5)
    {
        /* the d2d1 Wine test's case: a 64x64 input with an opaque red 16x16 square at (24,24), drawn on a cleared
         * 64x64 target; row 32 as runs of equal pixels */
        static UINT32 square[64 * 64];
        static const struct { BOOL shadow; float sd; D2D_VECTOR_4F colour; float dx; BOOL hard; const char *name; } cases[] =
        {
            {TRUE,  0.0f, {0, 0, 0, 1},    0, FALSE, "shadow sd 0 black"},
            {TRUE,  0.0f, {0, 0, 1, 0.5f}, 4, FALSE, "shadow sd 0 blue 0.5 offset 4"},
            {TRUE,  2.0f, {0, 0, 0, 1},    0, FALSE, "shadow sd 2 black"},
            {FALSE, 0.0f, {0},             0, FALSE, "blur sd 0"},
            {FALSE, 2.0f, {0},             0, FALSE, "blur sd 2 soft"},
            {FALSE, 2.0f, {0},             0, TRUE,  "blur sd 2 hard"},
        };
        D2D1_MAPPED_RECT map;
        D2D1_POINT_2U origin = {0, 0};
        D2D1_RECT_U all = {0, 0, 64, 64};
        D2D1_RECT_F bounds;
        ID2D1Bitmap1 *source, *target64, *readback64;
        unsigned int i;

        for (y = 24; y < 40; y++) for (x = 24; x < 40; x++) square[y * 64 + x] = 0xffff0000;
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_NONE;
        ctx->CreateBitmap(D2D1::SizeU(64, 64), square, 64 * 4, &props, &source);
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
        ctx->CreateBitmap(D2D1::SizeU(64, 64), NULL, 0, &props, &target64);
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
        ctx->CreateBitmap(D2D1::SizeU(64, 64), NULL, 0, &props, &readback64);
        for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        {
            UINT32 prev = 0, p;
            int start = 0;

            if (cases[i].shadow)
            {
                ctx->CreateEffect(CLSID_D2D1Shadow, &effect);
                effect->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, cases[i].sd);
                effect->SetValue(D2D1_SHADOW_PROP_COLOR, cases[i].colour);
            }
            else
            {
                ctx->CreateEffect(CLSID_D2D1GaussianBlur, &effect);
                effect->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, cases[i].sd);
                effect->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, cases[i].hard ? D2D1_BORDER_MODE_HARD : D2D1_BORDER_MODE_SOFT);
            }
            effect->SetInput(0, source);
            effect->GetOutput(&out);
            ctx->GetImageLocalBounds(out, &bounds);
            ctx->SetTarget(target64);
            ctx->BeginDraw();
            ctx->Clear(D2D1::ColorF(0, 0, 0, 0));
            ctx->DrawImage(out, D2D1::Point2F(cases[i].dx, 0));
            hr = ctx->EndDraw();
            readback64->CopyFromBitmap(&origin, target64, &all);
            readback64->Map(D2D1_MAP_OPTIONS_READ, &map);
            printf("== %s hr %#lx bounds %g,%g-%g,%g row 32:", cases[i].name, hr, bounds.left, bounds.top,
                   bounds.right, bounds.bottom);
            for (x = 0; x <= 64; x++)
            {
                p = x < 64 ? ((UINT32 *)(map.bits + 32 * map.pitch))[x] : ~prev;
                if (x && p != prev)
                {
                    printf(" %d..%d:%08x", start, x - 1, prev);
                    start = x;
                }
                prev = p;
            }
            printf("\n");
            readback64->Unmap();
            out->Release();
            effect->Release();
        }
        readback64->Release();
        target64->Release();
        source->Release();
    }
    if (!which || which == 6)
    {
        /* DPI: a 144-DPI target in DIPS unit mode; the 32x32 input (square at 8..24) at 96 and at 144 DPI, through an
         * affine with a translation of 8 (nearest), a shadow (sd 0) and directly; drawn at offset 10,10. Prints the
         * local bounds (DIPs) and the box of drawn target pixels. */
        static const float input_dpi[] = {96.0f, 144.0f};
        D2D1_BITMAP_PROPERTIES1 p144 = props;
        D2D1_MAPPED_RECT map;
        D2D1_POINT_2U origin = {0, 0};
        D2D1_RECT_U all = {0, 0, 128, 128};
        D2D1_RECT_F bounds;
        ID2D1Bitmap1 *target144, *source;
        unsigned int i, k, mode;
        float dx, dy;

        p144.dpiX = p144.dpiY = 144.0f;
        p144.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
        ctx->CreateBitmap(D2D1::SizeU(128, 128), NULL, 0, &p144, &target144);
        ctx->SetTarget(target144);
        ctx->SetDpi(144.0f, 144.0f);
        ctx->GetDpi(&dx, &dy);
        printf("context dpi %g,%g\n", dx, dy);
        for (mode = 0; mode < 2; mode++)
        for (i = 0; i < 2; i++)
        {
            ctx->SetUnitMode(mode ? D2D1_UNIT_MODE_PIXELS : D2D1_UNIT_MODE_DIPS);
            if (!i) printf("unit mode %s\n", mode ? "pixels" : "dips");
            D2D1_BITMAP_PROPERTIES1 pin = props;

            pin.dpiX = pin.dpiY = input_dpi[i];
            pin.bitmapOptions = D2D1_BITMAP_OPTIONS_NONE;
            ctx->CreateBitmap(D2D1::SizeU(32, 32), pixels, 32 * 4, &pin, &source);
            for (k = 0; k < 4; k++)
            {
                const char *name = k == 0 ? "affine +8,0" : k == 1 ? "shadow sd 0" : k == 3 ? "shadow sd 4" : "bitmap";
                ID2D1Image *image;
                int minx = 999, miny = 999, maxx = -1, maxy = -1;

                effect = NULL;
                if (k == 0)
                {
                    ctx->CreateEffect(CLSID_D2D12DAffineTransform, &effect);
                    effect->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX,
                                     D2D1::Matrix3x2F(1.0f, 0.0f, 0.0f, 1.0f, 8.0f, 0.0f));
                    effect->SetValue(D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE,
                                     D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
                }
                else if (k == 1 || k == 3)
                {
                    ctx->CreateEffect(CLSID_D2D1Shadow, &effect);
                    effect->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, k == 3 ? 4.0f : 0.0f);
                }
                if (effect)
                {
                    effect->SetInput(0, source);
                    effect->GetOutput(&image);
                }
                else source->QueryInterface(__uuidof(ID2D1Image), (void **)&image);
                hr = ctx->GetImageLocalBounds(image, &bounds);
                ctx->BeginDraw();
                ctx->Clear(D2D1::ColorF(0, 0, 0, 0));
                ctx->DrawImage(image, D2D1::Point2F(10.0f, 10.0f), D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
                ctx->EndDraw();
                readback->CopyFromBitmap(&origin, target144, &all);
                readback->Map(D2D1_MAP_OPTIONS_READ, &map);
                for (y = 0; y < 128; y++)
                    for (x = 0; x < 128; x++)
                        if (((UINT32 *)(map.bits + y * map.pitch))[x])
                        {
                            if (x < minx) minx = x;
                            if (x > maxx) maxx = x;
                            if (y < miny) miny = y;
                            if (y > maxy) maxy = y;
                        }
                readback->Unmap();
                printf("== input %g dpi %s: bounds hr %#lx %g,%g-%g,%g drawn px %d,%d-%d,%d\n", input_dpi[i], name,
                       hr, bounds.left, bounds.top, bounds.right, bounds.bottom, minx, miny, maxx + 1, maxy + 1);
                image->Release();
                if (effect) effect->Release();
            }
            source->Release();
        }
        target144->Release();
    }
    return 0;
}
