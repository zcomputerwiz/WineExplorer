/*
 * WineExplorer host services - the sound server: devices, volumes, the programs' streams, change notification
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

/* The pulse client library speaks to PipeWire (pipewire-pulse) and to PulseAudio alike, and winepulse.drv, which plays the
 * sound, needs it anyway. It is loaded at run time: without it, or without a server, every call says ERROR_NOT_SUPPORTED.
 * Two connections: one for the calls, driven only during a call and under audio_mutex, and one that is subscribed to the
 * changes and belongs to the PE watch thread (hostwatch.c). */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <poll.h>
#include <pthread.h>
#include <dlfcn.h>
#include <sys/eventfd.h>
/* configure checks this header for winepulse.drv but leaves no macro in config.h */
#ifdef __has_include
# if __has_include(<pulse/pulseaudio.h>)
#  include <pulse/pulseaudio.h>
#  define USE_PULSE
# endif
#endif

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include "wine/debug.h"
#include "wexhost_unix.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

#ifdef USE_PULSE

#define AUDIO_TIMEOUT 3000   /* ms a call may wait for the server: the callers are user interface threads */
#define AUDIO_RETRY  10000   /* ms between two looks for a server that is not there or hangs */

#define PULSE_FUNCS \
    DO_FUNC( pa_channel_map_can_balance ) \
    DO_FUNC( pa_context_connect ) \
    DO_FUNC( pa_context_disconnect ) \
    DO_FUNC( pa_context_errno ) \
    DO_FUNC( pa_context_get_card_info_list ) \
    DO_FUNC( pa_context_get_server_info ) \
    DO_FUNC( pa_context_get_sink_info_list ) \
    DO_FUNC( pa_context_get_sink_input_info_list ) \
    DO_FUNC( pa_context_get_source_info_list ) \
    DO_FUNC( pa_context_get_state ) \
    DO_FUNC( pa_context_new ) \
    DO_FUNC( pa_context_set_card_profile_by_index ) \
    DO_FUNC( pa_context_set_default_sink ) \
    DO_FUNC( pa_context_set_default_source ) \
    DO_FUNC( pa_context_set_sink_input_mute ) \
    DO_FUNC( pa_context_set_sink_input_volume ) \
    DO_FUNC( pa_context_set_sink_mute_by_index ) \
    DO_FUNC( pa_context_set_sink_port_by_index ) \
    DO_FUNC( pa_context_set_sink_volume_by_index ) \
    DO_FUNC( pa_context_set_source_mute_by_index ) \
    DO_FUNC( pa_context_set_source_port_by_index ) \
    DO_FUNC( pa_context_set_source_volume_by_index ) \
    DO_FUNC( pa_context_set_subscribe_callback ) \
    DO_FUNC( pa_context_subscribe ) \
    DO_FUNC( pa_context_unref ) \
    DO_FUNC( pa_cvolume_get_balance ) \
    DO_FUNC( pa_cvolume_max ) \
    DO_FUNC( pa_cvolume_scale ) \
    DO_FUNC( pa_cvolume_set_balance ) \
    DO_FUNC( pa_mainloop_dispatch ) \
    DO_FUNC( pa_mainloop_free ) \
    DO_FUNC( pa_mainloop_get_api ) \
    DO_FUNC( pa_mainloop_iterate ) \
    DO_FUNC( pa_mainloop_new ) \
    DO_FUNC( pa_mainloop_poll ) \
    DO_FUNC( pa_mainloop_prepare ) \
    DO_FUNC( pa_operation_cancel ) \
    DO_FUNC( pa_operation_get_state ) \
    DO_FUNC( pa_operation_unref ) \
    DO_FUNC( pa_proplist_gets )

#define DO_FUNC( f ) static typeof( f ) *p_##f;
PULSE_FUNCS
#undef DO_FUNC

static pthread_once_t pulse_once = PTHREAD_ONCE_INIT;
static BOOL pulse_loaded;
static int stop_event = -1;   /* ends the wait of audio_watch_next; stays open, so a stop before the first wait counts */

