/*
 * A window manager of the smallest kind for lab displays (Xvfb), so that Wine's managed windows can be maximized,
 * minimized and restored: winex11 leaves the size of a maximized window to the window manager. It draws nothing, keeps
 * no borders, and reserves PANEL pixels at the bottom of the screen, as a taskbar would.
 *
 * Build: gcc -O1 -Wall -o lab-wm lab-wm.c -lX11
 * Use:   DISPLAY=:99 ./lab-wm [PANEL [MODE]] &
 *        MODE "repeat": writes each _NET_WM_STATE again 50 and 100 ms later, before it looks at the next request;
 *        MODE "refuse": does not maximize a window that was shown before, and writes its unchanged state instead;
 *        MODE "refuse-after": the same, only for a window that has been in full screen.
 *
 * Copyright 2026 WineExplorer contributors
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>

#define MAX_CLIENTS 64

struct client
{
    Window window;
    XRectangle normal;   /* where it goes when it is restored */
    int maximized, fullscreen, was_fullscreen;
};

static Display *display;
static Window root;
static int width, height, panel, repeat, refuse, refuse_after;
static struct client clients[MAX_CLIENTS];
static Atom wm_state, wm_change_state, net_state, max_vert, max_horz, fullscreen, active_window;

static int ignore_error( Display *d, XErrorEvent *event )
{
    if (event->error_code == BadAccess && event->request_code == 2 /* X_ChangeWindowAttributes */)
    {
        fprintf( stderr, "another window manager is running\n" );
        exit( 1 );
    }
    return 0;   /* windows go away at any time */
}

static struct client *find_client( Window window, int add )
{
    struct client *unused = NULL;
    int i;

    for (i = 0; i < MAX_CLIENTS; i++)
    {
        if (clients[i].window == window) return &clients[i];
        if (!clients[i].window && !unused) unused = &clients[i];
    }
    if (!add || !unused) return NULL;
    unused->window = window;
    unused->maximized = unused->fullscreen = unused->was_fullscreen = 0;
    return unused;
}

static void set_wm_state( Window window, long state )
{
    long data[2] = { state, None };
    XChangeProperty( display, window, wm_state, wm_state, 32, PropModeReplace, (unsigned char *)data, 2 );
}

static void remember( struct client *client )
{
    XWindowAttributes attr;

    if (client->maximized || client->fullscreen || !XGetWindowAttributes( display, client->window, &attr )) return;
    client->normal.x = attr.x;
    client->normal.y = attr.y;
    client->normal.width = attr.width;
    client->normal.height = attr.height;
}

/* ICCCM 4.1.5: a client that asks for the position and size it has gets no ConfigureNotify from the server, and waits
 * for the window manager's */
static void notify_configure( Window window )
{
    XWindowAttributes attr;
    XEvent event = { .type = ConfigureNotify };

    if (!XGetWindowAttributes( display, window, &attr )) return;
    event.xconfigure.event = event.xconfigure.window = window;
    event.xconfigure.x = attr.x;
    event.xconfigure.y = attr.y;
    event.xconfigure.width = attr.width;
    event.xconfigure.height = attr.height;
    event.xconfigure.border_width = attr.border_width;
    event.xconfigure.above = None;
    event.xconfigure.override_redirect = attr.override_redirect;
    XSendEvent( display, window, False, StructureNotifyMask, &event );
}

static void apply( struct client *client )
{
    XRectangle rect = client->normal;
    Atom states[3];
    int count = 0, i;

    if (client->maximized)
    {
        states[count++] = max_vert;
        states[count++] = max_horz;
    }
    if (client->fullscreen) states[count++] = fullscreen;
    XChangeProperty( display, client->window, net_state, XA_ATOM, 32, PropModeReplace, (unsigned char *)states, count );
    if (client->maximized || client->fullscreen)
    {
        rect.x = rect.y = 0;
        rect.width = width;
        rect.height = client->fullscreen ? height : height - panel;
    }
    printf( "window %lx: maximized %d, full screen %d, %d,%d %dx%d\n", client->window, client->maximized,
            client->fullscreen, rect.x, rect.y, rect.width, rect.height );
    XMoveResizeWindow( display, client->window, rect.x, rect.y, rect.width, rect.height );
    for (i = 0; i < 2 && repeat; i++)
    {
        XSync( display, False );
        usleep( 50000 );
        XChangeProperty( display, client->window, net_state, XA_ATOM, 32, PropModeReplace, (unsigned char *)states, count );
    }
}

static void focus( Window window )
{
    XRaiseWindow( display, window );
    XSetInputFocus( display, window, RevertToPointerRoot, CurrentTime );
    XChangeProperty( display, root, active_window, XA_WINDOW, 32, PropModeReplace, (unsigned char *)&window, 1 );
}

/* a window is mapped with the states it asks for in its property */
static void map_request( Window window )
{
    struct client *client = find_client( window, 1 );
    unsigned long count = 0, left, i;
    unsigned char *data = NULL;
    Atom type;
    int format;

    if (!client) return;
    remember( client );
    if (!XGetWindowProperty( display, window, net_state, 0, 32, False, XA_ATOM, &type, &format, &count, &left, &data ) && data)
    {
        for (i = 0; i < count; i++)
        {
            if (((Atom *)data)[i] == max_vert) client->maximized = 1;
            if (((Atom *)data)[i] == fullscreen) client->fullscreen = 1;
        }
        XFree( data );
    }
    if (client->maximized || client->fullscreen) apply( client );
    set_wm_state( window, NormalState );
    XMapWindow( display, window );
    focus( window );
}

