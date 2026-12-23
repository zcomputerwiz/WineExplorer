/*
 * xfilm: reads a rectangle of the composed X screen as fast as it can and writes the frames as shell-drive's NAME.film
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

/* Usage: xfilm FILE MS X Y W H     the frame times are unix milliseconds; shell-drive logs its own ("T0 NAME ...")
 * Build: gcc -O2 -o xfilm xfilm.c -lX11 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

int main(int argc, char **argv)
{
    Display *dpy = XOpenDisplay(NULL);
    int ms, x, y, w, h, n = 0, max, head[3];
    double start, *times;
    char *bits;
    size_t size;
    FILE *f;

    if (!dpy || argc < 7) return 1;
    ms = atoi(argv[2]); x = atoi(argv[3]); y = atoi(argv[4]); w = atoi(argv[5]); h = atoi(argv[6]);
    if (!w) w = DisplayWidth(dpy, 0);
    if (!h) h = DisplayHeight(dpy, 0);
    max = ms / 16 + 4;
    size = (size_t)w * h * 4;
    times = calloc(max, sizeof(double));
    bits = malloc(size * max);
    if (!bits) return 2;
    for (start = now_ms(); n < max && now_ms() - start < ms; n++)
    {
        double t = now_ms();
        XImage *image = XGetImage(dpy, DefaultRootWindow(dpy), x, y, w, h, AllPlanes, ZPixmap);
        int row;
        if (!image) return 3;
        times[n] = t;
        for (row = 0; row < h; row++) memcpy(bits + size * n + (size_t)row * w * 4, image->data + (size_t)row * image->bytes_per_line, w * 4);
        XDestroyImage(image);
        t = now_ms() - t;
        if (t < 16) usleep((16 - t) * 1000);
    }
    if (!(f = fopen(argv[1], "wb"))) return 4;
    head[0] = w; head[1] = h; head[2] = n;
    fwrite(head, sizeof(head), 1, f);
    fwrite(times, sizeof(double), n, f);
    fwrite(bits, size, n, f);
    fclose(f);
    return 0;
}
