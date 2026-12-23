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
 * They also log the thread's focus window. In two more, the thread destroys its only window, and it ends (EndDialog) a dialog
 * without an owner.
 * Rows from minimized (user32 msg.c test_ShowWindow, rows 40-42 and 44-46): the foreground window is minimized twice, then shown
 * with SW_SHOWMAXIMIZED or SW_RESTORE, with nothing or another program's window behind. For the last step the messages, the CBT
 * hook calls and the winevents (EVENT_SYSTEM_FOREGROUND among them) are logged in the order they come.
 * Rows tool-window (only with --tool): a program with a main window and a tool window without an owner, and another program's
 * window; the main window is minimized, hidden or destroyed, in the foreground and in a background thread, with and without
 * WS_EX_APPWINDOW on the tool window, and with the tool window behind or in front of the other program's (BINT-53).
 * Rows left (only with --left): the main window goes away and only a tool window, or no window, is left.
 * Rows ended (only with --ended): a program ends without destroying its window (TerminateProcess, ExitProcess, or only the
 * window's thread ends), full screen or not, in front or not; to compare, the same with DestroyWindow first. For 1.5 seconds
 * every change of the foreground window and of the taskbar's topmost style, the winevents and the shell hook are logged with
 * their time, then which program gets a key and what messages the next window got (BINT-57).
 * Rows next (only with --next, 15 rows, about 75 seconds): the same for a window that is hidden, with a WS_EX_NOACTIVATE window
 * next, and with a next window that hangs.
 * Rows open (only with --open, 39 rows, about 100 seconds): a background thread with several windows of its own, owned popups, a
 * child with the focus, attached input, a topmost window in front, an owned dialog; an activation from within a WM_ACTIVATE
 * handler; a window that is its thread's active one already and is brought to the front.
 * Row fresh (only with --fresh): the background SW_MINIMIZE row as the first one of the process.
 * Rows cover (only with --cover, 6 rows, about 50 seconds): a program that is not in front covers the screen; the taskbar's topmost
 * style and its place, then the user goes there and back, and the window is destroyed.
 * Rows elevated (only with --elevated): the next window is an elevated program's; first start "minimize-probe.exe --bg between"
 * as administrator, and end it afterwards.
 * The probe creates all windows it acts on; of any other window it prints the class name only.
 *
 * Build it without a console (-mwindows): the console window of a console program is a window behind the test window, and
 * Windows activated it in the rows that want nothing behind (run of 8fba9f89). Start it from Explorer, or by "start" with every
 * console minimized; each row lists the class of every visible window that is not the probe's.
 *   x86_64-w64-mingw32-gcc -O2 -mwindows -o minimize-probe.exe minimize-probe.c -luser32
 *
 * usage: minimize-probe.exe [--background | --from-minimized | --repeat-background-minimize | --tool | --left | --ended | --next | --open | --fresh | --cover | --elevated] [logfile]
 *              only the rows of that group. The last one, which is not part of the full run, repeats the background SW_MINIMIZE
 *              row 20 times as the first rows of the process and 20 times after four others (about 2 minutes)
 *              --tool is not part of the full run either: 40 rows, about 3 minutes; nor are --left, 12 rows, and --ended, 19 rows, about 90 seconds
 * A row that takes longer than 30 seconds, or a run longer than 5 minutes, ends the program with status 3; the last lines of the
 * log then say at which step it was and whether the thread was in a menu loop.
 *              (default minimize-probe.log, next to the program)
 * The helper program is this executable run as "minimize-probe.exe --bg ordinary|tool|between", which makes one window and waits.
 * Run it from a visible desktop session; do not touch the mouse or keyboard while it runs (about 90 seconds).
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

static HWND bg_dialog;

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
        else if (hwnd == bg_dialog) snprintf( b, 96, "%p \"thread 2, a dialog\"", hwnd );
        else snprintf( b, 96, "%p (not ours) [%s]", hwnd, c );
    }
    return b;
}

/* messages of the windows in track[], in order, kept while msg_logging is set (written by one thread at a time) */
static HWND track[4];
static BOOL msg_logging, swallow_showwindow;
static int msg_count;
static struct { HWND hwnd, active; UINT msg, flags; WPARAM wp; LPARAM lp; const char *event; } msgs[256];

static void log_message( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    int i;
    if (!msg_logging || msg_count >= 256) return;
    if (msg != WM_SHOWWINDOW && msg != WM_WINDOWPOSCHANGING && msg != WM_ACTIVATE && msg != WM_NCACTIVATE && msg != WM_SIZE &&
        msg != WM_SETFOCUS && msg != WM_KILLFOCUS) return;
    for (i = 0; i < 4; i++) if (track[i] && track[i] == hwnd) break;
    if (i == 4) return;
    msgs[msg_count].event = NULL;
    msgs[msg_count].hwnd = hwnd;
    msgs[msg_count].active = GetActiveWindow();
    msgs[msg_count].msg = msg;
    msgs[msg_count].wp = wp;
    msgs[msg_count].lp = lp;
    msgs[msg_count].flags = msg == WM_WINDOWPOSCHANGING ? ((WINDOWPOS *)lp)->flags : 0;
    msg_count++;
}

/* a winevent or a CBT hook call, in the same list as the messages */
static void log_event( const char *event, HWND hwnd, WPARAM wp, LPARAM lp )
{
    if (!msg_logging || msg_count >= 256) return;
    msgs[msg_count].event = event;
    msgs[msg_count].hwnd = hwnd;
    msgs[msg_count].active = GetActiveWindow();
    msgs[msg_count].wp = wp;
    msgs[msg_count].lp = lp;
    msg_count++;
}

static void CALLBACK winevent_proc( HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD thread, DWORD time )
{
    if (object == OBJID_CURSOR) return;
    switch (event)
    {
    case EVENT_SYSTEM_FOREGROUND: log_event( "EVENT_SYSTEM_FOREGROUND", hwnd, object, child ); break;
    case EVENT_SYSTEM_MINIMIZESTART: log_event( "EVENT_SYSTEM_MINIMIZESTART", hwnd, object, child ); break;
    case EVENT_SYSTEM_MINIMIZEEND: log_event( "EVENT_SYSTEM_MINIMIZEEND", hwnd, object, child ); break;
    case EVENT_OBJECT_FOCUS: log_event( "EVENT_OBJECT_FOCUS", hwnd, object, child ); break;
    case EVENT_OBJECT_REORDER: log_event( "EVENT_OBJECT_REORDER", hwnd, object, child ); break;
    case EVENT_OBJECT_LOCATIONCHANGE: log_event( "EVENT_OBJECT_LOCATIONCHANGE", hwnd, object, child ); break;
    }
}

static LRESULT CALLBACK cbt_proc( int code, WPARAM wp, LPARAM lp )
{
    if (code == HCBT_MINMAX) log_event( "HCBT_MINMAX", (HWND)wp, 0, lp );
    else if (code == HCBT_ACTIVATE) log_event( "HCBT_ACTIVATE", (HWND)wp, 0, 0 );
    else if (code == HCBT_SETFOCUS) log_event( "HCBT_SETFOCUS", (HWND)wp, 0, lp );
    return CallNextHookEx( NULL, code, wp, lp );
}

/* the WM_ACTIVATE handler of nested_from activates nested_to, and perhaps itself again */
static HWND nested_from, nested_to;
static enum nested_default { NESTED_NO_DEFAULT, NESTED_DEFAULT_FIRST, NESTED_DEFAULT_LAST } nested_default;
static BOOL nested_back;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    log_message( hwnd, msg, wp, lp );
    if (msg == WM_ACTIVATE && LOWORD( wp ) && nested_from && hwnd == nested_from)
    {
        nested_from = NULL;
        if (nested_default == NESTED_DEFAULT_FIRST) DefWindowProcW( hwnd, msg, wp, lp );
        SetActiveWindow( nested_to );
        if (nested_back) SetActiveWindow( hwnd );
        return nested_default == NESTED_DEFAULT_LAST ? DefWindowProcW( hwnd, msg, wp, lp ) : 0;
    }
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

/* where the program is, for the time limit */
static const char * volatile step = "start";
static volatile DWORD row_start;
static DWORD main_thread;
static HANDLE helper, helper2;

static void out_thread_info( const char *what, DWORD tid )
{
    GUITHREADINFO info = { sizeof(info) };
    if (!GetGUIThreadInfo( tid, &info )) out( "%s no thread information", what );
    else out( "%s active %s%s%s", what, title( info.hwndActive ), info.flags & GUI_INMENUMODE ? ", IN A MENU" : "",
              info.flags & GUI_INMOVESIZE ? ", IN A MOVE OR SIZE" : "" );
}

