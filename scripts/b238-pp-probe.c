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
 *        b238pp.exe ntcreate BYTE       WO-D: as "create", with a raw PS_PROTECTION byte (0x11, 0x32, ...) through
 *                                       NtCreateUserProcess, for type/signer pairs with no PROTECTION_LEVEL_*
 *        b238pp.exe b245 [OTHER]        B245: normal, suspended and other-architecture children still start; a raw
 *                                       new_thread request through a QUERY_LIMITED|SYNCHRONIZE handle is refused
 *                                       (Wine only; OTHER is the probe built for the other architecture)
 *        b238pp.exe exited [OTHER]      NtQueryInformationProcess (Wow64Information, basic) on a live and an exited
 *                                       child through the creator's and opened handles (the WoW64 B247 row)
 *        b238pp.exe pcreate OUTER INNER this probe protected at OUTER runs "create INNER" (a protected creator)
 *        b238pp.exe d3 OUTER TARGET     D3: creating TARGET with an explicit debug object, the creator and the
 *                                       debug object's maker each protected at OUTER or not
 *        b238pp.exe d1 HOLDER|- TARGET [IMAGE]  D1: a holder (protected at HOLDER, or "-" for this probe) creates
 *                                       TARGET and duplicates its handles into an unrelated unprotected process
 *        b238pp.exe d2 KIND LEVEL [IMAGE]  D2: this probe in a job (nobreak, breakok, silent) creates LEVEL with and
 *                                       without CREATE_BREAKAWAY_FROM_JOB
 *        b238pp.exe inherit HOLDER|- TARGET  a holder creates TARGET; an unprotected and a same-level child inherit
 *                                       its handles and print what they hold (D1 for inheritance)
 *        b238pp.exe jl LEVEL|-         BWO-8: the target at LEVEL ("-": unprotected) created with a job list
 *                                       (PROC_THREAD_ATTRIBUTE_JOB_LIST); the result and the job membership
 *        b238pp.exe as OUTER ARGS...    this probe protected at OUTER runs with ARGS (a protected creator; lab only)
 *        IMAGE is a command line used as the target instead of this probe (a Windows-signed program on the host)
 * Own test program (MinGW, 64- and 32-bit). On Windows every level but "same" fails with 577 for this unsigned
 * image (the baseline); in a server built with -DWEX_B238_PP_LAB_TEST the level is simulated. */
#include <windows.h>
#include <winternl.h>
#include <stddef.h>
#include <wchar.h>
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

static const struct { DWORD access; const char *name; } token_rights[] =
{
    { TOKEN_QUERY, "QUERY" }, { TOKEN_QUERY_SOURCE, "QUERY_SOURCE" }, { TOKEN_DUPLICATE, "DUPLICATE" },
    { TOKEN_IMPERSONATE, "IMPERSONATE" }, { TOKEN_ASSIGN_PRIMARY, "ASSIGN_PRIMARY" },
    { TOKEN_ADJUST_DEFAULT, "ADJUST_DEFAULT" }, { TOKEN_ADJUST_PRIVILEGES, "ADJUST_PRIVILEGES" },
    { TOKEN_ADJUST_GROUPS, "ADJUST_GROUPS" }, { TOKEN_ADJUST_SESSIONID, "ADJUST_SESSIONID" },
    { READ_CONTROL, "READ_CONTROL" }, { WRITE_DAC, "WRITE_DAC" }, { MAXIMUM_ALLOWED, "MAXIMUM_ALLOWED" },
    { GENERIC_READ, "GENERIC_READ" }, { TOKEN_QUERY | TOKEN_DUPLICATE, "QUERY|DUPLICATE" },
};

/* BWO-9: opening the token of process h (a handle with at least QUERY_LIMITED) with each right alone */
static void token_rows( const char *who, HANDLE h )
{
    unsigned int i;
    HANDLE token;
    BOOL ok;

    for (i = 0; i < sizeof(token_rights) / sizeof(token_rights[0]); i++)
    {
        token = NULL;
        SetLastError( 0xdeadbeef );
        ok = OpenProcessToken( h, token_rights[i].access, &token );
        printf( "ROW %s token %s | %s err=%lu granted=%#lx\n", who, token_rights[i].name, ok ? "ok" : "fail",
                ok ? 0 : GetLastError(), ok ? granted( token ) : 0 );
        if (ok) CloseHandle( token );
    }
}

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
    if ((h = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid )))
    {
        token_rows( "open", h );
        CloseHandle( h );
    }
    else printf( "ROW open token-process | fail err=%lu\n", GetLastError() );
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

static int created_rows( PROCESS_INFORMATION *ppi, const char *self );

static int create_rows( const char *level_arg, const char *self )
{
    STARTUPINFOEXA si;
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 64];
    SIZE_T size = 0;
    DWORD level = 0, flags = CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT;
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
    return created_rows( &pi, self );
}

/* the rows of a suspended child just created: the creator's handles, duplication, a job, a non-creator's opens,
 * then resume it and wait for it */
