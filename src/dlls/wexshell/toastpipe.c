/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The shell's end of the notification pipe; see toastpipe.h. One thread waits for programs, and each connection has one
 * that reads its requests and writes the answers. Nothing here touches a window but by PostMessage.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include <windows.h>
#include <sddl.h>
#include <winternl.h>

#include "wine/debug.h"
#include "wine/list.h"
#include "wine/wex_pipe.h"
#include "wine/wex_toast.h"
#include "wexcaller.h"
#include "toastpipe.h"

WINE_DEFAULT_DEBUG_CHANNEL(wextoast);

#define CLIENTS_MAX             32      /* connections at once ... */
#define CLIENTS_PER_PROCESS     2       /* ... of one process */
#define CLIENTS_PER_PACKAGE     4       /* ... of one package */
#define FIRST_MESSAGE_MS        3000    /* a program that connects says what it wants */
#define IDLE_MS                 60000   /* and goes, or is sent away, when it has nothing waiting or shown */
#define WRITE_MS                3000    /* a program reads its answers */
#define PENDING_MAX             8       /* requests of one connection the taskbar's thread has not answered yet */
#define RETRY_MS                10000   /* the pipe's name is taken: look again */
#define NAMES_MAX               32      /* names of packages' applications kept ... */
#define NAMES_PER_PACKAGE       8       /* ... of one package */

/* NotificationSetting */
enum { SETTING_ENABLED, SETTING_DISABLED_FOR_APPLICATION, SETTING_DISABLED_FOR_USER };

struct answer
{
    struct list entry;
    struct wex_toast_header message;
};

struct toast_client
{
    LONG ref;
    struct list entry;          /* in clients */
    HANDLE pipe;                /* the client's thread only */
    HANDLE process;             /* the same; held as long as the connection */
    ULONG pid;
    BOOL identified;
    BOOL packaged;
    enum wex_token_kind kind;   /* what narrows it */
    BOOL ordinary;              /* nothing: neither in a container nor restricted, medium integrity */
    struct toast_source source;
    WCHAR app_model_id[WEX_RECORD_FULL_NAME_MAX + 1 + WEX_RECORD_APP_ID_MAX + 1];   /* a package's */
    HANDLE wake;                /* an answer waits, or a request was answered */
    CRITICAL_SECTION cs;        /* for what follows */
    struct list answers;
    BOOL closed;                /* nobody writes answers any more */
    LONG live;                  /* requests that exist outside of the client's thread */
    LONG pending;               /* of them, not answered yet */
};

static CRITICAL_SECTION clients_cs, names_cs;
static struct list clients = LIST_INIT( clients );
static HANDLE client_slots;
static struct toast_request *requests, **requests_end = &requests;      /* with clients_cs */
static HWND shell_window;
static UINT shell_message;
static SID *own_sid;
static DWORD own_session;

static void client_release( struct toast_client *client )
{
    struct answer *answer, *next;

    if (InterlockedDecrement( &client->ref )) return;
    LIST_FOR_EACH_ENTRY_SAFE( answer, next, &client->answers, struct answer, entry ) free( answer );
    CloseHandle( client->wake );
    DeleteCriticalSection( &client->cs );
    free( client );
}

/* any thread: the client's thread writes it */
static void client_send( struct toast_client *client, UINT16 kind, UINT32 number, UINT32 value )
{
    struct answer *answer;

    if (!(answer = calloc( 1, sizeof(*answer) ))) return;
    answer->message.magic = WEX_TOAST_MAGIC;
    answer->message.version = WEX_TOAST_VERSION;
    answer->message.kind = kind;
    answer->message.size = sizeof(answer->message);
    answer->message.number = number;
    answer->message.value = value;
    EnterCriticalSection( &client->cs );
    if (!client->closed)
    {
        list_add_tail( &client->answers, &answer->entry );
        answer = NULL;
    }
    LeaveCriticalSection( &client->cs );
    free( answer );
    SetEvent( client->wake );
}

