// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// Black-box probe (Windows host): does IDCompositionVisual::AddVisual hold a reference on the child, and what happens to a child
// whose last reference goes while it has a parent (BNPAD-5: the Windows App Runtime releases the visual opened from a popup's
// backdrop handle right after adding it to its parent). Public API only, plus DCompositionCreateSharedVisualHandle (export 1040)
// opened through slot 29 of IDCompositionDesktopDevice.
// Build: cl /nologo /EHsc dcomp-addvisual-ref-probe.cpp d3d11.lib dcomp.lib
// Windows 11 (2026-12-07): AddVisual, RemoveVisual and RemoveAllVisuals leave the child's count unchanged (1); a parent's last
// Release leaves its children's counts unchanged; c.AddVisual(b) while b has a parent is E_INVALIDARG; b.AddVisual(a) with a the
// parent of b is S_OK; a call on a visual after its last Release faults (no reference is left to the caller).
#include <windows.h>
#include <d3d11.h>
#include <dcomp.h>
#include <stdio.h>

static ULONG refs(IUnknown *u) { u->AddRef(); return u->Release(); }

int main()
{
    ID3D11Device *d3d;
    IDCompositionDesktopDevice *dev;
    IDCompositionVisual2 *parent, *child, *child2, *grand;
    HRESULT hr;

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &d3d, NULL, NULL);
    if (FAILED(hr)) hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &d3d, NULL, NULL);
    printf("d3d %08lx\n", hr);
    hr = DCompositionCreateDevice2(d3d, __uuidof(IDCompositionDesktopDevice), (void **)&dev);
    printf("dcomp %08lx\n", hr);
    dev->CreateVisual(&parent);
    dev->CreateVisual(&child);
    dev->CreateVisual(&child2);
    dev->CreateVisual(&grand);
    printf("child refs after create: %lu\n", refs(child));
    hr = parent->AddVisual(child, FALSE, NULL);
    printf("AddVisual %08lx: child refs %lu, parent refs %lu\n", hr, refs(child), refs(parent));
    hr = parent->RemoveVisual(child);
    printf("RemoveVisual %08lx: child refs %lu\n", hr, refs(child));
    parent->AddVisual(child, FALSE, NULL);
    parent->AddVisual(child2, TRUE, NULL);
    printf("two children: child refs %lu, child2 refs %lu\n", refs(child), refs(child2));
    hr = parent->RemoveAllVisuals();
    printf("RemoveAllVisuals %08lx: child refs %lu, child2 refs %lu\n", hr, refs(child), refs(child2));
    /* a parent released with a child: does the child lose the parent's reference? */
    parent->AddVisual(child, FALSE, NULL);
    child->AddVisual(grand, FALSE, NULL);
    printf("before parent release: child refs %lu, grand refs %lu\n", refs(child), refs(grand));
    printf("parent release -> %lu\n", parent->Release());
    printf("after parent release: child refs %lu, grand refs %lu\n", refs(child), refs(grand));
    /* the child's last outside reference: the parent keeps it alive? (child2 under a new parent) */
    IDCompositionVisual2 *p2;
    dev->CreateVisual(&p2);
    p2->AddVisual(child2, FALSE, NULL);
    printf("child2 release with a parent -> %lu\n", child2->Release());
    hr = p2->RemoveAllVisuals();
    printf("p2 RemoveAllVisuals %08lx\n", hr);
    /* adding a visual that has a parent; adding the parent under its child */
    IDCompositionVisual2 *a, *b, *c;
    dev->CreateVisual(&a); dev->CreateVisual(&b); dev->CreateVisual(&c);
    hr = a->AddVisual(b, FALSE, NULL); printf("a.Add(b) %08lx\n", hr);
    hr = c->AddVisual(b, TRUE, NULL); printf("c.Add(b) while b has parent a: %08lx\n", hr);
    hr = b->AddVisual(a, TRUE, NULL); printf("b.Add(a) (cycle): %08lx\n", hr);
    /* the shape Notepad's runtime makes: open a shared visual, add it to a parent, release every reference, keep using it */
    typedef HRESULT (WINAPI *create_handle_t)(HANDLE *);
    create_handle_t create_handle = (create_handle_t)GetProcAddress(GetModuleHandleA("dcomp.dll"), MAKEINTRESOURCEA(1040));
    HANDLE h = NULL;
    if (create_handle) printf("CreateSharedVisualHandle %08lx\n", create_handle(&h));
    if (h)
    {
        typedef HRESULT (STDMETHODCALLTYPE *open_t)(void *, HANDLE, REFIID, void **);
        open_t open = (open_t)(*(void ***)dev)[29];
        IDCompositionVisual *sv = NULL;
        IDCompositionVisual2 *host;
        dev->CreateVisual(&host);
        hr = open(dev, h, __uuidof(IDCompositionVisual), (void **)&sv);
        printf("open shared visual %08lx, refs %lu\n", hr, sv ? refs(sv) : 0);
        if (sv)
        {
            hr = host->AddVisual(sv, FALSE, NULL);
            printf("host.Add(shared) %08lx, shared refs %lu\n", hr, refs(sv));
            printf("shared release -> %lu\n", sv->Release());
            fflush(stdout);
            hr = sv->SetOffsetX(5.0f);
            printf("SetOffsetX on the released shared visual: %08lx\n", hr);
            fflush(stdout);
        }
    }
    /* the same with a plain visual */
    IDCompositionVisual2 *pp, *cc;
    dev->CreateVisual(&pp); dev->CreateVisual(&cc);
    pp->AddVisual(cc, FALSE, NULL);
    printf("plain child release with a parent -> %lu\n", cc->Release());
    fflush(stdout);
    hr = cc->SetOffsetX(5.0f);
    printf("SetOffsetX on the released plain child: %08lx\n", hr);
    fflush(stdout);
    void *q = NULL;
    hr = cc->QueryInterface(__uuidof(IDCompositionVisual2), &q);
    printf("QI on the released plain child: %08lx %p\n", hr, q);
    return 0;
}