static int created_rows( PROCESS_INFORMATION *ppi, const char *self )
{
    PROCESS_INFORMATION pi = *ppi;
    char cmd[MAX_PATH + 64];
    DWORD wait, code;
    HANDLE job;
    BOOL ok;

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

    /* BWO-9: the creator's token opens (masked unless it dominates the child, e.g. under pcreate) */
    token_rows( "creator", pi.hProcess );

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

/* ---- WO-D: a raw PS_PROTECTION byte through NtCreateUserProcess (types and signers with no PROTECTION_LEVEL_*) ---- */

struct probe_ps_attribute
{
    ULONG_PTR Attribute;
    SIZE_T Size;
    ULONG_PTR Value;
    SIZE_T *ReturnLength;
};

struct probe_ps_attribute_list
{
    SIZE_T TotalLength;
    struct probe_ps_attribute Attributes[3];
};

struct probe_ps_create_info    /* PS_CREATE_INFO as the public headers lay it out */
{
    SIZE_T Size;
    int State;
    union
    {
        struct { ULONG InitFlags; ACCESS_MASK AdditionalFileAccess; } InitState;
        struct { HANDLE FileHandle; } FailSection;
        struct { USHORT DllCharacteristics; } ExeFormat;
        struct { HANDLE IFEOKey; } ExeName;
        struct
        {
            ULONG OutputFlags;
            HANDLE FileHandle;
            HANDLE SectionHandle;
            ULONGLONG UserProcessParametersNative;
            ULONG UserProcessParametersWow64;
            ULONG CurrentParameterFlags;
            ULONGLONG PebAddressNative;
            ULONG PebAddressWow64;
            ULONGLONG ManifestAddress;
            ULONG ManifestSize;
        } SuccessState;
    } u;
};

#define PROBE_PS_ATTRIBUTE_CLIENT_ID        0x10003
#define PROBE_PS_ATTRIBUTE_IMAGE_NAME       0x20005
#define PROBE_PS_ATTRIBUTE_PROTECTION_LEVEL 0x60011
#define PROBE_PROCESS_CREATE_FLAGS_PROTECTED 0x40
#define PROBE_THREAD_CREATE_FLAGS_SUSPENDED 0x1
#define PROBE_PARAMS_NORMALIZED 0x1

typedef NTSTATUS (WINAPI *ncup_fn)( HANDLE *, HANDLE *, ACCESS_MASK, ACCESS_MASK, void *, void *, ULONG, ULONG,
                                     void *, void *, void * );
typedef NTSTATUS (WINAPI *rcppe_fn)( void **, UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *,
                                     UNICODE_STRING *, void *, UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *,
                                     UNICODE_STRING *, ULONG );
typedef NTSTATUS (WINAPI *rdpp_fn)( void * );
typedef BOOLEAN (WINAPI *rdpn_fn)( const WCHAR *, UNICODE_STRING *, WCHAR **, void * );
typedef ULONG (WINAPI *rnsde_fn)( NTSTATUS );

/* ntcreate BYTE: create this probe with the PS_PROTECTION byte BYTE (type in bits 0-2, signer in bits 4-7) through
 * NtCreateUserProcess, then the rows "create" prints for a level; the child writes its own rows to a file (its
 * standard handles are not set up by this path), which is printed after it exits */
static int ntcreate_rows( const char *byte_arg, const char *self )
{
    HMODULE ntdll = GetModuleHandleA( "ntdll.dll" );
    ncup_fn pNtCreateUserProcess = (ncup_fn)(void *)GetProcAddress( ntdll, "NtCreateUserProcess" );
    rcppe_fn pRtlCreateProcessParametersEx = (rcppe_fn)(void *)GetProcAddress( ntdll, "RtlCreateProcessParametersEx" );
    rdpp_fn pRtlDestroyProcessParameters = (rdpp_fn)(void *)GetProcAddress( ntdll, "RtlDestroyProcessParameters" );
    rdpn_fn pRtlDosPathNameToNtPathName_U = (rdpn_fn)(void *)GetProcAddress( ntdll, "RtlDosPathNameToNtPathName_U" );
    rnsde_fn pRtlNtStatusToDosError = (rnsde_fn)(void *)GetProcAddress( ntdll, "RtlNtStatusToDosError" );
    ULONG_PTR byte = strtoul( byte_arg, NULL, 0 );
    WCHAR selfW[MAX_PATH], cmdW[2 * MAX_PATH + 64], outW[MAX_PATH], tmpW[MAX_PATH];
    UNICODE_STRING image, cmdline, ntimage;
    struct probe_ps_attribute_list attr;
    struct probe_ps_create_info info;
    CLIENT_ID cid = { 0 };
    PROCESS_INFORMATION pi;
    void *params = NULL;
    HANDLE process = 0, thread = 0;
    NTSTATUS st;
    char line[512];
    FILE *f;

    if (!pNtCreateUserProcess || !pRtlCreateProcessParametersEx || !pRtlDosPathNameToNtPathName_U)
    {
        printf( "ROW ntcreate %s | no NtCreateUserProcess\n", byte_arg );
        return 0;
    }
    MultiByteToWideChar( CP_ACP, 0, self, -1, selfW, MAX_PATH );
    GetTempPathW( MAX_PATH, tmpW );
    swprintf( outW, MAX_PATH, L"%lsb238pp-child-%lu.txt", tmpW, GetCurrentProcessId() );
    DeleteFileW( outW );
    swprintf( cmdW, ARRAYSIZE(cmdW), L"\"%ls\" child-out \"%ls\"", selfW, outW );
    RtlInitUnicodeString( &image, selfW );
    RtlInitUnicodeString( &cmdline, cmdW );
    if (!pRtlDosPathNameToNtPathName_U( selfW, &ntimage, NULL, NULL ))
    {
        printf( "ROW ntcreate %s | no NT path\n", byte_arg );
        return 0;
    }
    st = pRtlCreateProcessParametersEx( &params, &image, NULL, NULL, &cmdline, NULL, NULL, NULL, NULL, NULL,
                                        PROBE_PARAMS_NORMALIZED );
    if (st)
    {
        printf( "ROW ntcreate %s | parameters status=%08lx\n", byte_arg, st );
        return 0;
    }

    memset( &attr, 0, sizeof(attr) );
    attr.TotalLength = sizeof(attr);
    attr.Attributes[0].Attribute = PROBE_PS_ATTRIBUTE_IMAGE_NAME;
    attr.Attributes[0].Size = ntimage.Length;
    attr.Attributes[0].Value = (ULONG_PTR)ntimage.Buffer;
    attr.Attributes[1].Attribute = PROBE_PS_ATTRIBUTE_CLIENT_ID;
    attr.Attributes[1].Size = sizeof(cid);
    attr.Attributes[1].Value = (ULONG_PTR)&cid;
    attr.Attributes[2].Attribute = PROBE_PS_ATTRIBUTE_PROTECTION_LEVEL;
    attr.Attributes[2].Size = 1;
    attr.Attributes[2].Value = byte;
    memset( &info, 0, sizeof(info) );
    info.Size = sizeof(info);

    st = pNtCreateUserProcess( &process, &thread, PROCESS_ALL_ACCESS, THREAD_ALL_ACCESS, NULL, NULL,
                               PROBE_PROCESS_CREATE_FLAGS_PROTECTED, PROBE_THREAD_CREATE_FLAGS_SUSPENDED,
                               params, &info, &attr );
    printf( "ROW ntcreate %#lx | %s status=%08lx err=%lu\n", (unsigned long)byte, st ? "fail" : "ok", st,
            pRtlNtStatusToDosError ? pRtlNtStatusToDosError( st ) : 0 );
    if (pRtlDestroyProcessParameters) pRtlDestroyProcessParameters( params );
    if (st) return 0;
    if (info.u.SuccessState.FileHandle) CloseHandle( info.u.SuccessState.FileHandle );
    if (info.u.SuccessState.SectionHandle) CloseHandle( info.u.SuccessState.SectionHandle );

    pi.hProcess = process;
    pi.hThread = thread;
    pi.dwProcessId = (DWORD)(ULONG_PTR)cid.UniqueProcess;
    pi.dwThreadId = (DWORD)(ULONG_PTR)cid.UniqueThread;
    created_rows( &pi, self );
    if ((f = _wfopen( outW, L"r" )))
    {
        while (fgets( line, sizeof(line), f )) fputs( line, stdout );
        fclose( f );
    }
    else printf( "ROW child rows | none\n" );
    DeleteFileW( outW );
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

/* ---- WO-3 prerequisites (after batch 1175): the exited child under WoW64, protected creators, D1, D2, D3 ---- */

typedef NTSTATUS (WINAPI *ncdo_fn)( HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, ULONG );
typedef void (WINAPI *dsetdo_fn)( HANDLE );
typedef HANDLE (WINAPI *dgetdo_fn)( void );
typedef BOOL (WINAPI *ipij_fn)( HANDLE, HANDLE, BOOL * );

#define CLASS_WOW64 26             /* ProcessWow64Information */
#define DEBUG_ALL 0x1f000f         /* DEBUG_ALL_ACCESS */

/* level argument: a decimal PROTECTION_LEVEL_*, "same", or "none" (CREATE_PROTECTED_PROCESS alone); 0 for "none" */
static BOOL parse_level( const char *arg, DWORD *level )
{
    if (!strcmp( arg, "same" )) { *level = PROTECTION_LEVEL_SAME; return TRUE; }
    if (!strcmp( arg, "none" )) return FALSE;
    *level = strtoul( arg, NULL, 0 );
    return TRUE;
}

/* CreateProcess of cmd (application name app, may be NULL) with CREATE_PROTECTED_PROCESS and level, plus flags */
static BOOL spawn( const char *app, const char *cmd, const char *level_arg, DWORD flags, BOOL inherit,
                   PROCESS_INFORMATION *pi )
{
    STARTUPINFOEXA si;
    char buf[2 * MAX_PATH + 64];
    SIZE_T size = 0;
    DWORD level;
    BOOL ok, use_level = level_arg && parse_level( level_arg, &level );

    memset( &si, 0, sizeof(si) );
    si.StartupInfo.cb = sizeof(si);
    if (level_arg) flags |= CREATE_PROTECTED_PROCESS;
    if (use_level)
    {
        pInitializeProcThreadAttributeList( NULL, 1, 0, &size );
        si.lpAttributeList = HeapAlloc( GetProcessHeap(), 0, size );
        pInitializeProcThreadAttributeList( si.lpAttributeList, 1, 0, &size );
        pUpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL,
                                    &level, sizeof(level), NULL, NULL );
        flags |= EXTENDED_STARTUPINFO_PRESENT;
    }
    snprintf( buf, sizeof(buf), "%s", cmd );
    memset( pi, 0, sizeof(*pi) );
    SetLastError( 0xdeadbeef );
    fflush( stdout );
    ok = CreateProcessA( app, buf, NULL, NULL, inherit, flags, NULL, NULL, &si.StartupInfo, pi );
    if (si.lpAttributeList) HeapFree( GetProcessHeap(), 0, si.lpAttributeList );
    return ok;
}

static void close_pi( PROCESS_INFORMATION *pi, BOOL kill )
{
    if (kill) TerminateProcess( pi->hProcess, 1 );
    CloseHandle( pi->hProcess );
    CloseHandle( pi->hThread );
}

/* exited: what NtQueryInformationProcess answers for a live and an exited child, through the creator's handle and
 * opened handles. Wine's WoW64 NtCreateThreadEx asks ProcessWow64Information first and fails with 0xC0000022 if
 * that query fails; the "b245 api exited creator" row differs from Windows only for a 32-bit caller. */
static void wow_rows( const char *who, HANDLE h )
{
    ULONG_PTR info = 0xcccc;
    PROCESS_BASIC_INFORMATION pbi;
    NTSTATUS st;

    st = pNtQueryInformationProcess( h, CLASS_WOW64, &info, sizeof(info), NULL );
    printf( "ROW %s wow64info | status=%08lx value=%s\n", who, st,
            st ? "-" : info == 0xcccc ? "untouched" : info ? "nonzero" : "0" );
    memset( &pbi, 0xcc, sizeof(pbi) );
    st = pNtQueryInformationProcess( h, ProcessBasicInformation, &pbi, sizeof(pbi), NULL );
    printf( "ROW %s basic | status=%08lx exit=%#lx peb=%s\n", who, st, st ? 0ul : (unsigned long)pbi.ExitStatus,
            st ? "-" : pbi.PebBaseAddress ? "nonzero" : "0" );
}

static void exited_child_rows( const char *tag, const char *exe )
{
    PROCESS_INFORMATION pi;
    char cmd[2 * MAX_PATH], who[96];
    HANDLE limited, ct, query;

    snprintf( cmd, sizeof(cmd), "\"%s\" child", exe );
    if (!spawn( exe, cmd, NULL, CREATE_SUSPENDED, FALSE, &pi ))
    {
        printf( "ROW exited %s | create error %lu\n", tag, GetLastError() );
        return;
    }
    limited = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pi.dwProcessId );
    ct = OpenProcess( PROCESS_CREATE_THREAD, FALSE, pi.dwProcessId );
    query = OpenProcess( PROCESS_QUERY_INFORMATION, FALSE, pi.dwProcessId );
    printf( "ROW exited %s handles | creator=%08lx limited=%08lx create-thread=%08lx query=%08lx\n", tag,
            granted( pi.hProcess ), granted( limited ), granted( ct ), granted( query ) );
    snprintf( who, sizeof(who), "exited %s live creator", tag );   wow_rows( who, pi.hProcess );
    snprintf( who, sizeof(who), "exited %s live limited", tag );   wow_rows( who, limited );
    snprintf( who, sizeof(who), "exited %s live query", tag );     wow_rows( who, query );
    ResumeThread( pi.hThread );
    WaitForSingleObject( pi.hProcess, 30000 );
    snprintf( who, sizeof(who), "exited %s dead creator", tag );   wow_rows( who, pi.hProcess );
    snprintf( who, sizeof(who), "exited %s dead limited", tag );   wow_rows( who, limited );
    snprintf( who, sizeof(who), "exited %s dead query", tag );     wow_rows( who, query );
    printf( "ROW exited %s api dead creator | %08lx\n", tag, api_thread( pi.hProcess ) );
    printf( "ROW exited %s api dead query | %08lx\n", tag, api_thread( query ) );
    CloseHandle( limited );
    CloseHandle( ct );
    CloseHandle( query );
    close_pi( &pi, FALSE );
}

