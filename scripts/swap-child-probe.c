/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* swap-child-probe.c: is the last frame of a child window that OpenGL draws on the screen? One new colour, one SwapBuffers, then the
 * screen's pixel after 5, 20 and 150 ms without another draw. swap-child-probe.exe [top] draws a top-level window instead (no copy). */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>

static void pump( int ms )
{
    LARGE_INTEGER f, a, b;
    MSG msg;
    QueryPerformanceFrequency( &f );
    QueryPerformanceCounter( &a );
    do
    {
        while (PeekMessageA( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
        Sleep( 1 );
        QueryPerformanceCounter( &b );
    } while ((b.QuadPart - a.QuadPart) * 1000 / f.QuadPart < ms);
}

int main( int argc, char **argv )
{
    static const int waits[3] = { 5, 15, 130 };
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 24 };
    WNDCLASSA wc = { .lpfnWndProc = DefWindowProcA, .lpszClassName = "swapchild", .style = CS_OWNDC };
    BOOL (WINAPI *interval)( int );
    int size = getenv( "SIZE" ) ? atoi( getenv( "SIZE" ) ) : 0, load = getenv( "LOAD" ) ? atoi( getenv( "LOAD" ) ) : 0;
    int i, w, k, right[2][3] = {{0}}, previous[2][3] = {{0}}, other[2][3] = {{0}};
    int winx = getenv( "WINX" ) ? atoi( getenv( "WINX" ) ) : 100;
    HWND top, hwnd;
    HGLRC rc;
    HDC dc;

    RegisterClassA( &wc );
    top = CreateWindowExA( WS_EX_TOPMOST, "swapchild", "swapchild", WS_POPUP | WS_VISIBLE, winx, 100, 400 + size, 300 + size / 2, 0, 0, 0, 0 );
    hwnd = argc > 1 ? top : CreateWindowExA( 0, "swapchild", "", WS_CHILD | WS_VISIBLE, 0, 0, 400 + size, 300 + size / 2, top, 0, 0, 0 );
    pump( 300 );
    dc = GetDC( hwnd );
    if (!SetPixelFormat( dc, ChoosePixelFormat( dc, &pfd ), &pfd )) { printf( "no pixel format\n" ); return 1; }
    rc = wglCreateContext( dc );
    if (!wglMakeCurrent( dc, rc )) { printf( "no context\n" ); return 1; }
    interval = (void *)wglGetProcAddress( "wglSwapIntervalEXT" );
    printf( "%s, %s window\n", glGetString( GL_RENDERER ), argc > 1 ? "top-level" : "child" );
    for (k = 0; k < 2; k++)
    {
        COLORREF last = 0;
        if (interval) interval( k );
        for (i = 0; i < 24; i++)
        {
            int r = (i * 67 + 40) & 0xf8, g = (i * 151 + 90) & 0xf8, b = (i * 29 + 130) & 0xf8;
            if (load)
            {
                int q;
                /* work for the GPU: many blended quads over the whole window, then the colour itself */
                glEnable( GL_BLEND );
                glBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
                glBegin( GL_QUADS );
                for (q = 0; q < load; q++)
                {
                    glColor4f( (q & 7) / 7.0f, (q & 15) / 15.0f, 0.5f, 0.3f );
                    glVertex2f( -1, -1 ); glVertex2f( 1, -1 ); glVertex2f( 1, 1 ); glVertex2f( -1, 1 );
                }
                glColor4f( r / 255.0f, g / 255.0f, b / 255.0f, 1 );
                glVertex2f( -1, -1 ); glVertex2f( 1, -1 ); glVertex2f( 1, 1 ); glVertex2f( -1, 1 );
                glEnd();
            }
            else
            {
                glClearColor( r / 255.0f, g / 255.0f, b / 255.0f, 1 );
                glClear( GL_COLOR_BUFFER_BIT );
            }
            SwapBuffers( dc );
            for (w = 0; w < 3; w++)
            {
                HDC screen;
                COLORREF c;
                pump( waits[w] );
                screen = GetDC( 0 );
                c = GetPixel( screen, winx + 200, 250 );
                ReleaseDC( 0, screen );
                if (abs( GetRValue( c ) - r ) < 9 && abs( GetGValue( c ) - g ) < 9 && abs( GetBValue( c ) - b ) < 9) right[k][w]++;
                else if (abs( GetRValue( c ) - GetRValue( last ) ) < 9 && abs( GetGValue( c ) - GetGValue( last ) ) < 9) previous[k][w]++;
                else other[k][w]++;
                if (w == 2 && getenv( "SAY" ) && (abs( GetRValue( c ) - r ) >= 9 || abs( GetGValue( c ) - g ) >= 9))
                {
                    unsigned char px[4] = {0};
                    glReadBuffer( GL_FRONT );
                    glReadPixels( 300, 100, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px );
                    glReadBuffer( GL_BACK );
                    printf( "  interval %d frame %d: want %02x%02x%02x screen %02x%02x%02x front buffer %02x%02x%02x error %x\n", k, i, r, g, b,
                            GetRValue( c ), GetGValue( c ), GetBValue( c ), px[0], px[1], px[2], glGetError() );
                }
            }
            last = RGB( r, g, b );
        }
        for (w = 0; w < 3; w++)
            printf( "swap interval %d, +%3d ms: %2d right, %2d the frame before, %2d other\n", k, waits[w], right[k][w], previous[k][w], other[k][w] );
    }
    return 0;
}
