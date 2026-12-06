/*
 * WineExplorer Desktop Environment - B238 WO-2 protected process probe (docs/PROTECTED_PROCESSES_WORK_ORDERS.md)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* B238 WO-2: what a caller sees of a protected process. Prints one "ROW <case> | <result>" line per check.
 * Usage: b238pp.exe query               this process's protection (PEB, class 61, GetProcessInformation, sizes)
 *        b238pp.exe create LEVEL        create this probe as a child with LEVEL (decimal PROTECTION_LEVEL_*, or
 *                                       "same", or "none" for CREATE_PROTECTED_PROCESS alone), suspended; check the
 *                                       creator's handles, duplication, a job, a debugger, then the rows a
 *                                       non-creator gets (a second probe: open PID TID), then resume the child
 *        b238pp.exe open PID TID        the open rows: every process and thread right alone, MAXIMUM_ALLOWED and
 *                                       the generic rights, from an unprotected non-creator
 *        b238pp.exe child               the created child: prints its own query rows, exits 0
 *        b238pp.exe b245 [OTHER]        B245: normal, suspended and other-architecture children still start; a raw
 *                                       new_thread request through a QUERY_LIMITED|SYNCHRONIZE handle is refused
 *                                       (Wine only; OTHER is the probe built for the other architecture)
 * Own test program (MinGW, 64- and 32-bit). On Windows every level but "same" fails with 577 for this unsigned
 * image (the baseline); in a server built with -DWEX_B238_PP_LAB_TEST the level is simulated. */
#include <windows.h>
#include <winternl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef PROTECTION_LEVEL_SAME
#define PROTECTION_LEVEL_SAME 0xffffffff
#endif
#ifndef PROTECTION_LEVEL_NONE
#define PROTECTION_LEVEL_NONE 0xfffffffe
#endif
#ifndef PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL
#define PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL 0x2000b
#endif
#ifndef THREAD_RESUME
#define THREAD_RESUME 0x1000
#endif

typedef NTSTATUS (WINAPI *qip_fn)( HANDLE, ULONG, void *, ULONG, ULONG * );
typedef NTSTATUS (WINAPI *qo_fn)( HANDLE, ULONG, void *, ULONG, ULONG * );
typedef BOOL (WINAPI *gpi_fn)( HANDLE, int, void *, DWORD );
typedef BOOL (WINAPI *iptal_fn)( void *, DWORD, DWORD, SIZE_T * );
typedef BOOL (WINAPI *uptal_fn)( void *, DWORD, DWORD_PTR, void *, SIZE_T, void *, SIZE_T * );

static qip_fn pNtQueryInformationProcess;
static qo_fn pNtQueryObject;
static gpi_fn pGetProcessInformation;
static iptal_fn pInitializeProcThreadAttributeList;
static uptal_fn pUpdateProcThreadAttribute;

#define CLASS_PROTECTION 61        /* ProcessProtectionInformation */
#define INFO_PROTECTION_LEVEL 7    /* ProcessProtectionLevelInfo */

static void init(void)
{
    HMODULE ntdll = GetModuleHandleA( "ntdll.dll" ), k32 = GetModuleHandleA( "kernel32.dll" );
    pNtQueryInformationProcess = (qip_fn)(void *)GetProcAddress( ntdll, "NtQueryInformationProcess" );
    pNtQueryObject = (qo_fn)(void *)GetProcAddress( ntdll, "NtQueryObject" );
    pGetProcessInformation = (gpi_fn)(void *)GetProcAddress( k32, "GetProcessInformation" );
    pInitializeProcThreadAttributeList = (iptal_fn)(void *)GetProcAddress( k32, "InitializeProcThreadAttributeList" );
    pUpdateProcThreadAttribute = (uptal_fn)(void *)GetProcAddress( k32, "UpdateProcThreadAttribute" );
}

static DWORD granted( HANDLE h )
{
    ULONG buf[14] = {0};    /* OBJECT_BASIC_INFORMATION (exactly 56 bytes): Attributes, GrantedAccess, ... */
    if (!h || pNtQueryObject( h, 0, buf, sizeof(buf), NULL )) return 0xffffffff;
    return buf[1];
}

