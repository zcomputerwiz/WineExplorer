/* SPDX-License-Identifier: GPL-2.0-or-later */

/*
 * Probe for Windows (run on Windows 10): what happens to the foreground window, the active window and the shell hook when the
 * foreground window is minimized (BINT-37: Wine's SW_MINIMIZE keeps the minimized window foreground; does Windows move the
 * foreground, to which window, and does the shell hook say HSHELL_RUDEAPPACTIVATED 0x8004 with a window or with 0?).
 *
 * Rows (each with SW_MINIMIZE through ShowWindow and with WM_SYSCOMMAND SC_MINIMIZE, as the title-bar button does):
 *   behind-ordinary   another program has an ordinary visible window behind the test window
 *   behind-none       no other program window at all (the desktop and the taskbar only)
 *   behind-tool       the only other program window is a WS_EX_TOOLWINDOW one
 *   behind-owned      the only other window of the test program is an owned popup of the test window itself
 * For each row it logs GetForegroundWindow, GetActiveWindow and every shell hook message before, right after and 500 ms after
 * the minimize, and the style (iconic) of the test window.
 *
 * usage: minimize-probe.exe [logfile]       (default minimize-probe.log, next to the program)
 * The helper program is this executable run as "minimize-probe.exe --bg ordinary|tool", which makes one window and waits.
 * Run it from a visible desktop session; do not touch the mouse or keyboard while it runs (about 1 minute).
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static FILE *logf;
static UINT shellhook_msg;
static HWND hook_wnd;
static int hook_count;
static struct { WPARAM code; LPARAM lp; DWORD tick; } hooks[128];

static void out( const char *fmt, ... )
{
    char buf[512];
    va_list args;
    va_start( args, fmt );
    vsnprintf( buf, sizeof(buf), fmt, args );
    va_end( args );
    fputs( buf, stdout );
    if (logf) fputs( buf, logf );
    fflush( stdout );
    if (logf) fflush( logf );
}

static const char *title( HWND hwnd )
{
    static char bufs[4][96];
    static int n;
    char *b = bufs[n++ % 4];
    if (!hwnd) return "0";
    strcpy( b, "?" );
    {
        char t[64] = "", c[32] = "";
        GetWindowTextA( hwnd, t, sizeof(t) );
        GetClassNameA( hwnd, c, sizeof(c) );
        snprintf( b, 96, "%p \"%s\" [%s]", hwnd, t, c );
    }
    return b;
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (shellhook_msg && msg == shellhook_msg && hook_count < 128)
    {
        hooks[hook_count].code = wp;
        hooks[hook_count].lp = lp;
        hooks[hook_count].tick = GetTickCount();
        hook_count++;
        return 0;
    }
    if (msg == WM_CLOSE) { DestroyWindow( hwnd ); return 0; }
    if (msg == WM_DESTROY && hwnd == hook_wnd) { PostQuitMessage( 0 ); return 0; }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    while (GetTickCount() < end)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
        Sleep( 10 );
    }
}

static void snapshot( const char *what, HWND test )
{
    int i;
    out( "  %-12s foreground %s | active %s | test iconic %d visible %d\n", what, title( GetForegroundWindow() ),
         title( GetActiveWindow() ), IsIconic( test ), IsWindowVisible( test ) );
    for (i = 0; i < hook_count; i++)
        out( "  %-12s   shellhook %#llx lparam %s\n", what, (unsigned long long)hooks[i].code, title( (HWND)hooks[i].lp ) );
    hook_count = 0;
}

static HWND make_window( const char *name, DWORD style, DWORD ex, HWND owner, int x, int y, int w, int h )
{
    HWND hwnd = CreateWindowExW( ex, L"minprobe", NULL, style, x, y, w, h, owner, NULL, GetModuleHandleW( NULL ), NULL );
    SetWindowTextA( hwnd, name );
    return hwnd;
}

static void force_foreground( HWND hwnd )
{
    /* a program may not always take the foreground; the Alt key press is the usual way past it */
    keybd_event( VK_MENU, 0, 0, 0 );
    keybd_event( VK_MENU, 0, KEYEVENTF_KEYUP, 0 );
    SetForegroundWindow( hwnd );
    pump( 300 );
}

