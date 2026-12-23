/*
 * B284 probe: session 0 reaches a user's ncalrpc endpoint (docs/SESSION0_REVERSE_PIPES.md, tests T1-T8)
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

/* Output is key=value lines on stdout (flushed), for scripts/test_sysrun_server.sh, section s0_reverse.
 *
 *   serve-rpc EP SECS [SDDL]       ncalrpc endpoint EP; "serving=EP", then per call "call level=L user=SID session=S"
 *   serve-rpc-to FILE BACK EP SECS serve-rpc with its lines in FILE and WEXB284_BACK=BACK ("-": none), for a
 *                                  process the broker starts elevated
 *   serve-rpc-filtered EP SECS     serve-rpc under a filtered (UAC split) copy of the own token:
 *                                  "filtered impersonate_priv=0|1 elevated=0|1", then serve-rpc's lines
 *   serve-pipe NAME SECS [SDDL]    \\.\pipe\NAME, accepting; per client "client level=L user=SID session=S pid=P"
 *   call-rpc EP [LEVEL]            RpcMgmtIsServerListening over ncalrpc:[EP] at LEVEL (1 identify, 2 impersonate,
 *                                  0 anonymous): "rpc=STATUS"
 *   call-pipe NAME [LEVEL]         as rpcrt4 opens: open, on ERROR_PIPE_BUSY wait (default wait) and open again:
 *                                  "open=ERROR busy=N server_session=S"
 *   wait NAME MS                   WaitNamedPipe: "wait=ERROR ms=ELAPSED"
 *   poll NAME COUNT                COUNT WaitNamedPipe(1 ms) calls: "poll=ERROR-of-last us_per_poll=N"
 *   create NAME SECS               one instance of \\.\pipe\NAME, held: "created=ERROR"
 *   endpoints COUNT                COUNT dynamic ncalrpc endpoints (RpcServerUseProtseq, no name): "endpoints=N"
 *   launch-call SESSION CMD NAME [close]   launch CMD into SESSION, then call-pipe NAME: "launch=ERROR", "open=..."
 *   flood PREFIX COUNT             one open each of PREFIX0..: "flood busy=N notfound=N other=N worst_ms=N"
 *   watch NAME SECS                WaitNamedPipe(1 ms) until it succeeds: "watch=0 polls=N prev2=MS prev1=MS last=MS"
 *   plain NAME                     CreateFile, WaitNamedPipe, CreateFile: "plain first=E wait=E second=E"
 *   abandon NAME                   CreateFile, WaitNamedPipe, then no open for 8 s: "plain first=E wait=E abandoned"
 *   steal NAME                     CreateFile, WaitNamedPipe, then a second thread on a privilege-less copy of the
 *                                  token opens, then the first opens again (rpcrt4's loop, 5 tries):
 *                                  "steal first=E wait=E other=E own=E"
 *   open-key KEY [FILE]            opens KEY of HKLM for reading: "key=ERROR names=N" (to FILE: for an elevated process)
 * serve-pipe reports "serving=NAME at=MS" (wall-clock milliseconds, as watch's).
 */

#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0602
#include <windows.h>
#include <rpc.h>
#include <sddl.h>
#include <wtsapi32.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void say( const char *fmt, ... )
{
    va_list ap;

    va_start( ap, fmt );
    vprintf( fmt, ap );
    va_end( ap );
    putchar( '\n' );
    fflush( stdout );
}

static void token_facts( HANDLE token, int *level, char *user, size_t size, DWORD *session )
{
    BYTE buf[512];
    DWORD len;
    TOKEN_TYPE type = TokenPrimary;
    SECURITY_IMPERSONATION_LEVEL lvl = SecurityAnonymous;
    char *sid = NULL;

    *level = -1;
    *session = (DWORD)-1;
    strcpy( user, "?" );
    if (GetTokenInformation( token, TokenType, &type, sizeof(type), &len ) && type == TokenImpersonation &&
        GetTokenInformation( token, TokenImpersonationLevel, &lvl, sizeof(lvl), &len ))
        *level = lvl;
    if (GetTokenInformation( token, TokenUser, buf, sizeof(buf), &len ) &&
        ConvertSidToStringSidA( ((TOKEN_USER *)buf)->User.Sid, &sid ))
    {
        snprintf( user, size, "%s", sid );
        LocalFree( sid );
    }
    GetTokenInformation( token, TokenSessionId, session, sizeof(*session), &len );
}

static void thread_facts( int *level, char *user, size_t size, DWORD *session )
{
    HANDLE token;

    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ))
    {
        *level = -(int)GetLastError();
        strcpy( user, "-" );
        *session = (DWORD)-1;
        return;
    }
    token_facts( token, level, user, size, session );
    CloseHandle( token );
}

static SECURITY_ATTRIBUTES *sa_from( const char *sddl, SECURITY_ATTRIBUTES *sa )
{
    PSECURITY_DESCRIPTOR sd = NULL;

    if (!sddl || !*sddl || !strcmp( sddl, "-" )) return NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA( sddl, SDDL_REVISION_1, &sd, NULL ))
    {
        say( "sddl=%lu", GetLastError() );
        exit( 1 );
    }
    sa->nLength = sizeof(*sa);
    sa->lpSecurityDescriptor = sd;
    sa->bInheritHandle = FALSE;
    return sa;
}

