/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Wine only; on Windows the opening device does not see these updates at all, see d3d11-share-probe.cpp): does a
 * compositor that draws each changed region once, from a texture shared through an NT handle, keep a stale or empty region
 * when it draws before the owner's update has been published?
 *
 * Two threads, two Direct3D 11 devices, as in Notepad of the Windows App SDK:
 * - "UI" (device A) owns a 704x576 B8G8R8A8 atlas shared through an NT handle. For each region i (32x12, laid out like text
 *   runs) it does d3d11 private slot 6 (rect), Direct2D Clear and fill colour i, slot 7 (Wine publishes the atlas there), and
 *   tells the compositor that region i is ready ("commit").
 * - "compositor" (device B) opened the atlas. For each commit it draws region i once, with Direct2D DrawBitmap from a bitmap of the
 *   opened atlas into its own 704x576 target (a draw that samples the atlas, as the compositor's sprite pass does), and never
 *   redraws it.
 * At the end the target is read back: a region that does not show its colour was drawn from an atlas that did not have it yet.
 *
 * Orders: "after"  - commit after slot 7 returns (what XAML is expected to do);
 *         "before" - commit right after the Direct2D EndDraw, before slot 7 (the suspected order);
 *         "inside" - commit from a second thread while slot 7 runs (the publish window itself).
 * Usage: d3d11-publish-window-probe [order] [regions]   (default: all three orders, 200 regions)
 * Build (mingw): x86_64-w64-mingw32-g++ -O2 -static -o d3d11-publish-window-probe.exe d3d11-publish-window-probe.cpp -ld3d11
 *                -ld2d1 -ldxgi -ldxguid -luuid
 */
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const GUID iid_private = {0x26c5dc23, 0xe49c, 0x4b0a, {0x8f, 0x79, 0xe7, 0xb1, 0xac, 0x80, 0x4d, 0x32}};
typedef HRESULT (STDMETHODCALLTYPE *slot6_fn)(void *, void *, const RECT *, void *);
typedef HRESULT (STDMETHODCALLTYPE *slot7_fn)(void *, void *, void *, void *);

enum order { ORDER_AFTER, ORDER_BEFORE, ORDER_INSIDE };

static int regions;
static RECT *rects;
static DWORD *colours;
static HANDLE commit_sem, done_event, slot7_start;
static volatile LONG committed;          /* regions committed so far */
static HANDLE shared_handle;
static enum order order;
static volatile LONG inside_index = -1;  /* ORDER_INSIDE: the region whose slot 7 is running */

static HRESULT make_device(ID3D11Device **dev, ID3D11DeviceContext **ctx)
{
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, dev, NULL, ctx);
    if (FAILED(hr)) hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, dev, NULL, ctx);
    return hr;
}

static ID2D1DeviceContext *make_d2d(ID3D11Device *d3d)
{
    ID2D1DeviceContext *dc = NULL;
    ID2D1Factory1 *factory;
    IDXGIDevice *dxgi;
    ID2D1Device *d2d;

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), NULL, (void **)&factory);
    d3d->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi);
    factory->CreateDevice(dxgi, &d2d);
    d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc);
    d2d->Release();
    dxgi->Release();
    factory->Release();
    return dc;
}

static void commit(void)
{
    InterlockedIncrement(&committed);
    ReleaseSemaphore(commit_sem, 1, NULL);
}

/* ORDER_INSIDE: commits each region as soon as the UI thread enters its slot 7 */
static DWORD WINAPI inside_thread(void *arg)
{
    for (int i = 0; i < regions; i++)
    {
        WaitForSingleObject(slot7_start, INFINITE);
        commit();
    }
    return 0;
}

