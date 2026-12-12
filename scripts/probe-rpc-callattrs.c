/*
 * probe-rpc-callattrs.c: what does RpcServerInqCallAttributesW return inside a server call? In-process server and
 * client over ncalrpc. Build with probe-rpc-callattrs.idl through midl (see scripts/probe-rpc-callattrs.cmd).
 * Run on the Windows host and on a Wine guest; compare the rows. Copyright (C) the WineExplorer authors.
 * License: GPL-2.0-or-later.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <rpc.h>
#include <stdio.h>
#include <stdlib.h>
#include "probe-rpc-callattrs_h.h"

handle_t wexattr_binding;

void __RPC_FAR *__RPC_USER midl_user_allocate( size_t n ) { return malloc( n ); }
void __RPC_USER midl_user_free( void __RPC_FAR *p ) { free( p ); }

static void show( const char *tag, RPC_STATUS st, RPC_CALL_ATTRIBUTES_V3_W *a, ULONG version )
{
    printf( "ROW %s: version %lu status %ld", tag, version, (long)st );
    if (st == RPC_S_OK || st == ERROR_MORE_DATA)
    {
        printf( " flags 0x%lx authlevel %lu authsvc %lu nullsession %d", a->Flags, a->AuthenticationLevel,
                a->AuthenticationService, a->NullSession );
        printf( " srvlen %lu clilen %lu", a->ServerPrincipalNameBufferLength, a->ClientPrincipalNameBufferLength );
        if (version >= 2)
            printf( " kernel %d protseq %lu local %d pid %lu callstatus %lu calltype %lu opnum %lu",
                    a->KernelModeCaller, a->ProtocolSequence, a->IsClientLocal, (ULONG)(ULONG_PTR)a->ClientPID,
                    a->CallStatus, a->CallType, a->OpNum );
        if (version >= 2) printf( " iface %08lx", a->InterfaceUuid.Data1 );
    }
    printf( "\n" );
}

static void do_query( const char *tag, ULONG version, ULONG flags, WCHAR *cbuf, ULONG clen, WCHAR *sbuf, ULONG slen )
{
    RPC_CALL_ATTRIBUTES_V3_W a;
    RPC_STATUS st;
    memset( &a, 0, sizeof(a) );
    a.Version = version;
    a.Flags = flags;
    a.ClientPrincipalName = (unsigned short *)cbuf; a.ClientPrincipalNameBufferLength = clen;
    a.ServerPrincipalName = (unsigned short *)sbuf; a.ServerPrincipalNameBufferLength = slen;
    st = RpcServerInqCallAttributesW( NULL, &a );
    show( tag, st, &a, version );
}

void sv_Ping( long mode )
{
    WCHAR cbuf[256], sbuf[256];
    printf( "ROW --- inside call, mode %ld\n", mode );
    do_query( "v1 no flags", 1, 0, cbuf, 256, sbuf, 256 );
    do_query( "v2 no flags", 2, 0, cbuf, 256, sbuf, 256 );
    do_query( "v3 no flags", 3, 0, cbuf, 256, sbuf, 256 );
    do_query( "v2 client pid", 2, RPC_QUERY_CLIENT_PID, cbuf, 256, sbuf, 256 );
    do_query( "v2 is client local", 2, RPC_QUERY_IS_CLIENT_LOCAL, cbuf, 256, sbuf, 256 );
    do_query( "v2 call local address", 2, RPC_QUERY_CALL_LOCAL_ADDRESS, cbuf, 256, sbuf, 256 );
    do_query( "v2 no auth required", 2, RPC_QUERY_NO_AUTH_REQUIRED, cbuf, 256, sbuf, 256 );
    do_query( "v2 client principal", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, cbuf, 256, sbuf, 256 );
    do_query( "v2 server principal", 2, RPC_QUERY_SERVER_PRINCIPAL_NAME, cbuf, 256, sbuf, 256 );
    do_query( "v2 client principal tiny buffer", 2, RPC_QUERY_CLIENT_PRINCIPAL_NAME, cbuf, 2, sbuf, 256 );
    do_query( "v2 all", 2, RPC_QUERY_SERVER_PRINCIPAL_NAME | RPC_QUERY_CLIENT_PRINCIPAL_NAME | RPC_QUERY_CALL_LOCAL_ADDRESS |
              RPC_QUERY_CLIENT_PID | RPC_QUERY_IS_CLIENT_LOCAL, cbuf, 256, sbuf, 256 );
    do_query( "invalid version 0", 0, 0, cbuf, 256, sbuf, 256 );
    do_query( "invalid version 4", 4, 0, cbuf, 256, sbuf, 256 );
    do_query( "invalid version 9", 9, 0, cbuf, 256, sbuf, 256 );
    printf( "ROW current pid %lu\n", GetCurrentProcessId() );
}

static RPC_STATUS CALLBACK nosec( RPC_IF_HANDLE i, void *c ) { return RPC_S_OK; }

int wmain( void )
{
    RPC_STATUS st;
    RPC_WSTR sbind = NULL, endpoint = (RPC_WSTR)L"wexprobe-callattrs";
    RPC_CALL_ATTRIBUTES_V3_W a;
    int mode;

    st = RpcServerUseProtseqEpW( (RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, endpoint, NULL );
    printf( "ROW UseProtseqEp %ld\n", (long)st );
    st = RpcServerRegisterIf2( sv_wexattr_v1_0_s_ifspec, NULL, NULL, RPC_IF_ALLOW_LOCAL_ONLY, RPC_C_LISTEN_MAX_CALLS_DEFAULT,
                               (unsigned)-1, nosec );
    printf( "ROW RegisterIf2 %ld\n", (long)st );
    RpcServerRegisterAuthInfoW( NULL, RPC_C_AUTHN_WINNT, NULL, NULL );
    st = RpcServerListen( 1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE );
    printf( "ROW Listen %ld\n", (long)st );

    memset( &a, 0, sizeof(a) ); a.Version = 2;
    st = RpcServerInqCallAttributesW( NULL, &a );
    printf( "ROW outside a call, NULL binding: status %ld\n", (long)st );

    for (mode = 0; mode < 2; mode++)
    {
        RPC_WSTR str;
        RpcStringBindingComposeW( NULL, (RPC_WSTR)L"ncalrpc", NULL, endpoint, NULL, &str );
        RpcBindingFromStringBindingW( str, &wexattr_binding );
        RpcStringFreeW( &str );
        if (mode == 1)
        {
            st = RpcBindingSetAuthInfoW( wexattr_binding, NULL, RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_AUTHN_WINNT, NULL, 0 );
            printf( "ROW client SetAuthInfo %ld\n", (long)st );
        }
        RpcTryExcept { Ping( mode ); }
        RpcExcept(1) { printf( "ROW call raised %lu\n", RpcExceptionCode() ); }
        RpcEndExcept
        RpcBindingFree( &wexattr_binding );
    }
    RpcMgmtStopServerListening( NULL );
    RpcServerUnregisterIf( NULL, NULL, FALSE );
    return 0;
}
