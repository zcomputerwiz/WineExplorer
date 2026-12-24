/*
 * Windows while a program has changed the display mode for itself
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * temporary-mode-probe.exe LOG ROW...: other processes change the mode with CDS_FULLSCREEN ("the game") or without it, and this
 * one looks at its windows: one maximized, one over the monitor, one with a normal size on each monitor.
 *   kill    the game is killed: the mode, the work area and the windows are as before, and were left alone in between
 *   twice   the game changes the mode twice, then goes back
 *   during  windows made, moved and maximized while the game runs keep what they got; a maximized one fills the first mode's work area
 *   native  the game goes back by setting the first mode with the flag; an ordinary change afterwards moves the windows
 *   other   another program changes the same monitor's mode without the flag: windows follow; the game's end changes nothing then
 *   hidden  a maximized window is hidden before the game and shown again while it runs: as before in the end; the same with an
 *           ordinary change. On the second monitor if there is one: on the first, the taskbar sets a new work area each time, which
 *           puts a wrong size right again
 *   split   two monitors: an ordinary change of the second one, and back, while the game has the first
 *   splitkill  the same, and the game is killed while the second one is changed
 *   unplug  the game has the second monitor, which goes away ("READY unplug" in the log, then "READY plug"); it comes back, and
 *           another game on the first one is killed: both modes are as before (checks named "replug", BINT-88)
 * AWARE=1 in the environment: SetProcessDPIAware first. DPI: the system's, if not 96; a maximized window's frame may be a pixel off by
 * rounding then.
 * Each check is a line PASS or FAIL, the last line is RESULT and the number of failures.
 * Build: x86_64-w64-mingw32-gcc -mwindows -o temporary-mode-probe.exe temporary-mode-probe.c
 */
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAXIMIZED, COVER, NORMAL, KINDS };
static const char *kind_names[KINDS] = { "maximized", "over the monitor", "normal" };
static struct { char name[32]; RECT monitor, work; HWND hwnd[KINDS]; RECT rect[KINDS]; } mons[2];
static int mon_count, failures, rounding;
static const char *row = "";
static FILE *out;

static void say( const char *format, ... )
{
    va_list args;
    va_start( args, format );
    vfprintf( out, format, args );
    va_end( args );
    fputc( '\n', out );
    fflush( out );
}

static const char *str( const RECT *r )
{
    static char buffer[8][64];
    static int i;
    i = (i + 1) % 8;
    sprintf( buffer[i], "%ld,%ld-%ld,%ld", r->left, r->top, r->right, r->bottom );
    return buffer[i];
}

static BOOL check( BOOL ok, const char *format, ... )
{
    char text[400];
    va_list args;
    va_start( args, format );
    vsnprintf( text, sizeof(text), format, args );
    va_end( args );
    if (!ok) failures++;
    say( "%s %s: %s", ok ? "PASS" : "FAIL", row, text );
    return ok;
}

