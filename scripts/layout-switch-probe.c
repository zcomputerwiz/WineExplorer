/*
 * What a program is told about keys and the keyboard layout while the user changes layouts
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * layout-switch-probe.exe SECONDS LOG [WORD...]: a window with the focus. The words:
 *   x=N         place of the window (300 wide)
 *   set=HEX     ActivateKeyboardLayout when a file LOG.go appears; SET old error layout
 *   onfocus=HEX the same when its window gets the focus for the first time
 *   keys        asks for keyboard messages only, as some games do
 *   late        the same until a file LOG.go appears, then for all: it reads older messages late
 *   nofocus     the window is in front, but no window has the focus
 *   desktop     on a desktop of its own that is not the one shown (in front there, nobody sees it)
 *   ask         LAYOUT front: the layout of the thread in front whenever it is another, as an indicator asks for it
 * Lines of LOG, each written at once:
 *   READY layout N: list     when it is in front: GetKeyboardLayout and GetKeyboardLayoutList
 *   KEY vk scan, CHAR hex, SYSCHAR hex, DEAD hex    the messages it gets (WM_KEYDOWN and WM_SYSKEYDOWN, without Shift, Ctrl, Alt)
 *   CHANGE wparam layout, REQUEST wparam layout     WM_INPUTLANGCHANGE and WM_INPUTLANGCHANGEREQUEST
 *   END layout
 * Build: x86_64-w64-mingw32-gcc -mwindows -o layout-switch-probe.exe layout-switch-probe.c
 */
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

static FILE *out;
static const char *onfocus;

static void say( const char *format, ... )
{
    va_list args;
    va_start( args, format );
    vfprintf( out, format, args );
    va_end( args );
    fputc( '\n', out );
    fflush( out );
}

static DWORD layout(void) { return (DWORD)(ULONG_PTR)GetKeyboardLayout( 0 ); }

static const char *word( int argc, char **argv, const char *name )
{
    size_t len = strlen( name );
    int i;
    for (i = 3; i < argc; i++) if (!strncmp( argv[i], name, len )) return argv[i] + len;
    return NULL;
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    switch (msg)
    {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (wp != VK_SHIFT && wp != VK_CONTROL && wp != VK_MENU) say( "KEY %02x %02x", (UINT)wp, (UINT)(lp >> 16) & 0xff );
        break;
    case WM_SETFOCUS:
        if (!onfocus) break;
        lp = strtoul( onfocus, NULL, 16 );
        onfocus = NULL;
        ActivateKeyboardLayout( (HKL)(ULONG_PTR)lp, 0 );
        return 0;
    case WM_CHAR: say( "CHAR %04x", (UINT)wp ); break;
    case WM_SYSCHAR: say( "SYSCHAR %04x", (UINT)wp ); return 0;
    case WM_DEADCHAR: say( "DEAD %04x", (UINT)wp ); break;
    case WM_SYSCOMMAND: if ((wp & 0xfff0) == SC_KEYMENU) return 0; break;
    case WM_INPUTLANGCHANGE: say( "CHANGE %02x %08x", (UINT)wp, (UINT)lp ); break;
    case WM_INPUTLANGCHANGEREQUEST: say( "REQUEST %02x %08x", (UINT)wp, (UINT)lp ); break;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

int main( int argc, char **argv )
{
    WNDCLASSW cls = { .lpfnWndProc = proc, .hInstance = GetModuleHandleW( NULL ), .lpszClassName = L"layout switch", .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1) };
    HKL list[32];
    char text[400] = "", go[MAX_PATH];
    const char *set, *x;
    DWORD end, seen = 0;
    UINT first = 0, last = 0;
    HWND hwnd;
    MSG msg;
    int i, n;

    if (argc < 3 || !(out = fopen( argv[2], "w" ))) return 2;
    set = word( argc, argv, "set=" );
    onfocus = word( argc, argv, "onfocus=" );
    x = word( argc, argv, "x=" );
    snprintf( go, sizeof(go), "%s.go", argv[2] );
    if (word( argc, argv, "keys" ) || word( argc, argv, "late" )) first = WM_KEYFIRST, last = WM_KEYLAST;
    if (word( argc, argv, "desktop" ) && !SetThreadDesktop( CreateDesktopW( L"layout-switch", NULL, NULL, 0, GENERIC_ALL, NULL ) )) say( "no desktop %lu", GetLastError() );
    RegisterClassW( &cls );
    hwnd = CreateWindowW( L"layout switch", x ? L"layout switch 2" : L"layout switch", WS_OVERLAPPEDWINDOW | WS_VISIBLE, x ? atoi( x ) : 200, 200, 300, 200, 0, 0, cls.hInstance, NULL );
    SetForegroundWindow( hwnd );
    SetFocus( hwnd );
    for (end = GetTickCount() + 2000; (int)(end - GetTickCount()) > 0; )
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 50, QS_ALLINPUT );
    }
    if (word( argc, argv, "nofocus" )) SetFocus( NULL );
    n = GetKeyboardLayoutList( 32, list );
    for (i = 0; i < n && i < 16; i++) sprintf( text + strlen( text ), " %08x", (UINT)(ULONG_PTR)list[i] );
    say( "READY %08x %d:%s", layout(), n, text );
    for (end = GetTickCount() + atoi( argv[1] ) * 1000; (int)(end - GetTickCount()) > 0; )
    {
        while (PeekMessageW( &msg, 0, first, last, PM_REMOVE )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 50, first ? QS_KEY : QS_ALLINPUT );
        if (last && word( argc, argv, "late" ) && GetFileAttributesA( go ) != INVALID_FILE_ATTRIBUTES)
        {
            first = last = 0;
            say( "SET, all messages" );
        }
        if (set && GetFileAttributesA( go ) != INVALID_FILE_ATTRIBUTES)
        {
            HKL old = ActivateKeyboardLayout( (HKL)(ULONG_PTR)strtoul( set, NULL, 16 ), 0 );
            say( "SET %08x, now %08x", (UINT)(ULONG_PTR)old, layout() );
            set = NULL;
        }
        if (word( argc, argv, "ask" ))
        {
            DWORD now = (DWORD)(ULONG_PTR)GetKeyboardLayout( GetWindowThreadProcessId( GetForegroundWindow(), NULL ) );
            if (now != seen) say( "LAYOUT %08x", seen = now );
        }
        if (word( argc, argv, "nofocus" ) && layout() != seen) say( "OWN %08x", seen = layout() );
    }
    say( "END %08x", layout() );
    return 0;
}
