/*
 * WineExplorer host services - the frame clock of DwmFlush, shared by both window-manager backends
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/* The shell maps one shared page (struct dwm_clock_page, wine/dwm_protocol.h) and hands it to the Unix side with
 * WexWmSetClock. The selected backend writes it, and a Wine thread of the shell waits for a change here and pulses the
 * Win32 event. This file owns the page writes and the wait; a backend only says when a frame was composed
 * (wex_clock_tick) and when its clock ends (wex_clock_stop). The contract (docs/FRAME_CLOCK_NOTE.md):
 *  - a tick is one composed frame of the output(s) the backend follows (the X11 composer: one paint of the screen; the
 *    Wayland backend: one frame event of the compositor's primary output);
 *  - the frame counter of a page increases by one per tick and starts again with a new page;
 *  - DWM_CLOCK_COMPOSED is cleared, and the waiters are woken, when composition goes off, the compositor goes away or
 *    the page is replaced (wex_clock_stop);
 *  - a waiter returns after its timeout with an unchanged generation when no frame comes: the caller (dwm_bridge's wait
 *    thread, dwmapi's DwmFlush fallback) decides what that means.
 * The backends call these under their own mutex: writers and the detach of a page are serialized by the caller. */
#if 0
#pragma makedep unix
#endif

#include "config.h"
#include <pthread.h>
#include <time.h>
#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include "winternl.h"
#include "wine/debug.h"
#include "wine/dwm_protocol.h"
#include "wexhost_unix.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

static pthread_mutex_t clock_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t clock_cond = PTHREAD_COND_INITIALIZER;
static UINT64 clock_generation;

/* The acquire on the odd transition also keeps the following field stores after it (a reader retries on an odd or
 * changed sequence number). */
static void clock_publish( struct dwm_clock_page *page, UINT32 flags, UINT64 frame, INT64 qpc )
{
    __atomic_add_fetch( &page->seq, 1, __ATOMIC_ACQ_REL );
    page->flags = flags;
    page->frame = frame;
    page->qpc_composed = qpc;
    __atomic_add_fetch( &page->seq, 1, __ATOMIC_RELEASE );
}

/* Wakes the waiters below: something changed (a frame, the end of the clock, a new page) */
void wex_clock_wake(void)
{
    pthread_mutex_lock( &clock_mutex );
    clock_generation++;
    pthread_cond_broadcast( &clock_cond );
    pthread_mutex_unlock( &clock_mutex );
}

/* A frame's time in QPC units from its CLOCK_MONOTONIC time in ns (Wayland's frame event, X Present's UST). QPC is
 * that clock in 100 ns ticks (ntdll's monotonic_counter), so the age of the frame at this moment, taken from the two
 * clocks, moves the stamp back from the QPC read here. This does not depend on either clock's origin. A time in the
 * future, or more than a second old (another clock or machine, a stalled reader), is not trusted: the stamp is then
 * the time of the call. */
INT64 wex_clock_qpc( INT64 monotonic_ns )
{
    LARGE_INTEGER now, frequency;
    struct timespec ts;
    INT64 now_ns, age_ns;
    NtQueryPerformanceCounter( &now, &frequency );
    clock_gettime( CLOCK_MONOTONIC, &ts );
    now_ns = (INT64)ts.tv_sec * 1000000000 + ts.tv_nsec;
    age_ns = now_ns - monotonic_ns;
    if (age_ns < 0 || age_ns > 1000000000 || !frequency.QuadPart) return now.QuadPart;
    return now.QuadPart - age_ns * frequency.QuadPart / 1000000000;
}

/* One composed frame: the count goes up by one, the stamp is the frame's time in QPC units (100 ns, CLOCK_MONOTONIC,
 * ntdll's monotonic_counter), which never goes back; the waiters are woken. */
void wex_clock_tick( struct dwm_clock_page *page, INT64 qpc )
{
    if (!page) return;
    if (qpc < page->qpc_composed) qpc = page->qpc_composed;
    clock_publish( page, page->flags | DWM_CLOCK_COMPOSED, page->frame + 1, qpc );
    wex_clock_wake();
}

/* The page stops claiming composed frames: composition went off, the compositor is gone, or another page replaces it.
 * The frame count and stamp stay as they were; the waiters are woken once. */
void wex_clock_stop( struct dwm_clock_page *page )
{
    if (page) clock_publish( page, page->flags & ~DWM_CLOCK_COMPOSED, page->frame, page->qpc_composed );
    wex_clock_wake();
}

/* On a Wine thread of the shell: returns once the generation differs from the one given, or after timeout_ms. */
NTSTATUS composition_clock_wait( void *args )
{
    struct composition_clock_wait_params *params = args;
    struct timespec deadline;

    clock_gettime( CLOCK_REALTIME, &deadline );
    deadline.tv_sec += params->timeout_ms / 1000;
    deadline.tv_nsec += (params->timeout_ms % 1000) * 1000000;
    if (deadline.tv_nsec >= 1000000000) { deadline.tv_sec++; deadline.tv_nsec -= 1000000000; }
    pthread_mutex_lock( &clock_mutex );
    while (clock_generation == params->generation)
        if (pthread_cond_timedwait( &clock_cond, &clock_mutex, &deadline )) break;
    params->generation = clock_generation;
    pthread_mutex_unlock( &clock_mutex );
    return STATUS_SUCCESS;
}
