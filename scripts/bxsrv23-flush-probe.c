/*
 * BXSRV-23 probe: FlushFileBuffers waits for the remote reader over the session 0 pipe bridge
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any
 * later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
 * warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

/* For scripts/test_sysrun_server.sh, sections s0_bridge and s0_reverse.
 *   serve NAME byte|message|ovbyte SDDL SECONDS [SYNC_PREFIX]
 *                                          serve \\.\pipe\lrpc\NAME with 4 listener threads (SDDL "-" uses the
 *                                          default descriptor); prints "serving=NAME", then one
 *                                          "server tag=TAG case=CASE ..." line per client, and "note ..." lines for
 *                                          what a missing one needs (B366). Optional SYNC_PREFIX
 *                                          gives "<SYNC_PREFIX>-<TAG>.go/.cont" for SIGSTOP tests.
 *   flush NAME TAG                         write + flush + disconnect; client sleeps 500 ms before reading
 *   msg2 NAME TAG                          message mode: two messages + flush + disconnect; client sleeps 500 ms
 *                                          before message 1 and 300 ms before message 2
 *   zero NAME TAG                          message mode: zero-length message + flush + disconnect; client sleeps
 *                                          500 ms before reading
 *   partial NAME TAG                       byte mode: 16 bytes + flush + disconnect; client sleeps 500 ms, reads 6
 *                                          bytes, sleeps 300 ms, reads the remaining 10 bytes
 *   noflush NAME TAG                       write + disconnect without flush; client sleeps 500 ms, read fails (233)
 *   close NAME TAG                         client sleeps 500 ms while server flush is pending, then closes handle
 *   kill NAME TAG                          client sleeps 500 ms while server flush is pending, then terminates itself
 *   client-flush NAME TAG                  client writes and flushes; server sleeps 500 ms before reading
 *   burst NAME TAG                         message mode: server writes 300 numbered messages and closes without flush
 *                                          or disconnect; client sleeps 500 ms, reads all 300 in order, then 109
 *   burst-client NAME TAG                  message mode: client writes 300 numbered messages and closes; server
 *                                          sleeps 500 ms, reads all 300 in order, then 109
 *   big NAME TAG                           byte mode: server writes 8 MB in 64 KB chunks, flushes and disconnects;
 *                                          client reads slowly and verifies every byte
 *   both NAME TAG                          ovbyte: server and client each write 6 MB, call FlushFileBuffers, and read
 *                                          in a second thread started after 300 ms; 30 s limit
 *   cancel NAME TAG                        ovbyte: server fills the 4 MB credit window, queues a pending 64 KB
 *                                          overlapped write, starts FlushFileBuffers on another thread, cancels the
 *                                          write, and client reads the 4 MB after 1000 ms
 *   cancel-mid NAME TAG                    ovbyte (C4): with reader's server SIGSTOPped by the suite, server starts a
 *                                          3 MB overlapped write, cancels it immediately, waits for SIGCONT, then
 *                                          writes "AFTER-CANCEL" + "TAIL-OK" and flushes; client demands 3 MB + 19
 *   nowait-mid NAME TAG                    ovbyte (N1): same with PIPE_NOWAIT writer; cancelling a second queued write
 *                                          forces reselect_write_queue on the half-sent 3 MB frame; no byte duplicates
 *   poke-client NAME TAG GO_FILE J|W       prints "poke=pre", waits for GO_FILE, opens ovbyte pipe, sends J (server
 *                                          queues 5 MB) or W (also writes 4 MB from client), prints "poke=ready", sleeps
 *   unread NAME TAG SECS                   send 'F' and hold the handle open without reading for SECS seconds
 *   rst-flush NAME TAG                     send 'H', write "HOLD-MSG", call FlushFileBuffers (for session 0 restart)
 *
 * Client modes print "ok ..." / "FAIL ..." lines and "<mode>=PASS" or "<mode>=FAIL".
 */

#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0602
#include <windows.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAG_LEN         16
#define BURST_COUNT     300
#define BIG_TOTAL       (8u * 1024u * 1024u)
#define BIG_CHUNK       (64u * 1024u)
#define BOTH_TOTAL      (6u * 1024u * 1024u)
#define BOTH_CHUNK      (64u * 1024u)
#define BOTH_TIMEOUT_MS 30000u
#define FILL_TOTAL      (4u * 1024u * 1024u)
#define FILL_CHUNK      (64u * 1024u)
#define CMID_TOTAL      (3u * 1024u * 1024u)
#define CANCEL_TIMEOUT  15000u

static const char msg_flush[]   = "BXSRV23-OK";
static const char msg_one[]     = "MSG1-ALPHA";
static const char msg_two[]     = "MSG2-BRAVO!";
static const char msg_partial[] = "0123456789abcdef";
static const char msg_drop[]    = "DROPME-DATA";
static const char msg_pending[] = "WAIT-BEFORE-CLOSE";
static const char msg_client[]  = "CLIENT-MSG";
static const char msg_ack[]     = "ACK-OK";
static const char msg_after[]   = "AFTER-CANCEL";
static const char msg_tail[]    = "TAIL-OK";
static const char msg_hold[]    = "HOLD-MSG";

static int failures;

static void check( int ok, const char *what )
{
    printf( "%s %s\n", ok ? "ok" : "FAIL", what );
    fflush( stdout );
    if (!ok) failures++;
}

static void pipe_path( char *buf, size_t size, const char *name )
{
    snprintf( buf, size, "\\\\.\\pipe\\lrpc\\%s", name );
}

static unsigned char pattern_byte( unsigned int seed, DWORD offset )
{
    return (unsigned char)(seed ^ (offset & 0xff) ^ ((offset >> 8) & 0xff) ^ ((offset >> 16) * 13));
}

static void fill_pattern( unsigned char *buf, unsigned int seed, DWORD offset, DWORD len )
{
    DWORD i;

    for (i = 0; i < len; i++) buf[i] = pattern_byte( seed, offset + i );
}

static int verify_pattern( const unsigned char *buf, unsigned int seed, DWORD offset, DWORD len, DWORD *bad_at )
{
    DWORD i;

    for (i = 0; i < len; i++)
    {
        if (buf[i] != pattern_byte( seed, offset + i ))
        {
            *bad_at = offset + i;
            return 0;
        }
    }
    return 1;
}

static void make_tag( char out[TAG_LEN], const char *src )
{
    size_t len = strlen( src );

    memset( out, ' ', TAG_LEN );
    if (len > TAG_LEN) len = TAG_LEN;
    memcpy( out, src, len );
}

static void copy_tag_str( char out[TAG_LEN + 1], const char src[TAG_LEN] )
{
    int i;

    memcpy( out, src, TAG_LEN );
    out[TAG_LEN] = 0;
    for (i = TAG_LEN - 1; i >= 0 && out[i] == ' '; i--) out[i] = 0;
}

static int pipe_connect( HANDLE h, int overlapped )
{
    OVERLAPPED ov;
    DWORD err, got = 0;

    if (!overlapped)
        return ConnectNamedPipe( h, NULL ) || GetLastError() == ERROR_PIPE_CONNECTED;
    memset( &ov, 0, sizeof(ov) );
    ov.hEvent = CreateEventA( NULL, TRUE, FALSE, NULL );
    if (!ov.hEvent) return 0;
    if (ConnectNamedPipe( h, &ov ))
    {
        CloseHandle( ov.hEvent );
        return 1;
    }
    err = GetLastError();
    if (err == ERROR_PIPE_CONNECTED)
    {
        CloseHandle( ov.hEvent );
        return 1;
    }
    if (err != ERROR_IO_PENDING)
    {
        CloseHandle( ov.hEvent );
        SetLastError( err );
        return 0;
    }
    err = GetOverlappedResult( h, &ov, &got, TRUE ) ? 0 : GetLastError();
    CloseHandle( ov.hEvent );
    SetLastError( err );
    return !err;
}