static DWORD WINAPI time_limit( void *arg )
{
    DWORD start = GetTickCount(), now;

    for (;;)
    {
        Sleep( 500 );
        now = GetTickCount();
        if (now - row_start < 30000 && now - start < 300000) continue;
        out( "\n  TIME LIMIT: %lu s in this row, %lu s in all; the step: %s\n", (now - row_start) / 1000, (now - start) / 1000, step );
        out( "  TIME LIMIT: foreground %s |", title( GetForegroundWindow() ) );
        out_thread_info( " main thread:", main_thread );
        out( "\n" );
        if (logf) fclose( logf );
        if (helper) TerminateProcess( helper, 0 );
        if (helper2) TerminateProcess( helper2, 0 );
        ExitProcess( 3 );
    }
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

static const char *front_method = "not asked";

static void force_foreground( HWND hwnd )
{
    INPUT input = { INPUT_MOUSE };
    const char *before = step;

    step = "force_foreground";
    /* A program may not always take the foreground. No tap of the Alt key alone: when the window is in front already it opens its
     * system menu, whose loop does not end (run m4). */
    front_method = "was in front already";
    if (GetForegroundWindow() != hwnd)
    {
        front_method = "SetForegroundWindow alone";
        SetForegroundWindow( hwnd );
    }
    if (GetForegroundWindow() != hwnd)
    {
        front_method = "SetForegroundWindow after a mouse input without movement";
        SendInput( 1, &input, sizeof(input) );   /* no movement; the program then has sent the last input */
        SetForegroundWindow( hwnd );
    }
    if (GetForegroundWindow() != hwnd)
    {
        front_method = "SetForegroundWindow with the Alt key down";
        keybd_event( VK_MENU, 0, 0, 0 );
        keybd_event( 0xe8, 0, 0, 0 );            /* an unassigned key between Alt down and up: no menu */
        keybd_event( 0xe8, 0, KEYEVENTF_KEYUP, 0 );
        SetForegroundWindow( hwnd );
        keybd_event( VK_MENU, 0, KEYEVENTF_KEYUP, 0 );
    }
    pump( 300 );
    if (GetForegroundWindow() != hwnd) front_method = "none, it is not in front";
    step = before;
}

static PROCESS_INFORMATION spawn_bg( const char *kind )
{
    char path[MAX_PATH], cmd[MAX_PATH + 32];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    GetModuleFileNameA( NULL, path, MAX_PATH );
    snprintf( cmd, sizeof(cmd), "\"%s\" --bg %s", path, kind );
    CreateProcessA( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
    helper = pi.hProcess;
    return pi;
}

static void row( const char *name, const char *bg, BOOL owned, BOOL syscmd )
{
    PROCESS_INFORMATION pi = { 0 };
    HWND test, popup = NULL;

    row_start = GetTickCount();
    step = "making the windows";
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

    step = "minimizing";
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
    if (pi.hProcess) { helper = NULL; TerminateProcess( pi.hProcess, 0 ); CloseHandle( pi.hProcess ); CloseHandle( pi.hThread ); Sleep( 500 ); }
}

static void dump_messages(void)
{
    int i;
    for (i = 0; i < msg_count; i++)
    {
        const char *name = msgs[i].event ? msgs[i].event : msgs[i].msg == WM_SHOWWINDOW ? "WM_SHOWWINDOW" : msgs[i].msg == WM_WINDOWPOSCHANGING ? "WM_WINDOWPOSCHANGING" :
                           msgs[i].msg == WM_ACTIVATE ? "WM_ACTIVATE" : msgs[i].msg == WM_NCACTIVATE ? "WM_NCACTIVATE" :
                           msgs[i].msg == WM_SETFOCUS ? "WM_SETFOCUS" : msgs[i].msg == WM_KILLFOCUS ? "WM_KILLFOCUS" : "WM_SIZE";
        out( "      %2d %-20s to %s wparam %#llx ", i + 1, name, title( msgs[i].hwnd ), (unsigned long long)msgs[i].wp );
        if (!msgs[i].event && msgs[i].msg == WM_WINDOWPOSCHANGING) out( "flags %#x", msgs[i].flags );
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

    row_start = GetTickCount();
    step = "making the windows";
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

    step = "minimizing the owner, then restoring it";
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

/* start: the window's state before the first minimize; cmd: the last step */
static void from_minimized_row( UINT start, UINT cmd, const char *name, BOOL behind )
{
    PROCESS_INFORMATION pi = { 0 };
    HWINEVENTHOOK events;
    HHOOK cbt;

    row_start = GetTickCount();
    step = "making the windows";
    out( "\n== from minimized: a %s window, SW_MINIMIZE twice, then %s; behind: %s\n", start == SW_SHOWMAXIMIZED ? "maximized" : "normal",
         name, behind ? "a window of another program" : "nothing" );
    if (behind) { pi = spawn_bg( "ordinary" ); Sleep( 1500 ); }
    track[1] = make_window( "shown", WS_OVERLAPPEDWINDOW, 0, NULL, 120, 120, 500, 350 );
    step = "the first ShowWindow and 300 ms of messages";
    ShowWindow( track[1], start );
    pump( 300 );
    step = "listing the windows";
    force_foreground( track[1] );
    list_windows();
    if (GetForegroundWindow() != track[1]) out( "  NOTE: the test window is not the foreground window; the row is not valid\n" );
    step = "minimizing twice";
    ShowWindow( track[1], SW_MINIMIZE );
    pump( 200 );
    ShowWindow( track[1], SW_MINIMIZE );
    pump( 300 );
    hook_count = msg_count = 0;
    out( "  minimized    foreground %s | active %s | focus %s\n", title( GetForegroundWindow() ), title( GetActiveWindow() ), title( GetFocus() ) );

    step = "the last ShowWindow";
    events = SetWinEventHook( EVENT_MIN, EVENT_MAX, GetModuleHandleW( NULL ), winevent_proc, GetCurrentProcessId(), GetCurrentThreadId(),
                              WINEVENT_INCONTEXT );
    cbt = SetWindowsHookExW( WH_CBT, cbt_proc, NULL, GetCurrentThreadId() );
    if (!events || !cbt) out( "  NOTE: a hook is missing (%p %p); the row is not valid\n", events, cbt );
    msg_logging = TRUE;
    ShowWindow( track[1], cmd );
    out( "  on return    foreground %s | active %s | focus %s | iconic %d zoomed %d\n", title( GetForegroundWindow() ), title( GetActiveWindow() ),
         title( GetFocus() ), IsIconic( track[1] ), IsZoomed( track[1] ) );
    dump_messages();
    pump( 500 );
    msg_logging = FALSE;
    UnhookWinEvent( events );
    UnhookWindowsHookEx( cbt );
    out( "  in the next 500 ms:\n" );
    dump_messages();
    snapshot( "500 ms later", track[1] );

    DestroyWindow( track[1] );
    memset( track, 0, sizeof(track) );
    pump( 300 );
    hook_count = 0;
    if (pi.hProcess) { helper = NULL; TerminateProcess( pi.hProcess, 0 ); CloseHandle( pi.hProcess ); CloseHandle( pi.hThread ); Sleep( 500 ); }
}

enum bg_action { BG_MINIMIZE, BG_HIDE, BG_DESTROY, BG_DESTROY_ONLY, BG_END_DIALOG, BG_END_OWNED_DIALOG };
static HANDLE bg_ready, bg_go, bg_done, bg_quit;
static HWND bg_front, bg_fg_right, bg_before, bg_fg, bg_right, bg_later, bg_focus_before, bg_focus_right, bg_focus_later, bg_ended, bg_focus_ended;

static GUITHREADINFO bg_front_info;

static void probe_z_order( const char *what );

static void background_start(void)
{
    probe_z_order( "before" );
    bg_front_info.cbSize = sizeof(bg_front_info);
    if (!GetGUIThreadInfo( GetWindowThreadProcessId( bg_front, NULL ), &bg_front_info )) bg_front_info.cbSize = 0;
    bg_before = GetActiveWindow();
    bg_focus_before = GetFocus();
    bg_fg = GetForegroundWindow();
    msg_logging = TRUE;
}

static INT_PTR CALLBACK bg_dialog_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    log_message( hwnd, msg, wp, lp );
    if (msg == WM_INITDIALOG)
    {
        track[2] = bg_dialog = hwnd;
        SetTimer( hwnd, 1, 300, NULL );
        return TRUE;
    }
    if (msg == WM_TIMER && wp == 1)
    {
        SetEvent( bg_ready );
        if (WaitForSingleObject( bg_go, 0 )) return TRUE;
        KillTimer( hwnd, 1 );
        SetActiveWindow( hwnd );
        SetTimer( hwnd, 2, 300, NULL );
        return TRUE;
    }
    if (msg == WM_TIMER && wp == 2)
    {
        KillTimer( hwnd, 2 );
        background_start();
        EndDialog( hwnd, 0 );
        bg_ended = GetActiveWindow();
        bg_focus_ended = GetFocus();
        return TRUE;
    }
    return FALSE;
}

static DWORD WINAPI background_thread( void *arg )
{
    enum bg_action action = (INT_PTR)arg;

    if (action != BG_DESTROY_ONLY) track[1] = make_window( "thread 1", WS_POPUP | WS_VISIBLE, 0, NULL, 100, 100, 200, 200 );
    if (action == BG_END_DIALOG || action == BG_END_OWNED_DIALOG)
    {
        struct { DLGTEMPLATE t; WORD menu, class, title; } dlg = { { WS_POPUP | WS_VISIBLE | WS_CAPTION, 0, 0, 50, 50, 100, 60 } };

        pump( 300 );
        if (DialogBoxIndirectParamW( GetModuleHandleW( NULL ), &dlg.t, action == BG_END_OWNED_DIALOG ? track[1] : NULL, bg_dialog_proc, 0 ) == -1)
        {
            out( "  NOTE: no dialog, error %lu; the row is not valid\n", GetLastError() );
            SetEvent( bg_ready );
        }
    }
    else
    {
        track[2] = make_window( "thread 2", WS_POPUP | WS_VISIBLE, 0, NULL, 100, 100, 200, 200 );
        pump( 300 );
        SetEvent( bg_ready );
        while (WaitForSingleObject( bg_go, 0 )) pump( 20 );   /* it handles its messages while the main window comes to the front */
        /* only now: a thread loses its active window when another one takes the foreground from it */
        SetActiveWindow( track[2] );
        pump( 300 );
        background_start();
        if (action == BG_MINIMIZE) ShowWindow( track[2], SW_MINIMIZE );
        else if (action == BG_HIDE) ShowWindow( track[2], SW_HIDE );
        else DestroyWindow( track[2] );
    }
    bg_fg_right = GetForegroundWindow();
    bg_right = GetActiveWindow();
    bg_focus_right = GetFocus();
    pump( 500 );
    bg_later = GetActiveWindow();
    bg_focus_later = GetFocus();
    msg_logging = FALSE;
    SetEvent( bg_done );
    while (WaitForSingleObject( bg_quit, 0 )) pump( 20 );
    if (IsWindow( track[2] )) DestroyWindow( track[2] );
    if (track[1]) DestroyWindow( track[1] );
    return 0;
}

static void background_row( enum bg_action action, const char *name, BOOL other_program )
{
    PROCESS_INFORMATION pi = { 0 };
    HWND front;
    HANDLE thread;
    int i;

    row_start = GetTickCount();
    step = "making the windows";
    out( "\n== background-thread: a thread that is not the foreground one %s; in front: a window of %s\n",
         name, other_program ? "another program" : "another thread of the program" );
    bg_ready = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_go = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_done = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_quit = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (other_program)
    {
        pi = spawn_bg( "ordinary" );
        for (i = 0; i < 750 && !(front = FindWindowA( "minprobe", "probe bg ordinary" )); i++) pump( 20 );
        if (!front) out( "  NOTE: the other program made no window in 15 s; the row is not valid\n" );
        pump( 300 );
    }
    else front = make_window( "main in front", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 400, 200, 400, 300 );
    bg_front = front;
    thread = CreateThread( NULL, 0, background_thread, (void *)(INT_PTR)action, 0, NULL );
    step = "waiting for the thread's windows";
    while (WaitForSingleObject( bg_ready, 0 )) pump( 20 );
    force_foreground( front );
    hook_count = 0;
    SetEvent( bg_go );
    step = "waiting for the thread's action";
    while (WaitForSingleObject( bg_done, 0 )) pump( 20 );
    if (bg_fg != front) out( "  NOTE: the window in front was not the foreground window; the row is not valid\n" );
    if (bg_before != track[2]) out( "  NOTE: thread 2 was not its thread's active window; the row is not valid\n" );
    out( "  the window in front came there by: %s\n", front_method );
    out( "  the thread's active window: before %s | on return %s | 500 ms later %s\n", title( bg_before ), title( bg_right ), title( bg_later ) );
    out( "  the thread's focus window:  before %s | on return %s | 500 ms later %s\n", title( bg_focus_before ), title( bg_focus_right ),
         title( bg_focus_later ) );
    if (action == BG_END_DIALOG || action == BG_END_OWNED_DIALOG) out( "  after EndDialog, before the dialog is destroyed: active %s | focus %s\n", title( bg_ended ), title( bg_focus_ended ) );
    out( "  the foreground:             before %s | on return %s\n", title( bg_fg ), title( bg_fg_right ) );
    out( "  the thread of the window in front, right before: active %s%s%s\n", bg_front_info.cbSize ? title( bg_front_info.hwndActive ) : "?",
         bg_front_info.flags & GUI_INMENUMODE ? ", IN A MENU" : "", bg_front == bg_fg ? "" : ", not the foreground thread" );
    track[3] = front;
    state( "500 ms later" );
    SetEvent( bg_quit );
    while (WaitForSingleObject( thread, 0 )) pump( 20 );   /* its windows' destruction may send to this thread */
    CloseHandle( thread );
    CloseHandle( bg_ready ); CloseHandle( bg_go ); CloseHandle( bg_done ); CloseHandle( bg_quit );
    if (pi.hProcess)
    {
        helper = NULL; TerminateProcess( pi.hProcess, 0 );
        WaitForSingleObject( pi.hProcess, 2000 );
        CloseHandle( pi.hProcess );
        CloseHandle( pi.hThread );
    }
    else DestroyWindow( front );
    memset( track, 0, sizeof(track) );
    bg_dialog = NULL;
    pump( 300 );
    hook_count = 0;
}

/* A thread with a main window and a tool window without an owner, and another program's window: which one is next when the main
 * window goes away. The z-order is main, other program, tool or main, tool, other program. */
enum tool_action { TOOL_MINIMIZE, TOOL_HIDE, TOOL_HIDE_POS, TOOL_HIDE_POS_NOACTIVATE, TOOL_DESTROY, TOOL_ACTIONS };

static const char * const tool_action_names[TOOL_ACTIONS] = { "ShowWindow SW_MINIMIZE", "ShowWindow SW_HIDE", "SetWindowPos SWP_HIDEWINDOW",
                                                              "SetWindowPos SWP_HIDEWINDOW | SWP_NOACTIVATE", "DestroyWindow" };
static HWND tool_between, tool_front;
static BOOL tool_appwindow, tool_directly_behind;

static void probe_z_order( const char *what )
{
    HWND h;
    char c[64];

    out( "  %-12s z-order from the top:", what );
    for (h = GetTopWindow( 0 ); h; h = GetWindow( h, GW_HWNDNEXT ))
        if (IsWindowVisible( h ) && GetClassNameA( h, c, sizeof(c) ) && !strcmp( c, "minprobe" )) out( " %s%s", title( h ), IsIconic( h ) ? " (minimized)" : "" );
    out( "\n" );
}

static DWORD WINAPI tool_thread( void *arg )
{
    enum tool_action action = (INT_PTR)arg;
    UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    HWND tool, test;

    tool = make_window( "own tool", WS_POPUP | WS_CAPTION | WS_VISIBLE, WS_EX_TOOLWINDOW | (tool_appwindow ? WS_EX_APPWINDOW : 0),
                        NULL, 500, 150, 250, 200 );
    test = make_window( "own main", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 120, 120, 500, 350 );
    track[1] = tool;
    track[2] = test;
    track[3] = tool_between;
    pump( 300 );
    if (!tool_front) force_foreground( test );
    SetEvent( bg_ready );
    while (WaitForSingleObject( bg_go, 0 )) pump( 20 );
    SetActiveWindow( test );
    SetWindowPos( tool_directly_behind ? tool : tool_between, test, 0, 0, 0, 0, flags );
    SetWindowPos( tool_directly_behind ? tool_between : tool, tool_directly_behind ? tool : tool_between, 0, 0, 0, 0, flags );
    pump( 300 );
    probe_z_order( "before" );
    out( "  %-12s foreground %s | the thread's active %s | focus %s\n", "before", title( GetForegroundWindow() ), title( GetActiveWindow() ), title( GetFocus() ) );
    if (GetForegroundWindow() != (tool_front ? tool_front : test)) out( "  NOTE: another window is the foreground window; the row is not valid\n" );
    if (GetActiveWindow() != test) out( "  NOTE: the main window is not its thread's active window; the row is not valid\n" );
    msg_logging = TRUE;
    switch (action)
    {
    case TOOL_MINIMIZE: ShowWindow( test, SW_MINIMIZE ); break;
    case TOOL_HIDE: ShowWindow( test, SW_HIDE ); break;
    case TOOL_HIDE_POS: SetWindowPos( test, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_HIDEWINDOW ); break;
    case TOOL_HIDE_POS_NOACTIVATE: SetWindowPos( test, 0, 0, 0, 0, 0, flags | SWP_NOZORDER | SWP_HIDEWINDOW ); break;
    default: DestroyWindow( test ); break;
    }
    out( "  %-12s foreground %s | the thread's active %s | focus %s\n", "on return", title( GetForegroundWindow() ), title( GetActiveWindow() ), title( GetFocus() ) );
    pump( 500 );
    msg_logging = FALSE;
    out( "  %-12s foreground %s | the thread's active %s | focus %s\n", "500 ms later", title( GetForegroundWindow() ), title( GetActiveWindow() ), title( GetFocus() ) );
    probe_z_order( "500 ms later" );
    dump_messages();
    if (IsWindow( test )) DestroyWindow( test );
    DestroyWindow( tool );
    SetEvent( bg_done );
    return 0;
}

static HWND wait_for_helper( const char *name )
{
    HWND hwnd = 0;
    int i;

    for (i = 0; i < 750 && !(hwnd = FindWindowA( "minprobe", name )); i++) pump( 20 );
    if (!hwnd) out( "  NOTE: the other program made no window in 15 s; the row is not valid\n" );
    return hwnd;
}

static void end_helper( PROCESS_INFORMATION *pi )
{
    if (!pi->hProcess) return;
    TerminateProcess( pi->hProcess, 0 );
    WaitForSingleObject( pi->hProcess, 2000 );
    CloseHandle( pi->hProcess );
    CloseHandle( pi->hThread );
}

static void tool_row( enum tool_action action, BOOL background, BOOL appwindow, BOOL directly_behind )
{
    PROCESS_INFORMATION between, front = { 0 };
    HANDLE thread;

    row_start = GetTickCount();
    step = "making the windows";
    out( "\n== tool-window: %s of the main window, %s; the tool window %s WS_EX_APPWINDOW, %s\n", tool_action_names[action],
         background ? "in a thread that is not the foreground one" : "in the foreground", appwindow ? "with" : "without",
         directly_behind ? "directly behind the main window" : "behind another program's window" );
    tool_appwindow = appwindow;
    tool_directly_behind = directly_behind;
    between = spawn_bg( "between" );
    helper2 = between.hProcess;
    tool_between = wait_for_helper( "probe bg between" );
    if (background) front = spawn_bg( "ordinary" );
    tool_front = background ? wait_for_helper( "probe bg ordinary" ) : 0;
    pump( 300 );
    bg_ready = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_go = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_done = CreateEventW( NULL, TRUE, FALSE, NULL );
    thread = CreateThread( NULL, 0, tool_thread, (void *)(INT_PTR)action, 0, NULL );
    while (WaitForSingleObject( bg_ready, 0 )) pump( 20 );
    if (tool_front) force_foreground( tool_front );
    step = "waiting for the thread's action";
    SetEvent( bg_go );
    while (WaitForSingleObject( bg_done, 0 )) pump( 20 );
    while (WaitForSingleObject( thread, 0 )) pump( 20 );
    CloseHandle( thread );
    CloseHandle( bg_ready ); CloseHandle( bg_go ); CloseHandle( bg_done );
    helper = helper2 = NULL;
    end_helper( &front );
    end_helper( &between );
    memset( track, 0, sizeof(track) );
    pump( 200 );
    hook_count = 0;
}

/* The main window goes away and nothing but a tool window is left, or nothing at all */
enum left_kind { LEFT_NONE, LEFT_OWN_TOOL, LEFT_OWN_TOOL_APPWINDOW, LEFT_OTHER_TOOL, LEFT_KINDS };

static void left_row( enum tool_action action, enum left_kind kind )
{
    static const char * const names[LEFT_KINDS] = { "no other window", "its own tool window", "its own tool window with WS_EX_APPWINDOW",
                                                    "another program's tool window" };
    PROCESS_INFORMATION pi = { 0 };
    HWND test, tool = 0;

    row_start = GetTickCount();
    step = "making the windows";
    out( "\n== left: %s of the main window; left is %s\n", tool_action_names[action], names[kind] );
    if (kind == LEFT_OTHER_TOOL)
    {
        pi = spawn_bg( "tool" );
        tool = wait_for_helper( "probe bg tool" );
    }
    else if (kind != LEFT_NONE)
        tool = make_window( "own tool", WS_POPUP | WS_CAPTION | WS_VISIBLE, WS_EX_TOOLWINDOW | (kind == LEFT_OWN_TOOL_APPWINDOW ? WS_EX_APPWINDOW : 0),
                            NULL, 500, 150, 250, 200 );
    test = make_window( "own main", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 120, 120, 500, 350 );
    pump( 300 );
    force_foreground( test );
    if (tool) SetWindowPos( tool, test, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
    pump( 200 );
    hook_count = 0;
    list_windows();
    probe_z_order( "before" );
    out( "  %-12s foreground %s | the thread's active %s | focus %s\n", "before", title( GetForegroundWindow() ), title( GetActiveWindow() ), title( GetFocus() ) );
    if (GetForegroundWindow() != test) out( "  NOTE: the main window is not the foreground window; the row is not valid\n" );
    if (action == TOOL_MINIMIZE) ShowWindow( test, SW_MINIMIZE );
    else if (action == TOOL_HIDE) ShowWindow( test, SW_HIDE );
    else DestroyWindow( test );
    out( "  %-12s foreground %s | the thread's active %s | focus %s\n", "on return", title( GetForegroundWindow() ), title( GetActiveWindow() ), title( GetFocus() ) );
    pump( 500 );
    out( "  %-12s foreground %s | the thread's active %s | focus %s\n", "500 ms later", title( GetForegroundWindow() ), title( GetActiveWindow() ), title( GetFocus() ) );
    if (IsWindow( test )) DestroyWindow( test );
    if (tool && !pi.hProcess) DestroyWindow( tool );
    helper = NULL;
    end_helper( &pi );
    pump( 200 );
    hook_count = 0;
}

/* A program ends and leaves its windows to the system */
enum end_action { END_TERMINATE, END_EXITPROCESS, END_THREAD, END_DESTROY, END_HIDE };
enum end_left { LEFT_WINDOW, LEFT_TWO, LEFT_TOOL_FIRST, LEFT_MINIMIZED, LEFT_NOTHING, LEFT_NOACTIVATE_FIRST, LEFT_ONLY_NOACTIVATE, LEFT_HUNG };

static const char * const end_names[] = { "TerminateProcess", "ExitProcess", "only the window's thread ends (ExitThread)", "DestroyWindow, then ExitProcess",
                                          "ShowWindow( SW_HIDE )" };
static const char * const end_left_names[] = { "another program's window", "windows of two other programs", "a tool window directly behind, then another program's window",
                                               "another program's minimized window", "no other window",
                                               "a WS_EX_NOACTIVATE window directly behind, then another program's window", "only a WS_EX_NOACTIVATE window",
                                               "another program's window that hangs for 5 seconds" };

/* in the helper programs: what a window got, as window properties that the probe reads */
static void count_prop( HWND hwnd, const char *name )
{
    SetPropA( hwnd, name, (HANDLE)((INT_PTR)GetPropA( hwnd, name ) + 1) );
}

/* Rows cover: a program that is not in front covers the screen; the taskbar is looked at */
enum cover_action { COVER_PREPARE_MINIMIZED, COVER_PREPARE_HIDDEN, COVER_PREPARE_ORDINARY, COVER_RESTORE, COVER_SHOWNOACTIVATE, COVER_SHOW, COVER_SHOW_POS,
                    COVER_FULL_IN_PLACE, COVER_FULL_TOP, COVER_GIVE, COVER_END };

static void cover_action( HWND hwnd, enum cover_action action, HWND other )
{
    int cx = GetSystemMetrics( SM_CXSCREEN ), cy = GetSystemMetrics( SM_CYSCREEN );

    switch (action)
    {
    case COVER_PREPARE_MINIMIZED:
    case COVER_PREPARE_HIDDEN:
        ShowWindow( hwnd, SW_HIDE );
        SetWindowLongW( hwnd, GWL_STYLE, WS_POPUP );
        SetWindowPos( hwnd, 0, 0, 0, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED );
        if (action == COVER_PREPARE_MINIMIZED) ShowWindow( hwnd, SW_SHOWMINNOACTIVE );
        break;
    case COVER_PREPARE_ORDINARY: break;
    case COVER_RESTORE: ShowWindow( hwnd, SW_RESTORE ); break;
    case COVER_SHOWNOACTIVATE: ShowWindow( hwnd, SW_SHOWNOACTIVATE ); break;
    case COVER_SHOW: ShowWindow( hwnd, SW_SHOW ); break;
    case COVER_SHOW_POS: SetWindowPos( hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW ); break;
    case COVER_FULL_IN_PLACE:
    case COVER_FULL_TOP:
        SetWindowLongW( hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE );
        SetWindowPos( hwnd, HWND_TOP, 0, 0, cx, cy, SWP_FRAMECHANGED | (action == COVER_FULL_IN_PLACE ? SWP_NOZORDER | SWP_NOACTIVATE : 0) );
        break;
    case COVER_GIVE: SetForegroundWindow( other ); break;   /* its program is in front: it may */
    case COVER_END: DestroyWindow( hwnd ); break;
    }
}

static LRESULT WINAPI helper_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    switch (msg)
    {
    case WM_ACTIVATEAPP: if (wp) count_prop( hwnd, "p_app" ); break;
    case WM_NCACTIVATE:  if (wp) count_prop( hwnd, "p_nc" ); break;
    case WM_ACTIVATE:
        if (!LOWORD( wp )) break;
        count_prop( hwnd, "p_act" );
        SetPropA( hwnd, "p_actwp", (HANDLE)(INT_PTR)wp );
        SetPropA( hwnd, "p_actlp", (HANDLE)lp );
        break;
    case WM_SETFOCUS:    count_prop( hwnd, "p_focus" ); break;
    case WM_KEYDOWN:     count_prop( hwnd, "p_key" ); break;
    case WM_APP + 3:     Sleep( 5000 ); return 0;
    case WM_APP + 4:     cover_action( hwnd, wp, (HWND)lp ); return 0;
    case WM_APP + 2:     SetForegroundWindow( hwnd ); break;   /* its program has the foreground: it may */
    case WM_APP + 1:
        if (wp == END_HIDE) { ShowWindow( hwnd, SW_HIDE ); return 0; }
        if (wp == END_DESTROY) DestroyWindow( hwnd );
        if (wp == END_THREAD) ExitThread( 0 );
        ExitProcess( 0 );
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static DWORD WINAPI victim_thread( void *full )
{
    MSG msg;

    if (full) make_window( "probe victim", WS_POPUP | WS_VISIBLE, 0, NULL, 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ) );
    else make_window( "probe victim", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 120, 120, 500, 350 );
    while (GetMessageW( &msg, NULL, 0, 0 ) > 0) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
    return 0;
}

static LARGE_INTEGER end_start;

static double end_ms(void)
{
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter( &now );
    QueryPerformanceFrequency( &freq );
    return (now.QuadPart - end_start.QuadPart) * 1000.0 / freq.QuadPart;
}

static HWND end_victim;

static void CALLBACK end_event( HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD thread, DWORD time )
{
    if (event == EVENT_SYSTEM_FOREGROUND) out( "    %7.1f ms winevent EVENT_SYSTEM_FOREGROUND %s\n", end_ms(), title( hwnd ) );
    else if (object == OBJID_WINDOW && child == CHILDID_SELF && hwnd == end_victim)
        out( "    %7.1f ms winevent %s of the victim's window\n", end_ms(), event == EVENT_OBJECT_DESTROY ? "EVENT_OBJECT_DESTROY" : "EVENT_OBJECT_HIDE" );
}

static void end_window_line( const char *name, HWND hwnd )
{
    if (!IsWindow( hwnd )) return;
    out( "    %s got: WM_ACTIVATEAPP %d, WM_NCACTIVATE %d, WM_ACTIVATE %d (last wparam %#llx, lparam %#llx), WM_SETFOCUS %d, WM_KEYDOWN %d\n", name,
         (int)(INT_PTR)GetPropA( hwnd, "p_app" ), (int)(INT_PTR)GetPropA( hwnd, "p_nc" ), (int)(INT_PTR)GetPropA( hwnd, "p_act" ),
         (unsigned long long)(ULONG_PTR)GetPropA( hwnd, "p_actwp" ), (unsigned long long)(ULONG_PTR)GetPropA( hwnd, "p_actlp" ),
         (int)(INT_PTR)GetPropA( hwnd, "p_focus" ), (int)(INT_PTR)GetPropA( hwnd, "p_key" ) );
}

static void end_clear( HWND hwnd )
{
    static const char * const names[] = { "p_app", "p_nc", "p_act", "p_actwp", "p_actlp", "p_focus", "p_key" };
    int i;
    for (i = 0; hwnd && i < 7; i++) RemovePropA( hwnd, names[i] );
}

static void ended_row( enum end_action action, BOOL full, enum end_left left, BOOL in_front )
{
    UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    PROCESS_INFORMATION one = { 0 }, two = { 0 }, victim;
    HWND w1 = 0, w2 = 0, own = 0, fg, last_fg = (HWND)1, tray = FindWindowW( L"Shell_TrayWnd", NULL );
    LONG top, last_top = -1;
    HWINEVENTHOOK hook1, hook2;
    INPUT key[2] = { { INPUT_KEYBOARD }, { INPUT_KEYBOARD } };
    int i;

    row_start = GetTickCount();
    step = "making the windows";
    out( "\n== ended: %s; a %s window, %s; left is %s\n", end_names[action], full ? "full-screen" : "ordinary",
         in_front ? "in front" : "not in front", end_left_names[left] );
    if (left != LEFT_NOTHING && left != LEFT_ONLY_NOACTIVATE && in_front)
    {
        one = spawn_bg( "between" );
        w1 = wait_for_helper( "probe bg between" );
    }
    if (left == LEFT_TWO || left == LEFT_TOOL_FIRST || left == LEFT_NOACTIVATE_FIRST || left == LEFT_ONLY_NOACTIVATE)
    {
        two = spawn_bg( left == LEFT_TOOL_FIRST ? "tool" : "ordinary" );
        w2 = wait_for_helper( left == LEFT_TOOL_FIRST ? "probe bg tool" : "probe bg ordinary" );
        if (left != LEFT_TWO && left != LEFT_TOOL_FIRST) SetWindowLongW( w2, GWL_EXSTYLE, GetWindowLongW( w2, GWL_EXSTYLE ) | WS_EX_NOACTIVATE );
    }
    helper2 = one.hProcess;
    if (left == LEFT_MINIMIZED) ShowWindow( w1, SW_MINIMIZE );
    victim = spawn_bg( action == END_THREAD ? (full ? "victim-full-threads" : "victim-threads") : full ? "victim-full" : "victim" );
    end_victim = wait_for_helper( "probe victim" );
    if (action == END_THREAD) own = wait_for_helper( "probe victim's other thread" );
    pump( 300 );
    if (!in_front)   /* started last, so that it may take the foreground */
    {
        one = spawn_bg( "between" );
        w1 = wait_for_helper( "probe bg between" );
        helper = victim.hProcess;
        helper2 = one.hProcess;
        pump( 300 );
    }
    force_foreground( in_front ? end_victim : w1 );
    if (own && in_front && GetForegroundWindow() == own)
    {
        PostMessageW( end_victim, WM_APP + 2, 0, 0 );
        pump( 300 );
    }
    /* from the top: the victim, the other thread's window of its process, w2, w1 */
    if (in_front && own) SetWindowPos( own, end_victim, 0, 0, 0, 0, flags );
    if (in_front && w2) SetWindowPos( w2, own ? own : end_victim, 0, 0, 0, 0, flags );
    if (in_front && w1 && left != LEFT_MINIMIZED) SetWindowPos( w1, w2 ? w2 : own ? own : end_victim, 0, 0, 0, 0, flags );
    pump( 500 );
    list_windows();
    probe_z_order( "before" );
    out( "  %-12s foreground %s, taskbar %s\n", "before", title( GetForegroundWindow() ), GetWindowLongW( tray, GWL_EXSTYLE ) & WS_EX_TOPMOST ? "topmost" : "not topmost" );
    if (GetForegroundWindow() != (in_front ? end_victim : w1)) out( "  NOTE: another window is the foreground window; the row is not valid\n" );
    end_clear( w1 ); end_clear( w2 ); end_clear( own );
    hook_count = 0;

    if (left == LEFT_HUNG) { PostMessageW( w1, WM_APP + 3, 0, 0 ); Sleep( 200 ); }
    step = "ending the program";
    hook1 = SetWinEventHook( EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL, end_event, 0, 0, WINEVENT_OUTOFCONTEXT );
    hook2 = SetWinEventHook( EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, NULL, end_event, 0, 0, WINEVENT_OUTOFCONTEXT );
    QueryPerformanceCounter( &end_start );
    {
        DWORD start_tick = GetTickCount();
        if (action == END_TERMINATE) TerminateProcess( victim.hProcess, 1 );
        else PostMessageW( end_victim, WM_APP + 1, action, 0 );
        while (end_ms() < 1500)
        {
            fg = GetForegroundWindow();
            top = GetWindowLongW( tray, GWL_EXSTYLE ) & WS_EX_TOPMOST;
            if (fg != last_fg) out( "    %7.1f ms foreground %s\n", end_ms(), title( fg ) );
            if (top != last_top) out( "    %7.1f ms taskbar %s\n", end_ms(), top ? "topmost" : "not topmost" );
            last_fg = fg;
            last_top = top;
            pump( 1 );
        }
        for (i = 0; i < hook_count; i++)
            out( "    %4lu ms (tick) shell hook %#llx %s\n", hooks[i].tick - start_tick, (unsigned long long)hooks[i].code, title( (HWND)hooks[i].lp ) );
    }
    UnhookWinEvent( hook1 );
    UnhookWinEvent( hook2 );
    out( "  %-12s victim's window %s, its process %s\n", "1.5 s later", IsWindow( end_victim ) ? "still exists" : "is gone",
         WaitForSingleObject( victim.hProcess, 0 ) ? "runs" : "has ended" );
    probe_z_order( "1.5 s later" );
    out( "  before a key foreground %s\n", title( GetForegroundWindow() ) );
    key[0].ki.wVk = key[1].ki.wVk = 0xe8;   /* an unassigned key */
    key[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput( 2, key, sizeof(INPUT) );
    pump( 300 );
    out( "  after a key  foreground %s\n", title( GetForegroundWindow() ) );
    end_window_line( "the window \"between\"", w1 );
    end_window_line( w2 && left == LEFT_TOOL_FIRST ? "the tool window" : left == LEFT_TWO ? "the window \"ordinary\"" : "the WS_EX_NOACTIVATE window", w2 );
    end_window_line( "the other thread's window", own );

    helper = helper2 = NULL;
    end_helper( &victim );
    end_helper( &two );
    end_helper( &one );
    end_victim = 0;
    pump( 300 );
    hook_count = 0;
}

/* Rows open: what is still open about a thread in the background, with more than one window of its own */
enum open_action { OPEN_MINIMIZE, OPEN_HIDE, OPEN_DESTROY, OPEN_SETFOREGROUND, OPEN_ACTIONS };
enum open_layout { OPEN_ABOVE_AND_BELOW, OPEN_BELOW, OPEN_ABOVE, OPEN_OWNED, OPEN_OWNED_BY_TOOL, OPEN_CHILD_FOCUS, OPEN_ATTACHED, OPEN_LAYOUTS };
enum open_front { OPEN_FRONT_THREAD, OPEN_FRONT_PROGRAM, OPEN_FRONT_TOPMOST, OPEN_FRONT_TOPMOST_BELOW };

static const char * const open_action_names[] = { "SW_MINIMIZE", "SW_HIDE", "DestroyWindow", "SetForegroundWindow of its window \"below\"" };
static const char * const open_layout_names[] = { "one own window above it, two below", "two own windows below it", "two own windows above it, none below",
                                                  "it is a popup owned by \"below\", with \"lowest\" between the two", "the same, and the owner is a tool window",
                                                  "a child of it has the focus, two own windows below it", "\"below\" is of another thread with attached input" };
static const char * const open_front_names[] = { "another thread of the program", "another program", "another program, topmost",
                                                 "another program, topmost, and below the thread's window, which is topmost too" };

static struct { enum open_action action; enum open_layout layout; enum open_front front; BOOL input; HWND front_wnd; } open_args;
static HANDLE open_attached_ready, open_attached_quit;
static HWND open_attached_wnd;

static DWORD WINAPI open_attached_thread( void *arg )
{
    open_attached_wnd = make_window( "below", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 180, 180, 300, 250 );
    SetEvent( open_attached_ready );
    while (WaitForSingleObject( open_attached_quit, 0 )) pump( 20 );
    DestroyWindow( open_attached_wnd );
    return 0;
}

static void open_state( const char *what )
{
    out( "  %-12s foreground %s | the thread's active %s | focus %s\n", what, title( GetForegroundWindow() ), title( GetActiveWindow() ), title( GetFocus() ) );
}

static DWORD WINAPI open_thread( void *arg )
{
    enum open_layout layout = open_args.layout;
    UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE, attached_id = 0;
    HANDLE attached = NULL;
    HWND above = 0, target, below = 0, lowest = 0, child = 0, behind;
    int i;

    if (layout == OPEN_ATTACHED)
    {
        open_attached_ready = CreateEventW( NULL, TRUE, FALSE, NULL );
        open_attached_quit = CreateEventW( NULL, TRUE, FALSE, NULL );
        attached = CreateThread( NULL, 0, open_attached_thread, NULL, 0, &attached_id );
        while (WaitForSingleObject( open_attached_ready, 0 )) pump( 20 );
        below = open_attached_wnd;
    }
    lowest = make_window( layout == OPEN_ABOVE ? "highest" : "lowest", style, 0, NULL, 220, 220, 300, 250 );
    if (layout == OPEN_ABOVE_AND_BELOW || layout == OPEN_ABOVE) above = make_window( "above", style, 0, NULL, 100, 100, 300, 250 );
    if (!below && layout != OPEN_ABOVE)
        below = make_window( "below", style, layout == OPEN_OWNED_BY_TOOL ? WS_EX_TOOLWINDOW : 0, NULL, 180, 180, 300, 250 );
    target = make_window( "target", style, 0, layout == OPEN_OWNED || layout == OPEN_OWNED_BY_TOOL ? below : NULL, 140, 140, 300, 250 );
    if (layout == OPEN_CHILD_FOCUS) child = make_window( "child of target", WS_CHILD | WS_VISIBLE, 0, target, 10, 10, 80, 40 );
    track[0] = above ? above : child;
    track[1] = target;
    track[2] = below;
    track[3] = lowest;
    pump( 300 );
    if (attached && !AttachThreadInput( attached_id, GetCurrentThreadId(), TRUE ))
        out( "  NOTE: AttachThreadInput failed, error %lu; the row is not valid\n", GetLastError() );
    SetEvent( bg_ready );
    while (WaitForSingleObject( bg_go, 0 )) pump( 20 );
    SetActiveWindow( target );
    if (child) SetFocus( child );
    if (open_args.front == OPEN_FRONT_TOPMOST_BELOW) SetWindowPos( target, HWND_TOPMOST, 0, 0, 0, 0, flags );
    behind = target;
    if (layout == OPEN_ABOVE)
    {
        SetWindowPos( above, target, 0, 0, 0, 0, flags );
        SetWindowPos( target, above, 0, 0, 0, 0, flags );
        SetWindowPos( lowest, HWND_TOP, 0, 0, 0, 0, flags );
    }
    else
    {
        if (above)
        {
            SetWindowPos( above, HWND_TOP, 0, 0, 0, 0, flags );
            SetWindowPos( target, above, 0, 0, 0, 0, flags );
        }
        if (layout == OPEN_OWNED || layout == OPEN_OWNED_BY_TOOL)
        {
            SetWindowPos( lowest, behind, 0, 0, 0, 0, flags );
            SetWindowPos( below, lowest, 0, 0, 0, 0, flags );
        }
        else if (open_args.front != OPEN_FRONT_TOPMOST_BELOW)
        {
            SetWindowPos( below, behind, 0, 0, 0, 0, flags );
            SetWindowPos( lowest, below, 0, 0, 0, 0, flags );
        }
    }
    pump( 300 );
    probe_z_order( "before" );
    open_state( "before" );
    if (GetForegroundWindow() != open_args.front_wnd) out( "  NOTE: the window in front is not the foreground window; the row is not valid\n" );
    if (GetActiveWindow() != target) out( "  NOTE: the target is not its thread's active window; the row is not valid\n" );
    if (child && GetFocus() != child) out( "  NOTE: the child does not have the focus; the row is not valid\n" );
    if (open_args.input)
    {
        INPUT input = { INPUT_MOUSE };
        input.mi.dwFlags = MOUSEEVENTF_MOVE;   /* no movement: the program has sent the last input now */
        SendInput( 1, &input, sizeof(input) );
        pump( 100 );
        open_state( "after input" );
    }
    msg_logging = TRUE;
    switch (open_args.action)
    {
    case OPEN_MINIMIZE: ShowWindow( target, SW_MINIMIZE ); break;
    case OPEN_HIDE: ShowWindow( target, SW_HIDE ); break;
    case OPEN_DESTROY: DestroyWindow( target ); break;
    default: i = SetForegroundWindow( below ); out( "  SetForegroundWindow returned %d\n", i ); break;
    }
    open_state( "on return" );
    pump( 500 );
    msg_logging = FALSE;
    open_state( "500 ms later" );
    probe_z_order( "500 ms later" );
    for (i = 0; i < hook_count; i++) out( "    shell hook %#llx %s\n", (unsigned long long)hooks[i].code, title( (HWND)hooks[i].lp ) );
    dump_messages();
    if (attached) AttachThreadInput( attached_id, GetCurrentThreadId(), FALSE );
    if (IsWindow( target )) DestroyWindow( target );
    if (above) DestroyWindow( above );
    if (below && !attached) DestroyWindow( below );
    DestroyWindow( lowest );
    if (attached)
    {
        SetEvent( open_attached_quit );
        while (WaitForSingleObject( attached, 0 )) pump( 20 );
        CloseHandle( attached );
        CloseHandle( open_attached_ready );
        CloseHandle( open_attached_quit );
    }
    SetEvent( bg_done );
    return 0;
}

static void open_row( enum open_action action, enum open_layout layout, enum open_front front, BOOL input )
{
    PROCESS_INFORMATION pi = { 0 };
    HANDLE thread;

    row_start = GetTickCount();
    step = "making the windows";
    out( "\n== open: %s in a background thread%s; %s; in front: %s\n", open_action_names[action],
         input ? ", which has just sent a mouse input" : "", open_layout_names[layout], open_front_names[front] );
    memset( track, 0, sizeof(track) );
    msg_count = 0;
    open_args.action = action;
    open_args.layout = layout;
    open_args.front = front;
    open_args.input = input;
    if (front == OPEN_FRONT_THREAD) open_args.front_wnd = make_window( "main in front", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 500, 200, 400, 300 );
    else
    {
        pi = spawn_bg( "ordinary" );
        open_args.front_wnd = wait_for_helper( "probe bg ordinary" );
        if (front != OPEN_FRONT_PROGRAM)
            SetWindowPos( open_args.front_wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
    }
    bg_ready = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_go = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_done = CreateEventW( NULL, TRUE, FALSE, NULL );
    thread = CreateThread( NULL, 0, open_thread, NULL, 0, NULL );
    while (WaitForSingleObject( bg_ready, 0 )) pump( 20 );
    force_foreground( open_args.front_wnd );
    out( "  the window in front came there by: %s\n", front_method );
    hook_count = 0;
    step = "waiting for the thread's action";
    SetEvent( bg_go );
    while (WaitForSingleObject( bg_done, 0 )) pump( 20 );
    while (WaitForSingleObject( thread, 0 )) pump( 20 );
    CloseHandle( thread );
    CloseHandle( bg_ready ); CloseHandle( bg_go ); CloseHandle( bg_done );
    helper = NULL;
    end_helper( &pi );
    if (front == OPEN_FRONT_THREAD) DestroyWindow( open_args.front_wnd );
    memset( track, 0, sizeof(track) );
    pump( 300 );
    hook_count = 0;
}

/* The foreground thread brings a window to the front whose WM_ACTIVATE handler activates another one of the thread */
static void nested_row( enum nested_default with_default, BOOL back )
{
    HWND front, first, second;
    int i;

    row_start = GetTickCount();
    step = "nested activation";
    out( "\n== nested: the WM_ACTIVATE handler of \"first\" activates \"second\"%s; DefWindowProc %s\n", back ? " and then \"first\" again" : "",
         with_default == NESTED_NO_DEFAULT ? "is not called" : with_default == NESTED_DEFAULT_FIRST ? "is called first" : "is called last" );
    first = make_window( "first", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 150, 150, 300, 250 );
    second = make_window( "second", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 250, 250, 300, 250 );
    front = make_window( "main in front", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 500, 200, 400, 300 );
    pump( 300 );
    force_foreground( front );
    memset( track, 0, sizeof(track) );
    track[1] = first;
    track[2] = second;
    track[3] = front;
    if (GetForegroundWindow() != front) out( "  NOTE: the window in front is not the foreground window; the row is not valid\n" );
    probe_z_order( "before" );
    open_state( "before" );
    hook_count = msg_count = 0;
    nested_to = second;
    nested_default = with_default;
    nested_back = back;
    nested_from = first;
    msg_logging = TRUE;
    i = SetForegroundWindow( first );
    out( "  SetForegroundWindow( first ) returned %d\n", i );
    open_state( "on return" );
    pump( 500 );
    msg_logging = FALSE;
    if (nested_from) out( "  NOTE: \"first\" got no WM_ACTIVATE; the row is not valid\n" );
    nested_from = NULL;
    open_state( "500 ms later" );
    probe_z_order( "500 ms later" );
    for (i = 0; i < hook_count; i++) out( "    shell hook %#llx %s\n", (unsigned long long)hooks[i].code, title( (HWND)hooks[i].lp ) );
    dump_messages();
    DestroyWindow( first );
    DestroyWindow( second );
    DestroyWindow( front );
    memset( track, 0, sizeof(track) );
    pump( 300 );
    hook_count = 0;
}

/* A background thread activates its window, which stays behind; then the foreground thread brings that window to the front */
static HWND raise_wnd;

static DWORD WINAPI raise_thread( void *arg )
{
    raise_wnd = make_window( "behind", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 150, 150, 300, 250 );
    SetEvent( bg_ready );
    while (WaitForSingleObject( bg_go, 0 )) pump( 20 );
    if (arg) SetActiveWindow( raise_wnd );
    SetEvent( bg_done );
    while (WaitForSingleObject( bg_quit, 0 )) pump( 20 );
    DestroyWindow( raise_wnd );
    return 0;
}

static void raise_row( BOOL active_before )
{
    HANDLE thread;
    HWND front;
    int i;

    row_start = GetTickCount();
    step = "raising a window";
    out( "\n== raise: a window of a background thread %s its thread's active one; the foreground thread calls SetForegroundWindow for it\n",
         active_before ? "is" : "is not" );
    memset( track, 0, sizeof(track) );
    bg_ready = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_go = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_done = CreateEventW( NULL, TRUE, FALSE, NULL );
    bg_quit = CreateEventW( NULL, TRUE, FALSE, NULL );
    thread = CreateThread( NULL, 0, raise_thread, (void *)(INT_PTR)active_before, 0, NULL );
    while (WaitForSingleObject( bg_ready, 0 )) pump( 20 );
    front = make_window( "main in front", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 250, 200, 400, 300 );
    force_foreground( front );
    SetEvent( bg_go );
    while (WaitForSingleObject( bg_done, 0 )) pump( 20 );
    SetWindowPos( raise_wnd, front, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
    pump( 300 );
    track[1] = raise_wnd;
    track[2] = front;
    if (GetForegroundWindow() != front) out( "  NOTE: the window in front is not the foreground window; the row is not valid\n" );
    out_thread_info( "  before       the background thread:", GetWindowThreadProcessId( raise_wnd, NULL ) );
    out( "\n" );
    probe_z_order( "before" );
    hook_count = msg_count = 0;
    msg_logging = TRUE;
    i = SetForegroundWindow( raise_wnd );
    out( "  SetForegroundWindow returned %d\n", i );
    probe_z_order( "on return" );
    pump( 500 );
    msg_logging = FALSE;
    open_state( "500 ms later" );
    out_thread_info( "  500 ms later the background thread:", GetWindowThreadProcessId( raise_wnd, NULL ) );
    out( "\n" );
    probe_z_order( "500 ms later" );
    for (i = 0; i < hook_count; i++) out( "    shell hook %#llx %s\n", (unsigned long long)hooks[i].code, title( (HWND)hooks[i].lp ) );
    dump_messages();
    SetEvent( bg_quit );
    while (WaitForSingleObject( thread, 0 )) pump( 20 );
    CloseHandle( thread );
    CloseHandle( bg_ready ); CloseHandle( bg_go ); CloseHandle( bg_done ); CloseHandle( bg_quit );
    DestroyWindow( front );
    memset( track, 0, sizeof(track) );
    pump( 300 );
    hook_count = 0;
}

static void cover_state( const char *what, HWND cover, HWND front )
{
    HWND tray = FindWindowW( L"Shell_TrayWnd", NULL ), h;
    int i;

    out( "  %-26s taskbar %s; from the top:", what, GetWindowLongW( tray, GWL_EXSTYLE ) & WS_EX_TOPMOST ? "topmost    " : "not topmost" );
    for (h = GetTopWindow( 0 ); h; h = GetWindow( h, GW_HWNDNEXT ))
    {
        if (h == tray) out( " TASKBAR" );
        else if (h == cover) out( " covering%s", !IsWindowVisible( h ) ? "(hidden)" : IsIconic( h ) ? "(minimized)" : "" );
        else if (h == front) out( " front" );
    }
    h = GetForegroundWindow();
    out( "; foreground: %s\n", h == cover ? "covering" : h == front ? "front" : title( h ) );
    for (i = 0; i < hook_count; i++)
        out( "    shell hook %#llx %s\n", (unsigned long long)hooks[i].code, (HWND)hooks[i].lp == cover ? "covering" : title( (HWND)hooks[i].lp ) );
    hook_count = 0;
}

static void cover_row( enum cover_action prepare, enum cover_action action )
{
    static const char * const names[] = { "minimized", "hidden", "ordinary and behind", "ShowWindow( SW_RESTORE )", "ShowWindow( SW_SHOWNOACTIVATE )",
        "ShowWindow( SW_SHOW )", "SetWindowPos( HWND_TOP, SWP_SHOWWINDOW | SWP_NOACTIVATE )", "full-screen style and size, SWP_NOZORDER | SWP_NOACTIVATE",
        "full-screen style and size, HWND_TOP, no flags" };
    PROCESS_INFORMATION pi;
    HWND cover, front;

    row_start = GetTickCount();
    step = "making the windows";
    out( "\n== cover: a program not in front, its window %s: %s\n", names[prepare], names[action] );
    pi = spawn_bg( "ordinary" );
    cover = wait_for_helper( "probe bg ordinary" );
    pump( 300 );
    front = make_window( "main in front", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 500, 200, 400, 300 );
    force_foreground( front );
    PostMessageW( cover, WM_APP + 4, prepare, 0 );
    pump( 500 );
    if (GetForegroundWindow() != front) force_foreground( front );
    out( "  the window in front came there by: %s\n", front_method );
    if (GetForegroundWindow() != front) out( "  NOTE: the window in front is not the foreground window; the row is not valid\n" );
    hook_count = 0;
    cover_state( "before", cover, front );
    step = "covering the screen";
    PostMessageW( cover, WM_APP + 4, action, 0 );
    pump( 200 );
    cover_state( "200 ms later", cover, front );
    pump( 1500 );
    cover_state( "1.7 s later", cover, front );
    force_foreground( cover );
    pump( 1000 );
    cover_state( "the user goes to it", cover, front );
    PostMessageW( cover, WM_APP + 4, COVER_GIVE, (LPARAM)front );
    pump( 1000 );
    if (GetForegroundWindow() != front) out( "  NOTE: the other window did not come back to the front; the next line is not valid\n" );
    cover_state( "back to the other window", cover, front );
    PostMessageW( cover, WM_APP + 4, COVER_END, 0 );
    pump( 1000 );
    cover_state( "it is destroyed", cover, front );
    DestroyWindow( front );
    helper = NULL;
    end_helper( &pi );
    pump( 300 );
    hook_count = 0;
}

/* The next window belongs to a program with more rights, started by hand; one with the same rights is behind it */
static void elevated_row( enum open_action action )
{
    PROCESS_INFORMATION pi;
    UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    HWND elevated, other, test;
    int i;

    row_start = GetTickCount();
    step = "waiting for the elevated program";
    out( "\n== elevated: %s of the foreground window; next is an elevated program's window, then an ordinary program's\n", open_action_names[action] );
    if (!(elevated = FindWindowA( "minprobe", "probe bg between" )))
    {
        out( "  NOTE: no elevated window; start \"minimize-probe.exe --bg between\" as administrator first\n" );
        return;
    }
    {
        HANDLE process = NULL;
        DWORD pid = 0;
        GetWindowThreadProcessId( elevated, &pid );
        process = OpenProcess( PROCESS_VM_READ, FALSE, pid );
        out( "  the elevated window %s, reading its process: %s\n", title( elevated ), process ? "ALLOWED, it is not elevated; the row is not valid" : "refused, as expected" );
        if (process) CloseHandle( process );
    }
    pi = spawn_bg( "ordinary" );
    other = wait_for_helper( "probe bg ordinary" );
    test = make_window( "own main", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 120, 120, 500, 350 );
    pump( 300 );
    force_foreground( test );
    SetWindowPos( other, elevated, 0, 0, 0, 0, flags );
    pump( 300 );
    out( "  the window in front came there by: %s\n", front_method );
    probe_z_order( "before" );
    open_state( "before" );
    if (GetForegroundWindow() != test) out( "  NOTE: the test window is not the foreground window; the row is not valid\n" );
    hook_count = 0;
    if (action == OPEN_MINIMIZE) ShowWindow( test, SW_MINIMIZE );
    else if (action == OPEN_HIDE) ShowWindow( test, SW_HIDE );
    else DestroyWindow( test );
    open_state( "on return" );
    pump( 500 );
    open_state( "500 ms later" );
    probe_z_order( "500 ms later" );
    for (i = 0; i < hook_count; i++) out( "    shell hook %#llx %s\n", (unsigned long long)hooks[i].code, title( (HWND)hooks[i].lp ) );
    if (IsWindow( test )) DestroyWindow( test );
    helper = NULL;
    end_helper( &pi );
    pump( 300 );
    hook_count = 0;
}

int main( int argc, char **argv )
{
    WNDCLASSW wc = { 0 };
    typedef BOOL (WINAPI *register_fn)( HWND );
    register_fn register_shell_hook;
    const char *logname = "minimize-probe.log";
    BOOL background_only = FALSE, from_minimized_only = FALSE, repeat_only = FALSE, tool_only = FALSE, left_only = FALSE, ended_only = FALSE, rule_only = FALSE;
    BOOL open_only = FALSE, fresh_only = FALSE, elevated_only = FALSE, cover_only = FALSE;
    int i;

    wc.lpfnWndProc = argc >= 3 && !strcmp( argv[1], "--bg" ) ? helper_proc : proc;
    wc.hInstance = GetModuleHandleW( NULL );
    wc.lpszClassName = L"minprobe";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW( &wc );

    if (argc >= 3 && !strcmp( argv[1], "--bg" ))
    {
        BOOL tool = !strcmp( argv[2], "tool" );
        MSG msg;
        if (!strncmp( argv[2], "victim", 6 ))
        {
            BOOL threads = !!strstr( argv[2], "threads" );
            HANDLE thread = CreateThread( NULL, 0, victim_thread, (void *)(INT_PTR)!!strstr( argv[2], "full" ), 0, NULL );
            if (!threads)
            {
                WaitForSingleObject( thread, INFINITE );
                return 0;
            }
            make_window( "probe victim's other thread", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, NULL, 700, 120, 400, 300 );
        }
        else make_window( tool ? "probe bg tool" : !strcmp( argv[2], "between" ) ? "probe bg between" : "probe bg ordinary", tool ? WS_POPUP | WS_CAPTION | WS_VISIBLE : WS_OVERLAPPEDWINDOW | WS_VISIBLE,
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
    else if (argc >= 2 && !strcmp( argv[1], "--from-minimized" ))
    {
        from_minimized_only = TRUE;
        argv++;
        argc--;
    }
    else if (argc >= 2 && !strcmp( argv[1], "--repeat-background-minimize" ))
    {
        repeat_only = TRUE;
        argv++;
        argc--;
    }
    else if (argc >= 2 && !strcmp( argv[1], "--tool" ))
    {
        tool_only = TRUE;
        argv++;
        argc--;
    }
    else if (argc >= 2 && !strcmp( argv[1], "--left" ))
    {
        left_only = TRUE;
        argv++;
        argc--;
    }
    else if (argc >= 2 && !strcmp( argv[1], "--next" ))
    {
        rule_only = TRUE;
        argv++;
        argc--;
    }
    else if (argc >= 2 && !strcmp( argv[1], "--ended" ))
    {
        ended_only = TRUE;
        argv++;
        argc--;
    }
    else if (argc >= 2 && (!strcmp( argv[1], "--open" ) || !strcmp( argv[1], "--fresh" ) || !strcmp( argv[1], "--elevated" ) || !strcmp( argv[1], "--cover" )))
    {
        open_only = !strcmp( argv[1], "--open" );
        fresh_only = !strcmp( argv[1], "--fresh" );
        elevated_only = !strcmp( argv[1], "--elevated" );
        cover_only = !strcmp( argv[1], "--cover" );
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

    main_thread = GetCurrentThreadId();
    row_start = GetTickCount();
    CloseHandle( CreateThread( NULL, 0, time_limit, NULL, 0, NULL ) );

    if (fresh_only)   /* nothing before it in the process */
    {
        background_row( BG_MINIMIZE, "minimizes its active window (ShowWindow SW_MINIMIZE)", FALSE );
        goto done;
    }
    if (cover_only)
    {
        cover_row( COVER_PREPARE_MINIMIZED, COVER_RESTORE );
        cover_row( COVER_PREPARE_MINIMIZED, COVER_SHOWNOACTIVATE );
        cover_row( COVER_PREPARE_HIDDEN, COVER_SHOW );
        cover_row( COVER_PREPARE_HIDDEN, COVER_SHOW_POS );
        cover_row( COVER_PREPARE_ORDINARY, COVER_FULL_IN_PLACE );
        cover_row( COVER_PREPARE_ORDINARY, COVER_FULL_TOP );
        goto done;
    }
    if (elevated_only)
    {
        elevated_row( OPEN_MINIMIZE );
        elevated_row( OPEN_HIDE );
        elevated_row( OPEN_DESTROY );
        goto done;
    }
    if (open_only)
    {
        for (i = 0; i < OPEN_LAYOUTS; i++)
        {
            open_row( OPEN_MINIMIZE, i, OPEN_FRONT_PROGRAM, FALSE );
            open_row( OPEN_HIDE, i, OPEN_FRONT_PROGRAM, FALSE );
            open_row( OPEN_DESTROY, i, OPEN_FRONT_PROGRAM, FALSE );
        }
        open_row( OPEN_DESTROY, OPEN_ABOVE_AND_BELOW, OPEN_FRONT_THREAD, FALSE );
        open_row( OPEN_DESTROY, OPEN_ATTACHED, OPEN_FRONT_THREAD, FALSE );
        for (i = OPEN_FRONT_TOPMOST; i <= OPEN_FRONT_TOPMOST_BELOW; i++)
        {
            open_row( OPEN_MINIMIZE, OPEN_BELOW, i, FALSE );
            open_row( OPEN_DESTROY, OPEN_BELOW, i, FALSE );
        }
        open_row( OPEN_MINIMIZE, OPEN_BELOW, OPEN_FRONT_PROGRAM, TRUE );
        open_row( OPEN_SETFOREGROUND, OPEN_BELOW, OPEN_FRONT_THREAD, FALSE );
        open_row( OPEN_SETFOREGROUND, OPEN_BELOW, OPEN_FRONT_PROGRAM, FALSE );
        background_row( BG_END_OWNED_DIALOG, "ends its active dialog, which has an owner (EndDialog)", FALSE );
        background_row( BG_END_OWNED_DIALOG, "ends its active dialog, which has an owner (EndDialog)", TRUE );
        for (i = NESTED_NO_DEFAULT; i <= NESTED_DEFAULT_LAST; i++) nested_row( i, FALSE );
        nested_row( NESTED_NO_DEFAULT, TRUE );
        nested_row( NESTED_DEFAULT_FIRST, TRUE );
        raise_row( TRUE );
        raise_row( FALSE );
        goto done;
    }
    if (repeat_only)
    {
        for (i = 0; i < 40; i++)
        {
            if (i == 20)
            {
                out( "\n---- four other rows\n" );
                row( "behind-ordinary", "ordinary", FALSE, FALSE );
                owner_row( FALSE, SW_MINIMIZE, "ShowWindow SW_MINIMIZE", FALSE );
                background_row( BG_HIDE, "hides its active window (ShowWindow SW_HIDE)", FALSE );
                background_row( BG_DESTROY, "destroys its active window (DestroyWindow)", TRUE );
                out( "\n---- the repeated row again\n" );
            }
            background_row( BG_MINIMIZE, "minimizes its active window (ShowWindow SW_MINIMIZE)", i & 1 );
        }
        goto done;
    }
    if (tool_only)
    {
        for (i = 0; i < TOOL_ACTIONS * 8; i++) tool_row( i / 8, i & 1, !!(i & 2), !!(i & 4) );
        goto done;
    }
    if (left_only)
    {
        for (i = 0; i < LEFT_KINDS; i++)
        {
            left_row( TOOL_MINIMIZE, i );
            left_row( TOOL_HIDE, i );
            left_row( TOOL_DESTROY, i );
        }
        goto done;
    }
    if (ended_only)
    {
        for (i = 0; i < 3; i++) ended_row( END_TERMINATE, TRUE, LEFT_WINDOW, TRUE );
        ended_row( END_EXITPROCESS, TRUE, LEFT_WINDOW, TRUE );
        ended_row( END_DESTROY, TRUE, LEFT_WINDOW, TRUE );
        ended_row( END_TERMINATE, FALSE, LEFT_WINDOW, TRUE );
        ended_row( END_TERMINATE, TRUE, LEFT_TWO, TRUE );
        ended_row( END_TERMINATE, TRUE, LEFT_TOOL_FIRST, TRUE );
        ended_row( END_DESTROY, TRUE, LEFT_TOOL_FIRST, TRUE );
        ended_row( END_TERMINATE, TRUE, LEFT_MINIMIZED, TRUE );
        ended_row( END_DESTROY, TRUE, LEFT_MINIMIZED, TRUE );
        ended_row( END_TERMINATE, TRUE, LEFT_NOTHING, TRUE );
        ended_row( END_EXITPROCESS, TRUE, LEFT_NOTHING, TRUE );
        ended_row( END_DESTROY, TRUE, LEFT_NOTHING, TRUE );
        ended_row( END_TERMINATE, FALSE, LEFT_NOTHING, TRUE );
        ended_row( END_THREAD, TRUE, LEFT_WINDOW, TRUE );
        ended_row( END_THREAD, FALSE, LEFT_WINDOW, TRUE );
        ended_row( END_TERMINATE, FALSE, LEFT_WINDOW, FALSE );
        ended_row( END_THREAD, FALSE, LEFT_WINDOW, FALSE );
        goto done;
    }
    if (rule_only)
    {
        static const enum end_action actions[] = { END_HIDE, END_DESTROY, END_TERMINATE };
        static const enum end_left lefts[] = { LEFT_WINDOW, LEFT_TOOL_FIRST, LEFT_NOACTIVATE_FIRST, LEFT_ONLY_NOACTIVATE, LEFT_MINIMIZED, LEFT_NOTHING };
        int j;

        /* the first row of a run ended differently from the same row later (run m11, m12): it is repeated below */
        ended_row( END_HIDE, FALSE, LEFT_WINDOW, TRUE );
        for (i = 0; i < 3; i++)
            for (j = 0; j < 6; j++)
                if (i == 0 || lefts[j] == LEFT_NOACTIVATE_FIRST || lefts[j] == LEFT_ONLY_NOACTIVATE) ended_row( actions[i], FALSE, lefts[j], TRUE );
        ended_row( END_HIDE, TRUE, LEFT_WINDOW, TRUE );
        ended_row( END_HIDE, TRUE, LEFT_NOTHING, TRUE );
        ended_row( END_TERMINATE, TRUE, LEFT_HUNG, TRUE );
        ended_row( END_DESTROY, TRUE, LEFT_HUNG, TRUE );
        goto done;
    }
    if (background_only) goto background;
    if (from_minimized_only) goto from_minimized;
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
from_minimized:
    for (i = 0; i < 2; i++)
    {
        from_minimized_row( SW_SHOWNORMAL, SW_SHOWMAXIMIZED, "SW_SHOWMAXIMIZED", i );
        from_minimized_row( SW_SHOWNORMAL, SW_RESTORE, "SW_RESTORE", i );
        from_minimized_row( SW_SHOWMAXIMIZED, SW_RESTORE, "SW_RESTORE", i );
    }
    if (from_minimized_only) goto done;
background:
    for (i = 0; i < 2; i++)
    {
        background_row( BG_MINIMIZE, "minimizes its active window (ShowWindow SW_MINIMIZE)", i );
        background_row( BG_HIDE, "hides its active window (ShowWindow SW_HIDE)", i );
        background_row( BG_DESTROY, "destroys its active window (DestroyWindow)", i );
        background_row( BG_DESTROY_ONLY, "destroys its only window (DestroyWindow)", i );
        background_row( BG_END_DIALOG, "ends its active dialog, which has no owner (EndDialog)", i );
    }

done:
    out( "\ndone\n" );
    if (logf) fclose( logf );
    return 0;
}
