/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Wine-only probe: forces the conditions of delegated input (DelegateInput, WINE_EXPERIMENTAL=delegatedinput) that a Notepad soak
 * meets only by chance, and prints what the delegate and the windows got. Built like the Windows App SDK's setup: an input thread
 * with a message-only delegate and a composition input sink, an island window on the main (UI) thread that shows the sink (Wine's
 * dcomp property __wine_dcomp_input_sink), a plain window of the same thread ("near") and one of another thread ("far").
 *
 *   delegated-stress-probe.exe          all scenarios (64-bit: the sink block layout is the measured 64-bit one)
 *   delegated-stress-probe.exe plain    no sink, no DelegateInput: the island's clicks stay plain Win32 (any bitness)
 *
 * Each scenario prints one line starting with "SCEN". Run on a display of its own (it moves the pointer). */
#include <windows.h>
#include <stdio.h>
#include <string.h>

#ifndef WM_POINTERUPDATE
#define WM_POINTERUPDATE 0x0245
#define WM_POINTERDOWN 0x0246
#define WM_POINTERUP 0x0247
#define WM_POINTERLEAVE 0x024a
#endif

typedef UINT_PTR (WINAPI *delegate_input_t)(DWORD_PTR, void *, void *, HWND, UINT_PTR, UINT_PTR, HANDLE);
typedef LONG (WINAPI *create_sink_t)(const void *, HANDLE *);
typedef LONG (WINAPI *close_sink_t)(HANDLE);
typedef BOOL (WINAPI *get_pointer_info_t)(UINT32, POINTER_INFO *);

static delegate_input_t pDelegateInput;
static create_sink_t pNtCreateCompositionInputSink;
static close_sink_t pNtCloseCompositionInputSink;
static get_pointer_info_t pGetPointerInfo;

struct ev { UINT msg; LONG x, y; double t; UINT32 pflags; DWORD keys; };
static struct ev evs[8192];
static volatile LONG nev;
static volatile LONG delegate_delay_ms;
static HWND delegate_hwnd, island, near_hwnd, far_hwnd;
static HANDLE sink;
static DWORD source_tid;
static HANDLE ready, done, far_ready;
static LARGE_INTEGER freq, t0;
static volatile LONG island_buttons, island_keys, island_wheel, island_dbl, near_buttons, far_buttons;
static BOOL plain;

static double now(void)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter( &c );
    return (c.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart;
}

static HANDLE create_input_sink( HWND hwnd )
{
    ULONG_PTR block[0xe8 / sizeof(ULONG_PTR)] = { 0xe8 };
    HANDLE h = NULL;
    unsigned int i;
    LONG status;

    for (i = 0; i < 4; i++)
    {
        block[1 + i * 7] = 2;
        block[2 + i * 7] = (ULONG_PTR)hwnd;
    }
    status = pNtCreateCompositionInputSink( block, &h );
    if (status) printf( "NtCreateCompositionInputSink %#lx\n", status );
    return status ? NULL : h;
}

static DWORD WINAPI delegate_thread( void *arg )
{
    MSG msg;

    delegate_hwnd = CreateWindowW( L"static", L"delegate", 0, 0, 0, 0, 0, HWND_MESSAGE, 0, 0, 0 );
    sink = create_input_sink( delegate_hwnd );
    if (!sink || pDelegateInput( source_tid, 0, 0, delegate_hwnd, 0x1000, 0, sink ) != 1)
        printf( "DelegateInput failed, error %lu\n", GetLastError() );
    SetEvent( ready );
    while (MsgWaitForMultipleObjects( 1, &done, FALSE, INFINITE, QS_ALLINPUT ) != WAIT_OBJECT_0)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
        {
            if (msg.hwnd == delegate_hwnd && msg.message >= WM_POINTERUPDATE && msg.message <= WM_POINTERLEAVE)
            {
                LONG i = nev;
                POINTER_INFO info;

                if (i < (LONG)ARRAYSIZE(evs))
                {
                    evs[i].msg = msg.message;
                    evs[i].x = (short)LOWORD( msg.lParam );
                    evs[i].y = (short)HIWORD( msg.lParam );
                    evs[i].t = now();
                    memset( &info, 0, sizeof(info) );
                    if (msg.message != WM_POINTERLEAVE && pGetPointerInfo &&
                        pGetPointerInfo( LOWORD( msg.wParam ), &info ))
                    {
                        evs[i].pflags = info.pointerFlags;
                        evs[i].keys = info.dwKeyStates;
                    }
                    else evs[i].pflags = 0xffffffff;
                    InterlockedIncrement( &nev );
                }
                if (delegate_delay_ms) Sleep( delegate_delay_ms );
                continue;
            }
            DispatchMessageW( &msg );
        }
    }
    if (sink) pNtCloseCompositionInputSink( sink );
    DestroyWindow( delegate_hwnd );
    return 0;
}

