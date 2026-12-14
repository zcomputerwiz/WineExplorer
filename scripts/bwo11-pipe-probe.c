/*
 * WineExplorer Desktop Environment - BWO-11 client process id across the session 0 bridge
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* BWO-11: what a session 0 pipe server learns of a client in a user's session, through the same calls ncalrpc's
 * server side makes (an lrpc\ pipe name, GetNamedPipeClientProcessId, ImpersonateNamedPipeClient). Prints one
 * "ROW <case> | <result>" line per check.
 * Usage: bwo11pipe.exe server NAME   session 0: one instance of \\.\pipe\lrpc\NAME; for one client: the id it reports
 *                                    and the id the pipe gives, then the opens of that process while impersonating
 *                                    the client and again as itself; then a launch into the client's session with
 *                                    WTSQueryUserToken's token while impersonating the client (refused) and not
 *                                    (the control)
 *        bwo11pipe.exe client NAME [low|restricted]
 *                                    a user's session: with low or restricted, the thread first impersonates its own
 *                                    token at Low integrity, or restricted to ALL APPLICATION PACKAGES and Everyone (as
 *                                    an AppContainer client's checks are); it opens its own process with that token
 *                                    (the local rows), connects, sends its own id and prints the server's answer
 *        bwo11pipe.exe noop          exits 0 (the launched program)
 * BWO-12: the client also sends the values of an event, a file opened for reading and a temporary file opened for
 * reading and writing; the server duplicates each out of the client's process (opened for PROCESS_DUP_HANDLE |
 * SYNCHRONIZE), impersonating and as itself, with the same access and (files) asking for read and write and for
 * read only, and prints the duplicate's type and access and, for a file, a one-byte read and write through it. For
 * the event (manual reset, not signaled) it then waits, sets, resets and pulses through the duplicate while the
 * client sets, resets and reports its own handle's state on the server's commands over the pipe ("set", "reset",
 * "state"; anything else ends the client).
 * BWO-13: the client also sends a QUERY-only handle of an event (its state reported on "qreset"/"qstate") and a
 * QUERY-only handle of an event whose DACL gives Everyone SYNCHRONIZE | QUERY_STATE only; the server asks for more
 * than the source handles hold (the request is checked against the object, not limited to the source).
 * Each open row prints the access the handle got (NtQueryObject), so the server's rows compare with the client's.
 * Own test program (MinGW, 64- and 32-bit), lab only. */
#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <wtsapi32.h>
#include <stdio.h>
#include <wchar.h>
#include <stdlib.h>
#include <string.h>

#ifndef EVENT_QUERY_STATE
#define EVENT_QUERY_STATE 0x0001
#endif

typedef NTSTATUS (WINAPI *qip_fn)( HANDLE, ULONG, void *, ULONG, ULONG * );
typedef NTSTATUS (WINAPI *qo_fn)( HANDLE, ULONG, void *, ULONG, ULONG * );

struct basic_object_info
{
    ULONG Attributes;
    ACCESS_MASK GrantedAccess;
    ULONG rest[20];
};

static void row_result( const char *label, BOOL ok )
{
    DWORD err = GetLastError();

    printf( "%s | %s %lu\n", label, ok ? "ok" : "error", ok ? 0 : err );
}

static ACCESS_MASK granted( HANDLE h )
{
    qo_fn qo = (qo_fn)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtQueryObject" );
    struct basic_object_info info;

    memset( &info, 0, sizeof(info) );
    if (qo( h, 0 /* ObjectBasicInformation */, &info, sizeof(info), NULL )) return 0xffffffff;
    return info.GrantedAccess;
}

static void open_rows( const char *who, DWORD pid )
{
    static const DWORD rights[] = { PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_QUERY_INFORMATION, PROCESS_VM_READ,
                                    PROCESS_TERMINATE, SYNCHRONIZE, MAXIMUM_ALLOWED };
    unsigned int i;
    HANDLE h;

    for (i = 0; i < ARRAYSIZE(rights); i++)
    {
        SetLastError( 0xdeadbeef );
        h = OpenProcess( rights[i], FALSE, pid );
        if (h)
        {
            printf( "ROW %s open 0x%lx | ok granted 0x%lx\n", who, rights[i], granted( h ) );
            CloseHandle( h );
        }
        else printf( "ROW %s open 0x%lx | error %lu\n", who, rights[i], GetLastError() );
    }
}