/* the protection rows of process h, prefixed by who */
static void query_rows( const char *who, HANDLE h )
{
    unsigned char byte = 0xcc, big[8];
    ULONG ret = 0xcccc;
    NTSTATUS st;
    DWORD level[2] = { 0xcccccccc, 0xcccccccc };
    BOOL ok;
    struct { SIZE_T size; PROCESS_BASIC_INFORMATION basic; ULONG flags; } ext;

    st = pNtQueryInformationProcess( h, CLASS_PROTECTION, &byte, 1, &ret );
    printf( "ROW %s class61 | status=%08lx byte=%02x len=%lu\n", who, st, byte, ret );
    ret = 0xcccc;
    st = pNtQueryInformationProcess( h, CLASS_PROTECTION, big, 4, &ret );
    printf( "ROW %s class61-size4 | status=%08lx len=%lu\n", who, st, ret );
    ret = 0xcccc;
    st = pNtQueryInformationProcess( h, CLASS_PROTECTION, big, 0, &ret );
    printf( "ROW %s class61-size0 | status=%08lx len=%lu\n", who, st, ret );
    memset( &ext, 0, sizeof(ext) );
    ext.size = sizeof(ext);
    st = pNtQueryInformationProcess( h, ProcessBasicInformation, &ext, sizeof(ext), NULL );
    printf( "ROW %s extbasic | status=%08lx protected=%lu\n", who, st, ext.flags & 1 ? 1ul : 0ul );
    if (!pGetProcessInformation) { printf( "ROW %s levelinfo | no GetProcessInformation\n", who ); return; }
    SetLastError( 0xdeadbeef );
    ok = pGetProcessInformation( h, INFO_PROTECTION_LEVEL, level, sizeof(DWORD) );
    printf( "ROW %s levelinfo | ok=%d err=%lu level=%#lx\n", who, ok, ok ? 0 : GetLastError(), level[0] );
    SetLastError( 0xdeadbeef );
    ok = pGetProcessInformation( h, INFO_PROTECTION_LEVEL, level, 2 * sizeof(DWORD) );
    printf( "ROW %s levelinfo-size8 | ok=%d err=%lu\n", who, ok, ok ? 0 : GetLastError() );
}

static void self_rows( const char *who )
{
#ifdef _WIN64
    PEB *peb = (PEB *)__readgsqword( 0x60 );
#else
    PEB *peb = (PEB *)__readfsdword( 0x30 );
#endif
    unsigned char bits = ((unsigned char *)peb)[3];    /* BitField: IsProtectedProcess 0x02, ...Light 0x40 */
    printf( "ROW %s peb | protected=%d light=%d\n", who, !!(bits & 0x02), !!(bits & 0x40) );
    query_rows( who, GetCurrentProcess() );
}

static const struct { DWORD access; const char *name; } process_rights[] =
{
    { PROCESS_TERMINATE, "TERMINATE" }, { PROCESS_CREATE_THREAD, "CREATE_THREAD" },
    { PROCESS_SET_SESSIONID, "SET_SESSIONID" }, { PROCESS_VM_OPERATION, "VM_OPERATION" },
    { PROCESS_VM_READ, "VM_READ" }, { PROCESS_VM_WRITE, "VM_WRITE" }, { PROCESS_DUP_HANDLE, "DUP_HANDLE" },
    { PROCESS_CREATE_PROCESS, "CREATE_PROCESS" }, { PROCESS_SET_QUOTA, "SET_QUOTA" },
    { PROCESS_SET_INFORMATION, "SET_INFORMATION" }, { PROCESS_QUERY_INFORMATION, "QUERY_INFORMATION" },
    { PROCESS_SUSPEND_RESUME, "SUSPEND_RESUME" }, { PROCESS_QUERY_LIMITED_INFORMATION, "QUERY_LIMITED" },
    { 0x2000, "SET_LIMITED" }, { DELETE, "DELETE" }, { READ_CONTROL, "READ_CONTROL" }, { WRITE_DAC, "WRITE_DAC" },
    { WRITE_OWNER, "WRITE_OWNER" }, { SYNCHRONIZE, "SYNCHRONIZE" }, { MAXIMUM_ALLOWED, "MAXIMUM_ALLOWED" },
    { GENERIC_READ, "GENERIC_READ" }, { GENERIC_WRITE, "GENERIC_WRITE" }, { GENERIC_EXECUTE, "GENERIC_EXECUTE" },
    { GENERIC_ALL, "GENERIC_ALL" }, { PROCESS_ALL_ACCESS, "ALL_ACCESS" },
};