static LRESULT CALLBACK count_wndproc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    volatile LONG *buttons = hwnd == island ? &island_buttons : hwnd == near_hwnd ? &near_buttons : &far_buttons;

    if (msg >= WM_LBUTTONDOWN && msg <= WM_MBUTTONDBLCLK) InterlockedIncrement( buttons );
    if (hwnd == island)
    {
        if (msg == WM_KEYDOWN) InterlockedIncrement( &island_keys );
        if (msg == WM_MOUSEWHEEL) InterlockedIncrement( &island_wheel );
        if (msg == WM_LBUTTONDBLCLK) InterlockedIncrement( &island_dbl );
    }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

static DWORD WINAPI far_thread( void *arg )
{
    MSG msg;

    far_hwnd = CreateWindowW( L"probe", L"far", WS_POPUP | WS_VISIBLE, 100, 380, 300, 200, 0, 0, 0, 0 );
    SetEvent( far_ready );
    while (MsgWaitForMultipleObjects( 1, &done, FALSE, INFINITE, QS_ALLINPUT ) != WAIT_OBJECT_0)
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    DestroyWindow( far_hwnd );
    return 0;
}

static volatile LONG island_systimers;   /* WM_SYSTIMER (0x118) the UI thread retrieved for the island (Wine's leave timer) */

static void pump( DWORD ms )
{
    double end = now() + ms;
    MSG msg;

    do
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
        {
            if (msg.message == 0x118 && msg.hwnd == island) InterlockedIncrement( &island_systimers );
            DispatchMessageW( &msg );
        }
        Sleep( 5 );
    } while (now() < end);
}

static int count( LONG from, UINT msg )
{
    LONG i, n = 0;
    for (i = from; i < nev; i++) if (evs[i].msg == msg) n++;
    return n;
}

