/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * Backend dispatch for native window management. ABI arguments are fixed-size
 * PE/Unix records, shared by both WoW64 architectures.
 */
#if 0
#pragma makedep unix
#endif
#include "config.h"
#include <dlfcn.h>
#include <link.h>
#include <pthread.h>
#include <time.h>
#include <stdint.h>
#include <string.h>
#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <winerror.h>
#include "wexhost_unix.h"
#include "wexwayland.h"

static pthread_mutex_t backend_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t backend_cond = PTHREAD_COND_INITIALIZER;
static const struct wm_backend_ops *backend;
enum wm_state { WM_STOPPED, WM_STARTING, WM_RUNNING, WM_STOPPING };
static enum wm_state backend_state;

static const struct wm_backend_ops *get_backend(void)
{
    const struct wm_backend_ops *ops;
    pthread_mutex_lock(&backend_mutex);
    ops = backend;
    pthread_mutex_unlock(&backend_mutex);
    return ops;
}

NTSTATUS wm_start_ex(void *args)
{
    struct wm_start_ex_params *params = args;
    struct wm_start_params start = {params->desktop};
    DWORD selected = params->backend;
    const struct wm_backend_ops *ops = NULL;

    if (selected == WEX_WM_BACKEND_AUTO)
        selected = params->desktop ? WEX_WM_BACKEND_X11 : WEX_WM_BACKEND_WAYLAND;
    if (selected == WEX_WM_BACKEND_X11) ops = &x11_wm_backend;
    /* Explicit selection enables observation/control tests. AUTO remains
     * disabled until the frame binding capability is implemented. */
    if (selected == WEX_WM_BACKEND_WAYLAND && params->backend != WEX_WM_BACKEND_AUTO)
        ops = &wayland_wm_backend;
    if (selected > WEX_WM_BACKEND_WAYLAND) params->err = ERROR_INVALID_PARAMETER;
    else if (!ops) params->err = ERROR_NOT_SUPPORTED;
    else
    {
        pthread_mutex_lock(&backend_mutex);
        while (backend_state == WM_STOPPING) pthread_cond_wait(&backend_cond, &backend_mutex);
        if (backend_state != WM_STOPPED) params->err = ERROR_ALREADY_EXISTS;
        else
        {
            backend_state = WM_STARTING;
            pthread_mutex_unlock(&backend_mutex);
            ops->start(&start);
            pthread_mutex_lock(&backend_mutex);
            params->err = start.err;
            if (!start.err) { backend = ops; backend_state = WM_RUNNING; }
            else backend_state = WM_STOPPED;
            pthread_cond_broadcast(&backend_cond);
        }
        pthread_mutex_unlock(&backend_mutex);
    }
    return STATUS_SUCCESS;
}

NTSTATUS wm_capabilities(void *args)
{
    struct wm_capabilities_params *params = args;
    const struct wm_backend_ops *ops = get_backend();
    params->backend = ops ? ops->backend : WEX_WM_BACKEND_AUTO;
    if (ops && ops->get_capabilities) return ops->get_capabilities(args);
    params->capabilities = ops ? ops->capabilities : 0;
    params->err = ops ? ERROR_SUCCESS : ERROR_NOT_READY;
    return STATUS_SUCCESS;
}