static int __stdcall auth_fn( RPC_BINDING_HANDLE client, unsigned long op, RPC_STATUS *status )
{
    char user[256];
    int level;
    DWORD session;
    RPC_STATUS st;

    if ((st = RpcImpersonateClient( client ))) say( "call impersonate=%ld", st );
    else
    {
        thread_facts( &level, user, sizeof(user), &session );
        RpcRevertToSelf();
        say( "call level=%d user=%s session=%ld", level, user, (long)session );
    }
    *status = RPC_S_OK;
    return TRUE;
}

/* T4 on the RPC side (the orchestrator's request): one procedure of a raw interface (no MIDL stubs) impersonates the
 * caller inside the call and answers the level it got and whether the caller is LocalSystem */
#define B284_IF_UUID { 0x6f2a5c1e, 0x8d4b, 0x4e7a, { 0x9b, 0x31, 0x52, 0x84, 0x0c, 0x7d, 0x1e, 0x2f } }
#define NDR_SYNTAX { { 0x8a885d04, 0x1ceb, 0x11c9, { 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60 } }, { 2, 0 } }

static void pipe_path( char *path, size_t n, const char *name );

static HANDLE rpc_stop_event;   /* serve-rpc-stop: a call arrived */

static void __RPC_STUB level_proc( PRPC_MESSAGE msg )
{
    char user[256];
    int out[2] = { -1, 0 };
    DWORD session;
    RPC_STATUS st;

    if ((st = RpcImpersonateClient( NULL ))) out[0] = -1000 - (int)st;
    else
    {
        const char *back = getenv( "WEXB284_BACK" );

        thread_facts( &out[0], user, sizeof(user), &session );
        /* T4 (R3): this thread, now holding the bridged SYSTEM client's token, opens a session 0 pipe; session 0's
         * serving probe prints who arrived, which must be this server's own user, or the open is refused */
        if (back)
        {
            char path[MAX_PATH];
            DWORD n;
            HANDLE h;

            pipe_path( path, sizeof(path), back );
            h = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                             SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION, NULL );
            if (h == INVALID_HANDLE_VALUE) say( "back open=%lu", GetLastError() );
            else
            {
                WriteFile( h, "b", 1, &n, NULL );
                CloseHandle( h );
                say( "back open=0" );
            }
        }
        RpcRevertToSelf();
        out[1] = !strcmp( user, "S-1-5-18" );
        say( "call level=%d user=%s session=%ld", out[0], user, (long)session );
    }
    msg->BufferLength = sizeof(out);
    if (!I_RpcGetBuffer( msg )) memcpy( msg->Buffer, out, sizeof(out) );
    if (rpc_stop_event) SetEvent( rpc_stop_event );
}

static RPC_DISPATCH_FUNCTION level_table[] = { level_proc };
static RPC_DISPATCH_TABLE level_dispatch = { 1, level_table, 0 };
static RPC_SERVER_INTERFACE level_server_if = { sizeof(RPC_SERVER_INTERFACE), { B284_IF_UUID, { 1, 0 } },
                                                NDR_SYNTAX, &level_dispatch, 0, NULL, NULL, NULL, 0 };
static RPC_CLIENT_INTERFACE level_client_if = { sizeof(RPC_CLIENT_INTERFACE), { B284_IF_UUID, { 1, 0 } },
                                                NDR_SYNTAX, NULL, 0, NULL, 0, NULL, 0 };

/* the serving process's own token: "self impersonate_priv=0|1|2 (absent, disabled, enabled) integrity=RID elevated=0|1" */
static void self_report( void )
{
    TOKEN_ELEVATION elev = { 0 };
    TOKEN_PRIVILEGES *privs;
    DWORD n = 0, i, rid = 0;
    char label[64];
    HANDLE token;
    LUID luid;
    int state = 0;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return;
    LookupPrivilegeValueA( NULL, "SeImpersonatePrivilege", &luid );
    GetTokenInformation( token, TokenPrivileges, NULL, 0, &n );
    if ((privs = malloc( n )) && GetTokenInformation( token, TokenPrivileges, privs, n, &n ))
        for (i = 0; i < privs->PrivilegeCount; i++)
            if (!memcmp( &privs->Privileges[i].Luid, &luid, sizeof(luid) ))
                state = (privs->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) ? 2 : 1;
    free( privs );
    if (GetTokenInformation( token, TokenIntegrityLevel, label, sizeof(label), &n ))
    {
        PSID sid = ((TOKEN_MANDATORY_LABEL *)label)->Label.Sid;
        rid = *GetSidSubAuthority( sid, *GetSidSubAuthorityCount( sid ) - 1 );
    }
    GetTokenInformation( token, TokenElevation, &elev, sizeof(elev), &n );
    CloseHandle( token );
    say( "self impersonate_priv=%d integrity=%#lx elevated=%lu", state, rid, elev.TokenIsElevated );
}

static int serve_rpc( const char *ep, int secs, const char *sddl )
{
    SECURITY_ATTRIBUTES sa;
    SECURITY_ATTRIBUTES *psa = sa_from( sddl, &sa );
    RPC_STATUS st;

    self_report();

    if ((st = RpcServerUseProtseqEpA( (RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)ep,
                                      psa ? psa->lpSecurityDescriptor : NULL )))
    {
        say( "serving=error %ld", st );
        return 1;
    }
    RpcServerRegisterAuthInfoA( NULL, RPC_C_AUTHN_WINNT, NULL, NULL );
    RpcMgmtSetAuthorizationFn( auth_fn );
    if ((st = RpcServerRegisterIf( &level_server_if, NULL, NULL )))
    {
        say( "serving=error register %ld", st );
        return 1;
    }
    if ((st = RpcServerListen( 1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE )))
    {
        say( "serving=error %ld", st );
        return 1;
    }
    say( "serving=%s", ep );
    Sleep( secs * 1000 );
    RpcMgmtStopServerListening( NULL );
    return 0;
}