static const struct { DWORD access; const char *name; } thread_rights[] =
{
    { THREAD_TERMINATE, "TERMINATE" }, { THREAD_SUSPEND_RESUME, "SUSPEND_RESUME" }, { 0x0004, "ALERT" },
    { THREAD_GET_CONTEXT, "GET_CONTEXT" }, { THREAD_SET_CONTEXT, "SET_CONTEXT" },
    { THREAD_SET_INFORMATION, "SET_INFORMATION" }, { THREAD_QUERY_INFORMATION, "QUERY_INFORMATION" },
    { THREAD_SET_THREAD_TOKEN, "SET_THREAD_TOKEN" }, { THREAD_IMPERSONATE, "IMPERSONATE" },
    { THREAD_DIRECT_IMPERSONATION, "DIRECT_IMPERSONATION" }, { 0x0400, "SET_LIMITED" }, { 0x0800, "QUERY_LIMITED" },
    { THREAD_RESUME, "RESUME" }, { DELETE, "DELETE" }, { READ_CONTROL, "READ_CONTROL" }, { WRITE_DAC, "WRITE_DAC" },
    { WRITE_OWNER, "WRITE_OWNER" }, { SYNCHRONIZE, "SYNCHRONIZE" }, { MAXIMUM_ALLOWED, "MAXIMUM_ALLOWED" },
    { GENERIC_READ, "GENERIC_READ" }, { GENERIC_WRITE, "GENERIC_WRITE" }, { GENERIC_EXECUTE, "GENERIC_EXECUTE" },
    { GENERIC_ALL, "GENERIC_ALL" }, { THREAD_ALL_ACCESS, "ALL_ACCESS" },
};

static int open_rows( DWORD pid, DWORD tid )
{
    unsigned int i;
    HANDLE h;

    for (i = 0; i < sizeof(process_rights) / sizeof(process_rights[0]); i++)
    {
        SetLastError( 0xdeadbeef );
        h = OpenProcess( process_rights[i].access, FALSE, pid );
        printf( "ROW open process %s | %s err=%lu granted=%#lx\n", process_rights[i].name, h ? "ok" : "fail",
                h ? 0 : GetLastError(), h ? granted( h ) : 0 );
        if (h) CloseHandle( h );
    }
    for (i = 0; i < sizeof(thread_rights) / sizeof(thread_rights[0]); i++)
    {
        SetLastError( 0xdeadbeef );
        h = OpenThread( thread_rights[i].access, FALSE, tid );
        printf( "ROW open thread %s | %s err=%lu granted=%#lx\n", thread_rights[i].name, h ? "ok" : "fail",
                h ? 0 : GetLastError(), h ? granted( h ) : 0 );
        if (h) CloseHandle( h );
    }
    /* a protected process may not be debugged by a non-dominating debugger */
    SetLastError( 0xdeadbeef );
    if (DebugActiveProcess( pid ))
    {
        printf( "ROW open debug | ok\n" );
        DebugActiveProcessStop( pid );
    }
    else printf( "ROW open debug | fail err=%lu\n", GetLastError() );
    return 0;
}

static void dup_row( const char *what, HANDLE h, DWORD access, DWORD options )
{
    HANDLE dup = NULL;
    BOOL ok;

    SetLastError( 0xdeadbeef );
    ok = DuplicateHandle( GetCurrentProcess(), h, GetCurrentProcess(), &dup, access, FALSE, options );
    printf( "ROW dup %s | %s err=%lu granted=%#lx\n", what, ok ? "ok" : "fail", ok ? 0 : GetLastError(),
            ok ? granted( dup ) : 0 );
    if (ok) CloseHandle( dup );
}

