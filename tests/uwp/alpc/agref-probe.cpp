// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 WineExplorer contributors
// Lab black-box probe (BNPAD-43): RoGetAgileReference and CoMarshalInterface on a non-agile STA object for an
// interface with no registered proxy/stub: a made-up IID, and the IID of VectorChangedEventHandler<Object>
// (b423a801-d35e-56b9-813b-00889536cb98). Reports each call's HRESULT and what Resolve hands out in the MTA.
// Build (host): cl /EHsc /nologo agref-probe.cpp ole32.lib runtimeobject.lib user32.lib
#include <windows.h>
#include <objidl.h>
#include <roapi.h>
#include <inspectable.h>
#include <stdio.h>

static const IID iid_madeup = {0x5a1e2b3c, 0x7d4f, 0x4c11, {0x9a, 0x0b, 0x3c, 0x2d, 0x1e, 0x0f, 0x60, 0x71}};
static const IID iid_vchandler = {0xb423a801, 0xd35e, 0x56b9, {0x81, 0x3b, 0x00, 0x88, 0x95, 0x36, 0xcb, 0x98}};

struct handler : IUnknown
{
    IID iid; LONG ref = 1; DWORD invoked_on = 0; int invokes = 0;
    handler(REFIID i) : iid(i) {}
    STDMETHODIMP QueryInterface(REFIID riid, void **out) override
    {
        if (riid == IID_IUnknown || riid == iid) { *out = this; AddRef(); return S_OK; }
        *out = NULL; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref); }
    STDMETHODIMP_(ULONG) Release() override { return InterlockedDecrement(&ref); }
    // slot 3: Invoke(IInspectable *sender, IInspectable *args), the delegate's shape
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *, IInspectable *)
    { invoked_on = GetCurrentThreadId(); invokes++; return S_OK; }
};

struct job { IAgileReference *ref; IID iid; handler *obj; HRESULT resolve; int same; HRESULT invoke; };

static DWORD WINAPI mta_thread(void *arg)
{
    job *j = (job *)arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    handler *h = NULL;
    j->resolve = j->ref->Resolve(j->iid, (void **)&h);
    j->same = h == j->obj;
    j->invoke = E_FAIL;
    if (SUCCEEDED(j->resolve) && h) { j->invoke = h->Invoke(NULL, NULL); h->Release(); }
    CoUninitialize();
    return 0;
}

static void pump_until(HANDLE t)
{
    for (;;)
    {
        DWORD r = MsgWaitForMultipleObjects(1, &t, FALSE, 10000, QS_ALLINPUT);
        if (r != WAIT_OBJECT_0 + 1) break;
        MSG msg; while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
}

static void test(const char *name, REFIID iid)
{
    CLSID ps; HRESULT hr;
    printf("== %s\n", name);
    printf("CoGetPSClsid: %#lx\n", CoGetPSClsid(iid, &ps));
    const DWORD ctx[] = {MSHCTX_INPROC, MSHCTX_INPROC, MSHCTX_LOCAL};
    const DWORD flags[] = {MSHLFLAGS_TABLESTRONG, MSHLFLAGS_NORMAL, MSHLFLAGS_NORMAL};
    for (int k = 0; k < 3; k++)
    {
        handler h(iid); IStream *s = NULL;
        CreateStreamOnHGlobal(NULL, TRUE, &s);
        hr = CoMarshalInterface(s, iid, &h, ctx[k], NULL, flags[k]);
        printf("CoMarshalInterface ctx %lu flags %lu: %#lx\n", ctx[k], flags[k], hr);
        if (SUCCEEDED(hr)) { LARGE_INTEGER z = {}; s->Seek(z, STREAM_SEEK_SET, NULL); CoReleaseMarshalData(s); }
        s->Release();
    }
    const AgileReferenceOptions opts[] = {AGILEREFERENCE_DEFAULT, AGILEREFERENCE_DELAYEDMARSHAL};
    for (int k = 0; k < 2; k++)
    {
        handler h(iid); IAgileReference *ref = NULL;
        hr = RoGetAgileReference(opts[k], iid, &h, &ref);
        printf("RoGetAgileReference %s: %#lx, ref %s\n", k ? "DELAYEDMARSHAL" : "DEFAULT", hr, ref ? "set" : "null");
        if (!ref) continue;
        handler *same = NULL;
        hr = ref->Resolve(iid, (void **)&same);
        printf("  Resolve on the creating thread: %#lx, same object %d\n", hr, same == &h);
        if (same) same->Release();
        job j = {ref, iid, &h};
        HANDLE t = CreateThread(NULL, 0, mta_thread, &j, 0, NULL);
        pump_until(t); WaitForSingleObject(t, INFINITE); CloseHandle(t);
        printf("  Resolve in the MTA: %#lx, same object %d, Invoke %#lx, invoked on %s\n", j.resolve, j.same, j.invoke,
               !h.invokes ? "-" : h.invoked_on == GetCurrentThreadId() ? "the STA (marshaled)" : "the MTA thread (direct)");
        ref->Release();
    }
}

int main()
{
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    test("made-up IID", iid_madeup);
    test("VectorChangedEventHandler<Object>", iid_vchandler);
    CoUninitialize();
    return 0;
}
