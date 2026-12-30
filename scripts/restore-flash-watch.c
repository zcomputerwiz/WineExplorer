/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * restore-flash-watch X Y SECONDS (X11): reads one pixel of the screen every millisecond and prints each colour it shows with
 * its time in milliseconds. A colour that stands shorter than a frame is seen here, not in a series of screenshots.
 *
 * Build: gcc -O2 -o restore-flash-watch restore-flash-watch.c -lX11 */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

static double now(void)
{
    struct timespec ts;
    clock_gettime( CLOCK_MONOTONIC, &ts );
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

int main( int argc, char **argv )
{
    Display *display = XOpenDisplay( NULL );
    unsigned long last = ~0ul, pixel;
    double start = now(), since = start;
    XImage *image;
    int x, y, seconds;

    if (argc < 4 || !display) return 1;
    x = atoi( argv[1] );
    y = atoi( argv[2] );
    seconds = atoi( argv[3] );
    while (now() - start < seconds * 1000.0)
    {
        if (!(image = XGetImage( display, DefaultRootWindow( display ), x, y, 1, 1, AllPlanes, ZPixmap ))) return 1;
        pixel = XGetPixel( image, 0, 0 ) & 0xffffff;
        XDestroyImage( image );
        if (pixel != last)
        {
            if (last != ~0ul) printf( "%06lx %.1f\n", last, now() - since );
            last = pixel;
            since = now();
        }
        usleep( 1000 );
    }
    printf( "%06lx %.1f\n", last, now() - since );
    return 0;
}