static int create_rows( const char *level_arg, const char *self )
{
    STARTUPINFOEXA si;
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 64];
    SIZE_T size = 0;
    DWORD level, flags = CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, wait, code;
    HANDLE job;
    BOOL ok, use_level = TRUE;

    if (!strcmp( level_arg, "same" )) level = PROTECTION_LEVEL_SAME;
    else if (!strcmp( level_arg, "none" )) use_level = FALSE;
    else level = strtoul( level_arg, NULL, 0 );
    flags |= CREATE_PROTECTED_PROCESS;

    memset( &si, 0, sizeof(si) );
    si.StartupInfo.cb = sizeof(si);
    if (use_level)
    {
        pInitializeProcThreadAttributeList( NULL, 1, 0, &size );
        si.lpAttributeList = HeapAlloc( GetProcessHeap(), 0, size );
        pInitializeProcThreadAttributeList( si.lpAttributeList, 1, 0, &size );
        pUpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL,
                                    &level, sizeof(level), NULL, NULL );
    }
    snprintf( cmd, sizeof(cmd), "\"%s\" child", self );
    memset( &pi, 0, sizeof(pi) );
    SetLastError( 0xdeadbeef );
    ok = CreateProcessA( NULL, cmd, NULL, NULL, FALSE, flags, NULL, NULL, &si.StartupInfo, &pi );
    printf( "ROW create %s | %s err=%lu\n", level_arg, ok ? "ok" : "fail", ok ? 0 : GetLastError() );
    if (!ok) return 0;
    fflush( stdout );

    printf( "ROW creator process | granted=%#lx\n", granted( pi.hProcess ) );
    printf( "ROW creator thread | granted=%#lx\n", granted( pi.hThread ) );
    query_rows( "creator-of-child", pi.hProcess );

    /* same access passes; a grown mask is checked */
    dup_row( "process same-access", pi.hProcess, 0, DUPLICATE_SAME_ACCESS );
    dup_row( "process VM_READ", pi.hProcess, PROCESS_VM_READ, 0 );
    dup_row( "process QUERY_LIMITED", pi.hProcess, PROCESS_QUERY_LIMITED_INFORMATION, 0 );
    dup_row( "thread same-access", pi.hThread, 0, DUPLICATE_SAME_ACCESS );
    dup_row( "thread GET_CONTEXT", pi.hThread, THREAD_GET_CONTEXT, 0 );

    /* a job: the creator needs SET_QUOTA and TERMINATE on the process */
    job = CreateJobObjectA( NULL, NULL );
    SetLastError( 0xdeadbeef );
    ok = AssignProcessToJobObject( job, pi.hProcess );
    printf( "ROW job assign | %s err=%lu\n", ok ? "ok" : "fail", ok ? 0 : GetLastError() );
    CloseHandle( job );

    /* the rows a non-creator gets */
    snprintf( cmd, sizeof(cmd), "\"%s\" open %lu %lu", self, pi.dwProcessId, pi.dwThreadId );
    {
        STARTUPINFOA osi = { sizeof(osi) };
        PROCESS_INFORMATION opi;
        fflush( stdout );
        if (CreateProcessA( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &osi, &opi ))
        {
            WaitForSingleObject( opi.hProcess, 30000 );
            CloseHandle( opi.hProcess );
            CloseHandle( opi.hThread );
        }
        else printf( "ROW open-helper | fail err=%lu\n", GetLastError() );
    }

    SetLastError( 0xdeadbeef );
    code = ResumeThread( pi.hThread );
    printf( "ROW creator resume | %s err=%lu\n", code != (DWORD)-1 ? "ok" : "fail",
            code != (DWORD)-1 ? 0 : GetLastError() );
    fflush( stdout );
    wait = WaitForSingleObject( pi.hProcess, 30000 );
    GetExitCodeProcess( pi.hProcess, &code );
    printf( "ROW child exit | wait=%lu code=%lu\n", wait, code );
    if (wait) TerminateProcess( pi.hProcess, 1 );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
    return 0;
}

