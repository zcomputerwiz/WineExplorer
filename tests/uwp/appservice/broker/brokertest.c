/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Raw-protocol test of the app-service broker (appservicebroker.exe, wine/appservice_broker.h), for Wine's x64 and
 * x86 builds. One executable, three roles:
 *
 *   brokertest main FAMILY OUTDIR   the desktop runner: starts the broker, activates the package's applications,
 *                                   prints PASS/FAIL lines
 *   brokertest host OUTDIR          activated as FAMILY!Host: hosts the in-process services, answers every request
 *   brokertest other OUTDIR         activated as FAMILY!Other: may not host; opens a service as a packaged caller
 *   brokertest silent OUTDIR        started by main: opens 64 pipes and never writes (D1)
 *   brokertest share OUTDIR FAMILY  activated as FAMILY!Other: one of two senders of the family (it starts the
 *                                   other, "share OUTDIR FAMILY 1"), G2's share
 *   brokertest pipes OUTDIR         activated as FAMILY!Other: starts 8 "pipechild OUTDIR N", each 8 pipes (G2)
 *   brokertest elevated FAMILY OUTDIR   started by main with its full token: it may open, the Host it starts may not host or launch
 *   brokertest handover PID PIPE PIPE OUTDIR  started by main with its full token: writes into two connections that main opened, and lends
 *                                       main one of its own
 *   brokertest lend OUTDIR              the same with elevation enforced, where the handover role is started by hand: its arguments are in lend.txt
 *   brokertest cost OUTDIR              the time of a thousand messages, one after the other
 *   brokertest starthost FAMILY OUTDIR  an ordinary Host for the elevated role, where that is started by hand (a machine with
 *                                       elevation enforced: nothing else shows how the broker treats an elevated client)
 *   brokertest impersonate OUTDIR       the same machine: an ordinary program that impersonates its linked token
 *
 * The host's answers: "name?" gives "<service name as the caller wrote it>|<caller family>", "quit" ends the host,
 * "slow" makes that connection's later messages over 16 bytes slow (an ACK per chunk 50 ms late, the answer "got N"),
 * "sink" the same with ACKs at once,
 * anything else comes back unchanged. The host ACCEPTs every connection at once, except com.wineexplorer.lateaccept
 * (after 2 s) and com.wineexplorer.refuse (closed without an accept). MinGW build: build-brokertest.sh.
 */

#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <sddl.h>
#include <shobjidl.h>

#include "wine/wex_pipe.h"
#include "wine/appservice_broker.h"

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#define HDR sizeof(struct appservice_header)
#define CHUNK (APPSERVICE_PIPE_MESSAGE - HDR)
#define STASH_MAX 64
#define CONN_MAX 256    /* connection ids this test tracks (the broker counts them up from 1, two per open) */

static int failures;
static WCHAR outdir[MAX_PATH];

static void check( BOOL ok, const char *what, ... )
{
    va_list args;

    printf( ok ? "PASS " : "FAIL " );
    va_start( args, what );
    vprintf( what, args );
    va_end( args );
    printf( "\n" );
    fflush( stdout );
    if (!ok) failures++;
}

/* ---- deadlines on a loaded runner (B281) ----
 * A wait for something the broker is expected to do (an answer, an acknowledgement, room in the pipe) is a liveness
 * deadline, not a measurement: on a runner whose load is several times its processor count it is stretched by
 * 1 + load / processors (at most 6), read from /proc/loadavg at most once a second; WEX_TEST_TIME_FACTOR (1-20)
 * overrides it. Checks that measure an elapsed time keep their own wall-clock limits. */

static DWORD time_factor(void)
{
    static DWORD factor = 1, last;
    static BOOL fixed;
    char buffer[64];
    SYSTEM_INFO info;
    double load;
    FILE *f;

    if (fixed) return factor;
    if (GetEnvironmentVariableA( "WEX_TEST_TIME_FACTOR", buffer, sizeof(buffer) ) && atoi( buffer ) >= 1)
    {
        factor = min( atoi( buffer ), 20 );
        fixed = TRUE;
        return factor;
    }
    if (last && GetTickCount() - last < 1000) return factor;
    last = GetTickCount() | 1;
    GetSystemInfo( &info );
    if ((f = fopen( "Z:\\proc\\loadavg", "r" )))
    {
        if (fscanf( f, "%lf", &load ) == 1 && info.dwNumberOfProcessors)
        {
            DWORD next = 1 + (DWORD)(load / info.dwNumberOfProcessors);
            next = min( next, 6 );
            if (next != factor) printf( "INFO deadlines x%lu (load %.1f, %lu processors)\n", next, load,
                                        info.dwNumberOfProcessors );
            factor = next;
        }
        fclose( f );
    }
    return factor;
}

static DWORD deadline( DWORD ms )
{
    return ms * time_factor();
}

/* ---- the wire ---- */

struct msg
{
    struct appservice_header hdr;
    BYTE payload[CHUNK];
    DWORD payload_len;
};

struct endpoint
{
    HANDLE pipe;
    HANDLE event;
    struct msg *stash;      /* messages read while waiting for something else (STASH_MAX, on the heap) */
    unsigned int stashed;
    UINT64 unacked[CONN_MAX];   /* per connection id, bytes sent and not acknowledged */
};

static BOOL pipe_name( WCHAR *name, size_t size )
{
    char buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    DWORD len, session = 0;
    WCHAR *sid;
    HANDLE token;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    if (!GetTokenInformation( token, TokenUser, buffer, sizeof(buffer), &len )) return FALSE;
    CloseHandle( token );
    if (!ConvertSidToStringSidW( user->User.Sid, &sid )) return FALSE;
    ProcessIdToSessionId( GetCurrentProcessId(), &session );
    swprintf( name, size, L"%ls%ls-%lu", APPSERVICE_PIPE_PREFIX, sid, session );
    LocalFree( sid );
    return TRUE;
}

static BOOL ep_connect( struct endpoint *ep, DWORD timeout )
{
    WCHAR name[256];
    DWORD start = GetTickCount();

    timeout = deadline( timeout );
    memset( ep, 0, sizeof(*ep) );
    if (!(ep->stash = malloc( STASH_MAX * sizeof(*ep->stash) ))) return FALSE;
    if (!pipe_name( name, ARRAY_SIZE(name) )) return FALSE;
    ep->event = CreateEventW( NULL, TRUE, FALSE, NULL );
    for (;;)
    {
        ep->pipe = wex_pipe_connect( name, 1000 );
        if (ep->pipe != INVALID_HANDLE_VALUE) return TRUE;
        if (GetTickCount() - start > timeout) return FALSE;
        Sleep( 100 );
    }
}

/* an endpoint for a connection that is there, or for a new one where who writes counts, not who opened: wex_pipe_connect's quality of service
 * keeps the identity of the open */
static BOOL ep_dynamic( struct endpoint *ep, HANDLE pipe )
{
    DWORD mode = PIPE_READMODE_MESSAGE;
    WCHAR name[256];

    memset( ep, 0, sizeof(*ep) );
    if (!(ep->stash = malloc( STASH_MAX * sizeof(*ep->stash) )) || !(ep->event = CreateEventW( NULL, TRUE, FALSE, NULL ))) return FALSE;
    if ((ep->pipe = pipe)) return TRUE;
    if (!pipe_name( name, ARRAY_SIZE(name) )) return FALSE;
    WaitNamedPipeW( name, deadline( 5000 ) );
    ep->pipe = CreateFileW( name, GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL );
    return ep->pipe != INVALID_HANDLE_VALUE && SetNamedPipeHandleState( ep->pipe, &mode, NULL, NULL );
}

static void ep_close( struct endpoint *ep )
{
    if (ep->pipe && ep->pipe != INVALID_HANDLE_VALUE) CloseHandle( ep->pipe );
    if (ep->event) CloseHandle( ep->event );
    free( ep->stash );
    ep->stash = NULL;
    ep->pipe = NULL;
}

static BOOL send_raw( struct endpoint *ep, UINT16 kind, UINT32 conn, UINT32 req, UINT32 status, UINT32 flags,
                      UINT64 total, const void *payload, DWORD len )
{
    static BYTE buffer[APPSERVICE_PIPE_MESSAGE];
    struct appservice_header *hdr = (struct appservice_header *)buffer;
    DWORD done;

    memset( hdr, 0, HDR );
    hdr->magic = APPSERVICE_MAGIC;
    hdr->version = APPSERVICE_VERSION;
    hdr->kind = kind;
    hdr->size = HDR + len;
    hdr->connection = conn;
    hdr->request_id = req;
    hdr->status = status;
    hdr->flags = flags;
    hdr->total = total;
    if (len) memcpy( buffer + HDR, payload, len );
    return !wex_pipe_io( ep->pipe, TRUE, buffer, HDR + len, &done, ep->event, deadline( 10000 ) ) && done == HDR + len;
}

static BOOL read_raw( struct endpoint *ep, struct msg *m, DWORD timeout )
{
    static BYTE buffer[APPSERVICE_PIPE_MESSAGE];
    DWORD size, err;

    if ((err = wex_pipe_io( ep->pipe, FALSE, buffer, sizeof(buffer), &size, ep->event, timeout )))
    {
        SetLastError( err );
        return FALSE;
    }
    if (size < HDR) return FALSE;
    memcpy( &m->hdr, buffer, HDR );
    m->payload_len = size - HDR;
    memcpy( m->payload, buffer + HDR, m->payload_len );
    return m->hdr.magic == APPSERVICE_MAGIC && m->hdr.size == size;
}

/* the next message that matches (kind, connection when conn is not ~0); others are stashed. ACKs are applied. */
static BOOL wait_for( struct endpoint *ep, UINT16 kind, UINT32 conn, struct msg *out, DWORD timeout )
{
    DWORD start = GetTickCount();
    unsigned int i;

    timeout = deadline( timeout );   /* every caller expects the message: a liveness deadline */
    for (;;)
    {
        for (i = 0; i < ep->stashed; i++)
        {
            if (ep->stash[i].hdr.kind != kind || (conn != ~0u && ep->stash[i].hdr.connection != conn)) continue;
            *out = ep->stash[i];
            memmove( &ep->stash[i], &ep->stash[i + 1], (ep->stashed - i - 1) * sizeof(ep->stash[0]) );
            ep->stashed--;
            return TRUE;
        }
        if (GetTickCount() - start > timeout) return FALSE;
        if (!read_raw( ep, out, timeout - (GetTickCount() - start) + 1 )) return FALSE;
        if (out->hdr.kind == APPSERVICE_ACK)
        {
            if (out->hdr.connection < CONN_MAX) ep->unacked[out->hdr.connection] -= out->hdr.total;
            if (kind == APPSERVICE_ACK && (conn == ~0u || out->hdr.connection == conn)) return TRUE;
            continue;
        }
        if (out->hdr.kind == kind && (conn == ~0u || out->hdr.connection == conn)) return TRUE;
        if (ep->stashed < STASH_MAX) ep->stash[ep->stashed++] = *out;
    }
}

/* a whole message in chunks, inside the window */
static BOOL send_message( struct endpoint *ep, UINT32 conn, UINT32 req, BOOL response, UINT32 status,
                          const BYTE *data, UINT64 len )
{
    UINT64 sent = 0;
    struct msg m;

    do
    {
        DWORD n = len - sent > CHUNK ? CHUNK : (DWORD)(len - sent);
        UINT32 flags = (response ? APPSERVICE_FLAG_RESPONSE : 0) | (!sent ? APPSERVICE_FLAG_FIRST : 0) |
                       (sent + n == len ? APPSERVICE_FLAG_LAST : 0);

        /* wait_for applies every ACK it reads */
        while (ep->unacked[conn] + n > APPSERVICE_WINDOW)
            if (!wait_for( ep, APPSERVICE_ACK, conn, &m, 10000 )) return FALSE;
        if (!send_raw( ep, APPSERVICE_DATA, conn, req, status, flags, sent ? 0 : len, data + sent, n )) return FALSE;
        ep->unacked[conn] += n;
        sent += n;
    } while (sent < len);
    return TRUE;
}

/* a whole message of conn (any connection when conn is ~0u); free(*data) */
static BOOL recv_message( struct endpoint *ep, UINT32 *conn, UINT32 *req, UINT32 *flags, UINT32 *status,
                          BYTE **data, UINT64 *len, DWORD timeout )
{
    UINT64 got = 0, total;
    struct msg m;

    *data = NULL;
    *len = 0;
    if (!wait_for( ep, APPSERVICE_DATA, *conn, &m, timeout )) return FALSE;
    if (!(m.hdr.flags & APPSERVICE_FLAG_FIRST)) return FALSE;
    *conn = m.hdr.connection;
    *req = m.hdr.request_id;
    *flags = m.hdr.flags;
    *status = m.hdr.status;
    total = m.hdr.total;
    if (total > APPSERVICE_MAX_MESSAGE || !(*data = malloc( total + 1 ))) return FALSE;
    for (;;)
    {
        if (m.payload_len > total - got) return FALSE;
        memcpy( *data + got, m.payload, m.payload_len );
        got += m.payload_len;
        if (m.payload_len) send_raw( ep, APPSERVICE_ACK, *conn, 0, 0, 0, m.payload_len, NULL, 0 );
        if (m.hdr.flags & APPSERVICE_FLAG_LAST) break;
        if (!wait_for( ep, APPSERVICE_DATA, *conn, &m, timeout )) return FALSE;
    }
    (*data)[got] = 0;
    *len = got;
    return got == total;
}

static UINT32 next_req = 1;

static BOOL open_service( struct endpoint *ep, const WCHAR *family, const WCHAR *name, UINT32 *status, UINT32 *conn,
                          DWORD timeout )
{
    BYTE payload[1024];
    size_t flen = wcslen( family ) * sizeof(WCHAR), nlen = wcslen( name ) * sizeof(WCHAR);
    UINT32 req = next_req++;
    struct msg m;

    *status = ~0u;
    *conn = 0;
    memcpy( payload, family, flen );
    memcpy( payload + flen, name, nlen );
    if (!send_raw( ep, APPSERVICE_OPEN, 0, req, 0, 0, flen, payload, flen + nlen )) return FALSE;
    if (!wait_for( ep, APPSERVICE_OPENED, ~0u, &m, timeout ) || m.hdr.request_id != req) return FALSE;
    *status = m.hdr.status;
    *conn = m.hdr.connection;
    return TRUE;
}

/* a request and its response on conn */
static BOOL request( struct endpoint *ep, UINT32 conn, const BYTE *data, UINT64 len, UINT32 *status, BYTE **answer,
                     UINT64 *answer_len )
{
    UINT32 req = next_req++, rconn = conn, rreq, flags;

    *answer = NULL;
    *answer_len = 0;
    *status = ~0u;
    if (!send_message( ep, conn, req, FALSE, 0, data, len )) return FALSE;
    if (!recv_message( ep, &rconn, &rreq, &flags, status, answer, answer_len, 30000 )) return FALSE;
    return rreq == req && (flags & APPSERVICE_FLAG_RESPONSE);
}

