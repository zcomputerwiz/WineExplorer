/*
 * probe-rpc-callattrs2.c: RpcServerInqCallAttributesW/A inside a server call, second pass: structure layout, order of
 * checks, principal name length units, the ANSI form, each query flag, opnum, the version 3 client id. In-process server
 * and client over ncalrpc. Build with probe-rpc-callattrs2.idl through midl (scripts/probe-rpc-callattrs2.cmd). Run on
 * the Windows host and on a Wine guest; compare the rows. Copyright (C) the WineExplorer authors.
 * License: GPL-2.0-or-later.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <rpc.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include "probe-rpc-callattrs2_h.h"

handle_t wexattr_binding;
void __RPC_FAR *__RPC_USER midl_user_allocate( size_t n ) { return malloc( n ); }
void __RPC_USER midl_user_free( void __RPC_FAR *p ) { free( p ); }

static void layout( void )
{
#define L(t) printf( "ROW sizeof %s %u\n", #t, (unsigned)sizeof(t) )
#define O(t,f) printf( "ROW offset %s.%s %u\n", #t, #f, (unsigned)offsetof(t, f) )
    L(RPC_CALL_ATTRIBUTES_V1_W); L(RPC_CALL_ATTRIBUTES_V2_W); L(RPC_CALL_ATTRIBUTES_V3_W);
    L(RPC_CALL_ATTRIBUTES_V1_A); L(RPC_CALL_ATTRIBUTES_V2_A); L(RPC_CALL_ATTRIBUTES_V3_A); L(RPC_CALL_LOCAL_ADDRESS_V1);
    O(RPC_CALL_ATTRIBUTES_V3_W, Flags); O(RPC_CALL_ATTRIBUTES_V3_W, ServerPrincipalNameBufferLength);
    O(RPC_CALL_ATTRIBUTES_V3_W, ServerPrincipalName); O(RPC_CALL_ATTRIBUTES_V3_W, ClientPrincipalNameBufferLength);
    O(RPC_CALL_ATTRIBUTES_V3_W, ClientPrincipalName); O(RPC_CALL_ATTRIBUTES_V3_W, AuthenticationLevel);
    O(RPC_CALL_ATTRIBUTES_V3_W, NullSession); O(RPC_CALL_ATTRIBUTES_V3_W, KernelModeCaller);
    O(RPC_CALL_ATTRIBUTES_V3_W, ProtocolSequence); O(RPC_CALL_ATTRIBUTES_V3_W, IsClientLocal);
    O(RPC_CALL_ATTRIBUTES_V3_W, ClientPID); O(RPC_CALL_ATTRIBUTES_V3_W, CallStatus); O(RPC_CALL_ATTRIBUTES_V3_W, CallType);
    O(RPC_CALL_ATTRIBUTES_V3_W, CallLocalAddress); O(RPC_CALL_ATTRIBUTES_V3_W, OpNum);
    O(RPC_CALL_ATTRIBUTES_V3_W, InterfaceUuid); O(RPC_CALL_ATTRIBUTES_V3_W, ClientIdentifierBufferLength);
    O(RPC_CALL_ATTRIBUTES_V3_W, ClientIdentifier);
    O(RPC_CALL_ATTRIBUTES_V3_A, InterfaceUuid); O(RPC_CALL_ATTRIBUTES_V3_A, ClientIdentifier);
}

static void query_w( const char *tag, ULONG version, ULONG flags, ULONG clen, ULONG slen )
{
    RPC_CALL_ATTRIBUTES_V3_W a;
    WCHAR cbuf[256], sbuf[256];
    unsigned char idbuf[64];
    RPC_STATUS st;
    memset( &a, 0xcc, sizeof(a) );
    memset( cbuf, 0xcc, sizeof(cbuf) );
    memset( sbuf, 0xcc, sizeof(sbuf) );
    a.Version = version;
    a.Flags = flags;
    a.ClientPrincipalName = (unsigned short *)cbuf; a.ClientPrincipalNameBufferLength = clen;
    a.ServerPrincipalName = (unsigned short *)sbuf; a.ServerPrincipalNameBufferLength = slen;
    a.ClientIdentifier = idbuf; a.ClientIdentifierBufferLength = sizeof(idbuf);
    a.CallLocalAddress = NULL;
    st = RpcServerInqCallAttributesW( NULL, &a );
    printf( "ROW W %s: version %lu status %ld flags 0x%lx level %lu svc %lu null %d srvlen %lu clilen %lu", tag, version,
            (long)st, a.Flags, a.AuthenticationLevel, a.AuthenticationService, a.NullSession,
            a.ServerPrincipalNameBufferLength, a.ClientPrincipalNameBufferLength );
    if (version >= 2)
        printf( " kernel %d protseq %lu local %d pid %Iu callstatus %lu calltype %d opnum %u", a.KernelModeCaller,
                a.ProtocolSequence, a.IsClientLocal, (ULONG_PTR)a.ClientPID, a.CallStatus, a.CallType, a.OpNum );
    if (version >= 3) printf( " idlen %lu", a.ClientIdentifierBufferLength );
    printf( "\n" );
    if (flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME)
        printf( "ROW W %s: client name [%.*ls] wcslen %u first 0x%04x\n", tag, 128, cbuf[0] == 0xcccc ? L"(untouched)" : cbuf,
                cbuf[0] == 0xcccc ? 0 : (unsigned)wcsnlen( cbuf, 256 ), cbuf[0] );
    if (flags & RPC_QUERY_SERVER_PRINCIPAL_NAME)
        printf( "ROW W %s: server name first 0x%04x [%.*ls]\n", tag, sbuf[0], 128,
                sbuf[0] == 0xcccc ? L"(untouched)" : sbuf );
}

static void query_a( const char *tag, ULONG version, ULONG flags, ULONG clen )
{
    RPC_CALL_ATTRIBUTES_V3_A a;
    char cbuf[256], sbuf[256];
    RPC_STATUS st;
    memset( &a, 0, sizeof(a) );
    memset( cbuf, 0xcc, sizeof(cbuf) );
    a.Version = version;
    a.Flags = flags;
    a.ClientPrincipalName = (unsigned char *)cbuf; a.ClientPrincipalNameBufferLength = clen;
    a.ServerPrincipalName = (unsigned char *)sbuf; a.ServerPrincipalNameBufferLength = 256;
    st = RpcServerInqCallAttributesA( NULL, &a );
    printf( "ROW A %s: version %lu status %ld level %lu svc %lu srvlen %lu clilen %lu", tag, version, (long)st,
            a.AuthenticationLevel, a.AuthenticationService, a.ServerPrincipalNameBufferLength,
            a.ClientPrincipalNameBufferLength );
    if (version >= 2) printf( " protseq %lu opnum %u local %d", a.ProtocolSequence, a.OpNum, a.IsClientLocal );
    printf( "\n" );
    if (flags & RPC_QUERY_CLIENT_PRINCIPAL_NAME)
        printf( "ROW A %s: client name [%.*s] strlen %u\n", tag, 128, (unsigned char)cbuf[0] == 0xcc ? "(untouched)" : cbuf,
                (unsigned char)cbuf[0] == 0xcc ? 0 : (unsigned)strnlen( cbuf, 256 ) );
}

/* RpcServerInqBindingHandle with a NULL output pointer: its status, or the exception it raises */
static void inq_binding_null( const char *where )
{
    RPC_STATUS st = 0;
    DWORD code = 0;

    __try { st = RpcServerInqBindingHandle( NULL ); }
    __except (EXCEPTION_EXECUTE_HANDLER) { code = GetExceptionCode(); }
    if (code) printf( "ROW RpcServerInqBindingHandle(NULL) %s: exception 0x%08lx\n", where, code );
    else printf( "ROW RpcServerInqBindingHandle(NULL) %s: %ld\n", where, (long)st );
}

