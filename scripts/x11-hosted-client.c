/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* x11-hosted-client.c NAME X Y WIDTH HEIGHT COLOR [inner] [relative] [gl] [dialog|modal]: an X11 program for x11-hosted-remade.sh.
 *   inner     has a window of its own in the middle, 60 x 40, white
 *   relative  has its parent's background (ParentRelative) and paints its colour itself
 *   gl        paints with OpenGL, all the time
 *   dialog    opens a dialog: NAME-dialog, 160 x 90, black on its colour's complement, to the right of it
 *   modal     the same, and the dialog says that it locks the window (_NET_WM_STATE_MODAL)
 * Says on stdout: "root" when it is given back to the root window, "in DEPTH" when it gets a parent of that depth, "key", "button",
 * "size W H". The file NAME.do has "NUMBER COMMAND ...": size W H, min, hide, show; each number is done once. An X error ends it, as any program.
 * gcc -o x11-hosted-client x11-hosted-client.c -lX11 -lGL */
#include <GL/glx.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Display *d;

static Window make( const char *name, int x, int y, int w, int h, XVisualInfo *vis, unsigned long color, Window owner, int modal )
{
    Window root = DefaultRootWindow( d );
    XSetWindowAttributes attr = { .background_pixel = color, .event_mask = ExposureMask | StructureNotifyMask | KeyPressMask | ButtonPressMask };
    XSizeHints hints = { .flags = USPosition | PSize, .x = x, .y = y, .width = w, .height = h };
    Window win;

    attr.colormap = XCreateColormap( d, root, vis->visual, AllocNone );
    win = XCreateWindow( d, root, x, y, w, h, 0, vis->depth, InputOutput, vis->visual, CWBackPixel | CWEventMask | CWColormap | CWBorderPixel, &attr );
    XStoreName( d, win, name );
    XSetWMNormalHints( d, win, &hints );
    if (owner) XSetTransientForHint( d, win, owner );
    if (modal)
    {
        Atom state = XInternAtom( d, "_NET_WM_STATE_MODAL", False );
        XChangeProperty( d, win, XInternAtom( d, "_NET_WM_STATE", False ), XInternAtom( d, "ATOM", False ), 32, PropModeReplace, (unsigned char *)&state, 1 );
    }
    XMapWindow( d, win );
    return win;
}

int main( int argc, char **argv )
{
    int x = atoi( argv[2] ), y = atoi( argv[3] ), w = atoi( argv[4] ), h = atoi( argv[5] ), gl = 0, relative = 0, i, done = 0;
    int gl_attr[] = { GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, None };
    unsigned long color = strtoul( argv[6], NULL, 16 );
    char name[80], file[300], command[20];
    XVisualInfo *vis, templ;
    Window win, inner = 0;
    GLXContext context;

    setvbuf( stdout, NULL, _IONBF, 0 );
    if (!(d = XOpenDisplay( NULL ))) return 1;
    for (i = 7; i < argc; i++) if (!strcmp( argv[i], "gl" )) gl = 1; else if (!strcmp( argv[i], "relative" )) relative = 1;
    templ.visualid = XVisualIDFromVisual( DefaultVisual( d, 0 ) );
    vis = gl ? glXChooseVisual( d, 0, gl_attr ) : XGetVisualInfo( d, VisualIDMask, &templ, &i );
    if (!vis) { printf( "no visual\n" ); return 1; }
    win = make( argv[1], x, y, w, h, vis, color, 0, 0 );
    if (relative) XSetWindowBackgroundPixmap( d, win, ParentRelative );
    if (gl) { context = glXCreateContext( d, vis, NULL, True ); glXMakeCurrent( d, win, context ); }
    for (i = 7; i < argc; i++)
    {
        if (!strcmp( argv[i], "inner" )) XMapWindow( d, inner = XCreateSimpleWindow( d, win, w / 2 - 30, h / 2 - 20, 60, 40, 0, 0, 0xffffff ) );
        if (!strcmp( argv[i], "dialog" ) || !strcmp( argv[i], "modal" ))
        {
            snprintf( name, sizeof(name), "%s-dialog", argv[1] );
            make( name, x + w + 40, y, 160, 90, vis, ~color & 0xffffff, win, !strcmp( argv[i], "modal" ) );
        }
    }
    snprintf( file, sizeof(file), "%s.do", argv[1] );
    for (;;)
    {
        FILE *f = fopen( file, "r" );
        int number, a = 0, b = 0;

        if (f)
        {
            if (fscanf( f, "%d %19s %d %d", &number, command, &a, &b ) >= 2 && number != done)
            {
                done = number;
                if (!strcmp( command, "size" )) XResizeWindow( d, win, a, b );
                if (!strcmp( command, "min" )) XIconifyWindow( d, win, 0 );
                if (!strcmp( command, "hide" )) XWithdrawWindow( d, win, 0 );
                if (!strcmp( command, "show" )) XMapWindow( d, win );
            }
            fclose( f );
        }
        while (XPending( d ))
        {
            XWindowAttributes attr;
            XEvent e;

            XNextEvent( d, &e );
            if (e.xany.window != win) continue;
            if (e.type == ReparentNotify && e.xreparent.parent == DefaultRootWindow( d )) printf( "root\n" );
            else if (e.type == ReparentNotify && XGetWindowAttributes( d, e.xreparent.parent, &attr )) printf( "in %d\n", attr.depth );
            else if (e.type == KeyPress) printf( "key\n" );
            else if (e.type == ButtonPress) printf( "button\n" );
            else if (e.type == ConfigureNotify && (e.xconfigure.width != w || e.xconfigure.height != h))
                printf( "size %d %d\n", w = e.xconfigure.width, h = e.xconfigure.height );
            else if (e.type == Expose && relative)
            {
                XGCValues values = { .foreground = color };
                GC gc = XCreateGC( d, win, GCForeground, &values );
                XFillRectangle( d, win, gc, 0, 0, w, h );
                XFreeGC( d, gc );
            }
        }
        if (gl)
        {
            glViewport( 0, 0, w, h );
            glClearColor( (color >> 16 & 255) / 255.0, (color >> 8 & 255) / 255.0, (color & 255) / 255.0, 1 );
            glClear( GL_COLOR_BUFFER_BIT );
            glXSwapBuffers( d, win );
        }
        XFlush( d );
        usleep( 50000 );
    }
}
