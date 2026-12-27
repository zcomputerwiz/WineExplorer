/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * evtlog-write-test: wex_evtlog_write (wine/wex_evtlog_write.h) against a stand-in for the EventLog service that is busy, takes the
 * event, refuses it, says nothing or is not there (scripts/evtlog-write-check.sh).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "wine/wex_eventlog.h"   /* -idirafter wine/include */

#undef WEX_EVTLOG_PIPE
#define WEX_EVTLOG_PIPE L"\\\\.\\pipe\\evtlog-write-test"
#include "wine/wex_evtlog_write.h"

static int failures;
static BYTE seen[2][4096];
static DWORD seen_size[2];

static void check( BOOL ok, const char *what, DWORD value )
{
    printf( "%s %s (%lu)\n", ok ? "PASS" : "FAIL", what, value );
    if (!ok) failures++;
}

/* one instance: a client holds it for 1.5 s, then the writer is served; how 0: takes the event, 5: refuses it, ~0: says nothing */
static DWORD WINAPI service( void *arg )
{
    DWORD how = (DWORD)(ULONG_PTR)arg, i, got;
    HANDLE pipe = CreateNamedPipeW( WEX_EVTLOG_PIPE, PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE, 1, 4096, 4096,
                                    0, NULL ), holder;

    holder = CreateFileW( WEX_EVTLOG_PIPE, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL );
    Sleep( 1500 );
    CloseHandle( holder );
    DisconnectNamedPipe( pipe );
    ConnectNamedPipe( pipe, NULL );
    for (i = 0; i < 2 && ReadFile( pipe, seen[i], sizeof(seen[i]), &seen_size[i], NULL ); i++)
    {
        struct wex_evtlog_header reply = { WEX_EVTLOG_MAGIC, WEX_EVTLOG_VERSION, 0, sizeof(reply), how, 77 };

        if (how == ~0u) Sleep( 8000 );
        else WriteFile( pipe, &reply, sizeof(reply), &got, NULL );
    }
    CloseHandle( pipe );
    return 0;
}

static DWORD write_one( DWORD how, DWORD *ms )
{
    static const WCHAR *const strings[] = { L"package.msi", L"", L"third" };
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    HANDLE thread = CreateThread( NULL, 0, service, (void *)(ULONG_PTR)how, 0, NULL ), plain;
    DWORD ret;
    PSID sid;

    memset( seen_size, 0, sizeof(seen_size) );
    AllocateAndInitializeSid( &nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &sid );
    Sleep( 500 );
    plain = CreateFileW( WEX_EVTLOG_PIPE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL );
    check( plain == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY, "the pipe is busy", GetLastError() );
    *ms = GetTickCount();
    ret = wex_evtlog_write( L"Source", EVENTLOG_WARNING_TYPE, 1234, sid, strings, 3 );
    *ms = GetTickCount() - *ms;
    WaitForSingleObject( thread, 20000 );
    FreeSid( sid );
    return ret;
}

int main( void )
{
    static const WCHAR texts[] = L"package.msi\0\0third";
    const struct wex_evtlog_header *hdr = (void *)seen[1];
    const struct wex_evtlog_report *report = (void *)(hdr + 1);
    DWORD ms, ret;

    setvbuf( stdout, NULL, _IONBF, 0 );
    ret = write_one( 0, &ms );
    check( !ret, "the event is written", ret );
    check( ms >= 700 && ms < 5000, "after a wait, ms", ms );
    check( seen_size[0] == sizeof(*hdr) + sizeof(struct wex_evtlog_open) + sizeof(L"Source") &&
           !memcmp( seen[0] + sizeof(*hdr) + sizeof(struct wex_evtlog_open), L"Source", sizeof(L"Source") ), "the source", seen_size[0] );
    check( seen_size[1] == hdr->size && hdr->op == WEX_EVTLOG_REPORT && hdr->handle == 77, "the report's header", hdr->handle );
    check( report->event_id == 1234 && report->type == EVENTLOG_WARNING_TYPE && report->num_strings == 3 && report->sid_size == 12 &&
           report->strings_size == sizeof(texts) && !memcmp( (BYTE *)(report + 1) + 12, texts, sizeof(texts) ) &&
           hdr->size == sizeof(*hdr) + sizeof(*report) + 12 + sizeof(texts), "the report", report->strings_size );
    ret = write_one( 5, &ms );
    check( ret == 5, "a refusal is told", ret );
    ret = write_one( ~0u, &ms );
    check( ret == ERROR_TIMEOUT && ms < 9000, "a service that says nothing", ret );
    ret = wex_evtlog_write( L"Source", EVENTLOG_WARNING_TYPE, 1234, NULL, NULL, 0 );
    check( ret == ERROR_FILE_NOT_FOUND, "no service", ret );
    printf( "evtlog-write-test=%s\n", failures ? "FAIL" : "PASS" );
    return failures != 0;
}