static DWORD WINAPI compositor_thread(void *arg)
{
    D2D1_BITMAP_PROPERTIES1 src_props = {}, dst_props = {};
    D3D11_TEXTURE2D_DESC desc = {};
    ID3D11Texture2D *opened, *target;
    ID2D1Bitmap1 *src_bitmap, *dst_bitmap;
    IDXGISurface *src_surface, *dst_surface;
    ID3D11DeviceContext *ctx;
    ID2D1DeviceContext *dc;
    ID3D11Device1 *dev1;
    ID3D11Device *dev;

    make_device(&dev, &ctx);
    dev->QueryInterface(__uuidof(ID3D11Device1), (void **)&dev1);
    dev1->OpenSharedResource1(shared_handle, __uuidof(ID3D11Texture2D), (void **)&opened);
    desc.Width = 704; desc.Height = 576; desc.MipLevels = 1; desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    dev->CreateTexture2D(&desc, NULL, &target);

    dc = make_d2d(dev);
    opened->QueryInterface(__uuidof(IDXGISurface), (void **)&src_surface);
    target->QueryInterface(__uuidof(IDXGISurface), (void **)&dst_surface);
    src_props.pixelFormat.format = dst_props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    src_props.pixelFormat.alphaMode = dst_props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    src_props.dpiX = src_props.dpiY = dst_props.dpiX = dst_props.dpiY = 96.0f;
    src_props.bitmapOptions = D2D1_BITMAP_OPTIONS_NONE;
    dst_props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    dc->CreateBitmapFromDxgiSurface(src_surface, &src_props, &src_bitmap);
    dc->CreateBitmapFromDxgiSurface(dst_surface, &dst_props, &dst_bitmap);

    dc->SetTarget(dst_bitmap);
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc->EndDraw();

    for (int i = 0; i < regions; i++)
    {
        D2D1_RECT_F r;

        WaitForSingleObject(commit_sem, INFINITE);
        r = D2D1::RectF((float)rects[i].left, (float)rects[i].top, (float)rects[i].right, (float)rects[i].bottom);
        dc->BeginDraw();
        dc->DrawBitmap(src_bitmap, &r, 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, &r);
        dc->EndDraw();
    }
    dc->SetTarget(NULL);

    /* the target once all regions have been drawn */
    {
        D3D11_MAPPED_SUBRESOURCE map;
        ID3D11Texture2D *staging;
        int wrong = 0, empty = 0;

        desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        dev->CreateTexture2D(&desc, NULL, &staging);
        ctx->CopyResource(staging, target);
        ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map);
        for (int i = 0; i < regions; i++)
        {
            DWORD c = *(DWORD *)((char *)map.pData + (rects[i].top + 6) * map.RowPitch + (rects[i].left + 16) * 4);
            if (c != colours[i])
            {
                if (!c) empty++;
                if (wrong < 8) printf("  region %d: target %08lx, drawn %08lx\n", i, c, colours[i]);
                wrong++;
            }
        }
        ctx->Unmap(staging, 0);
        printf("  regions wrong in the compositor's target: %d of %d (%d empty)\n", wrong, regions, empty);
        staging->Release();
    }
    SetEvent(done_event);
    return 0;
}