static void process_rows( const char *who, DWORD pid )
{
    qip_fn qip = (qip_fn)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtQueryInformationProcess" );
    PROCESS_BASIC_INFORMATION basic;
    char label[128], path[MAX_PATH];
    FILETIME t[4];
    DWORD size, session;
    HANDLE h, token;
    BYTE prot = 0xcc;
    NTSTATUS st;
    BOOL ok;

    open_rows( who, pid );
    if (!(h = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid ))) return;
    size = sizeof(path);
    ok = QueryFullProcessImageNameA( h, 0, path, &size );
    snprintf( label, sizeof(label), "ROW %s image", who );
    if (ok) printf( "%s | %s\n", label, path ); else row_result( label, FALSE );
    st = qip( h, ProcessBasicInformation, &basic, sizeof(basic), NULL );
    printf( "ROW %s basic | status 0x%08lx pid %lu\n", who, st, st ? 0 : (DWORD)basic.UniqueProcessId );
    ok = ProcessIdToSessionId( pid, &session );
    printf( "ROW %s session | %s %lu\n", who, ok ? "ok" : "error", ok ? session : GetLastError() );
    snprintf( label, sizeof(label), "ROW %s times", who );
    row_result( label, GetProcessTimes( h, &t[0], &t[1], &t[2], &t[3] ) );
    st = qip( h, 61 /* ProcessProtectionInformation */, &prot, sizeof(prot), NULL );
    printf( "ROW %s protection | status 0x%08lx byte 0x%02x\n", who, st, prot );
    printf( "ROW %s wait | %lu\n", who, WaitForSingleObject( h, 0 ) );
    snprintf( label, sizeof(label), "ROW %s token query", who );
    ok = OpenProcessToken( h, TOKEN_QUERY, &token );
    row_result( label, ok );
    if (ok) CloseHandle( token );
    CloseHandle( h );
}

/* BWO-12: what a service does with the client's id (item 12 of the SPP review): open the client's process for
 * SYNCHRONIZE and PROCESS_DUP_HANDLE, wait on it, and duplicate a handle the client named (an event, a file) out of
 * it into this process, checking the duplicate's type and access */
/* a read of one byte at the start and a write of one byte at the end, through a duplicated file handle */
static void file_io_rows( const char *label, HANDLE file )
{
    DWORD done = 0;
    char c = 0;
    BOOL ok;

    SetFilePointer( file, 0, NULL, FILE_BEGIN );
    ok = ReadFile( file, &c, 1, &done, NULL );
    printf( "%s read | %s %lu (%lu byte)\n", label, ok ? "ok" : "error", ok ? 0 : GetLastError(), done );
    SetFilePointer( file, 0, NULL, FILE_END );
    ok = WriteFile( file, "x", 1, &done, NULL );
    printf( "%s write | %s %lu (%lu byte)\n", label, ok ? "ok" : "error", ok ? 0 : GetLastError(), done );
}

/* one DuplicateHandle out of process h: with DUPLICATE_SAME_ACCESS (access 0) or an explicit access */
static void dup_one( const char *label, HANDLE h, ULONG_PTR value, DWORD access )
{
    qo_fn qo = (qo_fn)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtQueryObject" );
    union { char buf[512]; UNICODE_STRING name; } type;
    HANDLE dup = NULL;
    NTSTATUS st;

    if (!DuplicateHandle( h, (HANDLE)value, GetCurrentProcess(), &dup, access, FALSE,
                          access ? 0 : DUPLICATE_SAME_ACCESS ))
    {
        row_result( label, FALSE );
        return;
    }
    memset( &type, 0, sizeof(type) );
    st = qo( dup, 2 /* ObjectTypeInformation */, &type, sizeof(type), NULL );
    printf( "%s | ok type %ls access 0x%08lx (status 0x%08lx)\n", label,
            st ? L"?" : type.name.Buffer, granted( dup ), st );
    if (!st && type.name.Length == 4 * sizeof(WCHAR) && !wcsncmp( type.name.Buffer, L"File", 4 ))
        file_io_rows( label, dup );
    CloseHandle( dup );
}

static HANDLE server_pipe;  /* the server's end, for its commands to the client (event rows) */

