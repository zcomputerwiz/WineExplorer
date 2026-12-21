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
 * Rows on owned windows (user32 test_minimize_window, "hide an owner window"): three windows, 3 owned by 1. The owner 1 is
 * minimized with the owned window active and with the owner active, by SC_MINIMIZE and by ShowWindow with SW_MINIMIZE,
 * SW_FORCEMINIMIZE, SW_SHOWMINIMIZED and SW_SHOWMINNOACTIVE, then restored; and once by SW_MINIMIZE with an owned window that
 * does not pass a WM_SHOWWINDOW caused by its owner on to DefWindowProc. Logged:
 * visible/iconic of each, the active and foreground window, the z-order of the three, and in order every WM_SHOWWINDOW (with its
 * lParam), WM_WINDOWPOSCHANGING (flags), WM_ACTIVATE, WM_NCACTIVATE and WM_SIZE of the three.
 * Rows background-thread: a second thread minimizes, hides or destroys its active window while a window of the first thread,
 * or of another program (this one, started again), is the foreground window; the foreground, that
 * thread's active window, the messages and the shell hook are logged.
 * The probe creates all windows it acts on; of any other window it prints the class name only.
 *
 * Build it without a console (-mwindows): the console window of a console program is a window behind the test window, and
 * Windows activated it in the rows that want nothing behind (run of 8fba9f89). Start it from Explorer, or by "start" with every
 * console minimized; each row lists the class of every visible window that is not the probe's.
 *   x86_64-w64-mingw32-gcc -O2 -mwindows -o minimize-probe.exe minimize-probe.c -luser32
 *
 * usage: minimize-probe.exe [--background] [logfile]      --background: the background-thread rows only
 *              (default minimize-probe.log, next to the program)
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
    if (!IsWindow( hwnd ))
    {
        snprintf( b, 96, "%p (destroyed)", hwnd );
        return b;
    }
    {
        char t[64] = "", c[32] = "";
        GetClassNameA( hwnd, c, sizeof(c) );
        if (!strcmp( c, "minprobe" ))
        {
            GetWindowTextA( hwnd, t, sizeof(t) );
            snprintf( b, 96, "%p \"%s\"", hwnd, t );
        }
        else snprintf( b, 96, "%p (not ours) [%s]", hwnd, c );
    }
    return b;
}

/* messages of the windows in track[], in order, kept while msg_logging is set (written by one thread at a time) */
static HWND track[4];
static BOOL msg_logging, swallow_showwindow;
static int msg_count;
static struct { HWND hwnd, active; UINT msg, flags; WPARAM wp; LPARAM lp; } msgs[256];

static void log_message( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    int i;
    if (!msg_logging || msg_count >= 256) return;
    if (msg != WM_SHOWWINDOW && msg != WM_WINDOWPOSCHANGING && msg != WM_ACTIVATE && msg != WM_NCACTIVATE && msg != WM_SIZE) return;
    for (i = 0; i < 4; i++) if (track[i] && track[i] == hwnd) break;
    if (i == 4) return;
    msgs[msg_count].hwnd = hwnd;
    msgs[msg_count].active = GetActiveWindow();
    msgs[msg_count].msg = msg;
    msgs[msg_count].wp = wp;
    msgs[msg_count].lp = lp;
    msgs[msg_count].flags = msg == WM_WINDOWPOSCHANGING ? ((WINDOWPOS *)lp)->flags : 0;
    msg_count++;
}

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    log_message( hwnd, msg, wp, lp );
    /* lparam not 0: shown or hidden because of its owner; DefWindowProc would do it */
    if (swallow_showwindow && msg == WM_SHOWWINDOW && lp && hwnd == track[3]) return 0;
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

