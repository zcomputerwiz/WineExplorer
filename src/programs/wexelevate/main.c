/*
 * The elevation broker, the AppInfo role (docs/ELEVATION_BOUNDARY_PLAN.md D3, docs/ELEVATION_BROKER_WORKORDER.md).
 *
 * A LocalSystem service (so it holds SeTcbPrivilege through the system role) that starts processes with the
 * full half of an administrator's token on behalf of a caller. It listens on \\.\pipe\wexelevate; every connection
 * is one independent request (wexelevate.h). It
 *  - takes the caller's identity from the server (the process that opened the pipe), never from the request;
 *  - freezes the request: opens the image, records its volume, file index, size, time and SHA-256, and checks all of
 *    them again at the launch;
 *  - holds a Linux read lease on the image from before the hash until the elevated process exits (wexhost's
 *    WexLease*): a writer who opens the file makes the pending request fail with ERROR_FILE_CORRUPT, or ends the
 *    running elevated process (only that process) and then goes on;
 *  - gives the request a random single-use id, which is destroyed when the request ends, fails or the caller exits;
 *  - asks for approval as ConsentPromptBehaviorAdmin says, as on Windows: 2, 4 and 5 (and any other value, or none)
 *    click consent in the consent window, which runs on the secure desktop WinSta0\Winlogon (always for 2,
 *    PromptOnSecureDesktop for the others, default 1) that this service makes with a SYSTEM-only descriptor; 0 no
 *    prompt; 1 and 3 (credentials) fail closed until the password can be verified. A build with WEXELEVATE_TEST_APPROVAL calls a
 *    stub program for a request with no policy value, which exists in the test harness only. In Safe Mode there
 *    is no prompt: User Account Control is off there, as on Windows;
 *  - gets the linked full token of the caller's token as a primary token (it can, as the system role), creates
 *    the process with the caller as its parent and duplicates the process handle into the caller.
 * A standard user, or a caller that is elevated already, gets ERROR_NOT_SUPPORTED. If the service does not run
 * as SYSTEM (no launcher: the prefix is user-writable) every request gets ERROR_NOT_SUPPORTED.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsvc.h>
#include <sddl.h>
#include <userenv.h>
#include <bcrypt.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "wexelevate.h"
#include "wexpreg.h"

#ifndef NT_SUCCESS
#define NT_SUCCESS(s) ((LONG)(s) >= 0)
#endif

#ifdef WEXELEVATE_TEST_APPROVAL
#include <stdio.h>
#include "e1s.h"
#include "e1s6_protocol.h"
#define E1S_AUDIT(site) fprintf( stderr, "E1S6_DENY broker site=%s\n", site )
#else
#define E1S_AUDIT(site) do {} while (0)
#endif

#ifdef WEXELEVATE_E1S18
/* The standard-user path (lab): its units share these services of main.c (broker_internal.h). */
#include "broker_internal.h"
#define BROKER_SHARED
#define BROKER_SHARED_INLINE
#else
#define BROKER_SHARED static
/* a helper the shipping build has at one call site: inlined there, as the code stood before it was shared */
#define BROKER_SHARED_INLINE static inline __attribute__((always_inline))
#endif

#define MAX_REQUESTS      32   /* pending at once */
#define MAX_PER_CALLER    4
#define READ_TIMEOUT      10000
#define APPROVAL_TIMEOUT  120000

#ifdef WEXELEVATE_TEST_APPROVAL
/* Test harness only. The stub gets the request id and the image path, and exits with 0 to approve. */
#define TEST_STUB L"C:\\windows\\system32\\wexelevate_stub.exe"
/* Test harness only: the consent program built with a hook that lets the harness answer without input events
 * (a copy of consent.exe under another name, because Wine loads a system32 program that has a builtin twin from
 * the builtin directory), and a shorter timeout for the timeout probe. */
#define CONSENT_EXE L"consent_test.exe"
#else
#define CONSENT_EXE L"consent.exe"
#endif

#include "wexelevate_request.h"
#include "cred_record.h"   /* B278: the S1 answer record, for click consent too */
#include "wine/wex_pipe.h"
#include <stdio.h>

/* B155: plain stderr, so the file still builds standalone with mingw (no wine/debug.h). B278: the test build also
 * appends each line to the harness's hook directory, which the harness keeps when a section fails (the service's
 * stderr is not kept). */
#include <stdarg.h>
#ifdef WEXELEVATE_TEST_APPROVAL
#define CONSENT_LOG_FILE L"Z:\\tmp\\wexelev\\broker.log"
#endif

static void __attribute__((format(printf, 2, 3))) consent_log( ULONGLONG id, const char *format, ... )
{
    char line[1024];
    va_list args;
    int n, m;

    n = snprintf( line, sizeof(line), "wexelevate: request %08lx%08lx: ", (DWORD)(id >> 32), (DWORD)id );
    if (n < 0 || n >= (int)sizeof(line)) return;
    va_start( args, format );
    m = vsnprintf( line + n, sizeof(line) - n, format, args );
    va_end( args );
    if (m < 0) return;
    if (m >= (int)sizeof(line) - n) m = sizeof(line) - n - 1;
    fputs( line, stderr );
#ifdef CONSENT_LOG_FILE
    {
        HANDLE file = CreateFileW( CONSENT_LOG_FILE, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                   OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
        char timed[sizeof(line) + 16];
        SYSTEMTIME now;
        DWORD done;

        if (file != INVALID_HANDLE_VALUE)
        {
            /* B278: when, to compare with the times of the consent windows' files */
            GetLocalTime( &now );
            n = snprintf( timed, sizeof(timed), "%02u:%02u:%02u.%03u %.*s", now.wHour, now.wMinute, now.wSecond,
                          now.wMilliseconds, n + m, line );
            WriteFile( file, timed, n, &done, NULL );
            CloseHandle( file );
        }
    }
#endif
}
#define CONSENT_LOG(req, ...) consent_log( (req)->id, __VA_ARGS__ )

#ifdef WEXELEVATE_E1S18
const WCHAR wexelevate_consent_exe[] = CONSENT_EXE;
#endif

static SERVICE_STATUS_HANDLE status_handle;
BROKER_SHARED HANDLE stop_event;
static BOOL system_role;  /* running as SYSTEM with SeTcbPrivilege enabled */
BROKER_SHARED CRITICAL_SECTION table_cs;
static struct request *table[MAX_REQUESTS];
static LONG active_threads;

/* the secure desktop (docs/ELEVATION_SECURE_DESKTOP_WORKORDER.md): WinSta0\Winlogon, made by this service with a
 * descriptor that admits SYSTEM only; the input returns to the user's Default desktop (looked up again each time: a
 * desktop that Wine closed and made again is another object) */
static HDESK secure_desktop, saved_input;
static CRITICAL_SECTION secure_cs;
static LONG secure_users;                      /* consent windows on the secure desktop now */
static BOOL secure_failed;                     /* the desktop could not be made safely: no prompt on it, ever */

/* ---- the read lease on the image (wexhost's Unix side) ---------------------------------------------------------- */

static DWORD (WINAPI *pLeaseTake)( HANDLE, HANDLE, UINT64 * );
BROKER_SHARED DWORD (WINAPI *pLeaseArm)( UINT64, DWORD );
static DWORD (WINAPI *pLeaseRelease)( UINT64, BOOL * );

static BOOL load_wexhost(void)
{
    WCHAR path[MAX_PATH + 16];
    HMODULE mod;
    UINT len = GetSystemDirectoryW( path, MAX_PATH );

    if (!len || len >= MAX_PATH) return FALSE;
    lstrcpyW( path + len, L"\\wexhost.dll" );
    if (!(mod = LoadLibraryW( path ))) return FALSE;
    pLeaseTake = (void *)GetProcAddress( mod, "WexLeaseTake" );
    pLeaseArm = (void *)GetProcAddress( mod, "WexLeaseArm" );
    pLeaseRelease = (void *)GetProcAddress( mod, "WexLeaseRelease" );
    return pLeaseTake && pLeaseArm && pLeaseRelease;
}

/* the lease lives as long as the elevated process: this thread gives it up when the process has exited */
struct guard { UINT64 lease, doc_lease; HANDLE event, doc_event, process; };

static DWORD WINAPI guard_thread( void *param )
{
    struct guard *g = param;

    WaitForSingleObject( g->process, INFINITE );
    pLeaseRelease( g->lease, NULL );
    CloseHandle( g->event );
    if (g->doc_lease) pLeaseRelease( g->doc_lease, NULL );
    if (g->doc_event) CloseHandle( g->doc_event );
    CloseHandle( g->process );
    free( g );
    return 0;
}

/* the guard takes over the lease and the process handle; on failure the caller still owns them */
BROKER_SHARED BOOL start_guard( struct request *req, HANDLE process )
{
    struct guard *g = malloc( sizeof(*g) );
    HANDLE thread;

    if (!g) return FALSE;
    g->lease = req->lease;
    g->event = req->lease_event;
    g->doc_lease = req->doc_lease;
    g->doc_event = req->doc_event;
    g->process = process;
    if (!(thread = CreateThread( NULL, 0, guard_thread, g, 0, NULL )))
    {
        free( g );
        return FALSE;
    }
    CloseHandle( thread );
    req->lease = 0;
    req->lease_event = NULL;
    req->doc_lease = 0;
    req->doc_event = NULL;
    return TRUE;
}

/* ---- the table of requests ----------------------------------------------------------------------------------- */

/* 0 when the generator fails: the request is then denied, never given a predictable id */
static ULONGLONG random_id(void)
{
    ULONGLONG id = 0;

    if (!NT_SUCCESS(BCryptGenRandom( NULL, (UCHAR *)&id, sizeof(id), BCRYPT_USE_SYSTEM_PREFERRED_RNG ))) return 0;
    return id;
}

/* put a request into the table; fails with ERROR_BUSY at the limits, and with ERROR_GEN_FAILURE when no random id
 * can be generated */
static DWORD table_add( struct request *req )
{
    DWORD err = ERROR_BUSY, i, j, tries, same = 0;

    EnterCriticalSection( &table_cs );
    for (i = 0; i < MAX_REQUESTS; i++) if (table[i] && table[i]->caller_pid == req->caller_pid) same++;
    if (same < MAX_PER_CALLER)
    {
        for (i = 0; i < MAX_REQUESTS; i++)
        {
            if (table[i]) continue;
            /* A correlation id is not authority, but it must still be unique
             * among live requests. Bound retries; RNG failure always denies. */
            for (tries = 0; tries < MAX_REQUESTS; ++tries)
            {
                req->id = random_id();
                if (!req->id) break;
                for (j = 0; j < MAX_REQUESTS; ++j) if (table[j] && table[j]->id == req->id) break;
                if (j == MAX_REQUESTS) break;
            }
            if (!req->id || tries == MAX_REQUESTS)
            {
                err = ERROR_GEN_FAILURE;
                break;
            }
            table[i] = req;
            req->live = 1;
            err = ERROR_SUCCESS;
            break;
        }
    }
    LeaveCriticalSection( &table_cs );
    return err;
}

/* Single use; retain the occupied slot/id until cleanup so a consumed request
 * still in launch preparation cannot collide with a newly admitted request. */
static BOOL table_consume( struct request *req )
{
    BOOL found = FALSE;
    DWORD i;

    EnterCriticalSection( &table_cs );
    for (i = 0; i < MAX_REQUESTS; i++)
    {
        if (table[i] != req || !req->live || table[i]->id != req->id) continue;
        found = TRUE;
        req->live = 0;
        break;
    }
    LeaveCriticalSection( &table_cs );
    return found;
}

static void table_remove( struct request *req )
{
    DWORD i;

    EnterCriticalSection( &table_cs );
    for (i = 0; i < MAX_REQUESTS; i++) if (table[i] == req) table[i] = NULL;
    req->live = 0;
    req->id = 0;
    LeaveCriticalSection( &table_cs );
}

static void free_request( struct request *req )
{
    table_remove( req );
    if (req->lease) pLeaseRelease( req->lease, NULL );
    if (req->lease_event) CloseHandle( req->lease_event );
    if (req->image_file != INVALID_HANDLE_VALUE) CloseHandle( req->image_file );
    if (req->doc_lease) pLeaseRelease( req->doc_lease, NULL );
    if (req->doc_event) CloseHandle( req->doc_event );
    if (req->doc_file) CloseHandle( req->doc_file );
    free( req->doc );
    if (req->caller_token) CloseHandle( req->caller_token );
    if (req->caller) CloseHandle( req->caller );
    free( req->image );
    free( req->cmdline );
    free( req->cwd );
    free( req->env );
    free( req );
}

/* ---- pipe I/O with a timeout --------------------------------------------------------------------------------- */

/* wex_pipe.h's I/O, ended by the service's stop as well; a timeout gives ERROR_TIMEOUT, a stop
 * ERROR_OPERATION_ABORTED, any other failure is audited (pipe-io) */
BROKER_SHARED DWORD pipe_io( HANDLE pipe, void *buf, DWORD size, BOOL write, DWORD timeout, DWORD *done )
{
    HANDLE event;
    DWORD err;

    *done = 0;
    if (!(event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    { err = GetLastError(); E1S_AUDIT( "pipe-create-event" ); return err; }
    err = wex_pipe_io_until( pipe, write, buf, size, done, event, timeout, stop_event );
    if (err && err != ERROR_TIMEOUT && err != ERROR_OPERATION_ABORTED) E1S_AUDIT( "pipe-io" );
    CloseHandle( event );
    return err;
}

/* ---- the caller ---------------------------------------------------------------------------------------------- */

static BOOL token_user_sid( HANDLE token, BYTE *buf, DWORD size )
{
    DWORD len;
    ULONG_PTR offset;
    SID *sid;

    if (!GetTokenInformation( token, TokenUser, buf, size, &len ) || len > size || len < sizeof(TOKEN_USER))
        return FALSE;
    sid = ((TOKEN_USER *)buf)->User.Sid;
    if ((ULONG_PTR)sid < (ULONG_PTR)buf) return FALSE;
    offset = (ULONG_PTR)sid - (ULONG_PTR)buf;
    if (offset > len || len - offset < FIELD_OFFSET( SID, SubAuthority )) return FALSE;
    if (sid->SubAuthorityCount > SID_MAX_SUB_AUTHORITIES ||
        len - offset - FIELD_OFFSET( SID, SubAuthority ) < sid->SubAuthorityCount * sizeof(DWORD)) return FALSE;
    return IsValidSid( sid );
}

static BOOL token_is_system_with_tcb(void)
{
    BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE], privs[1024];
    PSID system_sid = NULL;
    HANDLE token;
    DWORD len, i;
    BOOL ret = FALSE;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    if (ConvertStringSidToSidW( L"S-1-5-18", &system_sid ))
    {
        if (token_user_sid( token, user, sizeof(user) ) && EqualSid( ((TOKEN_USER *)user)->User.Sid, system_sid ) &&
            GetTokenInformation( token, TokenPrivileges, privs, sizeof(privs), &len ))
        {
            TOKEN_PRIVILEGES *p = (TOKEN_PRIVILEGES *)privs;
            LUID tcb;

            if (LookupPrivilegeValueW( NULL, L"SeTcbPrivilege", &tcb ))
                for (i = 0; i < p->PrivilegeCount; i++)
                    if (p->Privileges[i].Luid.LowPart == tcb.LowPart && p->Privileges[i].Luid.HighPart == tcb.HighPart &&
                        (p->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED)) ret = TRUE;
        }
        LocalFree( system_sid );
    }
    CloseHandle( token );
    return ret;
}

/* Private native-layout ABI from wine/include/winternl.h, mirrored here so the lab broker can also be built
 * against the external SDK. Keep field order/types and constants in sync with WEX_PIPE_CALLER_BINDING. */
#define PIPE_BINDING_VERSION      1
#define PIPE_WRITER_VALID         0x0001
#define PIPE_WRITER_TOKEN_CURRENT 0x0004
struct pipe_caller_binding
{
    ULONG Size;
    ULONG Version;
    HANDLE Process;
    HANDLE Token;
    HANDLE WriterProcess;
    HANDLE WriterToken;
    ULONG Pid;
    LARGE_INTEGER StartTime;
    LUID TokenId;
    LUID ModifiedId;
    LUID WriterTokenId;
    LUID WriterModifiedId;
    BOOL Impersonated;
    BOOL TokenCurrent;
    ULONG WriterFlags;
};

/* E1-S3: compare retained objects and versions at open, consumed write and query.
 * The Ex export and exact capability/version checks make older implementations deny. */
static BOOL token_stats( HANDLE token, TOKEN_STATISTICS *stats )
{
    DWORD len;
    return GetTokenInformation( token, TokenStatistics, stats, sizeof(*stats), &len ) && len == sizeof(*stats);
}

static BOOL same_luid( LUID a, LUID b )
{
    return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
}

/* capture only once, after consuming the one request message. Every later call
 * queries that same retained opener AND consumed writer; never a fresh read. */
BROKER_SHARED DWORD check_binding( struct request *req, DWORD pid, HANDLE pipe_token, BOOL capture )
{
    struct pipe_caller_binding binding = { .Size = sizeof(binding) };
    TOKEN_STATISTICS primary, pipe;
    BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    HANDLE current = NULL, impersonation = NULL;
    DWORD err = ERROR_ACCESS_DENIED, sid1 = 0, sid2 = 0, len;
    HMODULE ntdll = GetModuleHandleW( L"ntdll.dll" ), kb = GetModuleHandleW( L"kernelbase.dll" );
    NTSTATUS (WINAPI *query)( HANDLE, struct pipe_caller_binding * ) =
        ntdll ? (void *)GetProcAddress( ntdll, "NtQueryWexPipeCallerBindingEx" ) : NULL;
    BOOL (WINAPI *compare)( HANDLE, HANDLE ) = kb ? (void *)GetProcAddress( kb, "CompareObjectHandles" ) : NULL;

    /* In particular, a failed RevertToSelf must never reach authorization. */
    if (OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &impersonation ))
    {
        CloseHandle( impersonation );
        E1S_AUDIT( "binding-broker-impersonating" );
        return ERROR_ACCESS_DENIED;
    }
    if (GetLastError() != ERROR_NO_TOKEN) { E1S_AUDIT( "binding-thread-token-query" ); return ERROR_ACCESS_DENIED; }
    if (!query || !compare) { E1S_AUDIT( "binding-missing-export" ); return ERROR_NOT_SUPPORTED; }
    if (!NT_SUCCESS(query( req->pipe, &binding ))) { E1S_AUDIT( "binding-server-query" ); return ERROR_ACCESS_DENIED; }

#define CHECK_BINDING(c, site) do { if (!(c)) { E1S_AUDIT( site ); goto done; } } while (0)
    CHECK_BINDING( binding.Size == sizeof(binding) && binding.Version == PIPE_BINDING_VERSION, "binding-version" );
    CHECK_BINDING( binding.Pid == pid, "binding-pid" );
    CHECK_BINDING( WaitForSingleObject( req->caller, 0 ) == WAIT_TIMEOUT, "binding-caller-live" );
    CHECK_BINDING( !binding.Impersonated, "binding-opener-impersonated" );
    CHECK_BINDING( binding.TokenCurrent, "binding-opener-current" );
    CHECK_BINDING( binding.WriterFlags == (PIPE_WRITER_VALID | PIPE_WRITER_TOKEN_CURRENT), "binding-writer-flags" );
    CHECK_BINDING( compare( binding.Process, req->caller ), "binding-opener-process" );
    CHECK_BINDING( compare( binding.Token, req->caller_token ), "binding-opener-token" );
    CHECK_BINDING( compare( binding.WriterProcess, binding.Process ), "binding-writer-process" );
    CHECK_BINDING( compare( binding.WriterToken, binding.Token ), "binding-writer-token" );
    CHECK_BINDING( OpenProcessToken( req->caller, TOKEN_QUERY, &current ), "binding-open-current" );
    CHECK_BINDING( compare( current, req->caller_token ), "binding-current-object" );
    CHECK_BINDING( same_luid( binding.WriterTokenId, binding.TokenId ), "binding-writer-token-id" );
    CHECK_BINDING( same_luid( binding.WriterModifiedId, binding.ModifiedId ), "binding-writer-modified-id" );
    CHECK_BINDING( token_stats( current, &primary ) && primary.TokenType == TokenPrimary, "binding-primary-statistics" );
    CHECK_BINDING( same_luid( primary.TokenId, binding.TokenId ), "binding-primary-token-id" );
    CHECK_BINDING( same_luid( primary.ModifiedId, binding.ModifiedId ), "binding-primary-modified-id" );
    CHECK_BINDING( primary.AuthenticationId.LowPart || primary.AuthenticationId.HighPart, "binding-authentication-id" );
    CHECK_BINDING( GetTokenInformation( req->caller_token, TokenSessionId, &sid1, sizeof(sid1), &len ) &&
                   len == sizeof(sid1), "binding-session" );
    CHECK_BINDING( token_user_sid( current, user, sizeof(user) ) && IsValidSid( ((TOKEN_USER *)user)->User.Sid ),
                   "binding-user-sid" );
    {
        PSID sid = ((TOKEN_USER *)user)->User.Sid;
        if (pipe_token && (!token_stats( pipe_token, &pipe ) || pipe.TokenType != TokenImpersonation ||
            pipe.ImpersonationLevel < SecurityIdentification || !same_luid( primary.AuthenticationId, pipe.AuthenticationId ) ||
            !GetTokenInformation( pipe_token, TokenSessionId, &sid2, sizeof(sid2), &len ) || len != sizeof(sid2) || sid1 != sid2))
        { E1S_AUDIT( "binding-pipe-token" ); goto done; }
        if (capture)
        {
            req->caller_stats = primary;
            req->caller_start = binding.StartTime;
            req->caller_session = sid1;
            req->caller_sid_len = GetLengthSid( sid );
            if (req->caller_sid_len > sizeof(req->caller_sid) ||
                !CopySid( sizeof(req->caller_sid), req->caller_sid, sid ))
            { E1S_AUDIT( "binding-copy-sid" ); goto done; }
        }
        else if (!same_luid( primary.TokenId, req->caller_stats.TokenId ) ||
                 !same_luid( primary.ModifiedId, req->caller_stats.ModifiedId ) ||
                 !same_luid( primary.AuthenticationId, req->caller_stats.AuthenticationId ) ||
                 sid1 != req->caller_session || binding.StartTime.QuadPart != req->caller_start.QuadPart ||
                 !EqualSid( sid, req->caller_sid )) { E1S_AUDIT( "binding-frozen-identity" ); goto done; }
        err = ERROR_SUCCESS;
    }
done:
#undef CHECK_BINDING
    if (current) CloseHandle( current );
    CloseHandle( binding.Process );
    CloseHandle( binding.Token );
    CloseHandle( binding.WriterProcess );
    CloseHandle( binding.WriterToken );
    return err;
}

/* Who is the caller: the process that opened the pipe, as the server recorded it (the request carries no
 * identity), with the token of that process. The user the pipe reports for the client thread must be the user of
 * the process. A caller that is a standard user or elevated already is not served here. */
static DWORD identify_caller( struct request *req )
{
    BYTE pipe_user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE], proc_user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    HANDLE thread_token = NULL;
    DWORD pid = 0, pid2 = 0, elevation, len, err;

    if (!GetNamedPipeClientProcessId( req->pipe, &pid ) || !pid) return ERROR_ACCESS_DENIED;
    if (!ImpersonateNamedPipeClient( req->pipe )) return ERROR_ACCESS_DENIED;
    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &thread_token ))
    {
        if (!RevertToSelf()) return ERROR_ACCESS_DENIED;
        return ERROR_ACCESS_DENIED;
    }
    if (!RevertToSelf())
    {
        CloseHandle( thread_token );
        return ERROR_ACCESS_DENIED;
    }
    if (!token_user_sid( thread_token, pipe_user, sizeof(pipe_user) ))
    {
        CloseHandle( thread_token );
        return ERROR_ACCESS_DENIED;
    }

    req->caller_pid = pid;
    if (!(req->caller = OpenProcess( PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_DUP_HANDLE |
                                     PROCESS_CREATE_PROCESS | SYNCHRONIZE, FALSE, pid ))) goto denied;
    if (!OpenProcessToken( req->caller, TOKEN_QUERY | TOKEN_DUPLICATE, &req->caller_token )) goto denied;
    if (!token_user_sid( req->caller_token, proc_user, sizeof(proc_user) ) ||
        !EqualSid( ((TOKEN_USER *)pipe_user)->User.Sid, ((TOKEN_USER *)proc_user)->User.Sid )) goto denied;
    /* the server's record of the opener must be this very process and token (E1-H2) */
    if ((err = check_binding( req, pid, thread_token, TRUE )))
    {
        CloseHandle( thread_token );
        return err;
    }
    CloseHandle( thread_token );
    /* the pid must still be the client's, and the process must not have gone away meanwhile */
    if (!GetNamedPipeClientProcessId( req->pipe, &pid2 ) || pid2 != pid || WaitForSingleObject( req->caller, 0 ) != WAIT_TIMEOUT)
        return ERROR_ACCESS_DENIED;
    if (!GetTokenInformation( req->caller_token, TokenElevationType, &elevation, sizeof(elevation), &len ) ||
        len != sizeof(elevation)) return ERROR_ACCESS_DENIED;