static int exited_rows( const char *self, const char *other )
{
    exited_child_rows( "same-arch", self );
    if (other) exited_child_rows( "other-arch", other );
    return 0;
}

/* pcreate OUTER INNER: this probe, protected at OUTER, runs "create INNER" (a protected creator; lab only) */
static int pcreate_rows( const char *self, const char *outer, const char *inner )
{
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 64];
    DWORD wait, code = 0xffffffff;

    snprintf( cmd, sizeof(cmd), "\"%s\" create %s", self, inner );
    if (!spawn( self, cmd, outer, 0, FALSE, &pi ))
    {
        printf( "ROW pcreate %s %s | outer create error %lu\n", outer, inner, GetLastError() );
        return 0;
    }
    wait = WaitForSingleObject( pi.hProcess, 60000 );
    GetExitCodeProcess( pi.hProcess, &code );
    printf( "ROW pcreate %s %s | outer wait=%lu code=%lu\n", outer, inner, wait, code );
    close_pi( &pi, wait != 0 );
    return 0;
}

/* create the probe as a suspended child at level with the thread's debug object set to debug (DEBUG_ONLY_THIS_
 * PROCESS), then remove it again; the creation's error, or ok */
static void debug_create_row( const char *what, const char *self, const char *level, HANDLE debug )
{
    dsetdo_fn set = (dsetdo_fn)(void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "DbgUiSetThreadDebugObject" );
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 16];
    BOOL ok;

    set( debug );
    snprintf( cmd, sizeof(cmd), "\"%s\" child", self );
    ok = spawn( self, cmd, level, CREATE_SUSPENDED | DEBUG_ONLY_THIS_PROCESS, FALSE, &pi );
    printf( "ROW d3 %s | %s err=%lu\n", what, ok ? "ok" : "fail", ok ? 0 : GetLastError() );
    set( NULL );
    if (ok) close_pi( &pi, TRUE );
}