static int pipe_io( HANDLE h, void *buf, DWORD len, DWORD *got, DWORD *err, int is_write,
                    int overlapped, DWORD timeout_ms )
{
    OVERLAPPED ov;
    BOOL ok;
    DWORD wait;

    *got = 0;
    if (!overlapped)
    {
        SetLastError( 0xdeadbeef );
        ok = is_write ? WriteFile( h, buf, len, got, NULL ) : ReadFile( h, buf, len, got, NULL );
        *err = ok ? 0 : GetLastError();
        return ok;
    }
    memset( &ov, 0, sizeof(ov) );
    ov.hEvent = CreateEventA( NULL, TRUE, FALSE, NULL );
    if (!ov.hEvent)
    {
        *err = GetLastError();
        return 0;
    }
    SetLastError( 0xdeadbeef );
    ok = is_write ? WriteFile( h, buf, len, got, &ov ) : ReadFile( h, buf, len, got, &ov );
    if (ok)
    {
        *err = 0;
        CloseHandle( ov.hEvent );
        return 1;
    }
    *err = GetLastError();
    if (*err != ERROR_IO_PENDING)
    {
        CloseHandle( ov.hEvent );
        return 0;
    }
    wait = WaitForSingleObject( ov.hEvent, timeout_ms );
    if (wait == WAIT_TIMEOUT)
    {
        CancelIoEx( h, &ov );
        GetOverlappedResult( h, &ov, got, TRUE );
        CloseHandle( ov.hEvent );
        *err = ERROR_TIMEOUT;
        return 0;
    }
    ok = GetOverlappedResult( h, &ov, got, TRUE );
    *err = ok ? 0 : GetLastError();
    CloseHandle( ov.hEvent );
    return ok;
}

static int read_exact_ex( HANDLE h, char *buf, DWORD want, DWORD *err, int overlapped, DWORD timeout_ms )
{
    DWORD total = 0, got = 0;

    while (total < want)
    {
        if (!pipe_io( h, buf + total, want - total, &got, err, 0, overlapped, timeout_ms )) return 0;
        if (!got)
        {
            *err = ERROR_HANDLE_EOF;
            return 0;
        }
        total += got;
    }
    *err = 0;
    return 1;
}

static int read_exact( HANDLE h, char *buf, DWORD want, DWORD *err )
{
    return read_exact_ex( h, buf, want, err, 0, INFINITE );
}

static int write_exact_ex( HANDLE h, const void *buf, DWORD total, DWORD *err, int overlapped, DWORD timeout_ms )
{
    const char *p = buf;
    DWORD done = 0, got = 0;

    while (done < total)
    {
        if (!pipe_io( h, (void *)(p + done), total - done, &got, err, 1, overlapped, timeout_ms )) return 0;
        if (!got && total)
        {
            *err = ERROR_WRITE_FAULT;
            return 0;
        }
        done += got;
    }
    *err = 0;
    return 1;
}

static int send_cmd( HANDLE h, char cmd, const char *tag_arg, int overlapped )
{
    char req[1 + TAG_LEN], what[160];
    DWORD err = 0;

    req[0] = cmd;
    make_tag( req + 1, tag_arg );
    if (!write_exact_ex( h, req, sizeof(req), &err, overlapped, 10000 ))
    {
        snprintf( what, sizeof(what), "send command '%c' failed (err %lu)", cmd, err );
        check( 0, what );
        return 0;
    }
    return 1;
}

static HANDLE open_client_pipe( const char *name, int message_mode, int overlapped )
{
    char path[MAX_PATH], what[160];
    DWORD err = 0, mode = PIPE_READMODE_MESSAGE, flags = overlapped ? FILE_FLAG_OVERLAPPED : 0;
    HANDLE h = INVALID_HANDLE_VALUE;
    int busy = 0;

    pipe_path( path, sizeof(path), name );
    /* retry ERROR_PIPE_BUSY with WaitNamedPipeA so the same client works over B284 reversed bridges */
    for (;;)
    {
        SetLastError( 0xdeadbeef );
        h = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, flags, NULL );
        if (h != INVALID_HANDLE_VALUE) break;
        err = GetLastError();
        if (err != ERROR_PIPE_BUSY || busy++ >= 4) break;
        if (!WaitNamedPipeA( path, NMPWAIT_USE_DEFAULT_WAIT ))
        {
            err = GetLastError();
            break;
        }
    }
    if (h == INVALID_HANDLE_VALUE)
    {
        snprintf( what, sizeof(what), "open %s failed (err %lu, busy %d)", name, err, busy );
        check( 0, what );
        return INVALID_HANDLE_VALUE;
    }
    if (message_mode)
    {
        SetLastError( 0xdeadbeef );
        if (!SetNamedPipeHandleState( h, &mode, NULL, NULL ))
        {
            err = GetLastError();
            snprintf( what, sizeof(what), "set PIPE_READMODE_MESSAGE failed (err %lu)", err );
            check( 0, what );
            CloseHandle( h );
            return INVALID_HANDLE_VALUE;
        }
    }
    return h;
}

static void check_disconnected_read( HANDLE h, const char *label )
{
    char buf[64], what[160];
    DWORD n = 0, err;
    BOOL ok;

    SetLastError( 0xdeadbeef );
    ok = ReadFile( h, buf, sizeof(buf), &n, NULL );
    err = ok ? 0 : GetLastError();
    snprintf( what, sizeof(what), "%s: trailing read failed with err %lu (ok %d, n %lu), expected %lu",
              label, err, (int)ok, n, (unsigned long)ERROR_PIPE_NOT_CONNECTED );
    check( !ok && err == ERROR_PIPE_NOT_CONNECTED, what );
}

struct both_ctx
{
    HANDLE h;
    unsigned int tx_seed;
    unsigned int rx_seed;
    DWORD write_err;
    DWORD flush_err;
    int   flush_ok;
    DWORD read_err;
    DWORD bad_at;
    int   bad_found;
    DWORD read_total;
};

static DWORD WINAPI both_write_thread( void *arg )
{
    struct both_ctx *c = arg;
    unsigned char *buf = malloc( BOTH_CHUNK );
    DWORD off = 0, err = 0;

    if (!buf)
    {
        c->write_err = ERROR_OUTOFMEMORY;
        return 1;
    }
    while (off < BOTH_TOTAL)
    {
        fill_pattern( buf, c->tx_seed, off, BOTH_CHUNK );
        if (!write_exact_ex( c->h, buf, BOTH_CHUNK, &err, 1, BOTH_TIMEOUT_MS ))
        {
            c->write_err = err;
            free( buf );
            return 1;
        }
        off += BOTH_CHUNK;
    }
    free( buf );
    SetLastError( 0xdeadbeef );
    c->flush_ok = FlushFileBuffers( c->h ) ? 1 : 0;
    c->flush_err = c->flush_ok ? 0 : GetLastError();
    return 0;
}

static DWORD WINAPI both_read_thread( void *arg )
{
    struct both_ctx *c = arg;
    unsigned char *buf = malloc( BOTH_CHUNK );
    DWORD off = 0, got, err = 0, bad = 0;

    if (!buf)
    {
        c->read_err = ERROR_OUTOFMEMORY;
        return 1;
    }
    Sleep( 300 );
    while (off < BOTH_TOTAL)
    {
        DWORD want = BOTH_TOTAL - off;
        if (want > BOTH_CHUNK) want = BOTH_CHUNK;
        if (!pipe_io( c->h, buf, want, &got, &err, 0, 1, BOTH_TIMEOUT_MS ))
        {
            c->read_err = err;
            break;
        }
        if (!got)
        {
            c->read_err = ERROR_HANDLE_EOF;
            break;
        }
        if (!c->bad_found && !verify_pattern( buf, c->rx_seed, off, got, &bad ))
        {
            c->bad_found = 1;
            c->bad_at = bad;
        }
        off += got;
    }
    c->read_total = off;
    free( buf );
    return 0;
}

struct flush_thread_ctx
{
    HANDLE h;
    int    ok;
    DWORD  err;
    DWORD  ms;
};

static DWORD WINAPI flush_thread_fn( void *arg )
{
    struct flush_thread_ctx *fc = arg;
    ULONGLONG t0 = GetTickCount64();

    SetLastError( 0xdeadbeef );
    fc->ok = FlushFileBuffers( fc->h ) ? 1 : 0;
    fc->ms = (DWORD)(GetTickCount64() - t0);
    fc->err = fc->ok ? 0 : GetLastError();
    return 0;
}

