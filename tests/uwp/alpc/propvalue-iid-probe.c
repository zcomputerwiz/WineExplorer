/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Black-box probe: which interfaces a Windows.Foundation.PropertyValue answers, per value type. Notepad's UI thread
 * (WinUI) asks Wine's PropertyValue objects for these IIDs, which Wine refuses (property_value_QueryInterface fixmes).
 * Creates one value of each scalar type with IPropertyValueStatics and asks each for every IID; prints the answers.
 *
 * Build (mingw): x86_64-w64-mingw32-gcc -O2 -o propvalue-iid-probe.exe propvalue-iid-probe.c -lruntimeobject -lole32
 */
#include <stdio.h>
#include <windows.h>
#include <roapi.h>
#include <winstring.h>

typedef struct { float X, Y; } Point_;
typedef struct { float W, H; } Size_;
typedef struct { float X, Y, W, H; } Rect_;

/* IPropertyValueStatics, in the order the public interface declares its methods (after the 6 IInspectable slots) */
typedef struct statics statics;
struct statics { void **lpVtbl; };
#define SLOT(s, n) ((s)->lpVtbl[6 + (n)])

static const IID IID_statics = {0x629bdbc8, 0xd932, 0x4ff4, {0x96, 0xb9, 0x8d, 0x96, 0xc5, 0xc1, 0xe8, 0x58}};

static const struct { const char *name; IID iid; } iids[] =
{
    {"64bd43f8", {0x64bd43f8, 0xbfee, 0x4ec4, {0xb7, 0xeb, 0x29, 0x35, 0x15, 0x8d, 0xae, 0x21}}},
    {"0c881986", {0x0c881986, 0x86e1, 0x40b3, {0x96, 0x42, 0x9e, 0x50, 0x90, 0xa8, 0xa6, 0xb0}}},
    {"1f8cc8ba", {0x1f8cc8ba, 0x0cc5, 0x4799, {0xa5, 0x05, 0xf3, 0x58, 0xc9, 0x88, 0x6d, 0x12}}},
    {"e7beaee7", {0xe7beaee7, 0x160e, 0x50f7, {0x87, 0x89, 0xd6, 0x34, 0x63, 0xf9, 0x79, 0xfa}}},
    {"02dd3ad0", {0x02dd3ad0, 0xb9de, 0x4b55, {0xa0, 0xc3, 0x50, 0x72, 0x35, 0xea, 0xe8, 0xea}}},
    {"a7a1f8c9", {0xa7a1f8c9, 0xddd1, 0x4541, {0xac, 0x57, 0x3f, 0x0d, 0xc0, 0x2f, 0x4b, 0x89}}},
    {"dc678962", {0xdc678962, 0x0653, 0x4c92, {0x92, 0xcd, 0x95, 0x94, 0x3d, 0x59, 0x39, 0x00}}},
};

static void ask(const char *type, IUnknown *obj)
{
    unsigned int i;

    printf("%-10s:", type);
    if (!obj) { printf(" (not created)\n"); return; }
    for (i = 0; i < ARRAYSIZE(iids); i++)
    {
        IUnknown *out = NULL;
        HRESULT hr = obj->lpVtbl->QueryInterface(obj, &iids[i].iid, (void **)&out);
        printf(" %s %s", iids[i].name, SUCCEEDED(hr) ? "YES" : hr == E_NOINTERFACE ? "no" : "err");
        if (SUCCEEDED(hr) && out) out->lpVtbl->Release(out);
    }
    printf("\n");
    obj->lpVtbl->Release(obj);
}

int main(void)
{
    const WCHAR *name = L"Windows.Foundation.PropertyValue";
    statics *s = NULL;
    IUnknown *o;
    HSTRING hs, str;
    HRESULT hr;
    Point_ pt = {1, 2}; Size_ sz = {3, 4}; Rect_ rc = {1, 2, 3, 4};
    GUID g = {0};
    INT64 i64 = 5;

    RoInitialize(RO_INIT_MULTITHREADED);
    WindowsCreateString(name, (UINT32)wcslen(name), &hs);
    hr = RoGetActivationFactory(hs, &IID_statics, (void **)&s);
    WindowsDeleteString(hs);
    printf("RoGetActivationFactory hr %#lx\n", hr);
    if (FAILED(hr)) return 1;
    printf("IIDs:");
    for (unsigned int i = 0; i < ARRAYSIZE(iids); i++) printf(" %s", iids[i].name);
    printf("\n");

#define MAKE(slot, type, ...) do { o = NULL; ((HRESULT (WINAPI *)(statics *, __VA_ARGS__, IUnknown **))SLOT(s, slot)) \
        (s, args_##type, &o); } while (0)
    o = NULL; ((HRESULT (WINAPI *)(statics *, BYTE, IUnknown **))SLOT(s, 1))(s, 7, &o); ask("UInt8", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, INT16, IUnknown **))SLOT(s, 2))(s, 7, &o); ask("Int16", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, UINT16, IUnknown **))SLOT(s, 3))(s, 7, &o); ask("UInt16", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, INT32, IUnknown **))SLOT(s, 4))(s, 7, &o); ask("Int32", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, UINT32, IUnknown **))SLOT(s, 5))(s, 7, &o); ask("UInt32", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, INT64, IUnknown **))SLOT(s, 6))(s, i64, &o); ask("Int64", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, UINT64, IUnknown **))SLOT(s, 7))(s, 7, &o); ask("UInt64", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, FLOAT, IUnknown **))SLOT(s, 8))(s, 1.5f, &o); ask("Single", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, DOUBLE, IUnknown **))SLOT(s, 9))(s, 1.5, &o); ask("Double", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, WCHAR, IUnknown **))SLOT(s, 10))(s, L'x', &o); ask("Char16", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, BOOLEAN, IUnknown **))SLOT(s, 11))(s, TRUE, &o); ask("Boolean", o);
    WindowsCreateString(L"text", 4, &str);
    o = NULL; ((HRESULT (WINAPI *)(statics *, HSTRING, IUnknown **))SLOT(s, 12))(s, str, &o); ask("String", o);
    WindowsDeleteString(str);
    o = NULL; ((HRESULT (WINAPI *)(statics *, GUID, IUnknown **))SLOT(s, 14))(s, g, &o); ask("Guid", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, INT64, IUnknown **))SLOT(s, 15))(s, i64, &o); ask("DateTime", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, INT64, IUnknown **))SLOT(s, 16))(s, i64, &o); ask("TimeSpan", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, Point_, IUnknown **))SLOT(s, 17))(s, pt, &o); ask("Point", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, Size_, IUnknown **))SLOT(s, 18))(s, sz, &o); ask("Size", o);
    o = NULL; ((HRESULT (WINAPI *)(statics *, Rect_, IUnknown **))SLOT(s, 19))(s, rc, &o); ask("Rect", o);
    return 0;
}