static HANDLE new_debug_object( BOOL inherit )
{
    ncdo_fn create = (ncdo_fn)(void *)GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "NtCreateDebugObject" );
    OBJECT_ATTRIBUTES attr;
    HANDLE h = NULL;

    memset( &attr, 0, sizeof(attr) );
    attr.Length = sizeof(attr);
    attr.Attributes = inherit ? 2 /* OBJ_INHERIT */ : 0;
    if (create( &h, DEBUG_ALL, &attr, 0 )) return NULL;
    return h;
}

/* d3 OUTER TARGET: the explicit debug object at creation of a protected process (D3). The creator and the process
 * that made the debug object must both dominate TARGET. Four rows: an unprotected creator with its own debug object
 * (neither), an unprotected creator with a debug object made by a process protected at OUTER (debugger dominates,
 * creator does not), a creator protected at OUTER with the unprotected caller's debug object (creator dominates,
 * debugger does not), and that creator with its own (both). Lab only: on Windows every level gives 577. */
static int d3_rows( const char *self, const char *outer, const char *target )
{
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 96];
    HANDLE mine = new_debug_object( TRUE );
    DWORD wait, code = 0;

    if (!mine) { printf( "ROW d3 | NtCreateDebugObject failed\n" ); return 1; }
    debug_create_row( "neither", self, target, mine );
    snprintf( cmd, sizeof(cmd), "\"%s\" d3-mid %lu %s %lu", self, (DWORD)(ULONG_PTR)mine, target,
              GetCurrentProcessId() );
    if (!spawn( self, cmd, outer, 0, TRUE, &pi ))
    {
        printf( "ROW d3 mid | create error %lu\n", GetLastError() );
        CloseHandle( mine );
        return 0;
    }
    wait = WaitForSingleObject( pi.hProcess, 60000 );
    GetExitCodeProcess( pi.hProcess, &code );
    close_pi( &pi, wait != 0 );
    /* the mid process duplicated its debug object into this one and exited with the handle value */
    if (!wait && code && code != STILL_ACTIVE)
    {
        debug_create_row( "debugger-dominates creator-not", self, target, (HANDLE)(ULONG_PTR)code );
        CloseHandle( (HANDLE)(ULONG_PTR)code );
    }
    else printf( "ROW d3 debugger-dominates creator-not | no debug object from the mid process (code=%lu)\n", code );
    CloseHandle( mine );
    return 0;
}