static int read_burst( HANDLE h, int *got_count, DWORD *end_err, int *bad_idx )
{
    char buf[64], want[32];
    DWORD n = 0, err = 0;
    int i = 0;

    *bad_idx = -1;
    for (;;)
    {
        SetLastError( 0xdeadbeef );
        if (!ReadFile( h, buf, sizeof(buf) - 1, &n, NULL ))
        {
            err = GetLastError();
            break;
        }
        buf[n] = 0;
        if (i < BURST_COUNT && *bad_idx < 0)
        {
            snprintf( want, sizeof(want), "BURST-%03d", i );
            if (n != strlen( want ) || memcmp( buf, want, n )) *bad_idx = i;
        }
        i++;
    }
    *got_count = i;
    *end_err = err;
    return i == BURST_COUNT && *bad_idx < 0 && err == ERROR_BROKEN_PIPE;
}

struct serve_ctx
{
    char path[MAX_PATH];
    DWORD open_mode;
    DWORD pipe_mode;
    int   overlapped;
    int   use_sa;
    char  sync_prefix[MAX_PATH];
    SECURITY_ATTRIBUTES sa;
    HANDLE h;
};

static void wait_file( const char *path )
{
    if (!path || !path[0]) return;
    while (GetFileAttributesA( path ) == INVALID_FILE_ATTRIBUTES) Sleep( 20 );
}

static void do_server_flush( HANDLE h, const char *tag, const char *case_name )
{
    ULONGLONG t0, elapsed;
    DWORD err = 0;
    BOOL ok;

    printf( "note flush begins tag=%s case=%s thread=%04lx\n", tag, case_name, GetCurrentThreadId() );
    fflush( stdout );
    t0 = GetTickCount64();
    SetLastError( 0xdeadbeef );
    ok = FlushFileBuffers( h );
    elapsed = GetTickCount64() - t0;
    if (!ok) err = GetLastError();
    printf( "server tag=%s case=%s ok=%d err=%lu ms=%lu\n",
            tag, case_name, ok ? 1 : 0, err, (unsigned long)elapsed );
    fflush( stdout );
}

static void server_handle_big( HANDLE h, const char *tag )
{
    unsigned char *buf = malloc( BIG_CHUNK );
    DWORD off = 0, n = 0, err = 0;
    ULONGLONG t0, elapsed;
    BOOL ok = TRUE;

    if (!buf)
    {
        printf( "server tag=%s case=big ok=0 err=%lu wrote=0 ms=0\n", tag, (unsigned long)ERROR_OUTOFMEMORY );
        fflush( stdout );
        return;
    }
    while (off < BIG_TOTAL)
    {
        fill_pattern( buf, 0x5a, off, BIG_CHUNK );
        SetLastError( 0xdeadbeef );
        if (!WriteFile( h, buf, BIG_CHUNK, &n, NULL ) || n != BIG_CHUNK)
        {
            err = GetLastError();
            ok = FALSE;
            break;
        }
        off += BIG_CHUNK;
    }
    free( buf );
    t0 = GetTickCount64();
    if (ok)
    {
        SetLastError( 0xdeadbeef );
        ok = FlushFileBuffers( h );
        if (!ok) err = GetLastError();
    }
    elapsed = GetTickCount64() - t0;
    printf( "server tag=%s case=big ok=%d err=%lu wrote=%lu ms=%lu\n",
            tag, ok ? 1 : 0, err, off, (unsigned long)elapsed );
    fflush( stdout );
}

static void server_handle_both( HANDLE h, const char *tag )
{
    struct both_ctx *c = calloc( 1, sizeof(*c) );
    HANDLE threads[2];
    ULONGLONG t0;
    DWORD wait, ms;
    int ok;

    if (!c)
    {
        printf( "server tag=%s case=both ok=0 err=%lu\n", tag, (unsigned long)ERROR_OUTOFMEMORY );
        fflush( stdout );
        return;
    }
    c->h = h;
    c->tx_seed = 0x33;
    c->rx_seed = 0xc7;
    t0 = GetTickCount64();
    threads[0] = CreateThread( NULL, 0, both_write_thread, c, 0, NULL );
    threads[1] = CreateThread( NULL, 0, both_read_thread, c, 0, NULL );
    wait = WaitForMultipleObjects( 2, threads, TRUE, BOTH_TIMEOUT_MS );
    ms = (DWORD)(GetTickCount64() - t0);
    if (wait == WAIT_TIMEOUT)
    {
        /* leak c intentionally so a still-blocked thread cannot hit freed memory */
        printf( "server tag=%s case=both ok=0 err=timeout ms=%lu\n", tag, ms );
        fflush( stdout );
        return;
    }
    CloseHandle( threads[0] );
    CloseHandle( threads[1] );
    ok = !c->write_err && c->flush_ok && !c->read_err && c->read_total == BOTH_TOTAL && !c->bad_found;
    printf( "server tag=%s case=both ok=%d write_err=%lu flush_ok=%d flush_err=%lu read_err=%lu read=%lu bad=%d bad_at=%lu ms=%lu\n",
            tag, ok, c->write_err, c->flush_ok, c->flush_err, c->read_err, c->read_total,
            c->bad_found, c->bad_at, ms );
    fflush( stdout );
    free( c );
}

static void server_handle_cancel( HANDLE h, const char *tag )
{
    unsigned char *fill = malloc( FILL_CHUNK );
    unsigned char *canc = malloc( FILL_CHUNK );
    struct flush_thread_ctx *fc = calloc( 1, sizeof(*fc) );
    OVERLAPPED ov;
    HANDLE ft;
    DWORD off = 0, got = 0, err = 0, pend_err = 0, cancel_err = 0, wait;
    int pending = 0, cancelled = 0;

    if (!fill || !canc || !fc)
    {
        free( fill );
        free( canc );
        free( fc );
        printf( "server tag=%s case=cancel ok=0 err=%lu\n", tag, (unsigned long)ERROR_OUTOFMEMORY );
        fflush( stdout );
        return;
    }
    while (off < FILL_TOTAL)
    {
        fill_pattern( fill, 0xaa, off, FILL_CHUNK );
        if (!write_exact_ex( h, fill, FILL_CHUNK, &err, 1, 10000 ))
        {
            printf( "server tag=%s case=cancel ok=0 fill_err=%lu off=%lu\n", tag, err, off );
            fflush( stdout );
            free( fill );
            free( canc );
            free( fc );
            return;
        }
        off += FILL_CHUNK;
    }
    memset( canc, 0xee, FILL_CHUNK );
    memset( &ov, 0, sizeof(ov) );
    ov.hEvent = CreateEventA( NULL, TRUE, FALSE, NULL );
    SetLastError( 0xdeadbeef );
    if (!WriteFile( h, canc, FILL_CHUNK, &got, &ov ))
    {
        pend_err = GetLastError();
        if (pend_err == ERROR_IO_PENDING) pending = 1;
    }
    fc->h = h;
    ft = CreateThread( NULL, 0, flush_thread_fn, fc, 0, NULL );
    Sleep( 200 );
    if (pending)
    {
        SetLastError( 0xdeadbeef );
        if (!CancelIoEx( h, &ov ))
            cancel_err = GetLastError();
        else
        {
            SetLastError( 0xdeadbeef );
            if (!GetOverlappedResult( h, &ov, &got, TRUE ))
            {
                cancel_err = GetLastError();
                if (cancel_err == ERROR_OPERATION_ABORTED) cancelled = 1;
            }
        }
    }
    CloseHandle( ov.hEvent );
    wait = WaitForSingleObject( ft, CANCEL_TIMEOUT );
    if (wait == WAIT_TIMEOUT)
    {
        /* leak fc/buffers intentionally so a stuck thread cannot hit freed memory */
        printf( "server tag=%s case=cancel ok=0 pending=%d pend_err=%lu cancelled=%d cancel_err=%lu err=timeout\n",
                tag, pending, pend_err, cancelled, cancel_err );
        fflush( stdout );
        return;
    }
    CloseHandle( ft );
    printf( "server tag=%s case=cancel ok=%d pending=%d pend_err=%lu cancelled=%d cancel_err=%lu flush_ok=%d flush_err=%lu ms=%lu\n",
            tag, (pending && cancelled && fc->ok) ? 1 : 0, pending, pend_err, cancelled, cancel_err,
            fc->ok, fc->err, fc->ms );
    fflush( stdout );
    free( fill );
    free( canc );
    free( fc );
}

