/*
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 *
 * Build (MSVC): cl dxgi_ownership_probe.c d3d10_1.lib d3d11.lib d3d12.lib dxgi.lib dxguid.lib
 */
/* Black-box probe of DXGI output ownership (IDXGIOutput::TakeOwnership/ReleaseOwnership) with several factories
 * and devices. Prints raw values only. Does not create swap chains or change display modes; every ownership is
 * released or dropped with its object before the next case. */
#define COBJMACROS
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <winternl.h>
#include <stdio.h>
#include <d3d10_1.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dkmthk.h>

typedef NTSTATUS (WINAPI *pfn_check)(const D3DKMT_CHECKVIDPNEXCLUSIVEOWNERSHIP *);
typedef NTSTATUS (WINAPI *pfn_open)(D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME *);
typedef NTSTATUS (WINAPI *pfn_close)(const D3DKMT_CLOSEADAPTER *);

static pfn_check pCheck;
static pfn_open pOpen;
static pfn_close pClose;
static D3DKMT_CHECKVIDPNEXCLUSIVEOWNERSHIP check_desc;

/* Ownership changes are not immediate: poll for up to 1 s, return the last status. */
static NTSTATUS owner_status(void)
{
    NTSTATUS status = pCheck(&check_desc), first = status;
    unsigned int t;

    for (t = 0; t < 10; ++t)
    {
        Sleep(100);
        status = pCheck(&check_desc);
    }
    if (status != first)
        printf("    (status moved from %#lx)\n", first);
    return status;
}

static const char *status_name(NTSTATUS s)
{
    if (s == STATUS_SUCCESS) return "free";
    if (s == STATUS_GRAPHICS_PRESENT_OCCLUDED) return "OWNED (occluded)";
    return "other";
}

#define REPORT_HR(what, hr) printf("  %-58s hr %#lx\n", what, (unsigned long)(hr))
#define REPORT_STATUS(what) do { NTSTATUS s_ = owner_status(); \
        printf("  %-58s status %#lx %s\n", what, (unsigned long)s_, status_name(s_)); } while (0)

/* The first hardware adapter of a new factory that has an output. */
static BOOL get_adapter_with_output(IDXGIFactory **factory, IDXGIAdapter **adapter, IDXGIOutput **output)
{
    unsigned int i;

    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)factory)))
        return FALSE;
    for (i = 0; IDXGIFactory_EnumAdapters(*factory, i, adapter) == S_OK; ++i)
    {
        if (IDXGIAdapter_EnumOutputs(*adapter, 0, output) == S_OK)
            return TRUE;
        IDXGIAdapter_Release(*adapter);
    }
    IDXGIFactory_Release(*factory);
    return FALSE;
}

static IDXGIDevice *create_device(IDXGIAdapter *adapter)
{
    IDXGIDevice *dxgi_device;
    ID3D10Device1 *device;
    HRESULT hr;

    hr = D3D10CreateDevice1(adapter, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_FEATURE_LEVEL_10_0,
            D3D10_1_SDK_VERSION, &device);
    if (FAILED(hr))
    {
        printf("  D3D10CreateDevice1 failed, hr %#lx\n", hr);
        return NULL;
    }
    ID3D10Device1_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi_device);
    ID3D10Device1_Release(device);
    return dxgi_device;
}

/* A: two factories, a device each (Wine's test_output_ownership_factories). */
static void case_two_factories(void)
{
    IDXGIFactory *f[2]; IDXGIAdapter *a[2]; IDXGIOutput *o[2]; IDXGIDevice *d[2];
    unsigned int i;

    printf("A: two factories, one device each\n");
    for (i = 0; i < 2; ++i)
    {
        if (!get_adapter_with_output(&f[i], &a[i], &o[i]) || !(d[i] = create_device(a[i])))
        {
            printf("  SKIP\n");
            return;
        }
    }
    REPORT_STATUS("before");
    REPORT_HR("A1 factory 1 Take(dev1, exclusive)", IDXGIOutput_TakeOwnership(o[0], (IUnknown *)d[0], TRUE));
    REPORT_STATUS("after A1");
    REPORT_HR("A2 factory 2 Take(dev2, exclusive)", IDXGIOutput_TakeOwnership(o[1], (IUnknown *)d[1], TRUE));
    REPORT_STATUS("after A2");
    IDXGIOutput_ReleaseOwnership(o[1]);
    REPORT_STATUS("after factory 2 Release");
    IDXGIOutput_ReleaseOwnership(o[0]);
    REPORT_STATUS("after factory 1 Release");
    REPORT_HR("A3 factory 1 Take(dev1, exclusive) again", IDXGIOutput_TakeOwnership(o[0], (IUnknown *)d[0], TRUE));
    REPORT_STATUS("after A3");
    IDXGIOutput_Release(o[0]); IDXGIAdapter_Release(a[0]); IDXGIFactory_Release(f[0]);
    printf("  device 1 refcount after its release: %lu\n", IDXGIDevice_Release(d[0]));
    REPORT_STATUS("after factory 1 and device 1 are released, never ReleaseOwnership");
    REPORT_HR("A4 factory 2 Take(dev2, exclusive)", IDXGIOutput_TakeOwnership(o[1], (IUnknown *)d[1], TRUE));
    IDXGIOutput_ReleaseOwnership(o[1]);
    REPORT_STATUS("after A4 + Release");
    IDXGIOutput_Release(o[1]); IDXGIAdapter_Release(a[1]); IDXGIFactory_Release(f[1]); IDXGIDevice_Release(d[1]);
}

