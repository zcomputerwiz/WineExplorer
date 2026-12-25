/*
 * What the shell starts for other programs of its user: the test of wexshell's startpipe.c and of its two clients
 *
 * Copyright 2026 WineExplorer contributors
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

/* run-shell-start.sh runs it; every file is in C:\starttest.
 *   starttest shell FAMILY      with the shell: who may ask for what, malformed requests, limits; then as an elevated program
 *   starttest noshell FAMILY    no shell: an elevated program gets an error, an ordinary one activates
 *   starttest impostor FAMILY   somebody else has the pipe's name: nobody talks to it
 *   starttest elevshell FAMILY  a shell that is elevated itself has no pipe
 *   starttest noscreen FAMILY   the script has started a broker as the session starter does (WEX_NO_SCREEN), and then a shell: it has ended
 *   starttest late FAMILY       the script starts such a broker while the shell is there: the shell's serves
 *   starttest helper FAMILY     the application launches its full-trust process, which shows a window for 10 s
 *   starttest switch FAMILY     turns elevation enforcement on until the file shell-is-up is there: the desktop's process gives itself an
 *                               administrator's token where it is off, so a shell of a plain prefix is elevated; on an installed machine
 *                               it is not. The switch is live in a plain prefix (server/registry.c).
 * Roles that it starts itself: elevated, elevated-none, elevated-switch, contained; the package's application is "app ...", its full-trust process
 * is started with /InvokerPRAID:. */

#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <sddl.h>
#include <shobjidl.h>
#include <roapi.h>
#include <winstring.h>
#include <asyncinfo.h>
#include <tlhelp32.h>

#include "wine/wex_pipe.h"
#include "wine/wex_shell_start.h"
#include "wine/appservice_broker.h"
#include "wine/wex_toast.h"

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#define DIR L"C:\\starttest\\"
#define EXEC_FAILURE ((HRESULT)0x8027025b)

static int failures;
static const WCHAR *log_name;       /* a role without a console writes here, too */

static void append_file( const WCHAR *name, const char *text )
{
    WCHAR path[MAX_PATH];
    HANDLE file;
    DWORD done;

    swprintf( path, MAX_PATH, DIR L"%ls", name );
    file = CreateFileW( path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return;
    WriteFile( file, text, strlen( text ), &done, NULL );
    CloseHandle( file );
}

static void say( const char *format, ... )
{
    char text[1200];
    va_list args;

    va_start( args, format );
    vsnprintf( text, sizeof(text), format, args );
    va_end( args );
    /* who started an elevated role shows its file */
    if (log_name) append_file( log_name, text );
    else
    {
        printf( "%s", text );
        fflush( stdout );
    }
}

static void check( BOOL ok, const char *what, ... )
{
    char text[1000];
    va_list args;

    va_start( args, what );
    vsnprintf( text, sizeof(text), what, args );
    va_end( args );
    say( "%s %s\n", ok ? "PASS" : "FAIL", text );
    if (!ok) failures++;
}

static void remove_file( const WCHAR *name )
{
    WCHAR path[MAX_PATH];

    swprintf( path, MAX_PATH, DIR L"%ls", name );
    DeleteFileW( path );
}

/* a file that ends with a line "end"; free() it */
static char *read_file( const WCHAR *name, DWORD timeout )
{
    DWORD start = GetTickCount(), size, done;
    WCHAR path[MAX_PATH];
    char *text;
    HANDLE file;

    swprintf( path, MAX_PATH, DIR L"%ls", name );
    for (;;)
    {
        file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL );
        if (file != INVALID_HANDLE_VALUE)
        {
            size = GetFileSize( file, NULL );
            text = calloc( 1, size + 1 );
            if (!ReadFile( file, text, size, &done, NULL )) text[0] = 0;
            CloseHandle( file );
            if (strstr( text, "end\n" )) return text;
            free( text );
        }
        if (GetTickCount() - start > timeout) return NULL;
        Sleep( 100 );
    }
}

static BOOL token_flag( HANDLE token, TOKEN_INFORMATION_CLASS class )
{
    DWORD value = 0, len;

    return GetTokenInformation( token, class, &value, sizeof(value), &len ) && value;
}

static BOOL own_flag( TOKEN_INFORMATION_CLASS class )
{
    HANDLE token;
    BOOL ret;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    ret = token_flag( token, class );
    CloseHandle( token );
    return ret;
}

/* ---- processes ---- */

static HANDLE linked_token(void)
{
    TOKEN_LINKED_TOKEN linked = { 0 };
    HANDLE token;
    DWORD len;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return NULL;
    if (!GetTokenInformation( token, TokenLinkedToken, &linked, sizeof(linked), &len )) linked.LinkedToken = NULL;
    CloseHandle( token );
    return linked.LinkedToken;
}

