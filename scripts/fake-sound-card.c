/* SPDX-License-Identifier: GPL-2.0-or-later */
/* fake-sound-card.c: a sound card with several sockets for audio-power-check.sh, where the kernel has none.
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of the License, or (at your option) any later version.
 *
 * Preloaded into Wine (LD_PRELOAD). libpulse gets a card "alsa_card.fake" more: speakers and headphones in one profile, HDMI in
 * another, a microphone and a line input in both. FAKE_CARD is a folder: "profile", "outport", "inport" have what is in use, "unplugged"
 * the ports with nothing in them; while there is a file "stubborn" the card takes no other port; while there is "secret" the server tells
 * nothing of the card. The devices themselves are real ones of the test's server: null sinks "card_analog", "card_hdmi" and
 * the source "card_input", which "$FAKE_CARD/switch PROFILE" makes and removes, as the server does with a real card. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pulse/pulseaudio.h>

#define CARD 77

static void *(*real_dlsym)( void *, const char * );
static pa_operation *(*real_sinks)( pa_context *, pa_sink_info_cb_t, void * );
static pa_operation *(*real_sources)( pa_context *, pa_source_info_cb_t, void * );
static pa_operation *(*real_server)( pa_context *, pa_server_info_cb_t, void * );

static const char *setting( const char *name, char *buffer, size_t size )
{
    char path[512];
    FILE *file;

    buffer[0] = 0;
    snprintf( path, sizeof(path), "%s/%s", getenv( "FAKE_CARD" ), name );
    if ((file = fopen( path, "r" )))
    {
        buffer[fread( buffer, 1, size - 1, file )] = 0;
        buffer[strcspn( buffer, "\n" )] = 0;
        fclose( file );
    }
    return buffer;
}

static void set( const char *name, const char *value )
{
    char path[512];
    FILE *file;

    snprintf( path, sizeof(path), "%s/%s", getenv( "FAKE_CARD" ), name );
    if ((file = fopen( path, "w" ))) { fputs( value, file ); fclose( file ); }
}

struct call { void *cb, *user; int done; int success; };

static struct call *new_call( void *cb, void *user )
{
    struct call *call = calloc( 1, sizeof(*call) );
    call->cb = cb; call->user = user;
    return call;
}

static void sink_cb( pa_context *c, const pa_sink_info *info, int eol, void *user )
{
    struct call *call = user;
    char active[64];
    pa_sink_info copy;
    static pa_sink_port_info speaker = { "analog-output-speaker", "Speakers" }, phones = { "analog-output-headphones", "Headphones" };
    static pa_sink_port_info hdmi = { "hdmi-output-0", "HDMI / DisplayPort" };
    static pa_sink_port_info *analog[] = { &speaker, &phones, NULL }, *digital[] = { &hdmi, NULL };

    if (info && !strncmp( info->name, "card_", 5 ))
    {
        copy = *info;
        copy.card = CARD;
        copy.ports = strcmp( info->name, "card_hdmi" ) ? analog : digital;
        copy.n_ports = copy.ports == analog ? 2 : 1;
        copy.active_port = copy.ports == digital ? &hdmi :
                           strstr( setting( "outport", active, sizeof(active) ), "headphones" ) ? &phones : &speaker;
        info = &copy;
    }
    ((pa_sink_info_cb_t)call->cb)( c, info, eol, call->user );
    if (eol) free( call );
}

static pa_operation *sinks( pa_context *c, pa_sink_info_cb_t cb, void *user ) { return real_sinks( c, sink_cb, new_call( cb, user ) ); }

static void source_cb( pa_context *c, const pa_source_info *info, int eol, void *user )
{
    struct call *call = user;
    char active[64];
    pa_source_info copy;
    static pa_source_port_info mic = { "analog-input-mic", "Microphone" }, line = { "analog-input-linein", "Line In" };
    static pa_source_port_info *ports[] = { &mic, &line, NULL };

    if (info && !strcmp( info->name, "card_input" ))
    {
        copy = *info;
        copy.card = CARD;
        copy.ports = ports;
        copy.n_ports = 2;
        copy.active_port = strstr( setting( "inport", active, sizeof(active) ), "linein" ) ? &line : &mic;
        info = &copy;
    }
    ((pa_source_info_cb_t)call->cb)( c, info, eol, call->user );
    if (eol) free( call );
}

static pa_operation *sources( pa_context *c, pa_source_info_cb_t cb, void *user ) { return real_sources( c, source_cb, new_call( cb, user ) ); }

static void cards_cb( pa_context *c, const pa_server_info *unused, void *user )
{
    struct call *call = user;
    static pa_card_profile_info2 off = { "off", "Off", 0, 0, 0, 1 }, pro = { "pro-audio", "Pro Audio", 3, 1, 1, 1 };
    static pa_card_profile_info2 analog = { "output:analog-stereo+input:analog-stereo", "Analog Stereo Duplex", 1, 1, 6565, 1 };
    static pa_card_profile_info2 hdmi_only = { "output:hdmi-stereo", "Digital Stereo (HDMI) Output", 1, 0, 9000, 1 };
    static pa_card_profile_info2 hdmi = { "output:hdmi-stereo+input:analog-stereo", "Digital Stereo (HDMI) Output + Analog Stereo Input", 1, 1, 5965, 1 };
    static pa_card_profile_info2 *all[] = { &off, &hdmi_only, &analog, &hdmi, &pro, NULL };
    static pa_card_profile_info2 *in_analog[] = { &analog, NULL }, *in_hdmi[] = { &hdmi_only, &hdmi, NULL }, *in_both[] = { &analog, &hdmi, NULL };
    static pa_card_port_info ports[] =
    {
        { .name = "analog-output-speaker", .description = "Speakers", .priority = 10000, .direction = PA_DIRECTION_OUTPUT, .n_profiles = 1, .profiles2 = in_analog },
        { .name = "analog-output-headphones", .description = "Headphones", .priority = 9900, .direction = PA_DIRECTION_OUTPUT, .n_profiles = 1, .profiles2 = in_analog },
        { .name = "hdmi-output-0", .description = "HDMI / DisplayPort", .priority = 5900, .direction = PA_DIRECTION_OUTPUT, .n_profiles = 2, .profiles2 = in_hdmi },
        { .name = "analog-input-mic", .description = "Microphone", .priority = 8700, .direction = PA_DIRECTION_INPUT, .n_profiles = 2, .profiles2 = in_both },
        { .name = "analog-input-linein", .description = "Line In", .priority = 8100, .direction = PA_DIRECTION_INPUT, .n_profiles = 2, .profiles2 = in_both },
    };
    static pa_card_port_info *port_list[] = { &ports[0], &ports[1], &ports[2], &ports[3], &ports[4], NULL };
    pa_card_info info = { .index = CARD, .name = "alsa_card.fake", .n_profiles = 5, .profiles2 = all, .n_ports = 5, .ports = port_list };
    char value[256];
    int i;

    setting( "profile", value, sizeof(value) );
    for (i = 0; i < 5; i++) if (!strcmp( all[i]->name, value )) info.active_profile2 = all[i];
    setting( "unplugged", value, sizeof(value) );
    for (i = 0; i < 5; i++) ports[i].available = strstr( value, ports[i].name ) ? PA_PORT_AVAILABLE_NO : PA_PORT_AVAILABLE_YES;
    info.proplist = pa_proplist_new();
    pa_proplist_sets( info.proplist, PA_PROP_DEVICE_DESCRIPTION, "Built-in Audio" );
    ports[2].proplist = pa_proplist_new();
    if (setting( "screen", value, sizeof(value) )[0]) pa_proplist_sets( ports[2].proplist, PA_PROP_DEVICE_PRODUCT_NAME, value );
    ((pa_card_info_cb_t)call->cb)( c, &info, 0, call->user );
    ((pa_card_info_cb_t)call->cb)( c, NULL, 1, call->user );
    pa_proplist_free( info.proplist );
    pa_proplist_free( ports[2].proplist );
    free( call );
}

static pa_operation *cards( pa_context *c, pa_card_info_cb_t cb, void *user )
{
    char value[8];
    return setting( "secret", value, sizeof(value) )[0] ? NULL : real_server( c, cards_cb, new_call( cb, user ) );
}

static void done_cb( pa_context *c, const pa_server_info *unused, void *user )
{
    struct call *call = user;
    ((pa_context_success_cb_t)call->cb)( c, 1, call->user );
    free( call );
}

static pa_operation *set_profile( pa_context *c, uint32_t index, const char *profile, pa_context_success_cb_t cb, void *user )
{
    char command[768];

    /* the devices come a moment after the answer, as with PipeWire */
    snprintf( command, sizeof(command), "env -u LD_PRELOAD \"$FAKE_CARD/switch\" '%s' >/dev/null 2>&1 &", profile );
    set( "profile", profile );
    if (index != CARD || system( command )) return NULL;
    return real_server( c, done_cb, new_call( cb, user ) );
}

