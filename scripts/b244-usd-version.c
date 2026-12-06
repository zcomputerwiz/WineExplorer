/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * B244's version-field right (docs/KNOWN_BUGS.md B244; scripts/lab/b244-usd-handover.sh): run as the first process of
 * a fresh Wine server whose wineboot reports an invalid version (the registry's CurrentMajorVersionNumber 11), so
 * that it is the user shared data's sender and its wineboot --init's right was spent on a refused call: the version
 * fields are still unset (NtSystemRoot, the server's own, is set). It then starts copies of itself through NtCreateUserProcess, with and without
 * NEW_PROCESS_WEX_USD_VERSION, and checks the server's answers to set_user_shared_data_version:
 *   - the sender itself and a child started without the flag are refused (STATUS_ACCESS_DENIED);
 *   - a parentless process that is not the sender (a Unix script runs it) starts a child with the flag: refused;
 *   - a child of the sender starts a child with the flag naming the sender as its parent (PS_ATTRIBUTE_PARENT_PROCESS):
 *     refused;
 *   - a child of a granted child, started with the flag by it, is refused;
 *   - a granted child: an out-of-range product type is refused (STATUS_INVALID_PARAMETER) and nothing is written, and
 *     its right is then gone (the next call refused);
 *   - another granted child: its first call succeeds, a second is refused;
 *   - after that write, a further child of the sender started with the flag is refused (set once per server).
 * Usage: b244-usd-version.exe SCRIPT OUT, SCRIPT a Unix script that runs "this-program f-parent > OUT" (Windows paths).
 * Prints "ok ..." / "FAIL ..." lines and "version-right=PASS" or "=FAIL". Lab only: it speaks the server protocol
 * directly, so the request number and the request header's size come from the build (-DREQ_SET_USD_VERSION=N
 * -DREQ_PAD=N, see b244-usd-handover.sh).
 */
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef REQ_SET_USD_VERSION
#error "build with -DREQ_SET_USD_VERSION=<the request's number in include/wine/server_protocol.h>"
#endif
#ifndef REQ_PAD
#define REQ_PAD 22
#endif
#define NEW_PROCESS_WEX_USD_VERSION 0x20000000
#ifndef STATUS_ACCESS_DENIED
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022)
#endif
#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000D)
#endif
#define GOOD_BUILD 19045
#define GOOD_MAJOR 10

/* the server protocol's request layout (include/wine/server.h, server_protocol.h) */
struct request_header { int req; unsigned int request_size; unsigned int reply_size; };
struct reply_header { unsigned int error; unsigned int reply_size; };
struct usd_version_request
{
    struct request_header header;
    unsigned int build, major, minor, product_type, suite_mask;
};
struct server_iovec { const void *ptr; unsigned int size; };
struct server_request_info
{
    union { int pad[REQ_PAD]; struct usd_version_request req; struct reply_header reply; } u;
    unsigned int data_count;
    void *reply_data;
    struct server_iovec data[5];
};

typedef unsigned int (CDECL *wine_server_call_t)( void * );
typedef NTSTATUS (NTAPI *create_params_t)( RTL_USER_PROCESS_PARAMETERS **, UNICODE_STRING *, UNICODE_STRING *,
                                           UNICODE_STRING *, UNICODE_STRING *, void *, UNICODE_STRING *,
                                           UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *, ULONG );
typedef NTSTATUS (NTAPI *create_user_process_t)( HANDLE *, HANDLE *, ACCESS_MASK, ACCESS_MASK, void *, void *, ULONG,
                                                 ULONG, RTL_USER_PROCESS_PARAMETERS *, void *, void * );

#define USD ((const volatile BYTE *)0x7ffe0000)
#define USD_ULONG(off) (*(const volatile ULONG *)(USD + (off)))
static wine_server_call_t server_call;
static int failures;

static void check( int cond, const char *what, unsigned long got )
{
    if (cond) printf( "ok %s (%#lx)\n", what, got );
    else { printf( "FAIL %s (got %#lx)\n", what, got ); failures++; }
    fflush( stdout );
}

/* a valid version (Windows 10, build GOOD_BUILD) with PRODUCT_TYPE */
static unsigned int set_version( unsigned int product_type )
{
    struct server_request_info info;

    memset( &info, 0, sizeof(info) );
    info.u.req.header.req = REQ_SET_USD_VERSION;
    info.u.req.build = GOOD_BUILD;
    info.u.req.major = GOOD_MAJOR;
    info.u.req.minor = 0;
    info.u.req.suite_mask = 0x100;
    info.u.req.product_type = product_type;
    return server_call( &info );
}

