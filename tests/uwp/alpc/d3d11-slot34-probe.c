/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): slots 3 and 4 of the Direct3D 11 device's private interface
 * {26c5dc23-e49c-4b0a-8f79-e7b1ac804d32}. Traced at the interface boundary in Notepad 11.2609 (BNPAD-41): dcomp and the Windows App
 * SDK framework call slot 3 with an object of theirs at start and slot 4 with the same object at close (the second and third
 * arguments are pointers or leftovers; slot 4 leaves no meaningful value in rax). The probe passes an object of its own whose every
 * vtable slot logs the call, and prints what the device does with it: calls into it (AddRef, Release, QueryInterface with the IID,
 * others), what slot 3 and slot 4 return, and whether they write through their second and third arguments.
 * Black-box: interface calls and results only.
 * Build (MSVC): cl /nologo /O2 d3d11-slot34-probe.c d3d11.lib dxguid.lib ole32.lib
 * Usage: d3d11-slot34-probe
 */
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <stdio.h>
#include <string.h>

static const GUID IID_private = {0x26c5dc23, 0xe49c, 0x4b0a, {0x8f, 0x79, 0xe7, 0xb1, 0xac, 0x80, 0x4d, 0x32}};
typedef ULONG_PTR (STDMETHODCALLTYPE *private_fn)(void *iface, void *arg1, void *arg2, void *arg3);

#define NSLOTS 32
struct fake { void **vtbl; LONG refs; int id; };
static LONG calls[2][NSLOTS];

static ULONG_PTR fake_call(struct fake *This, int slot, ULONG_PTR a, ULONG_PTR b, ULONG_PTR c)
{
    InterlockedIncrement(&calls[This->id][slot]);
    if (slot == 0)
    {
        const GUID *iid = (const GUID *)a;
        printf("    object %d: QueryInterface {%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}\n", This->id, iid->Data1,
               iid->Data2, iid->Data3, iid->Data4[0], iid->Data4[1], iid->Data4[2], iid->Data4[3], iid->Data4[4], iid->Data4[5],
               iid->Data4[6], iid->Data4[7]);
        if (b) *(void **)b = NULL;
        return E_NOINTERFACE;
    }
    if (slot == 1) { LONG r = InterlockedIncrement(&This->refs); printf("    object %d: AddRef -> %ld\n", This->id, r); return r; }
    if (slot == 2) { LONG r = InterlockedDecrement(&This->refs); printf("    object %d: Release -> %ld\n", This->id, r); return r; }
    printf("    object %d: slot %d (%Ix, %Ix, %Ix), thread %lu\n", This->id, slot, a, b, c, GetCurrentThreadId());
    return 0;
}

#define SLOT(n) static ULONG_PTR STDMETHODCALLTYPE slot##n(void *t, ULONG_PTR a, ULONG_PTR b, ULONG_PTR c) \
    { return fake_call(t, n, a, b, c); }
SLOT(0) SLOT(1) SLOT(2) SLOT(3) SLOT(4) SLOT(5) SLOT(6) SLOT(7) SLOT(8) SLOT(9) SLOT(10) SLOT(11) SLOT(12) SLOT(13) SLOT(14)
SLOT(15) SLOT(16) SLOT(17) SLOT(18) SLOT(19) SLOT(20) SLOT(21) SLOT(22) SLOT(23) SLOT(24) SLOT(25) SLOT(26) SLOT(27) SLOT(28)
SLOT(29) SLOT(30) SLOT(31)
static void *fake_vtbl[NSLOTS] = {slot0, slot1, slot2, slot3, slot4, slot5, slot6, slot7, slot8, slot9, slot10, slot11, slot12,
    slot13, slot14, slot15, slot16, slot17, slot18, slot19, slot20, slot21, slot22, slot23, slot24, slot25, slot26, slot27, slot28,
    slot29, slot30, slot31};

static void summary(const char *when)
{
    int i, j;
    printf("  %s:", when);
    for (j = 0; j < 2; j++)
        for (i = 0; i < NSLOTS; i++)
            if (calls[j][i]) printf(" obj%d.slot%d x%ld", j, i, calls[j][i]);
    printf("\n");
}

static int changed(const unsigned char *buf)
{
    int i;
    for (i = 0; i < 64; i++) if (buf[i] != 0xcd) return 1;
    return 0;
}

int main(void)
{
    struct fake obj0 = {fake_vtbl, 1, 0}, obj1 = {fake_vtbl, 1, 1};
    unsigned char b1[64], b2[64];
    ID3D11Device *device;
    private_fn *vtbl;
    ULONG_PTR ret;
    void *priv;
    HRESULT hr;
    ULONG ref;

    setvbuf(stdout, NULL, _IONBF, 0);
    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION,
                           &device, NULL, NULL);
    if (FAILED(hr)) { printf("D3D11CreateDevice %#lx\n", hr); return 1; }
    hr = ID3D11Device_QueryInterface(device, &IID_private, &priv);
    printf("QueryInterface(private) %#lx, %s the device\n", hr, priv == (void *)device ? "is" : "is not");
    if (FAILED(hr)) return 1;
    vtbl = *(private_fn **)priv;

    memset(b1, 0xcd, sizeof(b1)); memset(b2, 0xcd, sizeof(b2));
    printf("slot 3 (object 0, b1, b2):\n");
    ret = vtbl[3](priv, &obj0, b1, b2);
    printf("  returned %#Ix; b1 %s, b2 %s; object 0 refs %ld\n", ret, changed(b1) ? "written" : "untouched",
           changed(b2) ? "written" : "untouched", obj0.refs);
    printf("slot 3 (object 1, NULL, NULL):\n");
    ret = vtbl[3](priv, &obj1, NULL, NULL);
    printf("  returned %#Ix; object 1 refs %ld\n", ret, obj1.refs);
    printf("slot 3 again (object 0, NULL, NULL):\n");
    ret = vtbl[3](priv, &obj0, NULL, NULL);
    printf("  returned %#Ix; object 0 refs %ld\n", ret, obj0.refs);
    Sleep(300);
    summary("after slot 3 and 300 ms");

    printf("slot 4 (object 0, b1, b2):\n");
    ret = vtbl[4](priv, &obj0, b1, b2);
    printf("  returned %#Ix (low 32 bits %#lx); b1 %s, b2 %s; object 0 refs %ld\n", ret, (ULONG)ret,
           changed(b1) ? "written" : "untouched", changed(b2) ? "written" : "untouched", obj0.refs);
    printf("slot 4 (object 0 again, NULL, NULL):\n");
    ret = vtbl[4](priv, &obj0, NULL, NULL);
    printf("  returned %#Ix; object 0 refs %ld\n", ret, obj0.refs);
    printf("slot 4 (NULL, NULL, NULL):\n");
    ret = vtbl[4](priv, NULL, NULL, NULL);
    printf("  returned %#Ix\n", ret);
    summary("after slot 4");

    IUnknown_Release((IUnknown *)priv);
    ref = ID3D11Device_Release(device);
    printf("device released (%lu); object 0 refs %ld, object 1 refs %ld (object 1 still registered)\n", ref, obj0.refs, obj1.refs);
    Sleep(300);
    summary("at the end");
    return 0;
}
