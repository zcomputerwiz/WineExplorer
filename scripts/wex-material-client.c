/*
 * wex-material-client: a transparent window with a mica or acrylic backdrop over a flat wall, for wexcomp's material blend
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/* With WALLPAPER set in the environment the wall is a window of the desktop layer (the wallpaper that Mica samples; without
 * it the wall is an ordinary toplevel, which only the live blur of Acrylic and Glass sees).
 * With GLASS set in the environment a 600x400 blur-behind window (no tint, no material) is opened under the material
 * window (MATERIAL none: only that one), to check that the material does not change another blurred surface.
 * wex-material-client MATERIAL DARK R G B SECONDS [noblend]: connects to wexcomp's privileged socket (WAYLAND_DISPLAY is
 * the shell socket, wex-shell-0), opens a fullscreen wall of the flat colour R G B, then a 320x220 window whose buffer is
 * fully transparent, and sets its effects through wex_window_manager_v1: MATERIAL is mica, micaalt or acrylic, DARK 0 or 1.
 * The blend parameters are those of wex_material_default_blend (src/include/wexhost.h) and are sent with set_material
 * (version 16) unless "noblend" is given (the tint drawn over the blur, as before). It stays SECONDS seconds so a
 * screenshot can be taken (grim): the middle of the output is the middle of the window (placement policy center).
 * Build: wayland-scanner client-header /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml xdg-shell-client-protocol.h
 *        wayland-scanner private-code  ...xdg-shell.xml xdg-shell-protocol.c (and the same for wex-window-v1.xml), then
 *        cc -o wex-material-client wex-material-client.c xdg-shell-protocol.c wex-window-v1-protocol.c -lwayland-client */

#define _GNU_SOURCE
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "wex-window-v1-client-protocol.h"

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm_base;
static struct wex_window_manager_v1 *manager;
static char handle[64];                          /* the material window's */
static char glass_handle[64], scratch_handle[64];   /* one buffer per window: the handle event of an older window may arrive late */

struct win
{
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    int width, height, configured;
    unsigned int pixel;   /* 0xAARRGGBB, premultiplied */
};

static void global( void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version )
{
    if (!strcmp( interface, "wl_compositor" )) compositor = wl_registry_bind( registry, name, &wl_compositor_interface, 4 );
    else if (!strcmp( interface, "wl_shm" )) shm = wl_registry_bind( registry, name, &wl_shm_interface, 1 );
    else if (!strcmp( interface, "xdg_wm_base" )) wm_base = wl_registry_bind( registry, name, &xdg_wm_base_interface, 1 );
    else if (!strcmp( interface, "wex_window_manager_v1" ))
        manager = wl_registry_bind( registry, name, &wex_window_manager_v1_interface, version < 16 ? version : 16 );
}
static void global_remove( void *data, struct wl_registry *registry, uint32_t name ) { }
static const struct wl_registry_listener registry_listener = { global, global_remove };

static void ping( void *data, struct xdg_wm_base *base, uint32_t serial ) { xdg_wm_base_pong( base, serial ); }
static const struct xdg_wm_base_listener wm_listener = { ping };

static void toplevel_configure( void *data, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states )
{
    struct win *win = data;
    if (w > 0 && h > 0) { win->width = w; win->height = h; }
}
static void toplevel_close( void *data, struct xdg_toplevel *t ) { }
static const struct xdg_toplevel_listener toplevel_listener = { toplevel_configure, toplevel_close };

static void surface_configure( void *data, struct xdg_surface *s, uint32_t serial )
{
    struct win *win = data;
    xdg_surface_ack_configure( s, serial );
    win->configured = 1;
}
static const struct xdg_surface_listener surface_listener = { surface_configure };

static void window_handle( void *data, struct wex_window_v1 *window, const char *value )
{
    snprintf( data, 64, "%s", value );   /* data is the buffer of this window */
}

