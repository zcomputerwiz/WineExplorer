/*
 * Keys of one input device of an X server
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * x11-key-device NAME: prints the device's number, for xkbcomp -i
 * x11-key-device --group: prints the active layout (group) of the keyboard map, from 0
 * x11-key-device NAME KEYCODE...: presses the keys of that device in this order and lets go of them in the other
 * A session has several keyboards, each with a layout of its own; the X server tells the layout of one with its first key press.
 * xdotool always types on the XTEST keyboard, and its AltGr is another key (92) than a real keyboard's (108).
 * Build: gcc -o x11-key-device x11-key-device.c -lX11 -lXi -ldl (libXtst.so.6 is loaded, its headers are not needed)
 */
#include <X11/Xlib.h>
#include <X11/XKBlib.h>
#include <X11/extensions/XInput.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main( int argc, char **argv )
{
    int (*fake)( Display *, XDevice *, unsigned int, Bool, int *, int, unsigned long );
    Display *display = XOpenDisplay( NULL );
    void *lib = dlopen( "libXtst.so.6", RTLD_NOW );
    XDeviceInfo *list;
    XDevice *device;
    int i, count;

    if (display && argc == 2 && !strcmp( argv[1], "--group" ))
    {
        XkbStateRec state;
        if (XkbGetState( display, XkbUseCoreKbd, &state )) return 1;
        printf( "%d\n", state.group );
        return 0;
    }
    if (!display || !lib || !(fake = dlsym( lib, "XTestFakeDeviceKeyEvent" )) || argc < 2) return 2;
    list = XListInputDevices( display, &count );
    for (i = 0; i < count && strcmp( list[i].name, argv[1] ); i++) ;
    if (i == count)
    {
        fprintf( stderr, "no device \"%s\"\n", argv[1] );
        return 1;
    }
    if (argc == 2)
    {
        printf( "%lu\n", list[i].id );
        return 0;
    }
    if (!(device = XOpenDevice( display, list[i].id ))) return 1;
    for (i = 2; i < argc; i++)
    {
        fake( display, device, atoi( argv[i] ), True, NULL, 0, 0 );
        XSync( display, False );
        usleep( 80000 );
    }
    for (i = argc - 1; i >= 2; i--)
    {
        fake( display, device, atoi( argv[i] ), False, NULL, 0, 0 );
        XSync( display, False );
        usleep( 80000 );
    }
    return 0;
}
