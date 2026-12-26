/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    Display *dpy;
    Window root;
    XWindowAttributes wa;
    XImage *img;
    FILE *fp;
    int x, y;
    unsigned long rm, gm, bm;
    int rs = 0, gs = 0, bs = 0;

    if (argc < 2) return 2;
    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "cannot open display\n"); return 1; }
    root = DefaultRootWindow(dpy);
    XGetWindowAttributes(dpy, root, &wa);
    img = XGetImage(dpy, root, 0, 0, wa.width, wa.height, AllPlanes, ZPixmap);
    if (!img) { fprintf(stderr, "XGetImage failed\n"); return 1; }
    rm = img->red_mask; gm = img->green_mask; bm = img->blue_mask;
    while (rm && !(rm & 1)) { rm >>= 1; rs++; }
    while (gm && !(gm & 1)) { gm >>= 1; gs++; }
    while (bm && !(bm & 1)) { bm >>= 1; bs++; }
    fp = fopen(argv[1], "wb");
    if (!fp) return 1;
    fprintf(fp, "P6\n%d %d\n255\n", wa.width, wa.height);
    for (y = 0; y < wa.height; y++)
    {
        for (x = 0; x < wa.width; x++)
        {
            unsigned long p = XGetPixel(img, x, y);
            unsigned char rgb[3];
            rgb[0] = (unsigned char)(((p & img->red_mask) >> rs) * 255 / (rm ? rm : 1));
            rgb[1] = (unsigned char)(((p & img->green_mask) >> gs) * 255 / (gm ? gm : 1));
            rgb[2] = (unsigned char)(((p & img->blue_mask) >> bs) * 255 / (bm ? bm : 1));
            fwrite(rgb, 1, 3, fp);
        }
    }
    fclose(fp);
    XDestroyImage(img);
    XCloseDisplay(dpy);
    return 0;
}