static void server_handle_cancel_mid( struct serve_ctx *ctx, const char *tag )
{
    HANDLE h = ctx->h;
    unsigned char *big = malloc( CMID_TOTAL );
    char go_path[MAX_PATH + 32], cont_path[MAX_PATH + 32];
    OVERLAPPED ov;
    DWORD got = 0, pend_err = 0, cancel_err = 0, tail_err = 0, flush_err = 0;
    int pending = 0, cancelled = 0, tail_ok = 0, flush_ok = 0;
    ULONGLONG t0;

    if (!big)
    {
        printf( "server tag=%s case=cancel-mid ok=0 err=%lu\n", tag, (unsigned long)ERROR_OUTOFMEMORY );
        fflush( stdout );
        return;
    }
    go_path[0] = cont_path[0] = 0;
    if (ctx->sync_prefix[0])
    {
        snprintf( go_path, sizeof(go_path), "%s-%s.go", ctx->sync_prefix, tag );
        snprintf( cont_path, sizeof(cont_path), "%s-%s.cont", ctx->sync_prefix, tag );
    }
    fill_pattern( big, 0x42, 0, CMID_TOTAL );
    printf( "server tag=%s case=cancel-mid ready=1\n", tag );
    fflush( stdout );
    wait_file( go_path );

    memset( &ov, 0, sizeof(ov) );
    ov.hEvent = CreateEventA( NULL, TRUE, FALSE, NULL );
    t0 = GetTickCount64();
    SetLastError( 0xdeadbeef );
    if (!WriteFile( h, big, CMID_TOTAL, &got, &ov ))
    {
        pend_err = GetLastError();
        if (pend_err == ERROR_IO_PENDING)
        {
            pending = 1;
            /* cancel while the reader's wineserver is SIGSTOPped so the 3 MB frame is half sent (C4) */
            SetLastError( 0xdeadbeef );
            if (!CancelIoEx( h, &ov ))
                cancel_err = GetLastError();
            else
            {
                SetLastError( 0xdeadbeef );
                if (!GetOverlappedResult( h, &ov, &got, TRUE ))
                {
                    cancel_err = GetLastError();
                    if (cancel_err == ERROR_OPERATION_ABORTED) cancelled = 1;
                }
            }
        }
    }
    CloseHandle( ov.hEvent );
    free( big );
    printf( "server tag=%s case=cancel-mid cancelled_done=1 pending=%d cancelled=%d cancel_err=%lu\n",
            tag, pending, cancelled, cancel_err );
    fflush( stdout );
    wait_file( cont_path );

    tail_ok = write_exact_ex( h, msg_after, (DWORD)strlen( msg_after ), &tail_err, 1, 10000 ) &&
              write_exact_ex( h, msg_tail, (DWORD)strlen( msg_tail ), &tail_err, 1, 10000 );
    if (tail_ok)
    {
        SetLastError( 0xdeadbeef );
        flush_ok = FlushFileBuffers( h ) ? 1 : 0;
        flush_err = flush_ok ? 0 : GetLastError();
    }
    printf( "server tag=%s case=cancel-mid ok=%d pending=%d pend_err=%lu cancelled=%d cancel_err=%lu tail_ok=%d tail_err=%lu flush_ok=%d flush_err=%lu ms=%lu\n",
            tag, (pending && cancelled && tail_ok && flush_ok) ? 1 : 0, pending, pend_err, cancelled, cancel_err,
            tail_ok, tail_err, flush_ok, flush_err, (unsigned long)(GetTickCount64() - t0) );
    fflush( stdout );
}

static void server_handle_nowait_mid( struct serve_ctx *ctx, const char *tag )
{
    HANDLE h = ctx->h;
    unsigned char *big = malloc( CMID_TOTAL );
    char go_path[MAX_PATH + 32], cont_path[MAX_PATH + 32];
    OVERLAPPED ov_big, ov_trig;
    DWORD mode_nw = PIPE_READMODE_BYTE | PIPE_NOWAIT, mode_w = PIPE_READMODE_BYTE | PIPE_WAIT;
    DWORD got = 0, got2 = 0, wrote = 0, pend_err = 0, trig_err = 0, resend_err = 0, tail_err = 0, flush_err = 0;
    int pending = 0, trig_pending = 0, tail_ok = 0, flush_ok = 0;
    ULONGLONG t0;

    if (!big)
    {
        printf( "server tag=%s case=nowait-mid ok=0 err=%lu\n", tag, (unsigned long)ERROR_OUTOFMEMORY );
        fflush( stdout );
        return;
    }
    go_path[0] = cont_path[0] = 0;
    if (ctx->sync_prefix[0])
    {
        snprintf( go_path, sizeof(go_path), "%s-%s.go", ctx->sync_prefix, tag );
        snprintf( cont_path, sizeof(cont_path), "%s-%s.cont", ctx->sync_prefix, tag );
    }
    fill_pattern( big, 0x42, 0, CMID_TOTAL );
    SetNamedPipeHandleState( h, &mode_nw, NULL, NULL );
    printf( "server tag=%s case=nowait-mid ready=1\n", tag );
    fflush( stdout );
    wait_file( go_path );

    memset( &ov_big, 0, sizeof(ov_big) );
    memset( &ov_trig, 0, sizeof(ov_trig) );
    ov_big.hEvent = CreateEventA( NULL, TRUE, FALSE, NULL );
    ov_trig.hEvent = CreateEventA( NULL, TRUE, FALSE, NULL );
    t0 = GetTickCount64();
    SetLastError( 0xdeadbeef );
    if (WriteFile( h, big, CMID_TOTAL, &wrote, &ov_big ))
        got = wrote;
    else
    {
        pend_err = GetLastError();
        if (pend_err == ERROR_IO_PENDING)
        {
            pending = 1;
            /* cancel a second queued write to trigger reselect_write_queue on the half-sent 3 MB frame (N1) */
            SetLastError( 0xdeadbeef );
            if (!WriteFile( h, "!", 1, &got2, &ov_trig ) && GetLastError() == ERROR_IO_PENDING)
            {
                trig_pending = 1;
                CancelIoEx( h, &ov_trig );
                if (!GetOverlappedResult( h, &ov_trig, &got2, TRUE )) trig_err = GetLastError();
            }
            if (GetOverlappedResult( h, &ov_big, &wrote, TRUE )) got = wrote;
            else pend_err = GetLastError();
        }
    }
    CloseHandle( ov_big.hEvent );
    CloseHandle( ov_trig.hEvent );
    printf( "server tag=%s case=nowait-mid done=1 pending=%d trig=%d trig_err=%lu wrote=%lu\n",
            tag, pending, trig_pending, trig_err, got );
    fflush( stdout );
    wait_file( cont_path );

    SetNamedPipeHandleState( h, &mode_w, NULL, NULL );
    /* If N1 were missing, got < CMID_TOTAL and a real PIPE_NOWAIT writer would resend the rest (duplicating bytes). */
    if (pending && got < CMID_TOTAL)
        write_exact_ex( h, big + got, CMID_TOTAL - got, &resend_err, 1, 10000 );
    free( big );
    tail_ok = !resend_err &&
              write_exact_ex( h, msg_after, (DWORD)strlen( msg_after ), &tail_err, 1, 10000 ) &&
              write_exact_ex( h, msg_tail, (DWORD)strlen( msg_tail ), &tail_err, 1, 10000 );
    if (tail_ok)
    {
        SetLastError( 0xdeadbeef );
        flush_ok = FlushFileBuffers( h ) ? 1 : 0;
        flush_err = flush_ok ? 0 : GetLastError();
    }
    printf( "server tag=%s case=nowait-mid ok=%d pending=%d pend_err=%lu trig=%d wrote=%lu resend_err=%lu tail_ok=%d tail_err=%lu flush_ok=%d flush_err=%lu ms=%lu\n",
            tag, (pending && trig_pending && got == CMID_TOTAL && tail_ok && flush_ok) ? 1 : 0,
            pending, pend_err, trig_pending, got, resend_err, tail_ok, tail_err, flush_ok, flush_err,
            (unsigned long)(GetTickCount64() - t0) );
    fflush( stdout );
}