static int d3_mid( const char *self, const char *outer_debug, const char *target, const char *caller_pid )
{
    HANDLE theirs = (HANDLE)(ULONG_PTR)strtoul( outer_debug, NULL, 0 ), mine = new_debug_object( FALSE ), caller, dup;

    debug_create_row( "creator-dominates debugger-not", self, target, theirs );
    if (!mine) { printf( "ROW d3 both | NtCreateDebugObject failed\n" ); return 0; }
    debug_create_row( "both", self, target, mine );
    caller = OpenProcess( PROCESS_DUP_HANDLE, FALSE, strtoul( caller_pid, NULL, 0 ) );
    if (!caller || !DuplicateHandle( GetCurrentProcess(), mine, caller, &dup, 0, FALSE, DUPLICATE_SAME_ACCESS ))
    {
        printf( "ROW d3 mid dup | fail err=%lu\n", GetLastError() );
        return 0;
    }
    return (int)(ULONG_PTR)dup;
}

/* the target's command line: this probe's "child", or image (a command line; on the Windows host a Windows-signed
 * program, since this unsigned probe gets 577 at every level) */
static void target_cmd( char *cmd, size_t size, const char *self, const char *image )
{
    if (image) snprintf( cmd, size, "%s", image );
    else snprintf( cmd, size, "\"%s\" child", self );
}

static void d1_dup_row( const char *what, HANDLE h, HANDLE helper, DWORD access, DWORD options )
{
    HANDLE remote = NULL, back = NULL;
    BOOL ok;

    SetLastError( 0xdeadbeef );
    ok = DuplicateHandle( GetCurrentProcess(), h, helper, &remote, access, FALSE, options );
    if (!ok) { printf( "ROW d1 %s | fail err=%lu\n", what, GetLastError() ); return; }
    /* read what the helper holds: bring it back with the same access */
    SetLastError( 0xdeadbeef );
    ok = DuplicateHandle( helper, remote, GetCurrentProcess(), &back, 0, FALSE, DUPLICATE_SAME_ACCESS );
    printf( "ROW d1 %s | ok back=%s err=%lu granted=%#lx\n", what, ok ? "ok" : "fail", ok ? 0 : GetLastError(),
            ok ? granted( back ) : 0 );
    if (ok) CloseHandle( back );
    /* and again, closing the helper's copy (on Wine an APC in the helper, which needs a handle to this process) */
    SetLastError( 0xdeadbeef );
    ok = DuplicateHandle( helper, remote, GetCurrentProcess(), &back, 0, FALSE,
                          DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE );
    printf( "ROW d1 %s close-source | %s err=%lu\n", what, ok ? "ok" : "fail", ok ? 0 : GetLastError() );
    if (ok) CloseHandle( back );
}

/* runs in the holder: creates the target at level, an unrelated unprotected helper, and duplicates the target's
 * handles into the helper */