static PROCESS_INFORMATION spawn_bg( const char *kind )
{
    char path[MAX_PATH], cmd[MAX_PATH + 32];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    GetModuleFileNameA( NULL, path, MAX_PATH );
    snprintf( cmd, sizeof(cmd), "\"%s\" --bg %s", path, kind );
    CreateProcessA( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
    return pi;
}

static void row( const char *name, const char *bg, BOOL owned, BOOL syscmd )
{
    PROCESS_INFORMATION pi = { 0 };
    HWND test, popup = NULL;

    out( "\n== %s, minimize by %s\n", name, syscmd ? "WM_SYSCOMMAND SC_MINIMIZE" : "ShowWindow SW_MINIMIZE" );
    if (bg) { pi = spawn_bg( bg ); Sleep( 1500 ); }
    test = make_window( "probe test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 120, 120, 500, 350 );
    if (owned) popup = make_window( "probe owned", WS_POPUP | WS_CAPTION | WS_VISIBLE, 0, test, 700, 200, 250, 200 );
    pump( 300 );
    force_foreground( test );
    hook_count = 0;
    snapshot( "before", test );
    if (GetForegroundWindow() != test) out( "  NOTE: the test window is not the foreground window; the row is not valid\n" );

    if (syscmd) PostMessageW( test, WM_SYSCOMMAND, SC_MINIMIZE, 0 );
    else ShowWindow( test, SW_MINIMIZE );
    pump( 30 );
    snapshot( "right after", test );
    pump( 500 );
    snapshot( "500 ms later", test );

    DestroyWindow( test );
    if (popup && IsWindow( popup )) DestroyWindow( popup );
    pump( 300 );
    hook_count = 0;
    if (pi.hProcess) { TerminateProcess( pi.hProcess, 0 ); CloseHandle( pi.hProcess ); CloseHandle( pi.hThread ); Sleep( 500 ); }
}

int main( int argc, char **argv )
{
    WNDCLASSW wc = { 0 };
    typedef BOOL (WINAPI *register_fn)( HWND );
    register_fn register_shell_hook;
    const char *logname = "minimize-probe.log";

    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW( NULL );
    wc.lpszClassName = L"minprobe";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW( &wc );

    if (argc >= 3 && !strcmp( argv[1], "--bg" ))
    {
        BOOL tool = !strcmp( argv[2], "tool" );
        MSG msg;
        make_window( tool ? "probe bg tool" : "probe bg ordinary", tool ? WS_POPUP | WS_CAPTION | WS_VISIBLE : WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                     tool ? WS_EX_TOOLWINDOW : 0, NULL, 300, 200, 500, 350 );
        while (GetMessageW( &msg, NULL, 0, 0 ) > 0) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
        return 0;
    }
    if (argc >= 2) logname = argv[1];
    logf = fopen( logname, "w" );

    hook_wnd = CreateWindowExW( 0, L"minprobe", L"probe hook", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL );
    shellhook_msg = RegisterWindowMessageW( L"SHELLHOOK" );
    register_shell_hook = (register_fn)GetProcAddress( GetModuleHandleA( "user32.dll" ), "RegisterShellHookWindow" );
    if (!register_shell_hook || !register_shell_hook( hook_wnd )) out( "RegisterShellHookWindow failed: %lu\n", GetLastError() );
    out( "minimize probe; windows build: shell hook message %u\n", shellhook_msg );

    row( "behind-ordinary", "ordinary", FALSE, FALSE );
    row( "behind-ordinary", "ordinary", FALSE, TRUE );
    row( "behind-none", NULL, FALSE, FALSE );
    row( "behind-none", NULL, FALSE, TRUE );
    row( "behind-tool", "tool", FALSE, FALSE );
    row( "behind-tool", "tool", FALSE, TRUE );
    row( "behind-owned", NULL, TRUE, FALSE );
    row( "behind-owned", NULL, TRUE, TRUE );

    out( "\ndone\n" );
    if (logf) fclose( logf );
    return 0;
}
