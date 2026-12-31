/*
 * foreign-view-probe.c: two views that another process draws inside a window, as WebView2 does (BGFX-75). The window has two child
 * windows over each other, "first" on top. A second process puts a child window of its own into each and draws them with OpenGL, red
 * in the first one and green in the second one; its windows have a hand as their cursor. Then the window hides "first" while
 * the other process goes on drawing into both. Prints "both" and "hidden" once a picture may be taken: the middle of the window
 * is red on Windows (either colour here, BGFX-75), then green, and there is a pointer over it. Ends by itself.
 *
 * With the argument "threads": one window into which two threads draw with a context each, as a program that makes a new swap
 * chain while the old one is there still (BGFX-76). The first one draws red once and keeps its context, the second one green;
 * then the window is moved and moved back. Prints "moved": the window is green, the first picture must not come back.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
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
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>

#define SIZE 300

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 20, QS_ALLINPUT );
    }
}

static void say( const char *text )
{
    puts( text );
    fflush( stdout );
}

static HWND create( const WCHAR *class, WNDPROC proc, HCURSOR cursor, DWORD style, int pos, HWND parent )
{
    WNDCLASSW wc = { CS_OWNDC, proc, 0, 0, GetModuleHandleW( NULL ), 0, cursor, GetStockObject( WHITE_BRUSH ), NULL, class };

    RegisterClassW( &wc );
    return CreateWindowExW( 0, class, class, style | WS_VISIBLE, pos, pos, SIZE, SIZE, parent, 0, wc.hInstance, NULL );
}

/* the other process: draws until the window is gone */
static int draw( HWND window, HWND *hosts )
{
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 24 };
    HGLRC context[2];
    HDC dc[2];
    int i;

    for (i = 0; i < 2; i++)
    {
        dc[i] = GetDC( create( L"foreign view", DefWindowProcW, LoadCursorW( 0, (WCHAR *)IDC_HAND ), WS_CHILD, 0, hosts[i] ));
        if (!SetPixelFormat( dc[i], ChoosePixelFormat( dc[i], &pfd ), &pfd ) || !(context[i] = wglCreateContext( dc[i] ))) return 1;
    }
    while (IsWindow( window ))
    {
        for (i = 0; i < 2; i++)
        {
            wglMakeCurrent( dc[i], context[i] );
            glClearColor( !i, i, 0, 1 );
            glClear( GL_COLOR_BUFFER_BIT );
            SwapBuffers( dc[i] );
        }
        pump( 50 );
    }
    return 0;
}

static HWND thread_window;
static HANDLE drawn, leave;

static DWORD WINAPI draw_thread( void *green )
{
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 24 };
    HDC dc = GetDC( thread_window );
    HGLRC context;

    SetPixelFormat( dc, ChoosePixelFormat( dc, &pfd ), &pfd );
    context = wglCreateContext( dc );
    wglMakeCurrent( dc, context );
    glClearColor( !green, !!green, 0, 1 );
    glClear( GL_COLOR_BUFFER_BIT );
    SwapBuffers( dc );
    SetEvent( drawn );
    WaitForSingleObject( leave, 20000 );
    wglMakeCurrent( 0, 0 );
    wglDeleteContext( context );
    return 0;
}

static int two_threads(void)
{
    HANDLE threads[2];
    int i;

    drawn = CreateEventW( NULL, FALSE, FALSE, NULL );
    leave = CreateEventW( NULL, TRUE, FALSE, NULL );
    thread_window = create( L"foreign window", DefWindowProcW, LoadCursorW( 0, (WCHAR *)IDC_ARROW ), WS_POPUP, 200, 0 );
    pump( 300 );
    for (i = 0; i < 2; i++)
    {
        threads[i] = CreateThread( NULL, 0, draw_thread, (void *)(INT_PTR)i, 0, NULL );
        while (MsgWaitForMultipleObjects( 1, &drawn, FALSE, 5000, QS_ALLINPUT ) == WAIT_OBJECT_0 + 1) pump( 10 );
        pump( 300 );
    }
    SetWindowPos( thread_window, 0, 230, 230, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
    pump( 300 );
    SetWindowPos( thread_window, 0, 200, 200, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
    pump( 500 );
    say( "moved" );
    pump( 4000 );
    SetEvent( leave );
    WaitForMultipleObjects( 2, threads, TRUE, 5000 );
    say( "end" );
    return 0;
}

int main( int argc, char **argv )
{
    PROCESS_INFORMATION pi;
    STARTUPINFOA si = { sizeof(si) };
    char cmd[MAX_PATH + 64], name[MAX_PATH];
    HWND window, hosts[2];
    DWORD code = 1;

    if (argc == 2) return two_threads();
    if (argc == 4)
    {
        hosts[0] = (HWND)(ULONG_PTR)strtoul( argv[2], NULL, 16 );
        hosts[1] = (HWND)(ULONG_PTR)strtoul( argv[3], NULL, 16 );
        return draw( (HWND)(ULONG_PTR)strtoul( argv[1], NULL, 16 ), hosts );
    }

    window = create( L"foreign window", DefWindowProcW, LoadCursorW( 0, (WCHAR *)IDC_ARROW ), WS_POPUP | WS_CLIPCHILDREN, 200, 0 );
    hosts[0] = create( L"foreign host", DefWindowProcW, LoadCursorW( 0, (WCHAR *)IDC_ARROW ), WS_CHILD | WS_CLIPSIBLINGS, 0, window );
    hosts[1] = create( L"foreign host", DefWindowProcW, LoadCursorW( 0, (WCHAR *)IDC_ARROW ), WS_CHILD | WS_CLIPSIBLINGS, 0, window );
    SetWindowPos( hosts[0], HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE );
    SetForegroundWindow( window );

    GetModuleFileNameA( NULL, name, sizeof(name) );
    sprintf( cmd, "\"%s\" %x %x %x", name, (UINT)(ULONG_PTR)window, (UINT)(ULONG_PTR)hosts[0], (UINT)(ULONG_PTR)hosts[1] );
    if (!CreateProcessA( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return 1;
    pump( 5000 );
    say( "both" );
    pump( 4000 );
    ShowWindow( hosts[0], SW_HIDE );
    pump( 1000 );
    say( "hidden" );
    pump( 4000 );
    DestroyWindow( window );
    WaitForSingleObject( pi.hProcess, 5000 );
    GetExitCodeProcess( pi.hProcess, &code );
    printf( "the other process ended with %lu\n", code );
    say( "end" );
    return code;
}
