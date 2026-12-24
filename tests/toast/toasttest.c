/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Programs' notifications, end to end, with a shell running (run-toasts.sh):
 *
 *   toasttest app ID TITLE TEXT [PICTURE] [HIDE_MS]   shows a toast by Windows.UI.Notifications and says what became of it; ID "-": the
 *                                                      notifier of the calling application
 *   toasttest raw silent|malformed|picture|unregistered|connections|flood ID
 *                                                      what a program must not get away with, on the pipe itself
 *   toasttest impostor SECONDS                         has the pipe's name before the shell and counts who talks to it
 *   toasttest launch AUMID ARGUMENTS                   starts an application with its package's token and waits for its end
 *   toasttest -o FILE ...                              any of these, with the output in a file
 *
 * Built with winegcc against the Wine tree (build-toasttest.sh).
 */

#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <initguid.h>
#include <sddl.h>
#include <shobjidl.h>
#include <roapi.h>
#include <winstring.h>
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Data_Xml_Dom
#include <windows.data.xml.dom.h>
#define WIDL_using_Windows_UI_Notifications
#include <windows.ui.notifications.h>
#include <wine/wex_pipe.h>
#include <wine/wex_toast.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

static DWORD start;

static void say( const char *format, ... )
{
    va_list args;

    printf( "%5lu ms: ", GetTickCount() - start );
    va_start( args, format );
    vprintf( format, args );
    va_end( args );
    printf( "\n" );
    fflush( stdout );
}

/* ---- by the API ---- */

struct handler
{
    ITypedEventHandler_ToastNotification_IInspectable iface;
    const char *event;
    HANDLE done;
};

static HRESULT WINAPI handler_QueryInterface( ITypedEventHandler_ToastNotification_IInspectable *iface, REFIID iid, void **out )
{
    /* one table for the three delegate types; agile */
    *out = iface;
    return S_OK;
}

static ULONG WINAPI handler_AddRef( ITypedEventHandler_ToastNotification_IInspectable *iface ) { return 2; }
static ULONG WINAPI handler_Release( ITypedEventHandler_ToastNotification_IInspectable *iface ) { return 1; }

static HRESULT WINAPI handler_Invoke( ITypedEventHandler_ToastNotification_IInspectable *iface, IToastNotification *sender, IInspectable *args )
{
    struct handler *handler = CONTAINING_RECORD( iface, struct handler, iface );
    IToastDismissedEventArgs *dismissed;
    IToastFailedEventArgs *failed;
    ToastDismissalReason reason;
    HRESULT error;

    if (SUCCEEDED(IInspectable_QueryInterface( args, &IID_IToastDismissedEventArgs, (void **)&dismissed )))
    {
        static const char *names[] = { "UserCanceled", "ApplicationHidden", "TimedOut" };

        IToastDismissedEventArgs_get_Reason( dismissed, &reason );
        IToastDismissedEventArgs_Release( dismissed );
        say( "Dismissed: %s", reason < 3 ? names[reason] : "?" );
    }
    else if (SUCCEEDED(IInspectable_QueryInterface( args, &IID_IToastFailedEventArgs, (void **)&failed )))
    {
        IToastFailedEventArgs_get_ErrorCode( failed, &error );
        IToastFailedEventArgs_Release( failed );
        say( "Failed: %#lx", error );
    }
    else say( "%s", handler->event );
    SetEvent( handler->done );
    return S_OK;
}

static ITypedEventHandler_ToastNotification_IInspectableVtbl handler_vtbl =
{
    handler_QueryInterface, handler_AddRef, handler_Release, handler_Invoke
};

static HSTRING string( const WCHAR *str )
{
    HSTRING ret;
    WindowsCreateString( str, wcslen( str ), &ret );
    return ret;
}

/* text without what XML would take for markup */
static void append_escaped( WCHAR *xml, const WCHAR *str )
{
    WCHAR *p = xml + wcslen( xml );

    for (; *str; str++) if (*str != '<' && *str != '&' && *str != '"') *p++ = *str;
    *p = 0;
}

