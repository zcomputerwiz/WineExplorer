/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors
 *
 * swap-resize-probe.c: is the first frame after a change of a window's size at its place? A window with an OpenGL picture (red
 * strip of 20 pixels at the top, green below) is made smaller or larger, drawn exactly once for its new size and read from the
 * screen. "used": the context does something between the last swap and the change of size, as wined3d does with its textures.
 * x86_64-w64-mingw32-gcc -O2 -o swap-resize-probe.exe swap-resize-probe.c -lopengl32 -lgdi32 -luser32 */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 5 );
    } while ((int)(end - GetTickCount()) > 0);
}

static void draw( HWND hwnd, HDC hdc )
{
    RECT r;

    GetClientRect( hwnd, &r );
    glViewport( 0, 0, r.right, r.bottom );
    glDisable( GL_SCISSOR_TEST );
    glClearColor( 0, 1, 0, 1 );
    glClear( GL_COLOR_BUFFER_BIT );
    glEnable( GL_SCISSOR_TEST );
    glScissor( 0, r.bottom - 20, r.right, 20 );
    glClearColor( 1, 0, 0, 1 );
    glClear( GL_COLOR_BUFFER_BIT );
    SwapBuffers( hdc );
}

int main( void )
{
    PIXELFORMATDESCRIPTOR pfd = {sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    static const struct { const char *name; BOOL child; DWORD ex; } kinds[] =
    {
        {"top-level", FALSE, 0}, {"child", TRUE, 0}, {"Chromium's child", TRUE, WS_EX_LAYERED | WS_EX_TRANSPARENT | 0x00200000 /* NOREDIRECTIONBITMAP */},
    };
    unsigned int k, used, n;

    for (k = 0; k < 3; k++) for (used = 0; used < 2; used++)
    {
        HWND top = CreateWindowExW( WS_EX_TOPMOST, L"static", L"probe", WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN, 100, 100, 400, 400, 0, 0, 0, NULL ), hwnd = top;
        unsigned int wrong = 0, blank = 0;
        HDC hdc, screen;
        HGLRC ctx;

        if (kinds[k].child) hwnd = CreateWindowExW( kinds[k].ex, L"static", L"", WS_CHILD | WS_VISIBLE, 0, 0, 400, 400, top, 0, 0, NULL );
        hdc = GetDC( hwnd );
        SetPixelFormat( hdc, ChoosePixelFormat( hdc, &pfd ), &pfd );
        ctx = wglCreateContext( hdc );
        if (!ctx || !wglMakeCurrent( hdc, ctx )) { printf( "no context\n" ); return 1; }
        pump( 200 );
        draw( hwnd, hdc ); draw( hwnd, hdc );
        for (n = 0; n < 10; n++)
        {
            int size = n & 1 ? 400 : 300, x;
            COLORREF first, last;

            if (used)
            {
                GLuint t; DWORD pixels[64] = {0};
                glGenTextures( 1, &t ); glBindTexture( GL_TEXTURE_2D, t );
                glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels );
                glReadPixels( 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels );
                glFinish(); glDeleteTextures( 1, &t );
            }
            SetWindowPos( hwnd, 0, 0, 0, size, size, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE );
            pump( 60 );
            draw( hwnd, hdc );
            pump( 150 );
            screen = GetDC( 0 );
            for (x = 0, first = GetPixel( screen, 200, 110 ), last = GetPixel( screen, 200, 100 + size - 10 ); x < 1; x++) {}
            ReleaseDC( 0, screen );
            if (first != RGB(255,0,0)) { if (last == RGB(0,255,0) || first == RGB(0,255,0) || first == 0) wrong++; else blank++; }
            if (n < 2) printf( "%s%s, to %d: top %06lx bottom %06lx\n", kinds[k].name, used ? ", used" : "", size, first, last );
        }
        printf( "%s%s: %u of 10 frames misplaced, %u not read\n", kinds[k].name, used ? ", used" : "", wrong, blank );
        wglMakeCurrent( 0, 0 ); wglDeleteContext( ctx );
        ReleaseDC( hwnd, hdc );
        DestroyWindow( top );
        pump( 50 );
    }
    return 0;
}
