/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Minimal X11 root screenshot capture to PNG using libX11 + libpng.
 * Usage: updates-window-grab OUT.png
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <png.h>

int main(int argc, char **argv)
{
    Display *dpy;
    Window root;
    XWindowAttributes wa;
    XImage *img;
    FILE *fp;
    png_structp png;
    png_infop info;
    uint8_t *row;
    int x, y;

    if (argc < 2)
    {
        fprintf(stderr, "usage: %s OUT.png\n", argv[0]);
        return 2;
    }
    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "cannot open display\n"); return 1; }
    root = DefaultRootWindow(dpy);
    XGetWindowAttributes(dpy, root, &wa);
    img = XGetImage(dpy, root, 0, 0, wa.width, wa.height, AllPlanes, ZPixmap);
    if (!img) { fprintf(stderr, "XGetImage failed\n"); XCloseDisplay(dpy); return 1; }

    fp = fopen(argv[1], "wb");
    if (!fp) { perror("fopen"); XDestroyImage(img); XCloseDisplay(dpy); return 1; }
    png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    info = png_create_info_struct(png);
    if (setjmp(png_jmpbuf(png)))
    {
        png_destroy_write_struct(&png, &info);
        fclose(fp);
        XDestroyImage(img);
        XCloseDisplay(dpy);
        return 1;
    }
    png_init_io(png, fp);
    png_set_IHDR(png, info, wa.width, wa.height, 8, PNG_COLOR_TYPE_RGB,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_set_filter(png, 0, PNG_FILTER_NONE);
    png_write_info(png, info);

    row = malloc((size_t)wa.width * 3);
    for (y = 0; y < wa.height; y++)
    {
        for (x = 0; x < wa.width; x++)
        {
            unsigned long p = XGetPixel(img, x, y);
            row[x * 3 + 0] = (uint8_t)((p >> 16) & 0xff);
            row[x * 3 + 1] = (uint8_t)((p >> 8) & 0xff);
            row[x * 3 + 2] = (uint8_t)(p & 0xff);
        }
        png_write_row(png, row);
    }
    free(row);
    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    fclose(fp);
    XDestroyImage(img);
    XCloseDisplay(dpy);
    return 0;
}