static int app( const WCHAR *id, const WCHAR *title, const WCHAR *text, const WCHAR *picture, DWORD hide_ms )
{
    static WCHAR xml[8192];
    struct handler handler = { { &handler_vtbl }, "event" };
    IToastNotificationManagerStatics *manager;
    IToastNotificationFactory *factory;
    EventRegistrationToken token;
    IToastNotification *toast;
    IToastNotifier *notifier;
    NotificationSetting setting = -1;
    IInspectable *inspectable;
    IXmlDocumentIO *io;
    IXmlDocument *doc;
    HRESULT hr;

    handler.done = CreateEventW( NULL, TRUE, FALSE, NULL );
    RoInitialize( RO_INIT_MULTITHREADED );
    if (FAILED(hr = RoGetActivationFactory( string( RuntimeClass_Windows_UI_Notifications_ToastNotificationManager ),
                                            &IID_IToastNotificationManagerStatics, (void **)&manager )) ||
        FAILED(hr = RoGetActivationFactory( string( RuntimeClass_Windows_UI_Notifications_ToastNotification ),
                                            &IID_IToastNotificationFactory, (void **)&factory )))
    {
        say( "no factory: %#lx", hr );
        return 1;
    }
    if (!wcscmp( id, L"-" )) hr = IToastNotificationManagerStatics_CreateToastNotifier( manager, &notifier );
    else hr = IToastNotificationManagerStatics_CreateToastNotifierWithId( manager, string( id ), &notifier );
    say( "notifier: %#lx", hr );
    if (FAILED(hr)) return 1;
    hr = IToastNotifier_get_Setting( notifier, &setting );
    say( "Setting: %#lx, %d", hr, setting );

    wcscpy( xml, L"<toast launch=\"x\"><visual><binding template=\"ToastGeneric\"><text>" );
    append_escaped( xml, title );
    wcscat( xml, L"</text><text>" );
    append_escaped( xml, text );
    wcscat( xml, L"</text>" );
    if (picture)
    {
        wcscat( xml, L"<image placement=\"appLogoOverride\" src=\"" );
        append_escaped( xml, picture );
        wcscat( xml, L"\"/>" );
    }
    wcscat( xml, L"</binding></visual></toast>" );
    RoActivateInstance( string( RuntimeClass_Windows_Data_Xml_Dom_XmlDocument ), &inspectable );
    IInspectable_QueryInterface( inspectable, &IID_IXmlDocumentIO, (void **)&io );
    IInspectable_QueryInterface( inspectable, &IID_IXmlDocument, (void **)&doc );
    hr = IXmlDocumentIO_LoadXml( io, string( xml ) );
    if (FAILED(hr)) say( "LoadXml: %#lx", hr );
    hr = IToastNotificationFactory_CreateToastNotification( factory, doc, &toast );
    if (FAILED(hr)) { say( "CreateToastNotification: %#lx", hr ); return 1; }
    IToastNotification_add_Dismissed( toast, (void *)&handler.iface, &token );
    IToastNotification_add_Failed( toast, (void *)&handler.iface, &token );
    IToastNotification_add_Activated( toast, (void *)&handler.iface, &token );
    hr = IToastNotifier_Show( notifier, toast );
    say( "Show: %#lx", hr );
    if (hide_ms)
    {
        Sleep( hide_ms );
        say( "Hide: %#lx", IToastNotifier_Hide( notifier, toast ) );
    }
    if (WaitForSingleObject( handler.done, 30000 )) say( "no event in 30 s" );
    return 0;
}

/* ---- on the pipe ---- */

static WCHAR pipe_name[256];
static HANDLE event;
static int failures;

static void check( BOOL ok, const char *format, ... )
{
    va_list args;

    printf( "%s ", ok ? "PASS" : "FAIL" );
    va_start( args, format );
    vprintf( format, args );
    va_end( args );
    printf( "\n" );
    fflush( stdout );
    if (!ok) failures++;
}

static BOOL make_name( void )
{
    BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size, session;
    HANDLE token;
    WCHAR *sid;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ) ||
        !GetTokenInformation( token, TokenUser, user, sizeof(user), &size ) ||
        !ConvertSidToStringSidW( ((TOKEN_USER *)user)->User.Sid, &sid )) return FALSE;
    ProcessIdToSessionId( GetCurrentProcessId(), &session );
    swprintf( pipe_name, ARRAY_SIZE(pipe_name), L"%s%s-%lu", WEX_TOAST_PIPE_PREFIX, sid, session );
    return TRUE;
}

/* a SHOW with the id and a title, and what is wrong with it */
static struct wex_toast_show *make_show( const WCHAR *id, UINT32 number, UINT16 width, UINT16 height )
{
    static const WCHAR title[] = L"raw";
    struct wex_toast_show show = { { WEX_TOAST_MAGIC, WEX_TOAST_VERSION, WEX_TOAST_SHOW, 0, number } }, *message;
    WCHAR *p;

    show.id_len = wcslen( id );
    show.title_len = wcslen( title );
    show.picture_width = width;
    show.picture_height = height;
    show.hdr.size = wex_toast_show_size( &show );
    message = calloc( 1, WEX_TOAST_MESSAGE_MAX );
    *message = show;
    p = (WCHAR *)(message + 1);
    memcpy( p, id, show.id_len * sizeof(WCHAR) );
    memcpy( p + show.id_len, title, show.title_len * sizeof(WCHAR) );
    return message;
}