/* the client does cmd ("set", "reset" or "state") on its own event and answers; the answer, or "?" */
static const char *client_cmd( const char *cmd )
{
    static char answer[64];
    DWORD n = 0;

    memset( answer, 0, sizeof(answer) );
    if (!WriteFile( server_pipe, cmd, strlen( cmd ), &n, NULL ) ||
        !ReadFile( server_pipe, answer, sizeof(answer) - 1, &n, NULL ))
        strcpy( answer, "?" );
    return answer;
}

struct waiter
{
    HANDLE event;
    DWORD  result, ms;
};

static DWORD WINAPI waiter_thread( void *arg )
{
    struct waiter *w = arg;
    DWORD start = GetTickCount();

    w->result = WaitForSingleObject( w->event, 10000 );
    w->ms = GetTickCount() - start;
    return 0;
}

/* BWO-12 event case: the client's manual-reset event, not signaled, duplicated into this process; its state is the
 * client's (a set or reset on either side is seen by the other, waits here end on the client's set) */
static void event_rows( const char *who, DWORD pid, ULONG_PTR value )
{
    char label[128];
    struct waiter w;
    HANDLE h, dup = NULL, narrow = NULL, thread;
    BOOL ok;

    if (!(h = OpenProcess( PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE, pid ))) return;
    snprintf( label, sizeof(label), "ROW %s event", who );
    if (!DuplicateHandle( h, (HANDLE)value, GetCurrentProcess(), &dup, 0, FALSE, DUPLICATE_SAME_ACCESS ))
    {
        printf( "%s dup | error %lu\n", label, GetLastError() );
        CloseHandle( h );
        return;
    }
    printf( "%s dup | ok access 0x%08lx\n", label, granted( dup ) );
    printf( "%s wait before | %lu\n", label, WaitForSingleObject( dup, 0 ) );
    printf( "%s client set | %s\n", label, client_cmd( "set" ) );
    printf( "%s wait after client set | %lu\n", label, WaitForSingleObject( dup, 5000 ) );
    ok = ResetEvent( dup );
    printf( "%s reset here | %s %lu\n", label, ok ? "ok" : "error", ok ? 0 : GetLastError() );
    printf( "%s client state after reset here | %s\n", label, client_cmd( "state" ) );
    printf( "%s wait after reset here | %lu\n", label, WaitForSingleObject( dup, 0 ) );
    /* a wait that blocks here and ends on the client's set */
    w.event = dup;
    w.result = ~0u;
    w.ms = 0;
    thread = CreateThread( NULL, 0, waiter_thread, &w, 0, NULL );
    Sleep( 1000 );
    printf( "%s client set while waiting | %s\n", label, client_cmd( "set" ) );
    WaitForSingleObject( thread, 15000 );
    CloseHandle( thread );
    printf( "%s blocked wait | %lu after %s1 s\n", label, w.result, w.ms >= 1000 ? ">=" : "<" );
    printf( "%s client reset | %s\n", label, client_cmd( "reset" ) );
    printf( "%s wait after client reset | %lu\n", label, WaitForSingleObject( dup, 0 ) );
    ok = SetEvent( dup );
    printf( "%s set here | %s %lu\n", label, ok ? "ok" : "error", ok ? 0 : GetLastError() );
    printf( "%s wait after set here | %lu\n", label, WaitForSingleObject( dup, 0 ) );
    printf( "%s client state after set here | %s\n", label, client_cmd( "state" ) );
    printf( "%s client reset again | %s\n", label, client_cmd( "reset" ) );
    ok = PulseEvent( dup );
    printf( "%s pulse here | %s %lu\n", label, ok ? "ok" : "error", ok ? 0 : GetLastError() );
    printf( "%s client state after pulse | %s\n", label, client_cmd( "state" ) );
    /* the rights: SYNCHRONIZE only asked, so no set */
    if (DuplicateHandle( h, (HANDLE)value, GetCurrentProcess(), &narrow, SYNCHRONIZE, FALSE, 0 ))
    {
        printf( "%s dup ask-sync | ok access 0x%08lx\n", label, granted( narrow ) );
        ok = SetEvent( narrow );
        printf( "%s ask-sync set | %s %lu\n", label, ok ? "ok" : "error", ok ? 0 : GetLastError() );
        printf( "%s ask-sync wait | %lu\n", label, WaitForSingleObject( narrow, 0 ) );
        CloseHandle( narrow );
    }
    else printf( "%s dup ask-sync | error %lu\n", label, GetLastError() );
    CloseHandle( dup );
    CloseHandle( h );
}