static void load_pulse_once( void )
{
    void *handle;

    stop_event = eventfd( 0, EFD_NONBLOCK | EFD_CLOEXEC );
    if (!(handle = dlopen( "libpulse.so.0", RTLD_NOW ))) { WARN( "libpulse not available: %s\n", dlerror() ); return; }
#define DO_FUNC( f ) if (!(p_##f = dlsym( handle, #f ))) { ERR( "missing %s\n", #f ); return; }
    PULSE_FUNCS
#undef DO_FUNC
    pulse_loaded = stop_event >= 0;
}

struct audio_connection
{
    pa_mainloop *loop;
    pa_context *context;   /* NULL: not connected */
};

static pthread_mutex_t audio_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct audio_connection control;   /* audio_mutex */
static INT64 control_retry;               /* audio_mutex; the server hangs: no call waits for it again before this time */

static INT64 now_ms( void )
{
    struct timespec ts;

    clock_gettime( CLOCK_MONOTONIC, &ts );
    return (INT64)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void audio_disconnect( struct audio_connection *c )
{
    if (c->context)
    {
        p_pa_context_disconnect( c->context );
        p_pa_context_unref( c->context );
    }
    if (c->loop) p_pa_mainloop_free( c->loop );
    c->context = NULL;
    c->loop = NULL;
}

/* one round of the main loop; FALSE when the time is over or the loop is broken */
static BOOL audio_iterate( struct audio_connection *c, INT64 end )
{
    INT64 left = end - now_ms();

    if (left <= 0) return FALSE;
    return p_pa_mainloop_prepare( c->loop, (int)(left * 1000) ) >= 0 && p_pa_mainloop_poll( c->loop ) >= 0 &&
           p_pa_mainloop_dispatch( c->loop ) >= 0;
}

static BOOL audio_connect( struct audio_connection *c )
{
    INT64 end = now_ms() + AUDIO_TIMEOUT;
    pa_context_state_t state;

    if (!(c->loop = p_pa_mainloop_new())) return FALSE;
    if (!(c->context = p_pa_context_new( p_pa_mainloop_get_api( c->loop ), "Volume Control" ))) goto failed;
    /* the session starts the server; a daemon started from here would be a child of a Wine process */
    if (p_pa_context_connect( c->context, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL ) < 0) goto failed;
    while ((state = p_pa_context_get_state( c->context )) != PA_CONTEXT_READY)
        if (!PA_CONTEXT_IS_GOOD( state ) || !audio_iterate( c, end )) goto failed;
    return TRUE;

failed:
    audio_disconnect( c );
    return FALSE;
}

/* Waits for an operation. One that does not end takes its connection with it: its callback has a pointer to our stack. */
static BOOL audio_wait( struct audio_connection *c, pa_operation *op )
{
    INT64 end = now_ms() + AUDIO_TIMEOUT;
    BOOL done;

    if (!op) return FALSE;
    while (p_pa_operation_get_state( op ) == PA_OPERATION_RUNNING && audio_iterate( c, end )) /* nothing */;
    done = p_pa_operation_get_state( op ) == PA_OPERATION_DONE;
    if (!done) p_pa_operation_cancel( op );
    p_pa_operation_unref( op );
    if (!done) audio_disconnect( c );
    return done;
}

static DWORD audio_error( struct audio_connection *c )
{
    if (!c->context) return ERROR_NOT_SUPPORTED;
    switch (p_pa_context_errno( c->context ))
    {
    case PA_ERR_ACCESS:   return ERROR_ACCESS_DENIED;
    case PA_ERR_NOENTITY: return ERROR_NOT_FOUND;
    default:              return ERROR_GEN_FAILURE;
    }
}

/* the connection of the calls, made again when the server went away; audio_mutex held */
static struct audio_connection *get_control( void )
{
    INT64 start;

    pthread_once( &pulse_once, load_pulse_once );
    if (!pulse_loaded) return NULL;
    if (control.context)
    {
        while (p_pa_mainloop_iterate( control.loop, 0, NULL ) > 0) /* nothing */;
        if (p_pa_context_get_state( control.context ) == PA_CONTEXT_READY) return &control;
        audio_disconnect( &control );
    }
    if ((start = now_ms()) < control_retry) return NULL;
    if (audio_connect( &control )) return &control;
    /* a server that is not there says so at once; one that hangs would hold the shell's thread at every call */
    if (now_ms() - start >= AUDIO_TIMEOUT) control_retry = now_ms() + AUDIO_RETRY;
    return NULL;
}

/* ---- reading ---- */

struct audio_entry
{
    WEX_AUDIO_ITEM item;
    pa_cvolume volume;
    pa_channel_map map;
    uint32_t card;     /* PA_INVALID_INDEX: none */
    char port[128];    /* what is in use, "" if the device has no ports */
    BOOL missing;      /* nothing is plugged in there */
    BOOL other_port;   /* no device of the server yet: a port that the card can turn to */
    char profile[256];   /* with this profile; "" if it has it now */
    char old_profile[256];   /* what it has now, if that is another one */
};
#define OTHER_PORT 0x80000000   /* item.index of those: this and a hash of the name */

struct audio_query
{
    DWORD kind;
    char standard[256];   /* the name of the default device */
    struct audio_entry *entries;
    DWORD count, size;
    BOOL other_ports;
    BOOL failed;
};

static struct audio_entry *add_entry( struct audio_query *q, uint32_t index, const char *name, const char *description,
                                      const pa_cvolume *volume, const pa_channel_map *map, int mute )
{
    struct audio_entry *entry;
    float balance;

    if (q->count == q->size)
    {
        DWORD size = q->size * 2 + 8;
        struct audio_entry *entries = realloc( q->entries, size * sizeof(*entries) );
        if (!entries) { q->failed = TRUE; return NULL; }
        q->entries = entries;
        q->size = size;
    }
    entry = &q->entries[q->count++];
    memset( entry, 0, sizeof(*entry) );
    entry->volume = *volume;
    entry->map = *map;
    entry->card = PA_INVALID_INDEX;
    entry->item.index = index;
    entry->item.mute = !!mute;
    /* above 100 % the server amplifies, which XP's sliders cannot show */
    entry->item.volume = min( 100, ((UINT64)p_pa_cvolume_max( volume ) * 100 + PA_VOLUME_NORM / 2) / PA_VOLUME_NORM );
    if ((entry->item.can_balance = !!p_pa_channel_map_can_balance( map )))
    {
        balance = p_pa_cvolume_get_balance( volume, map ) * 100;
        entry->item.balance = (INT)(balance + (balance < 0 ? -0.5f : 0.5f));
    }
    entry->item.left = entry->item.volume * (100 - max( entry->item.balance, 0 )) / 100;
    entry->item.right = entry->item.volume * (100 + min( entry->item.balance, 0 )) / 100;
    snprintf( entry->item.name, sizeof(entry->item.name), "%s", name ? name : "" );
    snprintf( entry->item.description, sizeof(entry->item.description), "%s", description ? description : "" );
    return entry;
}

static void server_info_cb( pa_context *context, const pa_server_info *info, void *user )
{
    struct audio_query *q = user;
    const char *name;

    if (!info) return;
    name = q->kind == WEX_AUDIO_RECORDING ? info->default_source_name : info->default_sink_name;
    snprintf( q->standard, sizeof(q->standard), "%s", name ? name : "" );
}

static void sink_cb( pa_context *context, const pa_sink_info *info, int eol, void *user )
{
    struct audio_query *q = user;
    struct audio_entry *entry;

    /* the server's stand-in for a computer without a sound device: XP then has none */
    if (eol || !info || !strcmp( info->name, "auto_null" )) return;
    if (!(entry = add_entry( q, info->index, info->name, info->description, &info->volume, &info->channel_map, info->mute ))) return;
    entry->item.is_default = !strcmp( info->name, q->standard );
    entry->card = info->card;
    snprintf( entry->port, sizeof(entry->port), "%s", info->active_port ? info->active_port->name : "" );
}

/* what a recording device is on a sound card's panel: from its present port, else from the kind of device */
static DWORD source_line( const pa_source_info *info )
{
    const char *form = p_pa_proplist_gets( info->proplist, PA_PROP_DEVICE_FORM_FACTOR );
    char port[128];
    unsigned int i;

    snprintf( port, sizeof(port), "%s", info->active_port ? info->active_port->name : "" );
    for (i = 0; port[i]; i++) port[i] = tolower( (unsigned char)port[i] );
    if (strstr( port, "mic" ) || strstr( port, "headset" )) return WEX_AUDIO_LINE_MICROPHONE;
    if (strstr( port, "line" )) return WEX_AUDIO_LINE_LINEIN;
    if (form && (!strcmp( form, "microphone" ) || !strcmp( form, "headset" ) || !strcmp( form, "webcam" ) ||
                 !strcmp( form, "handset" ) || !strcmp( form, "hands-free" ))) return WEX_AUDIO_LINE_MICROPHONE;
    return WEX_AUDIO_LINE_OTHER;
}

static void source_cb( pa_context *context, const pa_source_info *info, int eol, void *user )
{
    struct audio_query *q = user;
    struct audio_entry *entry;

    /* every playback device has a source that records what it plays; it is no recording device */
    if (eol || !info || info->monitor_of_sink != PA_INVALID_INDEX) return;
    if (!(entry = add_entry( q, info->index, info->name, info->description, &info->volume, &info->channel_map, info->mute ))) return;
    entry->item.is_default = !strcmp( info->name, q->standard );
    entry->item.line = source_line( info );
    entry->card = info->card;
    snprintf( entry->port, sizeof(entry->port), "%s", info->active_port ? info->active_port->name : "" );
}

static void sink_input_cb( pa_context *context, const pa_sink_input_info *info, int eol, void *user )
{
    struct audio_query *q = user;
    struct audio_entry *entry;
    const char *program;

    if (eol || !info || !info->has_volume || !info->volume_writable) return;
    if (!(program = p_pa_proplist_gets( info->proplist, PA_PROP_APPLICATION_NAME ))) program = info->name;
    if ((entry = add_entry( q, info->index, info->name, program, &info->volume, &info->channel_map, info->mute )))
        entry->item.playing = !info->corked;
}

/* ---- the ports of the sound cards ----
 * The server has a device for each kind of output or input that the card's present profile has, and the device uses one
 * port, such as speakers or headphones. HDMI beside the speakers mostly needs another profile. Windows has a device for
 * each of these, so the others are listed too when something is plugged in there. */

static BOOL port_has_profile( const pa_card_port_info *port, const pa_card_profile_info2 *profile )
{
    unsigned int i;

    for (i = 0; profile && port->profiles2 && i < port->n_profiles; i++)
        if (!strcmp( port->profiles2[i]->name, profile->name )) return TRUE;
    return FALSE;
}

/* the profile that has the port and keeps most of what the card does now in the other direction */
static const pa_card_profile_info2 *best_profile( const pa_card_info *info, const pa_card_port_info *port )
{
    const pa_card_profile_info2 *best = NULL, *profile;
    unsigned int i, j, keeps, best_keeps = 0;

    if (port_has_profile( port, info->active_profile2 )) return info->active_profile2;
    for (i = 0; i < info->n_profiles; i++)
    {
        profile = info->profiles2[i];
        if (!profile->available || !strcmp( profile->name, "pro-audio" ) || !port_has_profile( port, profile )) continue;
        for (j = keeps = 0; j < info->n_ports; j++)
            if (info->ports[j]->direction != port->direction && port_has_profile( info->ports[j], info->active_profile2 ) &&
                port_has_profile( info->ports[j], profile )) keeps++;
        if (best && (keeps < best_keeps || (keeps == best_keeps && profile->priority <= best->priority))) continue;
        best = profile;
        best_keeps = keeps;
    }
    return best;
}

/* "Headphones (Built-in Audio)", as Windows names them; of a screen its own name */
static void name_port( const pa_card_info *info, const pa_card_port_info *port, char *buffer, size_t size )
{
    const char *card = p_pa_proplist_gets( info->proplist, PA_PROP_DEVICE_DESCRIPTION );
    const char *text = port->proplist ? p_pa_proplist_gets( port->proplist, PA_PROP_DEVICE_PRODUCT_NAME ) : NULL;

    if (!text || !text[0]) text = port->description ? port->description : port->name;
    snprintf( buffer, size, card ? "%s (%s)" : "%s", text, card );
}

static void card_cb( pa_context *context, const pa_card_info *info, int eol, void *user )
{
    struct audio_query *q = user;
    const int direction = q->kind == WEX_AUDIO_RECORDING ? PA_DIRECTION_INPUT : PA_DIRECTION_OUTPUT;
    const pa_card_profile_info2 *profile;
    struct audio_entry *entry;
    char name[256], description[256];
    pa_cvolume volume = { 1, { PA_VOLUME_MUTED } };
    pa_channel_map map = { 1, { PA_CHANNEL_POSITION_MONO } };
    unsigned int i, j, hash;
    const char *p;

    if (eol || !info) return;
    for (i = 0; i < info->n_ports; i++)
    {
        const pa_card_port_info *port = info->ports[i];

        if (port->direction != direction) continue;
        name_port( info, port, description, sizeof(description) );
        for (j = 0; j < q->count; j++)
            if (q->entries[j].card == info->index && !strcmp( q->entries[j].port, port->name )) break;
        if (j < q->count)   /* the port of a device that is there */
        {
            snprintf( q->entries[j].item.description, sizeof(q->entries[j].item.description), "%s", description );
            q->entries[j].missing = port->available == PA_PORT_AVAILABLE_NO;
            continue;
        }
        if (!q->other_ports || port->available == PA_PORT_AVAILABLE_NO || !(profile = best_profile( info, port ))) continue;
        snprintf( name, sizeof(name), "card:%s:%s", info->name, port->name );
        for (p = name, hash = 2166136261u; *p; p++) hash = (hash ^ (unsigned char)*p) * 16777619u;
        if (!(entry = add_entry( q, OTHER_PORT | (hash & 0x3fffffff), name, description, &volume, &map, FALSE ))) return;
        entry->item.can_balance = FALSE;
        entry->card = info->index;
        entry->other_port = TRUE;
        snprintf( entry->port, sizeof(entry->port), "%s", port->name );
        if (profile == info->active_profile2) continue;
        snprintf( entry->profile, sizeof(entry->profile), "%s", profile->name );
        if (info->active_profile2) snprintf( entry->old_profile, sizeof(entry->old_profile), "%s", info->active_profile2->name );
    }
}

/* a device with nothing plugged in is no choice; the default one stays, to show what is */
static void drop_missing( struct audio_query *q )
{
    DWORD i, n;

    for (i = n = 0; i < q->count; i++)
        if (!q->entries[i].missing || q->entries[i].item.is_default) q->entries[n++] = q->entries[i];
    q->count = n;
}

/* audio_mutex held; the caller frees q->entries */
static DWORD run_query( struct audio_connection *c, struct audio_query *q, DWORD kind )
{
    BOOL other_ports = !!(kind & WEX_AUDIO_OTHER_PORTS);
    pa_operation *op;

    kind &= ~WEX_AUDIO_OTHER_PORTS;
    memset( q, 0, sizeof(*q) );
    q->kind = kind;
    q->other_ports = other_ports;
    if (kind != WEX_AUDIO_STREAM && !audio_wait( c, p_pa_context_get_server_info( c->context, server_info_cb, q ) ))
        return audio_error( c );
    switch (kind)
    {
    case WEX_AUDIO_PLAYBACK:  op = p_pa_context_get_sink_info_list( c->context, sink_cb, q ); break;
    case WEX_AUDIO_RECORDING: op = p_pa_context_get_source_info_list( c->context, source_cb, q ); break;
    case WEX_AUDIO_STREAM:    op = p_pa_context_get_sink_input_info_list( c->context, sink_input_cb, q ); break;
    default: return ERROR_INVALID_PARAMETER;
    }
    if (!audio_wait( c, op )) return audio_error( c );
    /* a server that does not tell of its cards still has devices, under their own names */
    if (kind != WEX_AUDIO_STREAM && !audio_wait( c, p_pa_context_get_card_info_list( c->context, card_cb, q ) ) && other_ports)
        return audio_error( c );
    if (other_ports) drop_missing( q );
    return q->failed ? ERROR_NOT_ENOUGH_MEMORY : ERROR_SUCCESS;
}

NTSTATUS audio_list( void *args )
{
    struct audio_list_params *params = args;
    WEX_AUDIO_ITEM *items = (WEX_AUDIO_ITEM *)(ULONG_PTR)params->items;
    struct audio_connection *c;
    struct audio_query q = {0};
    DWORD i;

    params->count = 0;
    pthread_mutex_lock( &audio_mutex );
    params->err = (c = get_control()) ? run_query( c, &q, params->kind ) : ERROR_NOT_SUPPORTED;
    pthread_mutex_unlock( &audio_mutex );
    if (!params->err)
    {
        for (i = 0; i < q.count && i < params->max; i++) items[i] = q.entries[i].item;
        params->count = q.count;
        if (q.count > params->max) params->err = ERROR_MORE_DATA;
    }
    free( q.entries );
    return STATUS_SUCCESS;
}

/* ---- changing ---- */

static void success_cb( pa_context *context, int success, void *user )
{
    *(int *)user = success;
}

struct new_device
{
    const struct audio_entry *entry;   /* the card and the port */
    uint32_t index;
    BOOL found, other_port;
    char name[256];
};

static void new_sink_cb( pa_context *context, const pa_sink_info *info, int eol, void *user )
{
    struct new_device *device = user;
    unsigned int i;

    if (eol || !info || device->found || info->card != device->entry->card) return;
    for (i = 0; i < info->n_ports && strcmp( info->ports[i]->name, device->entry->port ); i++) /* nothing */;
    if (i == info->n_ports) return;
    device->found = TRUE;
    device->index = info->index;
    device->other_port = !info->active_port || strcmp( info->active_port->name, device->entry->port );
    snprintf( device->name, sizeof(device->name), "%s", info->name );
}

static void new_source_cb( pa_context *context, const pa_source_info *info, int eol, void *user )
{
    struct new_device *device = user;
    unsigned int i;

    if (eol || !info || device->found || info->card != device->entry->card || info->monitor_of_sink != PA_INVALID_INDEX) return;
    for (i = 0; i < info->n_ports && strcmp( info->ports[i]->name, device->entry->port ); i++) /* nothing */;
    if (i == info->n_ports) return;
    device->found = TRUE;
    device->index = info->index;
    device->other_port = !info->active_port || strcmp( info->active_port->name, device->entry->port );
    snprintf( device->name, sizeof(device->name), "%s", info->name );
}

#define PORT_SETTLED 8   /* looks, 50 ms apart */

/* waits for the device with the port, turns it to that and makes it the default one */
static DWORD use_new_device( struct audio_connection *c, DWORD kind, const struct audio_entry *entry )
{
    struct new_device device = { entry };
    BOOL recording = kind == WEX_AUDIO_RECORDING;
    INT64 end = now_ms() + AUDIO_TIMEOUT;
    pa_operation *op;
    int success = 0, settled = 0;

    /* PipeWire makes the device after its answer, and a moment later WirePlumber gives it the port that it had before. So the port
     * is right only when it stays. */
    for (;;)
    {
        device.found = FALSE;
        if (recording) op = p_pa_context_get_source_info_list( c->context, new_source_cb, &device );
        else op = p_pa_context_get_sink_info_list( c->context, new_sink_cb, &device );
        if (!audio_wait( c, op )) return audio_error( c );
        if (!device.found || device.other_port) settled = 0;
        else if (++settled == PORT_SETTLED) break;
        if (now_ms() >= end) return ERROR_NOT_FOUND;
        if (device.found && device.other_port)
        {
            if (recording) op = p_pa_context_set_source_port_by_index( c->context, device.index, entry->port, success_cb, &success );
            else op = p_pa_context_set_sink_port_by_index( c->context, device.index, entry->port, success_cb, &success );
            if (!audio_wait( c, op )) return audio_error( c );
        }
        usleep( 50000 );
    }
    success = 0;
    if (recording) op = p_pa_context_set_default_source( c->context, device.name, success_cb, &success );
    else op = p_pa_context_set_default_sink( c->context, device.name, success_cb, &success );
    return audio_wait( c, op ) && success ? ERROR_SUCCESS : audio_error( c );
}

/* turns a card to another port, for which it may need another profile */
static DWORD use_other_port( struct audio_connection *c, DWORD kind, const struct audio_entry *entry )
{
    pa_operation *op;
    int success = 0;
    DWORD err;

    if (entry->profile[0])
    {
        op = p_pa_context_set_card_profile_by_index( c->context, entry->card, entry->profile, success_cb, &success );
        if (!audio_wait( c, op ) || !success) return audio_error( c );
    }
    /* If it fails, the card gets back what it had, or the old device would be gone and the computer silent; the server still knows
     * that one as the default. Not if the server itself no longer answers. */
    if ((err = use_new_device( c, kind, entry )) && entry->old_profile[0] && c->context)
    {
        WARN( "no %s, error %u; back to %s\n", entry->port, (unsigned int)err, entry->old_profile );
        op = p_pa_context_set_card_profile_by_index( c->context, entry->card, entry->old_profile, success_cb, &success );
        audio_wait( c, op );
    }
    return err;
}

static DWORD change_entry( struct audio_connection *c, const struct audio_set_params *params, struct audio_entry *entry )
{
    uint32_t index = entry->item.index;
    pa_operation *op = NULL;
    int success = 0;

    if (entry->other_port) return use_other_port( c, params->kind, entry );
    switch (params->what)
    {
    case WEX_AUDIO_SET_VOLUME:
    {
        pa_cvolume volume = entry->volume;

        /* the volume first, the balance then takes from one side: at volume 0 there is no balance to keep */
        p_pa_cvolume_scale( &volume, ((UINT64)min( params->value, 100 ) * PA_VOLUME_NORM + 50) / 100 );
        if (entry->item.can_balance && params->balance != WEX_AUDIO_KEEP_BALANCE)
            p_pa_cvolume_set_balance( &volume, &entry->map, max( -100, min( 100, params->balance )) / 100.0f );
        if (params->kind == WEX_AUDIO_PLAYBACK)
            op = p_pa_context_set_sink_volume_by_index( c->context, index, &volume, success_cb, &success );
        else if (params->kind == WEX_AUDIO_RECORDING)
            op = p_pa_context_set_source_volume_by_index( c->context, index, &volume, success_cb, &success );
        else op = p_pa_context_set_sink_input_volume( c->context, index, &volume, success_cb, &success );
        break;
    }
    case WEX_AUDIO_SET_MUTE:
        if (params->kind == WEX_AUDIO_PLAYBACK)
            op = p_pa_context_set_sink_mute_by_index( c->context, index, !!params->value, success_cb, &success );
        else if (params->kind == WEX_AUDIO_RECORDING)
            op = p_pa_context_set_source_mute_by_index( c->context, index, !!params->value, success_cb, &success );
        else op = p_pa_context_set_sink_input_mute( c->context, index, !!params->value, success_cb, &success );
        break;
    case WEX_AUDIO_SET_DEFAULT:
        if (params->kind == WEX_AUDIO_PLAYBACK)
            op = p_pa_context_set_default_sink( c->context, entry->item.name, success_cb, &success );
        else if (params->kind == WEX_AUDIO_RECORDING)
            op = p_pa_context_set_default_source( c->context, entry->item.name, success_cb, &success );
        else return ERROR_INVALID_PARAMETER;
        break;
    default:
        return ERROR_INVALID_PARAMETER;
    }
    return audio_wait( c, op ) && success ? ERROR_SUCCESS : audio_error( c );
}

NTSTATUS audio_set( void *args )
{
    struct audio_set_params *params = args;
    struct audio_connection *c;
    struct audio_query q = {0};
    BOOL all = params->kind == WEX_AUDIO_STREAM && params->index == WEX_AUDIO_DEFAULT;
    DWORD i, err, kind = params->kind;

    if (params->what == WEX_AUDIO_SET_DEFAULT && kind != WEX_AUDIO_STREAM && (params->index & OTHER_PORT))
        kind |= WEX_AUDIO_OTHER_PORTS;
    pthread_mutex_lock( &audio_mutex );
    params->err = (c = get_control()) ? run_query( c, &q, kind ) : ERROR_NOT_SUPPORTED;
    if (!params->err)
    {
        params->err = ERROR_NOT_FOUND;
        for (i = 0; i < q.count && c->context; i++)
        {
            const WEX_AUDIO_ITEM *item = &q.entries[i].item;

            if (!all && (params->index == WEX_AUDIO_DEFAULT ? !item->is_default : item->index != params->index)) continue;
            err = change_entry( c, params, &q.entries[i] );
            /* of all streams one may have ended since the list was read */
            if (err != ERROR_NOT_FOUND) params->err = err;
            if (!all || (err && err != ERROR_NOT_FOUND)) break;
        }
    }
    pthread_mutex_unlock( &audio_mutex );
    free( q.entries );
    return STATUS_SUCCESS;
}

/* ---- the changes ---- */

static void changed_cb( pa_context *context, pa_subscription_event_type_t type, uint32_t index, void *user )
{
    *(BOOL *)user = TRUE;
}

/* only ends the poll: audio_watch_next reads the event itself */
static void stop_cb( pa_mainloop_api *api, pa_io_event *event, int fd, pa_io_event_flags_t flags, void *user )
{
}

static BOOL watch_connect( struct audio_connection *c, BOOL *changed )
{
    const pa_subscription_mask_t mask = PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SOURCE |
                                        PA_SUBSCRIPTION_MASK_SINK_INPUT | PA_SUBSCRIPTION_MASK_SERVER |
                                        PA_SUBSCRIPTION_MASK_CARD;   /* something was plugged in or pulled out */
    pa_mainloop_api *api;
    int success = 0;

    if (!audio_connect( c )) return FALSE;
    p_pa_context_set_subscribe_callback( c->context, changed_cb, changed );
    if (audio_wait( c, p_pa_context_subscribe( c->context, mask, success_cb, &success ) ) && success)
    {
        api = p_pa_mainloop_get_api( c->loop );
        if (api->io_new( api, stop_event, PA_IO_EVENT_INPUT, stop_cb, NULL )) return TRUE;
    }
    /* without the stop event nothing would end the wait */
    audio_disconnect( c );
    return FALSE;
}

/* Blocks until something changed (or the server came or went), or audio_watch_stop. Only the watch thread calls it. */
NTSTATUS audio_watch_next( void *args )
{
    static struct audio_connection watch;
    static BOOL changed;
    struct host_watch_params *params = args;
    struct pollfd fd;
    uint64_t stop;

    params->changes = 0;
    params->err = ERROR_SUCCESS;
    pthread_once( &pulse_once, load_pulse_once );
    if (!pulse_loaded) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    for (;;)
    {
        if (read( stop_event, &stop, sizeof(stop) ) == (ssize_t)sizeof(stop))
        {
            audio_disconnect( &watch );
            params->err = ERROR_CANCELLED;
            return STATUS_SUCCESS;
        }
        if (!watch.context)
        {
            if (!watch_connect( &watch, &changed ))
            {
                /* the session may start the server after the shell */
                fd.fd = stop_event;
                fd.events = POLLIN;
                poll( &fd, 1, AUDIO_RETRY );
                continue;
            }
            /* the listeners read the devices now: the server answers again */
            pthread_mutex_lock( &audio_mutex );
            control_retry = 0;
            pthread_mutex_unlock( &audio_mutex );
            changed = TRUE;
        }
        if (changed)
        {
            changed = FALSE;
            params->changes = WEX_HOST_CHANGE_AUDIO;
            return STATUS_SUCCESS;
        }
        if (p_pa_mainloop_iterate( watch.loop, 1, NULL ) < 0 ||
            p_pa_context_get_state( watch.context ) != PA_CONTEXT_READY)
        {
            audio_disconnect( &watch );
            params->changes = WEX_HOST_CHANGE_AUDIO;
            return STATUS_SUCCESS;
        }
    }
}

NTSTATUS audio_watch_stop( void *args )
{
    uint64_t one = 1;

    pthread_once( &pulse_once, load_pulse_once );
    if (pulse_loaded && write( stop_event, &one, sizeof(one) ) != (ssize_t)sizeof(one)) ERR( "cannot stop the watch\n" );
    ((struct init_params *)args)->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

#else /* USE_PULSE */

NTSTATUS audio_list( void *args )
{
    ((struct audio_list_params *)args)->count = 0;
    ((struct audio_list_params *)args)->err = ERROR_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

NTSTATUS audio_set( void *args )
{
    ((struct audio_set_params *)args)->err = ERROR_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

NTSTATUS audio_watch_next( void *args )
{
    ((struct host_watch_params *)args)->changes = 0;
    ((struct host_watch_params *)args)->err = ERROR_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

NTSTATUS audio_watch_stop( void *args )
{
    ((struct init_params *)args)->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

#endif