/* B: one factory, two devices on the same adapter (the reviewer's device-keyed question). */
static void case_one_factory_two_devices(void)
{
    IDXGIFactory *f; IDXGIAdapter *a; IDXGIOutput *o, *o2; IDXGIDevice *d[2];
    HRESULT hr;

    printf("B: one factory, two devices\n");
    if (!get_adapter_with_output(&f, &a, &o) || !(d[0] = create_device(a)) || !(d[1] = create_device(a)))
    {
        printf("  SKIP\n");
        return;
    }
    REPORT_STATUS("before");
    REPORT_HR("B1 Take(dev1, exclusive)", IDXGIOutput_TakeOwnership(o, (IUnknown *)d[0], TRUE));
    REPORT_STATUS("after B1");
    REPORT_HR("B2 same output object, Take(dev2, exclusive)", IDXGIOutput_TakeOwnership(o, (IUnknown *)d[1], TRUE));
    REPORT_STATUS("after B2");
    hr = IDXGIAdapter_EnumOutputs(a, 0, &o2);
    REPORT_HR("B3 second output object, same factory, Take(dev2, exclusive)",
            hr == S_OK ? IDXGIOutput_TakeOwnership(o2, (IUnknown *)d[1], TRUE) : hr);
    REPORT_STATUS("after B3");
    REPORT_HR("B4 Take(dev1, exclusive) again", IDXGIOutput_TakeOwnership(o, (IUnknown *)d[0], TRUE));
    REPORT_STATUS("after B4");
    if (hr == S_OK)
    {
        IDXGIOutput_ReleaseOwnership(o2);
        REPORT_STATUS("after Release on the second output object");
        IDXGIOutput_Release(o2);
    }
    IDXGIOutput_ReleaseOwnership(o);
    REPORT_STATUS("after Release on the first output object");

    /* Does ownership go with the device? Take with dev1, then destroy dev1 while the factory lives. */
    REPORT_HR("B5 Take(dev1, exclusive)", IDXGIOutput_TakeOwnership(o, (IUnknown *)d[0], TRUE));
    REPORT_STATUS("after B5");
    printf("  device 1 refcount after its release: %lu\n", IDXGIDevice_Release(d[0]));
    REPORT_STATUS("after device 1 is destroyed, factory and output kept");
    REPORT_HR("B6 Take(dev2, exclusive)", IDXGIOutput_TakeOwnership(o, (IUnknown *)d[1], TRUE));
    REPORT_STATUS("after B6");
    IDXGIOutput_ReleaseOwnership(o);
    REPORT_STATUS("after Release");
    IDXGIOutput_Release(o); IDXGIAdapter_Release(a); IDXGIFactory_Release(f); IDXGIDevice_Release(d[1]);
}

/* C: shared (non-exclusive) ownership in two factories. */
static void case_shared(void)
{
    IDXGIFactory *f[2]; IDXGIAdapter *a[2]; IDXGIOutput *o[2]; IDXGIDevice *d[2];
    unsigned int i;

    printf("C: shared ownership\n");
    for (i = 0; i < 2; ++i)
    {
        if (!get_adapter_with_output(&f[i], &a[i], &o[i]) || !(d[i] = create_device(a[i])))
        {
            printf("  SKIP\n");
            return;
        }
    }
    REPORT_HR("C1 factory 1 Take(dev1, shared)", IDXGIOutput_TakeOwnership(o[0], (IUnknown *)d[0], FALSE));
    REPORT_STATUS("after C1");
    REPORT_HR("C2 factory 2 Take(dev2, shared)", IDXGIOutput_TakeOwnership(o[1], (IUnknown *)d[1], FALSE));
    REPORT_STATUS("after C2");
    REPORT_HR("C3 factory 2 Take(dev2, exclusive)", IDXGIOutput_TakeOwnership(o[1], (IUnknown *)d[1], TRUE));
    REPORT_STATUS("after C3");
    IDXGIOutput_ReleaseOwnership(o[1]);
    IDXGIOutput_ReleaseOwnership(o[0]);
    REPORT_STATUS("after both Release");
    for (i = 0; i < 2; ++i)
    {
        IDXGIOutput_Release(o[i]); IDXGIAdapter_Release(a[i]); IDXGIFactory_Release(f[i]); IDXGIDevice_Release(d[i]);
    }
}