/* a command line with the full token that belongs to this program's; its process or NULL */
static HANDLE start_elevated( const WCHAR *image, WCHAR *cmdline )
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE token = linked_token();

    if (!token)
    {
        say( "INFO no linked token\n" );
        return NULL;
    }
    if (!CreateProcessAsUserW( token, image, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        say( "INFO cannot start an elevated program, error %lu\n", GetLastError() );
        CloseHandle( token );
        return NULL;
    }
    CloseHandle( token );
    CloseHandle( pi.hThread );
    return pi.hProcess;
}

/* a role of this program, elevated; its failures count here and its lines are shown */
static void elevated_role( const WCHAR *role, const WCHAR *family )
{
    WCHAR path[MAX_PATH], cmdline[2 * MAX_PATH];
    HANDLE process;
    DWORD code = ~0u;
    char *text;

    remove_file( L"elevated.txt" );
    GetModuleFileNameW( NULL, path, MAX_PATH );
    swprintf( cmdline, ARRAY_SIZE(cmdline), L"\"%ls\" %ls %ls", path, role, family );
    if ((process = start_elevated( path, cmdline )))
    {
        if (WaitForSingleObject( process, 120000 ) || !GetExitCodeProcess( process, &code )) code = ~0u;
        CloseHandle( process );
    }
    if ((text = read_file( L"elevated.txt", 1000 )))
    {
        printf( "%s", text );
        fflush( stdout );
    }
    free( text );
    check( !code, "the elevated role \"%ls\": %ld failures", role, code );
}

static unsigned int count_processes( const WCHAR *image, BOOL kill )
{
    HANDLE snapshot = CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 ), process;
    PROCESSENTRY32W entry = { sizeof(entry) };
    unsigned int count = 0;
    BOOL ok;

    for (ok = Process32FirstW( snapshot, &entry ); ok; ok = Process32NextW( snapshot, &entry ))
    {
        if (_wcsicmp( entry.szExeFile, image )) continue;
        count++;
        if (!kill || !(process = OpenProcess( PROCESS_TERMINATE | SYNCHRONIZE, FALSE, entry.th32ProcessID ))) continue;
        TerminateProcess( process, 0 );
        WaitForSingleObject( process, 5000 );
        CloseHandle( process );
    }
    CloseHandle( snapshot );
    return count;
}

/* ---- the pipes ---- */

static BOOL user_pipe_name( const WCHAR *prefix, WCHAR *name, UINT max )
{
    WCHAR start[256];

    if (!wex_shell_start_pipe_name( start, ARRAY_SIZE(start) )) return FALSE;
    swprintf( name, max, L"%ls%ls", prefix, start + wcslen( WEX_SHELL_START_PIPE_PREFIX ) );
    return TRUE;
}

static BOOL broker_answers( DWORD timeout )
{
    DWORD start = GetTickCount();
    WCHAR name[256];
    HANDLE pipe;

    if (!user_pipe_name( APPSERVICE_PIPE_PREFIX, name, ARRAY_SIZE(name) )) return FALSE;
    for (;;)
    {
        if ((pipe = wex_pipe_connect( name, 500 )) != INVALID_HANDLE_VALUE)
        {
            CloseHandle( pipe );
            return TRUE;
        }
        if (GetTickCount() - start > timeout) return FALSE;
        Sleep( 100 );
    }
}

static HANDLE connect_shell(void)
{
    WCHAR name[256];

    if (!wex_shell_start_pipe_name( name, ARRAY_SIZE(name) )) return INVALID_HANDLE_VALUE;
    return wex_pipe_connect( name, 2000 );
}

/* a message as it is; 0 and the answer, or the error of the pipe */
static DWORD send_raw( const void *message, DWORD size, struct wex_shell_start_answer *answer )
{
    HANDLE pipe = connect_shell(), event;
    DWORD err, got = 0;

    memset( answer, 0, sizeof(*answer) );
    if (pipe == INVALID_HANDLE_VALUE) return GetLastError();
    event = CreateEventW( NULL, TRUE, FALSE, NULL );
    err = wex_pipe_transact( pipe, message, size, answer, sizeof(*answer), &got, event, 20000 );
    CloseHandle( event );
    CloseHandle( pipe );
    if (!err && got != sizeof(*answer)) err = ERROR_INVALID_DATA;
    return err;
}

static struct wex_shell_start_request *make_request( UINT16 kind, const WCHAR *text, UINT len, UINT id_len, DWORD *size )
{
    struct wex_shell_start_request *request;

    *size = sizeof(*request) + len * sizeof(WCHAR);
    request = calloc( 1, *size + 16 );
    request->magic = WEX_SHELL_START_MAGIC;
    request->version = WEX_SHELL_START_VERSION;
    request->kind = kind;
    request->size = *size;
    request->id_len = id_len;
    if (len) memcpy( request + 1, text, len * sizeof(WCHAR) );
    return request;
}

static HRESULT ask_application( const WCHAR *text, UINT len, UINT id_len )
{
    struct wex_shell_start_request *request;
    struct wex_shell_start_answer answer;
    DWORD size, err;

    request = make_request( WEX_SHELL_START_APPLICATION, text, len, id_len, &size );
    err = send_raw( request, size, &answer );
    free( request );
    return err ? HRESULT_FROM_WIN32( err ) : answer.hr;
}