NTSTATUS wm_next_event(void *args)
{
    struct wm_next_event_params *params = args;
    const struct wm_backend_ops *ops = get_backend();
    if (ops) return ops->next_event(args);
    memset(&params->event, 0, sizeof(params->event));
    params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

#define DISPATCH(name, type, member) \
NTSTATUS name(void *args) \
{ \
    const struct wm_backend_ops *ops = get_backend(); \
    if (ops) return ops->member(args); \
    ((type *)args)->err = ERROR_NOT_READY; \
    return STATUS_SUCCESS; \
}
DISPATCH(wm_manage, struct wm_manage_params, manage)
DISPATCH(wm_configure, struct wm_window_params, configure)
DISPATCH(wm_set_state, struct wm_window_params, set_state)
DISPATCH(wm_close, struct wm_window_params, close)
DISPATCH(wm_release, struct wm_window_params, release)
DISPATCH(wm_get_title, struct wm_get_title_params, get_title)
DISPATCH(wm_get_icon, struct wm_get_icon_params, get_icon)
DISPATCH(wm_focus, struct wm_window_params, focus)

#define OPTIONAL_DISPATCH(name, params_type, op) \
NTSTATUS name(void *args) \
{ \
    const struct wm_backend_ops *ops = get_backend(); \
    if (ops && ops->op) return ops->op(args); \
    ((params_type *)args)->err = ops ? ERROR_NOT_SUPPORTED : ERROR_NOT_READY; \
    return STATUS_SUCCESS; \
}
OPTIONAL_DISPATCH(wm_thumbnails, struct wm_thumbnails_params, thumbnails)
OPTIONAL_DISPATCH(wm_peek, struct wm_peek_params, peek)
OPTIONAL_DISPATCH(wm_clock, struct wm_clock_params, clock)

/* Both producers wake the existing shared generation wait, so the wait is not a backend operation: it needs only that a
 * backend is selected (NOT_READY otherwise). Translate records explicitly; the legacy wait has no err member. No backend
 * lock is held. */
NTSTATUS wm_clock_wait(void *args)
{
    struct wm_clock_wait_params *params = args;
    struct composition_clock_wait_params request = { params->generation, params->timeout_ms };

    if (!get_backend())
    {
        params->err = ERROR_NOT_READY;
        return STATUS_SUCCESS;
    }
    composition_clock_wait( &request );
    params->generation = request.generation;
    params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

NTSTATUS wm_backend_thumbnails(void *args)
{
    struct wm_thumbnails_params *params = args;
    if (params->backend == WEX_WM_BACKEND_X11) return x11_wm_backend.thumbnails(args);
    return wm_thumbnails(args);
}

NTSTATUS wm_backend_peek(void *args)
{
    struct wm_peek_params *params = args;
    if (params->backend == WEX_WM_BACKEND_X11) return x11_wm_backend.peek(args);
    return wm_peek(args);
}

/* Identity routing is deliberate: the old bridge always sent an available XID
 * to composition, regardless of the selected WM backend. Wayland still uses
 * the selected backend, preserving NOT_READY/NOT_SUPPORTED on missing/X11 WMs.
 * get_backend releases its mutex before either backend takes its own lock. */
NTSTATUS wm_apply_effects(void *args)
{
    struct wm_apply_effects_params *params = args;
    const struct wm_backend_ops *ops = params->backend == WEX_WM_BACKEND_X11 ? &x11_wm_backend : get_backend();
    if (ops && ops->apply_effects) return ops->apply_effects(args);
    params->err = ops ? ERROR_NOT_SUPPORTED : ERROR_NOT_READY;
    return STATUS_SUCCESS;
}

/* Wine pixels -> surface units. -1 floor, 0 nearest/ties away, 1 ceil. */
INT wm_effect_coord(INT value, DWORD scale, int rounding)
{
    LONGLONG pixels = (LONGLONG)value * 1000;
    LONGLONG result = pixels / scale, remainder = pixels % scale;

    if (rounding < 0 && remainder < 0) result--;
    else if (rounding > 0 && remainder > 0) result++;
    else if (!rounding)
    {
        if (remainder * 2 >= scale) result++;
        else if (-remainder * 2 >= scale) result--;
    }
    if (result > INT32_MAX) return INT32_MAX;
    if (result < INT32_MIN) return INT32_MIN;
    return result;
}

NTSTATUS wm_native_info(void *args)
{
    struct wm_native_info_params *params = args;
    const struct wm_backend_ops *ops = get_backend();
    memset(&params->info, 0, sizeof(params->info));
    if (ops && ops->native_info) return ops->native_info(args);
    params->err = ops ? ERROR_NOT_SUPPORTED : ERROR_NOT_READY;
    return STATUS_SUCCESS;
}

/* The Wayland driver's own output list (D6 B263): the shell maps a native window's logical geometry onto Win32 pixels
 * output by output, from the same outputs the Win32 monitors come from. winewayland.so is in this process when the
 * session is Wayland and the shell runs on it; found among the loaded objects, never loaded here. */
static wex_wayland_output_origins_func origins_func;
static time_t origins_miss_time;

/* The loaded object named winewayland.so, wherever the build put it (next to this library when installed, in its own
 * directory in a build tree). */
static int find_driver_object(struct dl_phdr_info *info, size_t size, void *context)
{
    const char *name = info->dlpi_name ? strrchr(info->dlpi_name, '/') : NULL;
    void *module;

    if (!name || strcmp(name + 1, "winewayland.so")) return 0;
    if ((module = dlopen(info->dlpi_name, RTLD_NOW | RTLD_NOLOAD)))
        __atomic_store_n(&origins_func, (wex_wayland_output_origins_func)dlsym(module, WEX_WAYLAND_OUTPUT_ORIGINS_SYMBOL),
                         __ATOMIC_RELEASE);
    return 1;
}

/* Only a hit is cached. A miss (the driver not loaded yet, or an X11 driver) is looked up again at most once a second, so
 * a driver that arrives late is still found and the object list is not walked on every event. A race between callers only
 * repeats the lookup. */
static wex_wayland_output_origins_func find_output_origins(void)
{
    wex_wayland_output_origins_func func = __atomic_load_n(&origins_func, __ATOMIC_ACQUIRE);
    struct timespec now;

    if (func) return func;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (__atomic_load_n(&origins_miss_time, __ATOMIC_RELAXED) == now.tv_sec) return NULL;
    __atomic_store_n(&origins_miss_time, now.tv_sec, __ATOMIC_RELAXED);
    dl_iterate_phdr(find_driver_object, NULL);
    return __atomic_load_n(&origins_func, __ATOMIC_ACQUIRE);
}

NTSTATUS wm_output_origins(void *args)
{
    struct wm_output_origins_params *params = args;
    wex_wayland_output_origins_func func = find_output_origins();

    params->err = ERROR_NOT_SUPPORTED;
    if (func && func(params->x, params->y, &params->logical_x, &params->logical_y, &params->physical_x,
                     &params->physical_y))
        params->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

NTSTATUS wm_binding(void *args)
{
    struct wm_binding_params *params = args;
    const struct wm_backend_ops *ops = get_backend();
    memset(params->token, 0, sizeof(params->token));
    memset(params->controller, 0, sizeof(params->controller));
    if (ops && ops->binding) return ops->binding(args);
    params->err = ops ? ERROR_NOT_SUPPORTED : ERROR_NOT_READY;
    return STATUS_SUCCESS;
}

NTSTATUS wm_stop(void *args)
{
    struct wm_stop_params *params = args;
    const struct wm_backend_ops *ops;
    params->err = ERROR_SUCCESS;
    pthread_mutex_lock(&backend_mutex);
    while (backend_state == WM_STARTING || backend_state == WM_STOPPING)
        pthread_cond_wait(&backend_cond, &backend_mutex);
    if (backend_state != WM_RUNNING)
    {
        pthread_mutex_unlock(&backend_mutex);
        return STATUS_SUCCESS;
    }
    ops = backend;
    backend_state = WM_STOPPING;
    pthread_mutex_unlock(&backend_mutex);
    /* next_event must be allowed to finish while the backend wakes/joins its
     * reader. Never hold the dispatch lock across that blocking operation. */
    if (ops) ops->stop(args);
    pthread_mutex_lock(&backend_mutex);
    if (backend == ops) backend = NULL;
    backend_state = WM_STOPPED;
    pthread_cond_broadcast(&backend_cond);
    pthread_mutex_unlock(&backend_mutex);
    return STATUS_SUCCESS;
}
