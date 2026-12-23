/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * BINT-26 follow-up (bint31): two windows on one thread, for the taskbar's thread rule (Windows 10 19045 keeps the taskbar lowered
 * while a window of the full-screen window's own thread is in front). Window "fs-twowin full" is a WS_POPUP over the whole
 * primary monitor, "fs-twowin second" a captioned window on the same thread. Commands are files in the directory named by
 * argv[1], each removed when taken: "second" gives the second window the foreground, "full" the full-screen one, "raise" sends it to the bottom and back to the top of the z-order (a restack as games do: HWND_TOP alone is no change to Wine when the window is on top), "caption" gives the full-screen window a caption in place (SetWindowLong + SWP_FRAMECHANGED, same rectangle), "shrink" makes
 * the full-screen window small (a caption-less 300x200 window), "fit" gives it the size its monitor has now, "othermon" moves it
 * over the whole of another monitor, "low" sets the display mode 800x600 and "high" the usual one again (no window is changed), "kill" destroys it, "give" gives the ordinary
 * window of the other program (started with "other") the foreground, "quit" ends the program.
 * Prints the thread of its console window (if any) next to its own thread. Build:
 *   x86_64-w64-mingw32-gcc -municode -mwindows -O2 -o fs-twowin.exe scripts/fs-twowin.c -luser32 -lgdi32 -lkernel32 */
#include <windows.h>
#include <stdio.h>

static unsigned int keys[32], keycount;   /* "keystats" writes them: msg<<16|vk, in order */
static unsigned int activations;   /* WM_ACTIVATE (active) received, by any window of the program: "stats" writes it to dir/stats */

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_ACTIVATE && LOWORD( wp ) != WA_INACTIVE) activations++;
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYUP) keys[keycount++ % 32] = (msg << 16) | (wp & 0xffff);
    if (msg == WM_CLOSE) { DestroyWindow( hwnd ); return 0; }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

/* BINT-37 table: covers. "cover-KIND" shows a window of that kind, "uncover" destroys the last one. Kinds: full (a monitor-sized
 * caption-less popup), tool (the same with WS_EX_TOOLWINDOW), small (a 300x200 topmost popup), owned (monitor-sized, owned by
 * the full-screen window), thread (monitor-sized, made by another thread of this process), overlay (monitor-sized, layered,
 * alpha 0), full2 (a second monitor-sized popup of this thread). Nothing takes the foreground: SWP_NOACTIVATE. */
static HWND cover;
static DWORD WINAPI cover_thread( void *arg )
{
    MSG msg;
    int cx = GetSystemMetrics( SM_CXSCREEN ), cy = GetSystemMetrics( SM_CYSCREEN );
    HWND w = CreateWindowExW( 0, L"fs_twowin", L"fs-twowin cover", WS_POPUP, 0, 0, cx, cy, NULL, NULL, GetModuleHandleW( NULL ), NULL );
    SetWindowPos( w, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW );
    cover = w;
    while (GetMessageW( &msg, NULL, 0, 0 ) > 0) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
    return 0;
}
static void make_cover( const WCHAR *kind, HWND full )
{
    int cx = GetSystemMetrics( SM_CXSCREEN ), cy = GetSystemMetrics( SM_CYSCREEN );
    HINSTANCE inst = GetModuleHandleW( NULL );
    DWORD ex = 0, style = WS_POPUP;
    HWND owner = NULL, after = HWND_TOP;
    int w = cx, h = cy;
    if (!wcscmp( kind, L"thread" )) { CloseHandle( CreateThread( NULL, 0, cover_thread, NULL, 0, NULL )); return; }
    if (!wcscmp( kind, L"tool" )) ex = WS_EX_TOOLWINDOW;
    if (!wcscmp( kind, L"small" )) { ex = WS_EX_TOPMOST; after = HWND_TOPMOST; w = 300; h = 200; }
    if (!wcscmp( kind, L"owned" )) owner = full;
    if (!wcscmp( kind, L"overlay" )) ex = WS_EX_LAYERED | WS_EX_TRANSPARENT;
    cover = CreateWindowExW( ex, L"fs_twowin", L"fs-twowin cover", style, 0, 0, w, h, owner, NULL, inst, NULL );
    if (!wcscmp( kind, L"overlay" )) SetLayeredWindowAttributes( cover, 0, 0, LWA_ALPHA );
    SetWindowPos( cover, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW );
}

