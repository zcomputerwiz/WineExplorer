/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Black-box probe (B187): lock order between DirectComposition's Commit and a thread that holds the Direct3D
 * multithread lock. Thread A enters ID3D11Multithread, waits until thread B is inside Commit, then calls
 * BeginDraw/EndDraw on a composition surface ("surface") or Present on a composition swap chain ("swapchain") that
 * B's tree shows. On Windows both threads finish. A deadlock is reported after 10 seconds and the process exits
 * without cleaning up.
 *
 * Build (mingw): x86_64-w64-mingw32-g++ -O2 -static -o dcomp-lockorder-probe.exe dcomp-lockorder-probe.cpp -ld3d11 -ldxgi -ldcomp -luuid
 * Run: dcomp-lockorder-probe.exe surface|swapchain [rounds]
 */
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <dcomp.h>

static ID3D11Device *d3d;
static ID3D11Multithread *mt;
static IDCompositionDevice *dev;
static IDCompositionVisual *visual;
static IDCompositionSurface *surface;
static IDXGISwapChain1 *swapchain;
static HANDLE held, committing;
static BOOL use_swapchain;

static void draw_surface(void)
{
    ID3D11Texture2D *texture;
    POINT offset;
    HRESULT hr;

    hr = surface->BeginDraw(NULL, __uuidof(ID3D11Texture2D), (void **)&texture, &offset);
    if (SUCCEEDED(hr))
    {
        texture->Release();
        surface->EndDraw();
    }
    else printf("BeginDraw hr %#lx\n", (unsigned long)hr);
}

static DWORD WINAPI app_thread(void *arg)
{
    mt->Enter();
    SetEvent(held);
    /* B is in Commit when it signals; give it time to reach the Direct3D lock */
    WaitForSingleObject(committing, INFINITE);
    Sleep(300);
    if (use_swapchain) swapchain->Present(0, 0);
    else draw_surface();
    mt->Leave();
    return 0;
}

static DWORD WINAPI commit_thread(void *arg)
{
    static float x;
    HRESULT hr;

    WaitForSingleObject(held, INFINITE);
    visual->SetOffsetX(x += 1.0f);
    SetEvent(committing);
    hr = dev->Commit();
    if (FAILED(hr)) printf("Commit hr %#lx\n", (unsigned long)hr);
    return 0;
}

int main(int argc, char **argv)
{
    IDCompositionTarget *target;
    IDXGIDevice *dxgi;
    ID3D11DeviceContext *context;
    unsigned int rounds = argc > 2 ? atoi(argv[2]) : 5, i;
    HWND hwnd;
    HRESULT hr;

    if (argc < 2 || (strcmp(argv[1], "surface") && strcmp(argv[1], "swapchain")))
    {
        printf("usage: %s surface|swapchain [rounds]\n", argv[0]);
        return 2;
    }
    use_swapchain = !strcmp(argv[1], "swapchain");

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
            D3D11_SDK_VERSION, &d3d, NULL, &context);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0,
                D3D11_SDK_VERSION, &d3d, NULL, &context);
    printf("D3D11CreateDevice hr %#lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    hr = context->QueryInterface(__uuidof(ID3D11Multithread), (void **)&mt);
    printf("ID3D11Multithread hr %#lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    mt->SetMultithreadProtected(TRUE);
    d3d->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi);
    hr = DCompositionCreateDevice(dxgi, __uuidof(IDCompositionDevice), (void **)&dev);
    printf("DCompositionCreateDevice hr %#lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;

    hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, L"static", L"lockorder", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
            100, 100, 300, 200, NULL, NULL, NULL, NULL);
    dev->CreateTargetForHwnd(hwnd, TRUE, &target);
    dev->CreateVisual(&visual);
    if (use_swapchain)
    {
        DXGI_SWAP_CHAIN_DESC1 desc = {0};
        IDXGIAdapter *adapter;
        IDXGIFactory2 *factory;

        desc.Width = 64;
        desc.Height = 64;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        dxgi->GetAdapter(&adapter);
        adapter->GetParent(__uuidof(IDXGIFactory2), (void **)&factory);
        hr = factory->CreateSwapChainForComposition(d3d, &desc, NULL, &swapchain);
        printf("CreateSwapChainForComposition hr %#lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        swapchain->Present(0, 0);
        visual->SetContent(swapchain);
    }
    else
    {
        hr = dev->CreateSurface(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
        printf("CreateSurface hr %#lx\n", (unsigned long)hr);
        if (FAILED(hr)) return 1;
        draw_surface();
        visual->SetContent(surface);
    }
    target->SetRoot(visual);
    hr = dev->Commit();
    printf("first Commit hr %#lx\n", (unsigned long)hr);

    held = CreateEventW(NULL, FALSE, FALSE, NULL);
    committing = CreateEventW(NULL, FALSE, FALSE, NULL);
    for (i = 0; i < rounds; ++i)
    {
        HANDLE threads[2];
        DWORD ret;

        threads[0] = CreateThread(NULL, 0, app_thread, NULL, 0, NULL);
        threads[1] = CreateThread(NULL, 0, commit_thread, NULL, 0, NULL);
        ret = WaitForMultipleObjects(2, threads, TRUE, 10000);
        if (ret == WAIT_TIMEOUT)
        {
            printf("%s round %u: DEADLOCK (app thread %s, commit thread %s)\n", argv[1], i,
                    WaitForSingleObject(threads[0], 0) ? "blocked" : "done",
                    WaitForSingleObject(threads[1], 0) ? "blocked" : "done");
            fflush(stdout);
            ExitProcess(3);
        }
        printf("%s round %u: both threads finished\n", argv[1], i);
        CloseHandle(threads[0]);
        CloseHandle(threads[1]);
    }
    printf("%s: no deadlock in %u rounds\n", argv[1], rounds);
    fflush(stdout);
    ExitProcess(0);
}
