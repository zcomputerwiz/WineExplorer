/*
 * WineExplorer Desktop Environment - probe: a plain Wayland client that changes its own size on request
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/* A toplevel with a solid colour buffer (338855, the colour wayland-scale-cycle.sh looks for), which obeys the
 * compositor's configures and, when the flag file named on the command line appears, changes its own size once by
 * (+DW, +DH) without being asked, as a terminal does when it re-snaps to its cell grid (BINT-2: foot 240x169 ->
 * 267x165 before the shell's first scale conversion). It makes that case happen on demand, not by chance timing.
 *
 *   wayland-resnap-client FLAGFILE [WIDTH HEIGHT [DW DH]]      defaults 240 180 +30 -6
 *
 * Build: wayland-scanner client-header /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml xdg-shell-client.h
 *        wayland-scanner private-code  /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml xdg-shell-code.c
 *        wayland-scanner client-header /usr/share/wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml xdg-decoration-client.h
 *        wayland-scanner private-code  /usr/share/wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml xdg-decoration-code.c
 *        gcc -o wayland-resnap-client wayland-resnap-client.c xdg-shell-code.c xdg-decoration-code.c -lwayland-client
 */
#define _GNU_SOURCE
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client.h"
#include "xdg-decoration-client.h"

static struct zxdg_decoration_manager_v1 *decoration_manager;   /* server-side frame: without it the shell hosts no frame */
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm_base;
static struct wl_surface *surface;
static int width = 240, height = 180, want_w, want_h;

static void buffer_attach(int w, int h)
{
    int stride = w * 4, size = stride * h;
    int fd = memfd_create("resnap", 0);
    uint32_t *px;
    struct wl_shm_pool *pool;
    struct wl_buffer *buffer;
    int i;

    if (fd < 0 || ftruncate(fd, size)) exit(1);
    px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (px == MAP_FAILED) exit(1);
    for (i = 0; i < w * h; i++) px[i] = 0xff338855;
    munmap(px, size);
    pool = wl_shm_create_pool(shm, fd, size);
    buffer = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage_buffer(surface, 0, 0, w, h);
    wl_surface_commit(surface);
    width = w;
    height = h;
}

static void wm_ping(void *data, struct xdg_wm_base *base, uint32_t serial) { xdg_wm_base_pong(base, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void surface_configure(void *data, struct xdg_surface *xdg, uint32_t serial)
{
    xdg_surface_ack_configure(xdg, serial);
    if (want_w > 0 && want_h > 0 && (want_w != width || want_h != height)) buffer_attach(want_w, want_h);
    else if (!want_w) buffer_attach(width, height);
}
static const struct xdg_surface_listener surface_listener = { surface_configure };

static void top_configure(void *data, struct xdg_toplevel *top, int32_t w, int32_t h, struct wl_array *states)
{
    want_w = w;
    want_h = h;
}
static void top_close(void *data, struct xdg_toplevel *top) { exit(0); }
static void top_bounds(void *data, struct xdg_toplevel *top, int32_t w, int32_t h) {}
static void top_caps(void *data, struct xdg_toplevel *top, struct wl_array *caps) {}
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close, top_bounds, top_caps };

static void global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version)
{
    if (!strcmp(iface, "wl_compositor")) compositor = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
    else if (!strcmp(iface, "wl_shm")) shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, "zxdg_decoration_manager_v1"))
        decoration_manager = wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1);
    else if (!strcmp(iface, "xdg_wm_base"))
    {
        wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(wm_base, &wm_listener, NULL);
    }
}
static void global_remove(void *data, struct wl_registry *reg, uint32_t name) {}
static const struct wl_registry_listener registry_listener = { global, global_remove };

int main(int argc, char **argv)
{
    struct wl_display *display = wl_display_connect(NULL);
    struct wl_registry *registry;
    struct xdg_surface *xdg;
    struct xdg_toplevel *top;
    int dw = 30, dh = -6, done = 0;

    if (argc < 2 || !display) { fprintf(stderr, "usage: %s FLAGFILE [W H [DW DH]]\n", argv[0]); return 1; }
    if (argc >= 4) { width = atoi(argv[2]); height = atoi(argv[3]); }
    if (argc >= 6) { dw = atoi(argv[4]); dh = atoi(argv[5]); }
    registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    wl_display_roundtrip(display);
    if (!compositor || !shm || !wm_base) { fprintf(stderr, "missing globals\n"); return 1; }
    surface = wl_compositor_create_surface(compositor);
    xdg = xdg_wm_base_get_xdg_surface(wm_base, surface);
    xdg_surface_add_listener(xdg, &surface_listener, NULL);
    top = xdg_surface_get_toplevel(xdg);
    xdg_toplevel_add_listener(top, &top_listener, NULL);
    if (decoration_manager)
        zxdg_toplevel_decoration_v1_set_mode(zxdg_decoration_manager_v1_get_toplevel_decoration(decoration_manager, top),
                                             ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    xdg_toplevel_set_title(top, "Wex resnap client");
    xdg_toplevel_set_app_id(top, "wex-real");
    wl_surface_commit(surface);
    for (;;)
    {
        while (wl_display_prepare_read(display)) wl_display_dispatch_pending(display);
        wl_display_flush(display);
        struct pollfd pfd = { wl_display_get_fd(display), POLLIN, 0 };
        if (poll(&pfd, 1, 100) > 0) wl_display_read_events(display); else wl_display_cancel_read(display);
        wl_display_dispatch_pending(display);
        if (!done && !access(argv[1], F_OK))
        {
            done = 1;
            buffer_attach(width + dw, height + dh);   /* on its own: nobody asked */
        }
    }
}
