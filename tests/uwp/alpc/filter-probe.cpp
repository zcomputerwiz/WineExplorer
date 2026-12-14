// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// Lab black-box probe (BNPAD-43): activate Windows.Web.Http.Filters.HttpBaseProtocolFilter, list GetIids, QI the
// interfaces by IID and read each getter's default through its vtable slot.
// Build (host): cl /EHsc /nologo filter-probe.cpp runtimeobject.lib ole32.lib
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <inspectable.h>
#include <stdio.h>

typedef HRESULT (STDMETHODCALLTYPE *get_bool)(void *, boolean *);
typedef HRESULT (STDMETHODCALLTYPE *get_u32)(void *, UINT32 *);
typedef HRESULT (STDMETHODCALLTYPE *get_ptr)(void *, void **);

static GUID guid(const char *s)
{
    GUID g; WCHAR w[64]; MultiByteToWideChar(CP_ACP, 0, s, -1, w, 64); CLSIDFromString(w, &g); return g;
}

static void *qi(IInspectable *obj, const char *iid, const char *name)
{
    void *p = NULL; GUID g = guid(iid);
    HRESULT hr = obj->QueryInterface(g, &p);
    printf("QI %-32s %s: %#lx\n", name, iid, hr);
    return p;
}

static void **vt(void *p) { return *(void ***)p; }

int main()
{
    RoInitialize(RO_INIT_MULTITHREADED);
    HSTRING cls; const WCHAR *n = L"Windows.Web.Http.Filters.HttpBaseProtocolFilter";
    WindowsCreateString(n, (UINT32)wcslen(n), &cls);
    IInspectable *obj = NULL;
    HRESULT hr = RoActivateInstance(cls, &obj);
    printf("RoActivateInstance: %#lx\n", hr);
    if (!obj) return 1;
    ULONG count = 0; IID *iids = NULL;
    obj->GetIids(&count, &iids);
    for (ULONG i = 0; i < count; i++)
    {
        WCHAR s[64]; StringFromGUID2(iids[i], s, 64); printf("GetIids %lu: %ls\n", i, s);
    }
    void *f1 = qi(obj, "{71c89b09-e131-4b54-a53c-eb43ff37e9bb}", "IHttpBaseProtocolFilter");
    qi(obj, "{2ec30013-9427-4900-a017-fa7da3b5c9ae}", "IHttpBaseProtocolFilter2");
    qi(obj, "{d43f4d4c-bd42-43ae-8717-ad2c8f4b2937}", "IHttpBaseProtocolFilter3");
    qi(obj, "{9fe36ccf-2983-4893-941f-eb518ca8cef9}", "IHttpBaseProtocolFilter4");
    qi(obj, "{416e4993-31e3-4816-bf09-e018ee8dc1f5}", "IHttpBaseProtocolFilter5");
    qi(obj, "{a4cb6dd5-0902-439e-bfd7-e12552b165ce}", "IHttpFilter");
    void *f2 = qi(obj, "{2ec30013-9427-4900-a017-fa7da3b5c9ae}", "IHttpBaseProtocolFilter2");
    void *f3 = qi(obj, "{d43f4d4c-bd42-43ae-8717-ad2c8f4b2937}", "IHttpBaseProtocolFilter3");
    void *f5 = qi(obj, "{416e4993-31e3-4816-bf09-e018ee8dc1f5}", "IHttpBaseProtocolFilter5");
    if (f1)
    {
        boolean b; UINT32 u; void *p;
        const struct { int slot; const char *name; } bools[] = {{6, "AllowAutoRedirect"}, {8, "AllowUI"},
                                                                {10, "AutomaticDecompression"}, {23, "UseProxy"}};
        for (auto &e : bools) { hr = ((get_bool)vt(f1)[e.slot])(f1, &b); printf("%s: %#lx %d\n", e.name, hr, b); }
        hr = ((get_u32)vt(f1)[17])(f1, &u); printf("MaxConnectionsPerServer: %#lx %u\n", hr, u);
        p = NULL; hr = ((get_ptr)vt(f1)[12])(f1, &p); printf("CacheControl: %#lx %p\n", hr, p);
        if (p)
        {
            INT32 r = -1, w = -1;
            ((HRESULT (STDMETHODCALLTYPE *)(void *, INT32 *))vt(p)[6])(p, &r);
            ((HRESULT (STDMETHODCALLTYPE *)(void *, INT32 *))vt(p)[8])(p, &w);
            printf("  ReadBehavior %d WriteBehavior %d\n", r, w);
            void *same = NULL; ((get_ptr)vt(f1)[12])(f1, &same); printf("  CacheControl again same object: %d\n", same == p);
        }
        p = NULL; hr = ((get_ptr)vt(f1)[13])(f1, &p); printf("CookieManager: %#lx %s\n", hr, p ? "object" : "null");
        p = NULL; hr = ((get_ptr)vt(f1)[14])(f1, &p); printf("ClientCertificate: %#lx %s\n", hr, p ? "object" : "null");
        p = NULL; hr = ((get_ptr)vt(f1)[16])(f1, &p); printf("IgnorableServerCertificateErrors: %#lx %s\n", hr, p ? "object" : "null");
        p = NULL; hr = ((get_ptr)vt(f1)[19])(f1, &p); printf("ProxyCredential: %#lx %s\n", hr, p ? "object" : "null");
        p = NULL; hr = ((get_ptr)vt(f1)[21])(f1, &p); printf("ServerCredential: %#lx %s\n", hr, p ? "object" : "null");
    }
    if (f2) { INT32 v = -1; hr = ((HRESULT (STDMETHODCALLTYPE *)(void *, INT32 *))vt(f2)[6])(f2, &v); printf("MaxVersion: %#lx %d\n", hr, v); }
    if (f3) { INT32 v = -1; hr = ((HRESULT (STDMETHODCALLTYPE *)(void *, INT32 *))vt(f3)[6])(f3, &v); printf("CookieUsageBehavior: %#lx %d\n", hr, v); }
    if (f5) { void *p = NULL; hr = ((get_ptr)vt(f5)[6])(f5, &p); printf("User: %#lx %s\n", hr, p ? "object" : "null"); }
    HSTRING rc = NULL; obj->GetRuntimeClassName(&rc); printf("class name: %ls\n", WindowsGetStringRawBuffer(rc, NULL));
    return 0;
}
