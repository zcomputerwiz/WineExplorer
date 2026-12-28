/*
 * WineExplorer host services - how long nobody has used the computer, and when the monitor turns off (X11)
 *
 * Copyright 2026 WineExplorer contributors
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

/* The X server counts input of every program, Linux ones included, which Wine's GetLastInputInfo does not: its SYNC
 * extension has the counter IDLETIME (libXext, which winex11 needs anyway; libXss is not needed for it). DPMS turns the
 * monitor off by the server's own count. A Wayland session has neither: ERROR_NOT_SUPPORTED.
 * With libXss the monitor is held by XScreenSaverSuspend: the server forgets it when the shell ends, and other programs may
 * hold the monitor at the same time. Without libXss DPMS is off meanwhile. */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <pthread.h>
#ifdef SONAME_LIBX11
#include <X11/Xlib.h>
#include <X11/extensions/sync.h>
#undef Status
#undef ControlMask
#endif

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winternl.h>
#include "wine/debug.h"
#include "wine/server.h"
#include "wexhost_unix.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

#ifdef SONAME_LIBX11

#define X11_FUNCS \
    FUNC(XOpenDisplay) FUNC(XSync) FUNC(XResetScreenSaver)
#define XEXT_FUNCS \
    FUNC(XSyncQueryExtension) FUNC(XSyncInitialize) FUNC(XSyncQueryCounter) FUNC(XSyncListSystemCounters) \
    FUNC(XSyncFreeSystemCounterList)
#define FUNC(name) static typeof(name) *p##name;
X11_FUNCS
XEXT_FUNCS
#undef FUNC
/* X11/extensions/dpms.h defines BOOL, which windef.h has too */
static Bool (*pDPMSQueryExtension)( Display *, int *, int * );
static Bool (*pDPMSCapable)( Display * );
static int (*pDPMSEnable)( Display * );
static int (*pDPMSDisable)( Display * );
static int (*pDPMSSetTimeouts)( Display *, unsigned short, unsigned short, unsigned short );
/* libXss, optional */
static Bool (*pXScreenSaverQueryExtension)( Display *, int *, int * );
static void (*pXScreenSaverSuspend)( Display *, Bool );

static pthread_once_t load_once = PTHREAD_ONCE_INIT;
static BOOL loaded;
static pthread_mutex_t idle_mutex = PTHREAD_MUTEX_INITIALIZER;
static Display *display;            /* our own connection, kept: the shell asks twice a minute */
static XSyncCounter idle_counter;   /* None without one */
static BOOL has_dpms, has_suspend;
static unsigned short dpms_seconds;   /* what monitor_timeout_set was told */
static BOOL held;

static void load_libraries( void )
{
    void *x11 = dlopen( SONAME_LIBX11, RTLD_NOW ), *xext = dlopen( "libXext.so.6", RTLD_NOW );
    void *xss = dlopen( "libXss.so.1", RTLD_NOW );

    if (!x11 || !xext) return;
#define FUNC(name) if (!(p##name = dlsym( x11, #name ))) return;
    X11_FUNCS
#undef FUNC
#define FUNC(name) if (!(p##name = dlsym( xext, #name ))) return;
    XEXT_FUNCS
    FUNC(DPMSQueryExtension) FUNC(DPMSCapable) FUNC(DPMSEnable) FUNC(DPMSDisable) FUNC(DPMSSetTimeouts)
#undef FUNC
    if (xss)
    {
        pXScreenSaverQueryExtension = dlsym( xss, "XScreenSaverQueryExtension" );
        pXScreenSaverSuspend = dlsym( xss, "XScreenSaverSuspend" );
    }
    loaded = TRUE;
}

/* idle_mutex held */
static BOOL connect_display( void )
{
    XSyncSystemCounter *counters;
    int event, error, major, minor, count, i;

    if (display) return TRUE;
    /* Xwayland neither sees all input nor owns the monitors */
    if (getenv( "WAYLAND_DISPLAY" )) return FALSE;
    pthread_once( &load_once, load_libraries );
    if (!loaded || !(display = pXOpenDisplay( NULL ))) return FALSE;
    if (pXSyncQueryExtension( display, &event, &error ) && pXSyncInitialize( display, &major, &minor ) &&
        (counters = pXSyncListSystemCounters( display, &count )))
    {
        for (i = 0; i < count; i++) if (!strcmp( counters[i].name, "IDLETIME" )) idle_counter = counters[i].counter;
        pXSyncFreeSystemCounterList( counters );
    }
    has_dpms = pDPMSQueryExtension( display, &event, &error ) && pDPMSCapable( display );
    has_suspend = pXScreenSaverQueryExtension && pXScreenSaverSuspend && pXScreenSaverQueryExtension( display, &event, &error );
    TRACE( "idle counter %lx, DPMS %d, suspend %d\n", idle_counter, has_dpms, has_suspend );
    return TRUE;
}