/* BWO-13: an explicit access is checked against the object, not limited to the source handle's: the client's
 * QUERY-only handle of an event (no descriptor) duplicated with QUERY_STATE | MODIFY_STATE gives both and sets the
 * client's event; on an event whose DACL gives Everyone SYNCHRONIZE | QUERY_STATE only, the same request fails with 5
 * while QUERY_STATE (no more than the source) and SYNCHRONIZE | QUERY_STATE (more, but allowed) succeed */
static void access_rows( const char *who, DWORD pid, ULONG_PTR qevent, ULONG_PTR denyevent )
{
    static const DWORD asks[] = { EVENT_QUERY_STATE, EVENT_QUERY_STATE | EVENT_MODIFY_STATE,
                                  SYNCHRONIZE | EVENT_QUERY_STATE };
    char label[128];
    HANDLE h, dup;
    unsigned int i;
    BOOL ok;

    if (!(h = OpenProcess( PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE, pid ))) return;
    if (qevent)
    {
        snprintf( label, sizeof(label), "ROW %s query-only event", who );
        printf( "%s client reset | %s\n", label, client_cmd( "qreset" ) );
        if (DuplicateHandle( h, (HANDLE)qevent, GetCurrentProcess(), &dup, EVENT_QUERY_STATE | EVENT_MODIFY_STATE,
                             FALSE, 0 ))
        {
            printf( "%s dup ask 0x3 | ok access 0x%08lx\n", label, granted( dup ) );
            ok = SetEvent( dup );
            printf( "%s set here | %s %lu\n", label, ok ? "ok" : "error", ok ? 0 : GetLastError() );
            printf( "%s client state after set here | %s\n", label, client_cmd( "qstate" ) );
            CloseHandle( dup );
        }
        else printf( "%s dup ask 0x3 | error %lu\n", label, GetLastError() );
    }
    if (denyevent)
    {
        for (i = 0; i < ARRAYSIZE(asks); i++)
        {
            snprintf( label, sizeof(label), "ROW %s dacl event dup ask 0x%lx", who, asks[i] );
            if (DuplicateHandle( h, (HANDLE)denyevent, GetCurrentProcess(), &dup, asks[i], FALSE, 0 ))
            {
                printf( "%s | ok access 0x%08lx\n", label, granted( dup ) );
                CloseHandle( dup );
            }
            else printf( "%s | error %lu\n", label, GetLastError() );
        }
    }
    CloseHandle( h );
}

static void dup_rows( const char *who, DWORD pid, const char *what, ULONG_PTR value )
{
    char label[128];
    HANDLE h;

    snprintf( label, sizeof(label), "ROW %s dup-open", who );
    if (!(h = OpenProcess( PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE, pid )))
    {
        row_result( label, FALSE );
        return;
    }
    printf( "%s | ok granted 0x%08lx wait %lu\n", label, granted( h ), WaitForSingleObject( h, 0 ) );
    snprintf( label, sizeof(label), "ROW %s dup %s", who, what );
    dup_one( label, h, value, 0 );
    if (strcmp( what, "event" ))
    {
        /* asking for more than the source handle has: checked against the file (BWO-13; before it, the intersection) */
        snprintf( label, sizeof(label), "ROW %s dup %s ask-rw", who, what );
        dup_one( label, h, value, FILE_GENERIC_READ | FILE_GENERIC_WRITE );
        snprintf( label, sizeof(label), "ROW %s dup %s ask-read", who, what );
        dup_one( label, h, value, FILE_GENERIC_READ );
    }
    CloseHandle( h );
}

/* case (b): a launch into the client's session while impersonating the client is refused (its description is of the
 * session's token; only process opens take that); the same launch as itself is the control */
