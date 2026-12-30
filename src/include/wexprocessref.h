/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#ifndef WEXPROCESSREF_H
#define WEXPROCESSREF_H

#include <windows.h>
#include <unknwn.h>

/* The reference to the process (SHSetInstanceExplorer): what still copies or deletes files for a window holds one. shell32 works in the
 * background only in a process that has it (run_in_background). A window can be closed meanwhile; its process ends after the work. */

void WINAPI SHSetInstanceExplorer(IUnknown *);

static LONG process_refs;
static DWORD process_ref_thread;

static HRESULT WINAPI process_ref_QueryInterface(IUnknown *iface, REFIID iid, void **out)
{
    *out = IsEqualGUID(iid, &IID_IUnknown) ? iface : NULL;
    if (!*out) return E_NOINTERFACE;
    IUnknown_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI process_ref_AddRef(IUnknown *iface)
{
    return InterlockedIncrement(&process_refs);
}

static ULONG WINAPI process_ref_Release(IUnknown *iface)
{
    LONG refs = InterlockedDecrement(&process_refs);

    if (!refs) PostThreadMessageW(process_ref_thread, WM_NULL, 0, 0);
    return refs;
}

static const IUnknownVtbl process_ref_vtbl = { process_ref_QueryInterface, process_ref_AddRef, process_ref_Release };
static IUnknown process_ref = { &process_ref_vtbl };

/* on the process' main thread */
static inline void set_process_ref(void)
{
    process_ref_thread = GetCurrentThreadId();
    SHSetInstanceExplorer(&process_ref);
}

/* on the same thread, when its windows are closed */
static inline void wait_for_process_refs(void)
{
    MSG msg;

    /* not even WM_QUIT ends it */
    while (InterlockedCompareExchange(&process_refs, 0, 0) && GetMessageW(&msg, NULL, 0, 0) >= 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

#endif