static void run(enum order o)
{
    static const char *names[] = {"after (commit after slot 7)", "before (commit before slot 7)", "inside (commit while slot 7 runs)"};
    D2D1_BITMAP_PROPERTIES1 props = {};
    D3D11_TEXTURE2D_DESC desc = {};
    ID2D1SolidColorBrush *brush;
    ID3D11DeviceContext *ctx;
    ID2D1DeviceContext *dc;
    IDXGIResource1 *res;
    IDXGISurface *surface;
    ID2D1Bitmap1 *bitmap;
    ID3D11Texture2D *tex;
    ID3D11Device *dev;
    HANDLE threads[2];
    void *priv;

    order = o;
    committed = 0;
    printf("order %s, %d regions\n", names[o], regions);
    make_device(&dev, &ctx);
    if (FAILED(dev->QueryInterface(iid_private, &priv))) { printf("  no private interface (not Wine with the slot 6/7 change)\n"); return; }
    desc.Width = 704; desc.Height = 576; desc.MipLevels = 1; desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    dev->CreateTexture2D(&desc, NULL, &tex);
    tex->QueryInterface(__uuidof(IDXGIResource1), (void **)&res);
    res->CreateSharedHandle(NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, NULL, &shared_handle);
    res->Release();

    dc = make_d2d(dev);
    tex->QueryInterface(__uuidof(IDXGISurface), (void **)&surface);
    props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    props.dpiX = props.dpiY = 96.0f;
    props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    dc->CreateBitmapFromDxgiSurface(surface, &props, &bitmap);
    dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &brush);
    /* an empty, published atlas to start from */
    dc->SetTarget(bitmap);
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc->EndDraw();
    dc->SetTarget(NULL);
    ctx->Flush();

    commit_sem = CreateSemaphoreW(NULL, 0, regions, NULL);
    slot7_start = CreateEventW(NULL, FALSE, FALSE, NULL);
    done_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    threads[0] = CreateThread(NULL, 0, compositor_thread, NULL, 0, NULL);
    threads[1] = o == ORDER_INSIDE ? CreateThread(NULL, 0, inside_thread, NULL, 0, NULL) : NULL;

    for (int i = 0; i < regions; i++)
    {
        const RECT *r = &rects[i];
        DWORD c = colours[i];

        ((slot6_fn)(*(void ***)priv)[6])(priv, tex, r, NULL);
        dc->SetTarget(bitmap);
        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(0, 0, 0, 0));
        brush->SetColor(D2D1::ColorF(((c >> 16) & 0xff) / 255.0f, ((c >> 8) & 0xff) / 255.0f, (c & 0xff) / 255.0f, 1.0f));
        dc->FillRectangle(D2D1::RectF((float)r->left, (float)r->top, (float)r->right, (float)r->bottom), brush);
        dc->EndDraw();
        dc->SetTarget(NULL);
        if (o == ORDER_BEFORE) commit();
        if (o == ORDER_INSIDE) SetEvent(slot7_start);
        ((slot7_fn)(*(void ***)priv)[7])(priv, tex, NULL, NULL);
        if (o == ORDER_AFTER) commit();
    }
    WaitForSingleObject(done_event, 60000);
    WaitForMultipleObjects(threads[1] ? 2 : 1, threads, TRUE, 60000);
    CloseHandle(threads[0]);
    if (threads[1]) CloseHandle(threads[1]);
    CloseHandle(commit_sem);
    CloseHandle(slot7_start);
    CloseHandle(done_event);
    CloseHandle(shared_handle);
    brush->Release();
    bitmap->Release();
    surface->Release();
    dc->Release();
    tex->Release();
    ctx->Release();
    dev->Release();
}

int main(int argc, char **argv)
{
    const char *which = argc > 1 ? argv[1] : "all";

    setvbuf(stdout, NULL, _IONBF, 0);
    regions = argc > 2 ? atoi(argv[2]) : 200;
    if (regions > 860) regions = 860;   /* 20 per row, 43 rows of 13 pixels fit in 576 */
    rects = (RECT *)calloc(regions, sizeof(*rects));
    colours = (DWORD *)calloc(regions, sizeof(*colours));
    for (int i = 0; i < regions; i++)
    {
        RECT r = {(i % 20) * 34, (i / 20) * 13, (i % 20) * 34 + 32, (i / 20) * 13 + 12};
        rects[i] = r;
        colours[i] = 0xff000000 | (40 + (i * 37) % 200) << 16 | (40 + (i * 91) % 200) << 8 | (40 + (i * 53) % 200);
    }
    if (!strcmp(which, "all") || !strcmp(which, "after")) run(ORDER_AFTER);
    if (!strcmp(which, "all") || !strcmp(which, "before")) run(ORDER_BEFORE);
    if (!strcmp(which, "all") || !strcmp(which, "inside")) run(ORDER_INSIDE);
    return 0;
}
