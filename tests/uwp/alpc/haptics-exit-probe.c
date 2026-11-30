/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Black-box probe: InputHapticsManager.TryGetForThread for a thread that has exited. A worker thread calls
 * GetForCurrentThread and exits; the main thread then asks for that thread's manager, once while it still holds the
 * worker's manager and once after a worker that released its own.
 *
 * Build (mingw): x86_64-w64-mingw32-gcc -O2 -o haptics-exit-probe.exe haptics-exit-probe.c -lruntimeobject -lole32
 */
#include <stdio.h>
#include <windows.h>
#include <roapi.h>
#include <winstring.h>

typedef struct obj { void **lpVtbl; } obj;
#define RELEASE(o) ((ULONG (WINAPI *)(obj *))(o)->lpVtbl[2])(o)
#define GET_FOR_CURRENT(s, out) ((HRESULT (WINAPI *)(obj *, obj **))(s)->lpVtbl[8])(s, out)
#define TRY_GET_FOR(s, tid, out) ((HRESULT (WINAPI *)(obj *, UINT32, obj **))(s)->lpVtbl[9])(s, tid, out)

static const IID IID_statics = {0x7bb40f77, 0xe187, 0x5322, {0x84, 0x4e, 0xaa, 0x58, 0x22, 0x3c, 0x28, 0x1a}};
static obj *statics;
static obj *kept;
static BOOL keep;

static DWORD WINAPI worker(void *arg)
{
    obj *m = NULL;
    HRESULT hr;

    RoInitialize(RO_INIT_MULTITHREADED);
    hr = GET_FOR_CURRENT(statics, &m);
    printf("worker %lu: GetForCurrentThread hr %#lx %s\n", GetCurrentThreadId(), hr, m ? "set" : "NULL");
    if (keep) kept = m;
    else if (m) RELEASE(m);
    RoUninitialize();
    return 0;
}

static void run(BOOL keep_manager)
{
    DWORD tid;
    HANDLE t;
    obj *m = (obj *)0xdeadbeef;
    HRESULT hr;

    keep = keep_manager;
    kept = NULL;
    t = CreateThread(NULL, 0, worker, NULL, 0, &tid);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    Sleep(200);
    hr = TRY_GET_FOR(statics, tid, &m);
    printf("%s: TryGetForThread(exited %lu) hr %#lx manager %s%s\n", keep_manager ? "manager kept" : "manager released",
           tid, hr, m == (obj *)0xdeadbeef ? "untouched" : m ? "set" : "NULL", m && m == kept ? " (the kept one)" : "");
    if (SUCCEEDED(hr) && m && m != (obj *)0xdeadbeef) RELEASE(m);
    if (kept) RELEASE(kept);
}

int main(void)
{
    const WCHAR *name = L"Windows.Devices.Haptics.InputHapticsManager";
    HSTRING hs;
    HRESULT hr;

    RoInitialize(RO_INIT_MULTITHREADED);
    WindowsCreateString(name, (UINT32)wcslen(name), &hs);
    hr = RoGetActivationFactory(hs, &IID_statics, (void **)&statics);
    WindowsDeleteString(hs);
    printf("RoGetActivationFactory hr %#lx\n", hr);
    if (FAILED(hr)) return 1;
    run(TRUE);
    run(FALSE);
    RELEASE(statics);
    RoUninitialize();
    return 0;
}