static int call_rpc( const char *ep, int level )
{
    RPC_CSTR str = NULL;
    RPC_BINDING_HANDLE b = NULL;
    RPC_SECURITY_QOS qos = { RPC_C_SECURITY_QOS_VERSION, RPC_C_QOS_CAPABILITIES_DEFAULT, RPC_C_QOS_IDENTITY_STATIC,
                             RPC_C_IMP_LEVEL_IMPERSONATE };
    RPC_STATUS st;

    qos.ImpersonationType = level == 0 ? RPC_C_IMP_LEVEL_ANONYMOUS : level == 1 ? RPC_C_IMP_LEVEL_IDENTIFY
                                                                                : RPC_C_IMP_LEVEL_IMPERSONATE;
    RpcStringBindingComposeA( NULL, (RPC_CSTR)"ncalrpc", NULL, (RPC_CSTR)ep, NULL, &str );
    if ((st = RpcBindingFromStringBindingA( str, &b )))
    {
        say( "rpc=%ld", st );
        return 1;
    }
    RpcBindingSetAuthInfoExA( b, NULL, RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_AUTHN_WINNT, NULL, 0, &qos );
    st = RpcMgmtIsServerListening( b );
    say( "rpc=%ld", st );  /* Wine: a presence check only (RPCRT4_IsServerListening), no connection */
    /* the procedure, a real connection and call: what the server's impersonation got */
    {
        RPC_MESSAGE msg;
        int in = 0, out[2] = { -2, 0 };

        memset( &msg, 0, sizeof(msg) );
        msg.Handle = b;
        msg.RpcInterfaceInformation = &level_client_if;
        msg.ProcNum = 0;
        msg.BufferLength = sizeof(in);
        if (!(st = I_RpcGetBuffer( &msg )))
        {
            memcpy( msg.Buffer, &in, sizeof(in) );
            if (!(st = I_RpcSendReceive( &msg )) && msg.BufferLength >= sizeof(out))
                memcpy( out, msg.Buffer, sizeof(out) );
            I_RpcFreeBuffer( &msg );
        }
        say( "rpclevel=%d system=%d status=%ld", out[0], out[1], st );
    }
    RpcBindingFree( &b );
    RpcStringFreeA( &str );
    return 0;
}


static DWORD WINAPI rpc_stop_thread( void *arg )
{
    ULONGLONG t0;

    (void)arg;
    WaitForSingleObject( rpc_stop_event, INFINITE );
    Sleep( 50 );  /* let level_proc return and write PKT_RESPONSE */
    t0 = GetTickCount64();
    RpcMgmtStopServerListening( NULL );
    RpcMgmtWaitServerListen();
    say( "stopped=0 ms=%lu", (unsigned long)(GetTickCount64() - t0) );
    return 0;
}