static void write_file( const WCHAR *name, const char *text )
{
    WCHAR path[MAX_PATH], tmp[MAX_PATH];
    FILE *f;

    swprintf( path, MAX_PATH, L"%ls\\%ls", outdir, name );
    swprintf( tmp, MAX_PATH, L"%ls.tmp", path );
    if (!(f = _wfopen( tmp, L"ab" ))) return;
    fputs( text, f );
    fclose( f );
    MoveFileExW( tmp, path, MOVEFILE_REPLACE_EXISTING );
}

static void append_file( const WCHAR *name, const char *text )
{
    WCHAR path[MAX_PATH];
    FILE *f;

    swprintf( path, MAX_PATH, L"%ls\\%ls", outdir, name );
    if (!(f = _wfopen( path, L"ab" ))) return;
    fputs( text, f );
    fclose( f );
}

static char *read_file( const WCHAR *name, DWORD timeout )
{
    WCHAR path[MAX_PATH];
    DWORD start = GetTickCount();
    char *text;
    FILE *f;
    long size;

    swprintf( path, MAX_PATH, L"%ls\\%ls", outdir, name );
    while (!(f = _wfopen( path, L"rb" )))
    {
        if (GetTickCount() - start > timeout) return NULL;
        Sleep( 100 );
    }
    fseek( f, 0, SEEK_END );
    size = ftell( f );
    fseek( f, 0, SEEK_SET );
    text = calloc( 1, size + 1 );
    fread( text, 1, size, f );
    fclose( f );
    return text;
}

/* ---- the host ---- */

/* the host keeps one message under way per connection, so that chunks of different connections may interleave */
struct assembly
{
    BYTE   *data;
    UINT64  total, got;
    UINT32  req;
};

static UINT32 launch_status( struct endpoint *ep, UINT32 req, const WCHAR *app, const WCHAR *group, UINT32 total );

static int run_host(void)
{
    static WCHAR names[CONN_MAX][APPSERVICE_NAME_MAX + 1], families[CONN_MAX][128];
    static struct assembly assemblies[CONN_MAX];
    static BOOL open[CONN_MAX];
    static int slow[CONN_MAX];  /* 1: "slow", 2: "sink" */
    struct assembly *as;
    BOOL had = FALSE, quit = FALSE;
    struct endpoint ep;
    struct msg m;
    DWORD idle_since = 0;
    char line[600];
    int i, count;

    if (!ep_connect( &ep, 10000 )) return 2;
    send_raw( &ep, APPSERVICE_HOST, 0, 1, 0, 0, 0, NULL, 0 );
    if (!wait_for( &ep, APPSERVICE_HOSTED, ~0u, &m, 10000 )) return 3;
    /* the package's image, for the token swap case of the main test */
    if (GetModuleFileNameA( NULL, line, sizeof(line) ) < sizeof(line)) write_file( L"host-image.txt", line );
    sprintf( line, "hosted 0x%08x\n", (unsigned)m.hdr.status );
    if (m.hdr.status)
    {
        sprintf( line, "hosted 0x%08x launch 0x%08x\n", (unsigned)m.hdr.status, launch_status( &ep, 2, L"", L"", 0 ) );
        write_file( L"host-ready.txt", line );
        return 4;
    }
    write_file( L"host-ready.txt", line );
    while (!quit)
    {
        for (i = count = 0; i < CONN_MAX; i++) count += open[i];
        if (had && !count)
        {
            if (!idle_since) idle_since = GetTickCount();
            else if (GetTickCount() - idle_since > 3000) break;
        }
        else idle_since = 0;
        if (ep.stashed)
        {
            m = ep.stash[0];
            memmove( &ep.stash[0], &ep.stash[1], (ep.stashed - 1) * sizeof(ep.stash[0]) );
            ep.stashed--;
        }
        else if (!read_raw( &ep, &m, 500 ))
        {
            if (GetLastError() == ERROR_BROKEN_PIPE) break;
            continue;
        }
        if (m.hdr.connection >= CONN_MAX) continue;
        as = &assemblies[m.hdr.connection];
        switch (m.hdr.kind)
        {
        case APPSERVICE_ACK:
            ep.unacked[m.hdr.connection] -= m.hdr.total;
            break;
        case APPSERVICE_DATA:
            if (m.hdr.flags & APPSERVICE_FLAG_FIRST)
            {
                /* G2: which connections had a message over 64 MB admitted (its first chunk came on) */
                if (m.hdr.total > 64 * 1024 * 1024)
                {
                    sprintf( line, "big %u\n", m.hdr.connection );
                    append_file( L"host-big.txt", line );
                }
                free( as->data );
                /* a slow connection keeps only the length of a message over 16 bytes */
                as->data = malloc( slow[m.hdr.connection] && m.hdr.total > 16 ? 17 : m.hdr.total + 1 );
                as->total = m.hdr.total;
                as->got = 0;
                as->req = m.hdr.request_id;
            }
            if (!as->data || m.payload_len > as->total - as->got) break;
            if (slow[m.hdr.connection] && as->total > 16)
            {
                /* D2: a receiver that acknowledges a chunk every 50 ms ("slow"), G1: at once ("sink"); the answer is
                 * the length it got */
                as->got += m.payload_len;
                if (slow[m.hdr.connection] == 1) Sleep( 50 );
                if (m.payload_len) send_raw( &ep, APPSERVICE_ACK, m.hdr.connection, 0, 0, 0, m.payload_len, NULL, 0 );
                if (!(m.hdr.flags & APPSERVICE_FLAG_LAST)) break;
                count = sprintf( line, "got %llu", (unsigned long long)as->got );
                send_message( &ep, m.hdr.connection, as->req, TRUE, APPSERVICE_RESPONSE_SUCCESS, (BYTE *)line, count );
                free( as->data );
                as->data = NULL;
                break;
            }
            memcpy( as->data + as->got, m.payload, m.payload_len );
            as->got += m.payload_len;
            if (m.payload_len) send_raw( &ep, APPSERVICE_ACK, m.hdr.connection, 0, 0, 0, m.payload_len, NULL, 0 );
            if (!(m.hdr.flags & APPSERVICE_FLAG_LAST)) break;
            if (as->got == 5 && !memcmp( as->data, "name?", 5 ))
            {
                int n = sprintf( line, "%ls|%ls", names[m.hdr.connection], families[m.hdr.connection] );
                send_message( &ep, m.hdr.connection, as->req, TRUE, APPSERVICE_RESPONSE_SUCCESS, (BYTE *)line, n );
            }
            else
            {
                if (as->got == 8 && !memcmp( as->data, "announce", 8 ))
                {
                    /* W1: a response of the protocol's largest size, its first chunk only: the broker reserves it
                     * toward the caller's process and keeps it reserved (never all acknowledged) */
                    static BYTE zeros[CHUNK];

                    send_raw( &ep, APPSERVICE_DATA, m.hdr.connection, as->req, APPSERVICE_RESPONSE_SUCCESS,
                              APPSERVICE_FLAG_RESPONSE | APPSERVICE_FLAG_FIRST, APPSERVICE_MAX_MESSAGE, zeros, CHUNK );
                    ep.unacked[m.hdr.connection] += CHUNK;
                    free( as->data );
                    as->data = NULL;
                    break;
                }
                quit = as->got == 4 && !memcmp( as->data, "quit", 4 );
                if (as->got == 4 && !memcmp( as->data, "slow", 4 )) slow[m.hdr.connection] = 1;
                if (as->got == 4 && !memcmp( as->data, "sink", 4 )) slow[m.hdr.connection] = 2;
                send_message( &ep, m.hdr.connection, as->req, TRUE, APPSERVICE_RESPONSE_SUCCESS, as->data, as->got );
            }
            free( as->data );
            as->data = NULL;
            break;
        }
        if (m.hdr.kind == APPSERVICE_INCOMING)
        {
            size_t nlen = m.hdr.total / sizeof(WCHAR), flen = (m.payload_len - m.hdr.total) / sizeof(WCHAR);
            memcpy( names[m.hdr.connection], m.payload, nlen * sizeof(WCHAR) );
            names[m.hdr.connection][nlen] = 0;
            memcpy( families[m.hdr.connection], m.payload + m.hdr.total, flen * sizeof(WCHAR) );
            families[m.hdr.connection][flen] = 0;
            open[m.hdr.connection] = had = TRUE;
            sprintf( line, "incoming %u %ls|%ls\n", m.hdr.connection, names[m.hdr.connection], families[m.hdr.connection] );
            append_file( L"host-log.txt", line );
            /* the open is answered once the provider accepts: "refuse" closes first (the opener gets AppUnavailable),
             * "lateaccept" accepts after 2 s, every other connection at once */
            if (!wcsicmp( names[m.hdr.connection], L"com.wineexplorer.refuse" ))
            {
                send_raw( &ep, APPSERVICE_CLOSE, m.hdr.connection, 0, 0, 0, 0, NULL, 0 );
                open[m.hdr.connection] = FALSE;
            }
            else
            {
                if (!wcsicmp( names[m.hdr.connection], L"com.wineexplorer.lateaccept" )) Sleep( 2000 );
                send_raw( &ep, APPSERVICE_ACCEPT, m.hdr.connection, 0, 0, 0, 0, NULL, 0 );
            }
        }
        else if (m.hdr.kind == APPSERVICE_CLOSED)
        {
            open[m.hdr.connection] = FALSE;
            free( as->data );
            as->data = NULL;
            sprintf( line, "closed %u %u\n", m.hdr.connection, (unsigned)m.hdr.status );
            append_file( L"host-log.txt", line );
        }
    }
    if (quit) Sleep( 500 );
    append_file( L"host-log.txt", "host ends\n" );
    ep_close( &ep );
    return 0;
}

/* ---- full-trust launches (phase 5) ---- */

static BOOL packaged(void);

/* the full-trust processes write here: they get no output directory (their command line is the record's) */
static void fulltrust_log_path( WCHAR *path, DWORD size )
{
    DWORD len = GetTempPathW( size, path );
    swprintf( path + len, size - len, L"wex-brokertest-fulltrust.txt" );
}

/* a full-trust process of Other: one line with its arguments and whether it has the package identity */
static int run_fulltrust(void)
{
    const WCHAR *cmd = GetCommandLineW();
    WCHAR path[MAX_PATH];
    char line[600];
    HANDLE file;
    DWORD done;
    int len;

    if (*cmd == '"') cmd = wcschr( cmd + 1, '"' ) ? wcschr( cmd + 1, '"' ) + 1 : cmd + wcslen( cmd );
    else while (*cmd && *cmd != ' ') cmd++;
    if (*cmd == ' ') cmd++;
    len = snprintf( line, sizeof(line), "%ls|package %d\n", cmd, packaged() );
    fulltrust_log_path( path, ARRAY_SIZE(path) );
    file = CreateFileW( path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return 3;
    WriteFile( file, line, len, &done, NULL );
    CloseHandle( file );
    return 0;
}

/* LAUNCH: app and group as the message carries them (total: the application's bytes, or ~0u for the real length) */
static BOOL send_launch( struct endpoint *ep, UINT32 req, const WCHAR *app, const WCHAR *group, UINT32 total )
{
    WCHAR payload[600];
    size_t alen = wcslen( app ), glen = wcslen( group );

    memcpy( payload, app, alen * sizeof(WCHAR) );
    memcpy( payload + alen, group, glen * sizeof(WCHAR) );
    return send_raw( ep, APPSERVICE_LAUNCH, 0, req, 0, 0, total == ~0u ? alen * sizeof(WCHAR) : total, payload,
                     (alen + glen) * sizeof(WCHAR) );
}

static UINT32 launch_status( struct endpoint *ep, UINT32 req, const WCHAR *app, const WCHAR *group, UINT32 total )
{
    struct msg m;

    if (!send_launch( ep, req, app, group, total )) return 0xfffffffe;
    if (!wait_for( ep, APPSERVICE_LAUNCHED, ~0u, &m, 20000 ) || m.hdr.request_id != req) return 0xffffffff;
    return m.hdr.status;
}

/* Other's launches; results in other-launch.txt */
static void other_launches( struct endpoint *ep )
{
    unsigned int ok = 0, denied = 0, other = 0, i;
    char line[2000];
    struct msg m;
    int n;

    n = sprintf( line, "own 0x%08x\n", launch_status( ep, 200, L"", L"", ~0u ) );
    n += sprintf( line + n, "own_group 0x%08x\n", launch_status( ep, 201, L"", L"Second", ~0u ) );
    n += sprintf( line + n, "app_other_case 0x%08x\n", launch_status( ep, 202, L"other", L"", ~0u ) );
    n += sprintf( line + n, "group_other_case 0x%08x\n", launch_status( ep, 203, L"", L"second", ~0u ) );
    n += sprintf( line + n, "app_without 0x%08x\n", launch_status( ep, 204, L"Host", L"", ~0u ) );
    n += sprintf( line + n, "app_unknown 0x%08x\n", launch_status( ep, 205, L"NoSuchApp", L"", ~0u ) );
    n += sprintf( line + n, "odd_total 0x%08x\n", launch_status( ep, 206, L"Other", L"", 3 ) );
    n += sprintf( line + n, "total_past_payload 0x%08x\n", launch_status( ep, 207, L"Other", L"", 64 ) );
    Sleep( 2000 );   /* the started processes are out of the count */

    /* eight at once: at most APPSERVICE_LAUNCHES_MAX in flight for one process, the rest refused */
    for (i = 0; i < 8; i++) send_launch( ep, 300 + i, L"", L"", ~0u );
    for (i = 0; i < 8; i++)
    {
        if (!wait_for( ep, APPSERVICE_LAUNCHED, ~0u, &m, 20000 )) break;
        if (!m.hdr.status) ok++;
        else if (m.hdr.status == (UINT32)E_ACCESSDENIED) denied++;
        else other++;
    }
    sprintf( line + n, "burst answers %u ok %u denied %u other %u\n", i, ok, denied, other );
    append_file( L"other-launch.txt", line );
}

/* the main side: a desktop caller is refused, then Other's results and what its full-trust processes wrote */
static void desktop_launch( struct endpoint *ep )
{
    WCHAR path[MAX_PATH];
    UINT32 status;

    fulltrust_log_path( path, ARRAY_SIZE(path) );
    DeleteFileW( path );
    status = launch_status( ep, 199, L"", L"", ~0u );
    check( status == (UINT32)E_ACCESSDENIED, "a desktop program's LAUNCH: E_ACCESSDENIED (%#x)", status );
}

static void fulltrust_checks(void)
{
    static const char want[] =
        "own 0x00000000\n"
        "own_group 0x00000000\n"
        "app_other_case 0x00000000\n"
        "group_other_case 0x80070057\n"
        "app_without 0x80080204\n"
        "app_unknown 0x80070490\n"
        "odd_total 0x80070057\n"
        "total_past_payload 0x80070057\n";
    static const char plain[] = "/InvokerPRAID: Other|package 1", group[] = "/InvokerPRAID: Other ft  \"two words\"|package 1";
    unsigned int ok = 0, denied = 0, other = 0, answers = 0, lines = 0, plains = 0, groups = 0, wanted;
    char *text, *p, *end, *burst;
    WCHAR path[MAX_PATH];
    DWORD start;
    HANDLE file;

    text = read_file( L"other-launch.txt", 5000 );
    burst = text ? strstr( text, "burst " ) : NULL;
    check( text && burst && burst - text == strlen( want ) && !strncmp( text, want, strlen( want ) ),
           "Other's launches and refusals:\n%s", text ? text : "(nothing)" );
    if (burst) sscanf( burst, "burst answers %u ok %u denied %u other %u", &answers, &ok, &denied, &other );
    check( answers == 8 && ok >= APPSERVICE_LAUNCHES_MAX && denied >= 1 && !other && ok + denied == 8,
           "eight launches at once: %u answered, %u started, %u refused (at most %u in flight), %u other", answers, ok,
           denied, APPSERVICE_LAUNCHES_MAX, other );
    free( text );

    /* every started process wrote its line: the record's parameters as they are, after the caller's application */
    wanted = 3 + ok;
    fulltrust_log_path( path, ARRAY_SIZE(path) );
    start = GetTickCount();
    do
    {
        char buffer[4096];
        DWORD size = 0;

        lines = plains = groups = 0;
        file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL );
        if (file != INVALID_HANDLE_VALUE)
        {
            ReadFile( file, buffer, sizeof(buffer) - 1, &size, NULL );
            CloseHandle( file );
        }
        buffer[size] = 0;
        for (p = buffer; *p; p = end + 1)
        {
            if (!(end = strchr( p, '\n' ))) break;
            *end = 0;
            lines++;
            if (!strcmp( p, plain )) plains++;
            else if (!strcmp( p, group )) groups++;
            else printf( "unexpected full-trust line: %s\n", p );
        }
        if (lines >= wanted) break;
        Sleep( 200 );
    } while (GetTickCount() - start < 15000);
    check( lines == wanted && groups == 1 && plains == wanted - 1,
           "the full-trust processes ran with the package: %u lines (%u wanted), %u plain, %u with the group's "
           "parameters", lines, wanted, plains, groups );
    DeleteFileW( path );
}

