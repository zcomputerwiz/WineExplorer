/*
 * User Accounts, Change Password and Windows Security from another process, for user-accounts-check.sh
 *
 * user-accounts-probe.exe serve COMMANDS LOG NAME[:admin] ...
 *   stands in for the accounts service of session 0 (src/programs/wexaccounts) and its helper on the pipes that netapi32
 *   opens. It keeps names and types only; each change is a line in LOG, and a JSON line in COMMANDS for
 *   accountsd-fake-bus.py, which plays AccountsService. A password is in the log as "hash" or "blank", never itself.
 * user-accounts-probe.exe drive TITLE STEP ...
 *   steps in the dialog with that title; prints the step that fails, status 1. A step waits up to 20 s for its control:
 *     has:ID  none:ID  enabled:ID  disabled:ID  checked:ID  click:ID  text:ID=TEXT  shows:TEXT (in any control)
 *     key:ID=VIRTUAL-KEY  box:TEXT (a message box with TEXT, answered with OK)  yes:TEXT  no:TEXT (one with a question)
 *     close  gone
 * user-accounts-probe.exe attention
 *   what the shell does for Ctrl+Alt+Delete: msgina's security_attention
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "wexaccounts_proto.h"

/* ---- the accounts service ---- */

static struct { char name[256]; char full[256]; DWORD type; } users[32];
static unsigned int user_count;
static WCHAR *commands_file, *log_file;

static int find_user( const char *name )
{
    unsigned int i;

    for (i = 0; i < user_count; i++) if (!strcmp( users[i].name, name )) return i;
    return -1;
}

static void append( const WCHAR *file, const char *format, ... )
{
    FILE *f = _wfopen( file, L"ab" );
    va_list args;

    if (!f) return;
    va_start( args, format );
    vfprintf( f, format, args );
    va_end( args );
    fclose( f );
}

/* the bus stand-in removes the file when it has made the change, so that the window reads the new state */
static void wait_for_bus( void )
{
    int i;

    for (i = 0; i < 100 && GetFileAttributesW( commands_file ) != INVALID_FILE_ATTRIBUTES; i++) Sleep( 50 );
}

struct reader { const BYTE *data; DWORD len, pos; BOOL bad; };

static void get_text( struct reader *r, char *out )
{
    WORD len = 0;

    out[0] = 0;
    if (r->pos + 2 > r->len) { r->bad = TRUE; return; }
    memcpy( &len, r->data + r->pos, 2 );
    r->pos += 2;
    if (len > WEXA_MAX_STR || r->pos + len > r->len) { r->bad = TRUE; return; }
    memcpy( out, r->data + r->pos, len );
    out[len] = 0;
    r->pos += len;
}

static DWORD get_number( struct reader *r )
{
    DWORD value = 0;

    if (r->pos + 4 > r->len) { r->bad = TRUE; return 0; }
    memcpy( &value, r->data + r->pos, 4 );
    r->pos += 4;
    return value;
}

static DWORD put_user( BYTE *out, int i )
{
    DWORD pos = 0, values[3] = { 2000 + i, users[i].type, 0 };
    WORD len;

    len = strlen( users[i].name ); memcpy( out + pos, &len, 2 ); memcpy( out + pos + 2, users[i].name, len ); pos += 2 + len;
    len = strlen( users[i].full ); memcpy( out + pos, &len, 2 ); memcpy( out + pos + 2, users[i].full, len ); pos += 2 + len;
    memcpy( out + pos, values, sizeof(values) );
    return pos + sizeof(values);
}