NTSTATUS idle_get( void *args )
{
    struct idle_get_params *params = args;
    XSyncValue value;
    UINT64 idle;

    params->idle = 0;
    params->monitor_off = FALSE;
    params->err = ERROR_NOT_SUPPORTED;
    pthread_mutex_lock( &idle_mutex );
    if (connect_display())
    {
        params->monitor_off = has_dpms;
        if (idle_counter && pXSyncQueryCounter( display, idle_counter, &value ))
        {
            idle = ((UINT64)(unsigned int)value.hi << 32) | value.lo;
            params->idle = min( idle, 0xffffffff );
            params->err = ERROR_SUCCESS;
        }
    }
    pthread_mutex_unlock( &idle_mutex );
    return STATUS_SUCCESS;
}

NTSTATUS idle_reset( void *args )
{
    struct power_hold_params *params = args;

    params->err = ERROR_NOT_SUPPORTED;
    pthread_mutex_lock( &idle_mutex );
    if (connect_display())
    {
        pXResetScreenSaver( display );
        pXSync( display, False );
        params->err = ERROR_SUCCESS;
    }
    pthread_mutex_unlock( &idle_mutex );
    return STATUS_SUCCESS;
}

/* idle_mutex held */
static void set_dpms( unsigned short seconds )
{
    /* the session script turned DPMS off (xset -dpms), so that nothing blanks without a power scheme */
    if (seconds)
    {
        pDPMSEnable( display );
        pDPMSSetTimeouts( display, seconds, seconds, seconds );
    }
    else pDPMSDisable( display );
    pXSync( display, False );
}

NTSTATUS monitor_timeout_set( void *args )
{
    struct monitor_timeout_params *params = args;

    params->err = ERROR_NOT_SUPPORTED;
    pthread_mutex_lock( &idle_mutex );
    if (connect_display() && has_dpms)
    {
        dpms_seconds = min( params->seconds, 65535 );
        if (!held || has_suspend) set_dpms( dpms_seconds );
        params->err = ERROR_SUCCESS;
    }
    pthread_mutex_unlock( &idle_mutex );
    return STATUS_SUCCESS;
}

NTSTATUS monitor_hold( void *args )
{
    struct power_hold_params *params = args;
    BOOL hold = !!params->hold;

    params->err = ERROR_NOT_SUPPORTED;
    pthread_mutex_lock( &idle_mutex );
    if (connect_display() && (has_suspend || has_dpms))
    {
        if (hold != held)   /* the X server counts the calls */
        {
            held = hold;
            if (!has_suspend) set_dpms( hold ? 0 : dpms_seconds );
            else
            {
                pXScreenSaverSuspend( display, hold );
                pXSync( display, False );
            }
        }
        params->err = ERROR_SUCCESS;
    }
    pthread_mutex_unlock( &idle_mutex );
    return STATUS_SUCCESS;
}

#else /* SONAME_LIBX11 */

NTSTATUS idle_reset( void *args )
{
    ((struct power_hold_params *)args)->err = ERROR_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

NTSTATUS monitor_hold( void *args )
{
    ((struct power_hold_params *)args)->err = ERROR_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

NTSTATUS idle_get( void *args )
{
    struct idle_get_params *params = args;

    params->idle = 0;
    params->monitor_off = FALSE;
    params->err = ERROR_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

NTSTATUS monitor_timeout_set( void *args )
{
    ((struct monitor_timeout_params *)args)->err = ERROR_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

#endif

/* the requests of the Windows programs in this session, which the wineserver keeps */
NTSTATUS execution_state_get( void *args )
{
    struct execution_state_params *params = args;
    NTSTATUS status;

    SERVER_START_REQ( get_session_execution_state )
    {
        req->open_event = params->open_event;
        status = wine_server_call( req );
        params->state = reply->state;
        params->display_count = reply->display_seq;
        params->system_count = reply->system_seq;
        params->event = reply->event;
    }
    SERVER_END_REQ;
    params->err = status ? ERROR_GEN_FAILURE : params->open_event && !params->event ? ERROR_OUTOFMEMORY : ERROR_SUCCESS;
    return STATUS_SUCCESS;
}