/* ---- the other application of the package ---- */

static int run_other( const WCHAR *family )
{
    struct endpoint ep;
    struct msg m;
    char line[600];
    UINT32 status, conn = 0;
    BYTE *answer;
    UINT64 len;

    if (!ep_connect( &ep, 10000 )) return 2;
    send_raw( &ep, APPSERVICE_HOST, 0, 1, 0, 0, 0, NULL, 0 );
    sprintf( line, "hosted 0x%08x\n", wait_for( &ep, APPSERVICE_HOSTED, ~0u, &m, 10000 ) ? (unsigned)m.hdr.status : 0xffffffffu );
    append_file( L"other.txt", line );
    if (!open_service( &ep, family, L"com.wineexplorer.probe", &status, &conn, 30000 ))
        sprintf( line, "answer none (open failed, status %#x, error %lu)\n", (unsigned)status, GetLastError() );
    else if (status)
        sprintf( line, "answer none (opened with status %u)\n", (unsigned)status );
    else if (!request( &ep, conn, (const BYTE *)"name?", 5, &status, &answer, &len ))
        sprintf( line, "answer none (request on %u failed, status %#x)\n", (unsigned)conn, (unsigned)status );
    else
    {
        sprintf( line, "answer %s\n", (char *)answer );
        free( answer ); answer = NULL;
    }
    append_file( L"other.txt", line );
    send_raw( &ep, APPSERVICE_CLOSE, conn, 0, 0, 0, 0, NULL, 0 );
    Sleep( 300 );
    other_launches( &ep );
    write_file( L"other-done.txt", "done\n" );
    ep_close( &ep );
    return 0;
}

/* ---- G2: a package family is one sender ---- */

#define GROUP_PIPES 32      /* BROKER_PIPES_PER_GROUP: BROKER_MAX_CLIENTS / 2 */

static BOOL activate( const WCHAR *family, const WCHAR *app, const WCHAR *args );

static BOOL packaged(void)
{
    LONG (WINAPI *pGetCurrentPackageFullName)( UINT32 *, WCHAR * );
    WCHAR name[256];
    UINT32 len = ARRAY_SIZE(name);

    pGetCurrentPackageFullName = (void *)GetProcAddress( GetModuleHandleW( L"kernel32.dll" ),
                                                         "GetCurrentPackageFullName" );
    return pGetCurrentPackageFullName && !pGetCurrentPackageFullName( &len, name );
}

static HANDLE spawn_self( const WCHAR *args )
{
    WCHAR image[MAX_PATH], cmd[2 * MAX_PATH + 64];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    GetModuleFileNameW( NULL, image, MAX_PATH );
    swprintf( cmd, ARRAY_SIZE(cmd), L"\"%ls\" %ls", image, args );
    if (!CreateProcessW( image, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return NULL;
    CloseHandle( pi.hThread );
    return pi.hProcess;
}

/* a sender of the family: Other (idx 0) and its child (idx 1, the same identity). Each announces one message of
 * APPSERVICE_MAX_MESSAGE to the Host and sends its first chunk only, so the broker reserves the whole message once
 * it admits it and keeps it reserved (its bytes are never all acknowledged). After main's stop both close; then
 * Other alone sends a whole 128 MB message (a packaged sender still gets the protocol's largest through). */
static int run_share( const WCHAR *family, int idx )
{
    UINT32 status = ~0u, conn = 0, rstatus = ~0u, rconn, rreq, flags, req;
    HANDLE child = NULL;
    struct endpoint ep;
    WCHAR args[MAX_PATH + 300], name[32];
    BYTE *data, *answer = NULL;
    char line[200], *text;
    UINT64 len;
    BOOL ok;

    if (!idx)
    {
        swprintf( args, ARRAY_SIZE(args), L"share \"%ls\" %ls 1", outdir, family );
        child = spawn_self( args );
    }
    if (!(data = calloc( 1, APPSERVICE_MAX_MESSAGE ))) return 2;
    ok = ep_connect( &ep, 10000 ) && open_service( &ep, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) &&
         !status && send_raw( &ep, APPSERVICE_DATA, conn, 1, 0, APPSERVICE_FLAG_FIRST, APPSERVICE_MAX_MESSAGE, data,
                              CHUNK );
    sprintf( line, "sent %d package %d\n", ok, packaged() );
    swprintf( name, ARRAY_SIZE(name), L"share-%d.txt", idx );
    write_file( name, line );
    text = read_file( L"share-stop.txt", 150000 );
    free( text );
    send_raw( &ep, APPSERVICE_CLOSE, conn, 0, 0, 0, 0, NULL, 0 );
    Sleep( 300 );
    if (!idx)
    {
        if (child)
        {
            WaitForSingleObject( child, 20000 );
            CloseHandle( child );
        }
        ok = open_service( &ep, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) && !status &&
             request( &ep, conn, (const BYTE *)"sink", 4, &rstatus, &answer, &len ) && len == 4;
        free( answer ); answer = NULL;
        if (ok)
        {
            req = next_req++;
            rconn = conn;
            ok = send_message( &ep, conn, req, FALSE, 0, data, APPSERVICE_MAX_MESSAGE ) &&
                 recv_message( &ep, &rconn, &rreq, &flags, &rstatus, &answer, &len, 30000 ) && rreq == req;
        }
        sprintf( line, "%s\n", ok && answer ? (char *)answer : "failed" );
        free( answer );
        write_file( L"share-alone.txt", line );
        send_raw( &ep, APPSERVICE_CLOSE, conn, 0, 0, 0, 0, NULL, 0 );
        Sleep( 300 );
    }
    free( data );
    ep_close( &ep );
    return 0;
}

static void share_by_family( const WCHAR *family )
{
    UINT32 status = ~0u, conn = 0, rstatus = ~0u;
    unsigned int bigs = 0;
    WCHAR args[MAX_PATH + 300];
    struct endpoint ep;
    BYTE *echo, *answer = NULL;
    char *text, *p, *t0, *t1, expect[64];
    UINT64 len, i, size = 8 * 1024 * 1024;
    DWORD start, elapsed = 0;
    BOOL ok;

    swprintf( args, ARRAY_SIZE(args), L"share \"%ls\" %ls", outdir, family );
    if (!activate( family, L"Other", args ))
    {
        check( FALSE, "G2: Other activated as a sender" );
        return;
    }
    t0 = read_file( L"share-0.txt", 30000 );
    t1 = read_file( L"share-1.txt", 30000 );
    check( t0 && t1 && !strcmp( t0, "sent 1 package 1\n" ) && !strcmp( t1, "sent 1 package 1\n" ),
           "G2: two processes of one family (Other and its child) each announce 128 MB to the Host: %s / %s",
           t0 ? t0 : "(none)\n", t1 ? t1 : "(none)\n" );
    free( t0 );
    free( t1 );
    Sleep( 1000 );
    if ((text = read_file( L"host-big.txt", 1000 )))
        for (p = text; (p = strstr( p, "big " )); p++) bigs++;
    free( text );
    check( bigs == 1, "G2: one of them is admitted, the other waits for its family's share (%u admitted)", bigs );

    /* a desktop program's 8 MB still fits the Host's budget (128 + 8 MB) */
    echo = malloc( size );
    for (i = 0; i < size; i++) echo[i] = (BYTE)(i * 13 + (i >> 12));
    start = GetTickCount();
    ok = ep_connect( &ep, 5000 ) && open_service( &ep, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) &&
         !status && request( &ep, conn, echo, size, &rstatus, &answer, &len ) && !rstatus && len == size &&
         !memcmp( answer, echo, size );
    elapsed = GetTickCount() - start;
    check( ok && elapsed < 10000, "G2: meanwhile a desktop program's 8 MB echo is answered (%lu ms)", elapsed );
    free( answer ); answer = NULL;
    free( echo );
    if (conn) send_raw( &ep, APPSERVICE_CLOSE, conn, 0, 0, 0, 0, NULL, 0 );
    ep_close( &ep );

    write_file( L"share-stop.txt", "stop\n" );
    text = read_file( L"share-alone.txt", 240000 );
    sprintf( expect, "got %llu\n", (unsigned long long)APPSERVICE_MAX_MESSAGE );
    check( text && !strcmp( text, expect ), "G2: a packaged sender alone sends 128 MB through: %s",
           text ? text : "(none)\n" );
    free( text );
    /* Other closes its pipe and ends before the next case counts the family's pipes */
    Sleep( 3000 );
}

/* the family's pipes: Other starts 8 children (the same identity), each opens 8 pipes and says HELLO on each */
static int run_pipes(void)
{
    WCHAR args[MAX_PATH + 32];
    HANDLE children[8];
    unsigned int i, n = 0;

    for (i = 0; i < 8; i++)
    {
        swprintf( args, ARRAY_SIZE(args), L"pipechild \"%ls\" %u", outdir, i );
        if ((children[n] = spawn_self( args ))) n++;
    }
    WaitForMultipleObjects( n, children, TRUE, 180000 );
    for (i = 0; i < n; i++) CloseHandle( children[i] );
    return 0;
}

static int run_pipechild( int idx )
{
    struct endpoint ep[8];
    unsigned int i, hello = 0;
    WCHAR name[32];
    char line[64], *text;
    struct msg m;

    for (i = 0; i < 8; i++)
        if (ep_connect( &ep[i], 3000 ) && send_raw( &ep[i], APPSERVICE_HELLO, 0, 50 + i, 0, 0, 0, NULL, 0 ) &&
            wait_for( &ep[i], APPSERVICE_HELLO, ~0u, &m, 5000 ))
            hello++;
    sprintf( line, "package %d hello %u\n", packaged(), hello );
    swprintf( name, ARRAY_SIZE(name), L"pipes-%d.txt", idx );
    write_file( name, line );
    text = read_file( L"pipes-stop.txt", 150000 );
    free( text );
    for (i = 0; i < 8; i++) ep_close( &ep[i] );
    return 0;
}

/* An identified pipe has no deadline (D1 sheds silent pipes only): without G2's cap, a family's processes that say
 * HELLO on 8 pipes each hold the broker's 64 slots and nobody else is served. With it the family has
 * BROKER_PIPES_PER_GROUP (32) identified pipes in all, the Host's one included, and a desktop program is served
 * meanwhile. 8 children so that the control run (no cap) fills every slot. */
static void pipes_per_group( const WCHAR *family )
{
    UINT32 status = ~0u, conn = 0, rstatus = ~0u;
    unsigned int i, hello = 0, pk = 0, h;
    WCHAR args[MAX_PATH + 32], name[32];
    struct endpoint ep;
    struct msg m;
    BYTE *answer = NULL;
    UINT64 len;
    char *text;
    int p;
    BOOL ok;

    swprintf( args, ARRAY_SIZE(args), L"pipes \"%ls\"", outdir );
    if (!activate( family, L"Other", args ))
    {
        check( FALSE, "G2: Other activated for the pipes" );
        return;
    }
    for (i = 0; i < 8; i++)
    {
        swprintf( name, ARRAY_SIZE(name), L"pipes-%u.txt", i );
        if (!(text = read_file( name, 120000 ))) continue;
        if (sscanf( text, "package %d hello %u", &p, &h ) == 2)
        {
            pk += p != 0;
            hello += h;
        }
        free( text );
    }
    check( pk == 8, "G2: the 8 children of the packaged app keep its identity (%u)", pk );
    check( hello == GROUP_PIPES - 1, "G2: the family's 8 processes x 8 pipes, HELLO on each: %u answered (with the "
           "Host's pipe the family's %u), the rest refused", hello, GROUP_PIPES );
    ok = ep_connect( &ep, 5000 ) && send_raw( &ep, APPSERVICE_HELLO, 0, 9, 0, 0, 0, NULL, 0 ) &&
         wait_for( &ep, APPSERVICE_HELLO, ~0u, &m, 5000 ) &&
         open_service( &ep, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) && !status &&
         request( &ep, conn, (const BYTE *)"ping", 4, &rstatus, &answer, &len ) && len == 4;
    free( answer );
    check( ok, "G2: meanwhile a desktop program connects, says HELLO and opens a service (%u)", status );
    if (conn) send_raw( &ep, APPSERVICE_CLOSE, conn, 0, 0, 0, 0, NULL, 0 );
    ep_close( &ep );
    write_file( L"pipes-stop.txt", "stop\n" );
    Sleep( 2000 );
}

/* ---- the runner ---- */

/* ---- B254: a pending package never reaches an impersonation token ---- */

#define TOKEN_WINE_PACKAGE ((TOKEN_INFORMATION_CLASS)1000)   /* TokenWinePackage (Wine's winternl.h) */
#define STATUS_NOT_FOUND_ ((LONG)0xc0000225)

static LONG (WINAPI *pNtSetInformationToken)( HANDLE, TOKEN_INFORMATION_CLASS, void *, ULONG );
static LONG (WINAPI *pNtQueryInformationToken)( HANDLE, TOKEN_INFORMATION_CLASS, void *, ULONG, ULONG * );

static LONG query_package( HANDLE token )
{
    BYTE buffer[4096];
    ULONG size = 0;

    return pNtQueryInformationToken( token, TOKEN_WINE_PACKAGE, buffer, sizeof(buffer), &size );
}

/* A desktop program gives a primary duplicate of its own token the Host application's package (pending: no image
 * checked), duplicates that as an impersonation token, impersonates it and opens the broker's pipe. The
 * impersonation token must carry no package, and the broker must see a desktop program: no HOST, no family. */
static void forged_package( const WCHAR *family )
{
    HMODULE ntdll = GetModuleHandleW( L"ntdll.dll" );
    HANDLE self = NULL, primary = NULL, imp = NULL;
    struct endpoint forged;
    WCHAR aumid[256];
    UINT32 status = ~0u, conn = 0, rstatus;
    BYTE *answer = NULL;
    UINT64 len;
    struct msg m;
    LONG ret;
    BOOL connected;

    pNtSetInformationToken = (void *)GetProcAddress( ntdll, "NtSetInformationToken" );
    pNtQueryInformationToken = (void *)GetProcAddress( ntdll, "NtQueryInformationToken" );
    swprintf( aumid, ARRAY_SIZE(aumid), L"%ls!Host", family );
    check( OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &self ) &&
           DuplicateTokenEx( self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &primary ),
           "B254: a primary duplicate of the own token" );
    ret = pNtSetInformationToken( primary, TOKEN_WINE_PACKAGE, aumid, wcslen( aumid ) * sizeof(WCHAR) );
    check( !ret, "B254: it takes the Host application's package, pending (0x%08lx)", ret );
    ret = query_package( primary );
    check( !ret, "B254: the primary token has it (0x%08lx)", ret );
    check( DuplicateTokenEx( primary, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &imp ),
           "B254: an impersonation duplicate" );
    ret = query_package( imp );
    check( ret == STATUS_NOT_FOUND_, "B254: the impersonation duplicate has no package (0x%08lx)", ret );

    /* the broker, opened while impersonating it */
    connected = SetThreadToken( NULL, imp ) && ep_connect( &forged, 5000 );
    RevertToSelf();
    check( connected, "B254: the pipe opened as the impersonation token" );
    if (connected)
    {
        BOOL ok;

        /* (each result is taken before it is printed: C evaluates arguments in no fixed order) */
        m.hdr.status = ~0u;
        ok = send_raw( &forged, APPSERVICE_HOST, 0, 1, 0, 0, 0, NULL, 0 ) &&
             wait_for( &forged, APPSERVICE_HOSTED, ~0u, &m, 5000 ) && m.hdr.status == E_ACCESSDENIED;
        check( ok, "B254: the broker sees a desktop program: HOST refused (0x%08x)", (unsigned)m.hdr.status );
        ok = open_service( &forged, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) && !status &&
             request( &forged, conn, (const BYTE *)"name?", 5, &rstatus, &answer, &len ) &&
             !strcmp( (char *)answer, "com.wineexplorer.probe|" );
        check( ok, "B254: the provider sees no family: %s", answer ? (char *)answer : "(none)" );
        free( answer );
        ep_close( &forged );
    }
    if (imp) CloseHandle( imp );
    if (primary) CloseHandle( primary );
    if (self) CloseHandle( self );
}

/* The route the broker's process-token cross-check closes: a pending package on a primary token, used as the thread
 * token to open the pipe (the server records that token by reference), then settled by CreateProcessAsUser of the
 * package's real image with the same token. The connection's token can then show a checked package; the opener's
 * own process token never had one, and the broker must refuse the caller. */
static void token_swap( const WCHAR *family )
{
    HMODULE ntdll = GetModuleHandleW( L"ntdll.dll" );
    HANDLE self = NULL, primary = NULL;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR aumid[256], image[MAX_PATH], cmd[MAX_PATH + 16];
    struct endpoint swapped;
    struct msg m;
    DWORD err = 0;
    char *text;
    LONG ret;
    BOOL connected, started, ok;

    pNtSetInformationToken = (void *)GetProcAddress( ntdll, "NtSetInformationToken" );
    pNtQueryInformationToken = (void *)GetProcAddress( ntdll, "NtQueryInformationToken" );
    if (!(text = read_file( L"host-image.txt", 1000 )))
    {
        check( FALSE, "token swap: the Host image is known" );
        return;
    }
    MultiByteToWideChar( CP_ACP, 0, text, -1, image, MAX_PATH );
    free( text );
    swprintf( aumid, ARRAY_SIZE(aumid), L"%ls!Host", family );
    ok = OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &self ) &&
         DuplicateTokenEx( self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &primary ) &&
         !pNtSetInformationToken( primary, TOKEN_WINE_PACKAGE, aumid, wcslen( aumid ) * sizeof(WCHAR) );
    check( ok, "token swap: a primary token with the Host application's package, pending" );
    if (!ok) goto done;
    if (!SetThreadToken( NULL, primary ))
    {
        /* Windows, and Wine with B257, refuse a primary token as a thread token: the route is closed at its source */
        err = GetLastError();
        check( err == ERROR_BAD_TOKEN_TYPE, "token swap: a primary token is refused as a thread token (error %lu)", err );
        goto done;
    }
    printf( "token swap: SetThreadToken took a primary token (a server without B257)\n" );
    connected = ep_connect( &swapped, 5000 );
    RevertToSelf();
    check( connected, "token swap: the pipe opened with the primary token as the thread token" );
    if (!connected) goto done;
    swprintf( cmd, ARRAY_SIZE(cmd), L"\"%ls\" swapped", image );
    if (!(started = CreateProcessAsUserW( primary, image, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )))
        err = GetLastError();
    else
    {
        if (WaitForSingleObject( pi.hProcess, 10000 )) TerminateProcess( pi.hProcess, 1 );
        CloseHandle( pi.hProcess );
        CloseHandle( pi.hThread );
    }
    ret = query_package( primary );
    printf( "token swap: CreateProcessAsUser of the Host image %s (%lu); the token's package query 0x%08lx\n",
            started ? "ran" : "failed", err, ret );
    /* the caller must never host: refused at identification (no HOSTED), or seen as what its token shows to the
     * broker (a desktop program here: HOSTED with E_ACCESSDENIED) */
    m.hdr.status = ~0u;
    ok = send_raw( &swapped, APPSERVICE_HOST, 0, 1, 0, 0, 0, NULL, 0 );
    if (ok && wait_for( &swapped, APPSERVICE_HOSTED, ~0u, &m, 5000 ))
    {
        UINT32 status = ~0u, conn = 0, rstatus;
        BYTE *answer = NULL;
        UINT64 len;

        check( m.hdr.status != 0, "token swap: the caller may not host (HOSTED 0x%08x)", (unsigned)m.hdr.status );
        /* and it never carries the package: the provider sees no family */
        ok = open_service( &swapped, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) && !status &&
             request( &swapped, conn, (const BYTE *)"name?", 5, &rstatus, &answer, &len ) &&
             !strcmp( (char *)answer, "com.wineexplorer.probe|" );
        check( ok, "token swap: the broker sees a desktop program, the provider no family: %s",
               answer ? (char *)answer : "(none)" );
        free( answer );
    }
    else
        check( ok, "token swap: the broker refuses the caller (no HOSTED)" );
    ep_close( &swapped );
done:
    if (primary) CloseHandle( primary );
    if (self) CloseHandle( self );
}