static void hung_up( const void *message, DWORD size, const char *what )
{
    struct wex_shell_start_answer answer;
    DWORD err = send_raw( message, size, &answer );

    check( err && err != ERROR_TIMEOUT && err != ERROR_FILE_NOT_FOUND, "%s: no answer, error %lu", what, err );
}

static void malformed_requests(void)
{
    struct wex_shell_start_request *request;
    DWORD size;
    BYTE *large;

    request = make_request( WEX_SHELL_START_BROKER, NULL, 0, 0, &size );
    request->magic++;
    hung_up( request, size, "another magic number" );
    request->magic--;
    request->version++;
    hung_up( request, size, "another version" );
    request->version--;
    request->kind = 99;
    hung_up( request, size, "an unknown kind" );
    request->kind = WEX_SHELL_START_BROKER;
    request->size++;
    hung_up( request, size, "a size that is not the message's" );
    request->size = size + 1;
    hung_up( request, size + 1, "half a character" );
    request->size = size;
    request->id_len = 1;
    hung_up( request, size, "an id longer than the message" );
    request->id_len = ~0u;
    hung_up( request, size, "an id of 4 G characters" );
    hung_up( request, sizeof(UINT32), "four bytes" );
    free( request );

    large = calloc( 1, WEX_SHELL_START_MESSAGE + 64 );
    request = (struct wex_shell_start_request *)large;
    request->magic = WEX_SHELL_START_MAGIC;
    request->version = WEX_SHELL_START_VERSION;
    request->kind = WEX_SHELL_START_APPLICATION;
    request->size = WEX_SHELL_START_MESSAGE + 64;
    hung_up( large, WEX_SHELL_START_MESSAGE + 64, "a message over 64 KB" );
    free( large );
}

/* connections that say nothing: six of a process, and they are sent away after 3 s */
static void silent_connections(void)
{
    DWORD start, done, err, alive = 0, elapsed;
    HANDLE pipes[7], event = CreateEventW( NULL, TRUE, FALSE, NULL );
    struct wex_shell_start_answer answer;
    struct wex_shell_start_request *request;
    DWORD size;
    BYTE byte;
    int i;

    Sleep( 1000 );      /* the shell may still count the last connection of the test before */
    start = GetTickCount();
    for (i = 0; i < ARRAY_SIZE(pipes); i++) pipes[i] = connect_shell();
    err = wex_pipe_io( pipes[6], FALSE, &byte, 1, &done, event, 1000 );
    check( pipes[6] == INVALID_HANDLE_VALUE || (err && err != ERROR_TIMEOUT), "the seventh connection of a process is closed, error %lu", err );
    for (i = 0; i < 6; i++) if (wex_pipe_io( pipes[i], FALSE, &byte, 1, &done, event, 10 ) == ERROR_TIMEOUT) alive++;
    check( alive == 6, "%lu of six stay", alive );
    err = wex_pipe_io( pipes[0], FALSE, &byte, 1, &done, event, 15000 );
    elapsed = GetTickCount() - start;
    check( err && err != ERROR_TIMEOUT && elapsed >= 2500, "one that says nothing is sent away after %lu ms", elapsed );
    for (i = 0; i < ARRAY_SIZE(pipes); i++) if (pipes[i] != INVALID_HANDLE_VALUE) CloseHandle( pipes[i] );
    CloseHandle( event );
    Sleep( 1000 );
    request = make_request( WEX_SHELL_START_BROKER, NULL, 0, 0, &size );
    err = send_raw( request, size, &answer );
    check( !err && answer.hr == S_OK, "after that the shell still answers: error %lu, %#lx", err, answer.hr );
    free( request );
}

/* ---- activation ---- */

static HRESULT activate( const WCHAR *family, const WCHAR *app, const WCHAR *arguments, DWORD *pid )
{
    IApplicationActivationManager *manager;
    WCHAR id[256];
    HRESULT hr;

    *pid = 0;
    swprintf( id, ARRAY_SIZE(id), L"%ls!%ls", family, app );
    if (FAILED(hr = CoCreateInstance( &CLSID_ApplicationActivationManager, NULL, CLSCTX_INPROC_SERVER,
                                      &IID_IApplicationActivationManager, (void **)&manager ))) return hr;
    hr = IApplicationActivationManager_ActivateApplication( manager, id, arguments, AO_NONE, pid );
    IApplicationActivationManager_Release( manager );
    return hr;
}

/* activates the application and compares what it says about itself */
static void activation_works( const WCHAR *family, const WCHAR *arguments, const char *what )
{
    char expect[400], *text;
    DWORD pid;
    HRESULT hr;

    remove_file( L"app.txt" );
    hr = activate( family, L"App", arguments, &pid );
    text = hr == S_OK ? read_file( L"app.txt", 20000 ) : NULL;
    snprintf( expect, sizeof(expect), "pid %lu elevated 0 contained 0 packaged 1 length %u first %.60ls\nend\n", pid,
              (unsigned int)wcslen( arguments ), arguments );
    check( hr == S_OK && text && !strcmp( text, expect ), "%s: %#lx pid %lu, %s", what, hr, pid, text ? text : "(nothing)" );
    free( text );
}