static struct wl_buffer *make_buffer( int width, int height, unsigned int pixel )
{
    int stride = width * 4, fd = memfd_create( "wex-material", 0 );
    unsigned int *data;
    struct wl_shm_pool *pool;
    struct wl_buffer *buffer;
    int i;

    if (fd < 0 || ftruncate( fd, stride * height )) exit( 2 );
    data = mmap( NULL, stride * height, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0 );
    for (i = 0; i < width * height; i++) data[i] = pixel;
    pool = wl_shm_create_pool( shm, fd, stride * height );
    buffer = wl_shm_pool_create_buffer( pool, 0, width, height, stride, WL_SHM_FORMAT_ARGB8888 );
    wl_shm_pool_destroy( pool );
    close( fd );
    return buffer;
}

static void open_window( struct wl_display *display, struct win *win, const char *title, int fullscreen, int width, int height,
                         unsigned int pixel )
{
    win->width = width;
    win->height = height;
    win->pixel = pixel;
    win->surface = wl_compositor_create_surface( compositor );
    win->xdg_surface = xdg_wm_base_get_xdg_surface( wm_base, win->surface );
    xdg_surface_add_listener( win->xdg_surface, &surface_listener, win );
    win->toplevel = xdg_surface_get_toplevel( win->xdg_surface );
    xdg_toplevel_add_listener( win->toplevel, &toplevel_listener, win );
    xdg_toplevel_set_title( win->toplevel, title );
    if (fullscreen) xdg_toplevel_set_fullscreen( win->toplevel, NULL );
    wl_surface_commit( win->surface );
    while (!win->configured) if (wl_display_roundtrip( display ) < 0) exit( 2 );
    wl_surface_attach( win->surface, make_buffer( win->width, win->height, pixel ), 0, 0 );
    wl_surface_commit( win->surface );
    wl_display_roundtrip( display );
}