static pa_operation *set_sink_port( pa_context *c, uint32_t index, const char *port, pa_context_success_cb_t cb, void *user )
{
    char value[64];

    if (!setting( "stubborn", value, sizeof(value) )[0]) set( "outport", port );
    return real_server( c, done_cb, new_call( cb, user ) );
}

static pa_operation *set_source_port( pa_context *c, uint32_t index, const char *port, pa_context_success_cb_t cb, void *user )
{
    set( "inport", port );
    return real_server( c, done_cb, new_call( cb, user ) );
}

void *dlsym( void *lib, const char *name )
{
    void *func;

    if (!real_dlsym) real_dlsym = dlvsym( RTLD_NEXT, "dlsym", "GLIBC_2.2.5" );
    func = real_dlsym( lib, name );
    if (!func || strncmp( name, "pa_context_", 11 ) || !getenv( "FAKE_CARD" )) return func;
    if (!strcmp( name, "pa_context_get_server_info" )) real_server = func;
    if (!strcmp( name, "pa_context_get_sink_info_list" )) { real_sinks = func; return sinks; }
    if (!strcmp( name, "pa_context_get_source_info_list" )) { real_sources = func; return sources; }
    if (!strcmp( name, "pa_context_get_card_info_list" )) return cards;
    if (!strcmp( name, "pa_context_set_card_profile_by_index" )) return set_profile;
    if (!strcmp( name, "pa_context_set_sink_port_by_index" )) return set_sink_port;
    if (!strcmp( name, "pa_context_set_source_port_by_index" )) return set_source_port;
    return func;
}
