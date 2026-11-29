/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): two updates to different regions of one DirectComposition surface, committed one after the
 * other, as a compositor updates two fields of a status bar. A region updated by an earlier BeginDraw must keep its pixels when a
 * later BeginDraw updates another region (DirectComposition keeps a surface's content outside the update rectangle). In Notepad
 * under Wine the earlier field sometimes disappears after the later one is drawn; this checks whether plain DirectComposition does
 * the same.
 *
 * A 640x160 window (no activation, top-left of the primary screen at 40,40) gets a target, a visual and a 600x64 surface.
 * Region A is x 20..120, region B x 220..320, both y 16..48 of the surface. Per round: BeginDraw(A), fill colour a, EndDraw,
 * Commit; wait GAP ms; BeginDraw(B), fill colour b, EndDraw, Commit; wait 150 ms; read the screen pixels at the centres of A and
 * B (GetDC(NULL)). Every round uses new colours. Reported: rounds where A or B did not show its colour, per gap.
 * Usage: dcomp-update-probe [rounds per gap]   (default 10; gaps 0, 2, 8, 20, 50 ms)
 * Build (mingw): x86_64-w64-mingw32-g++ -O2 -static -o dcomp-update-probe.exe dcomp-update-probe.cpp -ld3d11 -ld2d1 -ldcomp
 *                -ldxguid -luuid -lgdi32 -luser32
 */
#include <windows.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <stdio.h>
#include <stdlib.h>

static const RECT region_a = {20, 16, 120, 48}, region_b = {220, 16, 320, 48};
static const int win_x = 40, win_y = 40;

static ID2D1DeviceContext *dc;

static HRESULT fill_region(IDCompositionSurface *surface, const RECT *rect, D2D1_COLOR_F colour)
{
    D2D1_BITMAP_PROPERTIES1 props = {};
    ID2D1SolidColorBrush *brush;
    IDXGISurface *dxgi_surface;
    ID2D1Bitmap1 *bitmap;
    POINT offset;
    HRESULT hr;

    if (FAILED(hr = surface->BeginDraw(rect, __uuidof(IDXGISurface), (void **)&dxgi_surface, &offset))) return hr;
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    props.dpiX = props.dpiY = 96.0f;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    if (SUCCEEDED(hr = dc->CreateBitmapFromDxgiSurface(dxgi_surface, &props, &bitmap)))
    {
        dc->SetTarget(bitmap);
        dc->BeginDraw();
        dc->CreateSolidColorBrush(colour, &brush);
        dc->FillRectangle(D2D1::RectF((float)offset.x, (float)offset.y, (float)(offset.x + rect->right - rect->left),
                                      (float)(offset.y + rect->bottom - rect->top)), brush);
        hr = dc->EndDraw();
        dc->SetTarget(NULL);
        brush->Release();
        bitmap->Release();
    }
    dxgi_surface->Release();
    surface->EndDraw();
    return hr;
}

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

/* the screen colour within a tolerance of 8 per channel (colour conversions) */
static BOOL matches(COLORREF c, int r, int g, int b)
{
    return abs((int)GetRValue(c) - r) <= 8 && abs((int)GetGValue(c) - g) <= 8 && abs((int)GetBValue(c) - b) <= 8;
}

int main(int argc, char **argv)
{
    static const int gaps[] = {0, 2, 8, 20, 50};
    int rounds = argc > 1 ? atoi(argv[1]) : 10, total_bad = 0;
    IDCompositionSurface *surface;
    IDCompositionDevice *dcomp;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;
    ID2D1Factory1 *factory;
    ID3D11Device *d3d;
    IDXGIDevice *dxgi;
    ID2D1Device *d2d;
    WNDCLASSW cls = {};
    HWND hwnd;
    HRESULT hr;

    setvbuf(stdout, NULL, _IONBF, 0);
    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.lpszClassName = L"dcomp_update_probe";
    RegisterClassW(&cls);
    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, cls.lpszClassName, L"dcomp update probe",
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

    /* the whole surface white first */
    {
        RECT all = {0, 0, 600, 64};
        hr = fill_region(surface, &all, D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
        printf("initial fill %#lx, commit %#lx\n", hr, dcomp->Commit());
    }
    pump(500);
    printf("white check: A %06lx B %06lx\n", screen_pixel(&region_a), screen_pixel(&region_b));

    for (unsigned int g = 0; g < ARRAYSIZE(gaps); g++)
    {
        int bad_a = 0, bad_b = 0;

        for (int i = 0; i < rounds; i++)
        {
            /* distinct colours per round: A reddish, B bluish */
            int ar = 128 + (i * 37) % 128, ag = (i * 53) % 96, ab = 0;
            int br = 0, bg = (i * 29) % 96, bb = 128 + (i * 41) % 128;
            COLORREF sa, sb;

            fill_region(surface, &region_a, D2D1::ColorF(ar / 255.0f, ag / 255.0f, ab / 255.0f, 1.0f));
            dcomp->Commit();
            if (gaps[g]) pump(gaps[g]);
            fill_region(surface, &region_b, D2D1::ColorF(br / 255.0f, bg / 255.0f, bb / 255.0f, 1.0f));
            dcomp->Commit();
            pump(150);
            sa = screen_pixel(&region_a);
            sb = screen_pixel(&region_b);
            if (!matches(sa, ar, ag, ab)) bad_a++;
            if (!matches(sb, br, bg, bb)) bad_b++;
            if (!matches(sa, ar, ag, ab) || !matches(sb, br, bg, bb))
                printf("  gap %d round %d: A want %02x%02x%02x got %06lx, B want %02x%02x%02x got %06lx\n", gaps[g], i,
                       ar, ag, ab, sa, br, bg, bb, sb);
        }
        printf("gap %2d ms: %d rounds, A lost %d, B lost %d\n", gaps[g], rounds, bad_a, bad_b);
        total_bad += bad_a + bad_b;
    }
    printf("total mismatches %d\n", total_bad);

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