/* start this program with ARGS, with or without the version right's flag, as a child of PARENT (0: this process);
 * wait for it and return its exit code */
static DWORD start_self( const WCHAR *args, ULONG flags, HANDLE parent )
{
    create_params_t create_params = (void *)GetProcAddress( GetModuleHandleA( "ntdll" ), "RtlCreateProcessParametersEx" );
    create_user_process_t create = (void *)GetProcAddress( GetModuleHandleA( "ntdll" ), "NtCreateUserProcess" );
    WCHAR path[MAX_PATH], ntpath[MAX_PATH + 8], cmdline[2 * MAX_PATH];
    UNICODE_STRING image, cmd;
    RTL_USER_PROCESS_PARAMETERS *params = NULL;
    struct { SIZE_T size; ULONG_PTR rest[16]; } create_info;
    struct { SIZE_T total; struct { ULONG_PTR attr; SIZE_T size; void *value; SIZE_T *ret; } a[2]; } attrs;
    HANDLE process = 0, thread = 0;
    DWORD code = 0xdead;
    NTSTATUS status;

    GetModuleFileNameW( NULL, path, MAX_PATH );
    swprintf( ntpath, MAX_PATH + 8, L"\\??\\%ls", path );
    swprintf( cmdline, 2 * MAX_PATH, L"\"%ls\" %ls", path, args );
    RtlInitUnicodeString( &image, path );
    RtlInitUnicodeString( &cmd, cmdline );
    if (create_params( &params, &image, NULL, NULL, &cmd, NULL, NULL, NULL, NULL, NULL, 1 /* normalized */ )) return code;
    memset( &create_info, 0, sizeof(create_info) );
    create_info.size = sizeof(SIZE_T) * 11;   /* PS_CREATE_INFO */
    memset( &attrs, 0, sizeof(attrs) );
    attrs.total = sizeof(SIZE_T) + (parent ? 2 : 1) * sizeof(attrs.a[0]);
    attrs.a[0].attr = 0x20005;                /* PS_ATTRIBUTE_IMAGE_NAME */
    attrs.a[0].size = wcslen( ntpath ) * sizeof(WCHAR);
    attrs.a[0].value = ntpath;
    attrs.a[1].attr = 0x60000;                /* PS_ATTRIBUTE_PARENT_PROCESS */
    attrs.a[1].size = sizeof(HANDLE);
    attrs.a[1].value = parent;
    status = create( &process, &thread, PROCESS_ALL_ACCESS, THREAD_ALL_ACCESS, NULL, NULL, flags, 0, params,
                     &create_info, &attrs );
    if (status) { printf( "cannot start %ls: %#lx\n", args, (unsigned long)status ); return code; }
    WaitForSingleObject( process, 60000 );
    GetExitCodeProcess( process, &code );
    CloseHandle( thread );
    CloseHandle( process );
    return code;
}

/* start the Unix script SCRIPT (a Windows path) and wait for it */
static void run_script( const char *script )
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 4];

    snprintf( cmd, sizeof(cmd), "\"%s\"", script );
    if (!CreateProcessA( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        printf( "cannot start %s: %lu\n", script, GetLastError() );
        return;
    }
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
}

/* the code a child printed to the file OUT ("code=0x..."), or 0xdead */
static DWORD read_code( const char *out )
{
    FILE *f = fopen( out, "r" );
    unsigned long code = 0xdead;

    if (!f) return 0xdead;
    if (fscanf( f, "code=%lx", &code ) != 1) code = 0xdead;
    fclose( f );
    return code;
}