/* D: control, ownership taken directly with D3DKMTSetVidPnSourceOwner, then a DXGI take while it is held. */
typedef NTSTATUS (WINAPI *pfn_create_device)(D3DKMT_CREATEDEVICE *);
typedef NTSTATUS (WINAPI *pfn_destroy_device)(const D3DKMT_DESTROYDEVICE *);
typedef NTSTATUS (WINAPI *pfn_set_owner)(const D3DKMT_SETVIDPNSOURCEOWNER *);

static void case_kmt_control(D3DKMT_HANDLE kmt_adapter, D3DDDI_VIDEO_PRESENT_SOURCE_ID source)
{
    HMODULE gdi32 = GetModuleHandleA("gdi32.dll");
    pfn_create_device pCreateDevice = (pfn_create_device)GetProcAddress(gdi32, "D3DKMTCreateDevice");
    pfn_destroy_device pDestroyDevice = (pfn_destroy_device)GetProcAddress(gdi32, "D3DKMTDestroyDevice");
    pfn_set_owner pSetOwner = (pfn_set_owner)GetProcAddress(gdi32, "D3DKMTSetVidPnSourceOwner");
    D3DKMT_VIDPNSOURCEOWNER_TYPE type = D3DKMT_VIDPNSOURCEOWNER_EXCLUSIVE;
    D3DKMT_CREATEDEVICE create_desc = {0};
    D3DKMT_DESTROYDEVICE destroy_desc = {0};
    D3DKMT_SETVIDPNSOURCEOWNER owner_desc = {0};
    IDXGIFactory *f; IDXGIAdapter *a; IDXGIOutput *o; IDXGIDevice *d;
    NTSTATUS status;

    printf("D: control, D3DKMTSetVidPnSourceOwner directly\n");
    if (!pCreateDevice || !pDestroyDevice || !pSetOwner)
    {
        printf("  SKIP\n");
        return;
    }
    create_desc.hAdapter = kmt_adapter;
    status = pCreateDevice(&create_desc);
    printf("  D3DKMTCreateDevice status %#lx\n", status);
    if (status)
        return;
    owner_desc.hDevice = create_desc.hDevice;
    owner_desc.pType = &type;
    owner_desc.pVidPnSourceId = &source;
    owner_desc.VidPnSourceCount = 1;
    status = pSetOwner(&owner_desc);
    printf("  D1 SetVidPnSourceOwner(EXCLUSIVE)                         status %#lx\n", status);
    REPORT_STATUS("after D1");
    if (get_adapter_with_output(&f, &a, &o) && (d = create_device(a)))
    {
        REPORT_HR("D2 DXGI Take(exclusive) while D3DKMT owns", IDXGIOutput_TakeOwnership(o, (IUnknown *)d, TRUE));
        IDXGIOutput_ReleaseOwnership(o);
        REPORT_STATUS("after D2 + DXGI Release");
        IDXGIOutput_Release(o); IDXGIAdapter_Release(a); IDXGIFactory_Release(f); IDXGIDevice_Release(d);
    }
    owner_desc.pType = NULL;
    owner_desc.pVidPnSourceId = NULL;
    owner_desc.VidPnSourceCount = 0;
    status = pSetOwner(&owner_desc);
    printf("  D3 SetVidPnSourceOwner(unowned)                           status %#lx\n", status);
    REPORT_STATUS("after D3");
    destroy_desc.hDevice = create_desc.hDevice;
    pDestroyDevice(&destroy_desc);
}

/* E: argument handling: NULL, an object that is not a device, Direct3D 11 and 12 devices, release without take. */
static void report_take(IDXGIOutput *o, IUnknown *device, BOOL exclusive, const char *what)
{
    REPORT_HR(what, IDXGIOutput_TakeOwnership(o, device, exclusive));
    REPORT_STATUS("  status");
    IDXGIOutput_ReleaseOwnership(o);
}

