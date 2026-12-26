/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The Wine server and a list of monitors that is wrong (Wine server/winstation.c, set_winstation_monitors):
 *   - a list with a broken length, too many monitors, or an active monitor without a DPI or a scale is refused
 *     (STATUS_INVALID_PARAMETER), and the list from before stays;
 *   - an active monitor may be empty (a source that is attached for a moment without a mode), and the mouse may move then.
 * Usage: monitor-list-probe.exe [old]. "old" sends only what ended a server from before the check: run it alone.
 * Prints "ok ..." / "FAIL ..." lines and "monitor-list=PASS" or "=FAIL". Lab only, in a prefix of its own: it speaks the server
 * protocol directly, so the request number and the request header's size come from the build (-DREQ_SET_MONITORS=N -DREQ_PAD=N,
 * see scripts/lab/monitor-list-check.sh), and it leaves the prefix's desktop with a list of its own.
 */
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef REQ_SET_MONITORS
#error "build with -DREQ_SET_MONITORS=<the request's number in include/wine/server_protocol.h>"
#endif
#ifndef REQ_PAD
#define REQ_PAD 22
#endif

/* the server protocol's layout (include/wine/server.h, server_protocol.h) */
struct monitor_info
{
    RECT raw, virt;
    unsigned int flags, dpi;
    int scale_num, scale_den;
};
#define FLAG_PRIMARY  1
#define FLAG_INACTIVE 4

struct server_request_info
{
    union
    {
        int pad[REQ_PAD];
        struct { int req; unsigned int request_size, reply_size; int increment; } req;
        struct { unsigned int error, reply_size; unsigned __int64 serial; } reply;
    } u;
    unsigned int data_count;
    void *reply_data;
    struct { const void *ptr; unsigned int size; } data[5];
};

static unsigned int (CDECL *server_call)( void * );
static int failures;

static void check( int cond, const char *what, unsigned int got )
{
    printf( "%s %s (%#x)\n", cond ? "ok" : "FAIL", what, got );
    if (!cond) failures++;
    fflush( stdout );
}

static unsigned int send_list( const void *list, unsigned int size, int increment, unsigned __int64 *serial )
{
    struct server_request_info info;
    unsigned int status;

    memset( &info, 0, sizeof(info) );
    info.u.req.req = REQ_SET_MONITORS;
    info.u.req.request_size = size;
    info.u.req.increment = increment;
    info.data_count = 1;
    info.data[0].ptr = list;
    info.data[0].size = size;
    status = server_call( &info );
    if (serial) *serial = info.u.reply.serial;
    return status;
}

static struct monitor_info good_monitor(void)
{
    struct monitor_info m = {{0, 0, 1024, 768}, {0, 0, 1024, 768}, FLAG_PRIMARY, 96, 96, 1};
    return m;
}

/* the server answers and a window can be found under the mouse */
static BOOL server_lives(void)
{
    POINT pos;
    HWND hwnd = CreateWindowA( "static", "probe", WS_POPUP | WS_VISIBLE, 10, 10, 200, 200, 0, 0, 0, NULL );
    BOOL ret = hwnd && GetCursorPos( &pos ) && IsWindow( hwnd );
    if (hwnd) DestroyWindow( hwnd );
    return ret;
}