static void configure_request( const XConfigureRequestEvent *event )
{
    struct client *client = find_client( event->window, 0 );
    unsigned int mask = event->value_mask & ~(CWSibling | CWBorderWidth);
    XWindowChanges changes = { .x = event->x, .y = event->y, .width = event->width, .height = event->height,
                               .stack_mode = event->detail };

    if (event->value_mask & CWSibling) mask &= ~CWStackMode;
    if (client && (client->maximized || client->fullscreen))
    {
        apply( client );   /* the window manager's decision */
        notify_configure( event->window );
        return;
    }
    XConfigureWindow( display, event->window, mask, &changes );
    notify_configure( event->window );
}

static int new_value( long action, int old )
{
    return action == 2 ? !old : action == 1;
}

static void client_message( const XClientMessageEvent *event )
{
    struct client *client = find_client( event->window, 0 );

    if (!client) return;
    if (event->message_type == net_state)
    {
        remember( client );
        if (event->data.l[1] == max_vert || event->data.l[2] == max_vert)
            client->maximized = new_value( event->data.l[0], client->maximized ) && !refuse &&
                                !(refuse_after && client->was_fullscreen);
        if (event->data.l[1] == fullscreen || event->data.l[2] == fullscreen)
        {
            client->fullscreen = new_value( event->data.l[0], client->fullscreen );
            client->was_fullscreen = 1;
        }
        apply( client );
    }
    else if (event->message_type == wm_change_state && event->data.l[0] == IconicState)
    {
        printf( "window %lx: iconic\n", client->window );
        set_wm_state( client->window, IconicState );
        XUnmapWindow( display, client->window );
    }
    else if (event->message_type == active_window) focus( client->window );
}

int main( int argc, char **argv )
{
    Atom supported[6];
    long area[4];
    Window check;
    XEvent event;

    if (!(display = XOpenDisplay( NULL ))) return 1;
    root = DefaultRootWindow( display );
    width = DisplayWidth( display, DefaultScreen( display ) );
    height = DisplayHeight( display, DefaultScreen( display ) );
    panel = argc > 1 ? atoi( argv[1] ) : 0;
    repeat = argc > 2 && !strcmp( argv[2], "repeat" );
    refuse = argc > 2 && !strcmp( argv[2], "refuse" );
    refuse_after = argc > 2 && !strcmp( argv[2], "refuse-after" );
    setlinebuf( stdout );
    XSetErrorHandler( ignore_error );

    wm_state = XInternAtom( display, "WM_STATE", False );
    wm_change_state = XInternAtom( display, "WM_CHANGE_STATE", False );
    supported[0] = net_state = XInternAtom( display, "_NET_WM_STATE", False );
    supported[1] = max_vert = XInternAtom( display, "_NET_WM_STATE_MAXIMIZED_VERT", False );
    supported[2] = max_horz = XInternAtom( display, "_NET_WM_STATE_MAXIMIZED_HORZ", False );
    supported[3] = fullscreen = XInternAtom( display, "_NET_WM_STATE_FULLSCREEN", False );
    supported[4] = active_window = XInternAtom( display, "_NET_ACTIVE_WINDOW", False );
    supported[5] = XInternAtom( display, "_NET_WORKAREA", False );

    XSelectInput( display, root, SubstructureRedirectMask | SubstructureNotifyMask );
    XSync( display, False );

    check = XCreateSimpleWindow( display, root, -10, -10, 1, 1, 0, 0, 0 );
    XChangeProperty( display, root, XInternAtom( display, "_NET_SUPPORTED", False ), XA_ATOM, 32, PropModeReplace,
                     (unsigned char *)supported, 6 );
    XChangeProperty( display, root, XInternAtom( display, "_NET_SUPPORTING_WM_CHECK", False ), XA_WINDOW, 32,
                     PropModeReplace, (unsigned char *)&check, 1 );
    XChangeProperty( display, check, XInternAtom( display, "_NET_SUPPORTING_WM_CHECK", False ), XA_WINDOW, 32,
                     PropModeReplace, (unsigned char *)&check, 1 );
    XChangeProperty( display, check, XInternAtom( display, "_NET_WM_NAME", False ),
                     XInternAtom( display, "UTF8_STRING", False ), 8, PropModeReplace, (unsigned char *)"lab-wm", 6 );
    area[0] = area[1] = 0;
    area[2] = width;
    area[3] = height - panel;
    XChangeProperty( display, root, supported[5], XA_CARDINAL, 32, PropModeReplace, (unsigned char *)area, 4 );
    printf( "lab-wm: screen %dx%d, panel %d\n", width, height, panel );

    for (;;)
    {
        XNextEvent( display, &event );
        switch (event.type)
        {
        case MapRequest: map_request( event.xmaprequest.window ); break;
        case ConfigureRequest: configure_request( &event.xconfigurerequest ); break;
        case ClientMessage: client_message( &event.xclient ); break;
        case UnmapNotify:
        {
            /* ICCCM 4.1.4: withdrawn by its client, which sends this itself; the states end with that */
            struct client *client = event.xunmap.send_event ? find_client( event.xunmap.window, 0 ) : NULL;
            if (!client) break;
            client->window = None;
            XDeleteProperty( display, event.xunmap.window, net_state );
            set_wm_state( event.xunmap.window, WithdrawnState );
            break;
        }
        case DestroyNotify:
        {
            struct client *client = find_client( event.xdestroywindow.window, 0 );
            if (client) client->window = None;
            break;
        }
        }
    }
}