static int serve_rpc_stop( const char *ep, const char *stop_file )
{
    RPC_STATUS st;
    ULONGLONG t0;

    if ((st = RpcServerUseProtseqEpA( (RPC_CSTR)"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_CSTR)ep, NULL )))
    {
        say( "serving=error %ld", st );
        return 1;
    }
    if ((st = RpcServerRegisterIf( &level_server_if, NULL, NULL )))
    {
        say( "serving=error register %ld", st );
        return 1;
    }
    if (!strcmp( stop_file, "-" ))
    {
        rpc_stop_event = CreateEventA( NULL, TRUE, FALSE, NULL );
        CloseHandle( CreateThread( NULL, 0, rpc_stop_thread, NULL, 0, NULL ) );
    }
    if ((st = RpcServerListen( 1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE )))
    {
        say( "serving=error %ld", st );
        return 1;
    }
    say( "serving=%s", ep );
    if (strcmp( stop_file, "-" ))
    {
        while (GetFileAttributesA( stop_file ) == INVALID_FILE_ATTRIBUTES) Sleep( 20 );
        t0 = GetTickCount64();
        RpcMgmtStopServerListening( NULL );
        RpcMgmtWaitServerListen();
        say( "stopped=0 ms=%lu", (unsigned long)(GetTickCount64() - t0) );
    }
    else
    {
        Sleep( 5000 );
    }
    return 0;
}

static HANDLE open_lrpc_pipe( const char *ep, DWORD *out_err )
{
    char path[MAX_PATH];
    HANDLE h = INVALID_HANDLE_VALUE;
    DWORD err = 0;
    int busy = 0;

    snprintf( path, sizeof(path), "\\\\.\\pipe\\lrpc\\%s", ep );
    for (;;)
    {
        h = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
        if (h != INVALID_HANDLE_VALUE) break;
        err = GetLastError();
        if (err != ERROR_PIPE_BUSY || busy++ >= 4) break;
        if (!WaitNamedPipeA( path, NMPWAIT_USE_DEFAULT_WAIT ))
        {
            err = GetLastError();
            break;
        }
    }
    *out_err = err;
    return h;
}

static void build_rpc_bind( unsigned char pkt[72] )
{
    unsigned short ver = 0;
    unsigned char drep[4] = { 0x10, 0, 0, 0 };
    unsigned short flen = 72, tsize = 0x16d0, rsize = 0x16d0, cid = 0;
    unsigned int call_id = 1;
    static const unsigned char ndr[20] = {
        0x04, 0x5d, 0x88, 0x8a, 0xeb, 0x1c, 0xc9, 0x11, 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60,
        0x02, 0x00, 0x00, 0x00
    };
    static const unsigned char ifid[20] = {
        0x1e, 0x5c, 0x2a, 0x6f, 0x4b, 0x8d, 0x7a, 0x4e, 0x9b, 0x31, 0x52, 0x84, 0x0c, 0x7d, 0x1e, 0x2f,
        0x01, 0x00, 0x00, 0x00
    };

    (void)ver;
    memset( pkt, 0, 72 );
    pkt[0] = 5; pkt[1] = 0; pkt[2] = 11; pkt[3] = 3;  /* PKT_BIND, FIRST|LAST */
    memcpy( pkt + 4, drep, 4 );
    memcpy( pkt + 8, &flen, 2 );
    memcpy( pkt + 12, &call_id, 4 );
    memcpy( pkt + 16, &tsize, 2 );
    memcpy( pkt + 18, &rsize, 2 );
    pkt[24] = 1;  /* num_elements */
    memcpy( pkt + 28, &cid, 2 );
    pkt[30] = 1;  /* num_syntaxes */
    memcpy( pkt + 32, ifid, 20 );
    memcpy( pkt + 52, ndr, 20 );
}

static int raw_rpc_close( const char *ep )
{
    unsigned char bind_pkt[72], req_pkt[28], resp[512];
    unsigned char drep[4] = { 0x10, 0, 0, 0 };
    unsigned short flen = 28;
    unsigned int call_id = 2, alloc_hint = 4;
    DWORD err = 0, n = 0;
    HANDLE h;
    int sys_ok = 0;

    h = open_lrpc_pipe( ep, &err );
    if (h == INVALID_HANDLE_VALUE) { say( "rpc-close open=%lu", err ); return 1; }
    build_rpc_bind( bind_pkt );
    if (!WriteFile( h, bind_pkt, sizeof(bind_pkt), &n, NULL ) || n != sizeof(bind_pkt))
    {
        say( "rpc-close bind_write=%lu", GetLastError() );
        CloseHandle( h );
        return 1;
    }
    if (!ReadFile( h, resp, sizeof(resp), &n, NULL ) || n < 16 || resp[2] != 12)
    {
        say( "rpc-close bind_ack_err=%lu n=%lu ptype=%u", GetLastError(), n, n >= 3 ? resp[2] : 255 );
        CloseHandle( h );
        return 1;
    }
    memset( req_pkt, 0, sizeof(req_pkt) );
    req_pkt[0] = 5; req_pkt[1] = 0; req_pkt[2] = 0; req_pkt[3] = 3;  /* PKT_REQUEST, FIRST|LAST */
    memcpy( req_pkt + 4, drep, 4 );
    memcpy( req_pkt + 8, &flen, 2 );
    memcpy( req_pkt + 12, &call_id, 4 );
    memcpy( req_pkt + 16, &alloc_hint, 4 );
    if (!WriteFile( h, req_pkt, sizeof(req_pkt), &n, NULL ) || n != sizeof(req_pkt))
    {
        say( "rpc-close req_write=%lu", GetLastError() );
        CloseHandle( h );
        return 1;
    }
    /* Wait 1 s so the server answers and closes immediately before we read. */
    Sleep( 1000 );
    memset( resp, 0, sizeof(resp) );
    if (!ReadFile( h, resp, sizeof(resp), &n, NULL ))
    {
        say( "rpc-close read=%lu", GetLastError() );
        CloseHandle( h );
        return 1;
    }
    if (n >= 32 && resp[2] == 2)
    {
        int out[2] = { 0, 0 };
        memcpy( out, resp + 24, sizeof(out) );
        sys_ok = out[1];
    }
    say( "rpc-close ok=%d ptype=%u n=%lu system=%d", (n >= 32 && resp[2] == 2) ? 1 : 0,
         n >= 3 ? resp[2] : 255, n, sys_ok );
    CloseHandle( h );
    return (n >= 32 && resp[2] == 2) ? 0 : 1;
}

static int raw_rpc_unread( const char *ep, int secs )
{
    unsigned char bind_pkt[72];
    DWORD err = 0, n = 0;
    HANDLE h;

    h = open_lrpc_pipe( ep, &err );
    if (h == INVALID_HANDLE_VALUE) { say( "rpc-unread open=%lu", err ); return 1; }
    build_rpc_bind( bind_pkt );
    if (!WriteFile( h, bind_pkt, sizeof(bind_pkt), &n, NULL ) || n != sizeof(bind_pkt))
    {
        say( "rpc-unread bind_write=%lu", GetLastError() );
        CloseHandle( h );
        return 1;
    }
    say( "bound=sent" );
    Sleep( secs * 1000 );
    CloseHandle( h );
    return 0;
}

static int rpc1000( const char *ep, int count )
{
    RPC_CSTR str = NULL;
    RPC_BINDING_HANDLE b = NULL;
    RPC_SECURITY_QOS qos = { RPC_C_SECURITY_QOS_VERSION, RPC_C_QOS_CAPABILITIES_DEFAULT, RPC_C_QOS_IDENTITY_STATIC,
                             RPC_C_IMP_LEVEL_IDENTIFY };
    RPC_STATUS st, last_st = 0;
    ULONGLONG t0;
    int i, ok = 0, fail = 0;

    RpcStringBindingComposeA( NULL, (RPC_CSTR)"ncalrpc", NULL, (RPC_CSTR)ep, NULL, &str );
    if ((st = RpcBindingFromStringBindingA( str, &b )))
    {
        say( "rpc1000 bind=%ld", st );
        RpcStringFreeA( &str );
        return 1;
    }
    RpcBindingSetAuthInfoExA( b, NULL, RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_AUTHN_WINNT, NULL, 0, &qos );
    t0 = GetTickCount64();
    for (i = 0; i < count; i++)
    {
        RPC_MESSAGE msg;
        int in = 0, out[2] = { -2, 0 };

        memset( &msg, 0, sizeof(msg) );
        msg.Handle = b;
        msg.RpcInterfaceInformation = &level_client_if;
        msg.ProcNum = 0;
        msg.BufferLength = sizeof(in);
        if (!(st = I_RpcGetBuffer( &msg )))
        {
            memcpy( msg.Buffer, &in, sizeof(in) );
            if (!(st = I_RpcSendReceive( &msg )) && msg.BufferLength >= sizeof(out))
                memcpy( out, msg.Buffer, sizeof(out) );
            I_RpcFreeBuffer( &msg );
        }
        if (!st && out[1] == 1) ok++;
        else { fail++; last_st = st; }
    }
    say( "rpc1000 count=%d ok=%d fail=%d last_status=%ld ms=%lu",
         count, ok, fail, last_st, (unsigned long)(GetTickCount64() - t0) );
    RpcBindingFree( &b );
    RpcStringFreeA( &str );
    return fail ? 1 : 0;
}

static void pipe_path( char *path, size_t n, const char *name )
{
    snprintf( path, n, "\\\\.\\pipe\\%s", name );
}

/* wall-clock milliseconds, comparable between processes of the machine */
static long long now_ms(void)
{
    FILETIME ft;
    ULARGE_INTEGER u;

    GetSystemTimePreciseAsFileTime( &ft );
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)(u.QuadPart / 10000);
}

/* T5 (the orchestrator's condition 4): WaitNamedPipe(1 ms) in a loop until it succeeds; the start times of the last
 * three polls, for the suite to count the polls after the endpoint listened */
static int watch_pipe( const char *name, int secs )
{
    char path[MAX_PATH];
    long long starts[3] = { 0, 0, 0 }, end = now_ms() + secs * 1000LL;
    unsigned long polls = 0;

    pipe_path( path, sizeof(path), name );
    while (now_ms() < end)
    {
        starts[0] = starts[1];
        starts[1] = starts[2];
        starts[2] = now_ms();
        polls++;
        if (WaitNamedPipeA( path, 1 ))
        {
            say( "watch=0 polls=%lu prev2=%lld prev1=%lld last=%lld", polls, starts[0], starts[1], starts[2] );
            return 0;
        }
    }
    say( "watch=%lu polls=%lu", GetLastError(), polls );
    return 0;
}

/* T9: a plain CreateFile, no wait loop: busy once; after WaitNamedPipe the open succeeds, or (abandon) is never
 * made, and the held end must be closed by session 0 */
static int plain_open( const char *name, int abandon )
{
    char path[MAX_PATH];
    DWORD first, waited, second = 0, n;
    HANDLE h;

    pipe_path( path, sizeof(path), name );
    h = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
    first = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (h != INVALID_HANDLE_VALUE) CloseHandle( h );
    waited = WaitNamedPipeA( path, NMPWAIT_USE_DEFAULT_WAIT ) ? 0 : GetLastError();
    if (abandon)
    {
        say( "plain first=%lu wait=%lu abandoned", first, waited );
        Sleep( 8000 );  /* alive past the 5 s hold: the expiry, not the process's end, closes it */
        return 0;
    }
    h = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
    if (h == INVALID_HANDLE_VALUE) second = GetLastError();
    else
    {
        WriteFile( h, "x", 1, &n, NULL );
        CloseHandle( h );
    }
    say( "plain first=%lu wait=%lu second=%lu", first, waited, second );
    return 0;
}

/* T9 with R1 (the reviewer's): the end held for thread A's open must not go to thread B of the same process on
 * another token (a copy without privileges, so its description differs); B's open is a fresh one (busy), and A
 * still connects by opening again as rpcrt4 does */
struct steal_ctx
{
    const char *path;
    DWORD err;
};

static DWORD WINAPI steal_thread( void *arg )
{
    struct steal_ctx *ctx = arg;
    HANDLE own, restricted, imp, h;

    ctx->err = 0xdead;
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &own )) return 0;
    if (CreateRestrictedToken( own, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 0, NULL, &restricted ) &&
        DuplicateTokenEx( restricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &imp ))
    {
        if (SetThreadToken( NULL, imp ))
        {
            h = CreateFileA( ctx->path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
            ctx->err = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
            if (h != INVALID_HANDLE_VALUE) CloseHandle( h );
            RevertToSelf();
        }
        CloseHandle( imp );
        CloseHandle( restricted );
    }
    CloseHandle( own );
    return 0;
}

static int steal_open( const char *name )
{
    char path[MAX_PATH];
    struct steal_ctx ctx;
    DWORD first, waited, own = 0, tries = 0, n;
    HANDLE h, thread;

    pipe_path( path, sizeof(path), name );
    h = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
    first = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (h != INVALID_HANDLE_VALUE) CloseHandle( h );
    waited = WaitNamedPipeA( path, NMPWAIT_USE_DEFAULT_WAIT ) ? 0 : GetLastError();
    ctx.path = path;
    thread = CreateThread( NULL, 0, steal_thread, &ctx, 0, NULL );
    WaitForSingleObject( thread, 20000 );
    CloseHandle( thread );
    for (;;)
    {
        tries++;
        h = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
        if (h != INVALID_HANDLE_VALUE) { own = 0; break; }
        own = GetLastError();
        if (own != ERROR_PIPE_BUSY || tries >= 5) break;
        WaitNamedPipeA( path, NMPWAIT_USE_DEFAULT_WAIT );
    }
    if (h != INVALID_HANDLE_VALUE)
    {
        WriteFile( h, "x", 1, &n, NULL );
        CloseHandle( h );
    }
    say( "steal first=%lu wait=%lu other=%lu own=%lu", first, waited, ctx.err, own );
    return 0;
}

static int serve_pipe( const char *name, int secs, const char *sddl )
{
    char path[MAX_PATH], user[256];
    SECURITY_ATTRIBUTES sa;
    SECURITY_ATTRIBUTES *psa = sa_from( sddl, &sa );
    DWORD start = GetTickCount(), got, session;
    OVERLAPPED ov;
    HANDLE h;
    char c;
    int level, first = 1;

    pipe_path( path, sizeof(path), name );
    while (GetTickCount() - start < (DWORD)secs * 1000)
    {
        h = CreateNamedPipeA( path, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE,
                              PIPE_UNLIMITED_INSTANCES, 512, 512, 0, psa );
        if (h == INVALID_HANDLE_VALUE)
        {
            say( "serving=error %lu", GetLastError() );
            return 1;
        }
        if (first) say( "serving=%s at=%lld", name, now_ms() );
        first = 0;
        memset( &ov, 0, sizeof(ov) );
        ov.hEvent = CreateEventA( NULL, TRUE, FALSE, NULL );
        if (!ConnectNamedPipe( h, &ov ) && GetLastError() == ERROR_IO_PENDING &&
            WaitForSingleObject( ov.hEvent, secs * 1000 - (GetTickCount() - start) ) != WAIT_OBJECT_0)
        {
            CancelIo( h );
            CloseHandle( h );
            CloseHandle( ov.hEvent );
            break;
        }
        ResetEvent( ov.hEvent );
        if (ReadFile( h, &c, 1, NULL, &ov ) || GetLastError() == ERROR_IO_PENDING)
            GetOverlappedResult( h, &ov, &got, TRUE );
        {
            ULONG csid = 0, cpid = 0;

            GetNamedPipeClientSessionId( h, &csid );
            GetNamedPipeClientProcessId( h, &cpid );
            if (!ImpersonateNamedPipeClient( h ))
                say( "client impersonate=%lu csession=%lu pid=%lu", GetLastError(), csid, cpid );
            else
            {
                thread_facts( &level, user, sizeof(user), &session );
                RevertToSelf();
                say( "client level=%d user=%s session=%ld csession=%lu pid=%lu", level, user, (long)session, csid,
                     cpid );
            }
        }
        WriteFile( h, "y", 1, &got, NULL );
        FlushFileBuffers( h );
        DisconnectNamedPipe( h );
        CloseHandle( h );
        CloseHandle( ov.hEvent );
    }
    return 0;
}

static DWORD sqos_of( int level )
{
    return SECURITY_SQOS_PRESENT | (level == 0 ? SECURITY_ANONYMOUS : level == 1 ? SECURITY_IDENTIFICATION
                                                                                  : SECURITY_IMPERSONATION);
}

static int call_pipe( const char *name, int level )
{
    char path[MAX_PATH], c = 0;
    ULONG sid = (ULONG)-1;
    DWORD err = 0, n;
    HANDLE h;
    int busy = 0, wait_failed = 0;

    pipe_path( path, sizeof(path), name );
    for (;;)
    {
        h = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                         level < 0 ? 0 : sqos_of( level ), NULL );
        if (h != INVALID_HANDLE_VALUE) break;
        err = GetLastError();
        if (err != ERROR_PIPE_BUSY || busy++ >= 4) break;
        if (!WaitNamedPipeA( path, NMPWAIT_USE_DEFAULT_WAIT ))
        {
            err = GetLastError();
            wait_failed = 1;
            break;
        }
    }
    if (h == INVALID_HANDLE_VALUE)
    {
        /* failed_at: which call gave the error, the wait or the open (T6b tells them apart) */
        say( "open=%lu busy=%d failed_at=%s", err, busy, wait_failed ? "wait" : "open" );
        return 0;
    }
    GetNamedPipeServerSessionId( h, &sid );
    WriteFile( h, "x", 1, &n, NULL );
    ReadFile( h, &c, 1, &n, NULL );
    say( "open=0 busy=%d server_session=%lu reply=%c", busy, sid, c ? c : '-' );
    CloseHandle( h );
    return 0;
}

