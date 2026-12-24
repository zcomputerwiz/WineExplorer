/*
 * An X client that takes the pointer, moves it and lets go, as a menu or a window manager does
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * x11-grab-move X Y: the others get no motion event for this movement, only the enter event when the grab ends.
 * Test: scripts/wexbuild-root/x11-mouse-echo.sh. Build: gcc -o x11-grab-move x11-grab-move.c -lX11
 */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main( int argc, char **argv )
{
    Display *display = XOpenDisplay( NULL );
    Window root;

    if (argc < 3 || !display) return 2;
    root = DefaultRootWindow( display );
    if (XGrabPointer( display, root, False, PointerMotionMask | ButtonPressMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync,
                      None, None, CurrentTime ) != GrabSuccess) { printf( "no grab\n" ); return 1; }
    XSync( display, False );
    usleep( 300000 );
    XWarpPointer( display, None, root, 0, 0, 0, 0, atoi( argv[1] ), atoi( argv[2] ) );
    XSync( display, False );
    usleep( 300000 );
    XUngrabPointer( display, CurrentTime );
    XCloseDisplay( display );
    return 0;
}