static void move_mouse(void)
{
    MSG msg;
    int i;

    for (i = 0; i < 4; i++) mouse_event( MOUSEEVENTF_MOVE, i & 1 ? 7 : -5, i & 2 ? 7 : -5, 0, 0 );
    while (PeekMessageA( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
}

/* others on the desktop may send their own list again at any time: several rounds */
static void test_empty_monitor( const char *what, BOOL empty_raw, BOOL empty_virt )
{
    struct monitor_info m = good_monitor();
    HWND hwnd = CreateWindowA( "static", "probe", WS_POPUP | WS_VISIBLE, 10, 10, 200, 200, 0, 0, 0, NULL );
    unsigned int status = 0;
    int i;

    if (empty_raw) SetRect( &m.raw, 0, 0, 0, 0 );
    if (empty_virt) SetRect( &m.virt, 0, 0, 0, 0 );
    for (i = 0; i < 25 && !status; i++)
    {
        status = send_list( &m, sizeof(m), 1, NULL );
        move_mouse();
    }
    check( !status, what, status );
    DestroyWindow( hwnd );
}

int main( int argc, char **argv )
{
    struct monitor_info m, *many;
    unsigned __int64 before, after;
    HWINSTA station, old = GetProcessWindowStation();
    unsigned int status;
    char *mem;

    server_call = (void *)GetProcAddress( GetModuleHandleA( "ntdll" ), "wine_server_call" );
    if (!server_call) { printf( "no wine_server_call\n" ); return 2; }

    if (argc > 1 && !strcmp( argv[1], "old" ))
    {
        test_empty_monitor( "the mouse on a monitor without a raw size", TRUE, FALSE );
        check( server_lives(), "the server still answers", GetLastError() );
        printf( "monitor-list=%s\n", failures ? "FAIL" : "PASS" );
        return failures != 0;
    }

    /* a station of its own, where nobody else sends a list */
    station = CreateWindowStationA( NULL, 0, WINSTA_ALL_ACCESS, NULL );
    check( station != 0 && SetProcessWindowStation( station ), "a window station of its own", GetLastError() );

    m = good_monitor();
    status = send_list( &m, sizeof(m), 0, &before );
    check( !status, "a good list", status );
    status = send_list( &m, sizeof(m), 0, &after );
    check( !status && after == before, "the same list again changes nothing", status );

    mem = calloc( 1, 2 * sizeof(m) );
    memcpy( mem, &m, sizeof(m) );
    status = send_list( mem, sizeof(m) + 20, 0, NULL );
    check( status == STATUS_INVALID_PARAMETER, "a list with a broken length", status );
    status = send_list( mem, sizeof(m) - 4, 0, NULL );
    check( status == STATUS_INVALID_PARAMETER, "a list shorter than one monitor", status );
    free( mem );

    status = send_list( &m, 0, 0, NULL );
    check( status == STATUS_INVALID_PARAMETER, "an empty list", status );

    m = good_monitor(); m.dpi = 0;
    status = send_list( &m, sizeof(m), 0, NULL );
    check( status == STATUS_INVALID_PARAMETER, "an active monitor without a DPI", status );
    m = good_monitor(); m.scale_den = 0;
    status = send_list( &m, sizeof(m), 0, NULL );
    check( status == STATUS_INVALID_PARAMETER, "an active monitor with a scale of n/0", status );
    m = good_monitor(); m.scale_num = 0;
    status = send_list( &m, sizeof(m), 1, NULL );
    check( status == STATUS_INVALID_PARAMETER, "an active monitor with a scale of 0", status );

    many = calloc( 1025, sizeof(*many) );
    many[0] = good_monitor();
    for (int i = 1; i < 1025; i++) many[i].flags = FLAG_INACTIVE;
    status = send_list( many, 1025 * sizeof(*many), 0, NULL );
    check( status == STATUS_INVALID_PARAMETER, "1025 monitors", status );

    m = good_monitor();
    status = send_list( &m, sizeof(m), 0, &after );
    check( !status && after == before, "the good list was still there, and no serial was used up", status );

    status = send_list( many, 2 * sizeof(*many), 0, NULL );
    check( !status, "an inactive monitor may be all zero", status );
    free( many );

    SetProcessWindowStation( old );
    CloseWindowStation( station );

    test_empty_monitor( "the mouse on a monitor without a raw size", TRUE, FALSE );
    test_empty_monitor( "the mouse on a monitor without a virtual size", FALSE, TRUE );
    test_empty_monitor( "the mouse on a monitor without any size", TRUE, TRUE );
    m = good_monitor();
    send_list( &m, sizeof(m), 1, NULL );
    check( server_lives(), "the server still answers", GetLastError() );

    printf( "monitor-list=%s\n", failures ? "FAIL" : "PASS" );
    return failures != 0;
}