static int wait_pipe( const char *name, DWORD ms )
{
    char path[MAX_PATH];
    DWORD start = GetTickCount();
    BOOL ok;

    pipe_path( path, sizeof(path), name );
    ok = WaitNamedPipeA( path, ms );
    say( "wait=%lu ms=%lu", ok ? 0 : GetLastError(), GetTickCount() - start );
    return 0;
}

static int poll_pipe( const char *name, int count )
{
    char path[MAX_PATH];
    LARGE_INTEGER f, a, b;
    DWORD err = 0;
    int i;

    pipe_path( path, sizeof(path), name );
    QueryPerformanceFrequency( &f );
    QueryPerformanceCounter( &a );
    for (i = 0; i < count; i++) err = WaitNamedPipeA( path, 1 ) ? 0 : GetLastError();
    QueryPerformanceCounter( &b );
    say( "poll=%lu us_per_poll=%lld", err, (b.QuadPart - a.QuadPart) * 1000000 / f.QuadPart / (count ? count : 1) );
    return 0;
}

static int create_pipe( const char *name, int secs )
{
    char path[MAX_PATH];
    HANDLE h;

    pipe_path( path, sizeof(path), name );
    h = CreateNamedPipeA( path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, PIPE_UNLIMITED_INSTANCES, 512, 512, 0, NULL );
    say( "created=%lu", h == INVALID_HANDLE_VALUE ? GetLastError() : 0 );
    if (h != INVALID_HANDLE_VALUE) Sleep( secs * 1000 );
    return 0;
}