static void activation_fails( const WCHAR *family, HRESULT expect, const char *what )
{
    DWORD pid;
    HRESULT hr;
    char *text;

    remove_file( L"app.txt" );
    hr = activate( family, L"App", L"app none", &pid );
    text = read_file( L"app.txt", 2000 );
    check( hr == expect && !pid && !text, "%s: %#lx pid %lu, the application %s", what, hr, pid, text ? "runs" : "does not run" );
    free( text );
}

/* ---- roles ---- */

static void token_broker_starts( const char *who );

static int run_elevated( const WCHAR *family )
{
    static const WCHAR *const bad[] = { L"NoExclamationMark", L"!App", L"Family_1234567890abc!", L"..\\..\\x!App", L"Family_123!App;x",
                                        L"Fam ily!App", L"Family_123!App!App" };
    WCHAR *text, id[256];
    BOOL found;
    HRESULT hr;
    DWORD pid;
    UINT i;

    log_name = L"elevated.txt";
    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    check( own_flag( TokenElevation ), "this role is elevated" );
    hr = wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, 10000, NULL, &found );
    check( found && hr == S_OK, "elevated: the broker is started, the server is the shell: found %d, %#lx", found, hr );
    token_broker_starts( "elevated" );
    activation_works( family, L"app one \"two  three\" four", "elevated: an application is ordinary" );
    if ((text = malloc( 20001 * sizeof(WCHAR) )))
    {
        for (i = 0; i < 20000; i++) text[i] = 'a' + i % 26;
        memcpy( text, L"app ", 4 * sizeof(WCHAR) );
        text[20000] = 0;
        activation_works( family, text, "elevated: 20000 characters of arguments" );
        free( text );
    }
    if ((text = malloc( 40001 * sizeof(WCHAR) )))
    {
        for (i = 0; i < 40000; i++) text[i] = 'a';
        text[40000] = 0;
        hr = activate( family, L"App", text, &pid );
        check( hr == E_INVALIDARG && !pid, "elevated: 40000 characters of arguments: %#lx", hr );
        free( text );
    }
    hr = activate( family, L"Missing", NULL, &pid );
    check( FAILED(hr) && hr != E_ACCESSDENIED && hr != EXEC_FAILURE && !pid, "elevated: an application that is not in the package: %#lx", hr );
    for (i = 0; i < ARRAY_SIZE(bad); i++)
    {
        hr = ask_application( bad[i], wcslen( bad[i] ), wcslen( bad[i] ) );
        check( hr == E_INVALIDARG, "elevated: %ls: %#lx", bad[i], hr );
    }
    swprintf( id, ARRAY_SIZE(id), L"%ls!App", family );
    i = wcslen( id );
    hr = ask_application( id, i + 1, i );
    check( hr == E_INVALIDARG, "elevated: a zero in the arguments: %#lx", hr );
    hr = ask_application( id, i, 0 );
    check( hr == E_INVALIDARG, "elevated: no id: %#lx", hr );
    if ((text = malloc( 1000 * sizeof(WCHAR) )))
    {
        for (i = 0; i < 1000; i++) text[i] = 'a';
        text[900] = '!';
        hr = ask_application( text, 1000, 1000 );
        check( hr == E_INVALIDARG, "elevated: an id of 1000 characters: %#lx", hr );
        free( text );
    }
    append_file( log_name, "end\n" );
    return failures;
}

static int run_elevated_none( const WCHAR *family )
{
    log_name = L"elevated.txt";
    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    check( own_flag( TokenElevation ), "this role is elevated" );
    activation_fails( family, EXEC_FAILURE, "elevated, no shell to ask" );
    append_file( log_name, "end\n" );
    return failures;
}

static int run_elevated_switch( const WCHAR *family )
{
    static const WCHAR helper[] = L"none";
    LSTATUS set, unset;
    HKEY key;
    int i;

    log_name = L"elevated.txt";
    check( own_flag( TokenElevation ), "this role is elevated" );
    if (RegCreateKeyExW( HKEY_LOCAL_MACHINE, L"Software\\Wine\\Elevation", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL )) return 1;
    set = RegSetValueExW( key, L"Helper", 0, REG_SZ, (const BYTE *)helper, sizeof(helper) );
    append_file( L"switch-is-on", "end\n" );
    for (i = 0; i < 600 && GetFileAttributesW( DIR L"shell-is-up" ) == INVALID_FILE_ATTRIBUTES; i++) Sleep( 100 );
    unset = RegDeleteValueW( key, L"Helper" );
    RegCloseKey( key );
    check( !set && !unset, "enforcement on %ld and off %ld", set, unset );
    append_file( log_name, "end\n" );
    return failures;
}

