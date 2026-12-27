/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* x11-own-frame-client.c FILE [frame]: an X11 window without the window manager's frame (_MOTIF_WM_HINTS), as programs that draw their own
 * have it, 420x300 at 430,236; with "frame" one that has it. FILE says max, fs or none: it asks the window manager for that state. Prints its place on each
 * change. gcc -o x11-own-frame-client x11-own-frame-client.c -lX11 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static Display *d; static Window w, root;
static void state( const char *a, const char *b, int on )
{
    XEvent e = {0}; e.xclient.type = ClientMessage; e.xclient.window = w; e.xclient.format = 32;
    e.xclient.message_type = XInternAtom( d, "_NET_WM_STATE", 0 ); e.xclient.data.l[0] = on;
    e.xclient.data.l[1] = XInternAtom( d, a, 0 ); e.xclient.data.l[2] = b ? XInternAtom( d, b, 0 ) : 0; e.xclient.data.l[3] = 1;
    XSendEvent( d, root, 0, SubstructureRedirectMask | SubstructureNotifyMask, &e );
}
int main( int c, char **v )
{
    long motif[5] = { 2, 0, 0, 0, 0 }; char now[16] = "none", want[16]; int x, y, ox = -1, oy = -1; Window child; XWindowAttributes a, o = {0};
    setvbuf( stdout, 0, _IONBF, 0 ); d = XOpenDisplay( 0 ); root = DefaultRootWindow( d );
    w = XCreateSimpleWindow( d, root, 430, 236, 420, 300, 0, 0, 0x338855 ); XStoreName( d, w, "x11own" );
    XSizeHints h = { .flags = USPosition | PSize, .x = 430, .y = 236, .width = 420, .height = 300 }; XSetWMNormalHints( d, w, &h );
    Atom m = XInternAtom( d, "_MOTIF_WM_HINTS", 0 ); if (c < 3) XChangeProperty( d, w, m, m, 32, 0, (void *)motif, 5 ); XMapWindow( d, w );
    for (;;)
    {
        FILE *f = fopen( v[1], "r" );
        if (f) { if (fscanf( f, "%15s", want ) == 1 && strcmp( want, now )) {
            if (!strcmp( now, "max" )) state( "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ", 0 );
            if (!strcmp( now, "fs" )) state( "_NET_WM_STATE_FULLSCREEN", 0, 0 );
            if (!strcmp( want, "max" )) state( "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ", 1 );
            if (!strcmp( want, "fs" )) state( "_NET_WM_STATE_FULLSCREEN", 0, 1 );
            strcpy( now, want ); } fclose( f ); }
        while (XPending( d )) { XEvent e; XNextEvent( d, &e ); }
        XGetWindowAttributes( d, w, &a ); XTranslateCoordinates( d, w, root, 0, 0, &x, &y, &child );
        if (x != ox || y != oy || a.width != o.width || a.height != o.height) printf( "%s: %d,%d %dx%d\n", now, x, y, a.width, a.height );
        ox = x; oy = y; o = a; usleep( 100000 );
    }
}