static int endpoints( int count )
{
    RPC_BINDING_VECTOR *v = NULL;
    RPC_STATUS st = 0;
    int i;

    for (i = 0; i < count && !st; i++) st = RpcServerUseProtseqA( (RPC_CSTR)"ncalrpc", 1, NULL );
    if (!RpcServerInqBindings( &v )) RpcBindingVectorFree( &v );
    say( "endpoints=%d status=%ld", i, st );
    return 0;
}

/* T7: COUNT opens of PREFIX0..PREFIX<COUNT-1>, one each, never waited for: how many came back busy (a call
 * started), how many not found, how many other, and the slowest open */
static int flood( const char *prefix, int count )
{
    char path[MAX_PATH];
    DWORD start, worst = 0, err;
    int i, busy = 0, notfound = 0, other = 0;
    HANDLE h;

    for (i = 0; i < count; i++)
    {
        snprintf( path, sizeof(path), "\\\\.\\pipe\\%s%d", prefix, i );
        start = GetTickCount();
        h = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
        err = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
        if (GetTickCount() - start > worst) worst = GetTickCount() - start;
        if (h != INVALID_HANDLE_VALUE) CloseHandle( h );
        if (err == ERROR_PIPE_BUSY) busy++;
        else if (err == ERROR_FILE_NOT_FOUND) notfound++;
        else other++;
    }
    say( "flood busy=%d notfound=%d other=%d worst_ms=%lu", busy, notfound, other, worst );
    return 0;
}