/* in a container: bits 1 the token, 2 the broker, 4 no application, 8 no token broker */
static int run_contained( const WCHAR *family )
{
    WCHAR id[256];
    BOOL found;
    int bad = 0;

    if (!own_flag( TokenIsAppContainer )) bad |= 1;
    if (wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, 10000, NULL, &found ) != S_OK || !found) bad |= 2;
    swprintf( id, ARRAY_SIZE(id), L"%ls!App", family );
    if (ask_application( id, wcslen( id ), wcslen( id ) ) != E_ACCESSDENIED) bad |= 4;
    if (wex_shell_start_ask( WEX_SHELL_START_TOKEN_BROKER, NULL, NULL, 10000, NULL, &found ) != E_ACCESSDENIED || !found) bad |= 8;
    return bad;
}

static void contained_role( const WCHAR *family )
{
    SECURITY_CAPABILITIES capabilities = { 0 };
    WCHAR path[MAX_PATH], cmdline[2 * MAX_PATH];
    STARTUPINFOEXW si = { { sizeof(si) } };
    PROCESS_INFORMATION pi;
    DWORD code = ~0u;
    SIZE_T size = 0;

    GetModuleFileNameW( NULL, path, MAX_PATH );
    swprintf( cmdline, ARRAY_SIZE(cmdline), L"\"%ls\" contained %ls", path, family );
    ConvertStringSidToSidW( L"S-1-15-2-1-2-3-4-5-6-7", &capabilities.AppContainerSid );
    InitializeProcThreadAttributeList( NULL, 1, 0, &size );
    si.lpAttributeList = malloc( size );
    InitializeProcThreadAttributeList( si.lpAttributeList, 1, 0, &size );
    UpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &capabilities, sizeof(capabilities), NULL, NULL );
    if (CreateProcessW( path, cmdline, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &si.StartupInfo, &pi ))
    {
        if (WaitForSingleObject( pi.hProcess, 60000 ) || !GetExitCodeProcess( pi.hProcess, &code )) code = ~0u;
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
    }
    else say( "INFO no program in a container, error %lu\n", GetLastError() );
    check( !code, "a program in a container gets the broker and no application (%ld)", code );
}

/* is the program one, and only one, and ordinary? */
static BOOL one_ordinary( const WCHAR *image )
{
    PROCESSENTRY32W entry = { sizeof(entry) };
    HANDLE snapshot = CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 ), process, token;
    unsigned int count = 0, ordinary = 0;
    BOOL more;

    for (more = Process32FirstW( snapshot, &entry ); more; more = Process32NextW( snapshot, &entry ))
    {
        if (wcsicmp( entry.szExeFile, image )) continue;
        count++;
        if (!(process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID ))) continue;
        if (OpenProcessToken( process, TOKEN_QUERY, &token ))
        {
            if (!token_flag( token, TokenElevation )) ordinary++;
            CloseHandle( token );
        }
        CloseHandle( process );
    }
    CloseHandle( snapshot );
    if (count != 1 || ordinary != 1) say( "INFO %u of %ls, %u ordinary\n", count, image, ordinary );
    return count == 1 && ordinary == 1;
}

/* the token broker, for whoever runs this: the shell starts one, with its own token */
static void token_broker_starts( const char *who )
{
    struct wex_shell_start_request *request;
    struct wex_shell_start_answer answer;
    DWORD size, err;
    BOOL found;
    HRESULT hr;
    int i;

    count_processes( L"tokenbroker.exe", TRUE );
    Sleep( 2500 );
    for (i = 0; i < 4; i++)
    {
        hr = wex_shell_start_ask( WEX_SHELL_START_TOKEN_BROKER, NULL, NULL, 10000, NULL, &found );
        if (hr != S_OK) break;
        Sleep( 800 );
    }
    check( found && hr == S_OK && one_ordinary( L"tokenbroker.exe" ), "%s: the shell starts one token broker, not elevated: found %d, %#lx", who, found, hr );
    request = make_request( WEX_SHELL_START_TOKEN_BROKER, L"x", 1, 0, &size );
    err = send_raw( request, size, &answer );
    check( !err && answer.hr == E_INVALIDARG, "%s: the token broker with a parameter: error %lu, %#lx", who, err, answer.hr );
    free( request );
}

static void broker_starts(void)
{
    struct wex_shell_start_request *request;
    struct wex_shell_start_answer answer;
    DWORD size, err;
    BOOL found;
    HRESULT hr;
    int i;

    count_processes( L"appservicebroker.exe", TRUE );
    hr = wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, 10000, NULL, &found );
    check( found && hr == S_OK, "the shell starts the broker: found %d, %#lx", found, hr );
    check( broker_answers( 20000 ), "the broker's pipe is there" );
    for (i = 0; i < 5; i++)
    {
        hr = wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, 10000, NULL, &found );
        if (hr != S_OK) break;
        Sleep( 600 );
    }
    check( hr == S_OK && count_processes( L"appservicebroker.exe", FALSE ) == 1, "five more requests, %#lx: %u broker", hr,
           count_processes( L"appservicebroker.exe", FALSE ) );
    count_processes( L"appservicebroker.exe", TRUE );
    Sleep( 2500 );
    hr = wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, 10000, NULL, &found );
    check( hr == S_OK && broker_answers( 20000 ), "one that was ended is started again: %#lx", hr );

    request = make_request( WEX_SHELL_START_BROKER, L"x", 1, 0, &size );
    err = send_raw( request, size, &answer );
    check( !err && answer.hr == E_INVALIDARG, "the broker with a parameter: error %lu, %#lx", err, answer.hr );
    free( request );
}