#ifdef WEXELEVATE_E1S18
    if (elevation == TokenElevationTypeDefault)
    {
        if (!e1s18_policy_enabled()) return ERROR_NOT_SUPPORTED;
        if (!e1s18_check_capabilities( req )) return ERROR_NOT_SUPPORTED;
        req->is_standard_user = TRUE;
        return ERROR_SUCCESS;
    }
#endif
    /* only the limited half of a split administrator token has something to elevate to */
    return elevation == TokenElevationTypeLimited ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
denied:
    CloseHandle( thread_token );
    return ERROR_ACCESS_DENIED;
}

/* ---- parsing and freezing ------------------------------------------------------------------------------------ */

static WCHAR *copy_string( const WCHAR *src, DWORD len )
{
    WCHAR *s = malloc( (len + 1) * sizeof(WCHAR) );

    if (!s) return NULL;
    memcpy( s, src, len * sizeof(WCHAR) );
    s[len] = 0;
    return s;
}

static BOOL has_nul( const WCHAR *s, DWORD len )
{
    DWORD i;
    for (i = 0; i < len; i++) if (!s[i]) return TRUE;
    return FALSE;
}

static DWORD parse_request( struct request *req, const BYTE *buf, DWORD size )
{
    const struct wexelevate_request *hdr = (const void *)buf;
    const WCHAR *data;
    ULONGLONG total;

    if (size < sizeof(*hdr) || hdr->magic != WEXELEVATE_MAGIC || hdr->version != WEXELEVATE_VERSION) return ERROR_INVALID_PARAMETER;
    if (hdr->flags & ~WEXELEVATE_FLAGS_MASK) return ERROR_INVALID_PARAMETER;
    if (!hdr->image_len || hdr->image_len > WEXELEVATE_MAX_PATH_CHARS || hdr->cmdline_len > WEXELEVATE_MAX_PATH_CHARS ||
        hdr->cwd_len > WEXELEVATE_MAX_PATH_CHARS || hdr->env_len > WEXELEVATE_MAX_ENV_CHARS) return ERROR_INVALID_PARAMETER;
    total = (ULONGLONG)hdr->image_len + hdr->cmdline_len + hdr->cwd_len + hdr->env_len;
    if (size != sizeof(*hdr) + total * sizeof(WCHAR)) return ERROR_INVALID_PARAMETER;
    if (!!(hdr->flags & WEXELEVATE_ENV_INHERIT) != !!hdr->env_len) return ERROR_INVALID_PARAMETER;

    data = (const WCHAR *)(hdr + 1);
    if (has_nul( data, hdr->image_len )) return ERROR_INVALID_PARAMETER;
    if (has_nul( data + hdr->image_len, hdr->cmdline_len )) return ERROR_INVALID_PARAMETER;
    if (has_nul( data + hdr->image_len + hdr->cmdline_len, hdr->cwd_len )) return ERROR_INVALID_PARAMETER;
    if (hdr->env_len)
    {
        const WCHAR *env = data + hdr->image_len + hdr->cmdline_len + hdr->cwd_len;
        if (hdr->env_len < 2 || env[hdr->env_len - 1] || env[hdr->env_len - 2]) return ERROR_INVALID_PARAMETER;
    }
    /* an absolute path with a drive letter, not relative to anything the broker has */
    if (hdr->image_len < 4 || !((data[0] >= 'A' && data[0] <= 'Z') || (data[0] >= 'a' && data[0] <= 'z')) ||
        data[1] != ':' || (data[2] != '\\' && data[2] != '/')) return ERROR_INVALID_PARAMETER;

    req->flags = hdr->flags;
    req->show = hdr->show;
    req->env_len = hdr->env_len;
    req->image = copy_string( data, hdr->image_len );
    req->cmdline = copy_string( data + hdr->image_len, hdr->cmdline_len );
    req->cwd = hdr->cwd_len ? copy_string( data + hdr->image_len + hdr->cmdline_len, hdr->cwd_len ) : NULL;
    if (hdr->env_len)
    {
        req->env = malloc( hdr->env_len * sizeof(WCHAR) );
        if (req->env) memcpy( req->env, data + hdr->image_len + hdr->cmdline_len + hdr->cwd_len, hdr->env_len * sizeof(WCHAR) );
    }
    if (!req->image || !req->cmdline || (hdr->cwd_len && !req->cwd) || (hdr->env_len && !req->env))
        return ERROR_NOT_ENOUGH_MEMORY;
    return ERROR_SUCCESS;
}

static DWORD hash_file( HANDLE file, BYTE *out )
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    BYTE *buf;
    DWORD got, err = ERROR_SUCCESS;
    LARGE_INTEGER zero = { 0 };

    if (!(buf = malloc( 65536 ))) return ERROR_NOT_ENOUGH_MEMORY;
    if (!SetFilePointerEx( file, zero, NULL, FILE_BEGIN ) ||
        !NT_SUCCESS(BCryptOpenAlgorithmProvider( &alg, BCRYPT_SHA256_ALGORITHM, NULL, 0 )) ||
        !NT_SUCCESS(BCryptCreateHash( alg, &hash, NULL, 0, NULL, 0, 0 ))) err = ERROR_GEN_FAILURE;
    while (!err)
    {
        if (!ReadFile( file, buf, 65536, &got, NULL ))
        { err = GetLastError(); E1S_AUDIT( "image-hash-read" ); }
        else if (!got) break;
        else if (!NT_SUCCESS(BCryptHashData( hash, buf, got, 0 ))) err = ERROR_GEN_FAILURE;
    }
    if (!err && !NT_SUCCESS(BCryptFinishHash( hash, out, 32, 0 ))) err = ERROR_GEN_FAILURE;
    if (hash) BCryptDestroyHash( hash );
    if (alg) BCryptCloseAlgorithmProvider( alg, 0 );
    free( buf );
    return err;
}

static BOOL same_file_info( const BY_HANDLE_FILE_INFORMATION *a, const BY_HANDLE_FILE_INFORMATION *b )
{
    return a->dwVolumeSerialNumber == b->dwVolumeSerialNumber && a->nFileIndexHigh == b->nFileIndexHigh &&
           a->nFileIndexLow == b->nFileIndexLow && a->nFileSizeHigh == b->nFileSizeHigh &&
           a->nFileSizeLow == b->nFileSizeLow && a->ftLastWriteTime.dwLowDateTime == b->ftLastWriteTime.dwLowDateTime &&
           a->ftLastWriteTime.dwHighDateTime == b->ftLastWriteTime.dwHighDateTime;
}