static BOOL CALLBACK list_foreign( HWND hwnd, LPARAM count )
{
    char c[64] = "";
    LONG style = GetWindowLongW( hwnd, GWL_STYLE );

    GetClassNameA( hwnd, c, sizeof(c) );
    if (!(style & WS_VISIBLE) || !strcmp( c, "minprobe" )) return TRUE;
    out( "%s %s%s%s", *(int *)count ? "," : "", c, style & WS_MINIMIZE ? " (minimized)" : "", style & WS_DISABLED ? " (disabled)" : "" );
    ++*(int *)count;
    if (!strcmp( c, "ConsoleWindowClass" ) || !strcmp( c, "CASCADIA_HOSTING_WINDOW_CLASS" ))
        if (!(style & WS_MINIMIZE)) out( " <- NOTE a console that is not minimized: nothing-behind rows are not valid" );
    return TRUE;
}

static void list_windows(void)
{
    int count = 0;
    out( "  visible windows that are not the probe's, from the top:" );
    EnumWindows( list_foreign, (LPARAM)&count );
    out( "%s\n", count ? "" : " none" );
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
    list_windows();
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

static void dump_messages(void)
{
    int i;
    for (i = 0; i < msg_count; i++)
    {
        const char *name = msgs[i].msg == WM_SHOWWINDOW ? "WM_SHOWWINDOW" : msgs[i].msg == WM_WINDOWPOSCHANGING ? "WM_WINDOWPOSCHANGING" :
                           msgs[i].msg == WM_ACTIVATE ? "WM_ACTIVATE" : msgs[i].msg == WM_NCACTIVATE ? "WM_NCACTIVATE" : "WM_SIZE";
        out( "      %2d %-20s to %s wparam %#llx ", i + 1, name, title( msgs[i].hwnd ), (unsigned long long)msgs[i].wp );
        if (msgs[i].msg == WM_WINDOWPOSCHANGING) out( "flags %#x", msgs[i].flags );
        else out( "lparam %#llx", (unsigned long long)msgs[i].lp );
        out( ", active then %s\n", title( msgs[i].active ) );
    }
    if (msg_count == 256) out( "      NOTE: the message log is full\n" );
    msg_count = 0;
}

static void state( const char *what )
{
    HWND h;
    int i;

    out( "  %-12s foreground %s | active %s\n", what, title( GetForegroundWindow() ), title( GetActiveWindow() ) );
    for (i = 1; i < 4; i++)
        out( "  %-12s   %s visible %d iconic %d\n", what, title( track[i] ), IsWindowVisible( track[i] ), IsIconic( track[i] ) );
    out( "  %-12s   z-order from the top:", what );
    for (h = GetTopWindow( 0 ); h; h = GetWindow( h, GW_HWNDNEXT ))
        for (i = 1; i < 4; i++) if (track[i] == h) out( " %s", title( h ) );
    out( "\n" );
    for (i = 0; i < hook_count; i++)
        out( "  %-12s   shellhook %#llx lparam %s\n", what, (unsigned long long)hooks[i].code, title( (HWND)hooks[i].lp ) );
    hook_count = 0;
    dump_messages();
}

/* cmd is a ShowWindow command, or 0 for WM_SYSCOMMAND SC_MINIMIZE and SC_RESTORE */
static void owner_row( BOOL owner_active, UINT cmd, const char *name, BOOL swallow )
{
    HWND first;
    int i;

    out( "\n== owner minimized, %s active first, by %s%s\n", owner_active ? "the owner 1" : "the owned window 3", name,
         swallow ? ", the owned window swallows WM_SHOWWINDOW" : "" );
    track[1] = make_window( "1 owner", WS_POPUP | WS_VISIBLE, 0, NULL, 100, 100, 200, 200 );
    track[2] = make_window( "2 other", WS_POPUP | WS_VISIBLE, 0, NULL, 100, 100, 200, 200 );
    track[3] = make_window( "3 owned by 1", WS_POPUP | WS_VISIBLE, 0, track[1], 100, 100, 200, 200 );
    first = owner_active ? track[1] : track[3];
    pump( 300 );
    force_foreground( first );
    hook_count = 0;
    msg_count = 0;
    list_windows();
    state( "before" );
    if (GetForegroundWindow() != first || GetActiveWindow() != first)
        out( "  NOTE: the window to be active first is not active and foreground; the row is not valid\n" );

    msg_logging = TRUE;
    swallow_showwindow = swallow;
    if (!cmd) SendMessageW( track[1], WM_SYSCOMMAND, SC_MINIMIZE, 0 );
    else ShowWindow( track[1], cmd );
    state( "on return" );
    pump( 500 );
    state( "500 ms later" );

    if (!cmd) SendMessageW( track[1], WM_SYSCOMMAND, SC_RESTORE, 0 );
    else ShowWindow( track[1], SW_RESTORE );
    state( "restored" );
    pump( 500 );
    state( "500 ms later" );
    msg_logging = swallow_showwindow = FALSE;

    for (i = 3; i > 0; i--) if (IsWindow( track[i] )) DestroyWindow( track[i] );
    memset( track, 0, sizeof(track) );
    pump( 300 );
    hook_count = 0;
}

enum bg_action { BG_MINIMIZE, BG_HIDE, BG_DESTROY };
static HANDLE bg_ready, bg_go, bg_done, bg_quit;
static HWND bg_before, bg_fg, bg_right, bg_later;

static DWORD WINAPI background_thread( void *arg )
{
    track[1] = make_window( "thread 1", WS_POPUP | WS_VISIBLE, 0, NULL, 100, 100, 200, 200 );
    track[2] = make_window( "thread 2", WS_POPUP | WS_VISIBLE, 0, NULL, 100, 100, 200, 200 );
    pump( 300 );
    SetEvent( bg_ready );
    while (WaitForSingleObject( bg_go, 0 )) pump( 20 );   /* it handles its messages while the main window comes to the front */
    /* only now: a thread loses its active window when another one takes the foreground from it */
    SetActiveWindow( track[2] );
    pump( 300 );
    bg_before = GetActiveWindow();
    bg_fg = GetForegroundWindow();
    msg_logging = TRUE;
    switch ((enum bg_action)(INT_PTR)arg)
    {
    case BG_MINIMIZE: ShowWindow( track[2], SW_MINIMIZE ); break;
    case BG_HIDE: ShowWindow( track[2], SW_HIDE ); break;
    case BG_DESTROY: DestroyWindow( track[2] ); break;
    }
    bg_right = GetActiveWindow();
    pump( 500 );
    bg_later = GetActiveWindow();
    msg_logging = FALSE;
    SetEvent( bg_done );
    while (WaitForSingleObject( bg_quit, 0 )) pump( 20 );
    if (IsWindow( track[2] )) DestroyWindow( track[2] );
    DestroyWindow( track[1] );
    return 0;
}

static void background_row( enum bg_action action, const char *name, BOOL other_program )
{
    PROCESS_INFORMATION pi = { 0 };
    HWND front;
    HANDLE thread;
    int i;

    out( "\n== background-thread: a thread that is not the foreground one %s its active window; in front: a window of %s\n",
         name, other_program ? "another program" : "another thread of the program" );
    bg_ready = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_go = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_done = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_quit = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (other_program)
    {
        pi = spawn_bg( "ordinary" );
        for (i = 0; i < 250 && !(front = FindWindowA( "minprobe", "probe bg ordinary" )); i++) pump( 20 );
        pump( 300 );
    }
    else front = make_window( "main in front", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 400, 200, 400, 300 );
    thread = CreateThread( NULL, 0, background_thread, (void *)(INT_PTR)action, 0, NULL );
    while (WaitForSingleObject( bg_ready, 0 )) pump( 20 );
    force_foreground( front );
    hook_count = 0;
    SetEvent( bg_go );
    while (WaitForSingleObject( bg_done, 0 )) pump( 20 );
    if (bg_fg != front) out( "  NOTE: the window in front was not the foreground window; the row is not valid\n" );
    if (bg_before != track[2]) out( "  NOTE: thread 2 was not its thread's active window; the row is not valid\n" );
    out( "  the thread's active window: before %s | on return %s | 500 ms later %s\n", title( bg_before ), title( bg_right ), title( bg_later ) );
    out( "  the foreground before that: %s\n", title( bg_fg ) );
    track[3] = front;
    state( "500 ms later" );
    SetEvent( bg_quit );
    while (WaitForSingleObject( thread, 0 )) pump( 20 );   /* its windows' destruction may send to this thread */
    CloseHandle( thread );
    CloseHandle( bg_ready ); CloseHandle( bg_go ); CloseHandle( bg_done ); CloseHandle( bg_quit );
    if (pi.hProcess)
    {
        TerminateProcess( pi.hProcess, 0 );
        WaitForSingleObject( pi.hProcess, 2000 );
        CloseHandle( pi.hProcess );
        CloseHandle( pi.hThread );
    }
    else DestroyWindow( front );
    memset( track, 0, sizeof(track) );
    pump( 300 );
    hook_count = 0;
}

int main( int argc, char **argv )
{
    WNDCLASSW wc = { 0 };
    typedef BOOL (WINAPI *register_fn)( HWND );
    register_fn register_shell_hook;
    const char *logname = "minimize-probe.log";
    BOOL background_only = FALSE;
    int i;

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
    if (argc >= 2 && !strcmp( argv[1], "--background" ))
    {
        background_only = TRUE;
        argv++;
        argc--;
    }
    if (argc >= 2) logname = argv[1];
    logf = fopen( logname, "w" );

    hook_wnd = CreateWindowExW( 0, L"minprobe", L"probe hook", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL );
    shellhook_msg = RegisterWindowMessageW( L"SHELLHOOK" );
    register_shell_hook = (register_fn)GetProcAddress( GetModuleHandleA( "user32.dll" ), "RegisterShellHookWindow" );
    if (!register_shell_hook || !register_shell_hook( hook_wnd )) out( "RegisterShellHookWindow failed: %lu\n", GetLastError() );
    out( "minimize probe; windows build: shell hook message %u\n", shellhook_msg );

    if (background_only) goto background;
    row( "behind-ordinary", "ordinary", FALSE, FALSE );
    row( "behind-ordinary", "ordinary", FALSE, TRUE );
    row( "behind-none", NULL, FALSE, FALSE );
    row( "behind-none", NULL, FALSE, TRUE );
    row( "behind-tool", "tool", FALSE, FALSE );
    row( "behind-tool", "tool", FALSE, TRUE );
    row( "behind-owned", NULL, TRUE, FALSE );
    row( "behind-owned", NULL, TRUE, TRUE );
    for (i = 0; i < 2; i++)   /* the owned window active first, then the owner */
    {
        owner_row( i, SW_MINIMIZE, "ShowWindow SW_MINIMIZE", FALSE );
        owner_row( i, 0, "WM_SYSCOMMAND SC_MINIMIZE", FALSE );
        owner_row( i, SW_FORCEMINIMIZE, "ShowWindow SW_FORCEMINIMIZE", FALSE );
        owner_row( i, SW_SHOWMINIMIZED, "ShowWindow SW_SHOWMINIMIZED", FALSE );
        owner_row( i, SW_SHOWMINNOACTIVE, "ShowWindow SW_SHOWMINNOACTIVE", FALSE );
    }
    owner_row( FALSE, SW_MINIMIZE, "ShowWindow SW_MINIMIZE", TRUE );
background:
    for (i = 0; i < 2; i++)
    {
        background_row( BG_MINIMIZE, "minimizes (ShowWindow SW_MINIMIZE)", i );
        background_row( BG_HIDE, "hides (ShowWindow SW_HIDE)", i );
        background_row( BG_DESTROY, "destroys (DestroyWindow)", i );
    }

    out( "\ndone\n" );
    if (logf) fclose( logf );
    return 0;
}