/* T3 (R2): a session 0 program launches CMDLINE into SESSION (B216: WTSQueryUserToken, CreateProcessAsUser), closes
 * the launch's handles at once when asked (C2), then opens NAME as call-pipe does */
static int launch_call( DWORD session, const char *cmdline, const char *name, int close_first )
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    HANDLE token;
    char cmd[1024];

    if (!WTSQueryUserToken( session, &token ))
    {
        say( "launch=%lu", GetLastError() );
        return 0;
    }
    memset( &si, 0, sizeof(si) );
    si.cb = sizeof(si);
    snprintf( cmd, sizeof(cmd), "%s", cmdline );
    if (!CreateProcessAsUserA( token, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        say( "launch=%lu", GetLastError() );
        CloseHandle( token );
        return 0;
    }
    CloseHandle( token );
    if (close_first)
    {
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
    }
    say( "launch=0 pid=%lu", pi.dwProcessId );
    Sleep( 2000 );
    call_pipe( name, -1 );
    if (!close_first)
    {
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
    }
    return 0;
}

/* T4 (draft 5, the reviewer's filtered-token case): an administrator's ordinary programs run with the filtered (UAC
 * split) token. This probe filters its own token as Windows does (CreateRestrictedToken, DISABLE_MAX_PRIVILEGE and
 * LUA_TOKEN: no SeImpersonatePrivilege, not elevated), says what the copy holds, and runs serve-rpc under it
 * (CreateProcessAsUser of a restricted copy of the caller's own token needs no privilege) */