/* Any program can hold the event of a broker without a screen: that must not keep the shell from starting one in time. */
static void held_event(void)
{
    HANDLE event = CreateEventW( NULL, TRUE, FALSE, WEX_SHELL_START_NO_SCREEN_EVENT );
    DWORD start, elapsed;
    BOOL found;
    HRESULT hr;
    int i;

    for (i = 0; i < 2; i++)
    {
        count_processes( L"appservicebroker.exe", TRUE );
        Sleep( 2500 );
        start = GetTickCount();
        hr = wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, 10000, NULL, &found );
        elapsed = GetTickCount() - start;
        check( found && hr == S_OK && elapsed < (i ? 1000 : 3000) && broker_answers( 20000 ), "somebody holds the event, request %d: %#lx after %lu ms", i + 1, hr, elapsed );
    }
    CloseHandle( event );
}

static void ordinary_client( const WCHAR *family )
{
    WCHAR id[256];
    HANDLE token, copy;
    char *text;
    HRESULT hr;

    check( !own_flag( TokenElevation ), "this program is ordinary" );
    remove_file( L"app.txt" );
    swprintf( id, ARRAY_SIZE(id), L"%ls!App", family );
    hr = ask_application( id, wcslen( id ), wcslen( id ) );
    text = read_file( L"app.txt", 2000 );
    check( hr == E_ACCESSDENIED && !text, "an ordinary program may not ask for an application: %#lx", hr );
    free( text );
    /* the elevated token that belongs to this program's, for identification only: no way to pass for elevated */
    if ((token = linked_token()) && DuplicateTokenEx( token, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityIdentification, TokenImpersonation, &copy ))
    {
        BOOL set = SetThreadToken( NULL, copy );

        hr = ask_application( id, wcslen( id ), wcslen( id ) );
        RevertToSelf();
        CloseHandle( copy );
        text = read_file( L"app.txt", 2000 );
        check( FAILED(hr) && !text, "an ordinary program that shows its elevated token (%d) gets no application: %#lx", set, hr );
        free( text );
    }
    if (token) CloseHandle( token );
    activation_works( family, L"app by itself", "an ordinary program activates by itself" );
}

static int run_shell( const WCHAR *family )
{
    HANDLE pipe = connect_shell();

    check( pipe != INVALID_HANDLE_VALUE && wex_pipe_server_is_shell( pipe ), "the shell has the pipe" );
    if (pipe == INVALID_HANDLE_VALUE) return 1;
    CloseHandle( pipe );
    broker_starts();
    token_broker_starts( "ordinary" );
    held_event();
    ordinary_client( family );
    malformed_requests();
    silent_connections();
    contained_role( family );
    elevated_role( L"elevated", family );
    return failures;
}

static BOOL no_screen_broker(void)
{
    HANDLE event = OpenEventW( SYNCHRONIZE, FALSE, WEX_SHELL_START_NO_SCREEN_EVENT );

    if (event) CloseHandle( event );
    return event != NULL;
}

/* the shell's image name tells nothing of who started a broker: the event does */
static int run_noscreen( const WCHAR *family )
{
    BOOL found;
    HRESULT hr;

    check( !no_screen_broker() && !count_processes( L"appservicebroker.exe", FALSE ), "the broker from before the shell has ended" );
    hr = wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, 10000, NULL, &found );
    check( found && hr == S_OK && broker_answers( 20000 ) && !no_screen_broker(), "the shell starts its own: found %d, %#lx", found, hr );
    return failures;
}

static int run_late( const WCHAR *family )
{
    check( !no_screen_broker(), "the broker without a screen has ended" );
    check( broker_answers( 10000 ) && count_processes( L"appservicebroker.exe", FALSE ) == 1, "one broker serves, the shell's: %u",
           count_processes( L"appservicebroker.exe", FALSE ) );
    return failures;
}

/* before the shell: such a broker serves */
static int run_before( const WCHAR *family )
{
    check( broker_answers( 20000 ) && no_screen_broker(), "without a shell a broker without a screen serves" );
    return failures;
}