/* pump until the delegate has `want` messages of type msg after `from`, or the time is up */
static void pump_until( LONG from, UINT msg, int want, DWORD ms )
{
    double end = now() + ms;
    MSG m;

    while (count( from, msg ) < want && now() < end)
    {
        while (PeekMessageW( &m, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &m );
        Sleep( 2 );
    }
    pump( 100 );
}

static void abs_move( INPUT *in, int x, int y )
{
    memset( in, 0, sizeof(*in) );
    in->type = INPUT_MOUSE;
    in->mi.dx = (x * 65535 + GetSystemMetrics( SM_CXSCREEN ) / 2) / (GetSystemMetrics( SM_CXSCREEN ) - 1);
    in->mi.dy = (y * 65535 + GetSystemMetrics( SM_CYSCREEN ) / 2) / (GetSystemMetrics( SM_CYSCREEN ) - 1);
    in->mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
}

static void button( INPUT *in, DWORD flags )
{
    memset( in, 0, sizeof(*in) );
    in->type = INPUT_MOUSE;
    in->mi.dwFlags = flags;
}

static void key( INPUT *in, WORD vk, BOOL up )
{
    memset( in, 0, sizeof(*in) );
    in->type = INPUT_KEYBOARD;
    in->ki.wVk = vk;
    in->ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
}

static void move_to( int x, int y )
{
    INPUT in;
    abs_move( &in, x, y );
    SendInput( 1, &in, sizeof(in) );
    pump( 60 );
}

static void click( DWORD down, DWORD up )
{
    INPUT in[2];
    button( &in[0], down );
    button( &in[1], up );
    SendInput( 2, in, sizeof(INPUT) );
}

static void reset( void )
{
    pump( 100 );
    island_buttons = island_keys = island_wheel = island_dbl = near_buttons = far_buttons = 0;
}

/* order check: downs and ups of one button alternate, starting with a down */
static int order_errors( LONG from, int *max_gap_ms )
{
    LONG i;
    int errors = 0, pressed = 0;
    double last = -1, gap = 0;

    for (i = from; i < nev; i++)
    {
        if (evs[i].msg != WM_POINTERDOWN && evs[i].msg != WM_POINTERUP) continue;
        if (evs[i].msg == WM_POINTERDOWN) { if (pressed) errors++; pressed = 1; }
        else { if (!pressed) errors++; pressed = 0; }
        if (last >= 0 && evs[i].t - last > gap) gap = evs[i].t - last;
        last = evs[i].t;
    }
    if (max_gap_ms) *max_gap_ms = (int)gap;
    return errors;
}

static LONG first_of( LONG from, UINT msg )
{
    LONG i;
    for (i = from; i < nev; i++) if (evs[i].msg == msg) return i;
    return -1;
}

static void scen_burst( const char *name, int clicks, LONG delay )
{
    static INPUT in[4096];
    LONG from;
    double t;
    int i, gap, errs;

    move_to( 250, 200 );
    reset();
    delegate_delay_ms = delay;
    from = nev;
    for (i = 0; i < clicks; i++)
    {
        button( &in[2 * i], MOUSEEVENTF_LEFTDOWN );
        button( &in[2 * i + 1], MOUSEEVENTF_LEFTUP );
    }
    t = now();
    SendInput( 2 * clicks, in, sizeof(INPUT) );
    pump_until( from, WM_POINTERUP, clicks, 10000 );
    delegate_delay_ms = 0;
    errs = order_errors( from, &gap );
    printf( "SCEN %s: clicks %d, delegate downs %d ups %d, order errors %d, last up after %.0f ms, max gap %d ms, island buttons %ld dblclk %ld\n",
            name, clicks, count( from, WM_POINTERDOWN ), count( from, WM_POINTERUP ), errs,
            first_of( from, WM_POINTERUP ) >= 0 ? evs[nev - 1].t - t : -1.0, gap, island_buttons, island_dbl );
}

/* the UI thread does not pump (busy, or a modal loop that peeks other messages) while the user clicks */
static void scen_busy( const char *name, BOOL filtered )
{
    LONG from;
    double t, end;
    MSG msg;
    LONG d;

    move_to( 250, 200 );
    reset();
    from = nev;
    t = now();
    click( MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP );
    if (filtered)
    {
        end = now() + 1000;
        while (now() < end)
        {
            while (PeekMessageW( &msg, 0, WM_KEYFIRST, WM_KEYLAST, PM_REMOVE )) DispatchMessageW( &msg );
            while (PeekMessageW( &msg, 0, WM_TIMER, WM_TIMER, PM_REMOVE )) DispatchMessageW( &msg );
            Sleep( 5 );
        }
    }
    else Sleep( 1000 );
    d = first_of( from, WM_POINTERDOWN );
    printf( "SCEN %s: delegate had the down %s during the UI thread's 1000 ms; ",
            name, d >= 0 ? "already" : "NOT" );
    pump_until( from, WM_POINTERUP, 1, 3000 );
    d = first_of( from, WM_POINTERDOWN );
    printf( "down arrived %.0f ms after the click, ups %d, island buttons %ld\n", d >= 0 ? evs[d].t - t : -1.0,
            count( from, WM_POINTERUP ), island_buttons );
}

static void print_after( const char *what, LONG from )
{
    LONG i;
    printf( "   %s:", what );
    for (i = from; i < nev && i < from + 8; i++)
        printf( " %s(%ld,%ld f=%#x k=%#lx)", evs[i].msg == WM_POINTERDOWN ? "DOWN" : evs[i].msg == WM_POINTERUP ? "UP" :
                evs[i].msg == WM_POINTERLEAVE ? "LEAVE" : "UPD", evs[i].x, evs[i].y, evs[i].pflags, evs[i].keys );
    if (nev - from > 8) printf( " ... (%ld)", nev - from );
    printf( "\n" );
}

/* press on the island, release over another window */
static void scen_drag_out( const char *name, int x, int y, volatile LONG *other_buttons )
{
    INPUT in[3];
    LONG from, mid;

    move_to( 250, 200 );
    reset();
    from = nev;
    button( &in[0], MOUSEEVENTF_LEFTDOWN );
    abs_move( &in[1], x, y );
    button( &in[2], MOUSEEVENTF_LEFTUP );
    SendInput( 1, &in[0], sizeof(INPUT) );
    pump( 80 );
    SendInput( 1, &in[1], sizeof(INPUT) );
    pump( 80 );
    SendInput( 1, &in[2], sizeof(INPUT) );
    pump( 300 );
    printf( "SCEN %s: delegate downs %d ups %d, the other window got %ld button messages, GetAsyncKeyState(VK_LBUTTON) %#x\n",
            name, count( from, WM_POINTERDOWN ), count( from, WM_POINTERUP ), *other_buttons,
            GetAsyncKeyState( VK_LBUTTON ) & 0x8000 );
    print_after( "drag", from );
    /* back over the island without a button (hover), then a click: is the pointer still pressed for the delegate? */
    mid = nev;
    move_to( 240, 190 );
    print_after( "hover back", mid );
    mid = nev;
    click( MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP );
    pump_until( mid, WM_POINTERUP, 1, 2000 );
    print_after( "next click", mid );
}

/* press on the island, release over another thread's window and rest there: the delegate should get one leave (Windows sends
 * it), and the UI thread no more WM_SYSTIMER for the island after it (a stale delegate must not keep Wine's leave timer) */
static void scen_drag_out_rest( const char *name, int x, int y )
{
    INPUT in[3];
    LONG from, ticks;

    move_to( 250, 200 );
    reset();
    from = nev;
    button( &in[0], MOUSEEVENTF_LEFTDOWN );
    abs_move( &in[1], x, y );
    button( &in[2], MOUSEEVENTF_LEFTUP );
    SendInput( 1, &in[0], sizeof(INPUT) );
    pump( 80 );
    SendInput( 1, &in[1], sizeof(INPUT) );
    pump( 80 );
    SendInput( 1, &in[2], sizeof(INPUT) );
    pump( 600 );
    island_systimers = 0;
    pump( 600 );
    ticks = island_systimers;
    printf( "SCEN %s: delegate downs %d ups %d leaves %d (want 1), island WM_SYSTIMER in the 600 ms after %ld (want 0)\n",
            name, count( from, WM_POINTERDOWN ), count( from, WM_POINTERUP ), count( from, WM_POINTERLEAVE ), ticks );
    print_after( "drag and rest", from );
    move_to( 600, 50 );
}

static void scen_leave( const char *name, int x, int y )
{
    LONG from, mid;

    move_to( 600, 50 );   /* outside everything */
    reset();
    from = nev;
    move_to( 250, 200 );
    move_to( 260, 210 );
    mid = nev;
    move_to( x, y );
    pump( 200 );
    printf( "SCEN %s: delegate updates over the island %d, after moving out: leaves %d (want 1) updates %d\n", name,
            count( from, WM_POINTERUPDATE ) - count( mid, WM_POINTERUPDATE ), count( mid, WM_POINTERLEAVE ),
            count( mid, WM_POINTERUPDATE ) );
    mid = nev;
    move_to( 250, 200 );
    print_after( "re-enter", mid );
}

static void scen_keys( void )
{
    static INPUT in[400];
    LONG from;
    int i, gap, n = 0;

    move_to( 250, 200 );
    SetForegroundWindow( island );
    SetFocus( island );
    reset();
    from = nev;
    for (i = 0; i < 50; i++)
    {
        button( &in[n++], MOUSEEVENTF_LEFTDOWN );
        key( &in[n++], 'A', FALSE );
        key( &in[n++], 'A', TRUE );
        button( &in[n++], MOUSEEVENTF_LEFTUP );
    }
    SendInput( n, in, sizeof(INPUT) );
    pump_until( from, WM_POINTERUP, 50, 5000 );
    pump( 200 );
    printf( "SCEN keys+clicks: delegate downs %d ups %d order errors %d, island WM_KEYDOWN %ld (want 50), island buttons %ld\n",
            count( from, WM_POINTERDOWN ), count( from, WM_POINTERUP ), order_errors( from, &gap ), island_keys, island_buttons );
}

static void scen_other_buttons( void )
{
    INPUT in;
    LONG from;

    move_to( 250, 200 );
    reset();
    from = nev;
    click( MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP );
    pump_until( from, WM_POINTERUP, 1, 2000 );
    memset( &in, 0, sizeof(in) );
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_WHEEL;
    in.mi.mouseData = WHEEL_DELTA;
    SendInput( 1, &in, sizeof(in) );
    pump( 200 );
    printf( "SCEN right+wheel: delegate downs %d ups %d, island buttons %ld wheel %ld (wheel stays with the window)\n",
            count( from, WM_POINTERDOWN ), count( from, WM_POINTERUP ), island_buttons, island_wheel );
}

static void scen_plain( void )
{
    reset();
    move_to( 250, 200 );
    click( MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP );
    click( MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_RIGHTUP );
    pump( 300 );
    printf( "SCEN plain (%d-bit, no sink): island button messages %ld (want 4), near %ld\n", (int)sizeof(void *) * 8,
            island_buttons, near_buttons );
}

int main( int argc, char **argv )
{
    HMODULE user32 = GetModuleHandleW( L"user32.dll" ), win32u = LoadLibraryW( L"win32u.dll" );
    WNDCLASSW wc = {0};
    HANDLE dthread = NULL, fthread;

    setvbuf( stdout, NULL, _IONBF, 0 );
    plain = argc > 1 && !strcmp( argv[1], "plain" );
    QueryPerformanceFrequency( &freq );
    QueryPerformanceCounter( &t0 );
    pDelegateInput = (delegate_input_t)GetProcAddress( user32, "DelegateInput" );
    pGetPointerInfo = (get_pointer_info_t)GetProcAddress( user32, "GetPointerInfo" );
    if (win32u)
    {
        pNtCreateCompositionInputSink = (create_sink_t)GetProcAddress( win32u, "NtCreateCompositionInputSink" );
        pNtCloseCompositionInputSink = (close_sink_t)GetProcAddress( win32u, "NtCloseCompositionInputSink" );
    }
    printf( "WINE_EXPERIMENTAL=%s\n", getenv( "WINE_EXPERIMENTAL" ) ? getenv( "WINE_EXPERIMENTAL" ) : "(unset)" );

    wc.lpfnWndProc = count_wndproc;
    wc.lpszClassName = L"probe";
    wc.hCursor = LoadCursorW( 0, (LPCWSTR)IDC_ARROW );
    wc.style = CS_DBLCLKS;
    RegisterClassW( &wc );
    ready = CreateEventW( NULL, FALSE, FALSE, NULL );
    far_ready = CreateEventW( NULL, FALSE, FALSE, NULL );
    done = CreateEventW( NULL, TRUE, FALSE, NULL );
    source_tid = GetCurrentThreadId();

    island = CreateWindowW( L"probe", L"island", WS_POPUP | WS_VISIBLE, 100, 100, 300, 200, 0, 0, 0, 0 );
    near_hwnd = CreateWindowW( L"probe", L"near", WS_POPUP | WS_VISIBLE, 450, 100, 200, 200, 0, 0, 0, 0 );
    fthread = CreateThread( NULL, 0, far_thread, NULL, 0, NULL );
    WaitForSingleObject( far_ready, 5000 );

    if (plain)
    {
        scen_plain();
        goto out;
    }
    if (sizeof(void *) == 4)
    {
        printf( "the 32-bit sink block layout is not known; run with \"plain\"\n" );
        goto out;
    }
    if (!pDelegateInput || !pNtCreateCompositionInputSink)
    {
        printf( "DelegateInput or NtCreateCompositionInputSink missing\n" );
        goto out;
    }
    dthread = CreateThread( NULL, 0, delegate_thread, NULL, 0, NULL );
    WaitForSingleObject( ready, 5000 );
    SetPropW( island, L"__wine_dcomp_input_sink", sink );
    SetForegroundWindow( island );
    pump( 300 );

    scen_burst( "burst 100 clicks", 100, 0 );
    scen_burst( "burst 100, slow delegate 5 ms/msg", 100, 5 );
    scen_burst( "burst 1000 clicks", 1000, 0 );
    scen_busy( "UI thread busy 1 s", FALSE );
    scen_busy( "UI thread in a filtered modal loop 1 s", TRUE );
    scen_drag_out( "drag-out to a same-thread window", 550, 200, &near_buttons );
    scen_drag_out( "drag-out to another thread's window", 250, 480, &far_buttons );
    scen_drag_out( "drag-out to the bare desktop", 900, 700, &far_buttons );
    scen_drag_out_rest( "drag-out to another thread's window, rest", 250, 480 );
    scen_drag_out_rest( "drag-out to the bare desktop, rest", 900, 700 );
    scen_leave( "leave to a same-thread window", 550, 200 );
    scen_leave( "leave to another thread's window", 250, 480 );
    scen_leave( "leave to the bare desktop", 900, 700 );
    scen_keys();
    scen_other_buttons();

out:
    SetEvent( done );
    if (dthread) WaitForSingleObject( dthread, 5000 );
    WaitForSingleObject( fthread, 5000 );
    printf( "PROBEDONE\n" );
    return 0;
}