/* ---- B245: new_thread into another process needs PROCESS_CREATE_THREAD (Wine only: a raw server request) ---- */

/* wine_server_call's carrier (wine/server.h, __server_request_info), as in e1s10_issue_probe.c */
struct raw_call
{
    union { BYTE bytes[88]; ULONGLONG align; } u;
    unsigned int count;
    void *reply;
    struct { const void *ptr; unsigned int size; } data[5];
};
typedef char raw_count_offset[(offsetof(struct raw_call, count) == 88) ? 1 : -1];

/* REQ_new_thread from the tested build's include/wine/server_protocol.h (its place in enum request): pass it with
 * -DB245_REQ_NEW_THREAD=N. 2 up to development 19b3dba3; B216 step 2 (batch 1174) moved it. */
#ifndef B245_REQ_NEW_THREAD
#error "build with -DB245_REQ_NEW_THREAD=<REQ_new_thread of the tested build>"
#endif
typedef unsigned int (__cdecl *server_call_fn)( void * );

/* new_thread { header; process; access; flags; request_fd; is_system } with no object attributes: the
 * server's reply status, and the new thread's handle closed if one came back */
static DWORD raw_new_thread( server_call_fn call, HANDLE process )
{
    struct raw_call r;
    DWORD status, handle;
    memset( &r, 0, sizeof(r) );
    *(DWORD *)(r.u.bytes + 0) = B245_REQ_NEW_THREAD;
    *(DWORD *)(r.u.bytes + 12) = (DWORD)(ULONG_PTR)process;
    *(DWORD *)(r.u.bytes + 16) = THREAD_ALL_ACCESS;
    *(int *)(r.u.bytes + 24) = -1;      /* request_fd: none (a thread in another process gets none) */
    status = call( &r );
    handle = *(DWORD *)(r.u.bytes + 12);    /* reply: header (8), tid, handle */
    if (!status && handle) CloseHandle( (HANDLE)(ULONG_PTR)handle );
    return status;
}

static void start_row( const char *what, const char *exe, DWORD flags )
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char cmd[2 * MAX_PATH];
    DWORD wait = 0, code = 0xffffffff;
    BOOL ok;

    snprintf( cmd, sizeof(cmd), "\"%s\" child", exe );
    ok = CreateProcessA( exe, cmd, NULL, NULL, FALSE, flags, NULL, NULL, &si, &pi );
    if (!ok) { printf( "ROW %s | create error %lu\n", what, GetLastError() ); return; }
    if (flags & CREATE_SUSPENDED) ResumeThread( pi.hThread );
    wait = WaitForSingleObject( pi.hProcess, 30000 );
    GetExitCodeProcess( pi.hProcess, &code );
    printf( "ROW %s | wait=%lu code=%lu\n", what, wait, code );
    if (wait) TerminateProcess( pi.hProcess, 1 );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
}

/* NtCreateThreadEx into process, suspended, at ExitThread (the same address in a child of the same architecture);
 * a thread that was created is terminated at once. Returns the status. */
typedef NTSTATUS (WINAPI *ncte_fn)( HANDLE *, ACCESS_MASK, void *, HANDLE, void *, void *, ULONG, SIZE_T, SIZE_T,
                                    SIZE_T, void * );