/* open the image by its path (no write or delete sharing for the others), record what it is */
static DWORD freeze_image( struct request *req )
{
    DWORD err;

    req->image_file = CreateFileW( req->image, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, NULL );
    if (req->image_file == INVALID_HANDLE_VALUE)
    { err = GetLastError(); E1S_AUDIT( "freeze-open-image" ); return err; }
    if (GetFileType( req->image_file ) != FILE_TYPE_DISK || !GetFileInformationByHandle( req->image_file, &req->info ) ||
        (req->info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    { E1S_AUDIT( "freeze-image-info" ); return ERROR_FILE_NOT_FOUND; }
    /* the lease first, then the hash: from here on the bytes cannot change without the broker noticing */
    if (!pLeaseTake) { E1S_AUDIT( "freeze-lease-export" ); return ERROR_FILE_SYSTEM_LIMITATION; }
    if (!(req->lease_event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    { err = GetLastError(); E1S_AUDIT( "freeze-lease-event" ); return err; }
    if ((err = pLeaseTake( req->image_file, req->lease_event, &req->lease )))
    {
        E1S_AUDIT( "freeze-lease-take" );
        /* The Unix side gives ERROR_NOT_SUPPORTED only when the image's file system gives no read leases (UDF, a
         * loop-mounted ISO). Reply with the broker's own value for that one case (wexelevate.h): the client maps
         * it back to ERROR_NOT_SUPPORTED for the program, and shell32 shows the user what to do (copy the program
         * to a local disk). The refusal and the error the program sees are unchanged. */
        if (err == ERROR_NOT_SUPPORTED) err = WEXELEVATE_E_NO_IMAGE_LEASE;
        return err;
    }
    if ((err = hash_file( req->image_file, req->hash )))
    { E1S_AUDIT( "freeze-image-hash" ); return err; }
    return ERROR_SUCCESS;
}

/* at the launch: the path leads to the file that was frozen, and it has not changed */
BROKER_SHARED DWORD verify_image( struct request *req )
{
    BY_HANDLE_FILE_INFORMATION now, held;
    BYTE hash[32];
    HANDLE file;
    DWORD err;

    file = CreateFileW( req->image, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) return ERROR_FILE_CORRUPT;
    if (!GetFileInformationByHandle( file, &now ) || !GetFileInformationByHandle( req->image_file, &held ) ||
        !same_file_info( &now, &req->info ) || !same_file_info( &held, &req->info ))
    {
        CloseHandle( file );
        return ERROR_FILE_CORRUPT;
    }
    err = hash_file( file, hash );
    CloseHandle( file );
    if (err) return err;
    return memcmp( hash, req->hash, sizeof(hash) ) ? ERROR_FILE_CORRUPT : ERROR_SUCCESS;
}

/* ---- approval ------------------------------------------------------------------------------------------------ */

/* ---- the package of an installer's request -------------------------------------------------------------------- */

/* The next argument of a command line, quotes removed; FALSE at the end. */
static BOOL next_arg( const WCHAR **p, WCHAR *out, DWORD size )
{
    const WCHAR *s = *p;
    BOOL quoted = FALSE;
    DWORD n = 0;

    while (*s == ' ' || *s == '\t') s++;
    if (!*s) return FALSE;
    for (; *s && (quoted || (*s != ' ' && *s != '\t')); s++)
    {
        if (*s == '"') { quoted = !quoted; continue; }
        if (n + 1 < size) out[n++] = *s;
    }
    out[n] = 0;
    *p = s;
    return TRUE;
}

/* The file that msiexec is told to work on: the package after /i, /package, /p, /update, /a, /x or /f, else the
 * patch of the property PATCH= (msiexec /i {product-code} PATCH=file, which MsiApplyPatch makes), as an absolute
 * path; NULL when there is none. Like Windows, which caches the package before it runs it, the broker holds this file
 * as it holds the image: it is what decides what the elevated msiexec runs, and the consent window shows what is in it. */
static WCHAR *doc_of( const struct request *req )
{
    const WCHAR *p = req->cmdline, *found = NULL;
    WCHAR arg[MAX_PATH], patch[MAX_PATH], *path;
    BOOL want = FALSE;
    DWORD len;

    if (req->installer == INSTALLER_WEXAPPX)
    {
        /* wexappx install [--development] [--all-users] PACKAGE: the last argument is the package, as wexappx reads it
         * (an option never is); anything else it can be asked to do names no file */
        BOOL install = FALSE;

        next_arg( &p, arg, MAX_PATH );   /* the program */
        if (!next_arg( &p, arg, MAX_PATH ) || wcscmp( arg, L"install" )) return NULL;
        install = TRUE;
        while (install && next_arg( &p, arg, MAX_PATH ))
        {
            if (arg[0] == '-') continue;
            found = arg;
            if (!next_arg( &p, patch, MAX_PATH )) break;   /* a second argument after the package: wexappx refuses it */
            return NULL;
        }
        if (!found) return NULL;
        patch[0] = 0;
        goto absolute;
    }
    if (req->installer != INSTALLER_MSIEXEC) return NULL;
    patch[0] = 0;
    next_arg( &p, arg, MAX_PATH );   /* the program */
    while (next_arg( &p, arg, MAX_PATH ))
    {
        if (arg[0] != '/' && arg[0] != '-')
        {
            if (want && arg[0] != '{') { found = arg; break; }
            want = FALSE;
            if (!patch[0] && !_wcsnicmp( arg, L"PATCH=", 6 ) && arg[6] && !wcschr( arg + 6, ';' ))
                lstrcpyW( patch, arg + 6 );
            continue;
        }
        want = !_wcsicmp( arg + 1, L"i" ) || !_wcsicmp( arg + 1, L"package" ) || !_wcsicmp( arg + 1, L"p" ) ||
               !_wcsicmp( arg + 1, L"update" ) || !_wcsicmp( arg + 1, L"a" ) || !_wcsicmp( arg + 1, L"x" ) ||
               ((arg[1] == 'f' || arg[1] == 'F') && _wcsicmp( arg + 1, L"forcerestart" ));
    }
    if (!found && patch[0]) found = patch;
    if (!found) return NULL;
absolute:
    if (found[0] && found[1] == ':' && (found[2] == '\\' || found[2] == '/')) path = _wcsdup( found );
    else
    {
        if (!req->cwd || !req->cwd[0]) return NULL;
        len = lstrlenW( req->cwd ) + lstrlenW( found ) + 2;
        if (!(path = malloc( len * sizeof(WCHAR) ))) return NULL;
        swprintf( path, len, L"%ls\\%ls", req->cwd, found );
    }
    /* without "." and "..": the consent window shows this path, and the elevated msiexec (in req->cwd) resolves the
     * same one; msi refuses any other package or patch (WEXELEVATE_DOC_PATH) */
    if (path)
    {
        WCHAR full[MAX_PATH];

        len = GetFullPathNameW( path, MAX_PATH, full, NULL );
        free( path );
        path = len && len < MAX_PATH ? _wcsdup( full ) : NULL;
    }
    return path;
}

/* Is this a request to run "wexappx install ..."? (Whatever follows, it is an install of a package file.) */
static BOOL wexappx_installs( const struct request *req )
{
    const WCHAR *p = req->cmdline;
    WCHAR arg[MAX_PATH];

    if (req->installer != INSTALLER_WEXAPPX) return FALSE;
    next_arg( &p, arg, MAX_PATH );   /* the program */
    return next_arg( &p, arg, MAX_PATH ) && !wcscmp( arg, L"install" );
}

/* The request runs the machine's own file at path, which has the bytes of the image the caller named: frozen in its place. */
static DWORD use_machine_image( struct request *req, const WCHAR *path )
{
    BYTE hash[32];
    WCHAR *image;
    DWORD err;

    if (!_wcsicmp( req->image, path )) return ERROR_SUCCESS;
    if (!(image = _wcsdup( path ))) return ERROR_NOT_ENOUGH_MEMORY;
    memcpy( hash, req->hash, sizeof(hash) );
    pLeaseRelease( req->lease, NULL );
    req->lease = 0;
    CloseHandle( req->lease_event );
    req->lease_event = NULL;
    CloseHandle( req->image_file );
    free( req->image );
    req->image = image;
    if ((err = freeze_image( req ))) return err;
    return memcmp( hash, req->hash, sizeof(hash) ) ? ERROR_FILE_CORRUPT : ERROR_SUCCESS;
}

/* Is the image one of the programs that install a package (req->installer)? Only the bytes say so: those of the machine's
 * system32 or syswow64 msiexec.exe or wexappx.exe, under whatever name (B63). A program that only has the name is an ordinary
 * program. A copy is replaced by the machine's own file, so that what runs lies where only an administrator writes, with its
 * DLLs. This is decided here only: the consent window is told (approve_consent).
 * A reference that exists but cannot be hashed fails the request: the broker cannot tell. Once, after freeze_image.
 * ponytail: an exact copy only; another build of msiexec is an ordinary program to the broker. */
static DWORD classify_installer( struct request *req )
{
    static const struct { enum installer installer; const WCHAR *path; } known[] =
    {
        { INSTALLER_MSIEXEC, L"\\system32\\msiexec.exe" },
        { INSTALLER_MSIEXEC, L"\\syswow64\\msiexec.exe" },
        { INSTALLER_WEXAPPX, L"\\system32\\wexappx.exe" },
        { INSTALLER_WEXAPPX, L"\\syswow64\\wexappx.exe" },
    };
    WCHAR path[MAX_PATH];
    BYTE hash[32];
    HANDLE file;
    DWORD err;
    UINT len, i;

    req->installer = INSTALLER_NONE;
    if (!(len = GetWindowsDirectoryW( path, MAX_PATH )) || len >= MAX_PATH - 32) return ERROR_PATH_NOT_FOUND;
    for (i = 0; i < ARRAYSIZE(known); i++)
    {
        lstrcpyW( path + len, known[i].path );
        file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
        if (file == INVALID_HANDLE_VALUE)
        {
            err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) continue;
            return err;
        }
        err = hash_file( file, hash );
        CloseHandle( file );
        if (err) return err;
        if (memcmp( hash, req->hash, sizeof(hash) )) continue;
        req->installer = known[i].installer;
        return use_machine_image( req, path );
    }
    return ERROR_SUCCESS;
}

/* Does this msiexec request register or unregister a DLL (/y, /z)? msiexec loads that DLL itself, outside msi, so
 * nothing would check it after the consent. Any argument that reads as /y or /z counts, also one msiexec would read
 * otherwise (a quoted or tab-separated one): refusing more than msiexec runs is safe. msiexec, which splits its
 * command line otherwise (""/y is two arguments there), refuses them too when the broker started it. */
static BOOL msiexec_registers_dll( const struct request *req )
{
    const WCHAR *p = req->cmdline;
    WCHAR arg[MAX_PATH];

    next_arg( &p, arg, MAX_PATH );   /* the program */
    while (next_arg( &p, arg, MAX_PATH ))
        if ((arg[0] == '/' || arg[0] == '-') && (!_wcsicmp( arg + 1, L"y" ) || !_wcsicmp( arg + 1, L"z" )))
            return TRUE;
    return FALSE;
}

/* open the package (no write sharing), take the lease, record the hash; a file system that gives no leases is
 * read-only media (UDF), where nobody can write: the hash then stands alone */
static DWORD freeze_doc( struct request *req )
{
    DWORD err;

    if ((err = classify_installer( req ))) { E1S_AUDIT( "freeze-doc-installer-identity" ); return err; }
    if (req->installer == INSTALLER_MSIEXEC && msiexec_registers_dll( req )) { E1S_AUDIT( "freeze-doc-msiexec-dll" ); return ERROR_INVALID_PARAMETER; }
    if (!(req->doc = doc_of( req )))
    {
        /* a package install that names no file the broker can hold would run unchecked: refused. msiexec with no
         * package read here (a product code, or a form doc_of does not read: /iX, /j, a long path) still runs: its
         * environment says the broker froze nothing (env_with_doc), and msi then opens only the Installer cache's
         * packages (B63) */
        if (wexappx_installs( req )) { E1S_AUDIT( "freeze-doc-wexappx" ); return ERROR_INVALID_PARAMETER; }
        return ERROR_SUCCESS;
    }
    req->doc_file = CreateFileW( req->doc, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, NULL );
    if (req->doc_file == INVALID_HANDLE_VALUE)
    { err = GetLastError(); req->doc_file = NULL; E1S_AUDIT( "freeze-open-doc" ); return err; }
    if (GetFileType( req->doc_file ) != FILE_TYPE_DISK || !GetFileInformationByHandle( req->doc_file, &req->doc_info ) ||
        (req->doc_info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    { E1S_AUDIT( "freeze-doc-info" ); return ERROR_FILE_NOT_FOUND; }
    if (!pLeaseTake) { E1S_AUDIT( "freeze-doc-lease-export" ); return ERROR_FILE_SYSTEM_LIMITATION; }
    if (!(req->doc_event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    { err = GetLastError(); E1S_AUDIT( "freeze-doc-event" ); return err; }
    if ((err = pLeaseTake( req->doc_file, req->doc_event, &req->doc_lease )))
    {
        if (err != ERROR_NOT_SUPPORTED) { E1S_AUDIT( "freeze-doc-lease-take" ); return err; }
        CloseHandle( req->doc_event );
        req->doc_event = NULL;
        req->doc_lease = 0;
    }
    if ((err = hash_file( req->doc_file, req->doc_hash ))) E1S_AUDIT( "freeze-doc-hash" );
    return err;
}

/* at the launch: the path still leads to the file that was frozen, which has not changed */
static DWORD verify_doc( struct request *req )
{
    BY_HANDLE_FILE_INFORMATION now, held;
    BYTE hash[32];
    HANDLE file;
    DWORD err;

    if (!req->doc_file) return ERROR_SUCCESS;
    if (req->doc_event && WaitForSingleObject( req->doc_event, 0 ) != WAIT_TIMEOUT) return ERROR_FILE_CORRUPT;
    file = CreateFileW( req->doc, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) return ERROR_FILE_CORRUPT;
    if (!GetFileInformationByHandle( file, &now ) || !GetFileInformationByHandle( req->doc_file, &held ) ||
        !same_file_info( &now, &req->doc_info ) || !same_file_info( &held, &req->doc_info ))
    {
        CloseHandle( file );
        return ERROR_FILE_CORRUPT;
    }
    err = hash_file( file, hash );
    CloseHandle( file );
    if (err) return err;
    return memcmp( hash, req->doc_hash, sizeof(hash) ) ? ERROR_FILE_CORRUPT : ERROR_SUCCESS;
}

#define POLICY_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System"

/* The consent policy (writable by administrators only while elevation is enforced): ConsentPromptBehaviorAdmin as
 * Windows reads it (wexpreg.h, wex_consent_admin_value): 0 to 5, anything else is the default 5. Windows' 5 also
 * auto-elevates its own signed programs that ask for it; that is not implemented (a known source of UAC bypasses).
 * Returns the value in effect; *absent says whether the value was missing. */
static DWORD consent_admin_policy( BOOL *absent )
{
    DWORD value = 0, size = sizeof(value), err;

    err = RegGetValueW( HKEY_LOCAL_MACHINE, POLICY_KEY, L"ConsentPromptBehaviorAdmin", RRF_RT_REG_DWORD, NULL, &value, &size );
    *absent = err == ERROR_FILE_NOT_FOUND;
    return wex_consent_admin_value( value, !err );   /* another type is no value: the default, as on Windows */
}

/* PromptOnSecureDesktop: 1 when absent. Only a DWORD 0 puts the prompt on the user's desktop. */
static BOOL prompt_on_secure_desktop(void)
{
    DWORD value = 1, size = sizeof(value);

    if (RegGetValueW( HKEY_LOCAL_MACHINE, POLICY_KEY, L"PromptOnSecureDesktop", RRF_RT_REG_DWORD, NULL, &value, &size ))
        return TRUE;
    return value != 0;
}

/* ---- the secure desktop ---------------------------------------------------------------------------------- */

/* Create WinSta0\Winlogon before anything that a user controls can, with a descriptor that names SYSTEM only (not
 * ReactOS' Administrators ACE: its STANDARD_RIGHTS_REQUIRED lets administrators rewrite the descriptor), and a handle
 * that no child inherits. The server reserves the name for the system role; this also fails closed when the desktop
 * existed already or its descriptor reads back as anything else. */
static DWORD check_secure_descriptor( HDESK desk )
{
    SECURITY_DESCRIPTOR *sd;
    SECURITY_INFORMATION info = DACL_SECURITY_INFORMATION;
    DWORD size = 0, err = ERROR_ACCESS_DENIED;
    ACL *dacl;
    BOOL present, defaulted;
    ACCESS_ALLOWED_ACE *ace;

    GetUserObjectSecurity( desk, &info, NULL, 0, &size );
    if (!size || !(sd = malloc( size ))) return ERROR_NOT_ENOUGH_MEMORY;
    if (GetUserObjectSecurity( desk, &info, sd, size, &size ) &&
        GetSecurityDescriptorDacl( sd, &present, &dacl, &defaulted ) && present && dacl &&
        dacl->AceCount == 1 && GetAce( dacl, 0, (void **)&ace ) && ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
        IsWellKnownSid( (SID *)&ace->SidStart, WinLocalSystemSid ) && (ace->Mask & (GENERIC_ALL | DESKTOP_SWITCHDESKTOP)))
        err = ERROR_SUCCESS;
    free( sd );
    return err;
}

#ifdef WEXELEVATE_TEST_APPROVAL
/* Test harness only: HKLM\Software\WineExplorer\ElevationTest "SecureDesktopTest" = 1 makes this broker create
 * Winlogon with an open descriptor first (the broker must refuse a desktop that existed before it), 2 makes it use an
 * open descriptor itself (it must refuse a descriptor that reads back wider than SYSTEM only). */
static DWORD secure_desktop_test(void)
{
    DWORD value = 0, size = sizeof(value);

    RegGetValueW( HKEY_LOCAL_MACHINE, L"Software\\WineExplorer\\ElevationTest", L"SecureDesktopTest", RRF_RT_REG_DWORD, NULL,
                  &value, &size );
    return value;
}

#ifndef PROC_THREAD_ATTRIBUTE_HANDLE_LIST
#define PROC_THREAD_ATTRIBUTE_HANDLE_LIST 0x00020002
#endif

struct r8_reap_ctx
{
    HANDLE process;
    HANDLE thread;
    HANDLE to_d_write;
    HANDLE from_d_read;
};

static DWORD WINAPI r8_reap_thread( void *arg )
{
    struct r8_reap_ctx *ctx = (struct r8_reap_ctx *)arg;
    if (ctx)
    {
        WaitForSingleObject( ctx->process, INFINITE );
        CloseHandle( ctx->process );
        if (ctx->thread) CloseHandle( ctx->thread );
        if (ctx->to_d_write) CloseHandle( ctx->to_d_write );
        if (ctx->from_d_read) CloseHandle( ctx->from_d_read );
        free( ctx );
    }
    return 0;
}

static void r8_dialog_test(void)
{
    DWORD mode = 0, size = sizeof(mode);
    WCHAR image[MAX_PATH], args[512], result_path[MAX_PATH], cmd[2048];
    DWORD img_size = sizeof(image), args_size = sizeof(args), res_size = sizeof(result_path);
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    HANDLE to_d_read = NULL, to_d_write = NULL;
    HANDLE from_d_read = NULL, from_d_write = NULL;
    HANDLE child_in = NULL, child_out = NULL;
    STARTUPINFOEXW si;
    PROCESS_INFORMATION pi;
    SIZE_T attr_size = 0;
    BOOL b_inherit = FALSE;
    DWORD flags = 0;
    BOOL ok;
    DWORD create_error, child_pid;
    HANDLE hfile;
    char res_buf[128];
    DWORD written = 0;
    int len;

    if (RegGetValueW( HKEY_LOCAL_MACHINE, L"Software\\WineExplorer\\ElevationTest",
                      L"R8DialogTest", RRF_RT_REG_DWORD, NULL, &mode, &size ) ||
        (mode != 1 && mode != 2 && mode != 3))
        return;

    image[0] = 0;
    if (RegGetValueW( HKEY_LOCAL_MACHINE, L"Software\\WineExplorer\\ElevationTest",
                      L"R8DialogImage", RRF_RT_REG_SZ, NULL, image, &img_size ) || !image[0])
        return;

    args[0] = 0;
    RegGetValueW( HKEY_LOCAL_MACHINE, L"Software\\WineExplorer\\ElevationTest",
                  L"R8DialogArgs", RRF_RT_REG_SZ, NULL, args, &args_size );

    result_path[0] = 0;
    if (RegGetValueW( HKEY_LOCAL_MACHINE, L"Software\\WineExplorer\\ElevationTest",
                      L"R8DialogResult", RRF_RT_REG_SZ, NULL, result_path, &res_size ) || !result_path[0])
        return;

    if (!CreatePipe( &to_d_read, &to_d_write, &sa, 0 ) ||
        !CreatePipe( &from_d_read, &from_d_write, &sa, 0 ))
    {
        if (to_d_read) CloseHandle( to_d_read );
        if (to_d_write) CloseHandle( to_d_write );
        if (from_d_read) CloseHandle( from_d_read );
        if (from_d_write) CloseHandle( from_d_write );
        return;
    }

    if (mode == 1)
    {
        DuplicateHandle( GetCurrentProcess(), to_d_read, GetCurrentProcess(), &child_in,
                         FILE_GENERIC_READ, TRUE, 0 );
        CloseHandle( to_d_read );
        to_d_read = NULL;
        DuplicateHandle( GetCurrentProcess(), from_d_write, GetCurrentProcess(), &child_out,
                         FILE_GENERIC_WRITE, TRUE, 0 );
        CloseHandle( from_d_write );
        from_d_write = NULL;
    }
    else if (mode == 2)
    {
        child_in = to_d_read;
        to_d_read = NULL;
        child_out = from_d_write;
        from_d_write = NULL;
        SetHandleInformation( child_in, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT );
        SetHandleInformation( child_out, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT );
    }
    else /* mode == 3 */
    {
        child_in = to_d_read;
        to_d_read = NULL;
        child_out = from_d_write;
        from_d_write = NULL;
    }

    if (args[0])
        _snwprintf( cmd, sizeof(cmd) / sizeof(cmd[0]), L"\"%s\" %s /in %lu /out %lu",
                    image, args, (DWORD)(ULONG_PTR)child_in, (DWORD)(ULONG_PTR)child_out );
    else
        _snwprintf( cmd, sizeof(cmd) / sizeof(cmd[0]), L"\"%s\" /in %lu /out %lu",
                    image, (DWORD)(ULONG_PTR)child_in, (DWORD)(ULONG_PTR)child_out );

    memset( &si, 0, sizeof(si) );
    memset( &pi, 0, sizeof(pi) );

    if (mode == 1 || mode == 2)
    {
        HANDLE inherit_handles[2];
        si.StartupInfo.cb = sizeof(si);
        b_inherit = TRUE;
        flags = EXTENDED_STARTUPINFO_PRESENT;
        InitializeProcThreadAttributeList( NULL, 1, 0, &attr_size );
        if (attr_size)
        {
            si.lpAttributeList = malloc( attr_size );
            if (si.lpAttributeList && InitializeProcThreadAttributeList( si.lpAttributeList, 1, 0, &attr_size ))
            {
                inherit_handles[0] = child_in;
                inherit_handles[1] = child_out;
                UpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                           inherit_handles, sizeof(inherit_handles), NULL, NULL );
            }
        }
    }
    else
    {
        si.StartupInfo.cb = sizeof(si.StartupInfo);
        b_inherit = FALSE;
        flags = 0;
    }

    ok = CreateProcessW( NULL, cmd, NULL, NULL, b_inherit, flags, NULL, NULL,
                         &si.StartupInfo, &pi );
    create_error = ok ? 0 : GetLastError();
    child_pid = ok ? pi.dwProcessId : 0;

    if (si.lpAttributeList)
    {
        DeleteProcThreadAttributeList( si.lpAttributeList );
        free( si.lpAttributeList );
    }

    if (child_in) CloseHandle( child_in );
    if (child_out) CloseHandle( child_out );

    hfile = CreateFileW( result_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, NULL );
    if (hfile != INVALID_HANDLE_VALUE)
    {
        len = snprintf( res_buf, sizeof(res_buf), "create_error=%lu\r\npid=%lu\r\n",
                        (unsigned long)create_error, (unsigned long)child_pid );
        if (len > 0) WriteFile( hfile, res_buf, len, &written, NULL );
        CloseHandle( hfile );
    }

    if (ok)
    {
        struct r8_reap_ctx *ctx = malloc( sizeof(*ctx) );
        if (ctx)
        {
            HANDLE t;
            ctx->process = pi.hProcess;
            ctx->thread = pi.hThread;
            ctx->to_d_write = to_d_write;
            ctx->from_d_read = from_d_read;
            t = CreateThread( NULL, 0, r8_reap_thread, ctx, 0, NULL );
            if (t) CloseHandle( t );
            else
            {
                CloseHandle( pi.hProcess );
                if (pi.hThread) CloseHandle( pi.hThread );
                CloseHandle( to_d_write );
                CloseHandle( from_d_read );
                free( ctx );
            }
        }
    }
    else
    {
        if (to_d_write) CloseHandle( to_d_write );
        if (from_d_read) CloseHandle( from_d_read );
    }
}
#endif

static DWORD create_secure_desktop(void)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    HWINSTA station, saved = GetProcessWindowStation();
    HDESK existing;
    const WCHAR *sddl = L"D:(A;;GA;;;SY)";
    DWORD err;

    if (!(station = OpenWindowStationW( L"WinSta0", FALSE, WINSTA_CREATEDESKTOP | WINSTA_ENUMDESKTOPS )))
        return GetLastError();
    if (!SetProcessWindowStation( station ))
    {
        err = GetLastError();
        CloseWindowStation( station );
        return err;
    }
    err = ERROR_SUCCESS;
#ifdef WEXELEVATE_TEST_APPROVAL
    if (secure_desktop_test() == 1) CreateDesktopW( L"Winlogon", NULL, NULL, 0, DESKTOP_READOBJECTS, NULL );
    if (secure_desktop_test() == 2) sddl = L"D:(A;;GA;;;SY)(A;;GA;;;WD)";
#endif
    /* an existing Winlogon, whoever made it, is not trusted */
    if ((existing = OpenDesktopW( L"Winlogon", 0, FALSE, DESKTOP_READOBJECTS )))
    {
        CloseDesktop( existing );
        err = ERROR_ALREADY_EXISTS;
    }
    else if (GetLastError() != ERROR_FILE_NOT_FOUND) err = ERROR_ALREADY_EXISTS;
    if (!err && !ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1,
                                                                       &sa.lpSecurityDescriptor, NULL )) err = GetLastError();
    if (!err)
    {
        sa.bInheritHandle = FALSE;
        secure_desktop = CreateDesktopW( L"Winlogon", NULL, NULL, 0, DESKTOP_SWITCHDESKTOP | DESKTOP_READOBJECTS | READ_CONTROL, &sa );
        if (!secure_desktop) err = GetLastError();
        LocalFree( sa.lpSecurityDescriptor );
    }
    if (!err && (err = check_secure_descriptor( secure_desktop )))
    {
        CloseDesktop( secure_desktop );
        secure_desktop = NULL;
    }
    if (err)
    {
        SetProcessWindowStation( saved );
        CloseWindowStation( station );
        if (secure_desktop) CloseDesktop( secure_desktop );
        secure_desktop = NULL;
    }
    /* On success the process stays in WinSta0: SwitchDesktop acts on the process's window station, and only
     * WinSta0 takes input from the host. The elevated programs do not depend on it (they take the caller's desktop). */
    return err;
}

/* switch to the secure desktop for a consent window (the first one switches), and back when the last one is gone */
BROKER_SHARED DWORD secure_enter(void)
{
    DWORD err = ERROR_SUCCESS;

    EnterCriticalSection( &secure_cs );
    /* The broker is a service, in a window station of its own; WinSta0 exists once a user's program has connected, so
     * the desktop is made at the first prompt, not at the start of the service. A limited process cannot take the name
     * meanwhile: the server reserves it for the system role. Any failure except a missing WinSta0 is final. */
    if (!secure_desktop && !secure_failed)
    {
        DWORD created = create_secure_desktop();

        if (created == ERROR_FILE_NOT_FOUND) err = ERROR_NOT_READY;
        else if (created) secure_failed = TRUE;
    }
    if (!err && !secure_desktop) err = ERROR_NOT_READY;
    if (!err && !secure_users)
    {
        saved_input = OpenInputDesktop( 0, FALSE, DESKTOP_SWITCHDESKTOP );   /* what the input returns to if Default is gone */
        if (!SwitchDesktop( secure_desktop )) err = GetLastError();
        if (err && saved_input) CloseDesktop( saved_input );
    }
    if (!err) secure_users++;
    LeaveCriticalSection( &secure_cs );
    return err;
}

/* the input goes back to Default, or to the desktop that had it if Default cannot be opened */
static void return_input(void)
{
    HDESK desk = OpenDesktopW( L"Default", 0, FALSE, DESKTOP_SWITCHDESKTOP );

    if (desk)
    {
        SwitchDesktop( desk );
        CloseDesktop( desk );
    }
    else if (saved_input) SwitchDesktop( saved_input );
    if (saved_input) CloseDesktop( saved_input );
    saved_input = NULL;
}

BROKER_SHARED void secure_leave(void)
{
    EnterCriticalSection( &secure_cs );
    if (secure_users && !--secure_users) return_input();
    LeaveCriticalSection( &secure_cs );
}

BROKER_SHARED DWORD consent_timeout(void)
{
#ifdef WEXELEVATE_TEST_APPROVAL
    DWORD value = 0, size = sizeof(value);

    if (!RegGetValueW( HKEY_LOCAL_MACHINE, L"Software\\WineExplorer\\ElevationTest", L"ConsentTimeoutMs", RRF_RT_REG_DWORD,
                       NULL, &value, &size ) && value) return value;
#endif
    return APPROVAL_TIMEOUT;
}

/* Click consent. The broker starts the consent window itself, as its own child (the SYSTEM token of the service,
 * not the caller's), on the secure desktop (PromptOnSecureDesktop, default 1; 0: the user's desktop), and tells it
 * what it was asked to run: the frozen image path and the command line of the frozen request, never anything the
 * consent program could take from the caller. It exits with 0 only when the user chose Continue, with ERROR_CANCELLED when the user cancelled or closed it. Whatever else
 * happens (it cannot start, crashes, exits with another code) is no approval. */
/* B278: the consent window's answer, as on the credentials path: one S1 record (Confirm or Cancel) bound to the
 * request id, on a pipe whose write end only the consent process inherits. Read after the process has ended (every
 * write end is closed then, so the read cannot block). Returns the answer kind, 0 for no valid record; *got the bytes
 * read, for the log. */
static uint32_t read_consent_reply( HANDLE pipe, ULONGLONG id, DWORD *got, DWORD *read_error )
{
    static const BYTE zero[32];
    BYTE buf[WEX_S1_ANSWER_LENGTH + 1];
    DWORD n;

    *got = 0;
    *read_error = 0;
    for (;;)
    {
        if (*got >= sizeof(buf)) break;
        if (!ReadFile( pipe, buf + *got, sizeof(buf) - *got, &n, NULL ))
        {
            *read_error = GetLastError();   /* B155: ERROR_BROKEN_PIPE is the end of an empty or drained pipe */
            break;
        }
        if (!n) break;
        *got += n;
    }
    if (wex_verify_answer_record( buf, *got, id, 1, 0, 0, WEX_ANSWER_KIND_CONFIRM, zero, zero, zero, zero ))
        return WEX_ANSWER_KIND_CONFIRM;
    if (wex_verify_answer_record( buf, *got, id, 1, 0, 0, WEX_ANSWER_KIND_CANCEL, zero, zero, zero, zero ))
        return WEX_ANSWER_KIND_CANCEL;
    return 0;
}

static DWORD approve_consent( struct request *req, BOOL secure )
{
    STARTUPINFOEXW si = { { sizeof(si) } };
    PROCESS_INFORMATION pi;
    WCHAR dir[MAX_PATH], *cmd;
    HANDLE handles[4], reply_read, reply_write;
    DWORD ret, code, len, got, read_error;
    BOOL got_code, created;
    SIZE_T attr_size = 0;
    uint32_t answer;
    size_t cmd_size;

    if (wcschr( req->image, '"' )) return ERROR_INVALID_PARAMETER;
    if (lstrlenW( req->image ) >= MAX_PATH) return ERROR_FILENAME_EXCED_RANGE;
    if (req->doc && (wcschr( req->doc, '"' ) || lstrlenW( req->doc ) >= MAX_PATH)) return ERROR_INVALID_PARAMETER;
    if (!(len = GetSystemDirectoryW( dir, MAX_PATH )) || len >= MAX_PATH - 32) return ERROR_SERVICE_NOT_ACTIVE;
    cmd_size = (len + lstrlenW( req->image ) + (req->doc ? lstrlenW( req->doc ) : 0) + lstrlenW( req->cmdline ) + 230) *
               sizeof(WCHAR);
    if (cmd_size > 32000 * sizeof(WCHAR)) return ERROR_FILENAME_EXCED_RANGE;
    /* B278: the answer channel; its write end goes to the consent process alone (an explicit handle list) */
    if (!CreatePipe( &reply_read, &reply_write, NULL, 4096 )) return ERROR_SERVICE_NOT_ACTIVE;   /* holds the record */
    if (!(cmd = malloc( cmd_size )))
    {
        CloseHandle( reply_read );
        CloseHandle( reply_write );
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    lstrcpyW( cmd, L"\"" );
    lstrcatW( cmd, dir );
    lstrcatW( cmd, L"\\" CONSENT_EXE L"\" /broker " );
#ifdef WEXELEVATE_TEST_APPROVAL
    wsprintfW( cmd + lstrlenW( cmd ), L"/testid %08lx%08lx ", (DWORD)(req->id >> 32), (DWORD)req->id );
#endif
    if (secure) lstrcatW( cmd, L"/secure " );
    wsprintfW( cmd + lstrlenW( cmd ), L"/ppid %lu ", GetCurrentProcessId() );
    wsprintfW( cmd + lstrlenW( cmd ), L"/request %08lx%08lx /reply %lu ", (DWORD)(req->id >> 32), (DWORD)req->id,
               (DWORD)(ULONG_PTR)reply_write );
    lstrcatW( cmd, L"/image \"" );
    lstrcatW( cmd, req->image );
    lstrcatW( cmd, L"\" " );
    if (req->doc)
    {
        /* the package the consent window describes is the one frozen here, as what this file knows it to be, never one it
         * reads from the command line or guesses from the image's name */
        lstrcatW( cmd, req->installer == INSTALLER_WEXAPPX ? L"/appx \"" : L"/msi \"" );
        lstrcatW( cmd, req->doc );
        lstrcatW( cmd, L"\" " );
    }
    lstrcatW( cmd, L"/cmd " );
    lstrcatW( cmd, req->cmdline );

    /* the input goes to the secure desktop first; every way out below returns it */
    if (secure && secure_enter())
    {
        free( cmd );
        CloseHandle( reply_read );
        CloseHandle( reply_write );
        return ERROR_NOT_READY;
    }
    si.StartupInfo.lpDesktop = (WCHAR *)(secure ? L"WinSta0\\Winlogon" : L"WinSta0\\Default");
    created = FALSE;
    InitializeProcThreadAttributeList( NULL, 1, 0, &attr_size );
    if (attr_size && (si.lpAttributeList = malloc( attr_size )) &&
        InitializeProcThreadAttributeList( si.lpAttributeList, 1, 0, &attr_size ))
    {
        if (UpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &reply_write,
                                       sizeof(reply_write), NULL, NULL ) &&
            SetHandleInformation( reply_write, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT ))
            created = CreateProcessW( NULL, cmd, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT, NULL, dir,
                                      &si.StartupInfo, &pi );
        code = GetLastError();
        DeleteProcThreadAttributeList( si.lpAttributeList );
    }
    else code = GetLastError();
    free( si.lpAttributeList );
    CloseHandle( reply_write );   /* the consent process holds the only write end now */
    if (!created)
    {
        /* B155: say why a request fails with ERROR_SERVICE_NOT_ACTIVE */
        CONSENT_LOG( req, "the consent program did not start (error %lu): ERROR_SERVICE_NOT_ACTIVE\n", code );
        free( cmd );
        CloseHandle( reply_read );
        if (secure) secure_leave();
        return ERROR_SERVICE_NOT_ACTIVE;
    }
    free( cmd );
    CloseHandle( pi.hThread );
    CONSENT_LOG( req, "consent pid %04lx started for %ls%s\n", pi.dwProcessId, req->image,
                 secure ? " on the secure desktop" : "" );
    handles[0] = pi.hProcess;
    handles[1] = req->caller;       /* the request is destroyed when the caller exits */
    handles[2] = stop_event;
    handles[3] = req->lease_event;  /* a writer opened the image */
    ret = WaitForMultipleObjects( 4, handles, FALSE, consent_timeout() );
    if (ret != WAIT_OBJECT_0)
    {
        TerminateProcess( pi.hProcess, 1 );
        WaitForSingleObject( pi.hProcess, 5000 );
        CloseHandle( pi.hProcess );
        CloseHandle( reply_read );
        if (secure) secure_leave();
        CONSENT_LOG( req, "consent pid %04lx ended by the broker (wait %lu): refused\n", pi.dwProcessId, ret );
        return ret == WAIT_TIMEOUT ? ERROR_TIMEOUT : ret == WAIT_OBJECT_0 + 3 ? ERROR_FILE_CORRUPT : ERROR_CANCELLED;
    }
    code = ERROR_GEN_FAILURE;
    got_code = GetExitCodeProcess( pi.hProcess, &code );
    CloseHandle( pi.hProcess );
    if (secure) secure_leave();
    /* B278: approval is the Confirm record and nothing else: never an exit code (under Wine a process that dies
     * without exiting has exit code 0) */
    answer = read_consent_reply( reply_read, req->id, &got, &read_error );
    CloseHandle( reply_read );
    if (answer == WEX_ANSWER_KIND_CONFIRM)
    {
        CONSENT_LOG( req, "consent pid %04lx answered Confirm (exit code %lu): approved\n", pi.dwProcessId, code );
        return ERROR_SUCCESS;
    }
    if (answer == WEX_ANSWER_KIND_CANCEL || (got_code && code == ERROR_CANCELLED && !got))
    {
        CONSENT_LOG( req, "consent pid %04lx answered %s (exit code %lu): refused\n", pi.dwProcessId,
                     answer ? "Cancel" : "nothing, exited with ERROR_CANCELLED", code );
        return ERROR_CANCELLED;
    }
    /* B155: the consent program started but ended without an answer (a crash, its window not shown; under Wine, exit
     * code 0 is a process that died without exiting) */
    if (got_code)
        CONSENT_LOG( req, "consent pid %04lx gave no answer (%lu bytes, read error %lu) and exited with %lu (%#lx): "
                     "ERROR_SERVICE_NOT_ACTIVE\n", pi.dwProcessId, got, read_error, code, code );
    else
        CONSENT_LOG( req, "consent pid %04lx gave no answer (%lu bytes, read error %lu), exit code unavailable: "
                     "ERROR_SERVICE_NOT_ACTIVE\n", pi.dwProcessId, got, read_error );
    return ERROR_SERVICE_NOT_ACTIVE;
}

#ifdef WEXELEVATE_TEST_APPROVAL
static DWORD approve_stub( struct request *req )
{
    WCHAR cmd[2 * MAX_PATH + 64];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE handles[4];
    DWORD ret, code, n;

    if (wcschr( req->image, '"' )) return ERROR_INVALID_PARAMETER;
    if (lstrlenW( req->image ) > MAX_PATH) return ERROR_FILENAME_EXCED_RANGE;
    wsprintfW( cmd, L"\"%s\" %08lx%08lx \"%s\"", TEST_STUB, (DWORD)(req->id >> 32), (DWORD)req->id, req->image );
    if (!CreateProcessW( TEST_STUB, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return GetLastError();
    CloseHandle( pi.hThread );
    handles[0] = pi.hProcess;
    handles[1] = req->caller;   /* the request is destroyed when the caller exits */
    handles[2] = stop_event;
    handles[3] = req->lease_event;   /* a writer opened the image */
    n = 4;
    ret = WaitForMultipleObjects( n, handles, FALSE, APPROVAL_TIMEOUT );
    if (ret != WAIT_OBJECT_0)
    {
        TerminateProcess( pi.hProcess, 1 );
        CloseHandle( pi.hProcess );
        return ret == WAIT_TIMEOUT ? ERROR_TIMEOUT : ret == WAIT_OBJECT_0 + 3 ? ERROR_FILE_CORRUPT : ERROR_CANCELLED;
    }
    code = 1;
    GetExitCodeProcess( pi.hProcess, &code );
    CloseHandle( pi.hProcess );
    return code == 0 ? ERROR_SUCCESS : ERROR_CANCELLED;
}
#endif

/* Safe Mode, as Windows: User Account Control is off, and an administrator's request is approved without a prompt.
 * The boot mode comes from /run/wineexplorer/bootmode itself, which only root can create, and not from
 * SafeBoot\Option, which wineboot publishes from that file but an elevated program could write. */
static BOOL safe_boot(void)
{
    char buffer[16];
    DWORD size = 0;
    HANDLE file;

    file = CreateFileW( L"\\\\?\\unix\\run\\wineexplorer\\bootmode", GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    if (!ReadFile( file, buffer, sizeof(buffer) - 1, &size, NULL )) size = 0;
    CloseHandle( file );
    buffer[size] = 0;
    buffer[strcspn( buffer, "\r\n" )] = 0;
    return !strcmp( buffer, "safe" ) || !strcmp( buffer, "safenet" ) || !strcmp( buffer, "safecmd" );
}

static DWORD approve( struct request *req )
{
    BOOL absent;
    DWORD policy;

    /* only the limited half of an administrator's token gets here (a standard user's request takes its own way) */
    if (safe_boot()) return ERROR_SUCCESS;
    policy = consent_admin_policy( &absent );
    switch (wex_consent_admin_kind( policy ))
    {
    case WEX_CONSENT_ADMIN_NO_PROMPT:
        /* 0: "Elevate without prompting", as on Windows (the owner's decision, 2026-12-02) */
        return ERROR_SUCCESS;
    case WEX_CONSENT_ADMIN_CREDENTIALS:
        /* 1 and 3 ask Windows' administrator for the password of the account itself. The broker has no checked way
         * to verify it yet (docs/ELEVATION.md, D): it fails closed, 21, without collecting a password */
        return ERROR_NOT_READY;
    case WEX_CONSENT_ADMIN_CONSENT:
        break;
    }
#ifdef WEXELEVATE_TEST_APPROVAL
    if (absent) return approve_stub( req );   /* the test build keeps the step 4 stub for a request with no policy */
#endif
    return approve_consent( req, wex_consent_admin_forces_secure( policy ) || prompt_on_secure_desktop() );
}

/* ---- the launch ---------------------------------------------------------------------------------------------- */

/* Read NAME from a double-NUL-terminated environment block (a list of NAME=value wide strings), case-insensitively. */
static const WCHAR *env_lookup( const WCHAR *block, const WCHAR *name )
{
    INT len = lstrlenW( name );

    while (*block)
    {
        const WCHAR *eq = wcschr( block, L'=' );
        if (eq && (INT)(eq - block) == len && !_wcsnicmp( block, name, len )) return eq + 1;
        block += lstrlenW( block ) + 1;
    }
    return NULL;
}

/* Where the machine's own programs and data are. The user can set these in HKCU\Environment, and CreateEnvironmentBlock
 * lets the user's value win, as on Windows; what an administrator's process runs or loads must not follow it. Windows
 * gives back only the first three to an elevated process (measured on Windows 10, 2026-12-17); the others are stricter
 * here (docs/REGISTRY_HKU_ROUTING.md). TEMP, TMP, PATH (added to the machine's), PATHEXT, PSModulePath and all other
 * names stay the user's, as on Windows. */
static BOOL is_machine_variable( const WCHAR *var )
{
    static const WCHAR * const names[] =
    {
        L"SystemRoot", L"SystemDrive", L"windir", L"ComSpec", L"ProgramFiles", L"ProgramFiles(x86)", L"ProgramW6432",
        L"CommonProgramFiles", L"CommonProgramFiles(x86)", L"CommonProgramW6432", L"ProgramData", L"ALLUSERSPROFILE"
    };
    const WCHAR *eq = wcschr( var, L'=' );
    SIZE_T i;

    for (i = 0; eq && i < sizeof(names) / sizeof(names[0]); i++)
        if (eq - var == lstrlenW( names[i] ) && !_wcsnicmp( var, names[i], eq - var )) return TRUE;
    return FALSE;
}

/* The environment of an elevated process: the token user's default block with the machine's variables set again from a
 * block without a user (the machine's values and .Default's, which only an administrator can write; a name that is not
 * there is dropped). A WEXELEVATE_DOC_* variable of the user's is dropped too: only the broker says what it froze
 * (env_with_doc). *ENV is malloc'd. The standard-user path (lab) uses it too. */
BROKER_SHARED DWORD elevated_env( HANDLE token, WCHAR **env )
{
    void *user = NULL, *machine = NULL;
    const WCHAR *q;
    SIZE_T size = 1;
    WCHAR *p;
    DWORD err = ERROR_SUCCESS;

    *env = NULL;
    if (!CreateEnvironmentBlock( &user, token, FALSE ) || !CreateEnvironmentBlock( &machine, NULL, FALSE ))
    {
        err = GetLastError();
        if (user) DestroyEnvironmentBlock( user );
        return err ? err : ERROR_ENVVAR_NOT_FOUND;
    }
    for (q = user; *q; q += lstrlenW( q ) + 1) size += lstrlenW( q ) + 1;
    for (q = machine; *q; q += lstrlenW( q ) + 1) size += lstrlenW( q ) + 1;
    if ((p = *env = malloc( (size + 1) * sizeof(WCHAR) )))
    {
        for (q = user; *q; q += lstrlenW( q ) + 1)
        {
            if (is_machine_variable( q ) || !_wcsnicmp( q, L"WEXELEVATE_DOC_", 15 )) continue;
            lstrcpyW( p, q );
            p += lstrlenW( p ) + 1;
        }
        for (q = machine; *q; q += lstrlenW( q ) + 1)
        {
            if (!is_machine_variable( q )) continue;
            lstrcpyW( p, q );
            p += lstrlenW( p ) + 1;
        }
        p[0] = p[1] = 0;   /* an empty block has two */
    }
    else err = ERROR_NOT_ENOUGH_MEMORY;
    DestroyEnvironmentBlock( user );
    DestroyEnvironmentBlock( machine );
    return err;
}

/* A copy of the environment block with WEXELEVATE_DOC_PATH and WEXELEVATE_DOC_SHA256 set to the document the broker
 * froze (any such variable of the caller is dropped): the elevated msiexec compares the copy it makes of the package
 * with this hash, so a path that was made to lead elsewhere after the freeze gets nowhere. With no document (an
 * installer only), WEXELEVATE_DOC_NONE=1 instead: the user consented to no package file, so wexappx refuses every one, and
 * msi every one outside the Installer cache (B63; msiexec splits its command line otherwise than doc_of, so what doc_of did not find may still
 * name a package). The standard-user path (lab) uses it too. */
BROKER_SHARED WCHAR *env_with_doc( const WCHAR *env, const struct request *req )
{
    WCHAR *out, *p, hex[65];
    const WCHAR *q;
    SIZE_T size = 2, i;

    for (q = env; *q; q += lstrlenW( q ) + 1) size += lstrlenW( q ) + 1;
    size += (req->doc ? lstrlenW( req->doc ) : 0) + 64 + 64;
    if (!(out = malloc( size * sizeof(WCHAR) ))) return NULL;
    p = out;
    for (q = env; *q; q += lstrlenW( q ) + 1)
    {
        if (!_wcsnicmp( q, L"WEXELEVATE_DOC_", 15 )) continue;
        lstrcpyW( p, q );
        p += lstrlenW( p ) + 1;
    }
    if (!req->doc)
    {
        lstrcpyW( p, L"WEXELEVATE_DOC_NONE=1" );
        p += lstrlenW( p ) + 1;
        *p = 0;
        return out;
    }
    for (i = 0; i < 32; i++) swprintf( hex + 2 * i, 3, L"%02x", req->doc_hash[i] );
    swprintf( p, size - (p - out), L"WEXELEVATE_DOC_PATH=%ls", req->doc );
    p += lstrlenW( p ) + 1;
    swprintf( p, size - (p - out), L"WEXELEVATE_DOC_SHA256=%ls", hex );
    p += lstrlenW( p ) + 1;
    *p = 0;
    return out;
}

/* An absolute path (a drive letter and a colon) with no .. component. */
static BOOL temp_path_ok( const WCHAR *path )
{
    const WCHAR *p;

    if ((path[0] < L'A' || path[0] > L'Z') && (path[0] < L'a' || path[0] > L'z')) return FALSE;
    if (path[1] != L':') return FALSE;
    for (p = path + 2; *p; p++)
    {
        if (*p != L'\\') continue;
        if (p[1] == L'.' && p[2] == L'.' && (p[3] == 0 || p[3] == L'\\')) return FALSE;
    }
    return TRUE;
}

/* B303: a usable temporary folder of the token's block: a full path (temp_path_ok) of a folder that exists. The
 * broker never creates it (the user writes TEMP and TMP through HKCU\Environment). */
static BOOL temp_dir_ok( const WCHAR *path )
{
    DWORD attr;

    if (!path || !temp_path_ok( path )) return FALSE;
    attr = GetFileAttributesW( path );
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

/* B221: a copy of the environment block with TEMP and TMP set to temp (any TEMP or TMP of the block is dropped). The
 * broker uses it when the token's own block has no usable temporary folder: the account's profile is not registered in
 * ProfileList, so %USERPROFILE%\AppData\Local\Temp stayed unexpanded, and every elevated installer would fail with a
 * bare 1627. temp is the Windows directory's, never anything of the requester's (B260). NULL when out of memory. */
BROKER_SHARED WCHAR *env_with_temp( const WCHAR *env, const WCHAR *temp )
{
    WCHAR *out, *p;
    const WCHAR *q;
    SIZE_T size = 2 * (lstrlenW( temp ) + 6) + 2;

    for (q = env; *q; q += lstrlenW( q ) + 1) size += lstrlenW( q ) + 1;
    if (!(out = malloc( size * sizeof(WCHAR) ))) return NULL;
    p = out;
    for (q = env; *q; q += lstrlenW( q ) + 1)
    {
        if (!_wcsnicmp( q, L"TEMP=", 5 ) || !_wcsnicmp( q, L"TMP=", 4 )) continue;
        lstrcpyW( p, q );
        p += lstrlenW( p ) + 1;
    }
    swprintf( p, size - (p - out), L"TEMP=%ls", temp );
    p += lstrlenW( p ) + 1;
    swprintf( p, size - (p - out), L"TMP=%ls", temp );
    p += lstrlenW( p ) + 1;
    *p = 0;
    return out;
}

/* The temporary folder of an elevated program when the token's block names one in the profile, the usual case. The elevated program sees
 * the user's own profile (ntdll, get_drive_prefix), where a program of the user's could change what an installer has just unpacked
 * and is about to start. Root has made C:\windows\temp\NAME for this, closed to the user's programs and to other accounts
 * (wex-register-profiles.sh). FALSE when path is not in the profile. */
static BOOL get_private_temp( const WCHAR *env, const WCHAR *path, WCHAR *temp )
{
    const WCHAR *profile = env_lookup( env, L"USERPROFILE" ), *name;
    WCHAR windir[MAX_PATH];
    UINT len, windir_len;

    if (!path || !profile || !(len = lstrlenW( profile )) || _wcsnicmp( path, profile, len ) || (path[len] && path[len] != L'\\')) return FALSE;
    if (!(name = wcsrchr( profile, L'\\' )) || !name[1]) return FALSE;
    windir_len = GetWindowsDirectoryW( windir, MAX_PATH );
    if (!windir_len || windir_len + 5 + lstrlenW( name ) >= MAX_PATH) return FALSE;
    swprintf( temp, MAX_PATH, L"%ls\\temp%ls", windir, name );
    return TRUE;
}

static DWORD launch( struct request *req, DWORD *pid, DWORD *tid, ULONGLONG *handle )
{
    STARTUPINFOEXW si = { { sizeof(si) } };
    PROCESS_INFORMATION pi = { 0 };
    SIZE_T attr_size = 0;
    HANDLE linked = NULL, remote = NULL;
    WCHAR *cmdline = NULL;
    WCHAR *default_env = NULL;
    WCHAR *env;
    WCHAR *doc_env = NULL;
    BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD err = ERROR_SUCCESS, len, type, session;

    if (!GetTokenInformation( req->caller_token, TokenLinkedToken, &linked, sizeof(linked), &len ))
    {
        err = GetLastError();
        return err == ERROR_NO_SUCH_LOGON_SESSION ? ERROR_NOT_SUPPORTED : err ? err : ERROR_ACCESS_DENIED;
    }
    if (len != sizeof(linked) || !linked)
    {
        if (linked) CloseHandle( linked );
        return ERROR_ACCESS_DENIED;
    }
    /* the broker needs a usable primary token of the full half; an identification token is no use */
    if (!GetTokenInformation( linked, TokenType, &type, sizeof(type), &len ) || len != sizeof(type) || type != TokenPrimary)
    {
        CloseHandle( linked );
        return ERROR_NOT_SUPPORTED;
    }
    if (!GetTokenInformation( linked, TokenElevationType, &type, sizeof(type), &len ) ||
        len != sizeof(type) || type != TokenElevationTypeFull)
    {
        CloseHandle( linked );
        return ERROR_NOT_SUPPORTED;
    }
    /* the full token must belong to the caller's own logon (E1-H2); anything else is not the linked token we mean */
    {
        TOKEN_STATISTICS caller_stats, linked_stats;

        if (!token_stats( req->caller_token, &caller_stats ) || !token_stats( linked, &linked_stats ) ||
            !same_luid( caller_stats.AuthenticationId, req->caller_stats.AuthenticationId ) ||
            !same_luid( linked_stats.AuthenticationId, req->caller_stats.AuthenticationId ) ||
            !token_user_sid( linked, user, sizeof(user) ) || !IsValidSid( ((TOKEN_USER *)user)->User.Sid ) ||
            !EqualSid( ((TOKEN_USER *)user)->User.Sid, req->caller_sid ) ||
            !GetTokenInformation( linked, TokenSessionId, &session, sizeof(session), &len ) ||
            len != sizeof(session) || session != req->caller_session)
        {
            CloseHandle( linked );
            return ERROR_ACCESS_DENIED;
        }
    }

    /* B260: the elevated process gets the full token's default environment, as on Windows, where an elevated process
     * never sees the requester's block. A block sent with WEXELEVATE_ENV_INHERIT is still parsed (older callers send
     * one) but not used: any program of the user's can set the requester's environment. The user's own variables
     * (HKCU\Environment: TEMP, additions to PATH) do apply, as on Windows; those that say where the machine's programs
     * and data are (ProgramFiles, ComSpec and so on) are the machine's (elevated_env). Once every caller sends none
     * (shell32 and msi since Wine e3d85a41), the block is refused with ERROR_INVALID_PARAMETER, as on the E1S path. */
    if (req->flags & WEXELEVATE_ENV_INHERIT)
        CONSENT_LOG( req, "the requester's environment block (%lu chars) is ignored (B260)\n", (DWORD)req->env_len );
    if ((err = elevated_env( linked, &default_env )))
    {
        CloseHandle( linked );
        return err;
    }
    env = default_env;

    if (req->doc_file || req->installer)
    {
        if (!(doc_env = env_with_doc( env, req )))
        {
            free( default_env );
            CloseHandle( linked );
            return ERROR_NOT_ENOUGH_MEMORY;
        }
        env = doc_env;
    }

    /* TEMP and TMP of the elevated process. The token's block is partly the user's: HKCU\Environment can set both, so
     * the broker creates no folder a path of that block names (B303: the server makes a folder with the user's uid, so
     * a missing C:\windows\system32\x would become a folder the user owns inside a protected tree; a link in the
     * profile can point anywhere). The block's TEMP and TMP are used only if both are full paths of existing folders.
     * Otherwise (B221: the profile is not in ProfileList, so %USERPROFILE%\AppData\Local\Temp stayed unexpanded; or
     * the folder does not exist) both become the Windows directory's temp in the block the elevated process gets, and
     * the log says so. Installers then still find a temporary folder (msiexec fails with 1627 without one). The broker
     * creates no folder at all, that one included: it would be made with the uid of the first user to elevate, who
     * would then own the temporary folder every elevated program shares. wine.inf creates it ("10,temp,") and setup
     * makes it root:wexsys 2775; if it is missing, the log says so. */
    {
        const WCHAR *temp = env_lookup( default_env, L"TEMP" ), *tmp = env_lookup( default_env, L"TMP" );
        WCHAR windir[MAX_PATH], private_temp[MAX_PATH], *fixed;
        UINT n;

        if ((get_private_temp( default_env, temp, private_temp ) || get_private_temp( default_env, tmp, private_temp )) &&
            temp_dir_ok( private_temp ))
        {
            if (!(fixed = env_with_temp( env, private_temp )))
            {
                err = ERROR_NOT_ENOUGH_MEMORY;
                goto done;
            }
            free( doc_env );
            doc_env = fixed;
            env = fixed;
        }
        else if (!get_private_temp( default_env, temp, private_temp ) && !get_private_temp( default_env, tmp, private_temp ) &&
                 temp_dir_ok( temp ) && temp_dir_ok( tmp ))
            ;
        else if ((n = GetWindowsDirectoryW( windir, MAX_PATH - 6 )) && n < MAX_PATH - 6)
        {
            lstrcatW( windir, L"\\temp" );
            CONSENT_LOG( req, "the token's TEMP (%ls) or TMP (%ls) is not an existing folder (is the profile in "
                         "ProfileList?): %ls instead\n", temp ? temp : L"none", tmp ? tmp : L"none", windir );
            if (!(fixed = env_with_temp( env, windir )))
            {
                err = ERROR_NOT_ENOUGH_MEMORY;
                goto done;
            }
            free( doc_env );
            doc_env = fixed;
            env = fixed;
            if (!temp_dir_ok( windir ))
                CONSENT_LOG( req, "the Windows directory's temp (%ls) does not exist either\n", windir );
        }
    }

    InitializeProcThreadAttributeList( NULL, 1, 0, &attr_size );
    if (!(si.lpAttributeList = malloc( attr_size )) || !InitializeProcThreadAttributeList( si.lpAttributeList, 1, 0, &attr_size ))
    {
        err = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    if (!UpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, &req->caller,
                                    sizeof(HANDLE), NULL, NULL ))
    {
        err = GetLastError();
        goto done;
    }
    si.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
    si.StartupInfo.wShowWindow = (WORD)req->show;
    /* CreateProcess may write to the command line */
    cmdline = malloc( (lstrlenW( req->cmdline ) + 1) * sizeof(WCHAR) );
    if (!cmdline)
    {
        err = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    lstrcpyW( cmdline, req->cmdline );

    if ((err = check_binding( req, req->caller_pid, NULL, FALSE ))) goto done;
    if (WaitForSingleObject( stop_event, 0 ) != WAIT_TIMEOUT) { err = ERROR_CANCELLED; goto done; }
    /* the target starts suspended: it runs only once the handle, the lease and the guard are in place */
    if (!CreateProcessAsUserW( linked, req->image, cmdline, NULL, NULL, FALSE,
                               EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_NEW_CONSOLE |
                               CREATE_SUSPENDED,
                               env, req->cwd, &si.StartupInfo, &pi ))
    {
        err = GetLastError();
        goto done;
    }
    *pid = pi.dwProcessId;
    *tid = pi.dwThreadId;
    *handle = 0;
    if (req->flags & WEXELEVATE_WANT_HANDLE)
    {
        /* the caller can wait for the process and read its exit code, and nothing else */
        if (!DuplicateHandle( GetCurrentProcess(), pi.hProcess, req->caller, &remote, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                              FALSE, 0 ))
        {
            err = GetLastError();
            goto fail;
        }
        *handle = (ULONGLONG)(ULONG_PTR)remote;
    }
    if (req->lease)
    {
        HANDLE guard_process = NULL;
        /* name the process to the lease: if a writer has opened the image meanwhile, it ends here */
        DWORD arm = pLeaseArm( req->lease, pi.dwProcessId );
        if (arm)
        {
            err = arm;
            goto fail;
        }
        if (req->doc_lease && (arm = pLeaseArm( req->doc_lease, pi.dwProcessId )))
        {
            err = arm;
            goto fail;
        }
        /* Keep our own process handle through the new precommit checks. The
         * guard may observe lease-break death and close its handle at any time. */
        if (!DuplicateHandle( GetCurrentProcess(), pi.hProcess, GetCurrentProcess(), &guard_process,
                              0, FALSE, DUPLICATE_SAME_ACCESS ))
        {
            err = GetLastError();
            goto fail;
        }
        if (!start_guard( req, guard_process ))
        {
            CloseHandle( guard_process );
            err = ERROR_NOT_ENOUGH_MEMORY;
            goto fail;
        }
    }
    /* Last caller-object/version check, after suspended creation and lease setup.
     * Credential launches will additionally require a distinct administrator
     * logon; the linked-token branch above deliberately retains same-logon. */
    EnterCriticalSection( &table_cs );
    err = check_binding( req, req->caller_pid, NULL, FALSE );
    if (!err && WaitForSingleObject( stop_event, 0 ) != WAIT_TIMEOUT) err = ERROR_CANCELLED;
    if (!err && ResumeThread( pi.hThread ) == (DWORD)-1) err = GetLastError();
    LeaveCriticalSection( &table_cs );
    if (err)
    {
        goto fail;
    }
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    goto done;
fail:
    /* a rejected launch leaves no running child: end it, wait for it, and close the remote handle in the caller */
    if (remote) DuplicateHandle( req->caller, remote, NULL, NULL, 0, FALSE, DUPLICATE_CLOSE_SOURCE );
    *handle = 0;
    *pid = 0;
    *tid = 0;
    TerminateProcess( pi.hProcess, 1 );
    WaitForSingleObject( pi.hProcess, 5000 );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
    goto done;
done:
    if (si.lpAttributeList)
    {
        DeleteProcThreadAttributeList( si.lpAttributeList );
        free( si.lpAttributeList );
    }
    free( default_env );
    free( doc_env );
    free( cmdline );
    CloseHandle( linked );
    return err;
}

/* ---- one request --------------------------------------------------------------------------------------------- */

#ifdef WEXELEVATE_TEST_APPROVAL
/* E1-S5 is deliberately unreachable in shipping builds. The native clock,
 * registrations, eligibility, verifier redemption and launch gates do not yet
 * exist. These fixtures exercise broker code, not authentication or execution. */
static UINT64 e1s_luid( LUID id )
{
    return ((UINT64)(DWORD)id.HighPart << 32) | id.LowPart;
}

static void e1s_caller_snapshot( const struct request *req, struct e1s_binding *s )
{
    memset( s, 0, sizeof(*s) );
    s->token_id = e1s_luid( req->caller_stats.TokenId );
    s->modified_id = e1s_luid( req->caller_stats.ModifiedId );
    s->auth_id = e1s_luid( req->caller_stats.AuthenticationId );
    s->start_time = req->caller_start.QuadPart;
    s->session = req->caller_session; s->sid_len = req->caller_sid_len;
    memcpy( s->sid, req->caller_sid, s->sid_len );
}

/* The consumed S3 message is never read again to refresh a stale binding.
 * e1s_advance checks a snapshot; other fixture operations hold table_cs. */
static BOOL e1s_checkpoint( struct request *req, struct e1s_attempt *a, UINT64 now,
                            const struct e1s_context *current )
{
    struct e1s_binding s;
    struct e1s_frozen copy = { 0 };
    BYTE digest[32];
    BOOL ok;
    if (a->state >= E1S_COMMITTED || !now || now >= a->frozen->deadline ||
        (e1s_nonzero( a->evidence_ref, 16 ) && now >= a->evidence_expiry) ||
        !e1s_same_generations( &a->context.gen, &current->gen ) ||
        memcmp( a->context.channel, current->channel, 16 ) ||
        WaitForSingleObject( stop_event, 0 ) != WAIT_TIMEOUT ||
        WaitForSingleObject( req->lease_event, 0 ) != WAIT_TIMEOUT ||
        !PeekNamedPipe( req->pipe, NULL, 0, NULL, NULL, NULL ) ||
        check_binding( req, req->caller_pid, NULL, FALSE )) return FALSE;
    e1s_caller_snapshot( req, &s );
    if (!e1s_binding_digest( current, &s, digest ) || memcmp( digest, a->frozen->binding_digest, 32 ) ||
        !e1s_sha256( "E1S1-REQ", sizeof("E1S1-REQ"), a->frozen->bytes, a->frozen->length, digest ) ||
        memcmp( digest, a->frozen->request_digest, 32 )) return FALSE;
    ok = e1s_freeze( &copy, req->id, now, a->frozen->deadline, current, &s, &req->info, req->hash,
                     req->image, req->cmdline, req->cwd, req->show, req->flags ) &&
         !memcmp( copy.request_digest, a->frozen->request_digest, 32 ) &&
         !memcmp( copy.environment_digest, a->frozen->environment_digest, 32 );
    free( copy.bytes );
    return ok;
}

static BOOL e1s_advance( struct request *req, struct e1s_attempt *a, enum e1s_state next,
                         UINT64 now, const struct e1s_context *current )
{
    struct e1s_attempt snapshot;
    BOOL ok;
    EnterCriticalSection( &table_cs );
    memcpy( &snapshot, a, sizeof(snapshot) );
    LeaveCriticalSection( &table_cs );
    ok = (next != E1S_COMMITTED || !verify_image( req )) && e1s_checkpoint( req, &snapshot, now, current );
    EnterCriticalSection( &table_cs );
    /* Cancellation or any other attempt change invalidates the checked snapshot.
     * Stop and lease break must still be clear immediately before committing. */
    ok = ok && !memcmp( a, &snapshot, sizeof(snapshot) ) &&
         WaitForSingleObject( stop_event, 0 ) == WAIT_TIMEOUT &&
         WaitForSingleObject( req->lease_event, 0 ) == WAIT_TIMEOUT;
    if (ok) ok = e1s_broker_step( a, next );
    if (!ok) e1s_cancel( a );
    LeaveCriticalSection( &table_cs );
    return ok;
}

static BOOL e1s_broker_answer( struct request *req, struct e1s_attempt *a, const struct e1s_answer *r,
                               UINT64 now, const struct e1s_context *current )
{
    BOOL ok;
    EnterCriticalSection( &table_cs );
    ok = e1s_checkpoint( req, a, now, current ) && e1s_answer_matches( a, r, now );
    if (!ok || r->answer_kind == 3) { e1s_cancel( a ); ok = FALSE; }
    else a->consent = TRUE; /* receipt alone cannot move to an authorization state */
    LeaveCriticalSection( &table_cs );
    return ok;
}

/* Binding metadata for the broker's consent challenge. S7 owns rendering and
 * the native conversation channel; credential payloads never enter this API. */
static BOOL e1s_broker_challenge( struct request *req, struct e1s_attempt *a, struct e1s_answer *r,
                                  UINT64 now, const struct e1s_context *current )
{
    BOOL ok;
    EnterCriticalSection( &table_cs );
    ok = a->state == E1S_AUTHENTICATING && e1s_checkpoint( req, a, now, current );
    if (ok)
    {
        memset( r, 0, sizeof(*r) );
        r->kind = 2; r->version = 1; r->length = E1S_ANSWER_LENGTH; r->caps = E1S_CAPS;
        r->id = a->frozen->id; r->attempt = a->number; r->round = a->round; r->index = a->index;
        r->answer_kind = 2;
        memcpy( r->nonce, a->nonce, 32 ); memcpy( r->binding_digest, a->frozen->binding_digest, 32 );
        memcpy( r->request_digest, a->frozen->request_digest, 32 ); memcpy( r->channel, current->channel, 16 );
    }
    else e1s_cancel( a );
    LeaveCriticalSection( &table_cs );
    return ok;
}

static BOOL e1s_broker_identity( struct request *req, struct e1s_attempt *a, const struct e1s_evidence *e,
                                 const BYTE ref[16], UINT64 now, const struct e1s_context *current, UINT64 uid )
{
    BOOL ok;
    EnterCriticalSection( &table_cs );
    ok = e1s_checkpoint( req, a, now, current ) && a->consent && e1s_nonzero( ref, 16 ) &&
         e1s_evidence_matches( a, e, now, &current->gen, uid );
    if (ok)
    {
        memcpy( a->evidence_ref, ref, 16 );
        a->evidence_completed = e->completed; a->evidence_expiry = e->expiry;
        ok = e1s_broker_step( a, E1S_IDENTITY_READY );
    }
    if (!ok) e1s_cancel( a );
    LeaveCriticalSection( &table_cs );
    return ok;
}

/* A real S8 transport must remove its connection-owned evidence atomically and
 * return the verifier's retained bytes. This local object is only a test double. */
struct e1s_test_verifier { struct e1s_evidence record; BYTE ref[16]; BOOL used; };

static BOOL e1s_test_same_object( HANDLE a, HANDLE b )
{
    BOOL (WINAPI *compare)( HANDLE, HANDLE ) =
        (void *)GetProcAddress( GetModuleHandleW( L"kernelbase.dll" ), "CompareObjectHandles" );
    return compare && compare( a, b );
}

static BOOL e1s_broker_consume( struct request *req, struct e1s_attempt *a, struct e1s_test_verifier *v,
                                UINT64 now, const struct e1s_context *current, UINT64 uid )
{
    BOOL ok;
    EnterCriticalSection( &table_cs );
    ok = e1s_checkpoint( req, a, now, current ) && a->state == E1S_IDENTITY_READY &&
         !a->redeemed && table_consume( req );
    if (ok)
    {
        ok = !v->used && !memcmp( v->ref, a->evidence_ref, 16 );
        v->used = TRUE; /* even a mismatching redemption cannot be retried */
        if (ok) ok = e1s_evidence_matches( a, &v->record, now, &current->gen, uid );
        if (ok) { a->redeemed = TRUE; ok = e1s_broker_step( a, E1S_CONSUMED ); }
    }
    if (!ok) e1s_cancel( a );
    LeaveCriticalSection( &table_cs );
    return ok;
}

/* Change the actual caller process primary token in the disposable fixture.
 * The duplicate has the same account/logon/session; only the object changes.
 * Always restore the exact original object before returning a completion marker.
 * No token/right is transferred to the client. ProcessAccessToken is private NT
 * class 9; mirror its two HANDLE fields for the external-SDK lab build. */
static BOOL e1s_test_token_replacement( struct request *req, struct e1s_attempt *a, enum e1s_state next,
                                       UINT64 now, const struct e1s_context *current )
{
    struct { HANDLE Token, Thread; } info = { 0 };
    HANDLE process = NULL, original = NULL, replacement = NULL;
    BOOL ok = FALSE, denied, advanced;
    NTSTATUS status;
    NTSTATUS (WINAPI *set_process)( HANDLE, ULONG, void *, ULONG ) =
        (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtSetInformationProcess" );

    if (!set_process || !(process = OpenProcess( PROCESS_SET_INFORMATION, FALSE, req->caller_pid )) ||
        !e1s_test_same_object( process, req->caller ) ||
        !OpenProcessToken( req->caller, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY, &original ) ||
        !e1s_test_same_object( original, req->caller_token ) ||
        !DuplicateTokenEx( original, TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, NULL, SecurityImpersonation, TokenPrimary,
                           &replacement )) goto done;
    info.Token = replacement;
    status = set_process( process, 9, &info, sizeof(info) );
    if (status == (NTSTATUS)0xc00000bb /* STATUS_NOT_SUPPORTED */)
    {
        /* Windows 11 (measured) and Wine since 418fd7f6 give a running process a new primary token only from the
         * process itself: the broker cannot swap the caller's. What is left to check is the H2 comparison itself (the
         * duplicate is another object than the recorded token) and that the refused swap changed nothing; the
         * attempt is then cancelled as a detected replacement would be. */
        E1S_AUDIT( "probe-token-replacement-refused-by-platform" );
        ok = !e1s_test_same_object( replacement, req->caller_token ) &&
             !check_binding( req, req->caller_pid, NULL, FALSE ) && e1s_cancel( a ) && a->state == E1S_CANCELLED;
        goto done;
    }
    if (!NT_SUCCESS(status)) goto done;
    denied = check_binding( req, req->caller_pid, NULL, FALSE ) == ERROR_ACCESS_DENIED;
    advanced = e1s_advance( req, a, next, now, current );
    info.Token = original;
    if (!NT_SUCCESS(set_process( process, 9, &info, sizeof(info) ))) goto done;
    ok = denied && !advanced && a->state == E1S_CANCELLED &&
         !check_binding( req, req->caller_pid, NULL, FALSE );
done:
    if (replacement) CloseHandle( replacement );
    if (original) CloseHandle( original );
    if (process) CloseHandle( process );
    return ok;
}

static BOOL e1s_test_token_version( struct request *req, struct e1s_attempt *a, UINT64 now,
                                   const struct e1s_context *current )
{
    BYTE saved[8192]; /* bounded lab token, no changed DACL contents */
    TOKEN_STATISTICS before, after;
    HANDLE token;
    DWORD len;
    BOOL ok;
    if (!OpenProcessToken( req->caller, TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &token )) return FALSE;
    ok = e1s_test_same_object( token, req->caller_token ) && token_stats( token, &before ) &&
         GetTokenInformation( token, TokenDefaultDacl, saved, sizeof(saved), &len ) &&
         SetTokenInformation( token, TokenDefaultDacl, saved, len ) && token_stats( token, &after ) &&
         same_luid( before.TokenId, after.TokenId ) && !same_luid( before.ModifiedId, after.ModifiedId ) &&
         check_binding( req, req->caller_pid, NULL, FALSE ) == ERROR_ACCESS_DENIED &&
         !e1s_advance( req, a, E1S_AUTHENTICATING, now, current ) && a->state == E1S_CANCELLED;
    CloseHandle( token );
    return ok;
}

static DWORD e1s6_probe( struct request *req, DWORD mode, const struct e1s_frozen *f,
                         const BYTE *nonce, struct wexelevate_reply *reply )
{
    DWORD (WINAPI *transport)( HANDLE, DWORD, void *, DWORD, UINT64 * ) =
        (void *)GetProcAddress( GetModuleHandleW( L"wexhost.dll" ), "WexE1s6Transport" );
    BYTE packet[E1S6_REG_SIZE + E1S6_ANSWER_SIZE] = { 0 }, *a = packet + E1S6_REG_SIZE;
    UINT64 channel = 0, old_channel;
    DWORD err = ERROR_INVALID_DATA, result = ERROR_SUCCESS;
    BOOL passed = FALSE;
    if (!transport) { E1S_AUDIT( "probe-transport-export" ); return ERROR_NOT_SUPPORTED; }
#define S6_EXPECT(c, site) do { if (!(c)) { \
    fprintf( stderr, "E1S6_DENY broker site=%s mode=%lu transport_error=%lu fixture_error=%lu\n", \
             site, (unsigned long)mode, (unsigned long)result, (unsigned long)err ); goto done; \
} } while (0)
    result = transport( req->pipe, E1S6_OPEN, packet, E1S6_OPEN_SIZE, &channel );
    S6_EXPECT( !result, "probe-open" );
    memset( a, 0, E1S6_ANSWER_SIZE );
    e1s6_put32(a, 0x10002); e1s6_put32(a + 4, E1S6_ANSWER_SIZE);
    e1s6_put64(a + 16, f->id); e1s6_put32(a + 24, 1); e1s6_put32(a + 28, 1);
    e1s6_put32(a + 36, 2);
    memcpy(a + 40, nonce, 32); memcpy(a + 72, f->binding_digest, 32);
    memcpy(a + 104, f->request_digest, 32); memcpy(a + 136, packet + 88, 16);
    if (mode == E1S_TRANSPORT_CHILD_IMPOSTOR)
    {
        result = transport( req->pipe, E1S6_TEST_CHILD_IMPOSTOR, packet, sizeof(packet), &channel );
        S6_EXPECT( result == ERROR_ACCESS_DENIED && !channel, "probe-child-impostor" );
        S6_EXPECT( !check_binding( req, req->caller_pid, NULL, FALSE ), "probe-impostor-binding" );
        passed = TRUE; err = ERROR_ACCESS_DENIED; goto done;
    }
    result = transport( req->pipe, E1S6_CHILD_START, packet, sizeof(packet), &channel );
    S6_EXPECT( !result, "probe-child-start" );
    old_channel = channel;
    if (mode == E1S_TRANSPORT_STALE) packet[48] ^= 1;
    if (mode == E1S_TRANSPORT_CANCEL) e1s6_put32(a + 36, 3);
    if (mode == E1S_TRANSPORT_OWNER)
    {
        result = transport( req->pipe, E1S6_TEST_WRONG_OWNER, packet, sizeof(packet), &channel );
        S6_EXPECT( !result, "probe-inject-owner" );
    }
    if (mode == E1S_TRANSPORT_LATE)
    {
        result = transport( req->pipe, E1S6_TEST_KILL_CHILD, packet, sizeof(packet), &channel );
        S6_EXPECT( !result, "probe-kill-child" );
    }
    if (mode == E1S_TRANSPORT_DISCONNECT)
    {
        result = transport( req->pipe, E1S6_TEST_DISCONNECT, packet, sizeof(packet), &channel );
        S6_EXPECT( !result && !channel, "probe-disconnect" );
    }
    else
    {
        result = transport( req->pipe, E1S6_EXCHANGE, packet, sizeof(packet), &channel );
        if (mode == E1S_TRANSPORT_ACCEPT || mode == E1S_TRANSPORT_REPLAY)
        {
            S6_EXPECT( !result, "probe-exchange" );
            if (mode == E1S_TRANSPORT_REPLAY)
            {
                result = transport( req->pipe, E1S6_EXCHANGE, packet, sizeof(packet), &channel );
                S6_EXPECT( result == ERROR_ACCESS_DENIED && !channel, "probe-replay" );
            }
        }
        else S6_EXPECT( result == ERROR_ACCESS_DENIED && !channel, "probe-negative-exchange" );
    }
    if (mode != E1S_TRANSPORT_ACCEPT)
    {
        /* A late call using the revoked local channel cannot reopen it. */
        UINT64 stale = old_channel;
        result = transport( req->pipe, E1S6_EXCHANGE, packet, sizeof(packet), &stale );
        S6_EXPECT( result && !stale, "probe-revoked-channel" );
    }
    S6_EXPECT( !check_binding( req, req->caller_pid, NULL, FALSE ), "probe-final-binding" );
    passed = TRUE;
    err = mode == E1S_TRANSPORT_ACCEPT ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
done:
#undef S6_EXPECT
    if (channel) transport( req->pipe, E1S6_CLOSE, NULL, 0, &channel );
    if (passed) { reply->pid = E1S_PROBE_MAGIC; reply->tid = mode; reply->handle = 0; }
    return err;
}

static DWORD e1s_probe( struct request *req, DWORD mode, struct wexelevate_reply *reply )
{
    struct e1s_context c = { .gen = { 1, 2, 3, 4, 5, 6 }, .host_uid = 1000 };
    struct e1s_binding s, changed;
    struct e1s_frozen f = { 0 };
    struct e1s_attempt a, trial;
    struct e1s_answer answer;
    struct e1s_answer bad;
    struct e1s_test_verifier v = { 0 };
    BYTE nonce[32], account[16] = { 42 }, ref[16] = { 24 };
    UINT64 now = 1000, deadline = 120000001000ULL, uid = 1001, admin;
    DWORD err = ERROR_INVALID_DATA;
    BOOL ok;

    /* Explicitly synthetic endpoint/account identities and host clock. Actual
     * caller/token/SID/session and held image/hash always come from this request. */
    c.prefix[0] = 1; c.host_process[0] = 2; c.opener[0] = c.writer[0] = 3;
    c.desktop[0] = 4; c.channel[0] = 5;
    if (!NT_SUCCESS(BCryptGenRandom( NULL, nonce, sizeof(nonce), BCRYPT_USE_SYSTEM_PREFERRED_RNG )) ||
        !e1s_nonzero( nonce, sizeof(nonce) )) return ERROR_GEN_FAILURE;
    if (check_binding( req, req->caller_pid, NULL, FALSE )) return ERROR_ACCESS_DENIED;
    e1s_caller_snapshot( req, &s );
    changed = s; changed.token_id ^= 1;
    if (e1s_same_binding( &s, &changed )) { E1S_AUDIT( "probe-binding-comparator" ); return ERROR_INVALID_DATA; }
    if (!e1s_freeze( &f, req->id, now, deadline, &c, &s, &req->info, req->hash,
                     req->image, req->cmdline, req->cwd, req->show, req->flags ))
    { E1S_AUDIT( "probe-freeze-record" ); goto done; }
    if (mode >= E1S_TRANSPORT_ACCEPT)
    {
        err = e1s6_probe( req, mode, &f, nonce, reply );
        goto done;
    }
    if (!e1s_begin( &a, &f, &c, 1, nonce, account )) goto done;
    if (!e1s_advance( req, &a, E1S_PROMPTING, now, &c )) goto done;
    if (mode == E1S_TOKEN_REPLACED)
    {
        if (!e1s_test_token_replacement( req, &a, E1S_AUTHENTICATING, now, &c )) goto done;
        goto denied;
    }
    if (mode == E1S_VERSION)
    {
        if (!e1s_test_token_version( req, &a, now, &c )) goto done;
        goto denied;
    }
    if (!e1s_advance( req, &a, E1S_AUTHENTICATING, now, &c )) goto done;
    if (!e1s_broker_challenge( req, &a, &answer, now, &c )) goto done;
    bad = answer;
    switch (mode)
    {
    case E1S_REQUEST_ID: bad.id ^= 1; break;
    case E1S_NONCE: bad.nonce[0] ^= 1; break;
    case E1S_DIGEST: bad.request_digest[0] ^= 1; break;
    case E1S_BINDING: bad.binding_digest[0] ^= 1; break;
    case E1S_SEQUENCE: bad.index++; break;
    default: break;
    }
    if (mode == E1S_REQUEST_ID || mode == E1S_NONCE || mode == E1S_DIGEST ||
        mode == E1S_BINDING || mode == E1S_SEQUENCE)
    {
        trial = a;
        if (e1s_broker_answer( req, &trial, &bad, now, &c ) || trial.state != E1S_CANCELLED) goto done;
    }
    if (!e1s_broker_answer( req, &a, &answer, now, &c )) goto done;
    /* Replaying an otherwise correct answer also fails and cancels its copy. */
    trial = a;
    if (e1s_broker_answer( req, &trial, &answer, now, &c ) || trial.state != E1S_CANCELLED) goto done;
    v.record.kind = 3; v.record.version = 1; v.record.length = E1S_EVIDENCE_LENGTH; v.record.caps = E1S_CAPS;
    v.record.id = f.id; v.record.attempt = a.number; v.record.uid = uid;
    v.record.completed = now; v.record.expiry = deadline - 1; v.record.gen = c.gen;
    v.record.method = v.record.service = 1;
    memcpy( v.record.nonce, a.nonce, 32 ); memcpy( v.record.account, account, 16 );
    memcpy( v.record.request_digest, f.request_digest, 32 ); memcpy( v.record.binding_digest, f.binding_digest, 32 );
    memcpy( v.ref, ref, 16 );
    switch (mode)
    {
    case E1S_REQUEST_ID: v.record.id ^= 1; break;
    case E1S_NONCE: v.record.nonce[0] ^= 1; break;
    case E1S_DIGEST: v.record.request_digest[0] ^= 1; break;
    case E1S_BINDING: v.record.binding_digest[0] ^= 1; break;
    case E1S_SEQUENCE: v.record.attempt++; break;
    case E1S_EXPIRED: v.record.expiry = now; break;
    case E1S_ACCOUNT: v.record.account[0] ^= 1; break;
    case E1S_GENERATION: c.gen.policy++; break;
    default: break;
    }
    ok = e1s_broker_identity( req, &a, &v.record, ref, now, &c, uid );
    if (mode == E1S_REQUEST_ID || mode == E1S_NONCE || mode == E1S_DIGEST || mode == E1S_BINDING ||
        mode == E1S_SEQUENCE || mode == E1S_EXPIRED || mode == E1S_ACCOUNT || mode == E1S_GENERATION)
    {
        if (ok || a.state != E1S_CANCELLED) goto done;
        goto denied;
    }
    if (!ok) goto done;
    if (mode == E1S_EXPIRY_CONSUME || mode == E1S_REDEMPTION)
    {
        /* Different retained expiry at redemption is a mismatch even if both
         * timestamps are still in the future. Expiry itself is exclusive. */
        if (mode == E1S_REDEMPTION) v.record.expiry--;
        else now = v.record.expiry;
        if (e1s_broker_consume( req, &a, &v, now, &c, uid ) || a.state != E1S_CANCELLED) goto done;
        goto denied;
    }
    if (mode == E1S_CANCEL)
    {
        EnterCriticalSection( &table_cs );
        e1s_cancel( &a ); e1s_cancel( &a );
        LeaveCriticalSection( &table_cs );
        if (e1s_broker_consume( req, &a, &v, now, &c, uid ) || a.state != E1S_CANCELLED || v.used) goto done;
        goto denied;
    }
    trial = a; /* preserve identity-ready to also test replay past the table gate */
    if (!e1s_broker_consume( req, &a, &v, now, &c, uid ) || !v.used) goto done;
    if (mode == E1S_REPLAY)
    {
        if (e1s_broker_consume( req, &trial, &v, now, &c, uid ) || trial.state != E1S_CANCELLED) goto done;
        if (e1s_broker_consume( req, &a, &v, now, &c, uid ) || a.state != E1S_CANCELLED) goto done;
        goto denied;
    }
    admin = s.auth_id ^ 1;
    if (!admin) admin = 2;
    if (mode == E1S_LOGON) admin = s.auth_id;
    if (!e1s_admin_logon( s.auth_id, admin, s.session, s.session ))
    {
        e1s_cancel( &a );
        if (mode != E1S_LOGON) goto done;
        goto denied;
    }
    a.admin_auth_id = admin; /* simulated token validation, never an issued token */
    if (!e1s_advance( req, &a, E1S_LAUNCH_PREPARED, now, &c )) goto done;
    if (mode == E1S_TOKEN_COMMIT)
    {
        if (!e1s_test_token_replacement( req, &a, E1S_COMMITTED, now, &c )) goto done;
        goto denied;
    }
    if (mode == E1S_EXPIRY_COMMIT || mode == E1S_MUTATED_REQUEST)
    {
        if (mode == E1S_EXPIRY_COMMIT) now = v.record.expiry;
        else req->show ^= 1;
        ok = e1s_advance( req, &a, E1S_COMMITTED, now, &c );
        if (mode == E1S_MUTATED_REQUEST) req->show ^= 1;
        if (ok || a.state != E1S_CANCELLED) goto done;
        goto denied;
    }
    if (!e1s_advance( req, &a, E1S_COMMITTED, now, &c ) || e1s_cancel( &a ) || a.state != E1S_COMMITTED) goto done;
    err = ERROR_SUCCESS;
    goto passed;
denied:
    err = ERROR_ACCESS_DENIED;
passed:
    /* A lab result marker, never a target PID or authorization capability. */
    reply->pid = E1S_PROBE_MAGIC; reply->tid = mode; reply->handle = 0;
done:
    free( f.bytes );
    SecureZeroMemory( nonce, sizeof(nonce) );
    return err;
}
#endif

/* Everything between an approval and the launch, for the administrator path and the standard-user path alike
 * (design review, finding 1): the caller binding is still the one approved, the request is used once (from here
 * on it cannot be replayed), the caller is alive, the image and the document are the ones frozen, both leases are
 * armed with nothing broken, and the broker is not stopping. */
BROKER_SHARED_INLINE DWORD commit_approved( struct request *req )
{
    DWORD err;

    if ((err = check_binding( req, req->caller_pid, NULL, FALSE ))) return err;
    /* from here on the request is used: once */
    if (!table_consume( req )) return ERROR_CANCELLED;
    if (WaitForSingleObject( req->caller, 0 ) != WAIT_TIMEOUT) return ERROR_CANCELLED;
    if ((err = verify_image( req ))) return err;
    if ((err = verify_doc( req ))) return err;
    if (req->lease && ((err = pLeaseArm( req->lease, 0 )) || WaitForSingleObject( req->lease_event, 0 ) != WAIT_TIMEOUT))
        return err ? err : ERROR_FILE_CORRUPT;
    if (req->doc_lease && ((err = pLeaseArm( req->doc_lease, 0 )) || WaitForSingleObject( req->doc_event, 0 ) != WAIT_TIMEOUT))
        return err ? err : ERROR_FILE_CORRUPT;
    if (WaitForSingleObject( stop_event, 0 ) != WAIT_TIMEOUT) return ERROR_CANCELLED;
    return ERROR_SUCCESS;
}

static DWORD handle_request( struct request *req, BYTE *buf, DWORD size, struct wexelevate_reply *reply )
{
    DWORD err;
#ifdef WEXELEVATE_TEST_APPROVAL
    DWORD probe = 0;
    /* One message: private lab envelope followed by a normal v1 request. */
    if (size >= 8 && ((DWORD *)buf)[0] == E1S_PROBE_MAGIC)
    {
        probe = ((DWORD *)buf)[1];
        if (!probe || probe >= E1S_CASE_COUNT) return ERROR_INVALID_PARAMETER;
        buf += 8; size -= 8;
    }
#endif

    if (!system_role) return ERROR_NOT_SUPPORTED;
    if ((err = identify_caller( req ))) { E1S_AUDIT( "request-identify" ); return err; }
    if ((err = parse_request( req, buf, size ))) { E1S_AUDIT( "request-parse" ); return err; }
    if ((err = table_add( req ))) { E1S_AUDIT( "request-table" ); return err; }
    if ((err = freeze_image( req ))) { E1S_AUDIT( "request-freeze-image" ); return err; }
    if ((err = freeze_doc( req ))) { E1S_AUDIT( "request-freeze-doc" ); return err; }
#ifdef WEXELEVATE_TEST_APPROVAL
    if (probe) return e1s_probe( req, probe, reply );
#endif
#ifdef WEXELEVATE_E1S18
    if (req->is_standard_user)
    {
        return e1s18_handle_standard_request( req, reply );
    }
#endif
    if ((err = check_binding( req, req->caller_pid, NULL, FALSE ))) return err;
    if ((err = approve( req ))) return err;
    if ((err = commit_approved( req ))) return err;
    return launch( req, &reply->pid, &reply->tid, &reply->handle );
}

/* ---- per-caller admission (R12) -------------------------------------------------------------------------------- */

/* Every pipe read/write goes through pipe_io (bounded, aborted by stop_event), and the reply is no longer flushed
 * with FlushFileBuffers, which waited without bound for the peer to read. A caller process may hold at most
 * MAX_PER_CALLER workers, so one client cannot occupy the whole worker budget.
 * ponytail: counted per client PID; per-logon accounting if PID churn becomes a problem (review R2/R12). */
#define MAX_PER_CALLER 4
#define CALLER_SLOTS   (2 * MAX_REQUESTS)

static struct { ULONG pid; LONG count; } callers[CALLER_SLOTS];
static CRITICAL_SECTION callers_cs;

static BOOL admit_caller( ULONG pid )
{
    int i, slot = -1;
    BOOL ok = FALSE;
    EnterCriticalSection( &callers_cs );
    for (i = 0; i < CALLER_SLOTS; i++)
    {
        if (callers[i].count && callers[i].pid == pid) { slot = i; break; }
        if (!callers[i].count && slot < 0) slot = i;
    }
    if (slot >= 0 && callers[slot].count < MAX_PER_CALLER)
    {
        callers[slot].pid = pid;
        callers[slot].count++;
        ok = TRUE;
    }
    LeaveCriticalSection( &callers_cs );
    return ok;
}

static void release_caller( ULONG pid )
{
    int i;
    EnterCriticalSection( &callers_cs );
    for (i = 0; i < CALLER_SLOTS; i++)
        if (callers[i].count && callers[i].pid == pid) { callers[i].count--; break; }
    LeaveCriticalSection( &callers_cs );
}

static DWORD WINAPI client_thread( void *param )
{
    struct request *req = param;
    struct wexelevate_reply reply = { WEXELEVATE_MAGIC };
    DWORD size = 0, done;
    BYTE *buf;
    BYTE eof;

    if (!(buf = malloc( WEXELEVATE_MAX_REQUEST + 1 ))) reply.error = ERROR_NOT_ENOUGH_MEMORY;
    else
    {
        reply.error = pipe_io( req->pipe, buf, WEXELEVATE_MAX_REQUEST + 1, FALSE, READ_TIMEOUT, &size );
        if (reply.error == ERROR_MORE_DATA) reply.error = ERROR_INVALID_PARAMETER;
        if (!reply.error) reply.error = handle_request( req, buf, size, &reply );
    }
    if (reply.error == ERROR_OPERATION_ABORTED || reply.error == ERROR_BROKEN_PIPE) goto done;
    if (pipe_io( req->pipe, &reply, sizeof(reply), TRUE, READ_TIMEOUT, &done ))
    {
        /* the handle is in the caller's table: if the reply does not reach the caller, close it there, and leave
         * the process alone (it was committed) */
        if (!reply.error && reply.handle)
            DuplicateHandle( req->caller, (HANDLE)(ULONG_PTR)reply.handle, NULL, NULL, 0, FALSE, DUPLICATE_CLOSE_SOURCE );
    }
    /* R12: instead of FlushFileBuffers (unbounded on a peer that never reads), give the client a bounded time to
     * read the reply and close its end before the disconnect discards unread data. */
    else pipe_io( req->pipe, &eof, 1, FALSE, READ_TIMEOUT, &done );
done:
    DisconnectNamedPipe( req->pipe );
    CloseHandle( req->pipe );
    req->pipe = INVALID_HANDLE_VALUE;
    free( buf );
    release_caller( req->admitted_pid );
    free_request( req );
    InterlockedDecrement( &active_threads );
    return 0;
}

/* ---- the pipe server ----------------------------------------------------------------------------------------- */

static HANDLE create_instance( BOOL first )
{
    /* SYSTEM and administrators everything, authenticated users read and write (connect) */
    return wex_pipe_create( WEXELEVATE_PIPE_NAME, L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12018b;;;AU)", first,
                            WEXELEVATE_MAX_REQUEST );
}

BROKER_SHARED void report( DWORD state, DWORD error )
{
    SERVICE_STATUS status = { SERVICE_WIN32_OWN_PROCESS, state, state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP : 0, error };

    status.dwWaitHint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING ? 10000 : 0;
    if (status_handle) SetServiceStatus( status_handle, &status );
}

static DWORD WINAPI handler( DWORD ctrl, DWORD event_type, void *event_data, void *context )
{
    if (ctrl == SERVICE_CONTROL_STOP || ctrl == SERVICE_CONTROL_SHUTDOWN)
    {
        report( SERVICE_STOP_PENDING, 0 );
        EnterCriticalSection( &table_cs );
        SetEvent( stop_event );
        LeaveCriticalSection( &table_cs );
#ifdef WEXELEVATE_E1S18
        e1s18_stop_prompt_queue();
#endif
        return NO_ERROR;
    }
    return ctrl == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

static void serve(void)
{
    HANDLE pipe = create_instance( TRUE );
    OVERLAPPED ov = { 0 };
    HANDLE events[2];
    HANDLE thread;
    struct request *req;

    /* another program created the pipe first: do not serve (and do not take its place) */
    if (pipe == INVALID_HANDLE_VALUE)
    {
        report( SERVICE_STOPPED, GetLastError() ? GetLastError() : ERROR_ACCESS_DENIED );
        return;
    }
    report( SERVICE_RUNNING, 0 );
    ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL );
    events[0] = stop_event;
    events[1] = ov.hEvent;
    for (;;)
    {
        DWORD err = ERROR_SUCCESS, ret;

        ResetEvent( ov.hEvent );
        if (!ConnectNamedPipe( pipe, &ov ))
        {
            err = GetLastError();
            if (err == ERROR_IO_PENDING)
            {
                ret = WaitForMultipleObjects( 2, events, FALSE, INFINITE );
                if (ret == WAIT_OBJECT_0)
                {
                    CancelIo( pipe );
                    break;
                }
                err = ERROR_SUCCESS;
            }
            else if (err == ERROR_PIPE_CONNECTED) err = ERROR_SUCCESS;
        }
        if (!err)
        {
            ULONG client_pid = 0;

            /* R12: a caller beyond its per-process share is disconnected before any work */
            if (!GetNamedPipeClientProcessId( pipe, &client_pid ) || !client_pid || !admit_caller( client_pid ))
                DisconnectNamedPipe( pipe );
            else if (InterlockedIncrement( &active_threads ) > 2 * MAX_REQUESTS || !(req = calloc( 1, sizeof(*req) )))
            {
                InterlockedDecrement( &active_threads );
                release_caller( client_pid );
                DisconnectNamedPipe( pipe );
            }
            else
            {
                req->pipe = pipe;
                req->admitted_pid = client_pid;
                req->image_file = INVALID_HANDLE_VALUE;
                if (!(thread = CreateThread( NULL, 0, client_thread, req, 0, NULL )))
                {
                    InterlockedDecrement( &active_threads );
                    release_caller( client_pid );
                    free( req );
                    DisconnectNamedPipe( pipe );
                    CloseHandle( pipe );
                }
                else CloseHandle( thread );
                pipe = INVALID_HANDLE_VALUE;
            }
        }
        else DisconnectNamedPipe( pipe );
        if (pipe == INVALID_HANDLE_VALUE && (pipe = create_instance( FALSE )) == INVALID_HANDLE_VALUE)
        {
            Sleep( 1000 );   /* out of resources: try again */
            if (WaitForSingleObject( stop_event, 0 ) == WAIT_OBJECT_0) break;
            pipe = create_instance( FALSE );
            if (pipe == INVALID_HANDLE_VALUE) break;
        }
    }
    CloseHandle( ov.hEvent );
    if (pipe != INVALID_HANDLE_VALUE) CloseHandle( pipe );
    EnterCriticalSection( &table_cs );
    SetEvent( stop_event );
    LeaveCriticalSection( &table_cs );
#ifdef WEXELEVATE_E1S18
    e1s18_stop_prompt_queue();
#endif
    while (active_threads) Sleep( 50 );
}

static void WINAPI service_main( DWORD argc, WCHAR **argv )
{
    InitializeCriticalSection( &table_cs );
    InitializeCriticalSection( &callers_cs );
    /* The handler may run as soon as it is registered. Publish all of its
     * synchronization objects first so an early stop remains latched. */
    stop_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (!stop_event) return;
    status_handle = RegisterServiceCtrlHandlerExW( WEXELEVATE_SERVICE, handler, NULL );
    if (!status_handle)
    {
        CloseHandle( stop_event );
        stop_event = NULL;
        return;
    }
    report( SERVICE_START_PENDING, 0 );
    InitializeCriticalSection( &secure_cs );
    system_role = token_is_system_with_tcb();
    if (!load_wexhost()) pLeaseTake = NULL;   /* no lease possible: every request then fails closed */
#ifdef WEXELEVATE_TEST_APPROVAL
    r8_dialog_test();
#endif
#ifdef WEXELEVATE_E1S18
    /* E1 R9 (lab): in session 0 this image is the broker B0; in a session it serves programs (and is the agent). */
    if (e1r9_is_session0()) e1r9_broker0_serve();
    else
#endif
    serve();
    if (secure_desktop) return_input();   /* whatever happened: the input goes back */
    report( SERVICE_STOPPED, 0 );
}

int wmain( int argc, WCHAR **argv )
{
    static WCHAR name[] = WEXELEVATE_SERVICE;
    SERVICE_TABLE_ENTRYW table_entries[] = { { name, service_main }, { NULL, NULL } };

    StartServiceCtrlDispatcherW( table_entries );
    return 0;
}