void toast_request_answer( struct toast_request *request, HRESULT hr )
{
    client_send( request->client, WEX_TOAST_RESULT, request->number, hr );
    InterlockedDecrement( &request->client->pending );
    SetEvent( request->client->wake );
}

void toast_request_ended( struct toast_request *request, UINT32 reason )
{
    client_send( request->client, WEX_TOAST_ENDED, request->number, reason );
}

void toast_request_free( struct toast_request *request )
{
    if (!request) return;
    toast_free( request->toast );
    InterlockedDecrement( &request->client->live );
    SetEvent( request->client->wake );      /* its time without anything waiting begins now */
    client_release( request->client );
    free( request );
}

BOOL toast_request_same( const struct toast_request *hide, const struct toast_request *show )
{
    return hide->client == show->client && hide->number == show->number;
}

/* ---- who a caller is ---- */

/* The name of a package's application, from its manifest and its resources. The reader is windows.applicationmodel's, which
 * answers the same question for the application itself. FALSE without one. */
static BOOL read_package_name( const WCHAR *full_name, const WCHAR *app_id, WCHAR *name, UINT32 max )
{
    static HRESULT (WINAPI *names)( const WCHAR *, const WCHAR *, WCHAR *, UINT32 );
    WCHAR buffer[TOAST_NAME_MAX * 2 + 1];
    HMODULE module;

    if (!names && (module = LoadLibraryExW( L"windows.applicationmodel.dll", 0, LOAD_LIBRARY_SEARCH_SYSTEM32 )))
        names = (void *)GetProcAddress( module, "WexApplicationName" );
    if (names && SUCCEEDED(names( full_name, app_id, buffer, ARRAY_SIZE(buffer) )))
        toast_clean_text( name, max, buffer, wcslen( buffer ), FALSE );
    return name[0] != 0;
}

/* The same, but the package wrote these files, and reading a bad one costs the shell time and memory: one is read at a time,
 * and the answer is kept, also that there is none, which then counts for the whole package. The full name has the version in
 * it, so an update is read anew. Without a name the package's family is shown. */
static void package_name( const WCHAR *full_name, const WCHAR *family, const WCHAR *app_id, WCHAR *name, UINT32 max )
{
    static struct
    {
        WCHAR full_name[WEX_RECORD_FULL_NAME_MAX + 1];
        WCHAR app_id[WEX_RECORD_APP_ID_MAX + 1];
        WCHAR name[TOAST_NAME_MAX + 1];     /* empty: the package has none */
    } known[NAMES_MAX];
    static UINT next;
    UINT i, count = 0;

    name[0] = 0;
    EnterCriticalSection( &names_cs );
    for (i = 0; i < NAMES_MAX; i++)
    {
        if (wcscmp( known[i].full_name, full_name )) continue;
        count++;
        if (!known[i].name[0] || !wcscmp( known[i].app_id, app_id )) break;
    }
    if (i < NAMES_MAX) lstrcpynW( name, known[i].name, min( max, TOAST_NAME_MAX ) + 1 );
    else if (count < NAMES_PER_PACKAGE)
    {
        TRACE( "reading the name of %s in %s\n", debugstr_w( app_id ), debugstr_w( full_name ) );
        read_package_name( full_name, app_id, name, max );
        wcscpy( known[next].full_name, full_name );
        wcscpy( known[next].app_id, app_id );
        lstrcpynW( known[next].name, name, ARRAY_SIZE(known[next].name) );
        next = (next + 1) % NAMES_MAX;
    }
    LeaveCriticalSection( &names_cs );
    if (!name[0]) toast_clean_text( name, max, family, wcslen( family ), FALSE );
}