static void server_handle_poke( HANDLE h, const char *tag )
{
    unsigned char *fill = malloc( FILL_CHUNK );
    unsigned char *extra = malloc( 1024u * 1024u );
    OVERLAPPED ov;
    DWORD off = 0, got = 0, err = 0;
    ULONGLONG t0;
    BOOL ok;

    if (!fill || !extra)
    {
        free( fill );
        free( extra );
        printf( "server tag=%s case=poke ok=0 err=%lu\n", tag, (unsigned long)ERROR_OUTOFMEMORY );
        fflush( stdout );
        return;
    }
    /* Exactly 4 MB (64 x 64 KB) completes into the socket/user queue; the 1 MB write stays unsent in
     * bridge->message_queue, so session 0 is idle at a clean frame boundary with > 4 MB waiting. */
    while (off < FILL_TOTAL)
    {
        fill_pattern( fill, 0xaa, off, FILL_CHUNK );
        if (!write_exact_ex( h, fill, FILL_CHUNK, &err, 1, 10000 ))
        {
            printf( "server tag=%s case=poke ok=0 fill_err=%lu off=%lu\n", tag, err, off );
            fflush( stdout );
            free( fill );
            free( extra );
            return;
        }
        off += FILL_CHUNK;
    }
    free( fill );
    memset( extra, 0x55, 1024u * 1024u );
    memset( &ov, 0, sizeof(ov) );
    ov.hEvent = CreateEventA( NULL, TRUE, FALSE, NULL );
    t0 = GetTickCount64();
    SetLastError( 0xdeadbeef );
    ok = WriteFile( h, extra, 1024u * 1024u, &got, &ov );
    if (!ok && GetLastError() == ERROR_IO_PENDING)
    {
        DWORD wait = WaitForSingleObject( ov.hEvent, 15000 );
        if (wait == WAIT_TIMEOUT)
        {
            CancelIoEx( h, &ov );
            GetOverlappedResult( h, &ov, &got, TRUE );
            err = ERROR_TIMEOUT;
        }
        else
        {
            ok = GetOverlappedResult( h, &ov, &got, TRUE );
            err = ok ? 0 : GetLastError();
        }
    }
    else err = ok ? 0 : GetLastError();
    CloseHandle( ov.hEvent );
    free( extra );
    printf( "server tag=%s case=poke ok=%d err=%lu ms=%lu\n",
            tag, ok ? 1 : 0, err, (unsigned long)(GetTickCount64() - t0) );
    fflush( stdout );
}

static DWORD WINAPI serve_thread( void *arg )
{
    struct serve_ctx *ctx = arg;
    char req[1 + TAG_LEN], tag[TAG_LEN + 1], buf[64], item[32];
    DWORD n = 0, err;
    BOOL ok;
    ULONGLONG t0, elapsed;
    int i, got_count, bad_idx;

    for (;;)
    {
        if (!pipe_connect( ctx->h, ctx->overlapped ))
        {
            printf( "note connect failed err=%lu thread=%04lx: this instance ends\n", GetLastError(), GetCurrentThreadId() );
            fflush( stdout );
            return 0;
        }
        if (!read_exact_ex( ctx->h, req, sizeof(req), &err, ctx->overlapped, 10000 ))
        {
            printf( "note no request err=%lu thread=%04lx\n", err, GetCurrentThreadId() );
            fflush( stdout );
        }
        else
        {
            copy_tag_str( tag, req + 1 );
            switch (req[0])
            {
            case 'F':
                SetLastError( 0xdeadbeef );
                ok = WriteFile( ctx->h, msg_flush, (DWORD)strlen( msg_flush ), &n, NULL );
                if (!ok)
                {
                    printf( "server tag=%s case=flush write_err=%lu\n", tag, GetLastError() );
                    fflush( stdout );
                }
                else do_server_flush( ctx->h, tag, "flush" );
                break;

            case 'M':
                if (!WriteFile( ctx->h, msg_one, (DWORD)strlen( msg_one ), &n, NULL ) ||
                    !WriteFile( ctx->h, msg_two, (DWORD)strlen( msg_two ), &n, NULL ))
                {
                    printf( "server tag=%s case=msg2 write_err=%lu\n", tag, GetLastError() );
                    fflush( stdout );
                }
                else do_server_flush( ctx->h, tag, "msg2" );
                break;

            case 'Z':
                SetLastError( 0xdeadbeef );
                ok = WriteFile( ctx->h, "", 0, &n, NULL );
                if (!ok)
                {
                    printf( "server tag=%s case=zero write_err=%lu\n", tag, GetLastError() );
                    fflush( stdout );
                }
                else do_server_flush( ctx->h, tag, "zero" );
                break;

            case 'P':
                SetLastError( 0xdeadbeef );
                ok = WriteFile( ctx->h, msg_partial, (DWORD)strlen( msg_partial ), &n, NULL );
                if (!ok)
                {
                    printf( "server tag=%s case=partial write_err=%lu\n", tag, GetLastError() );
                    fflush( stdout );
                }
                else do_server_flush( ctx->h, tag, "partial" );
                break;

            case 'N':
                t0 = GetTickCount64();
                SetLastError( 0xdeadbeef );
                ok = WriteFile( ctx->h, msg_drop, (DWORD)strlen( msg_drop ), &n, NULL );
                err = ok ? 0 : GetLastError();
                DisconnectNamedPipe( ctx->h );
                elapsed = GetTickCount64() - t0;
                printf( "server tag=%s case=noflush write_ok=%d write_err=%lu ms=%lu\n",
                        tag, ok ? 1 : 0, err, (unsigned long)elapsed );
                fflush( stdout );
                continue;

            case 'K':
                SetLastError( 0xdeadbeef );
                ok = WriteFile( ctx->h, msg_pending, (DWORD)strlen( msg_pending ), &n, NULL );
                if (!ok)
                {
                    printf( "server tag=%s case=pending write_err=%lu\n", tag, GetLastError() );
                    fflush( stdout );
                }
                else do_server_flush( ctx->h, tag, "pending" );
                break;

            case 'C':
                Sleep( 500 );
                memset( buf, 0, sizeof(buf) );
                SetLastError( 0xdeadbeef );
                ok = ReadFile( ctx->h, buf, sizeof(buf), &n, NULL );
                err = ok ? 0 : GetLastError();
                printf( "server tag=%s case=client-flush read_ok=%d read_err=%lu n=%lu match=%d\n",
                        tag, ok ? 1 : 0, err, n,
                        (ok && n == strlen( msg_client ) && !memcmp( buf, msg_client, n )) ? 1 : 0 );
                fflush( stdout );
                if (ok)
                {
                    WriteFile( ctx->h, msg_ack, (DWORD)strlen( msg_ack ), &n, NULL );
                    FlushFileBuffers( ctx->h );
                }
                break;

            case 'B':
                ok = TRUE;
                err = 0;
                for (i = 0; i < BURST_COUNT; i++)
                {
                    snprintf( item, sizeof(item), "BURST-%03d", i );
                    SetLastError( 0xdeadbeef );
                    if (!WriteFile( ctx->h, item, (DWORD)strlen( item ), &n, NULL ) || n != strlen( item ))
                    {
                        err = GetLastError();
                        ok = FALSE;
                        break;
                    }
                }
                CloseHandle( ctx->h );
                printf( "server tag=%s case=burst wrote=%d ok=%d err=%lu\n", tag, i, ok ? 1 : 0, err );
                fflush( stdout );
                ctx->h = CreateNamedPipeA( ctx->path, ctx->open_mode, ctx->pipe_mode, PIPE_UNLIMITED_INSTANCES,
                                           4096, 4096, 0, ctx->use_sa ? &ctx->sa : NULL );
                if (ctx->h == INVALID_HANDLE_VALUE)
                {
                    printf( "note no new instance err=%lu thread=%04lx: this one ends\n", GetLastError(),
                            GetCurrentThreadId() );
                    fflush( stdout );
                    return 0;
                }
                continue;

            case 'R':
                Sleep( 500 );
                ok = read_burst( ctx->h, &got_count, &err, &bad_idx );
                printf( "server tag=%s case=burst-client got=%d ok=%d end_err=%lu bad=%d\n",
                        tag, got_count, ok ? 1 : 0, err, bad_idx );
                fflush( stdout );
                break;

            case 'G':
                server_handle_big( ctx->h, tag );
                break;

            case 'D':
                server_handle_both( ctx->h, tag );
                break;

            case 'X':
                server_handle_cancel( ctx->h, tag );
                break;

            case 'V':
                server_handle_cancel_mid( ctx, tag );
                break;

            case 'U':
                server_handle_nowait_mid( ctx, tag );
                break;

            case 'J':
            case 'W':
                server_handle_poke( ctx->h, tag );
                break;

            case 'H':
                printf( "server tag=%s case=hold-no-read\n", tag );
                fflush( stdout );
                Sleep( 60000 );
                break;

            default:
                printf( "server tag=%s case=unknown cmd=%#x\n", tag, (unsigned char)req[0] );
                fflush( stdout );
                break;
            }
        }
        if (!DisconnectNamedPipe( ctx->h ))
        {
            printf( "note disconnect failed err=%lu thread=%04lx\n", GetLastError(), GetCurrentThreadId() );
            fflush( stdout );
        }
    }
}