static DWORD WINAPI impostor_thread( void *arg )
{
    HANDLE pipe = arg, event = CreateEventW( NULL, TRUE, FALSE, NULL );
    OVERLAPPED ov = { 0 };
    int clients = 0, talked = 0;
    DWORD done, err;
    BYTE byte;

    ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL );
    for (;;)
    {
        ResetEvent( ov.hEvent );
        if (!ConnectNamedPipe( pipe, &ov ) && GetLastError() == ERROR_IO_PENDING && WaitForSingleObject( ov.hEvent, 8000 ))
        {
            CancelIoEx( pipe, &ov );
            GetOverlappedResult( pipe, &ov, &done, TRUE );
            break;
        }
        clients++;
        err = wex_pipe_io( pipe, FALSE, &byte, 1, &done, event, 3000 );
        if (!err || err == ERROR_MORE_DATA) talked++;
        DisconnectNamedPipe( pipe );
    }
    check( clients && !talked, "an impostor has the name: %d came, %d said something", clients, talked );
    return 0;
}

static int run_impostor( const WCHAR *family )
{
    HANDLE pipe, thread;
    WCHAR name[256];

    wex_shell_start_pipe_name( name, ARRAY_SIZE(name) );
    pipe = wex_pipe_create( name, NULL, TRUE, WEX_SHELL_START_MESSAGE );
    check( pipe != INVALID_HANDLE_VALUE, "the name is free, error %lu", GetLastError() );
    if (pipe == INVALID_HANDLE_VALUE) return failures;
    thread = CreateThread( NULL, 0, impostor_thread, pipe, 0, NULL );
    elevated_role( L"elevated-none", family );
    WaitForSingleObject( thread, 60000 );
    CloseHandle( pipe );
    return failures;
}

static int run_noshell( const WCHAR *family )
{
    BOOL found;
    HRESULT hr = wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, 2000, NULL, &found );

    check( !found && FAILED(hr), "no shell is found: %#lx", hr );
    activation_works( family, L"app without a shell", "an ordinary program without a shell" );
    elevated_role( L"elevated-none", family );
    return failures;
}

static int run_elevshell( const WCHAR *family )
{
    WCHAR path[MAX_PATH], cmdline[] = L"explorer.exe /desktop=Default,1280x800 /shell", name[256];
    HANDLE shell, server, token, pipe = INVALID_HANDLE_VALUE;
    BOOL found, elevated = FALSE;
    ULONG pid = 0;
    HRESULT hr;
    int i;

    GetSystemDirectoryW( path, MAX_PATH - 20 );
    wcscat( path, L"\\explorer.exe" );
    if (!(shell = start_elevated( path, cmdline )))
    {
        check( FALSE, "an elevated shell" );
        return failures;
    }
    /* its pipe for notifications tells that it is up, and with which token */
    user_pipe_name( WEX_TOAST_PIPE_PREFIX, name, ARRAY_SIZE(name) );
    for (i = 0; i < 60 && (pipe = wex_pipe_connect( name, 500 )) == INVALID_HANDLE_VALUE; i++) Sleep( 500 );
    if (pipe != INVALID_HANDLE_VALUE && GetNamedPipeServerProcessId( pipe, &pid ) &&
        (server = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid )))
    {
        if (OpenProcessToken( server, TOKEN_QUERY, &token ))
        {
            elevated = token_flag( token, TokenElevation );
            CloseHandle( token );
        }
        CloseHandle( server );
    }
    if (pipe != INVALID_HANDLE_VALUE) CloseHandle( pipe );
    check( pid && elevated, "the shell runs and is elevated: pid %lu, %d", pid, elevated );
    Sleep( 2000 );
    hr = wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, 2000, NULL, &found );
    check( !found && hr == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ), "an elevated shell has no pipe: found %d, %#lx", found, hr );
    elevated_role( L"elevated-none", family );
    CloseHandle( shell );
    return failures;
}

/* ---- the package's application ---- */

static HRESULT launch_helper(void)
{
    static const WCHAR name[] = L"Windows.ApplicationModel.FullTrustProcessLauncher";
    static const GUID iid = { 0xd784837f, 0x1100, 0x3c6b, { 0xa4, 0x55, 0xf6, 0x26, 0x2c, 0xc3, 0x31, 0xb6 } };
    static const GUID iid_info = { 0x00000036, 0, 0, { 0xc0, 0, 0, 0, 0, 0, 0, 0x46 } };
    IUnknown *factory, *action = NULL;
    AsyncStatus status = 0;
    IAsyncInfo *info;
    HSTRING str;
    HRESULT hr;
    int i;

    WindowsCreateString( name, wcslen( name ), &str );
    if (FAILED(hr = RoGetActivationFactory( str, &iid, (void **)&factory ))) return hr;
    hr = ((HRESULT (WINAPI *)( IUnknown *, IUnknown ** ))(*(void ***)factory)[6])( factory, &action );
    if (FAILED(hr)) return hr;
    if (!action || FAILED(hr = IUnknown_QueryInterface( action, &iid_info, (void **)&info ))) return E_UNEXPECTED;
    for (i = 0; i < 300 && SUCCEEDED(IAsyncInfo_get_Status( info, &status )) && !status; i++) Sleep( 100 );
    if (!status) return HRESULT_FROM_WIN32( ERROR_TIMEOUT );
    IAsyncInfo_get_ErrorCode( info, &hr );
    return hr;
}

