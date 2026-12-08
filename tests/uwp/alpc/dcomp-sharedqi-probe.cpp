// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// Black-box probe (Windows host): which objects of dcomp answer QueryInterface for {2775f462-b6c1-4015-b0be-b3e7d6a4976d}, an
// interface the Windows App Runtime asks of a visual opened from a shared visual handle (Notepad's menu backdrop, BNPAD-5). Checks a
// plain visual, a visual and a target opened from a handle of DCompositionCreateSharedVisualHandle (export 1040, opened through slot 29
// of IDCompositionDesktopDevice), the device and a surface; for an answer, whether it is the same object (IUnknown), the reference
// counting, and where the first vtable slots point (vtable data only: module and offset).
#include <windows.h>
#include <stdio.h>
#include <initguid.h>
#include <dxgi.h>
#include <d3d11.h>
#include <dcomp.h>

static const GUID IID_q = {0x2775f462, 0xb6c1, 0x4015, {0xb0, 0xbe, 0xb3, 0xe7, 0xd6, 0xa4, 0x97, 0x6d}};

typedef HRESULT (WINAPI *create_handle_t)(HANDLE *out);
typedef HRESULT (WINAPI *create3_t)(IUnknown *, REFIID, void **);
typedef HRESULT (STDMETHODCALLTYPE *open_t)(void *iface, HANDLE handle, REFIID iid, void **out);

static void where(void *p, char *out, size_t n)
{
    HMODULE m = NULL;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)p, &m) && m)
    {
        const char *b;
        GetModuleFileNameA(m, name, sizeof(name));
        b = strrchr(name, '\\');
        snprintf(out, n, "%s+%lx", b ? b + 1 : name, (unsigned long)((char *)p - (char *)m));
    }
    else snprintf(out, n, "%p", p);
}

static void check(const char *what, IUnknown *obj, int slots)
{
    IUnknown *q = NULL, *unk = NULL, *qunk = NULL;
    HRESULT hr;

    if (!obj) { printf("%s: none\n", what); return; }
    obj->QueryInterface(IID_IUnknown, (void **)&unk);
    hr = obj->QueryInterface(IID_q, (void **)&q);
    printf("%s %p: QI {2775f462}: %08lx %p\n", what, obj, hr, q);
    if (SUCCEEDED(hr) && q)
    {
        q->QueryInterface(IID_IUnknown, (void **)&qunk);
        printf("   same object (IUnknown): %d, same pointer as the object: %d\n", qunk == unk, (void *)q == (void *)obj);
        printf("   refs: AddRef %lu Release %lu\n", q->AddRef(), q->Release());
        for (int i = 0; i < slots; i++)
        {
            char w[300];
            where((*(void ***)q)[i], w, sizeof(w));
            printf("   slot %2d %s\n", i, w);
        }
        if (qunk) qunk->Release();
        q->Release();
    }
    if (unk) unk->Release();
}

int main(void)
{
    HMODULE dcomp = LoadLibraryW(L"dcomp.dll");
    create3_t create3 = (create3_t)GetProcAddress(dcomp, "DCompositionCreateDevice3");
    create_handle_t create_handle = (create_handle_t)GetProcAddress(dcomp, (LPCSTR)1040);
    IDCompositionDesktopDevice *desktop = NULL;
    IDCompositionVisual2 *plain = NULL;
    IUnknown *shared_visual = NULL, *shared_target = NULL;
    IDCompositionSurface *surface = NULL;
    ID3D11Device *d3d = NULL;
    IDXGIDevice *dxgi = NULL;
    HANDLE h = NULL;
    HRESULT hr;

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &d3d, NULL, NULL);
    printf("D3D11CreateDevice: %08lx\n", hr);
    if (SUCCEEDED(hr)) d3d->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgi);
    hr = create3(dxgi, __uuidof(IDCompositionDesktopDevice), (void **)&desktop);
    printf("CreateDevice3: %08lx\n", hr);
    if (FAILED(hr)) return 1;
    desktop->CreateVisual(&plain);
    if (dxgi) desktop->CreateSurface(16, 16, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
    hr = create_handle ? create_handle(&h) : E_NOTIMPL;
    printf("CreateSharedVisualHandle: %08lx %p\n", hr, h);
    if (SUCCEEDED(hr))
    {
        open_t open = (*(open_t **)desktop)[29];
        hr = open(desktop, h, __uuidof(IDCompositionVisual), (void **)&shared_visual);
        printf("open as visual: %08lx\n", hr);
        hr = open(desktop, h, __uuidof(IDCompositionTarget), (void **)&shared_target);
        printf("open as target: %08lx\n", hr);
    }
    check("plain visual", plain, 12);
    check("shared visual", shared_visual, 12);
    check("shared target", shared_target, 12);
    check("device", desktop, 12);
    check("surface", surface, 12);
    if (h) CloseHandle(h);
    return 0;
}