static BOOL CALLBACK other_monitor( HMONITOR monitor, HDC hdc, RECT *rect, LPARAM lp )
{
    HMONITOR *found = (HMONITOR *)lp;
    if (monitor == *found) return TRUE;
    *found = monitor;
    return FALSE;
}
static void cover_monitor( HWND hwnd, BOOL other )
{
    HMONITOR monitor = MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST );
    MONITORINFO info = { sizeof(info) };
    if (other) EnumDisplayMonitors( NULL, NULL, other_monitor, (LPARAM)&monitor );
    GetMonitorInfoW( monitor, &info );
    SetWindowPos( hwnd, NULL, info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
                  info.rcMonitor.bottom - info.rcMonitor.top, SWP_NOZORDER | SWP_NOACTIVATE );
}

static BOOL take( const WCHAR *dir, const WCHAR *name )
{
    WCHAR path[MAX_PATH];
    swprintf( path, MAX_PATH, L"%ls/%ls", dir, name );
    return DeleteFileW( path );
}

int wmain( int argc, WCHAR **argv )
{
    WNDCLASSW wc = { 0 };
    HWND full, second, console = GetConsoleWindow();
    int cx = GetSystemMetrics( SM_CXSCREEN ), cy = GetSystemMetrics( SM_CYSCREEN );
    DWORD tid = GetCurrentThreadId();
    const WCHAR *dir = argc > 1 ? argv[1] : L".";
    /* argv[2] "other": the program of the other-program rounds: no full-screen window (a 1x1 hidden one), titles "fs-other ...",
     * the second window at 600,300; its command "topmost" makes the second window topmost without activating it */
    BOOL other = argc > 2 && !wcscmp( argv[2], L"other" );
    BOOL alive = TRUE;
    MSG msg;

    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW( NULL );
    wc.lpszClassName = L"fs_twowin";
    wc.hbrBackground = (HBRUSH)GetStockObject( BLACK_BRUSH );
    RegisterClassW( &wc );
    full = CreateWindowW( L"fs_twowin", other ? L"fs-other full" : L"fs-twowin full", other ? WS_POPUP : WS_POPUP | WS_VISIBLE, 0, 0,
                          other ? 1 : cx, other ? 1 : cy, NULL, NULL, wc.hInstance, NULL );
    second = CreateWindowW( L"fs_twowin", other ? L"fs-other second" : L"fs-twowin second", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            other ? 600 : 100, other ? 300 : 100, 400, 300, NULL, NULL, wc.hInstance, NULL );
    if (!other) SetForegroundWindow( full );
    {
        WCHAR path[MAX_PATH];
        FILE *f;
        swprintf( path, MAX_PATH, L"%ls/info", dir );
        if ((f = _wfopen( path, L"w" )))
        {
            fprintf( f, "thread %lu console-window %p console-thread %lu\n", tid, console,
                     console ? GetWindowThreadProcessId( console, NULL ) : 0 );
            fclose( f );
        }
    }
    while (alive)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) { TranslateMessage( &msg ); DispatchMessageW( &msg ); }
        {
            static const WCHAR *kinds[] = { L"full", L"tool", L"small", L"owned", L"thread", L"overlay", L"full2" };
            WCHAR name[32];
            unsigned int i;
            for (i = 0; i < ARRAYSIZE(kinds); i++)
            {
                swprintf( name, 32, L"cover-%ls", kinds[i] );
                if (take( dir, name )) make_cover( kinds[i], full );
            }
            if (take( dir, L"uncover" ) && cover) { PostMessageW( cover, WM_CLOSE, 0, 0 ); SendMessageW( cover, WM_CLOSE, 0, 0 ); cover = NULL; }
        }
        /* the program in front may always give it away; the other one asking for it itself is refused */
        if (take( dir, L"give" )) SetForegroundWindow( FindWindowW( L"fs_twowin", L"fs-other second" ) );
        if (take( dir, L"solo" )) ShowWindow( second, SW_HIDE );   /* one visible top-level window left: Alt+Tab has two entries in all */
        if (take( dir, L"second" )) SetForegroundWindow( second );
        if (take( dir, L"full" )) SetForegroundWindow( full );
        /* a full-screen caption-less tool popup (the other program's window): otool shows and activates it in one call (probe a18,
         * 47a/b), otoolna shows it without the foreground and otoolfg then takes the foreground (47c) */
        if (take( dir, L"otool" ))
        {
            SetWindowLongW( full, GWL_EXSTYLE, WS_EX_TOOLWINDOW );
            SetWindowPos( full, HWND_TOP, 0, 0, cx, cy, SWP_SHOWWINDOW | SWP_FRAMECHANGED );
        }
        if (take( dir, L"otoolna" ))
        {
            SetWindowLongW( full, GWL_EXSTYLE, WS_EX_TOOLWINDOW );
            SetWindowPos( full, HWND_TOP, 0, 0, cx, cy, SWP_SHOWWINDOW | SWP_FRAMECHANGED | SWP_NOACTIVATE );
        }
        if (take( dir, L"otoolfg" )) SetForegroundWindow( full );
        if (take( dir, L"palette" ))   /* an owned tool palette of the full-screen window takes the foreground (probe a22, 51b) */
        {
            HWND pal = CreateWindowExW( WS_EX_TOOLWINDOW, L"fs_twowin", L"fs-palette", WS_POPUP | WS_CAPTION, 200, 200, 200, 150, full, NULL,
                                        GetModuleHandleW( NULL ), NULL );
            ShowWindow( pal, SW_SHOWNA );
            SetForegroundWindow( pal );
        }
        if (take( dir, L"keystats" ))
        {
            WCHAR path[MAX_PATH];
            FILE *f;
            unsigned int i;
            swprintf( path, MAX_PATH, L"%ls/keystats", dir );
            if ((f = _wfopen( path, L"w" )))
            {
                for (i = 0; i < keycount && i < 32; i++) fprintf( f, "%x:%x ", keys[i] >> 16, keys[i] & 0xffff );
                fprintf( f, "\n" ); fclose( f );
            }
        }
        if (take( dir, L"stats" ))
        {
            WCHAR path[MAX_PATH];
            FILE *f;
            swprintf( path, MAX_PATH, L"%ls/stats", dir );
            if ((f = _wfopen( path, L"w" ))) { fprintf( f, "%u\n", activations ); fclose( f ); }
        }
        if (take( dir, L"ogame" ))   /* a game: hidden monitor-sized popup, takes the foreground while hidden, then is shown */
        {
            SetWindowPos( full, HWND_TOP, 0, 0, cx, cy, SWP_NOACTIVATE );
            SetForegroundWindow( full );
            ShowWindow( full, SW_SHOW );
        }
        if (take( dir, L"ofull" ))   /* the other program's window covers the monitor, shown without the foreground */
            SetWindowPos( full, HWND_TOP, 0, 0, cx, cy, SWP_NOACTIVATE | SWP_SHOWWINDOW );
        if (take( dir, L"hide" )) ShowWindow( second, SW_HIDE );   /* the foreground passes to the next window */
        if (take( dir, L"showtop" ))   /* topmost and shown without the foreground */
        {
            SetWindowPos( second, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW );
        }
        if (take( dir, L"topmost" )) SetWindowPos( second, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
        if (take( dir, L"raise" ))
        {
            SetWindowPos( full, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
            Sleep( 300 );
            SetWindowPos( full, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE );
        }
        if (take( dir, L"caption" ))
        {
            SetWindowLongW( full, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE );
            SetWindowPos( full, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );
        }
        if (take( dir, L"move" )) SetWindowPos( second, NULL, 150, 150, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE );   /* a pure move */
        if (take( dir, L"shrink" )) SetWindowPos( full, NULL, 200, 200, 300, 200, SWP_NOZORDER );
        if (take( dir, L"fit" )) cover_monitor( full, FALSE );
        if (take( dir, L"low" ))
        {
            DEVMODEW mode = { .dmSize = sizeof(mode), .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT, .dmPelsWidth = 800, .dmPelsHeight = 600 };
            ChangeDisplaySettingsW( &mode, CDS_FULLSCREEN );
        }
        if (take( dir, L"high" )) ChangeDisplaySettingsW( NULL, 0 );
        if (take( dir, L"othermon" )) cover_monitor( full, TRUE );
        if (take( dir, L"kill" )) DestroyWindow( full );
        if (take( dir, L"quit" )) alive = FALSE;
        Sleep( 50 );
    }
    return 0;
}
