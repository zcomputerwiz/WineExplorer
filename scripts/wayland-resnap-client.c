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
 * RESNAP_CSD=1: the client draws its own frame, as GTK programs do: 338855 with a transparent margin of 14 px (12 above), which is
 * not part of its window (set_window_geometry) and is gone while it is maximized or full screen; the first 40 rows are 224466
 * (its header bar), not in full screen. The button moves it by the header bar and sizes it by its corners (20 pixels, inside). RESNAP_FSFILE may hold a number: full screen on that output (1: the first by its name), and on another one when it changes, BINT-123, BINT-125.
 *
 * RESNAP_STATES=1: the printed configure ends with "maximized" or "full screen", as with RESNAP_CSD. RESNAP_HOLDFILE: while the
 * file exists no configure is answered; the last one is when it is gone (a client that is busy for a while).
 *
 * Build: wayland-scanner client-header /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml xdg-shell-client.h
 *        wayland-scanner private-code  /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml xdg-shell-code.c
 *        wayland-scanner client-header /usr/share/wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml xdg-decoration-client.h
 *        wayland-scanner private-code  /usr/share/wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml xdg-decoration-code.c
 *        gcc -o wayland-resnap-client wayland-resnap-client.c xdg-shell-code.c xdg-decoration-code.c -lwayland-client
 */
#define _GNU_SOURCE
#include <fcntl.h>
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
static struct xdg_surface *xdg_surface;
static int csd;                /* RESNAP_CSD */
static int states_printed;     /* RESNAP_STATES */
static const char *holdfile;   /* RESNAP_HOLDFILE */
static uint32_t held;          /* the serial of the configure to answer when the file is gone */
static struct { struct wl_output *output; char name[32]; } outputs[4];
static int output_count;
static int cfg_fullscreen;     /* the last configure had the fullscreen state */
static int cfg_maximized;      /* and the maximized one */
static struct xdg_toplevel *toplevel;
static struct wl_seat *seat;
static int pointer_x, pointer_y;   /* in the window, without its shadow */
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
static struct timespec toggle_seen;
static int hung;               /* RESNAP_NOACK=max and maximized once: no acknowledgement any more */

static void buffer_attach(int w, int h)
{
    int shadow = csd && !cfg_fullscreen && !cfg_maximized, left = shadow ? 14 : 0, top = shadow ? 12 : 0;
    int header = csd && !cfg_fullscreen ? 40 : 0;
    int bw = w + 2 * left, bh = h + top + left, stride = bw * 4, size = stride * bh;
    int fd = memfd_create("resnap", 0);
    uint32_t *px;
    struct wl_shm_pool *pool;
    struct wl_buffer *buffer;
    int x, y;

    if (fd < 0 || ftruncate(fd, size)) exit(1);
    px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (px == MAP_FAILED) exit(1);
    for (y = 0; y < bh; y++)
        for (x = 0; x < bw; x++)
            px[y * bw + x] = x < left || x >= left + w || y < top || y >= top + h ? 0 : y < top + header ? 0xff224466 : 0xff338855;
    munmap(px, size);
    pool = wl_shm_create_pool(shm, fd, size);
    buffer = wl_shm_pool_create_buffer(pool, 0, bw, bh, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage_buffer(surface, 0, 0, bw, bh);
    if (csd) xdg_surface_set_window_geometry(xdg_surface, left, top, w, h);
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
    printf("configure %d %d%s\n", want_w, want_h, !csd && !states_printed ? "" : cfg_fullscreen ? " full screen" : cfg_maximized ? " maximized" : "");
    fflush(stdout);
    if (hung) return;   /* no acknowledgement, no commit */
    if (holdfile && !access(holdfile, F_OK)) { held = serial; return; }
    held = 0;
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
    cfg_fullscreen = cfg_maximized = 0;
    wl_array_for_each(state, states)
    {
        if (*state == XDG_TOPLEVEL_STATE_FULLSCREEN) cfg_fullscreen = 1;
        if (*state == XDG_TOPLEVEL_STATE_MAXIMIZED) cfg_maximized = 1;
    }
    wl_array_for_each(state, states)
        if (*state == XDG_TOPLEVEL_STATE_MAXIMIZED && noack && !strcmp(noack, "max")) hung = 1;
}
static void top_close(void *data, struct xdg_toplevel *top) { exit(0); }
static void top_bounds(void *data, struct xdg_toplevel *top, int32_t w, int32_t h) {}
static void top_caps(void *data, struct xdg_toplevel *top, struct wl_array *caps) {}
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close, top_bounds, top_caps };