static void launch_row( const char *who, DWORD session, HANDLE impersonate_pipe )
{
    /* a program every session sees (this probe's own path may not be readable there) */
    WCHAR cmd[] = L"C:\\windows\\system32\\cmd.exe /c exit 3";
    PROCESS_INFORMATION pi;
    STARTUPINFOW si;
    HANDLE token;
    DWORD code = 0xdeadbeef;
    BOOL ok;

    if (!WTSQueryUserToken( session, &token ))
    {
        printf( "ROW launch %s query-user-token | error %lu\n", who, GetLastError() );
        return;
    }
    memset( &si, 0, sizeof(si) );
    si.cb = sizeof(si);
    if (impersonate_pipe && !ImpersonateNamedPipeClient( impersonate_pipe ))
    {
        row_result( "ROW launch impersonate", FALSE );
        CloseHandle( token );
        return;
    }
    SetLastError( 0xdeadbeef );
    ok = CreateProcessAsUserW( token, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi );
    if (!ok) printf( "ROW launch %s | error %lu\n", who, GetLastError() );
    if (impersonate_pipe) RevertToSelf();
    if (ok)
    {
        WaitForSingleObject( pi.hProcess, 30000 );
        GetExitCodeProcess( pi.hProcess, &code );
        printf( "ROW launch %s | ok exit %lu\n", who, code );
        CloseHandle( pi.hProcess );
        CloseHandle( pi.hThread );
    }
    CloseHandle( token );
}

static int do_server( const char *name )
{
    char path[MAX_PATH], buf[128];
    SECURITY_ATTRIBUTES sa;
    DWORD got, pid = 0, sent, session = 0;
    ULONG_PTR event, file, rwfile, qevent, denyevent;
    HANDLE pipe;
    char *end;

    snprintf( path, sizeof(path), "\\\\.\\pipe\\lrpc\\%s", name );
    /* as an RPC server's endpoint: everyone may connect (the default descriptor gives a session's user read only) */
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA( "D:(A;;GA;;;WD)(A;;GA;;;AN)(A;;GA;;;AC)S:(ML;;NW;;;LW)",
                                                               SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL ))
    {
        row_result( "ROW descriptor", FALSE );
        return 1;
    }
    pipe = CreateNamedPipeA( path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, 1,
                             4096, 4096, 0, &sa );
    if (pipe == INVALID_HANDLE_VALUE)
    {
        row_result( "ROW create pipe", FALSE );
        return 1;
    }
    printf( "ROW listening | %s\n", path );
    server_pipe = pipe;
    if (!ConnectNamedPipe( pipe, NULL ) && GetLastError() != ERROR_PIPE_CONNECTED)
    {
        row_result( "ROW connect", FALSE );
        return 1;
    }
    memset( buf, 0, sizeof(buf) );
    if (ReadFile( pipe, buf, sizeof(buf) - 1, &got, NULL )) printf( "ROW client says | pid %s\n", buf );
    else row_result( "ROW read", FALSE );
    if (GetNamedPipeClientProcessId( pipe, &pid )) printf( "ROW pipe client id | %lu\n", pid );
    else row_result( "ROW pipe client id", FALSE );
    printf( "ROW ids agree | %s\n", (DWORD)strtoul( buf, &end, 10 ) == pid ? "yes" : "no" );
    event = strtoull( end, &end, 16 );
    file = strtoull( end, &end, 16 );
    rwfile = strtoull( end, &end, 16 );
    qevent = strtoull( end, &end, 16 );
    denyevent = strtoull( end, &end, 16 );
    if (ImpersonateNamedPipeClient( pipe ))
    {
        process_rows( "impersonating", pid );
        if (event) dup_rows( "impersonating", pid, "event", event );
        if (event) event_rows( "impersonating", pid, event );
        if (file) dup_rows( "impersonating", pid, "file", file );
        if (rwfile) dup_rows( "impersonating", pid, "rwfile", rwfile );
        access_rows( "impersonating", pid, qevent, denyevent );
        RevertToSelf();
    }
    else row_result( "ROW impersonate", FALSE );
    process_rows( "self", pid );
    if (event) dup_rows( "self", pid, "event", event );
    if (event) event_rows( "self", pid, event );
    if (file) dup_rows( "self", pid, "file", file );
    if (rwfile) dup_rows( "self", pid, "rwfile", rwfile );
    access_rows( "self", pid, qevent, denyevent );
    if (ProcessIdToSessionId( pid, &session ) && session)
    {
        launch_row( "impersonating", session, pipe );
        launch_row( "self", session, NULL );
    }
    WriteFile( pipe, "done", 4, &sent, NULL );
    FlushFileBuffers( pipe );
    DisconnectNamedPipe( pipe );
    CloseHandle( pipe );
    return 0;
}