static int d1_holder( const char *self, const char *level, const char *image )
{
    PROCESS_INFORMATION pi, wi;
    char cmd[2 * MAX_PATH + 16];
    unsigned int i;
    BOOL ok;

    target_cmd( cmd, sizeof(cmd), self, image );
    ok = spawn( NULL, cmd, level, CREATE_SUSPENDED, FALSE, &pi );
    printf( "ROW d1 create %s | %s err=%lu\n", level, ok ? "ok" : "fail", ok ? 0 : GetLastError() );
    if (!ok) return 0;
    printf( "ROW d1 holder handles | process=%#lx thread=%#lx\n", granted( pi.hProcess ), granted( pi.hThread ) );
    /* two destinations: an unprotected helper, and one protected at the holder's own level (SAME: it dominates
     * the target whenever the holder does; for an unprotected holder it is unprotected too) */
    for (i = 0; i < 2; i++)
    {
        const char *dest = i ? "same-level" : "unprotected";
        char what[64];

        snprintf( cmd, sizeof(cmd), "\"%s\" wait", self );
        if (!spawn( self, cmd, i ? "same" : NULL, 0, FALSE, &wi ))
        {
            printf( "ROW d1 %s helper | create error %lu\n", dest, GetLastError() );
            continue;
        }
        snprintf( what, sizeof(what), "%s process same-access", dest );
        d1_dup_row( what, pi.hProcess, wi.hProcess, 0, DUPLICATE_SAME_ACCESS );
        snprintf( what, sizeof(what), "%s process ALL_ACCESS", dest );
        d1_dup_row( what, pi.hProcess, wi.hProcess, PROCESS_ALL_ACCESS, 0 );
        snprintf( what, sizeof(what), "%s process QUERY_LIMITED", dest );
        d1_dup_row( what, pi.hProcess, wi.hProcess, PROCESS_QUERY_LIMITED_INFORMATION, 0 );
        snprintf( what, sizeof(what), "%s process VM_READ", dest );
        d1_dup_row( what, pi.hProcess, wi.hProcess, PROCESS_VM_READ, 0 );
        snprintf( what, sizeof(what), "%s thread same-access", dest );
        d1_dup_row( what, pi.hThread, wi.hProcess, 0, DUPLICATE_SAME_ACCESS );
        snprintf( what, sizeof(what), "%s thread GET_CONTEXT", dest );
        d1_dup_row( what, pi.hThread, wi.hProcess, THREAD_GET_CONTEXT, 0 );
        close_pi( &wi, TRUE );
    }
    close_pi( &pi, TRUE );
    return 0;
}

/* inherit HOLDER TARGET: a holder (protected at HOLDER, or "-" for this probe) creates TARGET and starts children
 * that inherit its process and thread handles: one unprotected, one at the holder's own level ("same"); each child
 * prints what it holds. Inheritance is judged for the child as a duplication is (D1). */
static int inherit_holder( const char *self, const char *level )
{
    PROCESS_INFORMATION pi, ci;
    char cmd[MAX_PATH + 64];
    unsigned int i;
    DWORD wait;
    BOOL ok;

    snprintf( cmd, sizeof(cmd), "\"%s\" child", self );
    ok = spawn( self, cmd, level, CREATE_SUSPENDED, FALSE, &pi );
    printf( "ROW inherit create %s | %s err=%lu\n", level, ok ? "ok" : "fail", ok ? 0 : GetLastError() );
    if (!ok) return 0;
    printf( "ROW inherit holder handles | process=%#lx thread=%#lx\n", granted( pi.hProcess ), granted( pi.hThread ) );
    SetHandleInformation( pi.hProcess, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT );
    SetHandleInformation( pi.hThread, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT );
    for (i = 0; i < 2; i++)
    {
        const char *dest = i ? "same-level" : "unprotected";

        snprintf( cmd, sizeof(cmd), "\"%s\" inh-read %s %lu %lu", self, dest, (DWORD)(ULONG_PTR)pi.hProcess,
                  (DWORD)(ULONG_PTR)pi.hThread );
        if (!spawn( self, cmd, i ? "same" : NULL, 0, TRUE, &ci ))
        {
            printf( "ROW inherit %s child | create error %lu\n", dest, GetLastError() );
            continue;
        }
        wait = WaitForSingleObject( ci.hProcess, 30000 );
        close_pi( &ci, wait != 0 );
    }
    close_pi( &pi, TRUE );
    return 0;
}

static int inherit_read( const char *dest, const char *process, const char *thread )
{
    HANDLE p = (HANDLE)(ULONG_PTR)strtoul( process, NULL, 0 ), t = (HANDLE)(ULONG_PTR)strtoul( thread, NULL, 0 );

    printf( "ROW inherit %s child | process=%#lx thread=%#lx\n", dest, granted( p ), granted( t ) );
    return 0;
}

static int inherit_rows( const char *self, const char *holder, const char *target )
{
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 64];
    DWORD wait, code = 0;

    if (!strcmp( holder, "-" )) return inherit_holder( self, target );
    snprintf( cmd, sizeof(cmd), "\"%s\" inh-holder %s", self, target );
    if (!spawn( self, cmd, holder, 0, FALSE, &pi ))
    {
        printf( "ROW inherit holder | create error %lu\n", GetLastError() );
        return 0;
    }
    wait = WaitForSingleObject( pi.hProcess, 60000 );
    GetExitCodeProcess( pi.hProcess, &code );
    printf( "ROW inherit holder | wait=%lu code=%lu\n", wait, code );
    close_pi( &pi, wait != 0 );
    return 0;
}