/* a desktop program: its key, and its file's name as the proof beside what it calls itself */
static BOOL describe_process( struct toast_client *client )
{
    FILETIME created, exited, kernel, user;
    WCHAR path[MAX_PATH], *file;
    DWORD size = ARRAY_SIZE(path);

    if (!GetProcessTimes( client->process, &created, &exited, &kernel, &user ) ||
        !QueryFullProcessImageNameW( client->process, 0, path, &size ))
        return FALSE;
    swprintf( client->source.key, ARRAY_SIZE(client->source.key), L"%lu:%08lx%08lx", client->pid,
              created.dwHighDateTime, created.dwLowDateTime );
    file = wcsrchr( path, '\\' );
    file = file ? file + 1 : path;
    toast_clean_text( client->source.proof, TOAST_NAME_MAX, file, wcslen( file ), FALSE );
    return client->source.proof[0] != 0;
}

/* at each message, after it was read; FALSE refuses the client */
static BOOL client_identify( struct toast_client *client )
{
    enum wex_caller_refusal refusal;
    struct wex_caller caller;
    struct toast_client *other;
    UINT count = 0;

    if ((refusal = wex_caller_identify( client->pipe, client->process, own_sid, own_session, FALSE, &caller )))
    {
        WARN( "pid %lu: refused: %s\n", client->pid, wex_caller_refusal_text( refusal ) );
        return FALSE;
    }
    if (client->identified)
    {
        /* the opener's identity stays; who writes now may be narrowed */
        if (caller.packaged == client->packaged && caller.kind == client->kind) return TRUE;
        WARN( "pid %lu: not the caller that it was: refused\n", client->pid );
        return FALSE;
    }
    client->packaged = caller.packaged;
    client->kind = caller.kind;
    client->ordinary = caller.ordinary;
    if (caller.packaged)
    {
        client->source.kind = TOAST_PACKAGE;
        wcscpy( client->source.key, caller.family );
        swprintf( client->app_model_id, ARRAY_SIZE(client->app_model_id), L"%s!%s", caller.family, caller.app_id );
    }
    else
    {
        client->source.kind = TOAST_DESKTOP;
        if (!client->ordinary)
        {
            WARN( "pid %lu: no package, and in a container or restricted: refused\n", client->pid );
            return FALSE;
        }
        if (!describe_process( client )) return FALSE;
    }

    EnterCriticalSection( &clients_cs );
    if (client->packaged)
        LIST_FOR_EACH_ENTRY( other, &clients, struct toast_client, entry )
            if (other->identified && other->packaged && !wcscmp( other->source.key, client->source.key )) count++;
    client->identified = count < CLIENTS_PER_PACKAGE;
    LeaveCriticalSection( &clients_cs );
    if (!client->identified)
    {
        WARN( "pid %lu: %s has %u connections already\n", client->pid, debugstr_w( client->source.key ), count );
        return FALSE;
    }
    /* only now: this reads the package's files */
    if (caller.packaged)
        package_name( caller.full_name, caller.family, caller.app_id, client->source.name, TOAST_NAME_MAX );
    TRACE( "pid %lu: %s, called %s\n", client->pid, debugstr_w( client->source.key ), debugstr_w( client->source.name ) );
    return TRUE;
}

/* ---- whether it may ---- */

static BOOL is_turned_off( const WCHAR *key, const WCHAR *value )
{
    DWORD data, size = sizeof(data);

    return !RegGetValueW( HKEY_CURRENT_USER, key, value, RRF_RT_REG_DWORD, NULL, &data, &size ) && !data;
}

