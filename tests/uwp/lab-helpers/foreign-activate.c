/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * what a taskbar does: activates the toplevel with the given title (wlr-foreign-toplevel-management)
 * ft.h: wayland-scanner client-header of winewayland's wlr-foreign-toplevel-management-unstable-v1.xml; link its private-code */
#include <stdio.h>
#include <string.h>
#include <wayland-client.h>
#include "ft.h"

static struct zwlr_foreign_toplevel_manager_v1 *manager;
static struct zwlr_foreign_toplevel_handle_v1 *found;
static struct wl_seat *seat;
static const char *wanted;

static void title( void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *t )
{
    if (!strcmp( t, wanted )) found = h;
}
static void str( void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *t ) {}
static void out( void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o ) {}
static void state( void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *a ) {}
static void done( void *d, struct zwlr_foreign_toplevel_handle_v1 *h ) {}
static void parent( void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct zwlr_foreign_toplevel_handle_v1 *p ) {}
static const struct zwlr_foreign_toplevel_handle_v1_listener handle_listener = { title, str, out, out, state, done, done, parent };

static void toplevel( void *d, struct zwlr_foreign_toplevel_manager_v1 *m, struct zwlr_foreign_toplevel_handle_v1 *h )
{
    zwlr_foreign_toplevel_handle_v1_add_listener( h, &handle_listener, NULL );
}
static void finished( void *d, struct zwlr_foreign_toplevel_manager_v1 *m ) {}
static const struct zwlr_foreign_toplevel_manager_v1_listener manager_listener = { toplevel, finished };

static void global( void *d, struct wl_registry *r, uint32_t name, const char *i, uint32_t version )
{
    if (!strcmp( i, "wl_seat" )) seat = wl_registry_bind( r, name, &wl_seat_interface, 1 );
    if (!strcmp( i, "zwlr_foreign_toplevel_manager_v1" ))
    {
        manager = wl_registry_bind( r, name, &zwlr_foreign_toplevel_manager_v1_interface, 3 );
        zwlr_foreign_toplevel_manager_v1_add_listener( manager, &manager_listener, NULL );
    }
}
static void gone( void *d, struct wl_registry *r, uint32_t name ) {}
static const struct wl_registry_listener registry_listener = { global, gone };

int main( int argc, char **argv )
{
    struct wl_display *display = wl_display_connect( NULL );
    wanted = argv[1];
    if (!display) return 1;
    wl_registry_add_listener( wl_display_get_registry( display ), &registry_listener, NULL );
    wl_display_roundtrip( display ); wl_display_roundtrip( display ); wl_display_roundtrip( display );
    printf( "manager %d seat %d found %d\n", !!manager, !!seat, !!found );
    if (!found || !seat) return 2;
    zwlr_foreign_toplevel_handle_v1_activate( found, seat );
    wl_display_roundtrip( display );
    return 0;
}