/* ---- the broker's limits ---- */

/* C3: progress is room used, not chunks: a sender that trickles a byte every 10 s is ended in about 30 s */
static void trickle_sender( struct endpoint *ep, const WCHAR *family )
{
    UINT32 status = ~0u, conn = 0, req = next_req++;
    DWORD start, elapsed;
    unsigned int sent = 0;
    struct msg m;
    BOOL closed = FALSE;

    if (!open_service( ep, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) || status)
    {
        check( FALSE, "C3: open for the trickling sender (%u)", status );
        return;
    }
    start = GetTickCount();
    send_raw( ep, APPSERVICE_DATA, conn, req, 0, APPSERVICE_FLAG_FIRST, 2 * CHUNK, "x", 1 );
    ep->unacked[conn] += 1;
    sent = 1;
    m.hdr.status = ~0u;
    while (GetTickCount() - start < 90000)
    {
        if ((closed = wait_for( ep, APPSERVICE_CLOSED, conn, &m, 10000 ))) break;
        send_raw( ep, APPSERVICE_DATA, conn, req, 0, 0, 0, "x", 1 );
        ep->unacked[conn] += 1;
        sent++;
    }
    elapsed = GetTickCount() - start;
    check( closed && m.hdr.status == APPSERVICE_CLOSED_RESOURCE_LIMITS && elapsed < 45000,
           "C3: a sender that trickles a byte every 10 s: CLOSED ResourceLimits (%u) after %lu ms, %u bytes",
           (unsigned)m.hdr.status, elapsed, sent );
}

/* R2: a sender that sends the first chunk of a message and stops loses the connection */
static void stalled_sender( struct endpoint *ep, const WCHAR *family, const BYTE *data )
{
    UINT32 status = ~0u, conn = 0;
    DWORD start;
    struct msg m;
    BOOL ok;

    check( open_service( ep, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) && !status,
           "R2: open for the stalled sender" );
    send_raw( ep, APPSERVICE_DATA, conn, next_req++, 0, APPSERVICE_FLAG_FIRST, 2 * CHUNK, data, CHUNK );
    ep->unacked[conn] += CHUNK;
    start = GetTickCount();
    m.hdr.status = ~0u;
    ok = wait_for( ep, APPSERVICE_CLOSED, conn, &m, 60000 ) && m.hdr.status == APPSERVICE_CLOSED_RESOURCE_LIMITS;
    check( ok, "R2: a sender stalled after its first chunk: CLOSED ResourceLimits (%u) after %lu ms",
           (unsigned)m.hdr.status, GetTickCount() - start );
}

/* R4: opens that wait for a provider count against the connections of the process; C2: over all its pipes (two
 * pipes of this process, 20 opens on each: 32 wait, 8 are refused) */
static void open_flood( const WCHAR *family )
{
    BYTE payload[1024];
    size_t flen = wcslen( family ) * sizeof(WCHAR), nlen = sizeof(L"com.wineexplorer.probe") - sizeof(WCHAR);
    struct endpoint flood[2];
    struct { unsigned int pipe, request, status; DWORD ms; } answers[40];
    unsigned int i, j, refused = 0, unavailable = 0, count = 0, quiet = 0;
    DWORD start;
    struct msg m;

    if (!ep_connect( &flood[0], 5000 ) || !ep_connect( &flood[1], 5000 ))
    {
        check( FALSE, "R4: two clients for the open flood" );
        return;
    }
    memcpy( payload, family, flen );
    memcpy( payload + flen, L"com.wineexplorer.probe", nlen );
    start = GetTickCount();
    for (j = 0; j < 2; j++)
        for (i = 0; i < 20; i++)
            send_raw( &flood[j], APPSERVICE_OPEN, 0, 100 + i, 0, 0, flen, payload, flen + nlen );
    /* the two pipes are read in turn, so that every answer has its time; the reading ends with the 40th answer or
     * after 6 s without one on either pipe (the waiting opens are answered when the started host has ended) */
    while (count < ARRAY_SIZE(answers) && quiet < 2 * 30)
    {
        for (j = 0; j < 2 && count < ARRAY_SIZE(answers); j++)
        {
            if (!wait_for( &flood[j], APPSERVICE_OPENED, ~0u, &m, 100 )) { quiet++; continue; }
            quiet = 0;
            answers[count].pipe = j;
            answers[count].request = m.hdr.request_id;
            answers[count].status = m.hdr.status;
            answers[count++].ms = GetTickCount() - start;
            if (m.hdr.status == APPSERVICE_STATUS_UNKNOWN) refused++;
            else if (m.hdr.status == APPSERVICE_STATUS_APP_UNAVAILABLE) unavailable++;
        }
    }
    check( refused == 40 - 32, "R4/C2: 40 opens over two pipes of one process without a provider: 32 wait, the rest "
           "Unknown at once (%u)", refused );
    /* BXAML-65: what the broker answered, when the count is not the expected one (which opens waited, and how long) */
    if (refused != 40 - 32)
    {
        printf( "R4/C2: %u answers in %lu ms: %u Unknown, %u AppUnavailable\n", count, GetTickCount() - start,
                refused, unavailable );
        for (i = 0; i < count; i++)
            printf( "R4/C2:   pipe %u request %u: status %u after %lu ms\n", answers[i].pipe, answers[i].request,
                    answers[i].status, answers[i].ms );
    }
    ep_close( &flood[0] );
    ep_close( &flood[1] );
}

/* D2: a receiver that acknowledges one chunk every 50 ms while the largest message goes to it: the sender is never
 * idle long (room for a chunk comes 50 ms apart and is used at once), so the message completes, however long it
 * takes. 128 MB is APPSERVICE_MAX_MESSAGE, 2049 chunks: about 105 s. */
static void slow_receiver( const WCHAR *family )
{
    UINT32 status = ~0u, conn = 0, rstatus = ~0u;
    UINT64 len, size = APPSERVICE_MAX_MESSAGE;
    BYTE *answer = NULL, *big;
    struct endpoint ep;
    char expect[64];
    DWORD start;
    BOOL ok;

    if (!ep_connect( &ep, 5000 ) || !(big = malloc( size )))
    {
        check( FALSE, "D2: a client for the slow receiver" );
        return;
    }
    memset( big, 0x3c, size );
    ok = open_service( &ep, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) && !status &&
         request( &ep, conn, (const BYTE *)"slow", 4, &rstatus, &answer, &len ) && len == 4;
    free( answer ); answer = NULL;
    check( ok, "D2: a connection whose provider acknowledges a chunk every 50 ms (%u)", status );
    if (ok)
    {
        start = GetTickCount();
        sprintf( expect, "got %llu", (unsigned long long)size );
        ok = request( &ep, conn, big, size, &rstatus, &answer, &len ) && !rstatus && answer &&
             !strcmp( (char *)answer, expect );
        check( ok, "D2: 128 MB to a receiver that acknowledges a chunk every 50 ms completes (%s) in %lu ms",
               answer ? (char *)answer : "(none)", GetTickCount() - start );
        free( answer );
    }
    free( big );
    ep_close( &ep );
}

/* G1: a sender throttled to about 2 MB/s toward a receiver that keeps up is idle between its chunks nearly all the
 * time; 128 MB takes about 64 s, over BROKER_PROGRESS_MS but within the allowance that grows with the message */
