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
 * Environment (BINT-3 cases): RESNAP_SNAP=N answers every configure with its size rounded down to a multiple of N (a
 * terminal's cells: it never commits a box it cannot fill exactly); RESNAP_NOACK=max stops acknowledging configures from
 * the first one that maximizes it (a client that hangs); RESNAP_TITLE sets the title. Each configure is printed ("configure W H"), so
 * a case can count them; 20 within one second print "configure storm" once (a compositor configuring on every round
 * trip).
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
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <wayland-client.h>
#include "xdg-shell-client.h"
#include "xdg-decoration-client.h"

static struct zxdg_decoration_manager_v1 *decoration_manager;   /* server-side frame: without it the shell hosts no frame */
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm_base;
static struct wl_surface *surface;
static int width = 240, height = 180, want_w, want_h;
static int snap;               /* RESNAP_SNAP */
static const char *noack;      /* RESNAP_NOACK */
static const char *fsfile;     /* RESNAP_FSFILE */
static int min_asked;
static const char *minfile;    /* RESNAP_MINFILE: existing at the start, minimized is requested before the first commit */
static int fs_asked;
static const char *maxfile;    /* RESNAP_MAXFILE */
static int max_asked;
static const char *togglefile;   /* RESNAP_TOGGLEFILE */
static int cfg_fullscreen;     /* the last configure had the fullscreen state */
static struct timespec toggle_seen;
static int hung;               /* RESNAP_NOACK=max and maximized once: no acknowledgement any more */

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
    int w = want_w, h = want_h;

    /* a compositor that configures on every round trip (BINT-3 review: a maximized native asked again after each of
     * its commits) shows as 20 configures within a second; a case greps for the line */
    static double times[20];
    static int next, storm;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    double t = now.tv_sec + now.tv_nsec / 1e9;
    if (times[next] && t - times[next] < 1.0 && !storm) { storm = 1; printf("configure storm\n"); }
    times[next] = t;
    next = (next + 1) % 20;
    printf("configure %d %d\n", want_w, want_h);
    fflush(stdout);
    if (hung) return;   /* no acknowledgement, no commit */
    xdg_surface_ack_configure(xdg, serial);
    if (snap > 1 && w > snap && h > snap) { w -= w % snap; h -= h % snap; }
    /* every acknowledged configure is answered with a new frame (as a terminal redraws), at the size it chose */
    if (w > 0 && h > 0) buffer_attach(w, h);
    else buffer_attach(width, height);
}
static const struct xdg_surface_listener surface_listener = { surface_configure };

static void top_configure(void *data, struct xdg_toplevel *top, int32_t w, int32_t h, struct wl_array *states)
{
    uint32_t *state;

    want_w = w;
    want_h = h;
    cfg_fullscreen = 0;
    wl_array_for_each(state, states)
        if (*state == XDG_TOPLEVEL_STATE_FULLSCREEN) cfg_fullscreen = 1;
    wl_array_for_each(state, states)
        if (*state == XDG_TOPLEVEL_STATE_MAXIMIZED && noack && !strcmp(noack, "max")) hung = 1;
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
    if (getenv("RESNAP_SNAP")) snap = atoi(getenv("RESNAP_SNAP"));
    noack = getenv("RESNAP_NOACK");
    fsfile = getenv("RESNAP_FSFILE");
    maxfile = getenv("RESNAP_MAXFILE");
    minfile = getenv("RESNAP_MINFILE");
    togglefile = getenv("RESNAP_TOGGLEFILE");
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
    xdg_toplevel_set_title(top, getenv("RESNAP_TITLE") ? getenv("RESNAP_TITLE") : "Wex resnap client");
    xdg_toplevel_set_app_id(top, "wex-real");
    /* RESNAP_FSFILE existing at the start: full screen requested before the first commit (foot --fullscreen), BINT-24 */
    if (fsfile && !access(fsfile, F_OK))
    {
        fs_asked = 1;
        xdg_toplevel_set_fullscreen(top, NULL);
    }
    /* RESNAP_MAXFILE existing at the start: maximized requested before the first commit (a program started maximized) */
    if (maxfile && !access(maxfile, F_OK))
    {
        max_asked = 1;
        xdg_toplevel_set_maximized(top);
    }
    if (minfile && !access(minfile, F_OK)) { min_asked = 1; xdg_toplevel_set_minimized(top); }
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
        /* RESNAP_FSFILE: the client asks for full screen while the file exists and gives it up when it is gone (a
         * terminal's F11), BINT-23 */
        /* RESNAP_TOGGLEFILE: each touch of the file is an F11: unset when the last configure had full screen, else set
         * (toolkits decide by the state they were last told), BINT-24 */
        if (togglefile)
        {
            struct stat st;
            if (!stat(togglefile, &st) && (st.st_mtim.tv_sec != toggle_seen.tv_sec || st.st_mtim.tv_nsec != toggle_seen.tv_nsec))
            {
                toggle_seen = st.st_mtim;
                printf("toggle: %s\n", cfg_fullscreen ? "unset_fullscreen" : "set_fullscreen");
                fflush(stdout);
                if (cfg_fullscreen) xdg_toplevel_unset_fullscreen(top); else xdg_toplevel_set_fullscreen(top, NULL);
            }
        }
        /* RESNAP_MAXFILE: the client asks to be maximized while the file exists and gives it up when it is gone */
        if (maxfile)
        {
            int want = !access(maxfile, F_OK);
            if (want != max_asked)
            {
                max_asked = want;
                if (want) xdg_toplevel_set_maximized(top); else xdg_toplevel_unset_maximized(top);
            }
        }
        /* RESNAP_MINFILE appearing later: the client minimizes itself once (its own button), and again after the file went */
        if (minfile)
        {
            int want = !access(minfile, F_OK);
            if (want && !min_asked) xdg_toplevel_set_minimized(top);
            min_asked = want;
        }
        if (fsfile)
        {
            int want = !access(fsfile, F_OK);
            if (want != fs_asked)
            {
                fs_asked = want;
                if (want) xdg_toplevel_set_fullscreen(top, NULL); else xdg_toplevel_unset_fullscreen(top);
            }
        }
    }
}