static void case_arguments(void)
{
    D3D12_COMMAND_QUEUE_DESC queue_desc = {D3D12_COMMAND_LIST_TYPE_DIRECT};
    IDXGIFactory *f; IDXGIAdapter *a; IDXGIOutput *o; IDXGIDevice *d;
    ID3D12CommandQueue *queue;
    ID3D11Device *d3d11;
    ID3D12Device *d3d12;
    HRESULT hr;

    printf("E: arguments\n");
    if (!get_adapter_with_output(&f, &a, &o) || !(d = create_device(a)))
    {
        printf("  SKIP\n");
        return;
    }
    IDXGIOutput_ReleaseOwnership(o);
    REPORT_STATUS("E0 ReleaseOwnership without a take");
    report_take(o, NULL, FALSE, "E1 Take(NULL, shared)");
    report_take(o, NULL, TRUE, "E2 Take(NULL, exclusive)");
    report_take(o, (IUnknown *)f, TRUE, "E3 Take(factory, exclusive)");
    report_take(o, (IUnknown *)o, FALSE, "E4 Take(output, shared)");
    report_take(o, (IUnknown *)d, FALSE, "E5 Take(d3d10 device, shared)");
    hr = IDXGIOutput_TakeOwnership(o, (IUnknown *)d, TRUE);
    REPORT_HR("E6 Take(d3d10 device, exclusive)", hr);
    REPORT_HR("E7 same again while held", IDXGIOutput_TakeOwnership(o, (IUnknown *)d, TRUE));
    IDXGIOutput_ReleaseOwnership(o);

    hr = D3D11CreateDevice(a, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &d3d11, NULL, NULL);
    if (SUCCEEDED(hr))
    {
        report_take(o, (IUnknown *)d3d11, TRUE, "E8 Take(d3d11 device, exclusive)");
        report_take(o, (IUnknown *)d3d11, FALSE, "E9 Take(d3d11 device, shared)");
        ID3D11Device_Release(d3d11);
    }
    else
        printf("  D3D11CreateDevice hr %#lx\n", hr);

    hr = D3D12CreateDevice((IUnknown *)a, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&d3d12);
    if (SUCCEEDED(hr))
    {
        report_take(o, (IUnknown *)d3d12, TRUE, "E10 Take(d3d12 device, exclusive)");
        if (SUCCEEDED(ID3D12Device_CreateCommandQueue(d3d12, &queue_desc, &IID_ID3D12CommandQueue, (void **)&queue)))
        {
            report_take(o, (IUnknown *)queue, TRUE, "E11 Take(d3d12 queue, exclusive)");
            report_take(o, (IUnknown *)queue, FALSE, "E12 Take(d3d12 queue, shared)");
            ID3D12CommandQueue_Release(queue);
        }
        ID3D12Device_Release(d3d12);
    }
    else
        printf("  D3D12CreateDevice hr %#lx\n", hr);

    IDXGIOutput_Release(o); IDXGIAdapter_Release(a); IDXGIFactory_Release(f); IDXGIDevice_Release(d);
}

int main(void)
{
    D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME open_desc;
    D3DKMT_CLOSEADAPTER close_desc;
    DXGI_ADAPTER_DESC adapter_desc;
    DXGI_OUTPUT_DESC output_desc;
    HMODULE gdi32 = GetModuleHandleA("gdi32.dll");
    IDXGIFactory *f; IDXGIAdapter *a; IDXGIOutput *o;

    printf("ownprobe2, %u-bit\n", (unsigned int)(sizeof(void *) * 8));
    pCheck = (pfn_check)GetProcAddress(gdi32, "D3DKMTCheckVidPnExclusiveOwnership");
    pOpen = (pfn_open)GetProcAddress(gdi32, "D3DKMTOpenAdapterFromGdiDisplayName");
    pClose = (pfn_close)GetProcAddress(gdi32, "D3DKMTCloseAdapter");
    if (!pCheck || !pOpen || !pClose || !get_adapter_with_output(&f, &a, &o))
    {
        printf("SKIP: no D3DKMT or no adapter with an output\n");
        return 2;
    }
    IDXGIAdapter_GetDesc(a, &adapter_desc);
    IDXGIOutput_GetDesc(o, &output_desc);
    printf("adapter: %ls, output: %ls\n", adapter_desc.Description, output_desc.DeviceName);
    lstrcpyW(open_desc.DeviceName, output_desc.DeviceName);
    if (pOpen(&open_desc))
    {
        printf("SKIP: D3DKMTOpenAdapterFromGdiDisplayName failed\n");
        return 2;
    }
    check_desc.hAdapter = open_desc.hAdapter;
    check_desc.VidPnSourceId = open_desc.VidPnSourceId;
    IDXGIOutput_Release(o); IDXGIAdapter_Release(a); IDXGIFactory_Release(f);

    case_two_factories();
    case_one_factory_two_devices();
    case_shared();
    case_kmt_control(open_desc.hAdapter, open_desc.VidPnSourceId);
    case_arguments();

    REPORT_STATUS("end");
    close_desc.hAdapter = open_desc.hAdapter;
    pClose(&close_desc);
    printf("done\n");
    return 0;
}
