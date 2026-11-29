/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): coremessaging!GetDispatcherQueueForCurrentThread, an undocumented export. The Windows App SDK
 * (CoreMessagingXP, for the acrylic of a menu flyout) calls it as HRESULT (void **out): S_OK and NULL on a thread without a
 * system DispatcherQueue, then CreateDispatcherQueueController(DQTYPE_THREAD_CURRENT) and the call again, which returns the queue
 * (traced in Notepad, exported-API boundary). This checks: the result on a thread without a queue; with a queue, whether it is the
 * controller's IDispatcherQueue (same pointer as get_DispatcherQueue, and after QI), and whether the caller owns a reference.
 * Build (mingw): x86_64-w64-mingw32-g++ -O2 -static -o gdq-probe.exe gdq-probe.cpp -lole32 -luuid
 */
#include <windows.h>
#include <stdio.h>
#include <unknwn.h>

/* ABI::Windows::System::IDispatcherQueue and IDispatcherQueueController, from the public Windows SDK headers' IIDs */
static const GUID IID_IDispatcherQueue_ = {0x603e88e4, 0xa338, 0x4ffe, {0xa4, 0x57, 0xa5, 0xcf, 0xb9, 0xce, 0xb8, 0x99}};
static const GUID IID_IDispatcherQueueController_ = {0x22f34e66, 0x50db, 0x4e36, {0xa9, 0x8d, 0x61, 0xc0, 0x1b, 0x38, 0x4d, 0x20}};

struct DispatcherQueueOptions_ { DWORD dwSize; int threadType; int apartmentType; };
typedef HRESULT (WINAPI *create_fn)(struct DispatcherQueueOptions_, IUnknown **);
typedef HRESULT (WINAPI *get_fn)(IUnknown **);

static ULONG refs(IUnknown *u) { u->AddRef(); return u->Release(); }

static DWORD WINAPI other_thread(void *arg)
{
    get_fn get = (get_fn)arg;
    IUnknown *q = (IUnknown *)(ULONG_PTR)0xdeadbeef;
    HRESULT hr = get(&q);
    printf("other thread (no queue): hr %#lx out %p\n", hr, q);
    return 0;
}

int main(void)
{
    HMODULE cm = LoadLibraryW(L"coremessaging.dll");
    get_fn get = (get_fn)GetProcAddress(cm, "GetDispatcherQueueForCurrentThread");
    create_fn create = (create_fn)GetProcAddress(cm, "CreateDispatcherQueueController");
    struct DispatcherQueueOptions_ opts = {sizeof(opts), 2 /* DQTYPE_THREAD_CURRENT */, 0 /* DQTAT_COM_NONE */};
    IUnknown *q = (IUnknown *)(ULONG_PTR)0xdeadbeef, *q2, *controller = NULL, *qi = NULL, *cq = NULL;
    HRESULT hr;

    setvbuf(stdout, NULL, _IONBF, 0);
    printf("exports: get %p create %p\n", get, create);
    if (!get || !create) return 1;
    hr = get(&q);
    printf("no queue: hr %#lx out %p\n", hr, q);

    hr = create(opts, &controller);
    printf("CreateDispatcherQueueController: hr %#lx controller %p\n", hr, controller);
    if (FAILED(hr)) return 1;
    {
        IUnknown *ctl;
        typedef HRESULT (STDMETHODCALLTYPE *getq_fn)(void *, IUnknown **);
        if (SUCCEEDED(controller->QueryInterface(IID_IDispatcherQueueController_, (void **)&ctl)))
        {
            ((getq_fn)(*(void ***)ctl)[6])(ctl, &cq);   /* IDispatcherQueueController::get_DispatcherQueue */
            ctl->Release();
        }
    }
    printf("controller's queue %p (refs %lu)\n", cq, cq ? refs(cq) : 0);

    q = NULL;
    hr = get(&q);
    printf("with a queue: hr %#lx out %p (refs %lu), same as the controller's: %s\n", hr, q, q ? refs(q) : 0,
           q == cq ? "yes" : "no");
    if (q && SUCCEEDED(q->QueryInterface(IID_IDispatcherQueue_, (void **)&qi)))
    {
        printf("QI IDispatcherQueue %p, same pointer: %s\n", qi, qi == q ? "yes" : "no");
        qi->Release();
    }
    q2 = NULL;
    get(&q2);
    printf("second call: out %p, refs now %lu\n", q2, q2 ? refs(q2) : 0);
    if (q2) q2->Release();
    printf("after releasing the second: refs %lu\n", q ? refs(q) : 0);
    if (q) q->Release();
    printf("after releasing the first: refs %lu\n", cq ? refs(cq) : 0);

    WaitForSingleObject(CreateThread(NULL, 0, other_thread, (void *)get, 0, NULL), INFINITE);
    if (cq) cq->Release();
    controller->Release();
    return 0;
}