/* d2 KIND LEVEL [IMAGE]: an inherited job and a protected child (D2). This probe joins a new job (KIND: nobreak, no
 * breakaway; breakok, JOB_OBJECT_LIMIT_BREAKAWAY_OK; silent, JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK), then creates the
 * target at LEVEL without and with CREATE_BREAKAWAY_FROM_JOB: the creation's result and whether the child is in the
 * job. Run it as its own invocation (the probe stays in the job). */
static int d2_rows( const char *self, const char *kind, const char *level, const char *image )
{
    ipij_fn in_job = (ipij_fn)(void *)GetProcAddress( GetModuleHandleA( "kernel32.dll" ), "IsProcessInJob" );
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    PROCESS_INFORMATION pi;
    char cmd[2 * MAX_PATH + 16];
    HANDLE job = CreateJobObjectA( NULL, NULL );
    unsigned int i;
    BOOL ok, member;

    memset( &limits, 0, sizeof(limits) );
    if (!strcmp( kind, "breakok" )) limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK;
    else if (!strcmp( kind, "silent" )) limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
    if (!SetInformationJobObject( job, JobObjectExtendedLimitInformation, &limits, sizeof(limits) ) ||
        !AssignProcessToJobObject( job, GetCurrentProcess() ))
    {
        printf( "ROW d2 %s %s | job setup error %lu\n", kind, level, GetLastError() );
        return 0;
    }
    for (i = 0; i < 2; i++)
    {
        const char *flag = i ? "breakaway" : "plain";
        target_cmd( cmd, sizeof(cmd), self, image );
        ok = spawn( NULL, cmd, level, CREATE_SUSPENDED | (i ? CREATE_BREAKAWAY_FROM_JOB : 0), FALSE, &pi );
        if (!ok)
        {
            printf( "ROW d2 %s %s %s | fail err=%lu\n", kind, level, flag, GetLastError() );
            continue;
        }
        member = 2;
        SetLastError( 0xdeadbeef );
        if (!in_job || !in_job( pi.hProcess, job, &member )) member = 3;
        printf( "ROW d2 %s %s %s | ok in-job=%s err=%lu granted=%#lx\n", kind, level, flag,
                member == 3 ? "query-failed" : member ? "yes" : "no", member == 3 ? GetLastError() : 0,
                granted( pi.hProcess ) );
        /* IsProcessInJob through a handle with PROCESS_QUERY_LIMITED_INFORMATION alone */
        {
            HANDLE limited = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pi.dwProcessId );
            member = 2;
            SetLastError( 0xdeadbeef );
            if (!limited || !in_job || !in_job( limited, job, &member )) member = 3;
            printf( "ROW d2 %s %s %s limited | in-job=%s err=%lu\n", kind, level, flag,
                    member == 3 ? "query-failed" : member ? "yes" : "no", member == 3 ? GetLastError() : 0 );
            if (limited) CloseHandle( limited );
        }
        close_pi( &pi, TRUE );
    }
    return 0;
}

#ifndef PROC_THREAD_ATTRIBUTE_JOB_LIST
#define PROC_THREAD_ATTRIBUTE_JOB_LIST 0x2000d
#endif

/* jl LEVEL: BWO-8, a job given at creation (PROC_THREAD_ATTRIBUTE_JOB_LIST) to the target at LEVEL ("-": not
 * protected): the creation's result and whether the child is in the job */
static int jl_rows( const char *self, const char *level )
{
    ipij_fn in_job = (ipij_fn)(void *)GetProcAddress( GetModuleHandleA( "kernel32.dll" ), "IsProcessInJob" );
    STARTUPINFOEXA si;
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 16];
    HANDLE job = CreateJobObjectA( NULL, NULL );
    SIZE_T size = 0;
    DWORD value, flags = CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT;
    BOOL ok, member, protect = strcmp( level, "-" ) != 0;
    BOOL use_level = protect && parse_level( level, &value );

    memset( &si, 0, sizeof(si) );
    si.StartupInfo.cb = sizeof(si);
    pInitializeProcThreadAttributeList( NULL, 2, 0, &size );
    si.lpAttributeList = HeapAlloc( GetProcessHeap(), 0, size );
    pInitializeProcThreadAttributeList( si.lpAttributeList, 2, 0, &size );
    pUpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job, sizeof(job),
                                NULL, NULL );
    if (use_level)
        pUpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL,
                                    &value, sizeof(value), NULL, NULL );
    if (protect) flags |= CREATE_PROTECTED_PROCESS;
    snprintf( cmd, sizeof(cmd), "\"%s\" child", self );
    memset( &pi, 0, sizeof(pi) );
    SetLastError( 0xdeadbeef );
    fflush( stdout );
    ok = CreateProcessA( self, cmd, NULL, NULL, FALSE, flags, NULL, NULL, &si.StartupInfo, &pi );
    HeapFree( GetProcessHeap(), 0, si.lpAttributeList );
    if (!ok)
    {
        printf( "ROW jl %s | fail err=%lu\n", level, GetLastError() );
        CloseHandle( job );
        return 0;
    }
    member = 2;
    SetLastError( 0xdeadbeef );
    if (!in_job || !in_job( pi.hProcess, job, &member )) member = 3;
    printf( "ROW jl %s | ok in-job=%s err=%lu granted=%#lx\n", level,
            member == 3 ? "query-failed" : member ? "yes" : "no", member == 3 ? GetLastError() : 0,
            granted( pi.hProcess ) );
    close_pi( &pi, TRUE );
    CloseHandle( job );
    return 0;
}