static void mode_serve( const char *name, const char *kind, const char *sddl, DWORD seconds, const char *sync_prefix )
{
    static struct serve_ctx ctx[4];
    DWORD open_mode = PIPE_ACCESS_DUPLEX, pipe_mode = PIPE_WAIT;
    int overlapped = 0, use_sa = strcmp( sddl, "-" ) != 0;
    int i, made = 0;

    if (!strcmp( kind, "byte" ))
        pipe_mode |= PIPE_TYPE_BYTE;
    else if (!strcmp( kind, "message" ))
        pipe_mode |= PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE;
    else if (!strcmp( kind, "ovbyte" ))
    {
        open_mode |= FILE_FLAG_OVERLAPPED;
        pipe_mode |= PIPE_TYPE_BYTE;
        overlapped = 1;
    }
    else
    {
        check( 0, "pipe mode must be byte, message or ovbyte" );
        return;
    }
    for (i = 0; i < 4; i++)
    {
        pipe_path( ctx[i].path, sizeof(ctx[i].path), name );
        ctx[i].open_mode = open_mode;
        ctx[i].pipe_mode = pipe_mode;
        ctx[i].overlapped = overlapped;
        ctx[i].use_sa = use_sa;
        ctx[i].sync_prefix[0] = 0;
        if (sync_prefix) snprintf( ctx[i].sync_prefix, sizeof(ctx[i].sync_prefix), "%s", sync_prefix );
        ctx[i].sa.nLength = sizeof(ctx[i].sa);
        ctx[i].sa.bInheritHandle = FALSE;
        ctx[i].sa.lpSecurityDescriptor = NULL;
        if (use_sa && !ConvertStringSecurityDescriptorToSecurityDescriptorA( sddl, SDDL_REVISION_1,
                                                                            &ctx[i].sa.lpSecurityDescriptor, NULL ))
        {
            printf( "FAIL descriptor conversion (err %lu)\n", GetLastError() );
            failures++;
            return;
        }
        ctx[i].h = CreateNamedPipeA( ctx[i].path, open_mode, pipe_mode, PIPE_UNLIMITED_INSTANCES,
                                     4096, 4096, 0, use_sa ? &ctx[i].sa : NULL );
        if (ctx[i].h == INVALID_HANDLE_VALUE)
        {
            printf( "FAIL CreateNamedPipeA %s (err %lu)\n", name, GetLastError() );
            break;
        }
        CloseHandle( CreateThread( NULL, 0, serve_thread, &ctx[i], 0, NULL ) );
        made++;
    }
    check( made == 4, "4 instances listening" );
    printf( "serving=%s\n", name );
    fflush( stdout );
    Sleep( seconds * 1000 );
}

static void mode_flush( const char *name, const char *tag )
{
    char buf[64], what[160];
    DWORD err, want = (DWORD)strlen( msg_flush );
    HANDLE h = open_client_pipe( name, 0, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'F', tag, 0 ))
    {
        Sleep( 500 );
        memset( buf, 0, sizeof(buf) );
        if (!read_exact( h, buf, want, &err ))
        {
            snprintf( what, sizeof(what), "flush: read failed (err %lu)", err );
            check( 0, what );
        }
        else
        {
            snprintf( what, sizeof(what), "flush: got \"%.*s\", expected \"%s\"", (int)want, buf, msg_flush );
            check( !memcmp( buf, msg_flush, want ), what );
            check_disconnected_read( h, "flush" );
        }
    }
    CloseHandle( h );
}

static void mode_msg2( const char *name, const char *tag )
{
    char buf[64], what[200];
    DWORD n = 0, err;
    BOOL ok;
    HANDLE h = open_client_pipe( name, 1, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'M', tag, 0 ))
    {
        Sleep( 500 );
        memset( buf, 0, sizeof(buf) );
        SetLastError( 0xdeadbeef );
        ok = ReadFile( h, buf, sizeof(buf), &n, NULL );
        err = ok ? 0 : GetLastError();
        snprintf( what, sizeof(what), "msg2: first read ok=%d err=%lu n=%lu data=\"%.*s\"",
                  (int)ok, err, n, (int)(ok ? n : 0), buf );
        check( ok && n == strlen( msg_one ) && !memcmp( buf, msg_one, n ), what );

        Sleep( 300 );
        memset( buf, 0, sizeof(buf) );
        SetLastError( 0xdeadbeef );
        ok = ReadFile( h, buf, sizeof(buf), &n, NULL );
        err = ok ? 0 : GetLastError();
        snprintf( what, sizeof(what), "msg2: second read ok=%d err=%lu n=%lu data=\"%.*s\"",
                  (int)ok, err, n, (int)(ok ? n : 0), buf );
        check( ok && n == strlen( msg_two ) && !memcmp( buf, msg_two, n ), what );
        check_disconnected_read( h, "msg2" );
    }
    CloseHandle( h );
}

static void mode_zero( const char *name, const char *tag )
{
    char buf[64], what[160];
    DWORD n = 0xdeadbeef, err;
    BOOL ok;
    HANDLE h = open_client_pipe( name, 1, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'Z', tag, 0 ))
    {
        Sleep( 500 );
        SetLastError( 0xdeadbeef );
        ok = ReadFile( h, buf, sizeof(buf), &n, NULL );
        err = ok ? 0 : GetLastError();
        snprintf( what, sizeof(what), "zero: read ok=%d err=%lu n=%lu (expected ok=1 n=0)",
                  (int)ok, err, n );
        check( ok && n == 0, what );
        check_disconnected_read( h, "zero" );
    }
    CloseHandle( h );
}

static void mode_partial( const char *name, const char *tag )
{
    char buf[64], what[200];
    DWORD err;
    HANDLE h = open_client_pipe( name, 0, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'P', tag, 0 ))
    {
        Sleep( 500 );
        memset( buf, 0, sizeof(buf) );
        if (!read_exact( h, buf, 6, &err ))
        {
            snprintf( what, sizeof(what), "partial: first read (6 bytes) failed (err %lu)", err );
            check( 0, what );
        }
        else
        {
            snprintf( what, sizeof(what), "partial: first 6 bytes \"%.6s\", expected \"%.6s\"", buf, msg_partial );
            check( !memcmp( buf, msg_partial, 6 ), what );

            Sleep( 300 );
            if (!read_exact( h, buf + 6, 10, &err ))
            {
                snprintf( what, sizeof(what), "partial: second read (10 bytes) failed (err %lu)", err );
                check( 0, what );
            }
            else
            {
                snprintf( what, sizeof(what), "partial: second 10 bytes \"%.10s\", expected \"%.10s\"",
                          buf + 6, msg_partial + 6 );
                check( !memcmp( buf + 6, msg_partial + 6, 10 ), what );
                check_disconnected_read( h, "partial" );
            }
        }
    }
    CloseHandle( h );
}

static void mode_noflush( const char *name, const char *tag )
{
    char buf[64], what[200];
    DWORD n = 0, err;
    BOOL ok;
    HANDLE h = open_client_pipe( name, 0, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'N', tag, 0 ))
    {
        Sleep( 500 );
        SetLastError( 0xdeadbeef );
        ok = ReadFile( h, buf, sizeof(buf), &n, NULL );
        err = ok ? 0 : GetLastError();
        snprintf( what, sizeof(what), "noflush: read ok=%d err=%lu n=%lu, expected err %lu",
                  (int)ok, err, n, (unsigned long)ERROR_PIPE_NOT_CONNECTED );
        check( !ok && err == ERROR_PIPE_NOT_CONNECTED, what );
    }
    CloseHandle( h );
}

static void mode_close( const char *name, const char *tag )
{
    HANDLE h = open_client_pipe( name, 0, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'K', tag, 0 ))
    {
        Sleep( 500 );
        check( CloseHandle( h ), "close: handle closed while flush pending" );
        return;
    }
    CloseHandle( h );
}