int main( int argc, char **argv )
{
    struct wl_display *display = wl_display_connect( NULL );
    struct wl_registry *registry;
    struct win wall = { 0 }, window = { 0 };
    struct wex_window_v1 *wex;
    static const struct wex_window_v1_listener wex_listener = { .handle = window_handle };
    int dark, seconds, noblend, y, l, a, backdrop;
    unsigned int gray, wall_pixel;
    time_t end;

    if (argc < 7 || !display) { fprintf( stderr, "usage / no display\n" ); return 2; }
    dark = atoi( argv[2] );
    seconds = atoi( argv[6] );
    noblend = argc > 7 && !strcmp( argv[7], "noblend" );
    wall_pixel = 0xff000000u | (atoi( argv[3] ) & 255) << 16 | (atoi( argv[4] ) & 255) << 8 | (atoi( argv[5] ) & 255);
    if (!strcmp( argv[1], "mica" )) { backdrop = 3; y = dark ? 32 : 243; l = 255; a = dark ? 0xcc : 0x80; }
    else if (!strcmp( argv[1], "micaalt" )) { backdrop = 3; y = dark ? 10 : 218; l = 255; a = dark ? 0 : 0x80; }
    else if (!strcmp( argv[1], "acrylic" )) { backdrop = 2; y = dark ? 84 : 211; l = 163; a = 0; }
    else if (!strcmp( argv[1], "none" )) { backdrop = 0; y = l = a = 0; }   /* only with GLASS: the blur window alone */
    else return 2;
    gray = dark ? 0x20 : 0xf3;

    registry = wl_display_get_registry( display );
    wl_registry_add_listener( registry, &registry_listener, NULL );
    wl_display_roundtrip( display );
    if (!compositor || !shm || !wm_base || !manager) { fprintf( stderr, "missing globals\n" ); return 2; }
    xdg_wm_base_add_listener( wm_base, &wm_listener, NULL );

    open_window( display, &wall, "wall", 1, 1280, 720, wall_pixel );
    if (getenv( "WALLPAPER" ))
    {
        /* the wall as the wallpaper: a window of the desktop layer, which is what Mica's cached blur samples */
        struct wex_window_v1 *wall_wex = wex_window_manager_v1_get_window( manager, wall.toplevel );
        wex_window_v1_add_listener( wall_wex, &wex_listener, scratch_handle );
        wex_window_v1_set_layer( wall_wex, WEX_WINDOW_V1_LAYER_DESKTOP );
        wl_display_roundtrip( display );
    }
    if (getenv( "GLASS" ))
    {
        /* a plain blur-behind window (backdrop 1, no tint, no material) under the material window: it is the check that
         * the material's draw does not change how another blurred surface looks */
        struct win glass = { 0 };
        struct wex_window_v1 *glass_wex;

        open_window( display, &glass, "glass", 0, 600, 400, 0 );
        glass_wex = wex_window_manager_v1_get_window( manager, glass.toplevel );
        wex_window_v1_add_listener( glass_wex, &wex_listener, glass_handle );
        wl_display_roundtrip( display );
        if (!glass_handle[0]) { fprintf( stderr, "no handle event\n" ); return 2; }
        wex_window_manager_v1_set_effects( manager, glass_handle, 0, 1, 0, 0, 0, 0, 0, 0 );
        wl_display_roundtrip( display );
        if (!strcmp( argv[1], "none" )) goto run;
    }
    open_window( display, &window, "material", 0, 320, 220, 0 );
    wex = wex_window_manager_v1_get_window( manager, window.toplevel );
    wex_window_v1_add_listener( wex, &wex_listener, handle );
    wl_display_roundtrip( display );
    if (!handle[0]) { fprintf( stderr, "no handle event\n" ); return 2; }
    /* set_effects: no corner radius, the backdrop, flags dark (2) and tint (4), the gray tint as 0xAARRGGBB */
    /* TINT_ALPHA=hex sets the tint's alpha (default ff). An opaque tint makes the window's blur node opaque (B152: the
     * scene below it is not drawn); a lower value does not. */
    wex_window_manager_v1_set_effects( manager, handle, 0, backdrop, (dark ? 2 : 0) | 4,
                                       (getenv( "TINT_ALPHA" ) ? (unsigned int)strtoul( getenv( "TINT_ALPHA" ), NULL, 16 ) & 255 : 0xff) << 24
                                       | gray << 16 | gray << 8 | gray, 0, 0, 0, 0 );
    if (!noblend && wex_window_manager_v1_get_version( manager ) >= 16)
        wex_window_manager_v1_set_material( manager, handle, y, l, a );
    wl_display_roundtrip( display );
    printf( "handle %s (glass %s), manager version %u, %s\n", handle, glass_handle[0] ? glass_handle : "-",
            wex_window_manager_v1_get_version( manager ), noblend ? "tint over" : "set_material sent" );
    fflush( stdout );
    if (getenv( "DIRTY" ))
    {
        /* after a second: a small extra window of the desktop layer, which makes wexcomp refresh Mica's cached blur
         * (a window put into the desktop layer marks it dirty), to see what the refreshed cache samples */
        struct win extra = { 0 };
        struct wex_window_v1 *extra_wex;
        time_t until = time( NULL ) + 2;

        while (time( NULL ) < until)
        {
            struct pollfd pfd = { wl_display_get_fd( display ), POLLIN, 0 };
            wl_display_flush( display );
            if (poll( &pfd, 1, 100 ) > 0) wl_display_dispatch( display );
        }
        open_window( display, &extra, "extra", 0, 64, 64, 0xff000000u );
        extra_wex = wex_window_manager_v1_get_window( manager, extra.toplevel );
        wex_window_v1_add_listener( extra_wex, &wex_listener, scratch_handle );
        wex_window_v1_set_layer( extra_wex, WEX_WINDOW_V1_LAYER_DESKTOP );
        wl_display_roundtrip( display );
    }
run:
    for (end = time( NULL ) + seconds; time( NULL ) < end;)
    {
        struct pollfd pfd = { wl_display_get_fd( display ), POLLIN, 0 };
        wl_display_flush( display );
        if (poll( &pfd, 1, 100 ) > 0) wl_display_dispatch( display );
    }
    return 0;
}
