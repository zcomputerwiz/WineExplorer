/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * Shared PE dispatcher for NetworkManager, UPower, logind, update service and sound server state invalidations.
 */
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include "wexhost_unix.h"

#define HOST_CHANGES (WEX_HOST_CHANGE_NETWORK | WEX_HOST_CHANGE_POWER | WEX_HOST_CHANGE_SLEEP | WEX_HOST_CHANGE_UPDATE)

static SRWLOCK lifetime = SRWLOCK_INIT, listeners_lock = SRWLOCK_INIT;
static struct listener { HWND window; UINT message; DWORD changes, generation; } listeners[16];
/* the sound server has a connection and a wait of its own (audio.c), which only listeners for it start */
static HANDLE thread, audio_thread;

static DWORD WINAPI watch_thread( void *audio )
{
    struct host_watch_params params;
    DWORD mine = audio ? WEX_HOST_CHANGE_AUDIO : HOST_CHANGES;
    NTSTATUS status;
    unsigned int i;

    for (;;)
    {
        if (audio) status = WEXHOST_CALL( audio_watch_next, &params );
        else status = WEXHOST_CALL( host_watch_next, &params );
        if (status) params.err = ERROR_NOT_SUPPORTED;
        if (params.err == ERROR_CANCELLED) break;
        AcquireSRWLockExclusive( &listeners_lock );
        for (i = 0; i < ARRAY_SIZE(listeners); i++)
            if (listeners[i].window && ((params.err ? mine : params.changes) & listeners[i].changes))
                PostMessageW( listeners[i].window, listeners[i].message,
                              ++listeners[i].generation, params.err );
        ReleaseSRWLockExclusive( &listeners_lock );
        if (params.err) break;
    }
    return 0;
}

DWORD WINAPI WexHostSubscribe( HWND window, UINT message, DWORD changes )
{
    struct init_params params = {0};
    unsigned int i;
    DWORD err = ERROR_SUCCESS;

    if (!window || message < WM_APP || !changes ||
        (changes & ~(HOST_CHANGES | WEX_HOST_CHANGE_AUDIO))) return ERROR_INVALID_PARAMETER;
    AcquireSRWLockExclusive( &lifetime );
    AcquireSRWLockExclusive( &listeners_lock );
    for (i = 0; i < ARRAY_SIZE(listeners); i++)
        if (listeners[i].window == window) { err = ERROR_ALREADY_EXISTS; goto done; }
    for (i = 0; i < ARRAY_SIZE(listeners); i++) if (!listeners[i].window) break;
    if (i == ARRAY_SIZE(listeners)) { err = ERROR_NOT_ENOUGH_MEMORY; goto done; }
    if (!thread && (changes & HOST_CHANGES))
    {
        if (__wine_init_unix_call()) { err = ERROR_NOT_SUPPORTED; goto done; }
        if (WEXHOST_CALL( host_watch_start, &params )) { err = ERROR_NOT_SUPPORTED; goto done; }
        if ((err = params.err)) goto done;
        thread = CreateThread( NULL, 0, watch_thread, NULL, 0, NULL );
        if (!thread)
        {
            err = GetLastError();
            WEXHOST_CALL( host_watch_close, &params );
            goto done;
        }
    }
    if (!audio_thread && (changes & WEX_HOST_CHANGE_AUDIO))
    {
        if (__wine_init_unix_call()) { err = ERROR_NOT_SUPPORTED; goto done; }
        if (!(audio_thread = CreateThread( NULL, 0, watch_thread, &audio_thread, 0, NULL )))
        {
            err = GetLastError();
            goto done;
        }
    }
    /* Holding listeners_lock until registration means even a signal received
     * while the initial subscription is being set up reaches this listener. */
    listeners[i].window = window;
    listeners[i].message = message;
    listeners[i].changes = changes;
    listeners[i].generation = 0;
done:
    ReleaseSRWLockExclusive( &listeners_lock );
    ReleaseSRWLockExclusive( &lifetime );
    return err;
}

void WINAPI WexHostUnsubscribe( HWND window )
{
    struct init_params params = {0};
    unsigned int i;
    DWORD wanted = 0;

    AcquireSRWLockExclusive( &lifetime );
    AcquireSRWLockExclusive( &listeners_lock );
    for (i = 0; i < ARRAY_SIZE(listeners); i++)
    {
        if (listeners[i].window == window) listeners[i].window = NULL;
        if (listeners[i].window) wanted |= listeners[i].changes;
    }
    ReleaseSRWLockExclusive( &listeners_lock );
    if (!(wanted & HOST_CHANGES) && thread)
    {
        WEXHOST_CALL( host_watch_stop, &params );
        WaitForSingleObject( thread, INFINITE );
        CloseHandle( thread );
        thread = NULL;
        WEXHOST_CALL( host_watch_close, &params );
    }
    if (!(wanted & WEX_HOST_CHANGE_AUDIO) && audio_thread)
    {
        WEXHOST_CALL( audio_watch_stop, &params );
        WaitForSingleObject( audio_thread, INFINITE );
        CloseHandle( audio_thread );
        audio_thread = NULL;
    }
    ReleaseSRWLockExclusive( &lifetime );
}
