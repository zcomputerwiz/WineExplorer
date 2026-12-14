/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (64-bit Windows 11 and Wine): msctf.dll!RegisterHandwritingInputRoutingCallback. Traced at the export in Notepad 11.2609
 * (BNPAD-41): the input state manager calls it at start as (callback object, pointer, narrow string, 0), and the pointer receives
 * an object whose vtable is in msctf.dll; at close it calls it as (NULL, 4, pointer, 1), which returns 0. The probe registers an
 * object of its own whose every vtable slot logs the call, and prints what comes back: the returned object (QueryInterface for
 * IUnknown, its reference count through AddRef and Release), the calls into the callback, what a second registration gives, what
 * releasing the returned object does, and what the call with a NULL callback returns and writes.
 * Black-box: export calls and results only.
 * Build (MSVC): cl /nologo /O2 msctf-hwroute-probe.c ole32.lib uuid.lib
 * Usage: msctf-hwroute-probe
 */
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include <string.h>

typedef HRESULT (WINAPI *register_fn)(void *callback, void *arg2, void *arg3, ULONG_PTR arg4);

#define NSLOTS 16
struct fake { void **vtbl; LONG refs; };
static LONG calls[NSLOTS];

static ULONG_PTR fake_call(struct fake *This, int slot, ULONG_PTR a, ULONG_PTR b, ULONG_PTR c)
{
    InterlockedIncrement(&calls[slot]);
    if (slot == 0)
    {
        const GUID *iid = (const GUID *)a;
        printf("    callback: QueryInterface {%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}\n", iid->Data1, iid->Data2,
               iid->Data3, iid->Data4[0], iid->Data4[1], iid->Data4[2], iid->Data4[3], iid->Data4[4], iid->Data4[5],
               iid->Data4[6], iid->Data4[7]);
        if (b) *(void **)b = NULL;
        return E_NOINTERFACE;
    }
    if (slot == 1) { LONG r = InterlockedIncrement(&This->refs); printf("    callback: AddRef -> %ld\n", r); return r; }
    if (slot == 2) { LONG r = InterlockedDecrement(&This->refs); printf("    callback: Release -> %ld\n", r); return r; }
    printf("    callback: slot %d (%Ix, %Ix, %Ix)\n", slot, a, b, c);
    return 0;
}

#define SLOT(n) static ULONG_PTR STDMETHODCALLTYPE slot##n(void *t, ULONG_PTR a, ULONG_PTR b, ULONG_PTR c) \
    { return fake_call(t, n, a, b, c); }
SLOT(0) SLOT(1) SLOT(2) SLOT(3) SLOT(4) SLOT(5) SLOT(6) SLOT(7) SLOT(8) SLOT(9) SLOT(10) SLOT(11) SLOT(12) SLOT(13) SLOT(14)
SLOT(15)
static void *fake_vtbl[NSLOTS] = {slot0, slot1, slot2, slot3, slot4, slot5, slot6, slot7, slot8, slot9, slot10, slot11, slot12,
    slot13, slot14, slot15};

static void show_returned(const char *name, ULONG_PTR value)
{
    IUnknown *unk = (IUnknown *)value, *other = NULL;
    ULONG a, r;
    HRESULT hr;

    printf("  %s: %#Ix%s\n", name, value, value == (ULONG_PTR)0xcdcdcdcdcdcdcdcdull ? " (not written)" : "");
    if (value < 0x10000 || value == (ULONG_PTR)0xcdcdcdcdcdcdcdcdull) return;
    hr = IUnknown_QueryInterface(unk, &IID_IUnknown, (void **)&other);
    printf("  %s: QueryInterface(IUnknown) %#lx, %s\n", name, hr, other == unk ? "same pointer" : "another pointer");
    if (SUCCEEDED(hr)) IUnknown_Release(other);
    a = IUnknown_AddRef(unk);
    r = IUnknown_Release(unk);
    printf("  %s: AddRef -> %lu, Release -> %lu\n", name, a, r);
}

int main(void)
{
    struct fake cb = {fake_vtbl, 1}, cb2 = {fake_vtbl, 1};
    ULONG_PTR out1, out2, out3;
    unsigned char buf[64];
    register_fn reg;
    HMODULE msctf;
    HRESULT hr;
    ULONG r;
    int i, written;

    setvbuf(stdout, NULL, _IONBF, 0);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    msctf = LoadLibraryA("msctf.dll");
    reg = (register_fn)GetProcAddress(msctf, "RegisterHandwritingInputRoutingCallback");
    printf("export %s\n", reg ? "found" : "missing");
    if (!reg) return 1;

    out1 = (ULONG_PTR)0xcdcdcdcdcdcdcdcdull;
    printf("register (callback, &out, \"probe\", 0):\n");
    hr = reg(&cb, &out1, "probe", 0);
    printf("  returned %#lx; callback refs %ld\n", hr, cb.refs);
    show_returned("out", out1);

    out2 = (ULONG_PTR)0xcdcdcdcdcdcdcdcdull;
    printf("register again (second callback, &out2, \"probe2\", 0):\n");
    hr = reg(&cb2, &out2, "probe2", 0);
    printf("  returned %#lx; callback 2 refs %ld; out2 %s out\n", hr, cb2.refs, out2 == out1 ? "==" : "!=");
    show_returned("out2", out2);

    memset(buf, 0xcd, sizeof(buf));
    printf("call (NULL, 4, buf, 1) as at close:\n");
    hr = reg(NULL, (void *)4, buf, 1);
    for (i = 0, written = 0; i < 64; i++) if (buf[i] != 0xcd) written = 1;
    printf("  returned %#lx; buf %s; callback refs %ld, callback 2 refs %ld\n", hr, written ? "written" : "untouched", cb.refs,
           cb2.refs);

    out3 = (ULONG_PTR)0xcdcdcdcdcdcdcdcdull;
    printf("call (NULL, &out3, NULL, 0):\n");
    hr = reg(NULL, &out3, NULL, 0);
    printf("  returned %#lx; out3 %#Ix; callback refs %ld, callback 2 refs %ld\n", hr, out3, cb.refs, cb2.refs);

    if (out1 >= 0x10000 && out1 != (ULONG_PTR)0xcdcdcdcdcdcdcdcdull)
    {
        printf("release the first returned object:\n");
        r = IUnknown_Release((IUnknown *)out1);
        printf("  Release -> %lu; callback refs %ld\n", r, cb.refs);
    }
    if (out2 >= 0x10000 && out2 != (ULONG_PTR)0xcdcdcdcdcdcdcdcdull)
    {
        printf("release the second returned object:\n");
        r = IUnknown_Release((IUnknown *)out2);
        printf("  Release -> %lu; callback 2 refs %ld\n", r, cb2.refs);
    }
    printf("calls into the callbacks:");
    for (i = 0; i < NSLOTS; i++) if (calls[i]) printf(" slot%d x%ld", i, calls[i]);
    printf("\n");
    CoUninitialize();
    return 0;
}