static WORD serve_request( WORD op, struct reader *r, BYTE *out, DWORD *out_len )
{
    char name[256], text[256];
    unsigned int i, admins = 0;
    WCHAR marker[MAX_PATH];
    DWORD value;
    int user;

    get_text( r, name );
    if (r->bad) return WEXA_BAD_REQUEST;
    user = find_user( name );
    if (user < 0 && op != WEXA_CREATE_USER) return WEXA_NOT_FOUND;
    for (i = 0; i < user_count; i++) admins += users[i].type == 1;
    switch (op)
    {
    case WEXA_GET_USER:
        *out_len = put_user( out, user );
        return WEXA_OK;
    case WEXA_CREATE_USER:
        if (user >= 0) return WEXA_EXISTS;
        get_text( r, text );
        value = get_number( r );
        if (r->bad || user_count == ARRAYSIZE(users)) return WEXA_BAD_REQUEST;
        strcpy( users[user_count].full, text );
        get_text( r, text );   /* the hash */
        /* a machine that takes no blank passwords: LOG.noblank exists */
        swprintf( marker, ARRAYSIZE(marker), L"%ls.noblank", log_file );
        if (!text[0] && GetFileAttributesW( marker ) != INVALID_FILE_ATTRIBUTES) return WEXA_BLANK_REFUSED;
        strcpy( users[user_count].name, name );
        users[user_count].type = value;
        append( log_file, "create %s (%s) type %lu %s\n", name, users[user_count].full, value, text[0] ? "hash" : "blank" );
        append( commands_file, "{\"op\": \"add\", \"name\": \"%s\", \"full\": \"%s\", \"type\": %lu, \"blank\": %s}\n",
                name, users[user_count].full, value, text[0] ? "false" : "true" );
        *out_len = put_user( out, user_count++ );
        break;
    case WEXA_DELETE_USER:
        value = 0;
        if (r->pos < r->len) value = get_number( r );
        if (r->bad || r->pos != r->len || value > 1) return WEXA_BAD_REQUEST;
        swprintf( marker, ARRAYSIZE(marker), L"%ls.delpending", log_file );
        if (value && GetFileAttributesW( marker ) != INVALID_FILE_ATTRIBUTES)
        {
            append( log_file, "delete %s remove pending\n", name );
            append( commands_file, "{\"op\": \"delete\", \"name\": \"%s\", \"remove\": true}\n", name );
            users[user] = users[--user_count];
            wait_for_bus();
            return WEXA_DELETE_PENDING;
        }
        append( log_file, "delete %s%s\n", name, value ? " remove" : "" );
        append( commands_file, "{\"op\": \"delete\", \"name\": \"%s\", \"remove\": %s}\n", name, value ? "true" : "false" );
        users[user] = users[--user_count];
        break;
    case WEXA_SET_FULLNAME:
        get_text( r, text );
        strcpy( users[user].full, text );
        append( log_file, "fullname %s (%s)\n", name, text );
        append( commands_file, "{\"op\": \"set\", \"name\": \"%s\", \"full\": \"%s\"}\n", name, text );
        break;
    case WEXA_SET_TYPE:
        value = get_number( r );
        if (!value && users[user].type && admins < 2) return WEXA_LAST_ADMIN;
        users[user].type = value;
        append( log_file, "type %s %lu\n", name, value );
        append( commands_file, "{\"op\": \"set\", \"name\": \"%s\", \"type\": %lu}\n", name, value );
        break;
    case WEXA_SET_PASSWORD:
        get_text( r, text );
        /* LOG.pwfail: refused, nothing is changed; LOG.pwlost: nothing is changed, and no answer; LOG.pwlate: it is changed, but the
         * answer is an error; LOG.pwbusy: the same, and the account is not in the group of those without a password yet */
        swprintf( marker, ARRAYSIZE(marker), L"%ls.pwfail", log_file );
        if (GetFileAttributesW( marker ) != INVALID_FILE_ATTRIBUTES)
        {
            append( log_file, "password %s refused\n", name );
            return WEXA_BLANK_REFUSED;
        }
        swprintf( marker, ARRAYSIZE(marker), L"%ls.pwlost", log_file );
        if (GetFileAttributesW( marker ) != INVALID_FILE_ATTRIBUTES)
        {
            append( log_file, "password %s lost\n", name );
            return WEXA_UNAVAILABLE;
        }
        append( log_file, "password %s %s\n", name, !text[0] ? "blank" : !strncmp( text, "$6$", 3 ) ? "hash" : "NOT A HASH" );
        swprintf( marker, ARRAYSIZE(marker), L"%ls.pwbusy", log_file );
        if (GetFileAttributesW( marker ) != INVALID_FILE_ATTRIBUTES) return WEXA_BUSY;
        append( commands_file, "{\"op\": \"set\", \"name\": \"%s\", \"blank\": %s}\n", name, text[0] ? "false" : "true" );
        swprintf( marker, ARRAYSIZE(marker), L"%ls.pwlate", log_file );
        if (GetFileAttributesW( marker ) == INVALID_FILE_ATTRIBUTES) break;
        wait_for_bus();
        return WEXA_UNAVAILABLE;
    default:
        return WEXA_BAD_REQUEST;
    }
    wait_for_bus();
    return WEXA_OK;
}