/* the client's own token as an impersonation token, at Low integrity or restricted; NULL for the process token */
static HANDLE client_token( const char *variant )
{
    TOKEN_MANDATORY_LABEL label;
    SID_AND_ATTRIBUTES restricting[2];
    HANDLE process_token, base, token = NULL;
    PSID sid = NULL, world = NULL;

    if (!variant) return NULL;
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT |
                           TOKEN_ASSIGN_PRIMARY, &process_token ))
    {
        row_result( "ROW client token", FALSE );
        exit( 1 );
    }
    if (!strcmp( variant, "low" ))
    {
        if (!DuplicateTokenEx( process_token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation,
                               &token ) || !ConvertStringSidToSidA( "S-1-16-4096", &sid ))
        {
            row_result( "ROW client low token", FALSE );
            exit( 1 );
        }
        label.Label.Sid = sid;
        label.Label.Attributes = SE_GROUP_INTEGRITY;
        row_result( "ROW client set low", SetTokenInformation( token, TokenIntegrityLevel, &label,
                                                               sizeof(label) + GetLengthSid( sid ) ) );
    }
    else
    {
        /* restricted to ALL APPLICATION PACKAGES and Everyone: the pipe (granted to both) opens, the client's
         * process (granted to the user and SYSTEM) does not pass the restricted check */
        if (!ConvertStringSidToSidA( "S-1-15-2-1", &sid ) || !ConvertStringSidToSidA( "S-1-1-0", &world ))
        {
            row_result( "ROW client sid", FALSE );
            exit( 1 );
        }
        restricting[0].Sid = sid;
        restricting[0].Attributes = 0;
        restricting[1].Sid = world;
        restricting[1].Attributes = 0;
        row_result( "ROW client restrict", CreateRestrictedToken( process_token, 0, 0, NULL, 0, NULL, 2, restricting,
                                                                  &base ) );
        LocalFree( world );
        if (!DuplicateTokenEx( base, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &token ))
        {
            row_result( "ROW client restricted dup", FALSE );
            exit( 1 );
        }
        CloseHandle( base );
    }
    LocalFree( sid );
    CloseHandle( process_token );
    return token;
}