static UINT32 get_setting( const WCHAR *app_model_id )
{
    static const WCHAR settings[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings\\";
    WCHAR key[ARRAY_SIZE(settings) + WEX_RECORD_FULL_NAME_MAX + 1 + WEX_RECORD_APP_ID_MAX + 1];

    if (is_turned_off( L"Software\\Microsoft\\Windows\\CurrentVersion\\PushNotifications", L"ToastEnabled" ) ||
        is_turned_off( L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"EnableBalloonTips" ))
        return SETTING_DISABLED_FOR_USER;
    swprintf( key, ARRAY_SIZE(key), L"%s%s", settings, app_model_id );
    return is_turned_off( key, L"Enabled" ) ? SETTING_DISABLED_FOR_APPLICATION : SETTING_ENABLED;
}

C_ASSERT( WEX_TOAST_ID_MAX <= WEX_RECORD_FULL_NAME_MAX + 1 + WEX_RECORD_APP_ID_MAX );

/* The name a desktop program registered for the id it gives. The user's programs write that key themselves: it is what they
 * want to be called, no proof of anything. */
static BOOL registered_name( const WCHAR *id, WCHAR *name )
{
    static const WCHAR ids[] = L"Software\\Classes\\AppUserModelId\\";
    WCHAR key[ARRAY_SIZE(ids) + WEX_TOAST_ID_MAX], value[TOAST_NAME_MAX * 2 + 1];
    DWORD size = sizeof(value);
    HKEY hkey;

    if (!id[0] || wcschr( id, '\\' )) return FALSE;
    swprintf( key, ARRAY_SIZE(key), L"%s%s", ids, id );
    if (RegOpenKeyExW( HKEY_CURRENT_USER, key, 0, KEY_QUERY_VALUE, &hkey )) return FALSE;
    if (RegGetValueW( hkey, NULL, L"DisplayName", RRF_RT_REG_SZ, NULL, value, &size ) || !value[0] || value[0] == '@')
        wcscpy( value, id );
    RegCloseKey( hkey );
    toast_clean_text( name, TOAST_NAME_MAX, value, wcslen( value ), FALSE );
    return name[0] != 0;
}

/* Whose notification a message with this id is, and under which id its settings are. A package's own identity counts,
 * whatever the message says; FALSE when a desktop program's id is not registered. */
static BOOL choose_source( const struct toast_client *client, const WCHAR *id, UINT32 id_len, struct toast_source *source,
                           const WCHAR **setting_id, WCHAR buffer[WEX_TOAST_ID_MAX + 1] )
{
    *source = client->source;
    if (client->packaged)
    {
        *setting_id = client->app_model_id;
        return TRUE;
    }
    memcpy( buffer, id, id_len * sizeof(WCHAR) );
    buffer[id_len] = 0;
    if (wcslen( buffer ) != id_len) return FALSE;
    *setting_id = buffer;
    return registered_name( buffer, source->name );
}

/* ---- the requests ---- */

/* hands a request to the taskbar's thread; takes toast over */
static BOOL post_request( struct toast_client *client, enum toast_request_kind kind, UINT32 number,
                          const struct toast_source *source, struct toast *toast )
{
    struct toast_request *request;

    if (!(request = calloc( 1, sizeof(*request) )))
    {
        toast_free( toast );
        return FALSE;
    }
    InterlockedIncrement( &client->ref );
    InterlockedIncrement( &client->live );
    InterlockedIncrement( &client->pending );
    request->kind = kind;
    request->client = client;
    request->number = number;
    request->source = *source;
    request->toast = toast;
    EnterCriticalSection( &clients_cs );
    *requests_end = request;
    requests_end = &request->next;
    LeaveCriticalSection( &clients_cs );
    PostMessageW( shell_window, shell_message, 0, 0 );
    return TRUE;
}

struct toast_request *toast_request_next(void)
{
    struct toast_request *request;

    EnterCriticalSection( &clients_cs );
    if ((request = requests))
    {
        if (!(requests = request->next)) requests_end = &requests;
        request->next = NULL;
    }
    LeaveCriticalSection( &clients_cs );
    return request;
}

static HRESULT handle_show( struct toast_client *client, const struct wex_toast_parts *parts, BOOL *posted )
{
    const struct wex_toast_show *show = parts->show;
    WCHAR id[WEX_TOAST_ID_MAX + 1];
    const WCHAR *setting_id;
    struct toast *toast;

    *posted = FALSE;
    if (!(toast = calloc( 1, sizeof(*toast) ))) return E_OUTOFMEMORY;
    if (!choose_source( client, parts->id, show->id_len, &toast->source, &setting_id, id ))
    {
        toast_free( toast );
        return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
    }
    if (get_setting( setting_id ) != SETTING_ENABLED)
    {
        TRACE( "%s: turned off\n", debugstr_w( setting_id ) );
        toast_free( toast );
        return S_FALSE;     /* no event will follow */
    }
    toast_clean_text( toast->title, TOAST_TITLE_MAX, parts->title, show->title_len, FALSE );
    toast_clean_text( toast->text, TOAST_TEXT_MAX, parts->text, show->text_len, TRUE );
    /* names for replacing, compared and never shown */
    memcpy( toast->tag, parts->tag, show->tag_len * sizeof(WCHAR) );
    memcpy( toast->group, parts->group, show->group_len * sizeof(WCHAR) );
    if (parts->picture)
    {
        if (!(toast->picture = malloc( parts->picture_size )))
        {
            toast_free( toast );
            return E_OUTOFMEMORY;
        }
        memcpy( toast->picture, parts->picture, parts->picture_size );
        toast->picture_width = show->picture_width;
        toast->picture_height = show->picture_height;
    }
    if (show->expires_ms)
    {
        /* a tick count is compared by its sign */
        toast->expires = GetTickCount() + min( show->expires_ms, 0x7fffffff );
        toast->has_expiry = TRUE;
    }
    {
        struct toast_source source = toast->source;

        *posted = post_request( client, TOAST_REQUEST_SHOW, show->hdr.number, &source, toast );
    }
    return *posted ? S_OK : E_FAIL;
}

C_ASSERT( WEX_TOAST_TAG_MAX == TOAST_TAG_MAX );

/* FALSE when the message is not one, which ends the connection */
static BOOL handle_message( struct toast_client *client, const void *message, DWORD size )
{
    const struct wex_toast_header *hdr = message;
    struct wex_toast_parts parts;
    struct toast_source source;
    WCHAR id[WEX_TOAST_ID_MAX + 1];
    const WCHAR *setting_id;
    BOOL posted;
    HRESULT hr;

    if (!wex_toast_check_header( message, size )) return FALSE;
    switch (hdr->kind)
    {
    case WEX_TOAST_SHOW:
        if (!wex_toast_parse_show( message, size, &parts )) return FALSE;
        hr = handle_show( client, &parts, &posted );
        if (!posted) client_send( client, WEX_TOAST_RESULT, hdr->number, hr );
        return TRUE;
    case WEX_TOAST_HIDE:
        if (size != sizeof(*hdr) || hdr->value) return FALSE;
        if (!post_request( client, TOAST_REQUEST_HIDE, hdr->number, &client->source, NULL ))
            client_send( client, WEX_TOAST_RESULT, hdr->number, E_FAIL );
        return TRUE;
    case WEX_TOAST_SETTING:
        if (!wex_toast_parse_show( message, size, &parts )) return FALSE;
        if (choose_source( client, parts.id, parts.show->id_len, &source, &setting_id, id ))
            client_send( client, WEX_TOAST_RESULT, hdr->number, get_setting( setting_id ) );
        else
            client_send( client, WEX_TOAST_RESULT, hdr->number, HRESULT_FROM_WIN32( ERROR_NOT_FOUND ) );
        return TRUE;
    }
    return FALSE;
}

/* ---- the connections ---- */

/* writes what waits; FALSE when the client does not take it */
static BOOL write_answers( struct toast_client *client, HANDLE event )
{
    struct answer *answer;
    struct list *entry;
    DWORD done, err;

    for (;;)
    {
        EnterCriticalSection( &client->cs );
        if ((entry = list_head( &client->answers ))) list_remove( entry );
        LeaveCriticalSection( &client->cs );
        if (!entry) return TRUE;
        answer = LIST_ENTRY( entry, struct answer, entry );
        err = wex_pipe_io( client->pipe, TRUE, &answer->message, sizeof(answer->message), &done, event, WRITE_MS );
        free( answer );
        if (err)
        {
            WARN( "pid %lu: an answer could not be written: %lu\n", client->pid, err );
            return FALSE;
        }
    }
}

/* the connection's life: reads one message at a time, writes answers in between */
static void client_serve( struct toast_client *client )
{
    OVERLAPPED ov = { 0 };
    HANDLE events[2], write_event;
    BOOL reading = FALSE;
    BYTE *buffer;
    DWORD size, wait, timeout;

    buffer = malloc( WEX_TOAST_MESSAGE_MAX );
    ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL );
    write_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (!buffer || !ov.hEvent || !write_event) goto done;
    events[0] = ov.hEvent;
    events[1] = client->wake;

    for (;;)
    {
        if (!write_answers( client, write_event )) break;
        /* no further request while the taskbar's thread has enough of this program's */
        if (!reading && InterlockedCompareExchange( &client->pending, 0, 0 ) < PENDING_MAX)
        {
            ResetEvent( ov.hEvent );
            if (!ReadFile( client->pipe, buffer, WEX_TOAST_MESSAGE_MAX, NULL, &ov ) && GetLastError() != ERROR_IO_PENDING)
                break;
            reading = TRUE;
        }
        if (!client->identified) timeout = FIRST_MESSAGE_MS;
        else timeout = InterlockedCompareExchange( &client->live, 0, 0 ) ? INFINITE : IDLE_MS;
        if (reading) wait = WaitForMultipleObjects( 2, events, FALSE, timeout );
        else if ((wait = WaitForSingleObject( client->wake, timeout )) == WAIT_OBJECT_0) wait = WAIT_OBJECT_0 + 1;
        if (wait == WAIT_OBJECT_0 + 1) continue;
        if (wait != WAIT_OBJECT_0)
        {
            TRACE( "pid %lu: nothing in %lu ms\n", client->pid, timeout );
            break;
        }
        reading = FALSE;
        /* a message larger than the buffer (ERROR_MORE_DATA) ends the connection too */
        if (!GetOverlappedResult( client->pipe, &ov, &size, FALSE )) break;
        if (!client_identify( client )) break;
        if (!handle_message( client, buffer, size ))
        {
            WARN( "pid %lu sent a malformed message\n", client->pid );
            break;
        }
    }
    if (reading)
    {
        CancelIoEx( client->pipe, &ov );
        GetOverlappedResult( client->pipe, &ov, &size, TRUE );
    }

done:
    if (ov.hEvent) CloseHandle( ov.hEvent );
    if (write_event) CloseHandle( write_event );
    free( buffer );
}