static void inside( long mode, const char *which )
{
    RPC_CALL_ATTRIBUTES_V2_W v2;
    RPC_BINDING_HANDLE h = NULL;
    RPC_STATUS st;

    printf( "ROW --- %s mode %ld\n", which, mode );
    query_w( "v2 none", 2, 0, 256, 256 );
    query_w( "v1 client name", 1, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 256, 256 );
    query_w( "v2 client name", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 256, 256 );
    query_w( "v2 client name len 0", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 0, 256 );
    query_w( "v2 client name len 2", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 2, 256 );
    query_w( "v2 client name len 34", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 34, 256 );
    query_w( "v2 client name len 35", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 35, 256 );
    query_w( "v2 client name len 36", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 36, 256 );
    query_w( "v2 client name len 18", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 18, 256 );
    query_w( "v2 server name", 2, RPC_QUERY_SERVER_PRINCIPAL_NAME, 256, 256 );
    query_w( "v2 server name len 2", 2, RPC_QUERY_SERVER_PRINCIPAL_NAME, 256, 2 );
    query_w( "v2 both names", 2, RPC_QUERY_SERVER_PRINCIPAL_NAME | RPC_QUERY_CLIENT_PRINCIPAL_NAME, 256, 256 );
    query_w( "v2 pid+local", 2, RPC_QUERY_CLIENT_PID | RPC_QUERY_IS_CLIENT_LOCAL, 256, 256 );
    query_w( "v1 pid flag", 1, RPC_QUERY_CLIENT_PID, 256, 256 );
    query_w( "v1 local flag", 1, RPC_QUERY_IS_CLIENT_LOCAL, 256, 256 );
    query_w( "v3 client id", 3, RPC_QUERY_CLIENT_ID, 256, 256 );
    query_w( "v2 client id flag", 2, RPC_QUERY_CLIENT_ID, 256, 256 );
    query_w( "v2 unknown flag 0x100", 2, 0x100, 256, 256 );
    query_w( "v2 unknown flag 0x1", 2, 0x1, 256, 256 );
    query_w( "v2 local address no buffer", 2, RPC_QUERY_CALL_LOCAL_ADDRESS, 256, 256 );
    query_a( "v2 none", 2, 0, 256 );
    query_a( "v2 client name", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 256 );
    query_a( "v2 client name len 2", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 2 );
    query_a( "v2 client name len 18", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 18 );
    query_a( "v2 client name len 17", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, 17 );
    query_a( "invalid version 4", 4, 0, 256 );

    /* the call's own binding handle, explicitly */
    st = RpcServerInqBindingHandle( &h );
    printf( "ROW RpcServerInqBindingHandle %ld\n", (long)st );
    memset( &v2, 0, sizeof(v2) ); v2.Version = 2;
    st = RpcServerInqCallAttributesW( h, &v2 );
    printf( "ROW explicit binding: status %ld protseq %lu opnum %u\n", (long)st, v2.ProtocolSequence, v2.OpNum );
    inq_binding_null( "in a call" );
}