/* the next message, or an error */
static DWORD read_answer( HANDLE pipe, struct wex_toast_header *answer, DWORD timeout )
{
    DWORD done, err = wex_pipe_io( pipe, FALSE, answer, sizeof(*answer), &done, event, timeout );

    if (!err && !wex_toast_check_header( answer, done )) err = ERROR_INVALID_DATA;
    return err;
}

static int raw( const char *what, const WCHAR *id )
{
    struct wex_toast_header answer = { 0 };
    struct wex_toast_show *show;
    DWORD err, done, elapsed;
    HANDLE pipe, more[4];
    int i, taken, dropped;

    event = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (!make_name()) return 1;
    pipe = wex_pipe_connect( pipe_name, 2000 );
    check( pipe != INVALID_HANDLE_VALUE, "connected (%lu)", GetLastError() );
    if (pipe == INVALID_HANDLE_VALUE) return 1;
    check( wex_pipe_server_is_shell( pipe ), "the server is the shell" );
    check( !wex_pipe_server_is( pipe, L"dwm.exe" ), "and not another program" );
    show = make_show( id, 7, 0, 0 );

    if (!strcmp( what, "silent" ))
    {
        err = read_answer( pipe, &answer, 15000 );
        elapsed = GetTickCount() - start;
        check( err && err != ERROR_TIMEOUT && elapsed > 2000 && elapsed < 6000, "a silent program is sent away: error %lu after %lu ms", err, elapsed );
    }
    else if (!strcmp( what, "malformed" ))
    {
        show->text_len = 5;     /* that are not there */
        err = wex_pipe_io( pipe, TRUE, show, show->hdr.size, &done, event, 2000 );
        if (!err) err = read_answer( pipe, &answer, 5000 );
        check( err && err != ERROR_TIMEOUT, "a message that does not add up ends the connection: %lu", err );
    }
    else if (!strcmp( what, "picture" ))
    {
        show->picture_width = 200;      /* no pixels follow */
        show->picture_height = 200;
        err = wex_pipe_io( pipe, TRUE, show, show->hdr.size, &done, event, 2000 );
        if (!err) err = read_answer( pipe, &answer, 5000 );
        check( err && err != ERROR_TIMEOUT, "a picture without its pixels ends the connection: %lu", err );
    }
    else if (!strcmp( what, "unregistered" ))
    {
        show = make_show( L"Nobody.Registered.This", 8, 0, 0 );
        err = wex_pipe_transact( pipe, show, show->hdr.size, &answer, sizeof(answer), &done, event, 5000 );
        check( !err && answer.kind == WEX_TOAST_RESULT && answer.number == 8 && answer.value == 0x80070490,
               "an id nobody registered: error %lu, answer %#x", err, answer.value );
    }
    else if (!strcmp( what, "connections" ))
    {
        for (i = 0; i < 4; i++) more[i] = wex_pipe_connect( pipe_name, 2000 );
        /* one of them is the second of this process and stays; the others are closed at once, not after the time for a first
         * message. Which one it is depends on the shell's threads. */
        for (i = taken = dropped = 0; i < 4; i++)
        {
            err = more[i] == INVALID_HANDLE_VALUE ? ERROR_BROKEN_PIPE : read_answer( more[i], &answer, 300 );
            if (err == ERROR_TIMEOUT) taken++;
            else if (err) dropped++;
        }
        check( taken == 1 && dropped == 3, "4 more connections: %d stay, %d are closed", taken, dropped );
    }
    else if (!strcmp( what, "flood" ))
    {
        for (i = taken = dropped = 0; i < 15; i++)
        {
            show->hdr.number = 100 + i;
            if ((err = wex_pipe_io( pipe, TRUE, show, show->hdr.size, &done, event, 5000 ))) break;
            do err = read_answer( pipe, &answer, 5000 );
            while (!err && answer.kind != WEX_TOAST_RESULT);    /* events of the ones that make room */
            if (err) break;
            if (answer.value == S_OK) taken++;
            else if (answer.value == 0x803e0207) dropped++;
        }
        check( !err && taken == 10 && dropped == 5, "15 at once: %d taken, %d dropped, error %lu", taken, dropped, err );
    }
    else return 2;
    return failures != 0;
}

