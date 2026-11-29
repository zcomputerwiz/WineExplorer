/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): Windows.UI.Composition.CompositionCapabilities, which the Windows App SDK asks (after creating a
 * system DispatcherQueue for the thread) when it builds a menu flyout's acrylic backdrop. Prints GetForCurrentView without and with
 * a DispatcherQueue on the thread, AreEffectsSupported and AreEffectsFast, whether a second call returns the same object, and the
 * Changed event registration. Interface ids from the Windows metadata (Windows.UI.winmd): ICompositionCapabilities
 * {8253353e-b517-48bc-b1e8-4b3561a2e181}, ICompositionCapabilitiesStatics {f7b7a86e-6416-49e5-8ddf-afe949e20562}.
 * Build (mingw): x86_64-w64-mingw32-g++ -O2 -static -o compcaps-probe.exe compcaps-probe.cpp -lole32 -luuid -lruntimeobject
 */
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <stdio.h>

static const GUID IID_Statics = {0xf7b7a86e, 0x6416, 0x49e5, {0x8d, 0xdf, 0xaf, 0xe9, 0x49, 0xe2, 0x05, 0x62}};
static const GUID IID_Caps = {0x8253353e, 0xb517, 0x48bc, {0xb1, 0xe8, 0x4b, 0x35, 0x61, 0xa2, 0xe1, 0x81}};

struct DispatcherQueueOptions_ { DWORD dwSize; int threadType; int apartmentType; };
typedef HRESULT (WINAPI *create_fn)(struct DispatcherQueueOptions_, IUnknown **);
typedef HRESULT (STDMETHODCALLTYPE *getview_fn)(void *, IUnknown **);       /* slot 6 */
typedef HRESULT (STDMETHODCALLTYPE *bool_fn)(void *, unsigned char *);       /* slots 6, 7 */
typedef HRESULT (STDMETHODCALLTYPE *add_fn)(void *, IUnknown *, INT64 *);    /* slot 8 */
typedef HRESULT (STDMETHODCALLTYPE *remove_fn)(void *, INT64);               /* slot 9 */

/* a minimal TypedEventHandler<CompositionCapabilities, IInspectable>: QI answers everything with itself */
static HRESULT STDMETHODCALLTYPE h_qi(IUnknown *iface, REFIID iid, void **out) { *out = iface; return S_OK; }
static ULONG STDMETHODCALLTYPE h_addref(IUnknown *iface) { return 2; }
static ULONG STDMETHODCALLTYPE h_release(IUnknown *iface) { return 1; }
static HRESULT STDMETHODCALLTYPE h_invoke(IUnknown *iface, IUnknown *sender, IUnknown *args) { printf("Changed raised\n"); return S_OK; }
static const void *handler_vtbl[] = {(void *)h_qi, (void *)h_addref, (void *)h_release, (void *)h_invoke};
static struct { const void **vtbl; } handler = {handler_vtbl};

static IUnknown *statics;

static void get_view(const char *when)
{
    IUnknown *caps = (IUnknown *)(ULONG_PTR)0xdeadbeef, *caps2 = NULL, *c;
    HRESULT hr = ((getview_fn)(*(void ***)statics)[6])(statics, &caps);
    unsigned char supported = 0xcc, fast = 0xcc;
    INT64 token = 0;

    printf("%s: GetForCurrentView hr %#lx caps %p\n", when, hr, SUCCEEDED(hr) ? caps : NULL);
    if (FAILED(hr)) return;
    if (FAILED(hr = caps->QueryInterface(IID_Caps, (void **)&c))) { printf("  QI ICompositionCapabilities %#lx\n", hr); return; }
    hr = ((bool_fn)(*(void ***)c)[6])(c, &supported);
    printf("  AreEffectsSupported hr %#lx -> %u\n", hr, supported);
    hr = ((bool_fn)(*(void ***)c)[7])(c, &fast);
    printf("  AreEffectsFast hr %#lx -> %u\n", hr, fast);
    hr = ((add_fn)(*(void ***)c)[8])(c, (IUnknown *)&handler, &token);
    printf("  add_Changed hr %#lx token %lld\n", hr, token);
    hr = ((remove_fn)(*(void ***)c)[9])(c, token);
    printf("  remove_Changed hr %#lx\n", hr);
    ((getview_fn)(*(void ***)statics)[6])(statics, &caps2);
    printf("  second GetForCurrentView %p: %s\n", caps2, caps2 == caps ? "same object" : "another object");
    if (caps2) caps2->Release();
    c->Release();
    caps->Release();
}

int main(void)
{
    static const WCHAR name[] = L"Windows.UI.Composition.CompositionCapabilities";
    struct DispatcherQueueOptions_ opts = {sizeof(opts), 2 /* DQTYPE_THREAD_CURRENT */, 0};
    create_fn create = (create_fn)GetProcAddress(LoadLibraryW(L"coremessaging.dll"), "CreateDispatcherQueueController");
    IUnknown *controller = NULL;
    HSTRING str;
    HRESULT hr;

    setvbuf(stdout, NULL, _IONBF, 0);
    printf("RoInitialize %#lx\n", RoInitialize(RO_INIT_SINGLETHREADED));
    WindowsCreateString(name, (UINT32)wcslen(name), &str);
    hr = RoGetActivationFactory(str, IID_Statics, (void **)&statics);
    WindowsDeleteString(str);
    printf("RoGetActivationFactory %#lx\n", hr);
    if (FAILED(hr)) return 1;

    get_view("no DispatcherQueue");
    hr = create ? create(opts, &controller) : E_NOTIMPL;
    printf("CreateDispatcherQueueController(current thread) %#lx\n", hr);
    get_view("with a DispatcherQueue");
    if (controller) controller->Release();
    statics->Release();
    return 0;
}