/* netapi32 takes a computer with this pipe for one with session 0, and looks no further */
static DWORD WINAPI svcctl_thread( void *arg )
{
    HANDLE pipe = CreateNamedPipeW( L"\\\\.\\pipe\\WexSession0\\svcctl", PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_WAIT,
                                    PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, NULL );

    if (pipe == INVALID_HANDLE_VALUE) { append( log_file, "no svcctl pipe %lu\n", GetLastError() ); return 1; }
    for (;;)
    {
        ConnectNamedPipe( pipe, NULL );
        DisconnectNamedPipe( pipe );
    }
}

static int serve( int argc, WCHAR **argv )
{
    static BYTE in[WEXA_MAX_FRAME], out[sizeof(struct wexa_reply) + WEXA_MAX_FRAME];
    HANDLE pipe;
    int i;

    if (argc < 3) return 2;
    commands_file = argv[0];
    log_file = argv[1];
    for (i = 2; i < argc && user_count < ARRAYSIZE(users); i++)
    {
        WCHAR *admin = wcschr( argv[i], ':' );

        if (admin) *admin = 0;
        WideCharToMultiByte( CP_UTF8, 0, argv[i], -1, users[user_count].name, 256, NULL, NULL );
        users[user_count++].type = admin != NULL;
    }
    CloseHandle( CreateThread( NULL, 0, svcctl_thread, NULL, 0, NULL ) );
    pipe = CreateNamedPipeW( L"\\\\.\\pipe\\WexSession0\\accounts", PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                             PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, 1, WEXA_MAX_FRAME, WEXA_MAX_FRAME, 0, NULL );
    if (pipe == INVALID_HANDLE_VALUE) { append( log_file, "no accounts pipe %lu\n", GetLastError() ); return 1; }
    append( log_file, "ready\n" );
    for (;;)
    {
        struct wexa_request request;
        struct wexa_reply reply = { WEXA_MAGIC, WEXA_VERSION, WEXA_BAD_REQUEST };
        struct reader reader = { in + sizeof(request) };
        DWORD got = 0, wrote, len = 0;

        if (!ConnectNamedPipe( pipe, NULL ) && GetLastError() != ERROR_PIPE_CONNECTED) break;
        if (ReadFile( pipe, in, sizeof(in), &got, NULL ) && got >= sizeof(request))
        {
            memcpy( &request, in, sizeof(request) );
            reader.len = got - sizeof(request);
            reply.request_id = request.request_id;
            reply.status = serve_request( request.op, &reader, out + sizeof(reply), &len );
            reply.body_len = len;
            memcpy( out, &reply, sizeof(reply) );
            WriteFile( pipe, out, sizeof(reply) + len, &wrote, NULL );
            FlushFileBuffers( pipe );
        }
        DisconnectNamedPipe( pipe );
    }
    return 1;
}

/* ---- the driver ---- */

struct search { const WCHAR *title, *text; int id; BOOL box; HWND found; };

static BOOL CALLBACK find_text( HWND hwnd, LPARAM lparam )
{
    struct search *s = (struct search *)lparam;
    WCHAR text[1300] = L"";

    SendMessageTimeoutW( hwnd, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text, SMTO_ABORTIFHUNG, 2000, NULL );
    if (!wcsstr( text, s->text )) return TRUE;
    s->found = hwnd;
    return FALSE;
}

/* a dialog with the title: a message box (its text has the id 0xffff, and it has no banner), or the window itself */
static BOOL CALLBACK find_dialog_proc( HWND hwnd, LPARAM lparam )
{
    struct search *s = (struct search *)lparam;
    WCHAR class[32], title[200] = L"";
    BOOL box;

    GetClassNameW( hwnd, class, ARRAYSIZE(class) );
    if (wcscmp( class, L"#32770" ) || !IsWindowVisible( hwnd )) return TRUE;
    SendMessageTimeoutW( hwnd, WM_GETTEXT, ARRAYSIZE(title), (LPARAM)title, SMTO_ABORTIFHUNG, 2000, NULL );
    if (wcscmp( title, s->title )) return TRUE;
    box = !GetDlgItem( hwnd, 1000 /* IDC_BAND */ ) && !GetDlgItem( hwnd, 1501 /* IDC_LOGON_BANNER */ );
    if (box != s->box) return TRUE;
    s->found = hwnd;
    return FALSE;
}

static HWND find_dialog( const WCHAR *title, BOOL box )
{
    struct search s = { title, NULL, 0, box, NULL };

    EnumWindows( find_dialog_proc, (LPARAM)&s );
    return s.found;
}

static BOOL shows( HWND dlg, const WCHAR *text )
{
    struct search s = { NULL, text };

    EnumChildWindows( dlg, find_text, (LPARAM)&s );
    return s.found != NULL;
}