static int serve_rpc_filtered( const char *name, const char *secs )
{
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    HANDLE own, filtered;
    TOKEN_ELEVATION elev = { 0 };
    PRIVILEGE_SET ps;
    BOOL has = TRUE;
    DWORD n;
    char exe[MAX_PATH], cmd[1024];

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &own ) ||
        !CreateRestrictedToken( own, DISABLE_MAX_PRIVILEGE | LUA_TOKEN, 0, NULL, 0, NULL, 0, NULL, &filtered ))
    {
        say( "serving=error filter %lu", GetLastError() );
        return 1;
    }
    ps.PrivilegeCount = 1;
    ps.Control = PRIVILEGE_SET_ALL_NECESSARY;
    ps.Privilege[0].Attributes = 0;
    LookupPrivilegeValueA( NULL, "SeImpersonatePrivilege", &ps.Privilege[0].Luid );
    {
        HANDLE imp;

        /* PrivilegeCheck wants an impersonation token */
        if (DuplicateToken( filtered, SecurityIdentification, &imp ))
        {
            if (!PrivilegeCheck( imp, &ps, &has )) has = -1;
            CloseHandle( imp );
        }
    }
    GetTokenInformation( filtered, TokenElevation, &elev, sizeof(elev), &n );
    say( "filtered impersonate_priv=%d elevated=%lu", (int)has, elev.TokenIsElevated );
    fflush( stdout );
    GetModuleFileNameA( NULL, exe, sizeof(exe) );
    snprintf( cmd, sizeof(cmd), "\"%s\" serve-rpc %s %s -", exe, name, secs );
    memset( &si, 0, sizeof(si) );
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle( STD_INPUT_HANDLE );
    si.hStdOutput = GetStdHandle( STD_OUTPUT_HANDLE );
    si.hStdError = GetStdHandle( STD_ERROR_HANDLE );
    if (!CreateProcessAsUserA( filtered, NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi ))
    {
        say( "serving=error launch %lu", GetLastError() );
        return 1;
    }
    WaitForSingleObject( pi.hProcess, INFINITE );
    return 0;
}

/* the error itself: reg.exe says "not found" for every one */
static int open_key( const char *name, const char *file )
{
    DWORD err, names = 0;
    HKEY key;

    if (file && !freopen( file, "w", stdout )) return 1;
    if (!(err = RegOpenKeyExA( HKEY_LOCAL_MACHINE, name, 0, KEY_READ, &key )))
    {
        err = RegQueryInfoKeyA( key, NULL, NULL, NULL, NULL, NULL, NULL, &names, NULL, NULL, NULL, NULL );
        RegCloseKey( key );
    }
    say( "key=%lu names=%lu", err, names );
    return 0;
}

int main( int argc, char **argv )
{
    const char *cmd = argc > 1 ? argv[1] : "";

    if (!strcmp( cmd, "open-key" ) && argc > 2) return open_key( argv[2], argc > 3 ? argv[3] : NULL );

    if (!strcmp( cmd, "flood" ) && argc > 3) return flood( argv[2], atoi( argv[3] ) );
    if (!strcmp( cmd, "watch" ) && argc > 3) return watch_pipe( argv[2], atoi( argv[3] ) );
    if (!strcmp( cmd, "plain" ) && argc > 2) return plain_open( argv[2], 0 );
    if (!strcmp( cmd, "abandon" ) && argc > 2) return plain_open( argv[2], 1 );
    if (!strcmp( cmd, "steal" ) && argc > 2) return steal_open( argv[2] );
    if (!strcmp( cmd, "launch-call" ) && argc > 4)
        return launch_call( strtoul( argv[2], NULL, 0 ), argv[3], argv[4], argc > 5 && !strcmp( argv[5], "close" ) );
    if (!strcmp( cmd, "serve-rpc" ) && argc > 3) return serve_rpc( argv[2], atoi( argv[3] ), argc > 4 ? argv[4] : NULL );
    /* for a process the broker starts elevated (no console, no environment of ours): the output file and the way
     * back's pipe name as arguments */
    if (!strcmp( cmd, "serve-rpc-to" ) && argc > 5)
    {
        if (!freopen( argv[2], "w", stdout )) return 1;
        if (strcmp( argv[3], "-" )) SetEnvironmentVariableA( "WEXB284_BACK", argv[3] ), _putenv_s( "WEXB284_BACK", argv[3] );
        return serve_rpc( argv[4], atoi( argv[5] ), NULL );
    }
    if (!strcmp( cmd, "serve-rpc-filtered" ) && argc > 3) return serve_rpc_filtered( argv[2], argv[3] );
    if (!strcmp( cmd, "serve-pipe" ) && argc > 3)
        return serve_pipe( argv[2], atoi( argv[3] ), argc > 4 ? argv[4] : NULL );
    if (!strcmp( cmd, "call-rpc" ) && argc > 2) return call_rpc( argv[2], argc > 3 ? atoi( argv[3] ) : 2 );
    if (!strcmp( cmd, "rpc1000" ) && argc > 2) return rpc1000( argv[2], argc > 3 ? atoi( argv[3] ) : 1000 );
    if (!strcmp( cmd, "serve-rpc-stop" ) && argc > 3) return serve_rpc_stop( argv[2], argv[3] );
    if (!strcmp( cmd, "raw-rpc-close" ) && argc > 2) return raw_rpc_close( argv[2] );
    if (!strcmp( cmd, "raw-rpc-unread" ) && argc > 3) return raw_rpc_unread( argv[2], atoi( argv[3] ) );
    if (!strcmp( cmd, "call-pipe" ) && argc > 2) return call_pipe( argv[2], argc > 3 ? atoi( argv[3] ) : -1 );
    if (!strcmp( cmd, "wait" ) && argc > 3) return wait_pipe( argv[2], strtoul( argv[3], NULL, 0 ) );
    if (!strcmp( cmd, "poll" ) && argc > 3) return poll_pipe( argv[2], atoi( argv[3] ) );
    if (!strcmp( cmd, "create" ) && argc > 3) return create_pipe( argv[2], atoi( argv[3] ) );
    if (!strcmp( cmd, "endpoints" ) && argc > 2) return endpoints( atoi( argv[2] ) );
    fprintf( stderr, "usage: see the source\n" );
    return 2;
}