static void throttled_sender( const WCHAR *family )
{
    UINT32 status = ~0u, conn = 0, rstatus = ~0u, req, rconn, rreq, flags;
    UINT64 len, sent = 0, size = APPSERVICE_MAX_MESSAGE;
    BYTE *answer = NULL, *chunk;
    struct endpoint ep;
    struct msg m;
    char expect[64];
    DWORD start;
    BOOL ok;

    if (!ep_connect( &ep, 5000 ) || !(chunk = malloc( CHUNK )))
    {
        check( FALSE, "G1: a client for the throttled sender" );
        return;
    }
    memset( chunk, 0x6b, CHUNK );
    ok = open_service( &ep, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) && !status &&
         request( &ep, conn, (const BYTE *)"sink", 4, &rstatus, &answer, &len ) && len == 4;
    free( answer ); answer = NULL;
    check( ok, "G1: a connection whose provider acknowledges at once (%u)", status );
    if (ok)
    {
        start = GetTickCount();
        req = next_req++;
        while (ok && sent < size)
        {
            DWORD n = size - sent > CHUNK ? CHUNK : (DWORD)(size - sent);
            UINT32 f = (!sent ? APPSERVICE_FLAG_FIRST : 0) | (sent + n == size ? APPSERVICE_FLAG_LAST : 0);

            while (ok && ep.unacked[conn] + n > APPSERVICE_WINDOW)
                ok = wait_for( &ep, APPSERVICE_ACK, conn, &m, 10000 );
            /* 32 chunks a second: about 2 MB/s */
            Sleep( 31 );
            ok = ok && send_raw( &ep, APPSERVICE_DATA, conn, req, 0, f, sent ? 0 : size, chunk, n );
            ep.unacked[conn] += n;
            sent += n;
        }
        rconn = conn;
        sprintf( expect, "got %llu", (unsigned long long)size );
        ok = ok && recv_message( &ep, &rconn, &rreq, &flags, &rstatus, &answer, &len, 30000 ) && rreq == req &&
             !rstatus && !strcmp( (char *)answer, expect );
        check( ok, "G1: 128 MB at about 2 MB/s to a receiver that keeps up completes (%s) in %lu ms",
               answer ? (char *)answer : "(none)", GetTickCount() - start );
        free( answer );
    }
    free( chunk );
    ep_close( &ep );
}

/* D1: a process that opens 64 pipes and never writes holds at most BROKER_PIPES_PER_PROCESS (8) of the broker's 64
 * slots, and those only for the first-message deadline (10 s). The silent process is a child (brokertest silent):
 * the cap is per process. */
static unsigned int count_alive( const HANDLE *pipes, unsigned int count )
{
    unsigned int i, alive = 0;
    DWORD avail;

    for (i = 0; i < count; i++)
        if (pipes[i] != INVALID_HANDLE_VALUE && PeekNamedPipe( pipes[i], NULL, 0, NULL, &avail, NULL )) alive++;
    return alive;
}

static int run_silent(void)
{
    HANDLE pipes[64];
    unsigned int i, opened = 0;
    WCHAR name[256];
    char line[128];
    DWORD start;

    if (!pipe_name( name, ARRAY_SIZE(name) )) return 2;
    for (i = 0; i < 64; i++)
    {
        start = GetTickCount();
        while ((pipes[i] = wex_pipe_connect( name, 1000 )) == INVALID_HANDLE_VALUE && GetTickCount() - start < 3000)
            Sleep( 50 );
        if (pipes[i] != INVALID_HANDLE_VALUE) opened++;
    }
    Sleep( 1000 );
    sprintf( line, "opened %u alive %u\n", opened, count_alive( pipes, 64 ) );
    write_file( L"silent-ready.txt", line );
    Sleep( 14000 );
    sprintf( line, "after %u\n", count_alive( pipes, 64 ) );
    write_file( L"silent-after.txt", line );
    Sleep( 60000 );
    return 0;
}

