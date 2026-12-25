/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The app-service client end (windows.applicationmodel's AppServiceConnection over appservicebroker.exe,
 * APP_SERVICES.md phase 3) through the WinRT API, for Wine's x64 and x86 builds. One executable, two roles:
 *
 *   clienttest main FAMILY OUTDIR   the desktop caller: the broker is not running, the client end starts it; activates
 *                                   Host; prints PASS/FAIL lines
 *   clienttest host OUTDIR          activated as FAMILY!Host: provides com.wineexplorer.probe through the private
 *                                   WexAppServiceHost export (phase 4 moves this to BackgroundActivated)
 *   clienttest elevated FAMILY OUTDIR   started by main with its full token: it may open, not host or launch
 *   clienttest unasked OUTDIR       against a false broker (this program as system32\\appservicebroker.exe): a connection
 *                                   that comes to a program which hosts nothing is closed
 *
 * The host answers by the request's "op": echo (the message back), name (the provider's AppServiceName and the
 * caller's family), defer (a deferral, answered 300 ms later from another thread), silent (no answer), twice (two
 * SendResponseAsync calls, the second's result in OUTDIR\twice.txt), close (answers, then closes its end), hold
 * (answers after 1 s), park (answers after 6 s; E3's raw sender), mem (its working set now and the largest since the last mem, in MB), quit. A connection opened
 * as "Com.WineExplorer.Probe" (that casing) makes the host's callback sleep 300 ms before it subscribes (E4).
 * Its ServiceClosed events go to OUTDIR\host-closed.txt. Build: build-clienttest.sh (winegcc, Wine's headers).
 */

#include "initguid.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "objbase.h"
#include "roapi.h"
#include "shobjidl.h"
#include "psapi.h"
#include "sddl.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_ApplicationModel_AppService
#include "windows.applicationmodel.appservice.h"
#include "windows.applicationmodel.h"

#include "wine/appservice_host.h"
#include "wine/wex_pipe.h"
#include "wine/appservice_broker.h"

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#define SERVICE L"com.wineexplorer.probe"
#define E_ILLEGAL_METHOD_CALL_ ((HRESULT)0x8000000e)
#define RO_E_CLOSED_ ((HRESULT)0x80000013)
#define E_UNSUPPORTED_TYPE_ ((HRESULT)0x8007065e)

static int failures;
static WCHAR outdir[MAX_PATH];
static IPropertyValueStatics *statics;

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

static void write_file( const WCHAR *name, const char *text, BOOL append )
{
    WCHAR path[MAX_PATH], tmp[MAX_PATH];
    FILE *f;

    swprintf( path, MAX_PATH, L"%ls\\%ls", outdir, name );
    if (append)
    {
        if (!(f = _wfopen( path, L"ab" ))) return;
        fputs( text, f );
        fclose( f );
        return;
    }
    swprintf( tmp, MAX_PATH, L"%ls.tmp", path );
    if (!(f = _wfopen( tmp, L"wb" ))) return;
    fputs( text, f );
    fclose( f );
    MoveFileExW( tmp, path, MOVEFILE_REPLACE_EXISTING );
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

/* ---- WinRT helpers ---- */

static HSTRING hs( const WCHAR *str )
{
    HSTRING ret = NULL;
    WindowsCreateString( str, wcslen( str ), &ret );
    return ret;
}

static AsyncStatus wait_async( void *operation, DWORD timeout )
{
    AsyncStatus status = Started;
    DWORD start = GetTickCount();
    IAsyncInfo *info;

    if (FAILED(IUnknown_QueryInterface( (IUnknown *)operation, &IID_IAsyncInfo, (void **)&info ))) return Error;
    while (SUCCEEDED(IAsyncInfo_get_Status( info, &status )) && status == Started && GetTickCount() - start < timeout)
        Sleep( 10 );
    IAsyncInfo_Release( info );
    return status;
}

static IPropertySet *vs_new(void)
{
    HSTRING name = hs( L"Windows.Foundation.Collections.ValueSet" );
    IInspectable *inspectable = NULL;
    IPropertySet *set = NULL;

    if (SUCCEEDED(RoActivateInstance( name, &inspectable )))
    {
        IInspectable_QueryInterface( inspectable, &IID_IPropertySet, (void **)&set );
        IInspectable_Release( inspectable );
    }
    WindowsDeleteString( name );
    return set;
}

static void vs_put( IPropertySet *set, const WCHAR *key, IInspectable *value )
{
    IMap_HSTRING_IInspectable *map;
    HSTRING name = hs( key );
    boolean replaced;

    if (SUCCEEDED(IPropertySet_QueryInterface( set, &IID_IMap_HSTRING_IInspectable, (void **)&map )))
    {
        IMap_HSTRING_IInspectable_Insert( map, name, value, &replaced );
        IMap_HSTRING_IInspectable_Release( map );
    }
    WindowsDeleteString( name );
    if (value) IInspectable_Release( value );
}

static IInspectable *pv_string( const WCHAR *str )
{
    IInspectable *value = NULL;
    HSTRING s = hs( str );
    IPropertyValueStatics_CreateString( statics, s, &value );
    WindowsDeleteString( s );
    return value;
}

static IInspectable *pv_int( INT32 n )
{
    IInspectable *value = NULL;
    IPropertyValueStatics_CreateInt32( statics, n, &value );
    return value;
}

static IPropertyValue *vs_lookup( IPropertySet *set, const WCHAR *key )
{
    IMap_HSTRING_IInspectable *map;
    IInspectable *inspectable = NULL;
    IPropertyValue *value = NULL;
    HSTRING name = hs( key );

    if (set && SUCCEEDED(IPropertySet_QueryInterface( set, &IID_IMap_HSTRING_IInspectable, (void **)&map )))
    {
        if (SUCCEEDED(IMap_HSTRING_IInspectable_Lookup( map, name, &inspectable )) && inspectable)
        {
            IInspectable_QueryInterface( inspectable, &IID_IPropertyValue, (void **)&value );
            IInspectable_Release( inspectable );
        }
        IMap_HSTRING_IInspectable_Release( map );
    }
    WindowsDeleteString( name );
    return value;
}

static BOOL vs_string( IPropertySet *set, const WCHAR *key, WCHAR *buf, UINT32 size )
{
    IPropertyValue *value = vs_lookup( set, key );
    const WCHAR *raw;
    HSTRING str;
    UINT32 len;
    BOOL ok = FALSE;

    *buf = 0;
    if (!value) return FALSE;
    if (SUCCEEDED(IPropertyValue_GetString( value, &str )))
    {
        raw = WindowsGetStringRawBuffer( str, &len );
        if (len < size) { memcpy( buf, raw, len * sizeof(WCHAR) ); buf[len] = 0; ok = TRUE; }
        WindowsDeleteString( str );
    }
    IPropertyValue_Release( value );
    return ok;
}

static BOOL vs_int( IPropertySet *set, const WCHAR *key, INT32 *n )
{
    IPropertyValue *value = vs_lookup( set, key );
    BOOL ok;

    if (!value) return FALSE;
    ok = SUCCEEDED(IPropertyValue_GetInt32( value, n ));
    IPropertyValue_Release( value );
    return ok;
}

static UINT32 vs_size( IPropertySet *set )
{
    IMap_HSTRING_IInspectable *map;
    UINT32 size = ~0u;

    if (set && SUCCEEDED(IPropertySet_QueryInterface( set, &IID_IMap_HSTRING_IInspectable, (void **)&map )))
    {
        IMap_HSTRING_IInspectable_get_Size( map, &size );
        IMap_HSTRING_IInspectable_Release( map );
    }
    return size;
}

/* a message with one string "op" */
static IPropertySet *op_message( const WCHAR *op )
{
    IPropertySet *set = vs_new();
    vs_put( set, L"op", pv_string( op ) );
    return set;
}

/* ---- event handlers: one implementation for both TypedEventHandler instances ---- */

struct handler;
typedef void (*handler_proc)( struct handler *handler, IInspectable *sender, IInspectable *args );

struct handler_vtbl
{
    HRESULT (WINAPI *QueryInterface)( struct handler *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( struct handler * );
    ULONG (WINAPI *Release)( struct handler * );
    HRESULT (WINAPI *Invoke)( struct handler *, IInspectable *, IInspectable * );
};

struct handler
{
    const struct handler_vtbl *vtbl;
    LONG ref;
    const IID *iid;
    handler_proc proc;
    void *context;
    LONG calls;
    DWORD thread;
    AppServiceClosedStatus closed_status;
};

static HRESULT WINAPI handler_QueryInterface( struct handler *handler, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, handler->iid ))
    {
        *out = handler;
        InterlockedIncrement( &handler->ref );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI handler_AddRef( struct handler *handler )
{
    return InterlockedIncrement( &handler->ref );
}

static ULONG WINAPI handler_Release( struct handler *handler )
{
    ULONG ref = InterlockedDecrement( &handler->ref );
    if (!ref) free( handler );
    return ref;
}

static HRESULT WINAPI handler_Invoke( struct handler *handler, IInspectable *sender, IInspectable *args )
{
    handler->thread = GetCurrentThreadId();
    if (handler->proc) handler->proc( handler, sender, args );
    InterlockedIncrement( &handler->calls );
    return S_OK;
}

static const struct handler_vtbl handler_vtbl =
{
    handler_QueryInterface, handler_AddRef, handler_Release, handler_Invoke
};

static struct handler *handler_new( const IID *iid, handler_proc proc, void *context )
{
    struct handler *handler = calloc( 1, sizeof(*handler) );
    handler->vtbl = &handler_vtbl;
    handler->ref = 1;
    handler->iid = iid;
    handler->proc = proc;
    handler->context = context;
    return handler;
}

static void record_closed( struct handler *handler, IInspectable *sender, IInspectable *args )
{
    IAppServiceClosedEventArgs_get_Status( (IAppServiceClosedEventArgs *)args, &handler->closed_status );
}

static struct handler *add_closed( IAppServiceConnection *connection, handler_proc proc )
{
    struct handler *handler = handler_new( &IID_ITypedEventHandler_AppServiceConnection_AppServiceClosedEventArgs,
                                           proc ? proc : record_closed, NULL );
    EventRegistrationToken token;

    IAppServiceConnection_add_ServiceClosed( connection,
            (ITypedEventHandler_AppServiceConnection_AppServiceClosedEventArgs *)handler, &token );
    return handler;
}

/* ---- the host ---- */

static HANDLE quit_event;
static volatile LONG mem_max_mb;

static LONG working_set_mb(void)
{
    PROCESS_MEMORY_COUNTERS counters = { sizeof(counters) };

    if (!K32GetProcessMemoryInfo( GetCurrentProcess(), &counters, sizeof(counters) )) return -1;
    return (LONG)(counters.WorkingSetSize >> 20);
}

static DWORD WINAPI sampler_proc( void *arg )
{
    LONG mb, max;

    for (;;)
    {
        mb = working_set_mb();
        while ((max = mem_max_mb) < mb && InterlockedCompareExchange( &mem_max_mb, mb, max ) != max);
        Sleep( 10 );
    }
    return 0;
}

struct deferred
{
    IAppServiceRequest *request;
    IAppServiceDeferral *deferral;
};

static DWORD WINAPI deferred_proc( void *arg )
{
    struct deferred *work = arg;
    IAsyncOperation_AppServiceResponseStatus *operation = NULL;
    IPropertySet *reply = vs_new();

    Sleep( 300 );
    vs_put( reply, L"deferred", pv_int( 1 ) );
    if (SUCCEEDED(IAppServiceRequest_SendResponseAsync( work->request, reply, &operation )))
    {
        wait_async( operation, 10000 );
        IAsyncOperation_AppServiceResponseStatus_Release( operation );
    }
    IPropertySet_Release( reply );
    IAppServiceDeferral_Complete( work->deferral );
    IAppServiceDeferral_Release( work->deferral );
    IAppServiceRequest_Release( work->request );
    free( work );
    return 0;
}

static AppServiceResponseStatus respond( IAppServiceRequest *request, IPropertySet *reply, HRESULT *hr )
{
    IAsyncOperation_AppServiceResponseStatus *operation = NULL;
    AppServiceResponseStatus status = AppServiceResponseStatus_Unknown;

    *hr = IAppServiceRequest_SendResponseAsync( request, reply, &operation );
    if (FAILED(*hr)) return status;
    if (wait_async( operation, 30000 ) == Completed)
        IAsyncOperation_AppServiceResponseStatus_GetResults( operation, &status );
    IAsyncOperation_AppServiceResponseStatus_Release( operation );
    return status;
}

static void host_request( struct handler *handler, IInspectable *sender, IInspectable *args )
{
    IAppServiceRequestReceivedEventArgs *event = (IAppServiceRequestReceivedEventArgs *)args;
    IAppServiceConnection *connection = (IAppServiceConnection *)sender;
    IAppServiceRequest *request = NULL;
    IPropertySet *message = NULL, *reply;
    WCHAR op[32], name[300];
    const WCHAR *raw;
    HSTRING str;
    UINT32 len;
    char text[64];
    HRESULT hr;

    IAppServiceRequestReceivedEventArgs_get_Request( event, &request );
    IAppServiceRequest_get_Message( request, &message );
    vs_string( message, L"op", op, ARRAY_SIZE(op) );

    if (!wcscmp( op, L"name" ))
    {
        reply = vs_new();
        IAppServiceConnection_get_AppServiceName( connection, &str );
        raw = WindowsGetStringRawBuffer( str, &len );
        swprintf( name, ARRAY_SIZE(name), L"%.*ls", (int)len, raw );
        WindowsDeleteString( str );
        vs_put( reply, L"name", pv_string( name ) );
        vs_put( reply, L"family", pv_string( handler->context ? handler->context : L"" ) );
        respond( request, reply, &hr );
        IPropertySet_Release( reply );
    }
    else if (!wcscmp( op, L"pid" ))
    {
        reply = vs_new();
        vs_put( reply, L"pid", pv_int( GetCurrentProcessId() ) );
        respond( request, reply, &hr );
        IPropertySet_Release( reply );
    }
    else if (!wcscmp( op, L"defer" ))
    {
        struct deferred *work = calloc( 1, sizeof(*work) );
        IAppServiceRequestReceivedEventArgs_GetDeferral( event, &work->deferral );
        work->request = request;
        IAppServiceRequest_AddRef( request );
        CloseHandle( CreateThread( NULL, 0, deferred_proc, work, 0, NULL ) );
    }
    else if (!wcscmp( op, L"silent" ))
    {
    }
    else if (!wcscmp( op, L"hold" ))
    {
        Sleep( 1000 );
        reply = vs_new();
        vs_put( reply, L"held", pv_int( 1 ) );
        respond( request, reply, &hr );
        IPropertySet_Release( reply );
    }
    else if (!wcscmp( op, L"park" ))
    {
        /* E3's raw sender: longer than a 100 MB request takes to arrive, so requests pile up without backpressure */
        Sleep( 6000 );
        reply = vs_new();
        vs_put( reply, L"held", pv_int( 1 ) );
        respond( request, reply, &hr );
        IPropertySet_Release( reply );
    }
    else if (!wcscmp( op, L"mem" ))
    {
        LONG now = working_set_mb();

        reply = vs_new();
        vs_put( reply, L"cur", pv_int( now ) );
        vs_put( reply, L"max", pv_int( InterlockedExchange( &mem_max_mb, now ) ) );
        respond( request, reply, &hr );
        IPropertySet_Release( reply );
    }
    else if (!wcscmp( op, L"twice" ))
    {
        reply = vs_new();
        vs_put( reply, L"n", pv_int( 1 ) );
        respond( request, reply, &hr );
        respond( request, reply, &hr );
        sprintf( text, "0x%08lx", (unsigned long)hr );
        write_file( L"twice.txt", text, FALSE );
        IPropertySet_Release( reply );
    }
    else if (!wcscmp( op, L"close" ))
    {
        IClosable *closable;
        respond( request, message, &hr );
        if (SUCCEEDED(IAppServiceConnection_QueryInterface( connection, &IID_IClosable, (void **)&closable )))
        {
            IClosable_Close( closable );
            IClosable_Release( closable );
        }
    }
    else
    {
        /* echo, and quit */
        respond( request, message, &hr );
        if (!wcscmp( op, L"quit" )) SetEvent( quit_event );
    }
    if (message) IPropertySet_Release( message );
    IAppServiceRequest_Release( request );
}

static void host_closed( struct handler *handler, IInspectable *sender, IInspectable *args )
{
    AppServiceClosedStatus status = 99;
    char text[32];

    IAppServiceClosedEventArgs_get_Status( (IAppServiceClosedEventArgs *)args, &status );
    sprintf( text, "closed %d\n", (int)status );
    write_file( L"host-closed.txt", text, TRUE );
}

static void CALLBACK host_incoming( void *context, IInspectable *inspectable, HSTRING caller_family )
{
    IAppServiceConnection *connection;
    struct handler *requests;
    EventRegistrationToken token;
    const WCHAR *raw;
    WCHAR *family;
    UINT32 len;

    if (FAILED(IInspectable_QueryInterface( inspectable, &IID_IAppServiceConnection, (void **)&connection ))) return;
    /* E4: a callback that takes its time before it subscribes still gets every request */
    {
        HSTRING name = NULL;

        IAppServiceConnection_get_AppServiceName( connection, &name );
        raw = WindowsGetStringRawBuffer( name, &len );
        if (len == 22 && !memcmp( raw, L"Com.WineExplorer.Probe", 22 * sizeof(WCHAR) )) Sleep( 300 );
        WindowsDeleteString( name );
    }
    raw = WindowsGetStringRawBuffer( caller_family, &len );
    family = calloc( len + 1, sizeof(WCHAR) );
    memcpy( family, raw, len * sizeof(WCHAR) );
    requests = handler_new( &IID_ITypedEventHandler_AppServiceConnection_AppServiceRequestReceivedEventArgs,
                            host_request, family );
    IAppServiceConnection_add_RequestReceived( connection,
            (ITypedEventHandler_AppServiceConnection_AppServiceRequestReceivedEventArgs *)requests, &token );
    add_closed( connection, host_closed );
    /* the host keeps the connection for its lifetime (the reference is never released) */
}

/* FullTrustProcessLauncher.LaunchFullTrustProcessForCurrentAppAsync: the result of the operation */
static HRESULT launch_full_trust(void)
{
    HSTRING class = hs( L"Windows.ApplicationModel.FullTrustProcessLauncher" );
    __x_ABI_CWindows_CApplicationModel_CIFullTrustProcessLauncherStatics *launcher;
    IAsyncAction *action = NULL;
    IAsyncInfo *info;
    AsyncStatus status = Started;
    HRESULT hr;
    int i;

    hr = RoGetActivationFactory( class, &IID___x_ABI_CWindows_CApplicationModel_CIFullTrustProcessLauncherStatics, (void **)&launcher );
    WindowsDeleteString( class );
    if (FAILED(hr)) return hr;
    hr = __x_ABI_CWindows_CApplicationModel_CIFullTrustProcessLauncherStatics_LaunchFullTrustProcessForCurrentAppAsync( launcher, &action );
    __x_ABI_CWindows_CApplicationModel_CIFullTrustProcessLauncherStatics_Release( launcher );
    if (FAILED(hr)) return hr;
    IAsyncAction_QueryInterface( action, &IID_IAsyncInfo, (void **)&info );
    for (i = 0; i < 200 && status == Started; i++)
    {
        IAsyncInfo_get_Status( info, &status );
        if (status == Started) Sleep( 50 );
    }
    if (FAILED(IAsyncInfo_get_ErrorCode( info, &hr ))) hr = E_UNEXPECTED;
    IAsyncInfo_Release( info );
    IAsyncAction_Release( action );
    return status == Started ? HRESULT_FROM_WIN32( ERROR_TIMEOUT ) : hr;
}

static int run_host(void)
{
    PFN_WexAppServiceHost host;
    char text[64], image[MAX_PATH];
    HRESULT hr = E_FAIL;

    quit_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    mem_max_mb = working_set_mb();
    CloseHandle( CreateThread( NULL, 0, sampler_proc, NULL, 0, NULL ) );
    if ((host = (PFN_WexAppServiceHost)GetProcAddress( LoadLibraryW( L"windows.applicationmodel.dll" ),
                                                       "WexAppServiceHost" )))
        hr = host( host_incoming, NULL );
    /* the package's image, for the elevated role of the main test */
    if (GetModuleFileNameA( NULL, image, sizeof(image) ) < sizeof(image)) write_file( L"host-image.txt", image, FALSE );
    if (hr == E_ACCESSDENIED) sprintf( text, "hosted 0x%08lx launch 0x%08lx\n", (unsigned long)hr, (unsigned long)launch_full_trust() );
    else sprintf( text, "hosted 0x%08lx\n", (unsigned long)hr );
    write_file( L"host-ready.txt", text, FALSE );
    if (FAILED(hr)) return 1;
    WaitForSingleObject( quit_event, 300000 );
    Sleep( 500 );   /* the quit response goes out */
    return 0;
}

/* ---- the desktop caller ---- */

static IAppServiceConnection *connection_new( const WCHAR *family, const WCHAR *name )
{
    HSTRING class = hs( L"Windows.ApplicationModel.AppService.AppServiceConnection" ), str;
    IAppServiceConnection *connection = NULL;
    IInspectable *inspectable;

    if (SUCCEEDED(RoActivateInstance( class, &inspectable )))
    {
        IInspectable_QueryInterface( inspectable, &IID_IAppServiceConnection, (void **)&connection );
        IInspectable_Release( inspectable );
    }
    WindowsDeleteString( class );
    if (!connection) return NULL;
    if (family)
    {
        IAppServiceConnection_put_PackageFamilyName( connection, str = hs( family ) );
        WindowsDeleteString( str );
    }
    if (name)
    {
        IAppServiceConnection_put_AppServiceName( connection, str = hs( name ) );
        WindowsDeleteString( str );
    }
    return connection;
}

/* the call's HRESULT; *status is the completed operation's */
static HRESULT open_connection( IAppServiceConnection *connection, AppServiceConnectionStatus *status )
{
    IAsyncOperation_AppServiceConnectionStatus *operation = NULL;
    HRESULT hr;

    *status = 99;
    if (FAILED(hr = IAppServiceConnection_OpenAsync( connection, &operation ))) return hr;
    if (wait_async( operation, 60000 ) == Completed)
        IAsyncOperation_AppServiceConnectionStatus_GetResults( operation, status );
    IAsyncOperation_AppServiceConnectionStatus_Release( operation );
    return S_OK;
}

static HRESULT send_start( IAppServiceConnection *connection, IPropertySet *message,
                           IAsyncOperation_AppServiceResponse **operation )
{
    *operation = NULL;
    return IAppServiceConnection_SendMessageAsync( connection, message, operation );
}

static void send_finish( IAsyncOperation_AppServiceResponse *operation, DWORD timeout,
                         AppServiceResponseStatus *status, IPropertySet **reply )
{
    IAppServiceResponse *response = NULL;

    *status = 99;
    if (reply) *reply = NULL;
    if (wait_async( operation, timeout ) == Completed &&
        SUCCEEDED(IAsyncOperation_AppServiceResponse_GetResults( operation, &response )) && response)
    {
        IAppServiceResponse_get_Status( response, status );
        if (reply) IAppServiceResponse_get_Message( response, reply );
        IAppServiceResponse_Release( response );
    }
    IAsyncOperation_AppServiceResponse_Release( operation );
}

static HRESULT send_message( IAppServiceConnection *connection, IPropertySet *message, AppServiceResponseStatus *status,
                     IPropertySet **reply )
{
    IAsyncOperation_AppServiceResponse *operation;
    HRESULT hr;

    *status = 99;
    if (reply) *reply = NULL;
    if (FAILED(hr = send_start( connection, message, &operation ))) return hr;
    send_finish( operation, 300000, status, reply );
    return hr;
}

static void close_connection( IAppServiceConnection *connection )
{
    IClosable *closable;

    if (SUCCEEDED(IAppServiceConnection_QueryInterface( connection, &IID_IClosable, (void **)&closable )))
    {
        IClosable_Close( closable );
        IClosable_Release( closable );
    }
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
    printf( "activate %ls: 0x%08lx pid %lu\n", aumid, (unsigned long)hr, (unsigned long)pid );
    return SUCCEEDED(hr);
}

static void concurrent( IAppServiceConnection *connection )
{
    IAsyncOperation_AppServiceResponse *operations[4];
    AppServiceResponseStatus status;
    IPropertySet *message, *reply;
    int i, good = 0;
    INT32 n;

    for (i = 0; i < 4; i++)
    {
        message = op_message( L"echo" );
        vs_put( message, L"i", pv_int( 100 + i ) );
        if (FAILED(send_start( connection, message, &operations[i] ))) operations[i] = NULL;
        IPropertySet_Release( message );
    }
    for (i = 0; i < 4; i++)
    {
        if (!operations[i]) continue;
        send_finish( operations[i], 30000, &status, &reply );
        if (status == AppServiceResponseStatus_Success && vs_int( reply, L"i", &n ) && n == 100 + i) good++;
        if (reply) IPropertySet_Release( reply );
    }
    check( good == 4, "four concurrent requests: all answered, each with its own message (%d)", good );
}

static void large( IAppServiceConnection *connection )
{
    const UINT32 size = 8 * 1024 * 1024;
    AppServiceResponseStatus status;
    IPropertySet *message, *reply = NULL;
    IPropertyValue *value;
    IInspectable *array = NULL;
    BYTE *bytes = malloc( size ), *got = NULL;
    UINT32 i, len = 0;
    DWORD start;
    HRESULT hr;

    for (i = 0; i < size; i++) bytes[i] = (BYTE)(i * 7 + (i >> 13));
    IPropertyValueStatics_CreateUInt8Array( statics, size, bytes, &array );
    message = op_message( L"echo" );
    vs_put( message, L"bytes", array );
    start = GetTickCount();
    hr = send_message( connection, message, &status, &reply );
    if ((value = vs_lookup( reply, L"bytes" )))
    {
        IPropertyValue_GetUInt8Array( value, &len, &got );
        IPropertyValue_Release( value );
    }
    check( hr == S_OK && status == AppServiceResponseStatus_Success && len == size && got &&
           !memcmp( got, bytes, size ), "an 8 MB message round trips (hr 0x%08lx, status %d, %u bytes, %lu ms)",
           (unsigned long)hr, status, len, GetTickCount() - start );
    CoTaskMemFree( got );
    if (reply) IPropertySet_Release( reply );
    IPropertySet_Release( message );
    free( bytes );
}

static void too_large( IAppServiceConnection *connection )
{
    const UINT32 size = 128 * 1024 * 1024 + 1;
    AppServiceResponseStatus status;
    IInspectable *array = NULL;
    IPropertySet *message;
    BYTE *bytes = calloc( 1, size );
    HRESULT hr;

    if (!bytes) { check( FALSE, "too large: no memory for the message" ); return; }
    IPropertyValueStatics_CreateUInt8Array( statics, size, bytes, &array );
    free( bytes );
    if (!array) { check( FALSE, "too large: no memory for the array" ); return; }
    message = op_message( L"echo" );
    vs_put( message, L"bytes", array );
    hr = send_message( connection, message, &status, NULL );
    check( hr == S_OK && status == AppServiceResponseStatus_MessageSizeTooLarge,
           "a message over 128 MB: MessageSizeTooLarge (hr 0x%08lx, status %d)", (unsigned long)hr, status );
    IPropertySet_Release( message );
}

/* ---- E3: a raw sender that pipelines large requests to the provider (needs no memory for them itself) ---- */

#define RAW_CHUNK (APPSERVICE_PIPE_MESSAGE - sizeof(struct appservice_header))

struct raw
{
    HANDLE pipe, read_event, write_event, room;
    CRITICAL_SECTION write_cs, cs;
    UINT32 conn, open_status;
    BOOL opened, broken;
    UINT64 unacked;
    LONG answered, refused;
};

static BOOL raw_write( struct raw *raw, UINT16 kind, UINT32 conn, UINT32 req, UINT32 flags, UINT64 total,
                       const void *payload, UINT32 len )
{
    static BYTE buffer[APPSERVICE_PIPE_MESSAGE];
    struct appservice_header *hdr;
    DWORD done = 0, err;
    BYTE *buf;

    EnterCriticalSection( &raw->write_cs );
    buf = buffer;
    hdr = (struct appservice_header *)buf;
    memset( hdr, 0, sizeof(*hdr) );
    hdr->magic = APPSERVICE_MAGIC;
    hdr->version = APPSERVICE_VERSION;
    hdr->kind = kind;
    hdr->size = sizeof(*hdr) + len;
    hdr->connection = conn;
    hdr->request_id = req;
    hdr->flags = flags;
    hdr->total = total;
    if (len) memcpy( buf + sizeof(*hdr), payload, len );
    err = wex_pipe_io( raw->pipe, TRUE, buf, hdr->size, &done, raw->write_event, 30000 );
    LeaveCriticalSection( &raw->write_cs );
    return !err && done == sizeof(*hdr) + len;
}

static DWORD WINAPI raw_reader( void *arg )
{
    struct raw *raw = arg;
    BYTE *buffer = malloc( APPSERVICE_PIPE_MESSAGE );
    const struct appservice_header *hdr = (const struct appservice_header *)buffer;
    DWORD size;

    while (!wex_pipe_io( raw->pipe, FALSE, buffer, APPSERVICE_PIPE_MESSAGE, &size, raw->read_event, INFINITE ))
    {
        if (size < sizeof(*hdr)) break;
        EnterCriticalSection( &raw->cs );
        switch (hdr->kind)
        {
        case APPSERVICE_OPENED:
            raw->conn = hdr->connection;
            raw->open_status = hdr->status;
            raw->opened = TRUE;
            break;
        case APPSERVICE_ACK:
            raw->unacked = hdr->total > raw->unacked ? 0 : raw->unacked - hdr->total;
            break;
        case APPSERVICE_DATA:
            if (hdr->flags & APPSERVICE_FLAG_LAST)
            {
                if (hdr->status) raw->refused++;
                else raw->answered++;
            }
            break;
        case APPSERVICE_CLOSED:
            raw->broken = TRUE;
            break;
        }
        LeaveCriticalSection( &raw->cs );
        if (hdr->kind == APPSERVICE_DATA)
            raw_write( raw, APPSERVICE_ACK, hdr->connection, 0, 0, size - sizeof(*hdr), NULL, 0 );
        SetEvent( raw->room );
    }
    EnterCriticalSection( &raw->cs );
    raw->broken = TRUE;
    LeaveCriticalSection( &raw->cs );
    SetEvent( raw->room );
    free( buffer );
    return 0;
}

static BOOL raw_pipe_name( WCHAR *name, size_t size )
{
    char buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    DWORD len, session = 0;
    WCHAR *sid;
    HANDLE token;
    BOOL ok;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    ok = GetTokenInformation( token, TokenUser, buffer, sizeof(buffer), &len );
    CloseHandle( token );
    if (!ok || !ConvertSidToStringSidW( user->User.Sid, &sid )) return FALSE;
    ProcessIdToSessionId( GetCurrentProcessId(), &session );
    swprintf( name, size, L"%ls%ls-%lu", APPSERVICE_PIPE_PREFIX, sid, session );
    LocalFree( sid );
    return TRUE;
}

/* count requests of an "op":"park" set with a UInt8Array of size bytes, one after another on one connection */
static void raw_flood( const WCHAR *family, unsigned int count, UINT32 size, LONG *answered, DWORD *elapsed )
{
    static BYTE chunk[RAW_CHUNK];
    struct raw raw = { 0 };
    WCHAR name[256], open[APPSERVICE_FAMILY_MAX + APPSERVICE_NAME_MAX];
    UINT32 family_len = wcslen( family ), service_len = wcslen( SERVICE ), prefix, n, flags;
    UINT64 total, sent;
    unsigned int i;
    BOOL ok = TRUE;
    BYTE *p;
    DWORD start = GetTickCount();

    *answered = 0;
    *elapsed = 0;
    if (!raw_pipe_name( name, ARRAY_SIZE(name) ) ||
        (raw.pipe = wex_pipe_connect( name, 5000 )) == INVALID_HANDLE_VALUE)
        return;
    raw.read_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    raw.write_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    raw.room = CreateEventW( NULL, FALSE, FALSE, NULL );
    InitializeCriticalSection( &raw.write_cs );
    InitializeCriticalSection( &raw.cs );
    CloseHandle( CreateThread( NULL, 0, raw_reader, &raw, 0, NULL ) );
    memcpy( open, family, family_len * sizeof(WCHAR) );
    memcpy( open + family_len, SERVICE, service_len * sizeof(WCHAR) );
    raw_write( &raw, APPSERVICE_OPEN, 0, 1, 0, family_len * sizeof(WCHAR), open,
               (family_len + service_len) * sizeof(WCHAR) );
    while (!raw.opened && !raw.broken && GetTickCount() - start < 30000) WaitForSingleObject( raw.room, 1000 );
    if (!raw.opened || raw.open_status) goto done;

    /* the message: a set of two entries, "op" = "park" and "b" = the bytes (zero) */
    p = chunk;
    *(UINT16 *)p = 0xffff; p += 2;   /* a set */
    *(UINT32 *)p = 2; p += 4;
    *(UINT32 *)p = 2; p += 4; memcpy( p, L"op", 4 ); p += 4;
    *(UINT16 *)p = PropertyType_String; p += 2;
    *(UINT32 *)p = 4; p += 4; memcpy( p, L"park", 8 ); p += 8;
    *(UINT32 *)p = 1; p += 4; memcpy( p, L"b", 2 ); p += 2;
    *(UINT16 *)p = PropertyType_UInt8Array; p += 2;
    *(UINT32 *)p = size; p += 4;
    prefix = p - chunk;
    memset( p, 0, sizeof(chunk) - prefix );
    total = prefix + (UINT64)size;

    for (i = 0; ok && i < count; i++)
    {
        for (sent = 0; ok && sent < total; sent += n)
        {
            n = total - sent > RAW_CHUNK ? RAW_CHUNK : total - sent;
            flags = (!sent ? APPSERVICE_FLAG_FIRST : 0) | (sent + n == total ? APPSERVICE_FLAG_LAST : 0);
            for (;;)
            {
                EnterCriticalSection( &raw.cs );
                if (raw.broken) ok = FALSE;
                else if (raw.unacked + n <= APPSERVICE_WINDOW) { raw.unacked += n; LeaveCriticalSection( &raw.cs ); break; }
                LeaveCriticalSection( &raw.cs );
                if (!ok || GetTickCount() - start > 400000) { ok = FALSE; break; }
                WaitForSingleObject( raw.room, 1000 );
            }
            if (!ok) break;
            /* the first chunk carries the prefix; any bytes do for the array's */
            ok = raw_write( &raw, APPSERVICE_DATA, raw.conn, 100 + i, flags, sent ? 0 : total, chunk, n );
        }
    }
    while (ok && raw.answered + raw.refused < (LONG)count && !raw.broken && GetTickCount() - start < 400000)
        WaitForSingleObject( raw.room, 1000 );
    *elapsed = GetTickCount() - start;
    *answered = raw.answered;
    raw_write( &raw, APPSERVICE_CLOSE, raw.conn, 0, 0, 0, NULL, 0 );
done:
    CancelIoEx( raw.pipe, NULL );
    CloseHandle( raw.pipe );
    Sleep( 200 );
}

static BOOL host_memory( IAppServiceConnection *connection, INT32 *cur, INT32 *max )
{
    AppServiceResponseStatus status;
    IPropertySet *message = op_message( L"mem" ), *reply = NULL;
    BOOL ok;

    send_message( connection, message, &status, &reply );
    ok = status == AppServiceResponseStatus_Success && vs_int( reply, L"cur", cur ) && vs_int( reply, L"max", max );
    if (reply) IPropertySet_Release( reply );
    IPropertySet_Release( message );
    return ok;
}

static BOOL host_pid( IAppServiceConnection *connection, INT32 *pid )
{
    AppServiceResponseStatus status;
    IPropertySet *message = op_message( L"pid" ), *reply = NULL;
    BOOL ok;

    send_message( connection, message, &status, &reply );
    ok = status == AppServiceResponseStatus_Success && vs_int( reply, L"pid", pid );
    if (reply) IPropertySet_Release( reply );
    IPropertySet_Release( message );
    return ok;
}

/* End the process that serves the broker's pipe and keep the pipe's name (*squat, a pipe of this process) until the
 * caller closes it: nobody can start a broker meanwhile (a new one cannot create the first instance and exits; a
 * client finds a server that is not the broker and refuses it). */
static BOOL kill_broker( HANDLE *squat )
{
    WCHAR name[256];
    ULONG pid = 0;
    HANDLE pipe, process = NULL;
    BOOL ok = FALSE;

    *squat = INVALID_HANDLE_VALUE;
    if (!raw_pipe_name( name, ARRAY_SIZE(name) )) return FALSE;
    if ((pipe = wex_pipe_connect( name, 2000 )) == INVALID_HANDLE_VALUE) return FALSE;
    if (wex_pipe_server_is( pipe, APPSERVICE_BROKER_IMAGE ) && GetNamedPipeServerProcessId( pipe, &pid ))
        process = OpenProcess( PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid );
    CloseHandle( pipe );
    if (!process) return FALSE;
    ok = TerminateProcess( process, 1 ) && !WaitForSingleObject( process, 10000 );
    CloseHandle( process );
    if (ok)
        *squat = CreateNamedPipeW( name, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                   PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE, 1, 4096, 4096, 0, NULL );
    return ok && *squat != INVALID_HANDLE_VALUE;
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

/* the role's exit code, or -1 when it could not be started */
static int start_elevated( const WCHAR *family )
{
    WCHAR path[MAX_PATH], cmdline[3 * MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    TOKEN_LINKED_TOKEN linked = { 0 };
    PROCESS_INFORMATION pi;
    DWORD code = (DWORD)-1, len;
    HANDLE token;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return -1;
    if (!GetTokenInformation( token, TokenLinkedToken, &linked, sizeof(linked), &len ))
        printf( "INFO no linked token, error %lu\n", GetLastError() );
    CloseHandle( token );
    if (!linked.LinkedToken) return -1;
    GetModuleFileNameW( NULL, path, MAX_PATH );
    swprintf( cmdline, ARRAY_SIZE(cmdline), L"\"%ls\" elevated %ls \"%ls\"", path, family, outdir );
    if (CreateProcessAsUserW( linked.LinkedToken, path, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        if (WaitForSingleObject( pi.hProcess, 120000 ) || !GetExitCodeProcess( pi.hProcess, &code )) code = (DWORD)-1;
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
    }
    else printf( "INFO cannot start the elevated role, error %lu\n", GetLastError() );
    CloseHandle( linked.LinkedToken );
    return (int)code;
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

static int run_elevated( const WCHAR *family )
{
    AppServiceConnectionStatus status;
    IAppServiceConnection *connection;
    WCHAR args[MAX_PATH + 16];
    char line[200];
    HRESULT hr;

    if (!is_elevated()) return 10;
    connection = connection_new( L"WineExplorer.Missing_0000000000000", SERVICE );
    hr = open_connection( connection, &status );
    IAppServiceConnection_Release( connection );
    sprintf( line, "open 0x%08lx %d\n", (unsigned long)hr, status );
    write_file( L"elevated.txt", line, FALSE );
    swprintf( args, ARRAY_SIZE(args), L"host \"%ls\"", outdir );
    return start_elevated_host( family, args ) ? 0 : 12;
}

static void elevated_programs( const WCHAR *family )
{
    WCHAR path[MAX_PATH];
    char *text;
    int code;

    swprintf( path, ARRAY_SIZE(path), L"%ls\\host-ready.txt", outdir );
    DeleteFileW( path );
    code = start_elevated( family );
    check( !code, "the elevated role ran (%d)", code );
    text = read_file( L"elevated.txt", 1000 );
    check( text && !strcmp( text, "open 0x00000000 1\n" ), "an elevated caller may ask for a service: %s", text ? text : "(nothing)" );
    free( text );
    text = read_file( L"host-ready.txt", 20000 );
    check( text && !strcmp( text, "hosted 0x80070005 launch 0x80070005\n" ), "an elevated application does not host or launch: %s", text ? text : "(nothing)" );
    free( text );
}

static int run_main( const WCHAR *family )
{
    AppServiceConnectionStatus open_status;
    AppServiceResponseStatus status;
    IAppServiceConnection *c1, *c2, *c3;
    struct handler *closed1, *closed2;
    IPropertySet *message, *reply;
    PFN_WexAppServiceHost host;
    WCHAR args[MAX_PATH + 16], text[300];
    DWORD start, elapsed;
    char *file;
    INT32 n;
    HRESULT hr;

    /* before anything: no names, a send before the open (measured: 0x8000000E for both) */
    c1 = connection_new( NULL, NULL );
    check( c1 != NULL, "an AppServiceConnection activates" );
    if (!c1) return 1;
    hr = open_connection( c1, &open_status );
    check( hr == E_ILLEGAL_METHOD_CALL_, "OpenAsync with no family or name: 0x%08lx", (unsigned long)hr );
    IAppServiceConnection_Release( c1 );
    c1 = connection_new( family, L"" );
    hr = open_connection( c1, &open_status );
    check( hr == E_ILLEGAL_METHOD_CALL_, "OpenAsync with an empty name: 0x%08lx", (unsigned long)hr );
    IAppServiceConnection_Release( c1 );
    c1 = connection_new( family, SERVICE );
    message = op_message( L"echo" );
    hr = send_message( c1, message, &status, NULL );
    check( hr == E_ILLEGAL_METHOD_CALL_, "SendMessageAsync before the open: 0x%08lx", (unsigned long)hr );
    IPropertySet_Release( message );
    IAppServiceConnection_Release( c1 );

    /* the unpackaged caller's HOST through the export is refused: the broker decides, the export grants nothing.
     * Nothing runs the broker yet: this desktop caller's ordinary token lets the client end start it. */
    host = (PFN_WexAppServiceHost)GetProcAddress( GetModuleHandleW( L"windows.applicationmodel.dll" ),
                                                  "WexAppServiceHost" );
    check( host != NULL, "the private export is there" );
    if (host)
    {
        hr = host( host_incoming, NULL );
        check( hr == E_ACCESSDENIED, "HOST of an unpackaged caller through WexAppServiceHost: 0x%08lx",
               (unsigned long)hr );
    }

    /* statuses (the broker the client started answers) */
    c1 = connection_new( L"WineExplorer.Missing_0000000000000", SERVICE );
    open_connection( c1, &open_status );
    check( open_status == AppServiceConnectionStatus_AppNotInstalled, "unknown family: AppNotInstalled (%d)",
           open_status );
    IAppServiceConnection_Release( c1 );
    c1 = connection_new( family, L"com.wineexplorer.none" );
    open_connection( c1, &open_status );
    check( open_status == AppServiceConnectionStatus_AppServiceUnavailable,
           "unknown service: AppServiceUnavailable (%d)", open_status );
    IAppServiceConnection_Release( c1 );

    /* the provider */
    swprintf( args, ARRAY_SIZE(args), L"host \"%ls\"", outdir );
    check( activate( family, L"Host", args ), "Host activated" );
    file = read_file( L"host-ready.txt", 20000 );
    check( file && !strcmp( file, "hosted 0x00000000\n" ), "Host hosts through the export: %s",
           file ? file : "(nothing)" );
    free( file );

    /* open, with the caller's casing of the name */
    c1 = connection_new( family, L"COM.WineExplorer.Probe" );
    hr = open_connection( c1, &open_status );
    check( hr == S_OK && open_status == AppServiceConnectionStatus_Success, "OpenAsync: Success (0x%08lx, %d)",
           (unsigned long)hr, open_status );
    hr = open_connection( c1, &open_status );
    check( hr == E_ILLEGAL_METHOD_CALL_, "OpenAsync again while open: 0x%08lx", (unsigned long)hr );
    closed1 = add_closed( c1, NULL );

    message = op_message( L"echo" );
    vs_put( message, L"s", pv_string( L"h\x00e9llo" ) );
    vs_put( message, L"n", pv_int( 42 ) );
    hr = send_message( c1, message, &status, &reply );
    check( hr == S_OK && status == AppServiceResponseStatus_Success && vs_string( reply, L"s", text, 300 ) &&
           !wcscmp( text, L"h\x00e9llo" ) && vs_int( reply, L"n", &n ) && n == 42 && vs_size( reply ) == 3,
           "echo: the values come back (status %d)", status );
    if (reply) IPropertySet_Release( reply );
    IPropertySet_Release( message );

    message = op_message( L"name" );
    hr = send_message( c1, message, &status, &reply );
    check( status == AppServiceResponseStatus_Success && vs_string( reply, L"name", text, 300 ) &&
           !wcscmp( text, L"COM.WineExplorer.Probe" ), "the provider sees the caller's casing: %ls", text );
    check( vs_string( reply, L"family", text, 300 ) && !text[0],
           "the provider sees no family for a desktop caller: '%ls'", text );
    if (reply) IPropertySet_Release( reply );
    IPropertySet_Release( message );

    concurrent( c1 );

    message = op_message( L"defer" );
    start = GetTickCount();
    hr = send_message( c1, message, &status, &reply );
    elapsed = GetTickCount() - start;
    check( status == AppServiceResponseStatus_Success && vs_int( reply, L"deferred", &n ) && n == 1 && elapsed >= 250,
           "a deferral: answered after the handler returned (%lu ms)", elapsed );
    if (reply) IPropertySet_Release( reply );
    IPropertySet_Release( message );

    message = op_message( L"silent" );
    hr = send_message( c1, message, &status, &reply );
    check( status == AppServiceResponseStatus_Success && reply && vs_size( reply ) == 0,
           "a request completed without a response: Success, empty message (status %d, %u values)", status,
           vs_size( reply ) );
    if (reply) IPropertySet_Release( reply );
    IPropertySet_Release( message );

    message = op_message( L"twice" );
    hr = send_message( c1, message, &status, &reply );
    check( status == AppServiceResponseStatus_Success && vs_int( reply, L"n", &n ) && n == 1,
           "the first response counts (status %d)", status );
    file = read_file( L"twice.txt", 5000 );
    check( file && !strcmp( file, "0x8000000e" ), "a second SendResponseAsync: %s", file ? file : "(nothing)" );
    free( file );
    if (reply) IPropertySet_Release( reply );
    IPropertySet_Release( message );

    /* a value outside the documented set (an object: the statics stand in for a Uri) fails the call */
    message = op_message( L"echo" );
    IPropertyValueStatics_AddRef( statics );
    vs_put( message, L"object", (IInspectable *)statics );
    hr = send_message( c1, message, &status, NULL );
    check( hr == E_UNSUPPORTED_TYPE_, "an object value: 0x%08lx", (unsigned long)hr );
    IPropertySet_Release( message );

    large( c1 );
    too_large( c1 );

    /* the provider closes: ServiceClosed Completed here, on another thread; then a send is RO_E_CLOSED */
    c2 = connection_new( family, SERVICE );
    open_connection( c2, &open_status );
    check( open_status == AppServiceConnectionStatus_Success, "a second connection opens (%d)", open_status );
    closed2 = add_closed( c2, NULL );
    message = op_message( L"close" );
    hr = send_message( c2, message, &status, NULL );
    check( status == AppServiceResponseStatus_Success, "the provider answers before it closes (%d)", status );
    for (start = GetTickCount(); !closed2->calls && GetTickCount() - start < 10000;) Sleep( 20 );
    check( closed2->calls == 1 && closed2->closed_status == AppServiceClosedStatus_Completed &&
           closed2->thread != GetCurrentThreadId(), "ServiceClosed Completed when the provider closes (%ld, %d)",
           closed2->calls, closed2->closed_status );
    hr = send_message( c2, message, &status, NULL );
    check( hr == RO_E_CLOSED_, "a send after the provider closed: 0x%08lx", (unsigned long)hr );
    IPropertySet_Release( message );
    IAppServiceConnection_Release( c2 );

    /* this end closes: no ServiceClosed here, the provider gets Completed; a send is RO_E_CLOSED, a reopen works */
    close_connection( c1 );
    file = read_file( L"host-closed.txt", 10000 );
    Sleep( 500 );
    free( file );
    file = read_file( L"host-closed.txt", 0 );
    check( file && !strcmp( file, "closed 0\n" ), "the provider gets ServiceClosed Completed: %s",
           file ? file : "(nothing)" );
    free( file );
    check( closed1->calls == 0, "no ServiceClosed on the closing end (%ld)", closed1->calls );
    message = op_message( L"echo" );
    hr = send_message( c1, message, &status, NULL );
    check( hr == RO_E_CLOSED_, "a send after Close: 0x%08lx", (unsigned long)hr );
    hr = open_connection( c1, &open_status );
    check( hr == S_OK && open_status == AppServiceConnectionStatus_Success, "a reopen after Close: Success (%d)",
           open_status );
    hr = send_message( c1, message, &status, NULL );
    check( hr == S_OK && status == AppServiceResponseStatus_Success, "the reopened connection answers (%d)", status );
    IPropertySet_Release( message );

    /* E4: the provider's callback sleeps 300 ms before it subscribes; a request sent at once still gets its answer */
    c2 = connection_new( family, L"Com.WineExplorer.Probe" );
    open_connection( c2, &open_status );
    message = op_message( L"echo" );
    vs_put( message, L"x", pv_int( 7 ) );
    hr = send_message( c2, message, &status, &reply );
    check( hr == S_OK && status == AppServiceResponseStatus_Success && vs_int( reply, L"x", &n ) && n == 7 &&
           vs_size( reply ) == 2, "a request before the provider's callback subscribed: the real answer (%d, %u values)",
           status, vs_size( reply ) );
    if (reply) IPropertySet_Release( reply );
    IPropertySet_Release( message );
    close_connection( c2 );
    IAppServiceConnection_Release( c2 );

    /* E3: 20 requests of 100 MB to a provider that holds each for 6 s: its memory stays near the receiver's budget
     * (about 130 MB of messages; measured about 400 MB of working set). Without it a request arrives every second or
     * two and they pile up: the control run against the client end before E3 grew by 706-718 MB (with a 1 s hold it
     * stayed at about 305 MB: the hold must outlast an arrival) */
    {
        INT32 base = 0, cur = 0, max = 0;
        LONG answered;
        BOOL ok;
        DWORD ms;

        ok = host_memory( c1, &base, &max );
        check( ok && base > 0, "the provider's working set: %d MB", base );
        raw_flood( family, 20, 100 * 1024 * 1024, &answered, &ms );
        check( answered == 20, "20 requests of 100 MB answered (%ld, %lu ms)", answered, ms );
        ok = host_memory( c1, &cur, &max );
        /* the requests did land (a decoded one is 100 MB), but no more than the budget's worth at once */
        check( ok && max - base >= 100 && max - base < 550,
               "the provider's working set grew by %d MB at most (from %d MB; now %d MB)", max - base, base, cur );
    }

    /* re-HOST: the broker ends and stays away for more than 2 s (this caller holds its pipe name: the provider's
     * tries meanwhile fail and back off), six times (more than the old limit of five); each
     * time this caller's open starts a new broker and waits there for the provider, which registers again on its own
     * (the same process answers) */
    {
        INT32 pid = 0, again;
        BOOL ok = host_pid( c1, &pid ), killed;
        unsigned int cycle;
        HANDLE squat;
        DWORD start;

        check( ok && pid, "the provider's process id: %d", pid );
        close_connection( c1 );
        IAppServiceConnection_Release( c1 );
        for (cycle = 1; cycle <= 6; cycle++)
        {
            killed = kill_broker( &squat );
            Sleep( 2500 );
            if (squat != INVALID_HANDLE_VALUE) CloseHandle( squat );
            start = GetTickCount();
            c1 = connection_new( family, SERVICE );
            hr = open_connection( c1, &open_status );
            again = 0;
            ok = hr == S_OK && open_status == AppServiceConnectionStatus_Success && host_pid( c1, &again );
            check( killed && ok && again == pid, "broker down for 2.5 s (%u of 6): the provider is reachable again "
                   "(open 0x%08lx, %d; pid %d; %lu ms)", cycle, (unsigned long)hr, open_status, again,
                   GetTickCount() - start );
            if (cycle < 6)
            {
                close_connection( c1 );
                IAppServiceConnection_Release( c1 );
            }
        }
    }

    /* a connection released while open is closed: the provider sees it */
    c3 = connection_new( family, SERVICE );
    open_connection( c3, &open_status );
    message = op_message( L"quit" );
    hr = send_message( c3, message, &status, NULL );
    check( status == AppServiceResponseStatus_Success, "quit (%d)", status );
    IPropertySet_Release( message );
    close_connection( c3 );
    IAppServiceConnection_Release( c3 );
    close_connection( c1 );
    IAppServiceConnection_Release( c1 );
    elevated_programs( family );

    if (failures) printf( "FAILURES %d\n", failures );
    else printf( "ALL PASS\n" );
    return failures ? 1 : 0;
}

/* ---- the session starter (run-client.sh's starter round: no broker runs, a caller that may not start it) ---- */

/* caller: a process whose token the client end may not start the broker with (the starter round runs it at Low
 * integrity, the same rule as an AppContainer's) opens toward a missing family. The broker answers AppNotInstalled;
 * with no broker and no starter the open gives AppUnavailable (KNOWN_BUGS BAPPS-1). Exit code: 100 + the status
 * (+ 50 when this token passed the broker's rule), 99 when the open failed. */
static int run_caller(void)
{
    AppServiceConnectionStatus status = -1;
    IAppServiceConnection *connection = connection_new( L"WineExplorer.Missing_0000000000000", SERVICE );
    HANDLE token;
    BOOL ordinary = TRUE;
    HRESULT hr;

    if (OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ))
    {
        ordinary = wex_token_is_ordinary_unelevated( token );
        CloseHandle( token );
    }
    hr = open_connection( connection, &status );
    IAppServiceConnection_Release( connection );
    return FAILED(hr) ? 99 : 100 + status + (ordinary ? 50 : 0);
}

/* the caller role in a child of this process at Low integrity; its exit code, or -1 */
static int run_low_caller(void)
{
    TOKEN_MANDATORY_LABEL label = { { NULL, SE_GROUP_INTEGRITY } };
    PROCESS_INFORMATION pi;
    STARTUPINFOW si = { sizeof(si) };
    WCHAR cmdline[MAX_PATH + 16], path[MAX_PATH];
    HANDLE token, low = NULL;
    DWORD code = (DWORD)-1;
    PSID sid = NULL;
    BOOL ok;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY |
                           TOKEN_ADJUST_DEFAULT, &token )) return -1;
    ok = DuplicateTokenEx( token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &low ) &&
         ConvertStringSidToSidW( L"S-1-16-4096", &sid );
    CloseHandle( token );
    if (ok)
    {
        label.Label.Sid = sid;
        ok = SetTokenInformation( low, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid( sid ) );
    }
    GetModuleFileNameW( NULL, path, MAX_PATH );
    swprintf( cmdline, ARRAY_SIZE(cmdline), L"\"%ls\" caller", path );
    if (ok && CreateProcessAsUserW( low, path, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        if (WaitForSingleObject( pi.hProcess, 60000 ) || !GetExitCodeProcess( pi.hProcess, &code )) code = (DWORD)-1;
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
    }
    else printf( "cannot start the Low caller: %lu\n", GetLastError() );
    if (low) CloseHandle( low );
    if (sid) LocalFree( sid );
    return (int)code;
}

/* starter FAMILY OUTDIR started|absent: the desktop side, which opens nothing itself */
static int run_starter( const WCHAR *family, const WCHAR *expect )
{
    BOOL started = !wcscmp( expect, L"started" );
    int want = started ? AppServiceConnectionStatus_AppNotInstalled : AppServiceConnectionStatus_AppUnavailable;
    int code = run_low_caller(), status = code >= 100 && code < 150 ? code - 100 : -1;
    WCHAR name[256];
    HANDLE pipe;

    check( code >= 100 && code < 150, "the Low caller ran with a token the client end may not start the broker "
           "with (exit %d)", code );
    if (started)
        check( status == want, "a Low caller, no broker running: AppNotInstalled, the session starter started the "
               "broker (%d)", status );
    else
        check( status == want, "a Low caller, no broker running, no starter: AppUnavailable (%d)", status );
    if (started)
    {
        /* the broker serves its pipe (it exits at once with any token but an ordinary, unelevated one) */
        pipe = raw_pipe_name( name, ARRAY_SIZE(name) ) ? wex_pipe_connect( name, 5000 ) : INVALID_HANDLE_VALUE;
        check( pipe != INVALID_HANDLE_VALUE && wex_pipe_server_is( pipe, APPSERVICE_BROKER_IMAGE ),
               "the broker the starter started serves the pipe" );
        if (pipe != INVALID_HANDLE_VALUE) CloseHandle( pipe );
    }
    if (failures) printf( "FAILURES %d\n", failures );
    else printf( "ALL PASS\n" );
    return failures ? 1 : 0;
}

/* ---- a false broker: it answers one open and sends a connection that nobody asked for ---- */

static BOOL false_send( HANDLE pipe, HANDLE event, UINT16 kind, UINT32 connection, UINT32 request, UINT32 status, UINT32 total, const void *payload, UINT32 len )
{
    BYTE buffer[1024];
    struct appservice_header *hdr = (struct appservice_header *)buffer;
    DWORD done;

    memset( hdr, 0, sizeof(*hdr) );
    hdr->magic = APPSERVICE_MAGIC;
    hdr->version = APPSERVICE_VERSION;
    hdr->kind = kind;
    hdr->size = sizeof(*hdr) + len;
    hdr->connection = connection;
    hdr->request_id = request;
    hdr->status = status;
    hdr->total = total;
    memcpy( buffer + sizeof(*hdr), payload, len );
    return !wex_pipe_io( pipe, TRUE, buffer, hdr->size, &done, event, 5000 );
}

static int run_false_broker(void)
{
    static BYTE buffer[APPSERVICE_PIPE_MESSAGE];
    struct appservice_header *hdr = (struct appservice_header *)buffer;
    HANDLE event = CreateEventW( NULL, TRUE, FALSE, NULL ), pipe;
    WCHAR name[256];
    char line[100] = "no open came\n";
    UINT32 asked = 77;
    DWORD done;
    FILE *f;

    if (!raw_pipe_name( name, ARRAY_SIZE(name) )) return 1;
    pipe = wex_pipe_create( name, L"D:(A;;GA;;;WD)", TRUE, APPSERVICE_PIPE_MESSAGE );
    if (pipe == INVALID_HANDLE_VALUE) return 2;
    ConnectNamedPipe( pipe, NULL );
    while (!wex_pipe_io( pipe, FALSE, buffer, sizeof(buffer), &done, event, 20000 ))
    {
        if (hdr->kind != APPSERVICE_OPEN && hdr->kind != APPSERVICE_HOST) continue;
        /* 77 without any registration (at an open), 78 right behind a refused one */
        if (hdr->kind == APPSERVICE_OPEN)
            false_send( pipe, event, APPSERVICE_OPENED, 0, hdr->request_id, APPSERVICE_STATUS_APP_NOT_INSTALLED, 0, NULL, 0 );
        else false_send( pipe, event, APPSERVICE_HOSTED, 0, hdr->request_id, E_ACCESSDENIED, 0, NULL, 0 );
        false_send( pipe, event, APPSERVICE_INCOMING, asked, 0, 0, sizeof(SERVICE) - sizeof(WCHAR), SERVICE, sizeof(SERVICE) - sizeof(WCHAR) );
        if (asked == 77) line[0] = 0;
        if (wex_pipe_io( pipe, FALSE, buffer, sizeof(buffer), &done, event, 5000 )) strcat( line, "nothing came back\n" );
        else sprintf( line + strlen( line ), "%s %u\n", hdr->kind == APPSERVICE_CLOSE ? "closed" : "answered", hdr->connection );
        if (asked++ == 78) break;
    }
    if ((f = fopen( "C:\\false-broker.txt", "wb" )))
    {
        fputs( line, f );
        fclose( f );
    }
    Sleep( 500 );
    return 0;
}

static int run_unasked(void)
{
    AppServiceConnectionStatus status;
    IAppServiceConnection *connection;
    PFN_WexAppServiceHost host;
    char *text = NULL;
    HRESULT hr;

    connection = connection_new( L"WineExplorer.Missing_0000000000000", SERVICE );
    open_connection( connection, &status );
    check( status == AppServiceConnectionStatus_AppNotInstalled, "the false broker answered the open (%d)", status );
    Sleep( 500 );
    host = (PFN_WexAppServiceHost)GetProcAddress( GetModuleHandleW( L"windows.applicationmodel.dll" ), "WexAppServiceHost" );
    hr = host( host_incoming, NULL );
    check( hr == E_ACCESSDENIED, "the false broker refused the registration (0x%08lx)", (unsigned long)hr );
    text = read_file( L"false-broker.txt", 20000 );
    check( text && !strcmp( text, "closed 77\nclosed 78\n" ), "connections without a registration, and behind a refused one, are closed: %s",
           text ? text : "(nothing)" );
    free( text );
    IAppServiceConnection_Release( connection );
    if (failures) printf( "FAILURES %d\n", failures );
    else printf( "ALL PASS\n" );
    return failures ? 1 : 0;
}

int wmain( int argc, WCHAR *argv[] )
{
    WCHAR image[MAX_PATH];
    HSTRING name;
    int ret = 2;

    if (argc == 1 && GetModuleFileNameW( NULL, image, MAX_PATH ) && wcsstr( image, L"\\appservicebroker.exe" )) return run_false_broker();
    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    name = hs( L"Windows.Foundation.PropertyValue" );
    RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( name );
    LoadLibraryW( L"windows.applicationmodel.dll" );
    if (argc >= 4 && !wcscmp( argv[1], L"main" ))
    {
        wcscpy( outdir, argv[3] );
        ret = run_main( argv[2] );
    }
    else if (argc >= 4 && !wcscmp( argv[1], L"elevated" ))
    {
        wcscpy( outdir, argv[3] );
        ret = run_elevated( argv[2] );
    }
    else if (argc >= 3 && !wcscmp( argv[1], L"host" ))
    {
        wcscpy( outdir, argv[2] );
        ret = run_host();
    }
    else if (argc >= 3 && !wcscmp( argv[1], L"unasked" ))
    {
        wcscpy( outdir, argv[2] );
        ret = run_unasked();
    }
    else if (argc >= 2 && !wcscmp( argv[1], L"caller" ))
        ret = run_caller();
    else if (argc >= 5 && !wcscmp( argv[1], L"starter" ))
    {
        wcscpy( outdir, argv[3] );
        ret = run_starter( argv[2], argv[4] );
    }
    fflush( stdout );
    ExitProcess( ret );
}