static void mode_kill( const char *name, const char *tag )
{
    HANDLE h = open_client_pipe( name, 0, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'K', tag, 0 ))
    {
        Sleep( 500 );
        printf( "ok kill: terminating with flush pending\n" );
        fflush( stdout );
        TerminateProcess( GetCurrentProcess(), 0 );
    }
    CloseHandle( h );
}

static void mode_client_flush( const char *name, const char *tag )
{
    char buf[64], what[200];
    DWORD n = 0, err, want = (DWORD)strlen( msg_ack );
    ULONGLONG t0, elapsed;
    BOOL ok;
    HANDLE h = open_client_pipe( name, 0, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'C', tag, 0 ))
    {
        SetLastError( 0xdeadbeef );
        if (!WriteFile( h, msg_client, (DWORD)strlen( msg_client ), &n, NULL ) || n != strlen( msg_client ))
        {
            snprintf( what, sizeof(what), "client-flush: write failed (err %lu, n %lu)", GetLastError(), n );
            check( 0, what );
        }
        else
        {
            t0 = GetTickCount64();
            SetLastError( 0xdeadbeef );
            ok = FlushFileBuffers( h );
            elapsed = GetTickCount64() - t0;
            err = ok ? 0 : GetLastError();
            snprintf( what, sizeof(what), "client-flush: FlushFileBuffers ok=%d err=%lu ms=%lu (expected >= 400)",
                      (int)ok, err, (unsigned long)elapsed );
            check( ok && elapsed >= 400, what );
            if (!read_exact( h, buf, want, &err ))
            {
                snprintf( what, sizeof(what), "client-flush: read ack failed (err %lu)", err );
                check( 0, what );
            }
            else
            {
                snprintf( what, sizeof(what), "client-flush: ack \"%.*s\", expected \"%s\"", (int)want, buf, msg_ack );
                check( !memcmp( buf, msg_ack, want ), what );
            }
        }
    }
    CloseHandle( h );
}

static void mode_burst( const char *name, const char *tag )
{
    char what[200];
    int got_count = 0, bad_idx = -1, ok;
    DWORD end_err = 0;
    HANDLE h = open_client_pipe( name, 1, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'B', tag, 0 ))
    {
        Sleep( 500 );
        ok = read_burst( h, &got_count, &end_err, &bad_idx );
        snprintf( what, sizeof(what), "burst: got %d/%d messages, bad=%d, end_err=%lu (expected %lu)",
                  got_count, BURST_COUNT, bad_idx, end_err, (unsigned long)ERROR_BROKEN_PIPE );
        check( ok, what );
    }
    CloseHandle( h );
}

static void mode_burst_client( const char *name, const char *tag )
{
    char item[32], what[200];
    DWORD n = 0, err = 0;
    int i, ok = 1;
    HANDLE h = open_client_pipe( name, 1, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'R', tag, 0 ))
    {
        for (i = 0; i < BURST_COUNT; i++)
        {
            snprintf( item, sizeof(item), "BURST-%03d", i );
            SetLastError( 0xdeadbeef );
            if (!WriteFile( h, item, (DWORD)strlen( item ), &n, NULL ) || n != strlen( item ))
            {
                err = GetLastError();
                ok = 0;
                break;
            }
        }
        snprintf( what, sizeof(what), "burst-client: wrote %d/%d messages (err %lu)", i, BURST_COUNT, err );
        check( ok, what );
    }
    CloseHandle( h );
}

static void mode_big( const char *name, const char *tag )
{
    unsigned char *buf = malloc( BIG_CHUNK );
    char what[220];
    DWORD total = 0, got = 0, err = 0, bad_at = 0;
    int bad = 0;
    HANDLE h;

    if (!buf)
    {
        check( 0, "big: out of memory" );
        return;
    }
    h = open_client_pipe( name, 0, 0 );
    if (h == INVALID_HANDLE_VALUE)
    {
        free( buf );
        return;
    }
    if (send_cmd( h, 'G', tag, 0 ))
    {
        Sleep( 200 );
        while (total < BIG_TOTAL)
        {
            DWORD want = BIG_TOTAL - total;
            if (want > BIG_CHUNK) want = BIG_CHUNK;
            SetLastError( 0xdeadbeef );
            if (!ReadFile( h, buf, want, &got, NULL ))
            {
                err = GetLastError();
                break;
            }
            if (!got)
            {
                err = ERROR_HANDLE_EOF;
                break;
            }
            if (!bad && !verify_pattern( buf, 0x5a, total, got, &bad_at )) bad = 1;
            total += got;
            Sleep( 10 );
        }
        snprintf( what, sizeof(what), "big: read %lu/%lu bytes (err %lu), bad=%d at %lu",
                  total, (unsigned long)BIG_TOTAL, err, bad, bad_at );
        check( !err && total == BIG_TOTAL && !bad, what );
        if (!err && total == BIG_TOTAL && !bad) check_disconnected_read( h, "big" );
    }
    CloseHandle( h );
    free( buf );
}

static void mode_both( const char *name, const char *tag )
{
    struct both_ctx *c = calloc( 1, sizeof(*c) );
    char what[260];
    HANDLE threads[2];
    DWORD wait, ms;
    ULONGLONG t0;
    HANDLE h;

    if (!c)
    {
        check( 0, "both: out of memory" );
        return;
    }
    h = open_client_pipe( name, 0, 1 );
    if (h == INVALID_HANDLE_VALUE)
    {
        free( c );
        return;
    }
    if (send_cmd( h, 'D', tag, 1 ))
    {
        c->h = h;
        c->tx_seed = 0xc7;
        c->rx_seed = 0x33;
        t0 = GetTickCount64();
        threads[0] = CreateThread( NULL, 0, both_write_thread, c, 0, NULL );
        threads[1] = CreateThread( NULL, 0, both_read_thread, c, 0, NULL );
        wait = WaitForMultipleObjects( 2, threads, TRUE, BOTH_TIMEOUT_MS );
        ms = (DWORD)(GetTickCount64() - t0);
        if (wait == WAIT_TIMEOUT)
        {
            snprintf( what, sizeof(what), "both: timed out after %lu ms (hang)", ms );
            check( 0, what );
            /* leak c intentionally so blocked threads cannot touch freed memory */
            return;
        }
        CloseHandle( threads[0] );
        CloseHandle( threads[1] );
        snprintf( what, sizeof(what),
                  "both: write_err=%lu flush_ok=%d flush_err=%lu read_err=%lu read=%lu/%lu bad=%d at %lu ms=%lu",
                  c->write_err, c->flush_ok, c->flush_err, c->read_err, c->read_total,
                  (unsigned long)BOTH_TOTAL, c->bad_found, c->bad_at, ms );
        check( !c->write_err && c->flush_ok && !c->read_err && c->read_total == BOTH_TOTAL && !c->bad_found, what );
    }
    CloseHandle( h );
    free( c );
}

static void mode_cancel( const char *name, const char *tag )
{
    unsigned char *buf = malloc( FILL_CHUNK );
    char what[220];
    DWORD total = 0, got = 0, err = 0, bad_at = 0;
    int bad = 0;
    HANDLE h;

    if (!buf)
    {
        check( 0, "cancel: out of memory" );
        return;
    }
    h = open_client_pipe( name, 0, 0 );
    if (h == INVALID_HANDLE_VALUE)
    {
        free( buf );
        return;
    }
    if (send_cmd( h, 'X', tag, 0 ))
    {
        /* let the server fill the 4 MB window, queue the pending write, enter flush and cancel it */
        Sleep( 1000 );
        for (;;)
        {
            SetLastError( 0xdeadbeef );
            if (!ReadFile( h, buf, FILL_CHUNK, &got, NULL ))
            {
                err = GetLastError();
                break;
            }
            if (!got)
            {
                err = ERROR_HANDLE_EOF;
                break;
            }
            if (!bad && !verify_pattern( buf, 0xaa, total, got, &bad_at )) bad = 1;
            total += got;
        }
        snprintf( what, sizeof(what), "cancel: read %lu/%lu bytes, end_err=%lu (expected %lu), bad=%d at %lu",
                  total, (unsigned long)FILL_TOTAL, err, (unsigned long)ERROR_PIPE_NOT_CONNECTED, bad, bad_at );
        check( total == FILL_TOTAL && !bad && err == ERROR_PIPE_NOT_CONNECTED, what );
    }
    CloseHandle( h );
    free( buf );
}