/* in the list, unless its process has enough connections already */
static BOOL client_attach( struct toast_client *client )
{
    struct toast_client *other;
    UINT count = 0;

    EnterCriticalSection( &clients_cs );
    LIST_FOR_EACH_ENTRY( other, &clients, struct toast_client, entry ) if (other->pid == client->pid) count++;
    if (count < CLIENTS_PER_PROCESS) list_add_tail( &clients, &client->entry );
    LeaveCriticalSection( &clients_cs );
    if (count >= CLIENTS_PER_PROCESS) WARN( "pid %lu has %u connections already\n", client->pid, count );
    return count < CLIENTS_PER_PROCESS;
}

static DWORD WINAPI client_thread( void *arg )
{
    struct wex_caller_pipe *connection = arg;
    HANDLE pipe = connection->pipe, process;
    struct toast_client *client;
    ULONG pid;

    SetThreadDescription( GetCurrentThread(), L"wex_toast_client" );
    process = wex_caller_open_process( connection, &pid );
    free( connection );
    if (process && (client = calloc( 1, sizeof(*client) )))
    {
        client->ref = 1;
        client->pipe = pipe;
        client->process = process;
        client->pid = pid;
        list_init( &client->answers );
        InitializeCriticalSection( &client->cs );
        client->wake = CreateEventW( NULL, FALSE, FALSE, NULL );
        if (client->wake && client_attach( client ))
        {
            client_serve( client );
            EnterCriticalSection( &clients_cs );
            list_remove( &client->entry );
            LeaveCriticalSection( &clients_cs );
        }
        EnterCriticalSection( &client->cs );
        client->closed = TRUE;
        LeaveCriticalSection( &client->cs );
        client->pipe = client->process = NULL;
        client_release( client );
    }
    if (process) CloseHandle( process );
    DisconnectNamedPipe( pipe );
    CloseHandle( pipe );
    ReleaseSemaphore( client_slots, 1, NULL );
    return 0;
}