static void pointer_at(wl_fixed_t x, wl_fixed_t y)
{
    int shadow = !cfg_fullscreen && !cfg_maximized;
    pointer_x = wl_fixed_to_int(x) - (shadow ? 14 : 0);
    pointer_y = wl_fixed_to_int(y) - (shadow ? 12 : 0);
}
static void pointer_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y) { pointer_at(x, y); }
static void pointer_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {}
static void pointer_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y) { pointer_at(x, y); }
static void pointer_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t button, uint32_t state)
{
    uint32_t edges = (pointer_y < 20 ? XDG_TOPLEVEL_RESIZE_EDGE_TOP : pointer_y >= height - 20 ? XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM : 0);
    uint32_t side = (pointer_x < 20 ? XDG_TOPLEVEL_RESIZE_EDGE_LEFT : pointer_x >= width - 20 ? XDG_TOPLEVEL_RESIZE_EDGE_RIGHT : 0);

    if (state != WL_POINTER_BUTTON_STATE_PRESSED) return;
    printf("button at %d %d\n", pointer_x, pointer_y);
    if (edges && side) xdg_toplevel_resize(toplevel, seat, serial, edges | side);
    else if (pointer_y < 40) xdg_toplevel_move(toplevel, seat, serial);
}
static void pointer_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value) {}
static const struct wl_pointer_listener pointer_listener = { pointer_enter, pointer_leave, pointer_motion, pointer_button, pointer_axis };

static void output_geometry(void *data, struct wl_output *output, int32_t x, int32_t y, int32_t w, int32_t h, int32_t sub,
                            const char *make, const char *model, int32_t transform)
{
}
static void output_mode(void *data, struct wl_output *output, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {}
static void output_done(void *data, struct wl_output *output) {}
static void output_scale(void *data, struct wl_output *output, int32_t scale) {}
static void output_name(void *data, struct wl_output *output, const char *name)
{
    int i;
    for (i = 0; i < output_count; i++)
        if (outputs[i].output == output) snprintf(outputs[i].name, sizeof(outputs[i].name), "%s", name);
}
static void output_description(void *data, struct wl_output *output, const char *description) {}
static const struct wl_output_listener output_listener = { output_geometry, output_mode, output_done, output_scale, output_name, output_description };

/* the output that RESNAP_FSFILE names, NULL without a number */
/* RESNAP_FSFILE: 0 when it is not there, 1 without a number, 1 + the number of the output */
static int wanted_fullscreen(void)
{
    char text[8] = "";
    int fd = open(fsfile, O_RDONLY);

    if (fd < 0) return 0;
    if (read(fd, text, sizeof(text) - 1) < 0) text[0] = 0;
    close(fd);
    return 1 + atoi(text);
}

static struct wl_output *wanted_output(int want)
{
    int i, first = 0;

    if (want < 2 || !output_count) return NULL;
    for (i = 1; i < output_count; i++) if (strcmp(outputs[i].name, outputs[first].name) < 0) first = i;
    if (want == 2) return outputs[first].output;
    for (i = 0; i < output_count; i++) if (i != first) return outputs[i].output;
    return NULL;
}

static void global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version)
{
    if (!strcmp(iface, "wl_compositor")) compositor = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
    else if (!strcmp(iface, "wl_shm")) shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, "wl_output") && output_count < 4)
    {
        outputs[output_count].output = wl_registry_bind(reg, name, &wl_output_interface, 4);   /* 4: its name; wlroots says 0,0 for the place of every output */
        wl_output_add_listener(outputs[output_count++].output, &output_listener, NULL);
    }
    else if (csd && !strcmp(iface, "wl_seat"))
    {
        seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
        wl_pointer_add_listener(wl_seat_get_pointer(seat), &pointer_listener, NULL);
    }
    else if (!csd && !strcmp(iface, "zxdg_decoration_manager_v1"))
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
    csd = getenv("RESNAP_CSD") != NULL;
    states_printed = getenv("RESNAP_STATES") != NULL;
    holdfile = getenv("RESNAP_HOLDFILE");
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
    xdg_surface = xdg = xdg_wm_base_get_xdg_surface(wm_base, surface);
    xdg_surface_add_listener(xdg, &surface_listener, NULL);
    toplevel = top = xdg_surface_get_toplevel(xdg);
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
        if (held && access(holdfile, F_OK)) surface_configure(NULL, xdg, held);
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
            int want = wanted_fullscreen();
            if (want != fs_asked)
            {
                fs_asked = want;
                if (want) xdg_toplevel_set_fullscreen(top, wanted_output(want)); else xdg_toplevel_unset_fullscreen(top);
            }
        }
    }
}