void sv_Ping( long mode ) { inside( mode, "Ping" ); }
void sv_Ping2( long mode )
{
    RPC_CALL_ATTRIBUTES_V3_W v3;
    RPC_STATUS st;
    int i;
    for (i = 2; i <= 3; i++)
    {
        memset( &v3, 0xcc, sizeof(v3) ); v3.Version = i; v3.Flags = 0;
        st = RpcServerInqCallAttributesW( NULL, &v3 );
        printf( "ROW --- Ping2 mode %ld v%d: status %ld opnum %u calltype %d callstatus %lu protseq %lu kernel %d iface %08lx-%04x idlen %lu localaddr %p\n",
                mode, i, (long)st, v3.OpNum, v3.CallType, v3.CallStatus, v3.ProtocolSequence, v3.KernelModeCaller,
                v3.InterfaceUuid.Data1, v3.InterfaceUuid.Data2, v3.ClientIdentifierBufferLength, v3.CallLocalAddress );
    }
}

static RPC_STATUS CALLBACK nosec( RPC_IF_HANDLE i, void *c ) { return RPC_S_OK; }

int wmain( int argc, WCHAR **argv )
{
    RPC_WSTR endpoint = (RPC_WSTR)L"wexprobe-callattrs2";
    RPC_CALL_ATTRIBUTES_V3_W a;
    RPC_BINDING_HANDLE client = NULL;
    RPC_WSTR str;
    RPC_STATUS st;
    int mode;

    printf( "ROW pointer size %u\n", (unsigned)sizeof(void *) );
    layout();
    st = RpcServerUseProtseqEpW( (RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, endpoint, NULL );
    printf( "ROW UseProtseqEp %ld\n", (long)st );
    st = RpcServerRegisterIf2( sv_wexattr_v1_0_s_ifspec, NULL, NULL, RPC_IF_ALLOW_LOCAL_ONLY, RPC_C_LISTEN_MAX_CALLS_DEFAULT,
                               (unsigned)-1, nosec );
    printf( "ROW RegisterIf2 %ld\n", (long)st );
    if (argc > 1)
    {
        st = RpcServerRegisterAuthInfoW( (RPC_WSTR)argv[1], RPC_C_AUTHN_WINNT, NULL, NULL );
        printf( "ROW RegisterAuthInfo principal [%ls] %ld\n", argv[1], (long)st );
    }
    st = RpcServerListen( 1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE );
    printf( "ROW Listen %ld\n", (long)st );

    memset( &a, 0, sizeof(a) ); a.Version = 4;
    printf( "ROW outside a call, version 4: %ld\n", (long)RpcServerInqCallAttributesW( NULL, &a ) );
    memset( &a, 0, sizeof(a) ); a.Version = 0;
    printf( "ROW outside a call, version 0: %ld\n", (long)RpcServerInqCallAttributesW( NULL, &a ) );
    memset( &a, 0, sizeof(a) ); a.Version = 1;
    printf( "ROW outside a call, version 1: %ld\n", (long)RpcServerInqCallAttributesW( NULL, &a ) );
    memset( &a, 0, sizeof(a) ); a.Version = 2;
    printf( "ROW outside a call, version 2 (A): %ld\n", (long)RpcServerInqCallAttributesA( NULL, &a ) );
    RpcStringBindingComposeW( NULL, (RPC_WSTR)L"ncalrpc", NULL, endpoint, NULL, &str );
    RpcBindingFromStringBindingW( str, &client );
    RpcStringFreeW( &str );
    memset( &a, 0, sizeof(a) ); a.Version = 2;
    printf( "ROW client binding outside a call: %ld\n", (long)RpcServerInqCallAttributesW( client, &a ) );
    RpcBindingFree( &client );
    client = (RPC_BINDING_HANDLE)(ULONG_PTR)0xdeadbeef;
    printf( "ROW RpcServerInqBindingHandle outside a call: %ld handle %s\n", (long)RpcServerInqBindingHandle( &client ),
            client == (RPC_BINDING_HANDLE)(ULONG_PTR)0xdeadbeef ? "untouched" : (client ? "other" : "NULL") );
    client = NULL;
    inq_binding_null( "outside a call" );

    for (mode = 0; mode < 2; mode++)
    {
        RpcStringBindingComposeW( NULL, (RPC_WSTR)L"ncalrpc", NULL, endpoint, NULL, &str );
        RpcBindingFromStringBindingW( str, &wexattr_binding );
        RpcStringFreeW( &str );
        if (mode == 1)
            printf( "ROW client SetAuthInfo %ld\n", (long)RpcBindingSetAuthInfoW( wexattr_binding, NULL,
                    RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_AUTHN_WINNT, NULL, 0 ) );
        RpcTryExcept { Ping( mode ); Ping2( mode ); }
        RpcExcept(1) { printf( "ROW call raised %lu\n", RpcExceptionCode() ); }
        RpcEndExcept
        RpcBindingFree( &wexattr_binding );
    }
    RpcMgmtStopServerListening( NULL );
    RpcServerUnregisterIf( NULL, NULL, FALSE );
    return 0;
}
