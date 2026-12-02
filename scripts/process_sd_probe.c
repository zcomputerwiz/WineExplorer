/*
 * B94 probe: the descriptor a process gets at creation, and what a Low-integrity process of the same user may open
 * on a Medium one (its parent). On Windows a new process's descriptor comes from its token (owner, default DACL,
 * an integrity label with no-write-up and no-read-up), so a Low process gets only the query-limited and
 * synchronize rights on a Medium process of its own user.
 *
 * Usage: process_sd_probe            the parent: prints its own and its main thread's descriptor, starts a Low copy
 *                                    of itself, prints the child's lines and the child's descriptor
 *        process_sd_probe child PID TID  (the Low child) one line per access: name=OPENED or name=error N; the
 *                                    thread lines (thread_*) are for the parent's main thread
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 */

#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <stdio.h>
#include <stdlib.h>

static void try_open( DWORD pid, DWORD access, const char *name )
{
    HANDLE h = OpenProcess( access, FALSE, pid );

    if (h)
    {
        printf( "%s=OPENED\n", name );
        CloseHandle( h );
    }
    else printf( "%s=error %lu\n", name, GetLastError() );
}

static void try_thread( DWORD tid, DWORD access, const char *name )
{
    HANDLE h = OpenThread( access, FALSE, tid );

    if (h)
    {
        printf( "%s=OPENED\n", name );
        CloseHandle( h );
    }
    else printf( "%s=error %lu\n", name, GetLastError() );
}

static void child( DWORD pid, DWORD tid )
{
    try_open( pid, PROCESS_QUERY_LIMITED_INFORMATION, "query_limited" );
    try_open( pid, SYNCHRONIZE, "synchronize" );
    try_open( pid, PROCESS_QUERY_INFORMATION, "query" );
    try_open( pid, PROCESS_VM_READ, "vm_read" );
    try_open( pid, PROCESS_VM_WRITE | PROCESS_VM_OPERATION, "vm_write" );
    try_open( pid, PROCESS_TERMINATE, "terminate" );
    try_open( pid, PROCESS_DUP_HANDLE, "dup_handle" );
    try_open( pid, READ_CONTROL, "read_control" );
    if (!tid) return;
    try_thread( tid, THREAD_QUERY_LIMITED_INFORMATION, "thread_query_limited" );
    try_thread( tid, SYNCHRONIZE, "thread_synchronize" );
    try_thread( tid, THREAD_QUERY_INFORMATION, "thread_query" );
    try_thread( tid, THREAD_GET_CONTEXT, "thread_get_context" );
    try_thread( tid, THREAD_SET_CONTEXT, "thread_set_context" );
    try_thread( tid, THREAD_SUSPEND_RESUME, "thread_suspend" );
    try_thread( tid, THREAD_TERMINATE, "thread_terminate" );
    try_thread( tid, READ_CONTROL, "thread_read_control" );
}

/* the descriptor of a process handle, as SDDL with the user's SID shown as "USER" ("ME" is SDDL's Medium label) */
static void print_sd( HANDLE process, const char *what )
{
    PSECURITY_DESCRIPTOR sd = NULL;
    char *str = NULL, user[256] = "", *p;
    HANDLE token;
    DWORD len, err;
    char buf[512];
    TOKEN_USER *tu = (TOKEN_USER *)buf;

    err = GetSecurityInfo( process, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                           DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &sd );
    if (err)
    {
        printf( "%s=error %lu\n", what, err );
        return;
    }
    if (OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ) &&
        GetTokenInformation( token, TokenUser, buf, sizeof(buf), &len ) && ConvertSidToStringSidA( tu->User.Sid, &p ))
    {
        strncpy( user, p, sizeof(user) - 1 );
        LocalFree( p );
        CloseHandle( token );
    }
    ConvertSecurityDescriptorToStringSecurityDescriptorA( sd, SDDL_REVISION_1, OWNER_SECURITY_INFORMATION |
        GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION, &str, NULL );
    printf( "%s=", what );
    for (p = str; p && *p; )
    {
        if (user[0] && !strncmp( p, user, strlen( user ) )) { printf( "USER" ); p += strlen( user ); }
        else putchar( *p++ );
    }
    printf( "\n" );
    LocalFree( str );
    LocalFree( sd );
}

int main( int argc, char **argv )
{
    SID_IDENTIFIER_AUTHORITY label_auth = SECURITY_MANDATORY_LABEL_AUTHORITY;
    TOKEN_MANDATORY_LABEL tml = { { NULL, SE_GROUP_INTEGRITY } };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char cmd[MAX_PATH + 64], exe[MAX_PATH];
    HANDLE token, low;
    DWORD code;

    if (argc > 2 && !strcmp( argv[1], "child" ))
    {
        child( strtoul( argv[2], NULL, 10 ), argc > 3 ? strtoul( argv[3], NULL, 10 ) : 0 );
        return 0;
    }
    print_sd( GetCurrentProcess(), "self" );
    print_sd( GetCurrentThread(), "self_thread" );

    /* a Low copy of this program */
    GetModuleFileNameA( NULL, exe, sizeof(exe) );
    snprintf( cmd, sizeof(cmd), "\"%s\" child %lu %lu", exe, GetCurrentProcessId(), GetCurrentThreadId() );
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT |
                           TOKEN_ASSIGN_PRIMARY, &token ) ||
        !DuplicateTokenEx( token, 0, NULL, SecurityImpersonation, TokenPrimary, &low ) ||
        !AllocateAndInitializeSid( &label_auth, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0,
                                   &tml.Label.Sid ) ||
        !SetTokenInformation( low, TokenIntegrityLevel, &tml, sizeof(tml) + GetLengthSid( tml.Label.Sid ) ))
    {
        printf( "low_token=error %lu\n", GetLastError() );
        return 1;
    }
    fflush( stdout );
    if (!CreateProcessAsUserA( low, NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        printf( "low_child=error %lu\n", GetLastError() );
        return 1;
    }
    WaitForSingleObject( pi.hProcess, 30000 );
    GetExitCodeProcess( pi.hProcess, &code );
    print_sd( pi.hProcess, "low_child" );
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    return 0;
}