static int run_app(void)
{
    const WCHAR *args = GetCommandLineW();
    LONG (WINAPI *family_name)( UINT32 *, WCHAR * ) = (void *)GetProcAddress( GetModuleHandleW( L"kernel32.dll" ), "GetCurrentPackageFamilyName" );
    WCHAR family[128];
    UINT32 len = ARRAY_SIZE(family);
    char text[400];

    /* what follows the program's name */
    if (*args == '"') { for (args++; *args && *args != '"'; args++) {} if (*args) args++; }
    else while (*args && *args != ' ') args++;
    while (*args == ' ') args++;

    if (!wcscmp( args, L"app helper" ))
    {
        RoInitialize( RO_INIT_MULTITHREADED );
        snprintf( text, sizeof(text), "launch %#lx\nend\n", launch_helper() );
        append_file( L"launch.txt", text );
        return 0;
    }
    snprintf( text, sizeof(text), "pid %lu elevated %d contained %d packaged %d length %u first %.60ls\nend\n", GetCurrentProcessId(),
              own_flag( TokenElevation ), own_flag( TokenIsAppContainer ), family_name && !family_name( &len, family ),
              (unsigned int)wcslen( args ), args );
    append_file( L"app.txt", text );
    return 0;
}

static int run_full_trust(void)
{
    WNDCLASSW cls = { 0 };
    char text[200];
    DWORD end;
    HWND window;
    MSG msg;

    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = GetModuleHandleW( NULL );
    cls.lpszClassName = L"starttest";
    cls.hbrBackground = (HBRUSH)(COLOR_INFOBK + 1);
    RegisterClassW( &cls );
    window = CreateWindowExW( WS_EX_TOPMOST, L"starttest", L"Start test helper", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 200, 400, 200, 0, 0, 0, NULL );
    snprintf( text, sizeof(text), "elevated %d visible %d\nend\n", own_flag( TokenElevation ), window && IsWindowVisible( window ) );
    append_file( L"helper.txt", text );
    for (end = GetTickCount() + 10000; (int)(end - GetTickCount()) > 0; Sleep( 20 ))
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    return 0;
}

/* the client in windows.applicationmodel: without a broker it asks the shell */
static int run_helper( const WCHAR *family )
{
    char *text;
    DWORD pid;
    HRESULT hr;

    count_processes( L"appservicebroker.exe", TRUE );
    Sleep( 2500 );
    remove_file( L"launch.txt" );
    remove_file( L"helper.txt" );
    hr = activate( family, L"App", L"app helper", &pid );
    check( hr == S_OK, "the application: %#lx", hr );
    text = read_file( L"launch.txt", 40000 );
    check( text && !strcmp( text, "launch 0\nend\n" ), "its full-trust process: %s", text ? text : "(nothing)" );
    free( text );
    text = read_file( L"helper.txt", 20000 );
    check( text && !strcmp( text, "elevated 0 visible 1\nend\n" ), "the helper: %s", text ? text : "(nothing)" );
    free( text );
    return failures;
}

int wmain( int argc, WCHAR **argv )
{
    int ret;

    CreateDirectoryW( L"C:\\starttest", NULL );
    if (argc >= 2 && !wcscmp( argv[1], L"/InvokerPRAID:" )) return run_full_trust();
    if (argc >= 2 && !wcscmp( argv[1], L"app" )) return run_app();
    if (argc != 3)
    {
        printf( "usage: see the source\n" );
        return 2;
    }
    if (!wcscmp( argv[1], L"elevated" )) return run_elevated( argv[2] );
    if (!wcscmp( argv[1], L"elevated-none" )) return run_elevated_none( argv[2] );
    if (!wcscmp( argv[1], L"elevated-switch" )) return run_elevated_switch( argv[2] );
    if (!wcscmp( argv[1], L"contained" )) return run_contained( argv[2] );
    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    if (!wcscmp( argv[1], L"shell" )) ret = run_shell( argv[2] );
    else if (!wcscmp( argv[1], L"noshell" )) ret = run_noshell( argv[2] );
    else if (!wcscmp( argv[1], L"impostor" )) ret = run_impostor( argv[2] );
    else if (!wcscmp( argv[1], L"elevshell" )) ret = run_elevshell( argv[2] );
    else if (!wcscmp( argv[1], L"helper" )) ret = run_helper( argv[2] );
    else if (!wcscmp( argv[1], L"before" )) ret = run_before( argv[2] );
    else if (!wcscmp( argv[1], L"noscreen" )) ret = run_noscreen( argv[2] );
    else if (!wcscmp( argv[1], L"late" )) ret = run_late( argv[2] );
    else if (!wcscmp( argv[1], L"switch" ))
    {
        elevated_role( L"elevated-switch", argv[2] );
        ret = failures;
    }
    else return 2;
    printf( ret ? "FAILURES %d\n" : "ALL PASS\n", ret );
    return ret != 0;
}