int main( int argc, char **argv )
{
    server_call = (wine_server_call_t)GetProcAddress( GetModuleHandleA( "ntdll" ), "wine_server_call" );
    if (!server_call) { printf( "not Wine\nversion-right=FAIL\n" ); return 2; }

    /* children: their result in the exit code, the server's status of each call in turn */
    if (argc >= 2 && !strcmp( argv[1], "call-good" )) return set_version( 1 );
    if (argc >= 2 && !strcmp( argv[1], "call-bad-then-good" ))
    {
        unsigned int first = set_version( 9 ), second = set_version( 1 );
        return first == STATUS_INVALID_PARAMETER && second == STATUS_ACCESS_DENIED ? 0 : 1;
    }
    if (argc >= 2 && !strcmp( argv[1], "call-twice" ))
    {
        unsigned int first = set_version( 1 ), second = set_version( 1 );
        return !first && second == STATUS_ACCESS_DENIED ? 0 : 1;
    }
    if (argc >= 2 && !strcmp( argv[1], "grandchild" ))
        return start_self( L"call-good", NEW_PROCESS_WEX_USD_VERSION, 0 );
    /* a child of the sender: a child with the flag, the sender (PID) named as its parent */
    if (argc >= 3 && !strcmp( argv[1], "g-parent" ))
    {
        HANDLE sender = OpenProcess( PROCESS_ALL_ACCESS, FALSE, strtoul( argv[2], NULL, 10 ) );

        if (!sender) return 0xbad;
        return start_self( L"call-good", NEW_PROCESS_WEX_USD_VERSION, sender );
    }
    /* parentless, not the sender (a Unix script started it): a child with the flag; its code on stdout */
    if (argc >= 2 && !strcmp( argv[1], "f-parent" ))
    {
        printf( "code=%#lx\n", (unsigned long)start_self( L"call-good", NEW_PROCESS_WEX_USD_VERSION, 0 ) );
        return 0;
    }

    /* the sender */
    if (argc < 3) { printf( "usage: b244-usd-version SCRIPT OUT\nversion-right=FAIL\n" ); return 2; }
    {
        WCHAR args[32];
        DWORD code;
        int i;

        check( USD_ULONG(0x26c) == 0 && USD_ULONG(0x264) == 0 && USD[0x268] == 0,
               "the invalid version of the sender's wineboot was not published", USD_ULONG(0x26c) );
        check( !memcmp( (const void *)(USD + 0x30), L"C:\\windows", sizeof(L"C:\\windows") ),
               "NtSystemRoot is set without a published version", USD[0x30] );
        check( set_version( 1 ) == STATUS_ACCESS_DENIED, "the sender itself is refused", 0 );
        code = start_self( L"call-good", 0, 0 );
        check( code == STATUS_ACCESS_DENIED, "a child started without the flag is refused", code );
        run_script( argv[1] );
        /* a Unix process's handle does not wait for it: the child's line, once written */
        for (code = 0xdead, i = 0; code == 0xdead && i < 600; i++) { Sleep( 100 ); code = read_code( argv[2] ); }
        check( code == STATUS_ACCESS_DENIED, "a flagged child of a parentless process that is not the sender is refused",
               code );
        swprintf( args, 32, L"g-parent %lu", GetCurrentProcessId() );
        code = start_self( args, 0, 0 );
        check( code == STATUS_ACCESS_DENIED, "a flagged child naming the sender as parent from another process is refused",
               code );
        code = start_self( L"grandchild", NEW_PROCESS_WEX_USD_VERSION, 0 );
        check( code == STATUS_ACCESS_DENIED, "a granted child's own child is refused", code );
        check( USD_ULONG(0x26c) == 0, "nothing was written so far", USD_ULONG(0x26c) );
        code = start_self( L"call-bad-then-good", NEW_PROCESS_WEX_USD_VERSION, 0 );
        check( code == 0, "a bad product type is refused, and the right is gone after it", code );
        check( USD_ULONG(0x26c) == 0 && USD_ULONG(0x264) == 0, "nothing was written by the bad call", USD_ULONG(0x264) );
        code = start_self( L"call-twice", NEW_PROCESS_WEX_USD_VERSION, 0 );
        check( code == 0, "a granted child's first call succeeds and a second is refused", code );
        check( USD_ULONG(0x26c) == GOOD_MAJOR && USD_ULONG(0x260) == GOOD_BUILD && USD_ULONG(0x264) == 1 &&
               USD[0x268] == 1, "the granted child's version is published", USD_ULONG(0x260) );
        code = start_self( L"call-good", NEW_PROCESS_WEX_USD_VERSION, 0 );
        check( code == STATUS_ACCESS_DENIED, "a flagged child of the sender after the write is refused (once per server)",
               code );
    }
    printf( "version-right=%s\n", failures ? "FAIL" : "PASS" );
    return failures != 0;
}