static void mode_mid_client( const char *name, const char *tag, char cmd, const char *label )
{
    DWORD cap = CMID_TOTAL + 64, total = 0, got = 0, err = 0, bad_at = 0;
    DWORD after_len = (DWORD)strlen( msg_after ), tail_len = (DWORD)strlen( msg_tail );
    DWORD want_tail = after_len + tail_len, want_total = CMID_TOTAL + want_tail;
    unsigned char *buf = malloc( cap );
    char what[260], expect_tail[32];
    int tail_ok = 0, body_ok = 0;
    HANDLE h;

    if (!buf)
    {
        check( 0, "mid-client: out of memory" );
        return;
    }
    memcpy( expect_tail, msg_after, after_len );
    memcpy( expect_tail + after_len, msg_tail, tail_len );
    h = open_client_pipe( name, 0, 0 );
    if (h == INVALID_HANDLE_VALUE)
    {
        free( buf );
        return;
    }
    if (send_cmd( h, cmd, tag, 0 ))
    {
        /* reader's wineserver is SIGSTOPped by the suite during the write/cancel and continued before this wakes */
        Sleep( 1500 );
        for (;;)
        {
            DWORD chunk = cap - total;
            if (!chunk) { err = ERROR_BUFFER_OVERFLOW; break; }
            if (chunk > FILL_CHUNK) chunk = FILL_CHUNK;
            SetLastError( 0xdeadbeef );
            if (!ReadFile( h, buf + total, chunk, &got, NULL ))
            {
                err = GetLastError();
                break;
            }
            if (!got)
            {
                err = ERROR_HANDLE_EOF;
                break;
            }
            total += got;
        }
        if (total == want_total)
        {
            body_ok = verify_pattern( buf, 0x42, 0, CMID_TOTAL, &bad_at );
            tail_ok = !memcmp( buf + CMID_TOTAL, expect_tail, want_tail );
        }
        snprintf( what, sizeof(what),
                  "%s: total=%lu (expect %lu), body_ok=%d bad_at=%lu, tail_ok=%d, end_err=%lu (expect %lu)",
                  label, total, want_total, body_ok, bad_at, tail_ok, err, (unsigned long)ERROR_PIPE_NOT_CONNECTED );
        check( total == want_total && body_ok && tail_ok && err == ERROR_PIPE_NOT_CONNECTED, what );
    }
    CloseHandle( h );
    free( buf );
}

static void mode_poke_client( const char *name, const char *tag, const char *go_file, char cmd )
{
    unsigned char *fill = NULL;
    DWORD off = 0, err = 0;
    HANDLE h;

    /* Print poke=pre BEFORE opening the pipe so the suite can snapshot /proc/<pid>/fd with no extra sockets. */
    printf( "poke=pre\n" );
    fflush( stdout );
    wait_file( go_file );
    h = open_client_pipe( name, 0, 1 );
    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, cmd, tag, 1 ))
    {
        if (cmd == 'W')
        {
            fill = malloc( FILL_CHUNK );
            if (!fill) { check( 0, "poke-client: out of memory" ); CloseHandle( h ); return; }
            while (off < FILL_TOTAL)
            {
                fill_pattern( fill, 0x33, off, FILL_CHUNK );
                if (!write_exact_ex( h, fill, FILL_CHUNK, &err, 1, 10000 ))
                {
                    printf( "FAIL poke-client write err=%lu off=%lu\n", err, off );
                    fflush( stdout );
                    free( fill );
                    CloseHandle( h );
                    return;
                }
                off += FILL_CHUNK;
            }
            free( fill );
        }
        /* Stay completely silent so the user's bridge socket is at a clean frame boundary. */
        printf( "poke=ready\n" );
        fflush( stdout );
        Sleep( 20000 );
    }
    CloseHandle( h );
}

static void mode_unread( const char *name, const char *tag, DWORD seconds )
{
    HANDLE h = open_client_pipe( name, 0, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'F', tag, 0 ))
    {
        printf( "ok unread: holding %s for %lu s without reading\n", tag, seconds );
        fflush( stdout );
        Sleep( seconds * 1000 );
    }
    CloseHandle( h );
}

static void mode_rst_flush( const char *name, const char *tag )
{
    char what[220];
    DWORD n = 0, err = 0;
    ULONGLONG t0, elapsed;
    BOOL ok;
    HANDLE h = open_client_pipe( name, 0, 0 );

    if (h == INVALID_HANDLE_VALUE) return;
    if (send_cmd( h, 'H', tag, 0 ))
    {
        SetLastError( 0xdeadbeef );
        if (!WriteFile( h, msg_hold, (DWORD)strlen( msg_hold ), &n, NULL ) || n != strlen( msg_hold ))
        {
            snprintf( what, sizeof(what), "rst-flush: write failed (err %lu, n %lu)", GetLastError(), n );
            check( 0, what );
        }
        else
        {
            printf( "rst-flush=waiting\n" );
            fflush( stdout );
            t0 = GetTickCount64();
            SetLastError( 0xdeadbeef );
            ok = FlushFileBuffers( h );
            elapsed = GetTickCount64() - t0;
            err = ok ? 0 : GetLastError();
            snprintf( what, sizeof(what), "rst-flush: ok=%d err=%lu ms=%lu (expected ok=0)",
                      ok ? 1 : 0, err, (unsigned long)elapsed );
            printf( "rst-flush ok=%d err=%lu ms=%lu\n", ok ? 1 : 0, err, (unsigned long)elapsed );
            fflush( stdout );
            check( !ok && err != 0, what );
        }
    }
    CloseHandle( h );
}

int main( int argc, char **argv )
{
    const char *mode = argc > 1 ? argv[1] : "";

    if (!strcmp( mode, "serve" ) && argc > 5)
        mode_serve( argv[2], argv[3], argv[4], strtoul( argv[5], NULL, 0 ), argc > 6 ? argv[6] : NULL );
    else if (!strcmp( mode, "flush" ) && argc > 3) mode_flush( argv[2], argv[3] );
    else if (!strcmp( mode, "msg2" ) && argc > 3) mode_msg2( argv[2], argv[3] );
    else if (!strcmp( mode, "zero" ) && argc > 3) mode_zero( argv[2], argv[3] );
    else if (!strcmp( mode, "partial" ) && argc > 3) mode_partial( argv[2], argv[3] );
    else if (!strcmp( mode, "noflush" ) && argc > 3) mode_noflush( argv[2], argv[3] );
    else if (!strcmp( mode, "close" ) && argc > 3) mode_close( argv[2], argv[3] );
    else if (!strcmp( mode, "kill" ) && argc > 3) mode_kill( argv[2], argv[3] );
    else if (!strcmp( mode, "client-flush" ) && argc > 3) mode_client_flush( argv[2], argv[3] );
    else if (!strcmp( mode, "burst" ) && argc > 3) mode_burst( argv[2], argv[3] );
    else if (!strcmp( mode, "burst-client" ) && argc > 3) mode_burst_client( argv[2], argv[3] );
    else if (!strcmp( mode, "big" ) && argc > 3) mode_big( argv[2], argv[3] );
    else if (!strcmp( mode, "both" ) && argc > 3) mode_both( argv[2], argv[3] );
    else if (!strcmp( mode, "cancel" ) && argc > 3) mode_cancel( argv[2], argv[3] );
    else if (!strcmp( mode, "cancel-mid" ) && argc > 3) mode_mid_client( argv[2], argv[3], 'V', "cancel-mid" );
    else if (!strcmp( mode, "nowait-mid" ) && argc > 3) mode_mid_client( argv[2], argv[3], 'U', "nowait-mid" );
    else if (!strcmp( mode, "poke-client" ) && argc > 5)
        mode_poke_client( argv[2], argv[3], argv[4], argv[5][0] );
    else if (!strcmp( mode, "unread" ) && argc > 4) mode_unread( argv[2], argv[3], strtoul( argv[4], NULL, 0 ) );
    else if (!strcmp( mode, "rst-flush" ) && argc > 3) mode_rst_flush( argv[2], argv[3] );
    else
    {
        printf( "FAIL usage\n" );
        failures++;
    }
    printf( "%s=%s\n", mode, failures ? "FAIL" : "PASS" );
    fflush( stdout );
    return failures ? 1 : 0;
}