/* one try of a step; TRUE when it is done */
static BOOL try_step( const WCHAR *title, const WCHAR *verb, int id, const WCHAR *value )
{
    UINT answer = !wcscmp( verb, L"box" ) ? IDOK : !wcscmp( verb, L"yes" ) ? IDYES : !wcscmp( verb, L"no" ) ? IDNO : 0;
    HWND dlg = find_dialog( title, answer != 0 ), control = dlg ? GetDlgItem( dlg, id ) : NULL;
    BOOL ready = control && IsWindowEnabled( control ) && IsWindowEnabled( dlg );
    WCHAR text[600] = L"";

    if (!wcscmp( verb, L"gone" )) return !dlg;
    if (!dlg) return FALSE;
    if (!wcscmp( verb, L"has" )) return control != NULL;
    if (!wcscmp( verb, L"none" )) return !control;
    if (!wcscmp( verb, L"enabled" )) return control && IsWindowEnabled( control );
    if (!wcscmp( verb, L"disabled" )) return control && !IsWindowEnabled( control );
    if (!wcscmp( verb, L"checked" )) return control && SendMessageW( control, BM_GETCHECK, 0, 0 ) == BST_CHECKED;
    if (!wcscmp( verb, L"shows" )) return shows( dlg, value );
    if (!wcscmp( verb, L"close" )) return PostMessageW( dlg, WM_CLOSE, 0, 0 );
    if (answer)
    {
        if (!shows( dlg, value ) || (answer != IDOK && !GetDlgItem( dlg, answer ))) return FALSE;
        PostMessageW( dlg, WM_COMMAND, answer, 0 );
        while (IsWindow( dlg )) Sleep( 20 );
        return TRUE;
    }
    if (!ready) return FALSE;
    if (!wcscmp( verb, L"click" )) return PostMessageW( control, BM_CLICK, 0, 0 );
    if (!wcscmp( verb, L"key" ))
    {
        PostMessageW( control, WM_KEYDOWN, _wtoi( value ), 1 );
        return PostMessageW( control, WM_KEYUP, _wtoi( value ), 0xc0000001 );
    }
    if (!wcscmp( verb, L"text" ))
    {
        SendMessageTimeoutW( control, WM_SETTEXT, 0, (LPARAM)value, SMTO_ABORTIFHUNG, 2000, NULL );
        /* a password box does not give its text to another process */
        if (GetWindowLongW( control, GWL_STYLE ) & ES_PASSWORD) return TRUE;
        SendMessageTimeoutW( control, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text, SMTO_ABORTIFHUNG, 2000, NULL );
        return !wcscmp( text, value );
    }
    printf( "no such step: %ls\n", verb );
    exit( 2 );
}

static int drive( int argc, WCHAR **argv )
{
    int i;

    for (i = 1; i < argc; i++)
    {
        WCHAR *step = _wcsdup( argv[i] ), *value = wcschr( step, ':' );
        DWORD end = GetTickCount() + 20000;
        BOOL by_text = !wcsncmp( step, L"shows:", 6 ) || !wcsncmp( step, L"box:", 4 ) || !wcsncmp( step, L"yes:", 4 ) ||
                       !wcsncmp( step, L"no:", 3 ), done;
        int id = 0;

        if (value) *value++ = 0;
        if (value && !by_text)
        {
            id = _wtoi( value );
            if ((value = wcschr( value, '=' ))) value++;
        }
        while (!(done = try_step( argv[0], step, id, value ? value : L"" )) && (int)(end - GetTickCount()) > 0) Sleep( 50 );
        if (!done)
        {
            printf( "step %d failed: %ls\n", i, argv[i] );
            return 1;
        }
        /* a click changes the page a moment later: the next step must not find the old page's control */
        if (!wcscmp( step, L"click" ) || !wcscmp( step, L"key" )) Sleep( 400 );
        free( step );
    }
    return 0;
}

int wmain( int argc, WCHAR **argv )
{
    if (argc > 1 && !wcscmp( argv[1], L"serve" )) return serve( argc - 2, argv + 2 );
    if (argc > 3 && !wcscmp( argv[1], L"drive" )) return drive( argc - 2, argv + 2 );
    if (argc > 1 && !wcscmp( argv[1], L"attention" ))
    {
        void (__cdecl *attention)( HWND ) = (void *)GetProcAddress( LoadLibraryW( L"msgina.dll" ), "security_attention" );

        if (!attention) { printf( "no security_attention in msgina.dll\n" ); return 1; }
        attention( NULL );
        return 0;
    }
    return 2;
}