static NTSTATUS api_thread( HANDLE process )
{
    ncte_fn create = (ncte_fn)(void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtCreateThreadEx" );
    void *start = (void *)GetProcAddress( GetModuleHandleA( "kernel32.dll" ), "ExitThread" );
    HANDLE thread = NULL;
    NTSTATUS status;

    if (!create) return 0xffffffff;
    status = create( &thread, THREAD_ALL_ACCESS, NULL, process, start, NULL, 1 /* create suspended */, 0, 0, 0,
                     NULL );
    if (!status && thread)
    {
        TerminateThread( thread, 0 );
        CloseHandle( thread );
    }
    return status;
}

static int b245_rows( const char *self, const char *other )
{
    server_call_fn call = (server_call_fn)(void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "wine_server_call" );
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char cmd[2 * MAX_PATH];
    HANDLE limited, full;

    start_row( "b245 start normal", self, 0 );
    start_row( "b245 start suspended", self, CREATE_SUSPENDED );
    if (other) start_row( "b245 start other-arch", other, 0 );
    if (other) start_row( "b245 start other-arch suspended", other, CREATE_SUSPENDED );

    /* a suspended child, then the same child once it has exited */
    snprintf( cmd, sizeof(cmd), "\"%s\" child", self );
    if (!CreateProcessA( self, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi ))
    {
        printf( "ROW b245 raw | create error %lu\n", GetLastError() );
        return 1;
    }
    limited = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pi.dwProcessId );
    full = OpenProcess( PROCESS_CREATE_THREAD, FALSE, pi.dwProcessId );
    printf( "ROW b245 handles | limited=%08lx create-thread=%08lx creator=%08lx\n", granted( limited ),
            granted( full ), granted( pi.hProcess ) );
    /* NtCreateThreadEx, measurable on Windows too (on Wine a thread in another process goes through an APC to
     * it, not new_thread) */
    printf( "ROW b245 api suspended limited | %08lx\n", api_thread( limited ) );
    printf( "ROW b245 api suspended create-thread | %08lx\n", api_thread( full ) );
    /* the raw server request (Wine only): the initial thread exists, so every second thread from outside is
     * refused (a Wine limit of this request) */
    if (call)
    {
        printf( "ROW b245 suspended limited | %08lx\n", raw_new_thread( call, limited ) );
        printf( "ROW b245 suspended create-thread | %08lx\n", raw_new_thread( call, full ) );
    }

    /* exited: the limited handle is refused for its access (0xC0000022), the others because the process is gone
     * (0xC000010A). Before B245 and its companion fix, the first raw row crashed the wineserver. */
    ResumeThread( pi.hThread );
    WaitForSingleObject( pi.hProcess, 30000 );
    printf( "ROW b245 api exited limited | %08lx\n", api_thread( limited ) );
    printf( "ROW b245 api exited create-thread | %08lx\n", api_thread( full ) );
    printf( "ROW b245 api exited creator | %08lx\n", api_thread( pi.hProcess ) );
    if (call)
    {
        printf( "ROW b245 exited limited | %08lx\n", raw_new_thread( call, limited ) );
        printf( "ROW b245 exited create-thread | %08lx\n", raw_new_thread( call, full ) );
        printf( "ROW b245 exited creator | %08lx\n", raw_new_thread( call, pi.hProcess ) );
    }
    else printf( "ROW b245 raw | skip (no wine_server_call: not Wine)\n" );
    CloseHandle( limited );
    CloseHandle( full );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
    return 0;
}

int main( int argc, char **argv )
{
    char self[MAX_PATH];

    setvbuf( stdout, NULL, _IONBF, 0 );
    init();
    GetModuleFileNameA( NULL, self, sizeof(self) );
    printf( "ROW arch | %d-bit\n", (int)(sizeof(void *) * 8) );
    if (argc >= 2 && !strcmp( argv[1], "query" )) { self_rows( "self" ); return 0; }
    if (argc >= 2 && !strcmp( argv[1], "child" )) { self_rows( "child" ); return 0; }
    if (argc >= 4 && !strcmp( argv[1], "open" ))
        return open_rows( strtoul( argv[2], NULL, 0 ), strtoul( argv[3], NULL, 0 ) );
    if (argc >= 3 && !strcmp( argv[1], "create" )) return create_rows( argv[2], self );
    if (argc >= 2 && !strcmp( argv[1], "b245" )) return b245_rows( self, argc >= 3 ? argv[2] : NULL );
    fprintf( stderr, "usage: %s query | create LEVEL|same|none | open PID TID | child | b245 [OTHER-ARCH-EXE]\n",
             argv[0] );
    return 2;
}
