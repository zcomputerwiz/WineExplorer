/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): CoreDragDropManager through IDragDropManagerInterop::GetForWindow, as XAML of the Windows App SDK
 * uses it for a popup window (Notepad's menu flyouts register a drop target when they open and unregister it when they close;
 * Wine's remove_TargetRequested returned E_NOTIMPL and XAML fail-fasted). Prints add_TargetRequested (token), remove with that
 * token, remove again, remove with a token never handed out, Get/put_AreConcurrentOperationsEnabled, and the same after
 * DestroyWindow. Interface ids from the Windows metadata: ICoreDragDropManager {7d56d344-8464-4faf-aa49-37ea6e2d7bd1},
 * IDragDropManagerInterop {5ad8cba7-4c01-4dac-9074-827894292d63}.
 * Build (mingw): x86_64-w64-mingw32-g++ -O2 -static -o dragdrop-probe.exe dragdrop-probe.cpp -lole32 -luuid -lruntimeobject
 */
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <stdio.h>

static const GUID IID_Interop = {0x5ad8cba7, 0x4c01, 0x4dac, {0x90, 0x74, 0x82, 0x78, 0x94, 0x29, 0x2d, 0x63}};
static const GUID IID_Manager = {0x7d56d344, 0x8464, 0x4faf, {0xaa, 0x49, 0x37, 0xea, 0x6e, 0x2d, 0x7b, 0xd1}};

typedef HRESULT (STDMETHODCALLTYPE *getforwindow_fn)(void *, HWND, REFIID, void **);   /* interop slot 6 */
typedef HRESULT (STDMETHODCALLTYPE *add_fn)(void *, IUnknown *, INT64 *);               /* manager slot 6 */
typedef HRESULT (STDMETHODCALLTYPE *remove_fn)(void *, INT64);                          /* slot 7 */
typedef HRESULT (STDMETHODCALLTYPE *getbool_fn)(void *, unsigned char *);               /* slot 8 */
typedef HRESULT (STDMETHODCALLTYPE *putbool_fn)(void *, unsigned char);                 /* slot 9 */

/* a minimal TypedEventHandler: QI answers everything with itself */
static HRESULT STDMETHODCALLTYPE h_qi(IUnknown *iface, REFIID iid, void **out) { *out = iface; return S_OK; }
static ULONG STDMETHODCALLTYPE h_addref(IUnknown *iface) { return 2; }
static ULONG STDMETHODCALLTYPE h_release(IUnknown *iface) { return 1; }
static HRESULT STDMETHODCALLTYPE h_invoke(IUnknown *iface, IUnknown *sender, IUnknown *args) { printf("TargetRequested raised\n"); return S_OK; }
static const void *handler_vtbl[] = {(void *)h_qi, (void *)h_addref, (void *)h_release, (void *)h_invoke};
static struct { const void **vtbl; } handler = {handler_vtbl};

static void exercise(void *m, const char *when)
{
    INT64 token = 0;
    unsigned char b = 0xcc;
    HRESULT hr;

    hr = ((add_fn)(*(void ***)m)[6])(m, (IUnknown *)&handler, &token);
    printf("%s: add_TargetRequested hr %#lx token %#llx\n", when, hr, token);
    hr = ((remove_fn)(*(void ***)m)[7])(m, token);
    printf("%s: remove(token) hr %#lx\n", when, hr);
    hr = ((remove_fn)(*(void ***)m)[7])(m, token);
    printf("%s: remove(token) again hr %#lx\n", when, hr);
    hr = ((remove_fn)(*(void ***)m)[7])(m, 0xdeadbeef);
    printf("%s: remove(0xdeadbeef) hr %#lx\n", when, hr);
    hr = ((getbool_fn)(*(void ***)m)[8])(m, &b);
    printf("%s: get_AreConcurrentOperationsEnabled hr %#lx -> %u\n", when, hr, b);
    hr = ((putbool_fn)(*(void ***)m)[9])(m, 1);
    b = 0xcc;
    ((getbool_fn)(*(void ***)m)[8])(m, &b);
    printf("%s: put(TRUE) hr %#lx, then get -> %u\n", when, hr, b);
}

int main(void)
{
    static const WCHAR name[] = L"Windows.ApplicationModel.DataTransfer.DragDrop.Core.CoreDragDropManager";
    void *interop = NULL, *m = NULL, *m2 = NULL;
    HSTRING str;
    HWND hwnd;
    HRESULT hr;

    setvbuf(stdout, NULL, _IONBF, 0);
    printf("RoInitialize %#lx\n", RoInitialize(RO_INIT_SINGLETHREADED));
    WindowsCreateString(name, (UINT32)wcslen(name), &str);
    hr = RoGetActivationFactory(str, IID_Interop, &interop);
    WindowsDeleteString(str);
    printf("RoGetActivationFactory(interop) %#lx\n", hr);
    if (FAILED(hr)) return 1;

    hwnd = CreateWindowExA(0, "static", "probe", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    hr = ((getforwindow_fn)(*(void ***)interop)[6])(interop, hwnd, IID_Manager, &m);
    printf("GetForWindow hr %#lx manager %p\n", hr, m);
    if (FAILED(hr)) return 1;
    hr = ((getforwindow_fn)(*(void ***)interop)[6])(interop, hwnd, IID_Manager, &m2);
    printf("GetForWindow again hr %#lx: %s\n", hr, m2 == m ? "same object" : "another object");
    if (m2) ((IUnknown *)m2)->Release();

    exercise(m, "live window");
    DestroyWindow(hwnd);
    exercise(m, "after DestroyWindow");
    ((IUnknown *)m)->Release();
    ((IUnknown *)interop)->Release();
    return 0;
}