static int impostor( DWORD seconds )
{
    OVERLAPPED ov = { 0 };
    BYTE buffer[64];
    HANDLE pipe;
    DWORD err, done;
    int clients = 0, talked = 0;

    event = CreateEventW( NULL, TRUE, FALSE, NULL );
    ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (!make_name()) return 1;
    pipe = wex_pipe_create( pipe_name, NULL, TRUE, 65536 );
    if (pipe == INVALID_HANDLE_VALUE) { say( "the name is taken: %lu", GetLastError() ); return 1; }
    say( "has the name" );
    while (GetTickCount() - start < seconds * 1000)
    {
        ResetEvent( ov.hEvent );
        if (!ConnectNamedPipe( pipe, &ov ) && GetLastError() == ERROR_IO_PENDING && WaitForSingleObject( ov.hEvent, 500 ))
        {
            CancelIoEx( pipe, &ov );
            GetOverlappedResult( pipe, &ov, &done, TRUE );
            continue;
        }
        clients++;
        err = wex_pipe_io( pipe, FALSE, buffer, sizeof(buffer), &done, event, 3000 );
        if (!err || err == ERROR_MORE_DATA) talked++;
        DisconnectNamedPipe( pipe );
    }
    check( clients && !talked, "%d programs came, %d said something", clients, talked );
    return failures != 0;
}

static int launch( const WCHAR *aumid, const WCHAR *arguments )
{
    IApplicationActivationManager *manager;
    HANDLE process;
    DWORD pid = 0;
    HRESULT hr;

    CoInitializeEx( NULL, COINIT_APARTMENTTHREADED );
    if (SUCCEEDED(hr = CoCreateInstance( &CLSID_ApplicationActivationManager, NULL, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                                         &IID_IApplicationActivationManager, (void **)&manager )))
        hr = IApplicationActivationManager_ActivateApplication( manager, aumid, arguments, AO_NONE, &pid );
    say( "activated: %#lx, process %lu", hr, pid );
    if (FAILED(hr)) return 1;
    if ((process = OpenProcess( SYNCHRONIZE, FALSE, pid ))) WaitForSingleObject( process, 60000 );
    return 0;
}

/* this program again, in a container and with the package's identity, as a Store application runs on Windows */
static int start_contained(void)
{
    SECURITY_CAPABILITIES capabilities = { 0 };
    STARTUPINFOEXW si = { { sizeof(si) } };
    WCHAR path[MAX_PATH], command[] = L"toasttest.exe contained";
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    SIZE_T size = 0;
    BOOL ret;

    if (!ConvertStringSidToSidW( L"S-1-15-2-1-2-3-4-5-6-7", &capabilities.AppContainerSid )) return 1;
    InitializeProcThreadAttributeList( NULL, 1, 0, &size );
    if (!(si.lpAttributeList = malloc( size )) || !InitializeProcThreadAttributeList( si.lpAttributeList, 1, 0, &size ) ||
        !UpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &capabilities,
                                    sizeof(capabilities), NULL, NULL ))
        return 1;
    GetModuleFileNameW( NULL, path, MAX_PATH );
    ret = CreateProcessW( path, command, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &si.StartupInfo, &pi );
    say( "in a container: started %d, error %lu", ret, ret ? 0 : GetLastError() );
    if (!ret) return 1;
    WaitForSingleObject( pi.hProcess, 60000 );
    GetExitCodeProcess( pi.hProcess, &code );
    return code;
}

/* one notification from a container, the output in its temporary folder */
static int contained(void)
{
    WCHAR path[MAX_PATH + 32];
    DWORD container = 0, len;
    HANDLE token;

    if (OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ))
        GetTokenInformation( token, TokenIsAppContainer, &container, sizeof(container), &len );
    if (!container) return start_contained();
    GetTempPathW( MAX_PATH, path );
    wcscat( path, L"toasttest-contained.txt" );
    _wfreopen( path, L"w", stdout );
    say( "in a container: %lu", container );
    return app( L"-", L"From a container", L"its name is below", L"ms-appx:///logo.png", 0 );
}

int __cdecl wmain( int argc, WCHAR *argv[] )
{
    char what[32];

    start = GetTickCount();
    if (argc == 2 && !wcscmp( argv[1], L"contained" )) return contained();
    if (argc > 3 && !wcscmp( argv[1], L"-o" ))
    {
        _wfreopen( argv[2], L"w", stdout );
        argv += 2;
        argc -= 2;
    }
    if (argc == 4 && !wcscmp( argv[1], L"launch" )) return launch( argv[2], argv[3] );
    if (argc >= 5 && !wcscmp( argv[1], L"app" ))
        return app( argv[2], argv[3], argv[4], argc > 5 && wcscmp( argv[5], L"-" ) ? argv[5] : NULL, argc > 6 ? _wtoi( argv[6] ) : 0 );
    if (argc == 4 && !wcscmp( argv[1], L"raw" ))
    {
        WideCharToMultiByte( CP_ACP, 0, argv[2], -1, what, sizeof(what), NULL, NULL );
        return raw( what, argv[3] );
    }
    if (argc == 3 && !wcscmp( argv[1], L"impostor" )) return impostor( _wtoi( argv[2] ) );
    printf( "usage: see the source\n" );
    return 2;
}
