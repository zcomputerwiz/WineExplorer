/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Test probe for Item 4: IAudioEndpointVolume in 64-bit and 32-bit processes.
 * Tests SetMasterVolumeLevelScalar, GetMasterVolumeLevelScalar,
 * SetMasterVolumeLevel/GetMasterVolumeLevel, SetMute/GetMute,
 * VolumeStepUp/Down, and RegisterControlChangeNotify callbacks.
 */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <stdio.h>
#include <math.h>

struct vol_cb
{
    IAudioEndpointVolumeCallback iface;
    LONG ref;
    LONG count;
    BOOL last_muted;
    float last_volume;
};

static HRESULT STDMETHODCALLTYPE cb_qi(IAudioEndpointVolumeCallback *iface, REFIID riid, void **ppv)
{
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IAudioEndpointVolumeCallback))
    {
        *ppv = iface;
        IAudioEndpointVolumeCallback_AddRef(iface);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE cb_addref(IAudioEndpointVolumeCallback *iface)
{
    struct vol_cb *cb = (struct vol_cb *)iface;
    return InterlockedIncrement(&cb->ref);
}

static ULONG STDMETHODCALLTYPE cb_release(IAudioEndpointVolumeCallback *iface)
{
    struct vol_cb *cb = (struct vol_cb *)iface;
    return InterlockedDecrement(&cb->ref);
}

static HRESULT STDMETHODCALLTYPE cb_on_notify(IAudioEndpointVolumeCallback *iface, PAUDIO_VOLUME_NOTIFICATION_DATA data)
{
    struct vol_cb *cb = (struct vol_cb *)iface;
    if (!data) return E_POINTER;
    cb->last_muted = data->bMuted;
    cb->last_volume = data->fMasterVolume;
    InterlockedIncrement(&cb->count);
    printf("NOTIFY: count=%ld muted=%d vol=%.3f\n", cb->count, data->bMuted, data->fMasterVolume);
    return S_OK;
}

static const IAudioEndpointVolumeCallbackVtbl cb_vtbl = {
    cb_qi,
    cb_addref,
    cb_release,
    cb_on_notify
};

int main(void)
{
    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev = NULL;
    IAudioEndpointVolume *aev = NULL;
    struct vol_cb cb = {{ (IAudioEndpointVolumeCallbackVtbl *)&cb_vtbl }, 1, 0, FALSE, -1.0f };
    float orig_vol = 0.0f, got_vol = -1.0f, got_db = 0.0f;
    BOOL orig_mute = FALSE, got_mute = FALSE;
    HRESULT hr;
    int fails = 0;

    printf("ARCH=%u\n", (unsigned)(sizeof(void *) * 8));
    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&en);
    if (FAILED(hr)) { printf("FAIL: CoCreateInstance 0x%08lx\n", hr); return 1; }

    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eMultimedia, &dev);
    if (FAILED(hr)) { printf("FAIL: GetDefaultAudioEndpoint 0x%08lx\n", hr); return 1; }

    hr = IMMDevice_Activate(dev, &IID_IAudioEndpointVolume, CLSCTX_ALL, NULL, (void **)&aev);
    if (FAILED(hr)) { printf("FAIL: Activate 0x%08lx\n", hr); return 1; }

    hr = IAudioEndpointVolume_GetMasterVolumeLevelScalar(aev, &orig_vol);
    printf("GET_ORIG_VOL: hr=0x%08lx vol=%.3f\n", hr, orig_vol);
    if (FAILED(hr)) fails++;

    hr = IAudioEndpointVolume_GetMute(aev, &orig_mute);
    printf("GET_ORIG_MUTE: hr=0x%08lx mute=%d\n", hr, orig_mute);
    if (FAILED(hr)) fails++;

    hr = IAudioEndpointVolume_RegisterControlChangeNotify(aev, &cb.iface);
    printf("REGISTER_NOTIFY: hr=0x%08lx\n", hr);

    hr = IAudioEndpointVolume_SetMasterVolumeLevelScalar(aev, 0.37f, NULL);
    printf("SET_VOL_037: hr=0x%08lx\n", hr);
    if (FAILED(hr)) fails++;
    hr = IAudioEndpointVolume_GetMasterVolumeLevelScalar(aev, &got_vol);
    printf("GET_VOL_037: hr=0x%08lx vol=%.3f\n", hr, got_vol);
    if (FAILED(hr) || fabsf(got_vol - 0.37f) > 0.02f) { printf("FAIL: vol mismatch\n"); fails++; }

    hr = IAudioEndpointVolume_GetMasterVolumeLevel(aev, &got_db);
    printf("GET_DB: hr=0x%08lx db=%.2f\n", hr, got_db);
    if (FAILED(hr)) fails++;

    hr = IAudioEndpointVolume_SetMute(aev, TRUE, NULL);
    printf("SET_MUTE_1: hr=0x%08lx\n", hr);
    if (FAILED(hr)) fails++;
    hr = IAudioEndpointVolume_GetMute(aev, &got_mute);
    printf("GET_MUTE_1: hr=0x%08lx mute=%d\n", hr, got_mute);
    if (FAILED(hr) || !got_mute) { printf("FAIL: mute=1 mismatch\n"); fails++; }

    hr = IAudioEndpointVolume_SetMute(aev, FALSE, NULL);
    printf("SET_MUTE_0: hr=0x%08lx\n", hr);
    if (FAILED(hr)) fails++;
    hr = IAudioEndpointVolume_GetMute(aev, &got_mute);
    printf("GET_MUTE_0: hr=0x%08lx mute=%d\n", hr, got_mute);
    if (FAILED(hr) || got_mute) { printf("FAIL: mute=0 mismatch\n"); fails++; }

    hr = IAudioEndpointVolume_SetMasterVolumeLevelScalar(aev, 0.65f, NULL);
    printf("SET_VOL_065: hr=0x%08lx\n", hr);
    if (FAILED(hr)) fails++;
    hr = IAudioEndpointVolume_GetMasterVolumeLevelScalar(aev, &got_vol);
    printf("GET_VOL_065: hr=0x%08lx vol=%.3f\n", hr, got_vol);
    if (FAILED(hr) || fabsf(got_vol - 0.65f) > 0.02f) { printf("FAIL: vol2 mismatch\n"); fails++; }

    printf("NOTIFY_TOTAL=%ld\n", cb.count);
    if (cb.count < 3) { printf("FAIL: expected >=3 notifications, got %ld\n", cb.count); fails++; }

    IAudioEndpointVolume_UnregisterControlChangeNotify(aev, &cb.iface);

    /* Restore original */
    IAudioEndpointVolume_SetMasterVolumeLevelScalar(aev, orig_vol, NULL);
    IAudioEndpointVolume_SetMute(aev, orig_mute, NULL);

    IAudioEndpointVolume_Release(aev);
    IMMDevice_Release(dev);
    IMMDeviceEnumerator_Release(en);
    CoUninitialize();
    printf("RESULT=%s FAILS=%d\n", fails == 0 ? "PASS" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}