static void silent_pipes( const WCHAR *family )
{
    WCHAR image[MAX_PATH], cmd[2 * MAX_PATH + 32];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    UINT32 status = ~0u, conn = 0, rstatus = ~0u;
    unsigned int opened = 0, alive = ~0u, after = ~0u;
    struct endpoint ep;
    struct msg m;
    BYTE *answer = NULL;
    UINT64 len;
    char *text;
    BOOL ok;

    GetModuleFileNameW( NULL, image, MAX_PATH );
    swprintf( cmd, ARRAY_SIZE(cmd), L"\"%ls\" silent \"%ls\"", image, outdir );
    if (!CreateProcessW( image, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        check( FALSE, "D1: the silent process starts (%lu)", GetLastError() );
        return;
    }
    CloseHandle( pi.hThread );
    text = read_file( L"silent-ready.txt", 300000 );
    if (text) sscanf( text, "opened %u alive %u", &opened, &alive );
    free( text );
    check( alive == 8, "D1: a process that opens %u pipes and writes nothing keeps %u of them", opened, alive );
    /* while it holds its pipes, another process connects and is served */
    ok = ep_connect( &ep, 5000 ) && send_raw( &ep, APPSERVICE_HELLO, 0, 9, 0, 0, 0, NULL, 0 ) &&
         wait_for( &ep, APPSERVICE_HELLO, ~0u, &m, 5000 ) &&
         open_service( &ep, family, L"com.wineexplorer.probe", &status, &conn, 10000 ) && !status &&
         request( &ep, conn, (const BYTE *)"ping", 4, &rstatus, &answer, &len ) && len == 4;
    free( answer );
    check( ok, "D1: meanwhile another process says HELLO and opens a service (%u)", status );
    ep_close( &ep );
    text = read_file( L"silent-after.txt", 30000 );
    if (text) sscanf( text, "after %u", &after );
    free( text );
    check( !after, "D1: 15 s later the silent pipes are closed (first-message deadline): %u left", after );
    TerminateProcess( pi.hProcess, 0 );
    CloseHandle( pi.hProcess );
}

/* R3: a client that sends and never reads is ended once its replies pass its control cap (1 MB, C1) */
static void deaf_client(void)
{
    struct endpoint deaf;
    DWORD start = GetTickCount();
    unsigned int sent = 0;

    if (!ep_connect( &deaf, 5000 ))
    {
        check( FALSE, "R3: a client that never reads" );
        return;
    }
    DWORD elapsed;

    while (sent < 2000000 && GetTickCount() - start < 180000 &&
           send_raw( &deaf, APPSERVICE_HELLO, 0, sent, 0, 0, 0, NULL, 0 ))
        sent++;
    elapsed = GetTickCount() - start;
    check( sent < 2000000 && elapsed < 180000,
           "R3: a client that never reads is ended (after %u HELLOs, %lu ms)", sent, elapsed );
    ep_close( &deaf );
}

/* W1: admission counts per receiving process, so a release on one of its pipes must wake a message waiting toward
 * another. The Host announces 128 MB toward this process on pipe A (its first chunk only: the Host's whole share
 * toward this process is reserved); its answer to a ping on pipe B then waits for that share. When A's connection
 * closes, the reservation goes and the waiting answer on B must come, though nothing else happens on B. */
static void two_pipe_receiver( const WCHAR *family )
{
    UINT32 sa = ~0u, sb = ~0u, ca = 0, cb = 0, req, rconn, rreq, flags, rstatus;
    struct endpoint a, b;
    BYTE *answer = NULL;
    UINT64 len = 0;
    struct msg m;
    BOOL ok, early;

    if (!ep_connect( &a, 5000 ) || !ep_connect( &b, 5000 ))
    {
        check( FALSE, "W1: two pipes of this process" );
        return;
    }
    ok = open_service( &a, family, L"com.wineexplorer.probe", &sa, &ca, 10000 ) && !sa &&
         open_service( &b, family, L"com.wineexplorer.probe", &sb, &cb, 10000 ) && !sb;
    req = next_req++;
    ok = ok && send_message( &a, ca, req, FALSE, 0, (const BYTE *)"announce", 8 ) &&
         wait_for( &a, APPSERVICE_DATA, ca, &m, 10000 ) && (m.hdr.flags & APPSERVICE_FLAG_FIRST) &&
         m.hdr.total == APPSERVICE_MAX_MESSAGE;
    check( ok, "W1: the Host announces 128 MB toward this process on pipe A, first chunk only (%u %u)", sa, sb );
    req = next_req++;
    send_message( &b, cb, req, FALSE, 0, (const BYTE *)"ping", 4 );
    rconn = cb;
    early = recv_message( &b, &rconn, &rreq, &flags, &rstatus, &answer, &len, 3000 );
    free( answer ); answer = NULL;
    check( !early, "W1: the answer to a ping on pipe B waits for the Host's share toward this process" );
    send_raw( &a, APPSERVICE_CLOSE, ca, 0, 0, 0, 0, NULL, 0 );
    if (!early)
    {
        rconn = cb;
        ok = recv_message( &b, &rconn, &rreq, &flags, &rstatus, &answer, &len, 10000 ) && rreq == req && len == 4 &&
             !memcmp( answer, "ping", 4 );
        free( answer ); answer = NULL;
    }
    check( ok && !early, "W1: pipe A's connection closes, and the answer waiting on pipe B comes (%llu bytes)",
           (unsigned long long)len );
    send_raw( &b, APPSERVICE_CLOSE, cb, 0, 0, 0, 0, NULL, 0 );
    Sleep( 300 );
    ep_close( &a );
    ep_close( &b );
}

static HANDLE start_broker(void)
{
    WCHAR path[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    GetSystemDirectoryW( path, MAX_PATH );
    wcscat( path, L"\\appservicebroker.exe" );
    if (!CreateProcessW( path, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return NULL;
    CloseHandle( pi.hThread );
    return pi.hProcess;
}

static BOOL activate( const WCHAR *family, const WCHAR *app, const WCHAR *args )
{
    IApplicationActivationManager *manager;
    WCHAR aumid[256];
    DWORD pid = 0;
    HRESULT hr;

    swprintf( aumid, ARRAY_SIZE(aumid), L"%ls!%ls", family, app );
    if (FAILED(CoCreateInstance( &CLSID_ApplicationActivationManager, NULL, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                                 &IID_IApplicationActivationManager, (void **)&manager )))
        return FALSE;
    hr = IApplicationActivationManager_ActivateApplication( manager, aumid, args, AO_NOERRORUI, &pid );
    IApplicationActivationManager_Release( manager );
    printf( "activate %ls: 0x%08lx pid %lu\n", aumid, hr, pid );
    return SUCCEEDED(hr);
}

/* ---- an elevated program ----
 * An elevated program may open a service of the ordinary user's broker, not host or launch. main starts the role "elevated FAMILY OUTDIR" with the
 * full token that belongs to its own (TokenLinkedToken). */

static BOOL is_elevated(void)
{
    TOKEN_ELEVATION elevation = { 0 };
    HANDLE token;
    DWORD len;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    if (!GetTokenInformation( token, TokenElevation, &elevation, sizeof(elevation), &len )) elevation.TokenIsElevated = 0;
    CloseHandle( token );
    return elevation.TokenIsElevated != 0;
}

/* this program with the full token and ARGS, or NULL */
static HANDLE spawn_elevated( const WCHAR *args )
{
    WCHAR path[MAX_PATH], cmdline[3 * MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    TOKEN_LINKED_TOKEN linked = { 0 };
    PROCESS_INFORMATION pi;
    HANDLE token, process = NULL;
    DWORD len;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return NULL;
    if (!GetTokenInformation( token, TokenLinkedToken, &linked, sizeof(linked), &len ))
        printf( "INFO no linked token, error %lu\n", GetLastError() );
    CloseHandle( token );
    if (!linked.LinkedToken) return NULL;
    GetModuleFileNameW( NULL, path, MAX_PATH );
    swprintf( cmdline, ARRAY_SIZE(cmdline), L"\"%ls\" %ls", path, args );
    if (CreateProcessAsUserW( linked.LinkedToken, path, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        CloseHandle( pi.hThread );
        process = pi.hProcess;
    }
    else printf( "INFO cannot start the elevated role, error %lu\n", GetLastError() );
    CloseHandle( linked.LinkedToken );
    return process;
}

/* the role's exit code, or -1 when it could not be started */
static int start_elevated( const WCHAR *family )
{
    DWORD code = (DWORD)-1;
    WCHAR args[2 * MAX_PATH];
    HANDLE process;

    swprintf( args, ARRAY_SIZE(args), L"elevated %ls \"%ls\"", family, outdir );
    if (!(process = spawn_elevated( args ))) return -1;
    if (WaitForSingleObject( process, 120000 ) || !GetExitCodeProcess( process, &code )) code = (DWORD)-1;
    CloseHandle( process );
    return (int)code;
}

/* ---- a connection that goes from one program to another ----
 * The broker asks who writes at each message: where one of the two is elevated and the other is not, it ends the connection. */

static BOOL good_request( struct endpoint *ep )
{
    UINT32 status, conn;

    return open_service( ep, L"WineExplorer.Missing_0000000000000", L"x", &status, &conn, 5000 );
}

/* a message, after which the broker ends the connection instead of answering */
static BOOL write_ends_it( struct endpoint *ep )
{
    static BYTE buffer[APPSERVICE_PIPE_MESSAGE];
    DWORD size, err;

    if (!send_raw( ep, APPSERVICE_HOST, 0, next_req++, 0, 0, 0, NULL, 0 )) return FALSE;
    err = wex_pipe_io( ep->pipe, FALSE, buffer, sizeof(buffer), &size, ep->event, deadline( 5000 ) );
    return err && err != ERROR_TIMEOUT && err != ERROR_MORE_DATA;
}

static int run_handover( WCHAR *argv[] )
{
    HANDLE parent = OpenProcess( PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE, wcstoul( argv[2], NULL, 0 ) ), pipe, lent = NULL;
    struct endpoint fresh, used, own;
    BOOL ended[2], served[2];
    char line[200];

    if (!parent || !is_elevated()) return 10;
    if (!DuplicateHandle( parent, ULongToHandle( wcstoul( argv[3], NULL, 0 ) ), GetCurrentProcess(), &pipe, 0, FALSE, DUPLICATE_SAME_ACCESS ) ||
        !ep_dynamic( &fresh, pipe )) return 11;
    if (!DuplicateHandle( parent, ULongToHandle( wcstoul( argv[4], NULL, 0 ) ), GetCurrentProcess(), &pipe, 0, FALSE, DUPLICATE_SAME_ACCESS ) ||
        !ep_dynamic( &used, pipe )) return 12;
    ended[0] = write_ends_it( &fresh );
    ended[1] = write_ends_it( &used );
    /* its own connection: both of its requests are answered */
    if (!ep_dynamic( &own, NULL )) return 13;
    served[0] = good_request( &own );
    served[1] = good_request( &own );
    if (!DuplicateHandle( GetCurrentProcess(), own.pipe, parent, &lent, 0, FALSE, DUPLICATE_SAME_ACCESS )) return 14;
    snprintf( line, sizeof(line), "ended %d %d served %d %d lent %lu\n", ended[0], ended[1], served[0], served[1], HandleToULong( lent ) );
    write_file( L"handover.txt", line );
    free( read_file( L"handover-done.txt", 60000 ) );
    return 0;
}

static void handed_over_connections( BOOL by_hand )
{
    struct endpoint fresh, used, lent;
    int ended[2] = { 0 }, served[2] = { 0 };
    DWORD code = ~0u, handle = 0;
    WCHAR args[2 * MAX_PATH];
    HANDLE process = NULL;
    char *text = NULL;

    if (ep_dynamic( &used, NULL ) && good_request( &used ) && good_request( &used ) && ep_dynamic( &fresh, NULL ))
    {
        if (by_hand)
        {
            char line[100];

            snprintf( line, sizeof(line), "handover %lu %lu %lu\n", GetCurrentProcessId(), HandleToULong( fresh.pipe ), HandleToULong( used.pipe ) );
            write_file( L"lend.txt", line );
            text = read_file( L"handover.txt", 60000 );
        }
        else
        {
            swprintf( args, ARRAY_SIZE(args), L"handover %lu %lu %lu \"%ls\"", GetCurrentProcessId(), HandleToULong( fresh.pipe ),
                      HandleToULong( used.pipe ), outdir );
            if ((process = spawn_elevated( args ))) text = read_file( L"handover.txt", deadline( 30000 ) );
        }
    }
    check( text && sscanf( text, "ended %d %d served %d %d lent %lu", &ended[0], &ended[1], &served[0], &served[1], &handle ) == 5,
           "handed over: the elevated program got the connections: %s", text ? text : "(nothing)" );
    check( ended[0], "handed over: an elevated program writes into an ordinary one's connection: it ends" );
    check( ended[1], "handed over: the same into one that has been served: it ends" );
    check( served[0] && served[1], "handed over: an elevated program's own connection is served, twice" );
    check( handle && ep_dynamic( &lent, ULongToHandle( handle ) ) && write_ends_it( &lent ),
           "handed over: an ordinary program writes into an elevated one's connection, which has been served: it ends" );
    write_file( L"handover-done.txt", "done\n" );
    if (process)
    {
        if (!WaitForSingleObject( process, 20000 )) GetExitCodeProcess( process, &code );
        check( !code, "handed over: the role ran (%lu)", code );
        CloseHandle( process );
    }
    free( text );
}

/* the package's Host with this process's own elevated token (ActivateApplication may start an ordinary one): the package
 * is put on a duplicate of the token, which Host's image, known from its first run, settles */
static BOOL start_elevated_host( const WCHAR *family, const WCHAR *args )
{
    LONG (WINAPI *set_token)( HANDLE, TOKEN_INFORMATION_CLASS, void *, ULONG ) =
        (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtSetInformationToken" );
    WCHAR aumid[256], image[MAX_PATH], cmdline[3 * MAX_PATH];
    HANDLE self = NULL, token = NULL;
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char *text = read_file( L"host-image.txt", 1000 );
    BOOL ok;

    if (!text) return FALSE;
    MultiByteToWideChar( CP_ACP, 0, text, -1, image, MAX_PATH );
    free( text );
    swprintf( aumid, ARRAY_SIZE(aumid), L"%ls!Host", family );
    swprintf( cmdline, ARRAY_SIZE(cmdline), L"\"%ls\" %ls", image, args );
    ok = OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &self ) &&
         DuplicateTokenEx( self, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &token ) &&
         !set_token( token, (TOKEN_INFORMATION_CLASS)1000 /* TokenWinePackage */, aumid, wcslen( aumid ) * sizeof(WCHAR) ) &&
         CreateProcessAsUserW( token, image, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
    if (ok)
    {
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
    }
    if (token) CloseHandle( token );
    if (self) CloseHandle( self );
    return ok;
}

static UINT32 ask_link( struct endpoint *ep, UINT32 req, const WCHAR *id, const WCHAR *link, UINT64 *pid );

static int run_elevated( const WCHAR *family )
{
    UINT32 activation;
    UINT32 status = 0, conn = 0;
    struct endpoint ep;
    WCHAR args[MAX_PATH + 16];
    UINT32 probe_status = ~0u, rstatus = 0;
    BYTE *answer = NULL;
    char line[400];
    BOOL answered, probe;
    UINT64 len;

    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    if (!is_elevated()) return 10;
    if (!ep_connect( &ep, 10000 )) return 11;
    answered = open_service( &ep, L"WineExplorer.Missing_0000000000000", L"x", &status, &conn, 5000 );
    /* a service that is there; whom the provider sees */
    probe = open_service( &ep, family, L"com.wineexplorer.probe", &probe_status, &conn, 10000 );
    if (probe && !probe_status) request( &ep, conn, (const BYTE *)"name?", 5, &rstatus, &answer, &len );
    /* the broker is an ordinary program: it starts nothing for an elevated one */
    swprintf( args, ARRAY_SIZE(args), L"%ls!Other", family );
    activation = ask_link( &ep, 30, args, L"wexlink:elevated", NULL );
    snprintf( line, sizeof(line), "open %d %u probe %d %u activate 0x%08x name %s\n", answered, status, probe, probe_status,
              (unsigned)activation, answer ? (char *)answer : "(none)" );
    free( answer );
    write_file( L"elevated.txt", line );
    ep_close( &ep );
    swprintf( args, ARRAY_SIZE(args), L"%ls\\host-ready.txt", outdir );
    DeleteFileW( args );
    swprintf( args, ARRAY_SIZE(args), L"host \"%ls\"", outdir );
    return start_elevated_host( family, args ) ? 0 : 12;
}

/* an ordinary Host that has registered; it leaves once its connections have ended */
static BOOL start_ordinary_host( const WCHAR *family )
{
    WCHAR path[MAX_PATH], args[MAX_PATH + 16];
    char *text;
    BOOL ok;

    swprintf( path, ARRAY_SIZE(path), L"%ls\\host-ready.txt", outdir );
    DeleteFileW( path );
    swprintf( args, ARRAY_SIZE(args), L"host \"%ls\"", outdir );
    if (!activate( family, L"Host", args )) return FALSE;
    text = read_file( L"host-ready.txt", 20000 );
    ok = text && !strcmp( text, "hosted 0x00000000\n" );
    free( text );
    return ok;
}

/* An ordinary program that opens the pipe while it impersonates its linked, elevated token (for identification only): the
 * open may be refused, or the client taken as elevated; it gets no HOST and no LAUNCH either way. */
static void impersonated_elevated( void )
{
    TOKEN_LINKED_TOKEN linked = { 0 };
    HANDLE self = NULL, copy = NULL;
    struct endpoint ep;
    struct msg m;
    BOOL set, connected;
    DWORD len, err;

    if (OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &self ))
        GetTokenInformation( self, TokenLinkedToken, &linked, sizeof(linked), &len );
    if (self) CloseHandle( self );
    check( linked.LinkedToken != NULL, "this program has a linked token" );
    if (!linked.LinkedToken) return;
    if (!(set = SetThreadToken( NULL, linked.LinkedToken )))
    {
        /* a primary one is no thread token: a copy for identification */
        if (DuplicateTokenEx( linked.LinkedToken, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityIdentification,
                              TokenImpersonation, &copy )) set = SetThreadToken( NULL, copy );
    }
    connected = set && ep_connect( &ep, 2000 );
    err = connected ? 0 : GetLastError();
    RevertToSelf();
    printf( "INFO impersonating the linked token: set %d, connected %d, error %lu\n", set, connected, err );
    if (connected)
    {
        BOOL answered = send_raw( &ep, APPSERVICE_HOST, 0, 1, 0, 0, 0, NULL, 0 ) &&
                        wait_for( &ep, APPSERVICE_HOSTED, ~0u, &m, 5000 );
        UINT32 launch = answered ? launch_status( &ep, 2, L"", L"", 0 ) : E_ACCESSDENIED;

        check( (!answered || m.hdr.status == E_ACCESSDENIED) && launch == E_ACCESSDENIED,
               "impersonating the linked token gives no HOST and no LAUNCH: answered %d, 0x%08x, 0x%08x", answered,
               answered ? (unsigned)m.hdr.status : 0, (unsigned)launch );
        ep_close( &ep );
    }
    else check( set, "the pipe refuses who impersonates the linked token (error %lu)", err );
    if (copy) CloseHandle( copy );
    CloseHandle( linked.LinkedToken );
}

static void elevated_clients( const WCHAR *family )
{
    char *text;
    int code;

    impersonated_elevated();
    check( start_ordinary_host( family ), "an ordinary Host for the elevated program" );
    code = start_elevated( family );
    check( !code, "the elevated role ran (%d)", code );
    text = read_file( L"elevated.txt", 1000 );
    check( text && !strcmp( text, "open 1 1 probe 1 0 activate 0x80070005 name com.wineexplorer.probe|\n" ),
           "an elevated program may open a service, the provider sees no family; it may not activate: %s", text ? text : "(nothing)" );
    free( text );
    text = read_file( L"host-ready.txt", 10000 );
    check( text && !strcmp( text, "hosted 0x80070005 launch 0x80070005\n" ), "an elevated application may not host or launch: %s", text ? text : "(nothing)" );
    free( text );
}

/* what the broker asks about a caller at each message costs: HOST of a desktop program is the shortest question that is answered */
static int run_cost(void)
{
    LARGE_INTEGER start, end, freq;
    unsigned int i, round;
    struct endpoint ep;
    struct msg m;

    if (!ep_connect( &ep, 10000 )) return 11;
    QueryPerformanceFrequency( &freq );
    for (round = 0; round < 5; round++)
    {
        QueryPerformanceCounter( &start );
        for (i = 0; i < 1000; i++)
            if (!send_raw( &ep, APPSERVICE_HOST, 0, i + 1, 0, 0, 0, NULL, 0 ) || !wait_for( &ep, APPSERVICE_HOSTED, ~0u, &m, 5000 )) return 12;
        QueryPerformanceCounter( &end );
        printf( "cost: %u us for a message and its answer\n", (unsigned int)((end.QuadPart - start.QuadPart) * 1000 / freq.QuadPart) );
    }
    ep_close( &ep );
    return 0;
}

/* ---- activations: a link for a view application (ACTIVATE, LISTEN, ACTIVATION) ---- */

#ifndef E_APPLICATION_NOT_REGISTERED
#define E_APPLICATION_NOT_REGISTERED            ((HRESULT)0x80270254)
#endif
#ifndef E_APPLICATION_ACTIVATION_EXEC_FAILURE
#define E_APPLICATION_ACTIVATION_EXEC_FAILURE   ((HRESULT)0x8027025B)
#endif

static UINT32 activation_answer( struct endpoint *ep, UINT32 req, UINT64 *pid )
{
    struct msg m;

    while (wait_for( ep, APPSERVICE_ACTIVATED, ~0u, &m, 40000 ))
    {
        if (m.hdr.request_id != req) continue;
        if (pid) *pid = m.hdr.total;
        return m.hdr.status;
    }
    return 0xffffffff;
}

/* the whole request in one message; add: to the lengths it announces for the link */
static UINT32 ask_activation( struct endpoint *ep, UINT32 req, UINT32 kind, const WCHAR *id, UINT32 id_len, const WCHAR *link,
                              UINT32 link_len, int add, UINT64 *pid )
{
    static BYTE buffer[4096];
    struct appservice_activation *request = (struct appservice_activation *)buffer;
    UINT32 size = sizeof(*request) + (id_len + link_len) * sizeof(WCHAR);

    memset( request, 0, sizeof(*request) );
    request->kind = kind;
    request->id_len = id_len;
    request->text_len = link_len + add;
    memcpy( request + 1, id, id_len * sizeof(WCHAR) );
    memcpy( (WCHAR *)(request + 1) + id_len, link, link_len * sizeof(WCHAR) );
    if (!send_raw( ep, APPSERVICE_ACTIVATE, 0, req, 0, APPSERVICE_FLAG_FIRST | APPSERVICE_FLAG_LAST, size, buffer, size )) return 0xfffffffe;
    return activation_answer( ep, req, pid );
}

static UINT32 ask_link( struct endpoint *ep, UINT32 req, const WCHAR *id, const WCHAR *link, UINT64 *pid )
{
    return ask_activation( ep, req, APPSERVICE_ACTIVATION_PROTOCOL, id, wcslen( id ), link, wcslen( link ), 0, pid );
}

/* the packaged application that listens: takes the first link, ends in the middle of the second */
static int run_listener(void)
{
    const struct appservice_activation *got;
    struct endpoint ep;
    struct msg m;
    char line[400];
    const WCHAR *text;

    if (!ep_connect( &ep, 10000 )) return 2;
    send_raw( &ep, APPSERVICE_LISTEN, 0, 1, 0, 0, 0, NULL, 0 );
    sprintf( line, "listens 0x%08x flags %u\n", wait_for( &ep, APPSERVICE_LISTENING, ~0u, &m, 10000 ) ? (unsigned)m.hdr.status : 0xffffffffu,
             (unsigned)m.hdr.flags );
    write_file( L"listener-ready.txt", line );
    if (!wait_for( &ep, APPSERVICE_ACTIVATION, ~0u, &m, 30000 )) return 3;
    got = (const struct appservice_activation *)m.payload;
    text = (const WCHAR *)(got + 1);
    sprintf( line, "kind %u caller %u link %.*ls flags %u\n", (unsigned)got->kind, (unsigned)got->id_len, (int)got->text_len, text + got->id_len,
             (unsigned)m.hdr.flags );
    write_file( L"listener-got.txt", line );
    send_raw( &ep, APPSERVICE_ACTIVATION_DONE, 0, m.hdr.request_id + 1000, 0, 0, 0, NULL, 0 );   /* one that is not its own */
    send_raw( &ep, APPSERVICE_ACTIVATION_DONE, 0, m.hdr.request_id, 0, 0, 0, NULL, 0 );
    if (!wait_for( &ep, APPSERVICE_ACTIVATION, ~0u, &m, 30000 )) return 4;
    ExitProcess( 0 );
}

/* a packaged application that listens and does not read until it is told to; then its connection has to be there still */
static int run_deaflistener(void)
{
    unsigned int links = 0;
    struct endpoint ep;
    struct msg m;
    char line[100];
    BOOL alive;

    if (!ep_connect( &ep, 10000 )) return 2;
    send_raw( &ep, APPSERVICE_LISTEN, 0, 1, 0, 0, 0, NULL, 0 );
    sprintf( line, "listens 0x%08x\n", wait_for( &ep, APPSERVICE_LISTENING, ~0u, &m, 10000 ) ? (unsigned)m.hdr.status : 0xffffffffu );
    write_file( L"deaf-ready.txt", line );
    free( read_file( L"deaf-read.txt", 120000 ) );
    while (wait_for( &ep, APPSERVICE_ACTIVATION, ~0u, &m, 3000 )) if (m.hdr.flags & APPSERVICE_FLAG_LAST) links++;
    alive = send_raw( &ep, APPSERVICE_HELLO, 0, 2, 0, 0, 0, NULL, 0 ) && wait_for( &ep, APPSERVICE_HELLO, ~0u, &m, 5000 );
    sprintf( line, "links %u alive %d\n", links, alive );
    write_file( L"deaf-done.txt", line );
    ep_close( &ep );
    return 0;
}

/* a desktop program with as many links of full length at once as one may have */
static int run_longlinks( const WCHAR *id, int idx )
{
    const UINT32 chunk = APPSERVICE_PIPE_MESSAGE - sizeof(struct appservice_header), id_len = wcslen( id ), text_len = 32767;
    unsigned int i, busy = 0, timed_out = 0, other = 0;
    struct appservice_activation *request;
    UINT32 size, sent, n;
    struct endpoint ep;
    WCHAR *text, name[32];
    char line[100];
    struct msg m;

    size = sizeof(*request) + (id_len + text_len) * sizeof(WCHAR);
    if (!ep_connect( &ep, 10000 ) || !(request = calloc( 1, size ))) return 2;
    request->kind = APPSERVICE_ACTIVATION_PROTOCOL;
    request->id_len = id_len;
    request->text_len = text_len;
    memcpy( request + 1, id, id_len * sizeof(WCHAR) );
    text = (WCHAR *)(request + 1) + id_len;
    for (i = 0; i < text_len; i++) text[i] = i < 8 ? L"wexlink:"[i] : 'a';
    for (i = 0; i < APPSERVICE_LAUNCHES_MAX; i++)
        for (sent = 0; sent < size; sent += n)
        {
            n = min( size - sent, chunk );
            send_raw( &ep, APPSERVICE_ACTIVATE, 0, 1 + i, 0, (sent ? 0 : APPSERVICE_FLAG_FIRST) | (sent + n == size ? APPSERVICE_FLAG_LAST : 0),
                      size, (BYTE *)request + sent, n );
        }
    for (i = 0; i < APPSERVICE_LAUNCHES_MAX; i++)
    {
        if (!wait_for( &ep, APPSERVICE_ACTIVATED, ~0u, &m, 60000 )) other++;
        else if (m.hdr.status == (UINT32)HRESULT_FROM_WIN32( ERROR_BUSY )) busy++;
        else if (m.hdr.status == 0x8027025au /* E_APPLICATION_ACTIVATION_TIMED_OUT */) timed_out++;
        else other++;
    }
    sprintf( line, "busy %u timed out %u other %u\n", busy, timed_out, other );
    swprintf( name, ARRAY_SIZE(name), L"longlinks-%d.txt", idx );
    write_file( name, line );
    ep_close( &ep );
    return 0;
}

/* 16 links of full length toward an application that does not read: some wait and time out, the others are refused, and the
 * application keeps its connection */
static void long_links( const WCHAR *family )
{
    unsigned int i, b, t, o, busy = 0, timed_out = 0, other = 0, answered = 0, links = 0;
    WCHAR args[MAX_PATH + 250], name[32];
    HANDLE children[4];
    int alive = 0;
    char *text;

    swprintf( args, ARRAY_SIZE(args), L"deaflistener \"%ls\"", outdir );
    check( activate( family, L"Other", args ), "long links: the listener is activated" );
    text = read_file( L"deaf-ready.txt", 20000 );
    check( text && !strcmp( text, "listens 0x00000000\n" ), "long links: it listens: %s", text ? text : "(nothing)" );
    free( text );
    for (i = 0; i < ARRAY_SIZE(children); i++)
    {
        swprintf( args, ARRAY_SIZE(args), L"longlinks \"%ls\" %ls!Other %u", outdir, family, i );
        children[i] = spawn_self( args );
    }
    for (i = 0; i < ARRAY_SIZE(children); i++)
    {
        swprintf( name, ARRAY_SIZE(name), L"longlinks-%u.txt", i );
        if ((text = read_file( name, 90000 )) && sscanf( text, "busy %u timed out %u other %u", &b, &t, &o ) == 3)
        {
            answered++;
            busy += b;
            timed_out += t;
            other += o;
        }
        free( text );
        if (children[i]) CloseHandle( children[i] );
    }
    check( answered == 4 && busy && timed_out && !other && busy + timed_out == 16,
           "long links: 16 for one that does not read: %u refused as busy, %u timed out, %u other", busy, timed_out, other );
    write_file( L"deaf-read.txt", "read\n" );
    text = read_file( L"deaf-done.txt", 60000 );
    if (text) sscanf( text, "links %u alive %d", &links, &alive );
    check( alive && links == timed_out, "long links: it was not ended for them, and finds those that were sent: %s", text ? text : "(nothing)" );
    free( text );
}

/* a caller of low integrity: 0 when it is refused */
static int run_lowlink( const WCHAR *id )
{
    struct endpoint ep;
    UINT32 status;

    if (!ep_connect( &ep, 10000 )) return 2;
    status = ask_link( &ep, 1, id, L"wexlink:low", NULL );
    ep_close( &ep );
    return status == (UINT32)E_ACCESSDENIED ? 0 : status ? 3 : 4;
}

static DWORD low_caller( const WCHAR *id )
{
    SID_IDENTIFIER_AUTHORITY authority = SECURITY_MANDATORY_LABEL_AUTHORITY;
    WCHAR image[MAX_PATH], cmd[2 * MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    TOKEN_MANDATORY_LABEL label;
    PROCESS_INFORMATION pi;
    HANDLE own, token;
    DWORD code = ~0u;
    PSID sid;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &own ) ||
        !DuplicateTokenEx( own, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &token ) ||
        !AllocateAndInitializeSid( &authority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &sid ))
        return ~0u;
    label.Label.Sid = sid;
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    if (!SetTokenInformation( token, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( sid ) )) return ~1u;
    GetModuleFileNameW( NULL, image, MAX_PATH );
    swprintf( cmd, ARRAY_SIZE(cmd), L"\"%ls\" lowlink %ls", image, id );
    if (!CreateProcessAsUserW( token, image, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return ~2u;
    if (WaitForSingleObject( pi.hProcess, 60000 ) == WAIT_OBJECT_0) GetExitCodeProcess( pi.hProcess, &code );
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    CloseHandle( token );
    CloseHandle( own );
    return code;
}

static void activations( const WCHAR *family )
{
    WCHAR other[200], args[MAX_PATH + 16], nul_id[] = L"a!b\0c";
    BYTE part[sizeof(struct appservice_activation)] = { 0 };
    struct appservice_activation *head = (struct appservice_activation *)part;
    static WCHAR long_link[40000];
    struct endpoint ep;
    UINT32 status, id_len, i, goes_on;
    UINT64 pid = 0;
    struct msg m;
    char *text;
    DWORD low;

    swprintf( other, ARRAY_SIZE(other), L"%ls!Other", family );
    id_len = wcslen( other );
    if (!ep_connect( &ep, 10000 )) { check( FALSE, "activations: the pipe is there" ); return; }
    status = send_raw( &ep, APPSERVICE_LISTEN, 0, 1, 0, 0, 0, NULL, 0 ) && wait_for( &ep, APPSERVICE_LISTENING, ~0u, &m, 5000 ) ? m.hdr.status : ~0u;
    check( status == (UINT32)E_ACCESSDENIED, "LISTEN from a desktop program: E_ACCESSDENIED (0x%08x)", (unsigned)status );
    status = ask_link( &ep, 2, other, L"no link", NULL );
    check( status == (UINT32)E_INVALIDARG, "ACTIVATE without a scheme: E_INVALIDARG (0x%08x)", (unsigned)status );
    status = ask_link( &ep, 3, other, L"-x:y", NULL );
    check( status == (UINT32)E_INVALIDARG, "ACTIVATE with what looks like an option: E_INVALIDARG (0x%08x)", (unsigned)status );
    status = ask_link( &ep, 4, other, L"wexlink:a\nb", NULL );
    check( status == (UINT32)E_INVALIDARG, "ACTIVATE with a control character: E_INVALIDARG (0x%08x)", (unsigned)status );
    status = ask_activation( &ep, 5, 3, other, id_len, L"wexlink:x", 9, 0, NULL );
    check( status == (UINT32)E_INVALIDARG, "ACTIVATE of another kind: E_INVALIDARG (0x%08x)", (unsigned)status );
    status = ask_activation( &ep, 6, APPSERVICE_ACTIVATION_PROTOCOL, nul_id, 5, L"wexlink:x", 9, 0, NULL );
    check( status == (UINT32)E_INVALIDARG, "ACTIVATE with a NUL in the application's id: E_INVALIDARG (0x%08x)", (unsigned)status );
    status = ask_activation( &ep, 7, APPSERVICE_ACTIVATION_PROTOCOL, other, id_len, L"wexlink:x", 9, 1000, NULL );
    check( status == (UINT32)E_INVALIDARG, "ACTIVATE that announces more than it has: E_INVALIDARG (0x%08x)", (unsigned)status );
    status = ask_activation( &ep, 8, APPSERVICE_ACTIVATION_PROTOCOL, other, id_len, L"wexlink:x", 9, -1, NULL );
    check( status == (UINT32)E_INVALIDARG, "ACTIVATE that announces less than it has: E_INVALIDARG (0x%08x)", (unsigned)status );
    status = 0xffffffff;
    if (send_raw( &ep, APPSERVICE_ACTIVATE, 0, 9, 0, APPSERVICE_FLAG_FIRST, APPSERVICE_ACTIVATION_MAX + 2, long_link, 60000 ) &&
        send_raw( &ep, APPSERVICE_ACTIVATE, 0, 9, 0, APPSERVICE_FLAG_LAST, 0, long_link, 6000 ))
        status = activation_answer( &ep, 9, NULL );
    check( status == (UINT32)E_INVALIDARG, "ACTIVATE that is too long: E_INVALIDARG (0x%08x)", (unsigned)status );
    status = ask_link( &ep, 10, L"WineExplorer.Missing_0000000000000!App", L"wexlink:x", NULL );
    check( status == (UINT32)E_APPLICATION_NOT_REGISTERED, "ACTIVATE of an unknown application: not registered (0x%08x)", (unsigned)status );
    status = ask_link( &ep, 11, other, L"wexlink:x", NULL );
    check( status == (UINT32)E_APPLICATION_NOT_REGISTERED, "ACTIVATE of a full-trust program: not registered (0x%08x)", (unsigned)status );

    /* four at a time: a fifth one while they are on their way; their chunks are told apart */
    head->kind = APPSERVICE_ACTIVATION_PROTOCOL;
    head->id_len = 3;
    head->text_len = 9;
    for (i = 0; i < APPSERVICE_LAUNCHES_MAX; i++)
        send_raw( &ep, APPSERVICE_ACTIVATE, 0, 20 + i, 0, APPSERVICE_FLAG_FIRST, sizeof(part) + 24, part, sizeof(part) );
    status = ask_link( &ep, 13, other, L"wexlink:x", NULL );
    check( status == (UINT32)HRESULT_FROM_WIN32( ERROR_BUSY ), "a fifth ACTIVATE of the process: ERROR_BUSY (0x%08x)", (unsigned)status );
    for (i = goes_on = 0; i < APPSERVICE_LAUNCHES_MAX; i++)
        if (send_raw( &ep, APPSERVICE_ACTIVATE, 0, 23 - i, 0, APPSERVICE_FLAG_LAST, 0, L"a!bwexlink:x", 24 ) &&
            activation_answer( &ep, 23 - i, NULL ) == (UINT32)E_APPLICATION_NOT_REGISTERED)
            goes_on++;
    check( goes_on == APPSERVICE_LAUNCHES_MAX, "the four go on, the last one first (%u)", goes_on );

    low = low_caller( other );
    check( !low, "ACTIVATE from a program of low integrity: E_ACCESSDENIED (%lu)", low );

    /* an application that runs and listens */
    swprintf( args, ARRAY_SIZE(args), L"listener \"%ls\"", outdir );
    check( activate( family, L"Other", args ), "the listener is activated" );
    text = read_file( L"listener-ready.txt", 20000 );
    check( text && !strcmp( text, "listens 0x00000000 flags 0\n" ), "it may listen, not started for an activation: %s", text ? text : "(nothing)" );
    free( text );
    status = ask_link( &ep, 14, other, L"wexlink:the%20link?a=\"b\"", &pid );
    check( !status && pid, "ACTIVATE of an application that listens (0x%08x, pid %u)", (unsigned)status, (unsigned)pid );
    text = read_file( L"listener-got.txt", 5000 );
    check( text && !strcmp( text, "kind 4 caller 0 link wexlink:the%20link?a=\"b\" flags 3\n" ), "it gets the link: %s", text ? text : "(nothing)" );
    free( text );
    status = ask_link( &ep, 15, other, L"wexlink:second", NULL );
    check( status == (UINT32)E_APPLICATION_ACTIVATION_EXEC_FAILURE, "it ends before it answers: the caller is told (0x%08x)", (unsigned)status );
    check( send_raw( &ep, APPSERVICE_HELLO, 0, 16, 0, 0, 0, NULL, 0 ) && wait_for( &ep, APPSERVICE_HELLO, ~0u, &m, 5000 ),
           "none of it ended the connection" );
    ep_close( &ep );
}

static int run_main( const WCHAR *family )
{
    struct endpoint ep, bad;
    UINT32 status = 0, conn = 0, conn2 = 0, conn3 = 0, rstatus = 0;
    WCHAR args[MAX_PATH + 16];
    BYTE *answer = NULL, *big;
    UINT64 len, i;
    HANDLE broker;
    struct msg m;
    char *text, expect[400];
    DWORD start;

    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    broker = start_broker();
    check( broker != NULL, "the broker starts" );
    check( ep_connect( &ep, 10000 ), "the pipe is there" );
    check( wex_pipe_server_is( ep.pipe, APPSERVICE_BROKER_IMAGE ), "its server is appservicebroker.exe" );
    check( send_raw( &ep, APPSERVICE_HELLO, 0, 7, 0, 0, 0, NULL, 0 ) &&
           wait_for( &ep, APPSERVICE_HELLO, ~0u, &m, 5000 ) && m.hdr.request_id == 7 && !m.hdr.status, "HELLO" );

    /* a desktop program may not host */
    check( send_raw( &ep, APPSERVICE_HOST, 0, 8, 0, 0, 0, NULL, 0 ) &&
           wait_for( &ep, APPSERVICE_HOSTED, ~0u, &m, 5000 ) && m.hdr.status == E_ACCESSDENIED,
           "HOST from a desktop program: E_ACCESSDENIED (0x%08x)", (unsigned)m.hdr.status );

    /* statuses */
    check( open_service( &ep, L"WineExplorer.Missing_0000000000000", L"x", &status, &conn, 5000 ) &&
           status == APPSERVICE_STATUS_APP_NOT_INSTALLED, "unknown family: AppNotInstalled (%u)", status );
    check( open_service( &ep, family, L"com.wineexplorer.none", &status, &conn, 5000 ) &&
           status == APPSERVICE_STATUS_APP_SERVICE_UNAVAILABLE, "unknown service: AppServiceUnavailable (%u)", status );
    check( open_service( &ep, family, L"com.wineexplorer.task", &status, &conn, 5000 ) &&
           status == APPSERVICE_STATUS_APP_SERVICE_UNAVAILABLE,
           "background-task service (not served yet): AppServiceUnavailable (%u)", status );
    check( open_service( &ep, L"bad family!", L"x", &status, &conn, 5000 ) && status == APPSERVICE_STATUS_UNKNOWN,
           "malformed family: Unknown (%u)", status );

    /* the host, then the other application */
    swprintf( args, ARRAY_SIZE(args), L"host \"%ls\"", outdir );
    check( activate( family, L"Host", args ), "Host activated" );
    text = read_file( L"host-ready.txt", 20000 );
    check( text && !strcmp( text, "hosted 0x00000000\n" ), "Host may host: %s", text ? text : "(nothing)" );
    free( text );
    desktop_launch( &ep );
    swprintf( args, ARRAY_SIZE(args), L"other \"%ls\" %ls", outdir, family );
    check( activate( family, L"Other", args ), "Other activated" );

    /* the caller's casing passes through, the caller's family comes from its token (empty: a desktop program) */
    check( open_service( &ep, family, L"COM.WineExplorer.PROBE", &status, &conn, 10000 ) && !status && conn,
           "open of the probe service, other casing: Success (%u)", status );
    check( request( &ep, conn, (const BYTE *)"name?", 5, &rstatus, &answer, &len ) && !rstatus &&
           !strcmp( (char *)answer, "COM.WineExplorer.PROBE|" ), "the provider sees the name as written, no family: %s",
           answer ? (char *)answer : "(none)" );
    free( answer ); answer = NULL;

    /* Other's in-process service is served by Host too */
    check( open_service( &ep, family, L"com.wineexplorer.other", &status, &conn2, 10000 ) && !status,
           "Other's in-process service opens (%u)", status );
    check( request( &ep, conn2, (const BYTE *)"name?", 5, &rstatus, &answer, &len ) &&
           !strcmp( (char *)answer, "com.wineexplorer.other|" ), "and Host serves it: %s",
           answer ? (char *)answer : "(none)" );
    free( answer ); answer = NULL;

    /* 3 MB: chunks and the window both ways */
    big = malloc( 3 * 1024 * 1024 );
    for (i = 0; i < 3 * 1024 * 1024; i++) big[i] = (BYTE)(i * 7 + (i >> 16));
    check( request( &ep, conn, big, 3 * 1024 * 1024, &rstatus, &answer, &len ) && !rstatus &&
           len == 3 * 1024 * 1024 && !memcmp( answer, big, len ), "a 3 MB message comes back unchanged" );
    free( answer ); answer = NULL;

    /* rule b: a message under way on one connection does not hold back another */
    {
        UINT32 req = next_req++, rconn = conn, rreq, flags;

        send_raw( &ep, APPSERVICE_DATA, conn2, req, 0, APPSERVICE_FLAG_FIRST, 2 * CHUNK, big, CHUNK );
        ep.unacked[conn2] += CHUNK;
        check( request( &ep, conn, (const BYTE *)"ping", 4, &rstatus, &answer, &len ) && len == 4,
               "another connection answers while a message is half sent" );
        free( answer ); answer = NULL;
        send_raw( &ep, APPSERVICE_DATA, conn2, req, 0, APPSERVICE_FLAG_LAST, 0, big + CHUNK, CHUNK );
        ep.unacked[conn2] += CHUNK;
        rconn = conn2;
        check( recv_message( &ep, &rconn, &rreq, &flags, &rstatus, &answer, &len, 30000 ) && rreq == req &&
               len == 2 * CHUNK && !memcmp( answer, big, len ), "and the half-sent message completes" );
        free( answer ); answer = NULL;
    }

    /* a message announced over the cap: MessageSizeTooLarge, before any byte goes on */
    {
        UINT32 req = next_req++, rconn = conn2, rreq, flags;

        send_raw( &ep, APPSERVICE_DATA, conn2, req, 0, APPSERVICE_FLAG_FIRST, (UINT64)APPSERVICE_MAX_MESSAGE + 1, big, 16 );
        ep.unacked[conn2] += 16;   /* the broker acknowledges what it drops */
        check( recv_message( &ep, &rconn, &rreq, &flags, &rstatus, &answer, &len, 10000 ) && rreq == req &&
               (flags & APPSERVICE_FLAG_RESPONSE) && rstatus == APPSERVICE_RESPONSE_MESSAGE_TOO_LARGE,
               "over 128 MB: MessageSizeTooLarge (%u)", rstatus );
        free( answer ); answer = NULL;
    }
    free( big );

    /* a protocol break closes the connection for both ends */
    check( open_service( &ep, family, L"com.wineexplorer.probe", &status, &conn3, 10000 ) && !status, "third open" );
    send_raw( &ep, APPSERVICE_DATA, conn3, 99, 0, APPSERVICE_FLAG_LAST, 0, "x", 1 );
    check( wait_for( &ep, APPSERVICE_CLOSED, conn3, &m, 5000 ) && m.hdr.status == APPSERVICE_CLOSED_UNKNOWN,
           "a chunk without its first: CLOSED Unknown (%u)", (unsigned)m.hdr.status );

    /* ACCEPT: the open is answered once the provider accepts; a provider that closes first gives AppUnavailable */
    {
        BOOL opened;
        DWORD took;

        start = GetTickCount();
        opened = open_service( &ep, family, L"com.wineexplorer.lateaccept", &status, &conn3, 10000 );
        took = GetTickCount() - start;
        check( opened && !status && conn3 && took >= 1800, "an open waits for the provider's ACCEPT (%u, %lu ms)",
               status, took );
    }
    check( request( &ep, conn3, (const BYTE *)"ping", 4, &rstatus, &answer, &len ) && !rstatus && len == 4,
           "and the accepted connection answers" );
    free( answer ); answer = NULL;
    send_raw( &ep, APPSERVICE_CLOSE, conn3, 0, 0, 0, 0, NULL, 0 );
    {
        BOOL opened = open_service( &ep, family, L"com.wineexplorer.refuse", &status, &conn3, 10000 );

        check( opened && status == APPSERVICE_STATUS_APP_UNAVAILABLE && !conn3,
               "a provider that closes the connection before it accepts: AppUnavailable (%u)", status );
    }

    /* a packaged caller: Other could not host, and the provider sees its family */
    text = read_file( L"other-done.txt", 30000 );
    free( text );
    text = read_file( L"other.txt", 1000 );
    sprintf( expect, "hosted 0x%08x\nanswer com.wineexplorer.probe|%ls\n", (unsigned)E_ACCESSDENIED, family );
    check( text && !strcmp( text, expect ), "Other may not host; the provider sees its family:\n%s", text ? text : "" );
    free( text );
    fulltrust_checks();

    /* a closed connection: the provider gets CLOSED Completed */
    send_raw( &ep, APPSERVICE_CLOSE, conn2, 0, 0, 0, 0, NULL, 0 );
    Sleep( 500 );
    text = read_file( L"host-log.txt", 1000 );
    check( text && strstr( text, "closed" ) && strstr( text, " 0\n" ), "CLOSE reaches the provider as Completed" );
    free( text );

    /* a malformed message ends that client only */
    check( ep_connect( &bad, 5000 ), "a second client" );
    {
        DWORD done;
        BYTE junk[40] = "not a header";
        wex_pipe_io( bad.pipe, TRUE, junk, sizeof(junk), &done, bad.event, 5000 );
        check( !read_raw( &bad, &m, 3000 ), "a malformed message: the broker drops that client" );
        ep_close( &bad );
    }
    check( request( &ep, conn, (const BYTE *)"ping", 4, &rstatus, &answer, &len ) && len == 4,
           "the other clients go on" );
    free( answer ); answer = NULL;

    /* B254 and the limits while the host serves */
    forged_package( family );
    token_swap( family );
    big = malloc( CHUNK );
    memset( big, 0x5a, CHUNK );
    stalled_sender( &ep, family, big );
    free( big );
    check( request( &ep, conn, (const BYTE *)"ping", 4, &rstatus, &answer, &len ) && len == 4,
           "the connection beside the stalled one goes on" );
    free( answer ); answer = NULL;
    trickle_sender( &ep, family );
    check( request( &ep, conn, (const BYTE *)"ping", 4, &rstatus, &answer, &len ) && len == 4,
           "the connection beside the trickling one goes on" );
    free( answer ); answer = NULL;
    deaf_client();
    check( request( &ep, conn, (const BYTE *)"ping", 4, &rstatus, &answer, &len ) && len == 4,
           "the other clients go on after the deaf one" );
    free( answer ); answer = NULL;
    two_pipe_receiver( family );
    check( request( &ep, conn, (const BYTE *)"ping", 4, &rstatus, &answer, &len ) && len == 4,
           "the first connection goes on after the two-pipe receiver" );
    free( answer ); answer = NULL;
    silent_pipes( family );
    share_by_family( family );
    pipes_per_group( family );
    check( request( &ep, conn, (const BYTE *)"ping", 4, &rstatus, &answer, &len ) && len == 4,
           "the first connection goes on after the family's senders and pipes" );
    free( answer ); answer = NULL;
    slow_receiver( family );
    throttled_sender( family );

    /* the host ends; an open then makes the broker start the Host application (phase 4), which gets
     * "-ServerName:Host.AppX<id>.mca", knows no such role and ends without HOST: AppUnavailable at once, not after the
     * open's wait (BROKER_OPEN_WAIT_MS), and no second start */
    request( &ep, conn, (const BYTE *)"quit", 4, &rstatus, &answer, &len );
    free( answer ); answer = NULL;
    check( wait_for( &ep, APPSERVICE_CLOSED, conn, &m, 10000 ) && m.hdr.status == APPSERVICE_CLOSED_UNKNOWN,
           "the provider's exit closes its connections (%u)", (unsigned)m.hdr.status );
    start = GetTickCount();
    check( open_service( &ep, family, L"com.wineexplorer.probe", &status, &conn, 40000 ) &&
           status == APPSERVICE_STATUS_APP_UNAVAILABLE, "no provider: AppUnavailable (%u) after %lu ms", status,
           GetTickCount() - start );
    check( GetTickCount() - start < 15000, "a started host that ends without hosting fails the open at once (%lu ms)",
           GetTickCount() - start );
    open_flood( family );
    activations( family );
    long_links( family );

    elevated_clients( family );
    handed_over_connections( FALSE );

    /* a second broker does not take the pipe */
    {
        HANDLE second = start_broker();
        check( second && WaitForSingleObject( second, 10000 ) == WAIT_OBJECT_0, "a second broker exits at once" );
        if (second) CloseHandle( second );
    }
    ep_close( &ep );
    if (broker)
    {
        TerminateProcess( broker, 0 );
        CloseHandle( broker );
    }
    printf( failures ? "FAILURES %d\n" : "ALL PASS\n", failures );
    return failures ? 1 : 0;
}

int wmain( int argc, WCHAR *argv[] )
{
    if (argc >= 2 && !wcscmp( argv[1], L"/InvokerPRAID:" )) return run_fulltrust();
    if (argc >= 4 && !wcscmp( argv[1], L"main" ))
    {
        wcscpy( outdir, argv[3] );
        return run_main( argv[2] );
    }
    if (argc >= 4 && !wcscmp( argv[1], L"elevated" ))
    {
        wcscpy( outdir, argv[3] );
        return run_elevated( argv[2] );
    }
    if (argc >= 3 && !wcscmp( argv[1], L"lend" ))
    {
        wcscpy( outdir, argv[2] );
        handed_over_connections( TRUE );
        printf( failures ? "FAILURES %d\n" : "ALL PASS\n", failures );
        return failures ? 1 : 0;
    }
    if (argc >= 3 && !wcscmp( argv[1], L"cost" ))
    {
        wcscpy( outdir, argv[2] );
        return run_cost();
    }
    if (argc >= 6 && !wcscmp( argv[1], L"handover" ))
    {
        wcscpy( outdir, argv[5] );
        return run_handover( argv );
    }
    if (argc >= 4 && !wcscmp( argv[1], L"starthost" ))
    {
        wcscpy( outdir, argv[3] );
        CoInitializeEx( NULL, COINIT_MULTITHREADED );
        return start_ordinary_host( argv[2] ) ? 0 : 1;
    }
    if (argc >= 3 && !wcscmp( argv[1], L"impersonate" ))
    {
        wcscpy( outdir, argv[2] );
        impersonated_elevated();
        return failures ? 1 : 0;
    }
    if (argc >= 3 && !wcscmp( argv[1], L"host" ))
    {
        wcscpy( outdir, argv[2] );
        return run_host();
    }
    if (argc >= 4 && !wcscmp( argv[1], L"other" ))
    {
        wcscpy( outdir, argv[2] );
        return run_other( argv[3] );
    }
    if (argc >= 3 && !wcscmp( argv[1], L"silent" ))
    {
        wcscpy( outdir, argv[2] );
        return run_silent();
    }
    if (argc >= 4 && !wcscmp( argv[1], L"share" ))
    {
        wcscpy( outdir, argv[2] );
        return run_share( argv[3], argc >= 5 ? _wtoi( argv[4] ) : 0 );
    }
    if (argc >= 3 && !wcscmp( argv[1], L"listener" ))
    {
        wcscpy( outdir, argv[2] );
        return run_listener();
    }
    if (argc >= 3 && !wcscmp( argv[1], L"deaflistener" ))
    {
        wcscpy( outdir, argv[2] );
        return run_deaflistener();
    }
    if (argc >= 5 && !wcscmp( argv[1], L"longlinks" ))
    {
        wcscpy( outdir, argv[2] );
        return run_longlinks( argv[3], _wtoi( argv[4] ) );
    }
    if (argc >= 3 && !wcscmp( argv[1], L"lowlink" )) return run_lowlink( argv[2] );
    if (argc >= 3 && !wcscmp( argv[1], L"pipes" ))
    {
        wcscpy( outdir, argv[2] );
        return run_pipes();
    }
    if (argc >= 4 && !wcscmp( argv[1], L"pipechild" ))
    {
        wcscpy( outdir, argv[2] );
        return run_pipechild( _wtoi( argv[3] ) );
    }
    fprintf( stderr, "usage: brokertest main FAMILY OUTDIR | host OUTDIR | other OUTDIR FAMILY | silent OUTDIR | "
             "share OUTDIR FAMILY [1] | pipes OUTDIR | pipechild OUTDIR N\n" );
    return 2;
}