/* Waits for programs. An instance of the pipe exists at every moment, so that nobody else can take the name: the next one
 * is made before the connected one is given away. */
static DWORD WINAPI listen_thread( void *arg )
{
    WCHAR name[256], sddl[384], *sid;
    HANDLE pipe = INVALID_HANDLE_VALUE, connected, thread;
    struct wex_caller_pipe *connection;
    OVERLAPPED ov = { 0 };
    BOOL told = FALSE, ok;
    DWORD done;

    SetThreadDescription( GetCurrentThread(), L"wex_toast_listen" );
    if (!ConvertSidToStringSidW( own_sid, &sid )) return 1;
    swprintf( name, ARRAY_SIZE(name), L"%s%s-%lu", WEX_TOAST_PIPE_PREFIX, sid, own_session );
    ok = wex_pipe_user_sddl( sid, TRUE, sddl, ARRAY_SIZE(sddl) );
    LocalFree( sid );
    if (!ok || !(ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL ))) return 1;

    for (;;)
    {
        while (pipe == INVALID_HANDLE_VALUE)
        {
            pipe = wex_pipe_create( name, sddl, TRUE, WEX_TOAST_MESSAGE_MAX );
            if (pipe != INVALID_HANDLE_VALUE) break;
            if (!told) ERR( "the pipe %s cannot be made (error %lu): no notifications until it can\n", debugstr_w( name ),
                            GetLastError() );
            told = TRUE;
            Sleep( RETRY_MS );
        }
        WaitForSingleObject( client_slots, INFINITE );
        ResetEvent( ov.hEvent );
        if (!ConnectNamedPipe( pipe, &ov ) && GetLastError() != ERROR_PIPE_CONNECTED &&
            (GetLastError() != ERROR_IO_PENDING || !GetOverlappedResult( pipe, &ov, &done, TRUE )))
        {
            /* the program is gone again: the same instance waits for the next */
            DisconnectNamedPipe( pipe );
            ReleaseSemaphore( client_slots, 1, NULL );
            continue;
        }
        connected = pipe;
        connection = wex_caller_connected( connected );
        pipe = wex_pipe_create( name, sddl, FALSE, WEX_TOAST_MESSAGE_MAX );
        if (!connection || !(thread = CreateThread( NULL, 0, client_thread, connection, 0, NULL )))
        {
            free( connection );
            DisconnectNamedPipe( connected );
            CloseHandle( connected );
            ReleaseSemaphore( client_slots, 1, NULL );
        }
        else CloseHandle( thread );
    }
}

BOOL toast_pipe_start( HWND window, UINT message )
{
    HANDLE token, thread;

    if (shell_window) return TRUE;
    if (!ProcessIdToSessionId( GetCurrentProcessId(), &own_session ) || !own_session) return FALSE;
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    own_sid = wex_caller_token_sid( token );
    CloseHandle( token );
    if (!own_sid) return FALSE;
    if (!(client_slots = CreateSemaphoreW( NULL, CLIENTS_MAX, CLIENTS_MAX, NULL ))) return FALSE;
    InitializeCriticalSection( &clients_cs );
    InitializeCriticalSection( &names_cs );
    shell_window = window;
    shell_message = message;
    /* So that a program in a container can check whom it talks to (wex_pipe_server_is). It opens two things on the shell to
     * all containers: PROCESS_QUERY_LIMITED_INFORMATION on the process and TOKEN_QUERY on its token. */
    wex_pipe_grant_appcontainers();
    if (!(thread = CreateThread( NULL, 0, listen_thread, NULL, 0, NULL ))) return FALSE;
    CloseHandle( thread );
    return TRUE;
}