/* as OUTER ARGS...: this probe, protected at OUTER, runs with ARGS (a protected creator for jl, d2 and the rest;
 * lab only) */
static int as_rows( const char *self, const char *outer, int argc, char **argv )
{
    PROCESS_INFORMATION pi;
    char cmd[2 * MAX_PATH + 256];
    size_t len;
    DWORD wait, code = 0xffffffff;
    int i;

    len = snprintf( cmd, sizeof(cmd), "\"%s\"", self );
    for (i = 0; i < argc && len < sizeof(cmd); i++)
        len += snprintf( cmd + len, sizeof(cmd) - len, " %s", argv[i] );
    if (!spawn( self, cmd, outer, 0, FALSE, &pi ))
    {
        printf( "ROW as %s | outer create error %lu\n", outer, GetLastError() );
        return 0;
    }
    wait = WaitForSingleObject( pi.hProcess, 60000 );
    GetExitCodeProcess( pi.hProcess, &code );
    printf( "ROW as %s | outer wait=%lu code=%lu\n", outer, wait, code );
    close_pi( &pi, wait != 0 );
    return 0;
}

/* d1 HOLDER TARGET: duplication of a handle to a protected process into a process that does not dominate it (D1).
 * A holder protected at HOLDER (or "-": this unprotected probe) creates the target at TARGET; its process handle is
 * duplicated with the same access, with an allowed mask and with a grown mask into this unprotected probe, and the
 * granted masks are read here. Lab only for a protected holder. */
static int d1_rows( const char *self, const char *holder, const char *target, const char *image )
{
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 96];
    DWORD wait, code = 0;

    if (!strcmp( holder, "-" )) return d1_holder( self, target, image );
    snprintf( cmd, sizeof(cmd), "\"%s\" d1-holder %s", self, target );
    if (!spawn( self, cmd, holder, 0, FALSE, &pi ))
    {
        printf( "ROW d1 holder | create error %lu\n", GetLastError() );
        return 0;
    }
    wait = WaitForSingleObject( pi.hProcess, 60000 );
    GetExitCodeProcess( pi.hProcess, &code );
    printf( "ROW d1 holder | wait=%lu code=%lu\n", wait, code );
    close_pi( &pi, wait != 0 );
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
    if (argc >= 3 && !strcmp( argv[1], "child-out" ))
    {
        if (!freopen( argv[2], "w", stdout )) return 3;
        printf( "ROW arch | %d-bit (child)\n", (int)(sizeof(void *) * 8) );
        self_rows( "child" );
        fclose( stdout );
        return 0;
    }
    if (argc >= 3 && !strcmp( argv[1], "ntcreate" )) return ntcreate_rows( argv[2], self );
    if (argc >= 4 && !strcmp( argv[1], "open" ))
        return open_rows( strtoul( argv[2], NULL, 0 ), strtoul( argv[3], NULL, 0 ) );
    if (argc >= 3 && !strcmp( argv[1], "create" )) return create_rows( argv[2], self );
    if (argc >= 2 && !strcmp( argv[1], "b245" )) return b245_rows( self, argc >= 3 ? argv[2] : NULL );
    if (argc >= 2 && !strcmp( argv[1], "exited" )) return exited_rows( self, argc >= 3 ? argv[2] : NULL );
    if (argc >= 4 && !strcmp( argv[1], "pcreate" )) return pcreate_rows( self, argv[2], argv[3] );
    if (argc >= 4 && !strcmp( argv[1], "d3" )) return d3_rows( self, argv[2], argv[3] );
    if (argc >= 5 && !strcmp( argv[1], "d3-mid" )) return d3_mid( self, argv[2], argv[3], argv[4] );
    if (argc >= 4 && !strcmp( argv[1], "d1" )) return d1_rows( self, argv[2], argv[3], argc >= 5 ? argv[4] : NULL );
    if (argc >= 3 && !strcmp( argv[1], "d1-holder" )) return d1_holder( self, argv[2], NULL );
    if (argc >= 4 && !strcmp( argv[1], "d2" )) return d2_rows( self, argv[2], argv[3], argc >= 5 ? argv[4] : NULL );
    if (argc >= 3 && !strcmp( argv[1], "jl" )) return jl_rows( self, argv[2] );
    if (argc >= 4 && !strcmp( argv[1], "as" )) return as_rows( self, argv[2], argc - 3, argv + 3 );
    if (argc >= 4 && !strcmp( argv[1], "inherit" )) return inherit_rows( self, argv[2], argv[3] );
    if (argc >= 3 && !strcmp( argv[1], "inh-holder" )) return inherit_holder( self, argv[2] );
    if (argc >= 5 && !strcmp( argv[1], "inh-read" )) return inherit_read( argv[2], argv[3], argv[4] );
    if (argc >= 2 && !strcmp( argv[1], "wait" )) { Sleep( 30000 ); return 0; }
    fprintf( stderr, "usage: %s query | create LEVEL|same|none | open PID TID | child | b245 [OTHER-ARCH-EXE] | "
             "exited [OTHER-ARCH-EXE] | pcreate OUTER INNER | d3 OUTER TARGET | d1 HOLDER|- TARGET [IMAGE] | "
             "d2 nobreak|breakok|silent LEVEL [IMAGE] | inherit HOLDER|- TARGET | jl LEVEL|- | as OUTER ARGS...\n",
             argv[0] );
    return 2;
}