static void pump( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    while ((int)(end - GetTickCount()) > 0)
    {
        while (PeekMessageA( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 50, QS_ALLINPUT );
    }
}

static BOOL CALLBACK add_monitor( HMONITOR monitor, HDC hdc, RECT *rect, LPARAM lp )
{
    MONITORINFOEXA info;
    int i;
    info.cbSize = sizeof(info);
    GetMonitorInfoA( monitor, (MONITORINFO *)&info );
    i = (info.dwFlags & MONITORINFOF_PRIMARY) ? 0 : 1;
    strcpy( mons[i].name, info.szDevice );
    mons[i].monitor = info.rcMonitor;
    mons[i].work = info.rcWork;
    mon_count++;
    return TRUE;
}

static void read_monitors(void)
{
    mon_count = 0;
    EnumDisplayMonitors( 0, NULL, add_monitor, 0 );
}

static SIZE mode_of( int i )
{
    DEVMODEA mode = { .dmSize = sizeof(mode) };
    SIZE size = { 0, 0 };
    if (EnumDisplaySettingsA( mons[i].name, ENUM_CURRENT_SETTINGS, &mode ))
    {
        size.cx = mode.dmPelsWidth;
        size.cy = mode.dmPelsHeight;
    }
    return size;
}

static void check_mode( int i, SIZE want, const char *when )
{
    SIZE now = mode_of( i );
    check( now.cx == want.cx && now.cy == want.cy, "%s: mode of monitor %d is %ldx%ld, expected %ldx%ld", when, i + 1,
           now.cx, now.cy, want.cx, want.cy );
}

static HWND window( DWORD style, const RECT *r )
{
    HWND hwnd = CreateWindowA( "temporary mode", "temporary mode", style, r->left, r->top, r->right - r->left, r->bottom - r->top,
                               0, 0, GetModuleHandleA( NULL ), NULL );
    ShowWindow( hwnd, SW_SHOWNA );
    return hwnd;
}

static void make_windows(void)
{
    int i, k;
    read_monitors();
    for (i = 0; i < mon_count; i++)
    {
        RECT r = mons[i].work, n;
        SetRect( &n, r.left + 40, r.top + 40, r.left + 340, r.top + 240 );
        mons[i].hwnd[MAXIMIZED] = window( WS_OVERLAPPEDWINDOW, &n );
        ShowWindow( mons[i].hwnd[MAXIMIZED], SW_MAXIMIZE );
        mons[i].hwnd[COVER] = window( WS_POPUP, &mons[i].monitor );
        SetRect( &n, r.right - 320, r.bottom - 240, r.right - 20, r.bottom - 20 );
        mons[i].hwnd[NORMAL] = window( WS_OVERLAPPEDWINDOW, &n );
    }
    pump( 1500 );
    for (i = 0; i < mon_count; i++) for (k = 0; k < KINDS; k++) GetWindowRect( mons[i].hwnd[k], &mons[i].rect[k] );
}

static void destroy_windows(void)
{
    int i, k;
    for (i = 0; i < 2; i++) for (k = 0; k < KINDS; k++) { DestroyWindow( mons[i].hwnd[k] ); mons[i].hwnd[k] = 0; }
    pump( 300 );
}

static void check_kept( int i, const char *when )
{
    RECT r;
    int k;
    for (k = 0; k < KINDS; k++)
    {
        GetWindowRect( mons[i].hwnd[k], &r );
        check( EqualRect( &r, &mons[i].rect[k] ), "%s: %s, monitor %d, %s, before %s", when, kind_names[k], i + 1, str( &r ),
               str( &mons[i].rect[k] ));
    }
}

/* the windows have followed an ordinary change of their monitor */
static void check_followed( int i, const char *when )
{
    MONITORINFOEXA info;
    RECT r, common;
    HMONITOR monitor;

    info.cbSize = sizeof(info);
    GetWindowRect( mons[i].hwnd[COVER], &r );
    monitor = MonitorFromRect( &r, MONITOR_DEFAULTTONEAREST );
    GetMonitorInfoA( monitor, (MONITORINFO *)&info );
    check( !strcmp( info.szDevice, mons[i].name ) && EqualRect( &r, &info.rcMonitor ), "%s: over the monitor, monitor %d, %s, it is %s",
           when, i + 1, str( &r ), str( &info.rcMonitor ));
    GetWindowRect( mons[i].hwnd[MAXIMIZED], &r );
    common = info.rcWork;  /* with its frame outside, the same on each side */
    InflateRect( &common, common.left - r.left, common.left - r.left );
    check( abs( common.left - r.left ) <= rounding && abs( common.top - r.top ) <= rounding && abs( common.right - r.right ) <= rounding &&
           abs( common.bottom - r.bottom ) <= rounding, "%s: maximized, monitor %d, %s, work area %s", when, i + 1, str( &r ), str( &info.rcWork ));
    GetWindowRect( mons[i].hwnd[NORMAL], &r );
    check( IntersectRect( &common, &r, &info.rcWork ), "%s: normal, monitor %d, %s can be reached", when, i + 1, str( &r ));
}

struct child { HANDLE process, step, done; };

/* a process that sets the modes one after another, one at each step, and at the last step goes back and ends */
static struct child start( int i, const char *modes, const char *flag )
{
    static int id;
    char self[MAX_PATH], line[2 * MAX_PATH], name[64];
    STARTUPINFOA si = { .cb = sizeof(si) };
    PROCESS_INFORMATION pi;
    struct child c;

    sprintf( name, "tm-%lu-%d", GetCurrentProcessId(), ++id );
    sprintf( line, "%s-step", name );
    c.step = CreateEventA( NULL, FALSE, FALSE, line );
    sprintf( line, "%s-done", name );
    c.done = CreateEventA( NULL, FALSE, FALSE, line );
    GetModuleFileNameA( NULL, self, sizeof(self) );
    sprintf( line, "\"%s\" child %s %s %s %s", self, name, mons[i].name, flag, modes );
    if (!CreateProcessA( NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) say( "no process, error %lu", GetLastError() );
    CloseHandle( pi.hThread );
    c.process = pi.hProcess;
    return c;
}

static void step( struct child *c )
{
    DWORD end = GetTickCount() + 20000;
    SetEvent( c->step );
    while (WaitForSingleObject( c->done, 0 ) && (int)(end - GetTickCount()) > 0) pump( 50 ); /* the change waits for our windows */
    if ((int)(end - GetTickCount()) <= 0) say( "a step took more than 20 seconds" );
    pump( 2500 );
}

static void end( struct child *c, BOOL kill )
{
    if (kill) TerminateProcess( c->process, 1 );
    WaitForSingleObject( c->process, 10000 );
    CloseHandle( c->process );
    CloseHandle( c->step );
    CloseHandle( c->done );
    pump( 3000 );
}

/* child NAME DEVICE FLAG MODE...; FLAG "fullscreen" or "plain"; MODE WxH, "back" or "stay" (ends and leaves the mode) */
static int child( int argc, char **argv )
{
    char name[80];
    HANDLE step_event, done;
    DWORD flags = strcmp( argv[4], "fullscreen" ) ? 0 : CDS_FULLSCREEN;
    int i;

    sprintf( name, "%s-step", argv[2] );
    step_event = OpenEventA( SYNCHRONIZE, FALSE, name );
    sprintf( name, "%s-done", argv[2] );
    done = OpenEventA( EVENT_MODIFY_STATE, FALSE, name );
    for (i = 5; i < argc; i++)
    {
        DEVMODEA mode = { .dmSize = sizeof(mode) };
        if (WaitForSingleObject( step_event, 120000 )) return 1;
        if (!strcmp( argv[i], "back" )) ChangeDisplaySettingsExA( argv[3], NULL, 0, 0, NULL );
        else if (strcmp( argv[i], "stay" ))
        {
            sscanf( argv[i], "%lux%lu", &mode.dmPelsWidth, &mode.dmPelsHeight );
            mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
            ChangeDisplaySettingsExA( argv[3], &mode, 0, flags, NULL );
        }
        SetEvent( done );
    }
    return 0;
}

static BOOL has( int argc, char **argv, const char *name )
{
    int i;
    for (i = 2; i < argc; i++) if (!strcmp( argv[i], name ))
    {
        row = name;
        make_windows();
        say( "ROW %s: %d monitors, %s, work area %s", name, mon_count, str( &mons[0].monitor ), str( &mons[0].work ));
        return TRUE;
    }
    return FALSE;
}

static void check_before( SIZE first, SIZE second, const char *when )
{
    RECT work = mons[0].work;
    int i, count = mon_count;
    check_mode( 0, first, when );
    if (count > 1) check_mode( 1, second, when );
    for (i = 0; i < count; i++) check_kept( i, when );
    read_monitors();
    check( EqualRect( &work, &mons[0].work ), "%s: work area %s, before %s", when, str( &mons[0].work ), str( &work ));
    destroy_windows();
}

int main( int argc, char **argv )
{
    WNDCLASSA cls = { .lpfnWndProc = DefWindowProcA, .hInstance = GetModuleHandleA( NULL ), .lpszClassName = "temporary mode",
                      .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1) };
    SIZE first, second = { 0, 0 }, m1024 = { 1024, 768 }, m800 = { 800, 600 };
    struct child game, other;
    char native[32], value[4];
    int i;

    if (argc > 5 && !strcmp( argv[1], "child" )) return child( argc, argv );
    if (argc < 3 || !(out = fopen( argv[1], "w" ))) return 2;
    if (GetEnvironmentVariableA( "AWARE", value, sizeof(value) )) SetProcessDPIAware();
    rounding = GetEnvironmentVariableA( "DPI", value, sizeof(value) ) && strcmp( value, "96" );
    RegisterClassA( &cls );
    read_monitors();
    first = mode_of( 0 );
    if (mon_count > 1) second = mode_of( 1 );
    sprintf( native, "%ldx%ld", first.cx, first.cy );

    if (has( argc, argv, "kill" ))
    {
        game = start( 0, "1024x768 back", "fullscreen" );
        step( &game );
        check_mode( 0, m1024, "game" );
        for (i = 0; i < mon_count; i++) if (!i || mon_count == 1) check_kept( i, "game" );
        end( &game, TRUE );
        check_before( first, second, "killed" );
    }
    if (has( argc, argv, "twice" ))
    {
        game = start( 0, "1024x768 800x600 back", "fullscreen" );
        step( &game );
        step( &game );
        check_mode( 0, m800, "second mode" );
        check_kept( 0, "second mode" );
        step( &game );
        end( &game, FALSE );
        check_before( first, second, "back" );
    }
    if (has( argc, argv, "during" ))
    {
        RECT n = { 100, 100, 500, 400 }, r, moved = { 50, 50, 350, 250 };
        HWND made, made_max, normal = mons[0].hwnd[NORMAL];
        game = start( 0, "1024x768 back", "fullscreen" );
        step( &game );
        made = window( WS_OVERLAPPEDWINDOW, &n );
        made_max = window( WS_OVERLAPPEDWINDOW, &n );
        ShowWindow( made_max, SW_MAXIMIZE );
        MoveWindow( normal, moved.left, moved.top, moved.right - moved.left, moved.bottom - moved.top, TRUE );
        pump( 1000 );
        step( &game );
        end( &game, FALSE );
        GetWindowRect( made, &r );
        check( EqualRect( &r, &n ), "made during the game %s, expected %s", str( &r ), str( &n ));
        GetWindowRect( normal, &r );
        check( EqualRect( &r, &moved ), "moved during the game %s, expected %s", str( &r ), str( &moved ));
        GetWindowRect( made_max, &r );
        check( EqualRect( &r, &mons[0].rect[MAXIMIZED] ), "maximized during the game %s, expected %s", str( &r ),
               str( &mons[0].rect[MAXIMIZED] ));
        DestroyWindow( made );
        DestroyWindow( made_max );
        mons[0].rect[NORMAL] = moved;
        check_before( first, second, "back" );
    }
    if (has( argc, argv, "native" ))
    {
        char modes[64];
        sprintf( modes, "1024x768 %s stay", native );
        game = start( 0, modes, "fullscreen" );
        step( &game );
        check_kept( 0, "game" );
        step( &game );
        check_mode( 0, first, "back with the flag" );
        check_kept( 0, "back with the flag" );
        other = start( 0, "1024x768 back", "plain" );
        step( &other );
        check_followed( 0, "ordinary change" );
        step( &other );
        end( &other, FALSE );
        step( &game );
        end( &game, FALSE );
        SetWindowPos( mons[0].hwnd[NORMAL], 0, mons[0].rect[NORMAL].left, mons[0].rect[NORMAL].top, 0, 0,
                      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );  /* an ordinary change does not put it back */
        check_before( first, second, "back" );
    }
    if (has( argc, argv, "other" ))
    {
        game = start( 0, "1024x768 stay", "fullscreen" );
        step( &game );
        check_kept( 0, "game" );
        other = start( 0, "800x600 back", "plain" );
        step( &other );
        check_mode( 0, m800, "other program" );
        check_followed( 0, "other program" );
        end( &game, TRUE );
        check_mode( 0, m800, "game killed" );
        check_followed( 0, "game killed" );
        step( &other );
        end( &other, FALSE );
        SetWindowPos( mons[0].hwnd[NORMAL], 0, mons[0].rect[NORMAL].left, mons[0].rect[NORMAL].top, 0, 0,
                      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
        check_before( first, second, "back" );
    }
    if (has( argc, argv, "hidden" ))
    {
        int last = mon_count - 1;
        HWND hwnd = mons[last].hwnd[MAXIMIZED];
        ShowWindow( hwnd, SW_HIDE );
        pump( 500 );
        game = start( last, "800x600 back", "fullscreen" );
        step( &game );
        ShowWindow( hwnd, SW_SHOWNA );
        pump( 1000 );
        check_kept( last, "shown during the game" );
        step( &game );
        end( &game, FALSE );
        for (i = 0; i < mon_count; i++) check_kept( i, "back" );

        ShowWindow( hwnd, SW_HIDE );
        pump( 500 );
        other = start( last, "800x600 back", "plain" );
        step( &other );
        ShowWindow( hwnd, SW_SHOWNA );
        pump( 1000 );
        step( &other );
        end( &other, FALSE );
        SetWindowPos( mons[last].hwnd[NORMAL], 0, mons[last].rect[NORMAL].left, mons[last].rect[NORMAL].top, 0, 0,
                      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
        check_before( first, second, "ordinary change and back" );
    }
    if (has( argc, argv, "split" ))
    {
        game = start( 0, "1024x768 back", "fullscreen" );
        step( &game );
        check_kept( 0, "game" );
        check_followed( 1, "game" );  /* its monitor moves to the first one's new edge */
        other = start( 1, "800x600 back", "plain" );
        step( &other );
        check_mode( 1, m800, "second changed" );
        check_mode( 0, m1024, "second changed" );
        check_kept( 0, "second changed" );
        check_followed( 1, "second changed" );
        step( &other );
        end( &other, FALSE );
        check_kept( 0, "second back" );
        check_followed( 1, "second back" );
        step( &game );
        end( &game, FALSE );
        SetWindowPos( mons[1].hwnd[NORMAL], 0, mons[1].rect[NORMAL].left, mons[1].rect[NORMAL].top, 0, 0,
                      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
        check_before( first, second, "back" );
    }
    if (has( argc, argv, "splitkill" ))
    {
        game = start( 0, "1024x768 back", "fullscreen" );
        step( &game );
        other = start( 1, "800x600 back", "plain" );
        step( &other );
        end( &game, TRUE );
        check_mode( 0, first, "game killed" );
        check_kept( 0, "game killed" );
        step( &other );
        end( &other, FALSE );
        SetWindowPos( mons[1].hwnd[NORMAL], 0, mons[1].rect[NORMAL].left, mons[1].rect[NORMAL].top, 0, 0,
                      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
        check_before( first, second, "back" );
    }
    if (has( argc, argv, "unplug" ))
    {
        RECT r, common;
        int k;
        game = start( 1, "800x600 back", "fullscreen" );
        step( &game );
        check_kept( 1, "game" );
        say( "READY unplug" );
        for (i = 0; i < 200 && GetSystemMetrics( SM_CMONITORS ) > 1; i++) pump( 100 );
        pump( 2500 );
        check( GetSystemMetrics( SM_CMONITORS ) == 1, "one monitor is left" );
        for (k = 0; k < KINDS; k++)
        {
            GetWindowRect( mons[1].hwnd[k], &r );
            check( IntersectRect( &common, &r, &mons[0].work ), "unplugged: %s, monitor 2, %s is on the first", kind_names[k], str( &r ));
        }
        check_kept( 0, "unplugged" );
        end( &game, TRUE );
        say( "READY plug" );
        for (i = 0; i < 200 && GetSystemMetrics( SM_CMONITORS ) < 2; i++) pump( 100 );
        pump( 2500 );
        check_kept( 0, "plugged in again" );
        destroy_windows();
        row = "replug";
        make_windows();
        if (check( mon_count == 2, "%d monitors", mon_count ))
        {
            second = mode_of( 1 );
            game = start( 0, "1024x768 back", "fullscreen" );
            step( &game );
            check_mode( 0, m1024, "game" );
            check_kept( 0, "game" );
            end( &game, TRUE );
            check_before( first, second, "killed" );
        }
    }
    say( "RESULT %d", failures );
    return failures != 0;
}
