/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Black-box probe (B175): what Windows.Devices.Haptics.InputHapticsManager answers on this machine. With delegated
 * input on, Microsoft.UI.Input asks for its activation factory on a press (IInputHapticsManagerStatics,
 * {7bb40f77-e187-5322-844e-aa58223c281a}); Wine has no such class. Calls the public methods in the order the public
 * interface declares them, on an MTA thread and on an STA thread.
 *
 * Build (mingw): x86_64-w64-mingw32-gcc -O2 -o haptics-probe.exe haptics-probe.c -lole32 -lcombase
 * (or link against runtimeobject for RoGetActivationFactory/WindowsCreateString)
 */
#include <stdio.h>
#include <windows.h>
#include <roapi.h>
#include <winstring.h>

typedef struct { INT64 Duration; } TimeSpan_;

typedef struct statics statics;
typedef struct statics_vtbl
{
    HRESULT (WINAPI *QueryInterface)(statics *, REFIID, void **);
    ULONG (WINAPI *AddRef)(statics *);
    ULONG (WINAPI *Release)(statics *);
    HRESULT (WINAPI *GetIids)(statics *, ULONG *, IID **);
    HRESULT (WINAPI *GetRuntimeClassName)(statics *, HSTRING *);
    HRESULT (WINAPI *GetTrustLevel)(statics *, int *);
    HRESULT (WINAPI *IsSupported)(statics *, BOOLEAN *);
    HRESULT (WINAPI *IsHapticDevicePresent)(statics *, BOOLEAN *);
    HRESULT (WINAPI *GetForCurrentThread)(statics *, void **);
    HRESULT (WINAPI *TryGetForThread)(statics *, UINT32, void **);
} statics_vtbl;
struct statics { const statics_vtbl *lpVtbl; };

typedef struct manager manager;
typedef struct manager_vtbl
{
    HRESULT (WINAPI *QueryInterface)(manager *, REFIID, void **);
    ULONG (WINAPI *AddRef)(manager *);
    ULONG (WINAPI *Release)(manager *);
    HRESULT (WINAPI *GetIids)(manager *, ULONG *, IID **);
    HRESULT (WINAPI *GetRuntimeClassName)(manager *, HSTRING *);
    HRESULT (WINAPI *GetTrustLevel)(manager *, int *);
    HRESULT (WINAPI *get_ThreadId)(manager *, UINT32 *);
    HRESULT (WINAPI *get_CurrentHapticsControllerDeviceType)(manager *, int *);
    HRESULT (WINAPI *get_CurrentHapticsController)(manager *, IUnknown **);
    HRESULT (WINAPI *TrySendHapticWaveform)(manager *, UINT16, UINT16, BOOLEAN *);
} manager_vtbl;
struct manager { const manager_vtbl *lpVtbl; };

static const IID IID_statics = {0x7bb40f77, 0xe187, 0x5322, {0x84, 0x4e, 0xaa, 0x58, 0x22, 0x3c, 0x28, 0x1a}};
static const IID IID_manager = {0x040e91df, 0xbb3a, 0x507c, {0x9e, 0x25, 0xa2, 0xd2, 0xc6, 0x85, 0xb2, 0xe5}};
static const IID IID_IAgileObject_ = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};

static void probe(const char *where)
{
    const WCHAR *name = L"Windows.Devices.Haptics.InputHapticsManager";
    statics *s = NULL;
    manager *m = NULL, *m2 = NULL;
    IUnknown *ctl = (IUnknown *)0xdeadbeef, *agile;
    BOOLEAN b = 0xcc;
    HSTRING hs, cls;
    UINT32 tid = 0xcccccccc;
    int type = 0xcccc;
    HRESULT hr;

    WindowsCreateString(name, (UINT32)wcslen(name), &hs);
    hr = RoGetActivationFactory(hs, &IID_statics, (void **)&s);
    WindowsDeleteString(hs);
    printf("%s: RoGetActivationFactory hr %#lx\n", where, hr);
    if (FAILED(hr)) return;
    hr = s->lpVtbl->IsSupported(s, &b);
    printf("%s: IsSupported hr %#lx value %u\n", where, hr, b);
    b = 0xcc;
    hr = s->lpVtbl->IsHapticDevicePresent(s, &b);
    printf("%s: IsHapticDevicePresent hr %#lx value %u\n", where, hr, b);
    hr = s->lpVtbl->GetForCurrentThread(s, (void **)&m);
    printf("%s: GetForCurrentThread hr %#lx manager %s\n", where, hr, m ? "set" : "NULL");
    hr = s->lpVtbl->TryGetForThread(s, GetCurrentThreadId(), (void **)&m2);
    printf("%s: TryGetForThread(current) hr %#lx manager %s, same %d\n", where, hr, m2 ? "set" : "NULL", m && m2 == m);
    if (m2) m2->lpVtbl->Release(m2);
    m2 = NULL;
    hr = s->lpVtbl->TryGetForThread(s, 0x7fffffff, (void **)&m2);
    printf("%s: TryGetForThread(no such thread) hr %#lx manager %s\n", where, hr, m2 ? "set" : "NULL");
    if (m2) m2->lpVtbl->Release(m2);
    if (m)
    {
        hr = m->lpVtbl->get_ThreadId(m, &tid);
        printf("%s: ThreadId hr %#lx is current %d\n", where, hr, tid == GetCurrentThreadId());
        hr = m->lpVtbl->get_CurrentHapticsControllerDeviceType(m, &type);
        printf("%s: CurrentHapticsControllerDeviceType hr %#lx value %d\n", where, hr, type);
        hr = m->lpVtbl->get_CurrentHapticsController(m, &ctl);
        printf("%s: CurrentHapticsController hr %#lx controller %s\n", where, hr,
               ctl == (IUnknown *)0xdeadbeef ? "untouched" : ctl ? "set" : "NULL");
        if (SUCCEEDED(hr) && ctl && ctl != (IUnknown *)0xdeadbeef) ctl->lpVtbl->Release(ctl);
        b = 0xcc;
        hr = m->lpVtbl->TrySendHapticWaveform(m, 0x1013, 0x1013, &b);
        printf("%s: TrySendHapticWaveform hr %#lx value %u\n", where, hr, b);
        hr = m->lpVtbl->QueryInterface(m, &IID_IAgileObject_, (void **)&agile);
        printf("%s: manager IAgileObject hr %#lx\n", where, hr);
        if (SUCCEEDED(hr)) agile->lpVtbl->Release(agile);
        if (SUCCEEDED(m->lpVtbl->GetRuntimeClassName(m, &cls)))
        {
            printf("%s: manager class %ls\n", where, WindowsGetStringRawBuffer(cls, NULL));
            WindowsDeleteString(cls);
        }
        m->lpVtbl->Release(m);
    }
    s->lpVtbl->Release(s);
}

static DWORD WINAPI sta_thread(void *arg)
{
    RoInitialize(RO_INIT_SINGLETHREADED);
    probe("STA");
    RoUninitialize();
    return 0;
}

int main(void)
{
    HANDLE thread;

    RoInitialize(RO_INIT_MULTITHREADED);
    probe("MTA");
    thread = CreateThread(NULL, 0, sta_thread, NULL, 0, NULL);
    WaitForSingleObject(thread, INFINITE);
    RoUninitialize();
    return 0;
}