static int do_client( const char *name, const char *variant )
{
    char path[MAX_PATH], buf[128];
    DWORD mode = PIPE_READMODE_MESSAGE, sent, got;
    HANDLE pipe = INVALID_HANDLE_VALUE, token, event, file, rwfile, qfull, qevent = NULL, denyevent;
    SECURITY_ATTRIBUTES deny_sa;
    char tmp[MAX_PATH];
    int i;

    token = client_token( variant );
    if (token) row_result( "ROW client impersonate own token", SetThreadToken( NULL, token ) );
    open_rows( "client-local", GetCurrentProcessId() );
    snprintf( path, sizeof(path), "\\\\.\\pipe\\lrpc\\%s", name );
    for (i = 0; i < 20 && pipe == INVALID_HANDLE_VALUE; i++)
    {
        pipe = CreateFileA( path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
        if (pipe == INVALID_HANDLE_VALUE)
        {
            printf( "ROW client open try %d | error %lu\n", i, GetLastError() );
            Sleep( 1000 );
        }
    }
    if (pipe == INVALID_HANDLE_VALUE) return 1;
    SetNamedPipeHandleState( pipe, &mode, NULL, NULL );
    /* BWO-12: an event and a file for the server to duplicate out of this process */
    event = CreateEventA( NULL, TRUE, FALSE, NULL );
    file = CreateFileA( "C:\\windows\\win.ini", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                        OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) file = NULL;
    GetTempPathA( sizeof(tmp), tmp );
    snprintf( tmp + strlen( tmp ), sizeof(tmp) - strlen( tmp ), "bwo12-%lu.txt", GetCurrentProcessId() );
    rwfile = CreateFileA( tmp, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS,
                          FILE_FLAG_DELETE_ON_CLOSE, NULL );
    if (rwfile == INVALID_HANDLE_VALUE) rwfile = NULL;
    else WriteFile( rwfile, "abc", 3, &sent, NULL );
    printf( "ROW client handles | event %p (0x%08lx) file %p (0x%08lx) rwfile %p (0x%08lx)\n", event,
            granted( event ), file, file ? granted( file ) : 0, rwfile, rwfile ? granted( rwfile ) : 0 );
    /* BWO-13: a QUERY-only handle of an event without a descriptor (qfull, all access, reports its state), and an
     * event whose DACL gives Everyone SYNCHRONIZE | EVENT_QUERY_STATE only, held QUERY-only */
    qfull = CreateEventA( NULL, TRUE, FALSE, NULL );
    if (qfull && !DuplicateHandle( GetCurrentProcess(), qfull, GetCurrentProcess(), &qevent, EVENT_QUERY_STATE, FALSE,
                                   0 )) qevent = NULL;
    deny_sa.nLength = sizeof(deny_sa);
    deny_sa.bInheritHandle = FALSE;
    denyevent = NULL;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorA( "D:(A;;0x100001;;;WD)", SDDL_REVISION_1,
                                                              &deny_sa.lpSecurityDescriptor, NULL ))
        denyevent = CreateEventExA( &deny_sa, NULL, CREATE_EVENT_MANUAL_RESET, EVENT_QUERY_STATE );
    printf( "ROW client access handles | qevent %p (0x%08lx) denyevent %p (0x%08lx)\n", qevent,
            qevent ? granted( qevent ) : 0, denyevent, denyevent ? granted( denyevent ) : 0 );
    snprintf( buf, sizeof(buf), "%lu %llx %llx %llx %llx %llx", GetCurrentProcessId(),
              (unsigned long long)(ULONG_PTR)event, (unsigned long long)(ULONG_PTR)file,
              (unsigned long long)(ULONG_PTR)rwfile, (unsigned long long)(ULONG_PTR)qevent,
              (unsigned long long)(ULONG_PTR)denyevent );
    printf( "ROW client own id | %s\n", buf );
    WriteFile( pipe, buf, strlen( buf ), &sent, NULL );
    for (;;)
    {
        char answer[64];

        memset( buf, 0, sizeof(buf) );
        if (!ReadFile( pipe, buf, sizeof(buf) - 1, &got, NULL ))
        {
            row_result( "ROW client reply", FALSE );
            break;
        }
        /* BWO-12: the server's commands on this process's event */
        if (!strcmp( buf, "set" )) snprintf( answer, sizeof(answer), "set %s", SetEvent( event ) ? "ok" : "error" );
        else if (!strcmp( buf, "reset" ))
            snprintf( answer, sizeof(answer), "reset %s", ResetEvent( event ) ? "ok" : "error" );
        else if (!strcmp( buf, "state" )) snprintf( answer, sizeof(answer), "wait %lu", WaitForSingleObject( event, 0 ) );
        else if (!strcmp( buf, "qreset" ))
            snprintf( answer, sizeof(answer), "reset %s", qfull && ResetEvent( qfull ) ? "ok" : "error" );
        else if (!strcmp( buf, "qstate" ))
            snprintf( answer, sizeof(answer), "wait %lu", qfull ? WaitForSingleObject( qfull, 0 ) : ~0ul );
        else
        {
            printf( "ROW client reply | %s\n", buf );
            break;
        }
        WriteFile( pipe, answer, strlen( answer ), &sent, NULL );
    }
    CloseHandle( pipe );
    if (event) CloseHandle( event );
    if (file) CloseHandle( file );
    if (rwfile) CloseHandle( rwfile );
    if (qevent) CloseHandle( qevent );
    if (qfull) CloseHandle( qfull );
    if (denyevent) CloseHandle( denyevent );
    if (token)
    {
        SetThreadToken( NULL, NULL );
        CloseHandle( token );
    }
    return 0;
}

int main( int argc, char **argv )
{
    setvbuf( stdout, NULL, _IONBF, 0 );
    if (argc >= 2 && !strcmp( argv[1], "noop" )) return 0;
    if (argc >= 3 && !strcmp( argv[1], "server" )) return do_server( argv[2] );
    if (argc >= 3 && !strcmp( argv[1], "client" )) return do_client( argv[2], argc >= 4 ? argv[3] : NULL );
    fprintf( stderr, "usage: see the source\n" );
    return 1;
}
