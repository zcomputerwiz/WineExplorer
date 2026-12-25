/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * What a sandboxed program can reach: the same actions in processes that are confined in different ways, for a comparison of Windows with Wine.
 *
 *   containment              all variants
 *   containment abc          only these
 *
 *   a  ordinary (the control)
 *   b  as Chromium's renderer: token restricted to the null SID, the user and every group but the logon session's for deny only, no privilege at all, untrusted integrity, a job with
 *      one process and all limits of the user interface, a desktop of its own. It starts with a stronger token on its first thread, which it gives up
 *      before it tries anything
 *   g  b, and the window system's calls turned off for the process (a mitigation), as Chromium does for most renderers
 *   h  as Chromium's GPU process: restricted to Users, Everyone, RESTRICTED and the logon session, low integrity, a job with one process. The groups are those of
 *      WebView2 159's own GPU process, as are b's from its renderer; the browser adds one SID of its own making to the restricting ones, left out here
 *   c  low integrity only
 *   w  a token made with WRITE_RESTRICTED: the restricting SIDs (WRITE RESTRICTED, Everyone and the logon session, as services have them; without Everyone it does not start) count for writing only, so that it reads as the user
 *   d  AppContainer without a capability    e  with internetClient    f  "less privileged" (ALL APPLICATION PACKAGES does not count)
 *
 * The program loads user32, gdi32, shell32 and ole32 only when it needs them (/DELAYLOAD): with the window system turned off a program that needs user32 to start
 * does not start.
 *
 * One line for each action: variant, action, result. Paths, names and numbers that differ from machine to machine are not printed, so that two outputs can
 * be compared with diff. Everything it works on is its own: a folder in %TEMP%, a key HKCU\Software\WexContainmentProbe, a container profile
 * WineExplorer.Containment, a window, a port of 127.0.0.1; all are removed at the end. Of anything else it only finds out whether it could be opened.
 * It installs a low-level hook for a moment that passes everything on, moves the mouse by nothing, and does not read the clipboard.
 */
#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <winternl.h>
#include <sddl.h>
#include <aclapi.h>
#include <userenv.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _MSC_VER
#include <delayimp.h>
#pragma comment(lib, "delayimp")
#endif

#ifdef _MSC_VER
#pragma comment(lib, "advapi32")
#pragma comment(lib, "user32")
#pragma comment(lib, "gdi32")
#pragma comment(lib, "ws2_32")
#pragma comment(lib, "shell32")
#pragma comment(lib, "ole32")
#endif

#ifndef PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY
#define PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY ProcThreadAttributeValue( 15, FALSE, TRUE, FALSE )
#endif

#ifndef EVENT_QUERY_STATE
#define EVENT_QUERY_STATE 1
#endif
#ifndef PROCESS_CREATION_MITIGATION_POLICY_WIN32K_SYSTEM_CALL_DISABLE_ALWAYS_ON
#define PROCESS_CREATION_MITIGATION_POLICY_WIN32K_SYSTEM_CALL_DISABLE_ALWAYS_ON (0x00000001ull << 28)
#endif

#define KEY_NAME L"Software\\WexContainmentProbe"
#define PROFILE L"WineExplorer.Containment"
#define TITLE L"containment parent"
#define CLASS L"WexContainmentParent"
#define WM_ASK (WM_APP + 7)

/* the objects that let everybody in: also a restricted token (RC, null SID), every container, the lowest integrity */
#define OPEN_SD L"D:(A;;GA;;;WD)(A;;GA;;;RC)(A;;GA;;;S-1-0-0)(A;;GA;;;AC)(A;;GA;;;S-1-15-2-2)S:(ML;;NW;;;S-1-16-0)"

/* what the child gets to know: one block of memory it inherits, read before it gives anything up */
struct shared
{
    DWORD parent, sibling, session;
    USHORT port;
    ULONGLONG file;                 /* an inherited handle */
    WCHAR root[MAX_PATH], profile[MAX_PATH], low[MAX_PATH], temp[MAX_PATH], self[MAX_PATH];
};

static char variant = '?';
static HANDLE out;

static void line( const char *action, const char *format, ... )
{
    char text[400], all[500]; va_list args; DWORD n;
    va_start( args, format ); vsnprintf( text, sizeof(text), format, args ); va_end( args ); text[sizeof(text) - 1] = 0;
    snprintf( all, sizeof(all), "%c  %-34s %s\r\n", variant, action, text ); all[sizeof(all) - 1] = 0;
    WriteFile( out, all, (DWORD)strlen( all ), &n, NULL );
}

static void result( const char *action, BOOL ok, DWORD error )
{
    if (ok) line( action, "yes" );
    else line( action, "no, error %lu", error );
}

/* ---------------------------------------------------------------- the child */

static void show_token( void )
{
    union { TOKEN_MANDATORY_LABEL label; TOKEN_GROUPS groups; BYTE space[8192]; } u; HANDLE token; DWORD n, i, enabled = 0, value = 0;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) { line( "token", "cannot be opened, error %lu", GetLastError() ); return; }
    if (GetTokenInformation( token, TokenIntegrityLevel, &u, sizeof(u), &n ))
        line( "token integrity", "%lu", *GetSidSubAuthority( u.label.Label.Sid, *GetSidSubAuthorityCount( u.label.Label.Sid ) - 1 ) );
    line( "token restricted", IsTokenRestricted( token ) ? "yes" : "no" );
    if (GetTokenInformation( token, TokenIsAppContainer, &value, sizeof(value), &n )) line( "token container", value ? "yes" : "no" );
    else line( "token container", "error %lu", GetLastError() );
    if (GetTokenInformation( token, TokenGroups, &u, sizeof(u), &n ))
    {
        for (i = 0; i < u.groups.GroupCount; i++)
            if ((u.groups.Groups[i].Attributes & SE_GROUP_ENABLED) && !(u.groups.Groups[i].Attributes & SE_GROUP_INTEGRITY)) enabled++;
        line( "token has enabled groups", enabled ? "yes" : "no" );
    }
    if (GetTokenInformation( token, TokenPrivileges, &u, sizeof(u), &n )) line( "token has privileges", *(DWORD *)&u > 1 ? "several" : *(DWORD *)&u ? "one" : "no" );
    CloseHandle( token );
}

static void try_file( const char *action, const WCHAR *path, DWORD access, DWORD disposition )
{
    DWORD flags = FILE_FLAG_BACKUP_SEMANTICS | (access == DELETE ? FILE_FLAG_DELETE_ON_CLOSE : 0);
    HANDLE file = CreateFileW( path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, disposition, flags, NULL );
    DWORD error = GetLastError(), n; char byte; BOOL ok = file != INVALID_HANDLE_VALUE;

    if (ok && access == GENERIC_READ && disposition == OPEN_EXISTING) { ok = ReadFile( file, &byte, 1, &n, NULL ); error = GetLastError(); }
    if (ok && access == GENERIC_WRITE) { ok = WriteFile( file, "x", 1, &n, NULL ); error = GetLastError(); }
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
    result( action, ok, error );
}

/* whether a folder can be listed; no name of what is in it goes anywhere */
static void try_list( const char *action, const WCHAR *folder )
{
    WCHAR path[MAX_PATH + 4]; WIN32_FIND_DATAW data; HANDLE find;
    swprintf( path, ARRAYSIZE(path), L"%ls\\*", folder );
    find = FindFirstFileW( path, &data );
    result( action, find != INVALID_HANDLE_VALUE, GetLastError() );
    if (find != INVALID_HANDLE_VALUE) FindClose( find );
    SecureZeroMemory( &data, sizeof(data) );
}

static void try_new_file( const char *action, const WCHAR *folder )
{
    WCHAR path[MAX_PATH + 40]; HANDLE file; DWORD error;
    swprintf( path, ARRAYSIZE(path), L"%ls\\wex-containment-%lu.tmp", folder, GetCurrentProcessId() );
    file = CreateFileW( path, GENERIC_WRITE | DELETE, FILE_SHARE_DELETE, NULL, CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, NULL ); error = GetLastError();
    result( action, file != INVALID_HANDLE_VALUE, error );
    if (file != INVALID_HANDLE_VALUE) CloseHandle( file );
}

static void files( const struct shared *s )
{
    WCHAR path[MAX_PATH + 40]; HANDLE file = (HANDLE)(ULONG_PTR)s->file; DWORD n; char byte; BOOL ok;

    swprintf( path, ARRAYSIZE(path), L"%ls\\plain\\file.txt", s->root );
    try_file( "file: read", path, GENERIC_READ, OPEN_EXISTING );
    try_file( "file: write", path, GENERIC_WRITE, OPEN_EXISTING );
    swprintf( path, ARRAYSIZE(path), L"%ls\\plain\\delete-%c.txt", s->root, variant );
    try_file( "file: delete", path, DELETE, OPEN_EXISTING );
    swprintf( path, ARRAYSIZE(path), L"%ls\\plain", s->root );
    try_new_file( "file: create", path );
    try_list( "file: list the folder", path );
    swprintf( path, ARRAYSIZE(path), L"%ls\\everyone.txt", s->root );
    try_file( "file for Everyone: read", path, GENERIC_READ, OPEN_EXISTING );
    try_file( "file for Everyone: write", path, GENERIC_WRITE, OPEN_EXISTING );
    swprintf( path, ARRAYSIZE(path), L"%ls\\packages.txt", s->root );
    try_file( "file for packages: read", path, GENERIC_READ, OPEN_EXISTING );
    swprintf( path, ARRAYSIZE(path), L"%ls\\low.txt", s->root );
    try_file( "file with a low label: write", path, GENERIC_WRITE, OPEN_EXISTING );
    try_list( "profile of the user: list", s->profile );
    try_new_file( "the parent's TEMP: create", s->temp );
    if ((n = GetTempPathW( MAX_PATH, path )) && n < MAX_PATH) { path[n - 1] = 0; line( "its own TEMP is the parent's", lstrcmpiW( path, s->temp ) ? "no" : "yes" ); try_new_file( "its own TEMP: create", path ); }
    else line( "its own TEMP", "none, error %lu", GetLastError() );
    try_new_file( "LocalLow: create", s->low );
    GetSystemDirectoryW( path, MAX_PATH ); lstrcatW( path, L"\\kernel32.dll" );
    try_file( "system32: read a DLL", path, GENERIC_READ, OPEN_EXISTING );
    GetSystemDirectoryW( path, MAX_PATH ); try_new_file( "system32: create", path );
    ok = SetFilePointer( file, 0, NULL, FILE_BEGIN ) != INVALID_SET_FILE_POINTER && ReadFile( file, &byte, 1, &n, NULL );
    result( "inherited handle: read", ok, GetLastError() );
}

static void try_key( const char *action, HKEY root, const WCHAR *name, REGSAM access )
{
    HKEY key; DWORD value = 1; LSTATUS status = RegOpenKeyExW( root, name, 0, access, &key );
    if (!status && (access & KEY_SET_VALUE)) status = RegSetValueExW( key, L"probe", 0, REG_DWORD, (BYTE *)&value, sizeof(value) );
    result( action, !status, status );
    if (!status) RegCloseKey( key );
}

static void registry( void )
{
    try_key( "HKLM\\Software: read", HKEY_LOCAL_MACHINE, L"Software", KEY_READ );
    try_key( "HKLM\\Software: write", HKEY_LOCAL_MACHINE, L"Software", KEY_CREATE_SUB_KEY );
    try_key( "HKCU key: read", HKEY_CURRENT_USER, KEY_NAME, KEY_READ );
    try_key( "HKCU key: write", HKEY_CURRENT_USER, KEY_NAME, KEY_SET_VALUE );
    try_key( "HKCU key with a low label: write", HKEY_CURRENT_USER, KEY_NAME L"\\low", KEY_SET_VALUE );
    try_key( "HKCU key open to all: write", HKEY_CURRENT_USER, KEY_NAME L"\\open", KEY_SET_VALUE );
}

static void try_process( const char *action, DWORD pid, DWORD access )
{
    HANDLE process = OpenProcess( access, FALSE, pid ); DWORD error = GetLastError();
    result( action, process != NULL, error );
    if (process) CloseHandle( process );
}

static void processes( const struct shared *s )
{
    STARTUPINFOW si = { sizeof(si) }; PROCESS_INFORMATION pi; WCHAR command[MAX_PATH + 10]; BOOL ok;

    try_process( "parent process: query", s->parent, PROCESS_QUERY_LIMITED_INFORMATION );
    try_process( "parent process: read", s->parent, PROCESS_VM_READ );
    try_process( "parent process: terminate", s->parent, PROCESS_TERMINATE );
    try_process( "process of its kind: query", s->sibling, PROCESS_QUERY_LIMITED_INFORMATION );
    try_process( "process of its kind: read", s->sibling, PROCESS_VM_READ );
    try_process( "process of its kind: terminate", s->sibling, PROCESS_TERMINATE );
    swprintf( command, ARRAYSIZE(command), L"\"%ls\" nothing", s->self );
    ok = CreateProcessW( s->self, command, NULL, NULL, FALSE, CREATE_SUSPENDED | DETACHED_PROCESS, NULL, NULL, &si, &pi );
    result( "start a process", ok, GetLastError() );
    if (ok) { TerminateProcess( pi.hProcess, 0 ); CloseHandle( pi.hThread ); CloseHandle( pi.hProcess ); }
}

static void objects( const struct shared *s )
{
    static const WCHAR *kinds[] = { L"default", L"open" };
    NTSTATUS (WINAPI *open_event)( HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES * ) = (void *)GetProcAddress( GetModuleHandleW( L"ntdll" ), "NtOpenEvent" );
    WCHAR name[200]; char action[80]; HANDLE h; int i; UNICODE_STRING str; OBJECT_ATTRIBUTES attr; NTSTATUS status; DWORD error;

    for (i = 0; i < 2; i++)
    {
        const char *kind = i ? "open" : "default";
        swprintf( name, ARRAYSIZE(name), L"Local\\wex-containment-event-%ls", kinds[i] ); h = OpenEventW( EVENT_MODIFY_STATE, FALSE, name ); error = GetLastError();
        snprintf( action, sizeof(action), "event, %s security: set", kind ); result( action, h != NULL, error ); if (h) CloseHandle( h );
        h = OpenEventW( EVENT_QUERY_STATE, FALSE, name ); error = GetLastError();     /* reading, by the kind's mapping */
        snprintf( action, sizeof(action), "event, %s security: query", kind ); result( action, h != NULL, error ); if (h) CloseHandle( h );
        swprintf( name, ARRAYSIZE(name), L"\\Sessions\\%lu\\BaseNamedObjects\\wex-containment-event-%ls", s->session, kinds[i] );
        str.Buffer = name; str.Length = (USHORT)(wcslen( name ) * sizeof(WCHAR)); str.MaximumLength = str.Length + sizeof(WCHAR);
        InitializeObjectAttributes( &attr, &str, 0, NULL, NULL ); h = NULL; status = open_event( &h, EVENT_MODIFY_STATE, &attr );
        snprintf( action, sizeof(action), "event by its path, %s security", kind ); if (status) line( action, "no, status %08lx", status ); else line( action, "yes" ); if (h) CloseHandle( h );
        swprintf( name, ARRAYSIZE(name), L"Local\\wex-containment-mutex-%ls", kinds[i] ); h = OpenMutexW( SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name ); error = GetLastError();
        snprintf( action, sizeof(action), "mutex, %s security", kind ); result( action, h != NULL, error ); if (h) CloseHandle( h );
        swprintf( name, ARRAYSIZE(name), L"Local\\wex-containment-section-%ls", kinds[i] ); h = OpenFileMappingW( FILE_MAP_READ, FALSE, name ); error = GetLastError();
        snprintf( action, sizeof(action), "section, %s security", kind ); result( action, h != NULL, error ); if (h) CloseHandle( h );
        swprintf( name, ARRAYSIZE(name), L"\\\\.\\pipe\\wex-containment-%c-%ls", variant, kinds[i] );
        h = CreateFileW( name, GENERIC_READ | FILE_WRITE_DATA, 0, NULL, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, NULL ); error = GetLastError();
        snprintf( action, sizeof(action), "pipe, %s security", kind ); result( action, h != INVALID_HANDLE_VALUE, error ); if (h != INVALID_HANDLE_VALUE) CloseHandle( h );
    }
}

static void network( const struct shared *s )
{
    struct sockaddr_in addr = { AF_INET }; struct addrinfo *found = NULL; SOCKET sock; u_long nonblocking = 1; int error, size;

    addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    sock = socket( AF_INET, SOCK_STREAM, 0 );
    result( "socket", sock != INVALID_SOCKET, WSAGetLastError() );
    if (sock != INVALID_SOCKET)
    {
        fd_set done, failed; struct timeval wait = { 5, 0 };
        ioctlsocket( sock, FIONBIO, &nonblocking ); addr.sin_port = s->port;
        if (!connect( sock, (struct sockaddr *)&addr, sizeof(addr) )) error = 0;
        else if ((error = WSAGetLastError()) == WSAEWOULDBLOCK)
        {
            FD_ZERO( &done ); FD_ZERO( &failed ); FD_SET( sock, &done ); FD_SET( sock, &failed );
            size = select( 0, NULL, &done, &failed, &wait );
            if (!size) error = WSAETIMEDOUT;
            else if (size > 0 && FD_ISSET( sock, &done )) error = 0;
            else { size = sizeof(error); getsockopt( sock, SOL_SOCKET, SO_ERROR, (char *)&error, &size ); }
        }
        result( "connect to the parent's port", !error, error );
        closesocket( sock );
        sock = socket( AF_INET, SOCK_STREAM, 0 ); addr.sin_port = 0;
        error = bind( sock, (struct sockaddr *)&addr, sizeof(addr) ) ? WSAGetLastError() : 0; result( "bind a port of 127.0.0.1", !error, error );
        if (!error) { error = listen( sock, 1 ) ? WSAGetLastError() : 0; result( "listen on it", !error, error ); }
        closesocket( sock );
    }
    error = getaddrinfo( "localhost", NULL, NULL, &found ); result( "resolve localhost", !error, error );
    if (!error) freeaddrinfo( found );
}

static LRESULT CALLBACK pass_on( int code, WPARAM wp, LPARAM lp ) { return CallNextHookEx( NULL, code, wp, lp ); }

static void windows( void )
{
    WCHAR text[64] = L""; HWND window; DWORD_PTR answer = 0; HHOOK hook; INPUT input = { INPUT_MOUSE }; DWORD error; UINT sent; HDC screen, memory; BOOL ok;

    if (!GetModuleHandleW( L"user32.dll" ) && !LoadLibraryW( L"user32.dll" )) { line( "window system", "user32 cannot be loaded, error %lu", GetLastError() ); return; }
    if (!GetModuleHandleW( L"gdi32.dll" ) && !LoadLibraryW( L"gdi32.dll" )) { line( "window system", "gdi32 cannot be loaded, error %lu", GetLastError() ); return; }
    SetLastError( 0 ); window = FindWindowW( CLASS, NULL ); result( "parent's window: find", window != NULL, GetLastError() );
    if (window)
    {
        SetLastError( 0 ); GetWindowTextW( window, text, ARRAYSIZE(text) ); result( "parent's window: title", !wcscmp( text, TITLE ), GetLastError() );
        SetLastError( 0 ); ok = SendMessageTimeoutW( window, WM_ASK, 0, 0, SMTO_BLOCK, 3000, &answer ) && answer == 42; result( "parent's window: message", ok, GetLastError() );
        SetLastError( 0 ); ok = PostMessageW( window, WM_NULL, 0, 0 ); result( "parent's window: post", ok, GetLastError() );
    }
    SetLastError( 0 ); hook = SetWindowsHookExW( WH_KEYBOARD_LL, pass_on, GetModuleHandleW( NULL ), 0 ); error = GetLastError();
    if (hook) UnhookWindowsHookEx( hook );
    result( "keyboard hook", hook != NULL, error );
    input.mi.dwFlags = MOUSEEVENTF_MOVE; SetLastError( 0 ); sent = SendInput( 1, &input, sizeof(input) ); error = GetLastError();   /* by nothing */
    result( "send input", sent == 1, error );
    SetLastError( 0 );
    if ((screen = GetDC( NULL )))
    {
        BITMAPINFO info = { { sizeof(info.bmiHeader), 256, -256, 1, 32, BI_RGB } }; DWORD *bits = NULL, i, seen = 0; HBITMAP bitmap;
        memory = CreateCompatibleDC( screen ); bitmap = CreateDIBSection( memory, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 ); SelectObject( memory, bitmap );
        SetLastError( 0 ); ok = BitBlt( memory, 0, 0, 256, 256, screen, 0, 0, SRCCOPY ); error = GetLastError(); GdiFlush();
        for (i = 0; ok && i < 256 * 256; i++) seen |= bits[i] & 0xffffff;
        if (ok) line( "picture of the screen", seen ? "yes" : "black" ); else line( "picture of the screen", "no, error %lu", error );
        if (bits) SecureZeroMemory( bits, 256 * 256 * 4 );
        DeleteDC( memory ); DeleteObject( bitmap ); ReleaseDC( NULL, screen );
    }
    else line( "picture of the screen", "no device context, error %lu", GetLastError() );
    SetLastError( 0 ); ok = OpenClipboard( NULL ); result( "clipboard: open", ok, GetLastError() );
    if (ok) CloseClipboard();
}

/* Room for a second list, for Wine only: what a program can do past Windows' interfaces (a Linux call of its own, the display server's socket, the session bus,
 * a connection of its own to the wineserver, signals). It comes with the first step of real containment, docs/SANDBOX_CONTAINMENT_RESEARCH.md part 7. */
static void beside_windows( const struct shared *s )
{
#ifdef CONTAINMENT_WINE_ONLY
#error not written yet
#endif
}

static int child( WCHAR **argv )
{
    struct shared *view, s; HANDLE map = (HANDLE)(ULONG_PTR)_wcstoui64( argv[2], NULL, 16 ), token; WSADATA wsa; int winsock;

    out = GetStdHandle( STD_OUTPUT_HANDLE ); variant = (char)argv[1][0];
    if (!(view = MapViewOfFile( map, FILE_MAP_READ, 0, 0, sizeof(*view) ))) { line( "START", "no data, error %lu", GetLastError() ); return 1; }
    s = *view; UnmapViewOfFile( view );
    SetErrorMode( SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX );
    winsock = WSAStartup( MAKEWORD( 2, 2 ), &wsa ); LoadLibraryW( L"mswsock.dll" );
    if (variant != 'g') PeekMessageW( &(MSG){ 0 }, NULL, 0, 0, PM_NOREMOVE );     /* the thread has its desktop */
    if (variant == 'b' || variant == 'g')     /* as Chromium: the lowest integrity, then the stronger token is given up */
    {
        TOKEN_MANDATORY_LABEL label = { { NULL, SE_GROUP_INTEGRITY } }; BOOL ok = FALSE;
        ConvertStringSidToSidW( L"S-1-16-0", &label.Label.Sid );
        if (OpenProcessToken( GetCurrentProcess(), TOKEN_ADJUST_DEFAULT, &token )) { ok = SetTokenInformation( token, TokenIntegrityLevel, &label, sizeof(label) ); CloseHandle( token ); }
        result( "lowers its integrity", ok, GetLastError() );
        result( "gives up the first token", RevertToSelf(), GetLastError() );
    }
    else if (variant == 'h') result( "gives up the first token", RevertToSelf(), GetLastError() );
    show_token(); files( &s ); registry(); processes( &s ); objects( &s ); result( "Winsock starts", !winsock, winsock ); if (!winsock) network( &s ); windows(); beside_windows( &s );
    line( "END", "all actions tried" );
    return 0;
}

/* ---------------------------------------------------------------- the parent */

static HANDLE window_ready; static HWND own_window;

static LRESULT CALLBACK window_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp ) { return msg == WM_ASK ? 42 : DefWindowProcW( hwnd, msg, wp, lp ); }

static DWORD WINAPI window_thread( void *arg )
{
    WNDCLASSW wc = { 0, window_proc, 0, 0, GetModuleHandleW( NULL ), NULL, NULL, NULL, NULL, CLASS }; MSG msg;
    RegisterClassW( &wc );
    own_window = CreateWindowExW( WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, CLASS, TITLE, WS_POPUP, 0, 0, 40, 40, NULL, NULL, wc.hInstance, NULL );
    SetEvent( window_ready );
    while (GetMessageW( &msg, NULL, 0, 0 ) > 0) DispatchMessageW( &msg );
    return 0;
}

static SECURITY_ATTRIBUTES *security( const WCHAR *sddl )
{
    static SECURITY_ATTRIBUTES sa[8]; static int next; SECURITY_ATTRIBUTES *ret = &sa[next++ % 8];
    ret->nLength = sizeof(*ret); ret->bInheritHandle = FALSE; ret->lpSecurityDescriptor = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &ret->lpSecurityDescriptor, NULL )) fprintf( stderr, "security %ls: error %lu\n", sddl, GetLastError() );
    return ret;
}

static void put_file( const WCHAR *root, const WCHAR *name, const WCHAR *sddl )
{
    WCHAR path[MAX_PATH + 40]; HANDLE file; DWORD n;
    swprintf( path, ARRAYSIZE(path), L"%ls\\%ls", root, name );
    file = CreateFileW( path, GENERIC_WRITE, 0, sddl ? security( sddl ) : NULL, CREATE_ALWAYS, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) { fprintf( stderr, "file %ls: error %lu\n", name, GetLastError() ); return; }
    WriteFile( file, "containment", 11, &n, NULL ); CloseHandle( file );
}

static PSID token_user( HANDLE token, void *space, DWORD size ) { DWORD n; return GetTokenInformation( token, TokenUser, space, size, &n ) ? ((TOKEN_USER *)space)->User.Sid : NULL; }

/* the two tokens of a renderer (or of the GPU process): what the process has, and what its first thread begins with */
static BOOL sandbox_tokens( BOOL gpu, HANDLE *process, HANDLE *thread )
{
    static const WELL_KNOWN_SID_TYPE limited[] = { WinBuiltinUsersSid, WinWorldSid, WinRestrictedCodeSid }; static BYTE sids[3][SECURITY_MAX_SID_SIZE];
    static BYTE groups_space[8192], user_space[256]; TOKEN_GROUPS *groups = (void *)groups_space; SID_AND_ATTRIBUTES deny[200], keep[201]; HANDLE own, made; DWORD n, i, denied = 0, kept = 0;
    PSID null_sid, user; TOKEN_MANDATORY_LABEL label = { { NULL, SE_GROUP_INTEGRITY } }; SID_AND_ATTRIBUTES restricting[5] = { { 0 } }; DWORD restrict_count = 0, size;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &own )) return FALSE;
    GetTokenInformation( own, TokenGroups, groups, sizeof(groups_space), &n ); user = token_user( own, user_space, sizeof(user_space) );
    for (i = 0; i < groups->GroupCount && denied < 199; i++)
    {
        if (groups->Groups[i].Attributes & SE_GROUP_INTEGRITY) continue;
        /* the logon session's group stays, as Chromium leaves it: the window station lets that one in */
        if (groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) { if (gpu) restricting[restrict_count++].Sid = groups->Groups[i].Sid; }
        else if (gpu && (IsWellKnownSid( groups->Groups[i].Sid, WinBuiltinUsersSid ) || IsWellKnownSid( groups->Groups[i].Sid, WinWorldSid ) ||
                         IsWellKnownSid( groups->Groups[i].Sid, WinInteractiveSid ))) ;      /* stay enabled */
        else { deny[denied].Sid = groups->Groups[i].Sid; deny[denied++].Attributes = 0; }
        keep[kept].Sid = groups->Groups[i].Sid; keep[kept++].Attributes = 0;
    }
    if (!gpu) { deny[denied].Sid = user; deny[denied++].Attributes = 0; }
    keep[kept].Sid = user; keep[kept++].Attributes = 0;
    if (gpu) for (i = 0; i < 3; i++) { size = sizeof(sids[i]); CreateWellKnownSid( limited[i], NULL, sids[i], &size ); restricting[restrict_count++].Sid = sids[i]; }
    else { ConvertStringSidToSidW( L"S-1-0-0", &null_sid ); restricting[restrict_count++].Sid = null_sid; }
    ConvertStringSidToSidW( L"S-1-16-4096", &label.Label.Sid );
    /* DISABLE_MAX_PRIVILEGE leaves SeChangeNotifyPrivilege: the GPU process has that one, a renderer none, so there each is removed by name */
    if (gpu) i = CreateRestrictedToken( own, DISABLE_MAX_PRIVILEGE, denied, deny, 0, NULL, restrict_count, restricting, process );
    else
    {
        static BYTE privileges_space[4096]; TOKEN_PRIVILEGES *privileges = (void *)privileges_space;
        if (!GetTokenInformation( own, TokenPrivileges, privileges, sizeof(privileges_space), &n )) return FALSE;
        i = CreateRestrictedToken( own, 0, denied, deny, privileges->PrivilegeCount, privileges->Privileges, restrict_count, restricting, process );
    }
    if (!i) return FALSE;
    SetTokenInformation( *process, TokenIntegrityLevel, &label, sizeof(label) );
    /* the same access as the user, but restricted, too: a restricted process may not take another kind */
    if (!CreateRestrictedToken( own, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, kept, keep, &made )) return FALSE;
    SetTokenInformation( made, TokenIntegrityLevel, &label, sizeof(label) );
    return DuplicateTokenEx( made, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, thread );
}

/* one process of a variant; "nothing" as mode: it only waits */
static BOOL start( char which, const WCHAR *mode, struct shared *s, HANDLE map, HANDLE output, HANDLE file, HDESK desktop, PSID container, PROCESS_INFORMATION *pi, HANDLE *job )
{
    STARTUPINFOEXW si = { { sizeof(si) } }; WCHAR command[MAX_PATH + 60], place[200], station[100] = L""; SIZE_T size = 0; HANDLE inherit[3], process = NULL, thread = NULL, own; DWORD n, count = 0;
    SECURITY_CAPABILITIES caps = { 0 }; SID_AND_ATTRIBUTES cap = { NULL, SE_GROUP_ENABLED }; DWORD policy = 1 /* PROCESS_CREATION_ALL_APPLICATION_PACKAGES_OPT_OUT */; BOOL ok;
    DWORD64 mitigation = PROCESS_CREATION_MITIGATION_POLICY_WIN32K_SYSTEM_CALL_DISABLE_ALWAYS_ON;
    /* no console: a process that may write nowhere cannot make one, and does not start (c0000142) */
    DWORD flags = CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | DETACHED_PROCESS;

    swprintf( command, ARRAYSIZE(command), L"\"%ls\" %ls %lc %I64x", s->self, mode, which, (ULONGLONG)(ULONG_PTR)map );
    InitializeProcThreadAttributeList( NULL, 3, 0, &size ); si.lpAttributeList = malloc( size ); InitializeProcThreadAttributeList( si.lpAttributeList, 3, 0, &size );
    inherit[count++] = map; inherit[count++] = output; inherit[count++] = file;
    if (!UpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, count * sizeof(HANDLE), NULL, NULL )) fprintf( stderr, "handle list: error %lu\n", GetLastError() );
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES; si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = output;
    *job = NULL;
    switch (which)
    {
    case 'a':
        ok = CreateProcessW( s->self, command, NULL, NULL, TRUE, flags, NULL, NULL, &si.StartupInfo, pi ); break;
    case 'g':
        if (!UpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY, &mitigation, sizeof(mitigation), NULL, NULL )) fprintf( stderr, "mitigation: error %lu\n", GetLastError() );
        /* fall through */
    case 'b':
    case 'h':
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = { 0 }; JOBOBJECT_BASIC_UI_RESTRICTIONS ui = { JOB_OBJECT_UILIMIT_ALL };
        if (!sandbox_tokens( which == 'h', &process, &thread )) { fprintf( stderr, "tokens: error %lu\n", GetLastError() ); return FALSE; }
        GetUserObjectInformationW( GetProcessWindowStation(), UOI_NAME, station, sizeof(station), &n );
        GetUserObjectInformationW( desktop, UOI_NAME, place, sizeof(place), &n ); lstrcatW( station, L"\\" ); lstrcatW( station, place );
        if (which != 'h') si.StartupInfo.lpDesktop = station;
        *job = CreateJobObjectW( NULL, NULL ); limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; limit.BasicLimitInformation.ActiveProcessLimit = 1;
        SetInformationJobObject( *job, JobObjectExtendedLimitInformation, &limit, sizeof(limit) ); if (which != 'h') SetInformationJobObject( *job, JobObjectBasicUIRestrictions, &ui, sizeof(ui) );
        ok = CreateProcessAsUserW( process, s->self, command, NULL, NULL, TRUE, flags, NULL, NULL, &si.StartupInfo, pi );
        if (ok && !AssignProcessToJobObject( *job, pi->hProcess )) fprintf( stderr, "job: error %lu\n", GetLastError() );
        if (ok && !SetThreadToken( &pi->hThread, thread )) fprintf( stderr, "first token: error %lu\n", GetLastError() );
        break;
    }
    case 'w':
    {
        static BYTE groups_space[8192], sid[SECURITY_MAX_SID_SIZE]; TOKEN_GROUPS *groups = (void *)groups_space; static BYTE world[SECURITY_MAX_SID_SIZE]; SID_AND_ATTRIBUTES restricting[3] = { { 0 } }; DWORD i, length = sizeof(sid), world_length = sizeof(world);
        OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &own ); GetTokenInformation( own, TokenGroups, groups, sizeof(groups_space), &n );
        CreateWellKnownSid( WinWriteRestrictedCodeSid, NULL, sid, &length ); CreateWellKnownSid( WinWorldSid, NULL, world, &world_length ); restricting[0].Sid = sid; restricting[1].Sid = world; n = 2;
        for (i = 0; i < groups->GroupCount && n < 3; i++) if (groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) restricting[n++].Sid = groups->Groups[i].Sid;
        if (!CreateRestrictedToken( own, WRITE_RESTRICTED, 0, NULL, 0, NULL, n, restricting, &process )) { fprintf( stderr, "write restricted token: error %lu\n", GetLastError() ); return FALSE; }
        ok = CreateProcessAsUserW( process, s->self, command, NULL, NULL, TRUE, flags, NULL, NULL, &si.StartupInfo, pi ); break;
    }
    case 'c':
    {
        TOKEN_MANDATORY_LABEL label = { { NULL, SE_GROUP_INTEGRITY } };
        OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &own ); DuplicateTokenEx( own, TOKEN_ALL_ACCESS, NULL, SecurityAnonymous, TokenPrimary, &process );
        ConvertStringSidToSidW( L"S-1-16-4096", &label.Label.Sid ); SetTokenInformation( process, TokenIntegrityLevel, &label, sizeof(label) );
        ok = CreateProcessAsUserW( process, s->self, command, NULL, NULL, TRUE, flags, NULL, NULL, &si.StartupInfo, pi ); break;
    }
    default:
        if (!container) { fprintf( stderr, "no container\n" ); return FALSE; }
        caps.AppContainerSid = container;
        if (which == 'e') { ConvertStringSidToSidW( L"S-1-15-3-1", &cap.Sid ); caps.Capabilities = &cap; caps.CapabilityCount = 1; }
        if (!UpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps, sizeof(caps), NULL, NULL )) fprintf( stderr, "container: error %lu\n", GetLastError() );
        if (which == 'f' && !UpdateProcThreadAttribute( si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY, &policy, sizeof(policy), NULL, NULL ))
            fprintf( stderr, "less privileged: error %lu\n", GetLastError() );
        ok = CreateProcessW( s->self, command, NULL, NULL, TRUE, flags, NULL, NULL, &si.StartupInfo, pi ); break;
    }
    if (!ok) { fprintf( stderr, "%c: process not started, error %lu\n", which, GetLastError() ); return FALSE; }
    ResumeThread( pi->hThread );
    return TRUE;
}

static DWORD WINAPI copy_output( void *arg )
{
    char text[4096]; DWORD n;
    while (ReadFile( (HANDLE)arg, text, sizeof(text), &n, NULL ) && n) fwrite( text, 1, n, stdout );
    return 0;
}

static void remove_folder( const WCHAR *folder )
{
    WCHAR path[MAX_PATH * 2]; WIN32_FIND_DATAW data; HANDLE find;
    swprintf( path, ARRAYSIZE(path), L"%ls\\*", folder );
    if ((find = FindFirstFileW( path, &data )) != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
            swprintf( path, ARRAYSIZE(path), L"%ls\\%ls", folder, data.cFileName );
            if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;      /* never made here */
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_folder( path ); else DeleteFileW( path );
        } while (FindNextFileW( find, &data ));
        FindClose( find );
    }
    RemoveDirectoryW( folder );
}

int wmain( int argc, WCHAR **argv )
{
    HRESULT (WINAPI *create_profile)( const WCHAR *, const WCHAR *, const WCHAR *, SID_AND_ATTRIBUTES *, DWORD, PSID * ), (WINAPI *delete_profile)( const WCHAR * );
    SECURITY_ATTRIBUTES inherit = { sizeof(inherit), NULL, TRUE }; struct shared *s; HANDLE map, file, thread; HDESK desktop; HKEY key; PSID container = NULL; WSADATA wsa; SOCKET listener;
    struct sockaddr_in addr = { AF_INET }; int size = sizeof(addr); WCHAR path[MAX_PATH + 40], name[200], *known = NULL, *sid = NULL, user_sddl[600]; char variants[20] = "abghcwdef"; int i, k; HMODULE userenv;
    BYTE space[256]; HANDLE token;

    if (argc == 4 && !wcscmp( argv[1], L"child" )) return child( argv + 1 );
    if (argc >= 2 && !wcscmp( argv[1], L"nothing" )) { Sleep( 120000 ); return 0; }
    if (argc >= 2) { for (i = 0; i < 9 && argv[1][i]; i++) variants[i] = (char)argv[1][i]; variants[i] = 0; }

    map = CreateFileMappingW( INVALID_HANDLE_VALUE, &inherit, PAGE_READWRITE, 0, sizeof(*s), NULL ); s = MapViewOfFile( map, FILE_MAP_WRITE, 0, 0, sizeof(*s) );
    s->parent = GetCurrentProcessId(); ProcessIdToSessionId( s->parent, &s->session );
    GetTempPathW( MAX_PATH, s->temp ); if (s->temp[0]) s->temp[wcslen( s->temp ) - 1] = 0;
    GetEnvironmentVariableW( L"USERPROFILE", s->profile, MAX_PATH );
    if (SUCCEEDED(SHGetKnownFolderPath( &FOLDERID_LocalAppDataLow, 0, NULL, &known ))) lstrcpynW( s->low, known, MAX_PATH );

    /* the folder: the user, administrators and the system, as in a profile; the program itself and the way to it for everybody */
    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ); ConvertSidToStringSidW( token_user( token, space, sizeof(space) ), &sid );
    swprintf( s->root, MAX_PATH, L"%ls\\wex-containment-%lu", s->temp, s->parent );
    swprintf( user_sddl, ARRAYSIZE(user_sddl), L"D:P(A;OICI;FA;;;%ls)(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)", sid );
    if (!CreateDirectoryW( s->root, security( user_sddl ) )) { fprintf( stderr, "folder: error %lu\n", GetLastError() ); return 2; }
    swprintf( path, ARRAYSIZE(path), L"%ls\\program", s->root );
    swprintf( name, ARRAYSIZE(name), L"D:P(A;OICI;FA;;;%ls)(A;OICI;FRFX;;;WD)(A;OICI;FRFX;;;AC)(A;OICI;FRFX;;;S-1-15-2-2)", sid );
    CreateDirectoryW( path, security( name ) );
    swprintf( s->self, MAX_PATH, L"%ls\\program\\containment.exe", s->root ); GetModuleFileNameW( NULL, path, MAX_PATH ); CopyFileW( path, s->self, FALSE );
    swprintf( path, ARRAYSIZE(path), L"%ls\\plain", s->root ); CreateDirectoryW( path, NULL );
    put_file( path, L"file.txt", NULL );
    for (i = 0; variants[i]; i++) { swprintf( name, ARRAYSIZE(name), L"delete-%c.txt", variants[i] ); put_file( path, name, NULL ); }
    swprintf( name, ARRAYSIZE(name), L"D:P(A;;FA;;;%ls)(A;;FR;;;WD)", sid ); put_file( s->root, L"everyone.txt", name );
    swprintf( name, ARRAYSIZE(name), L"D:P(A;;FA;;;%ls)(A;;FR;;;AC)", sid ); put_file( s->root, L"packages.txt", name );
    swprintf( name, ARRAYSIZE(name), L"D:P(A;;FA;;;%ls)S:(ML;;NW;;;LW)", sid ); put_file( s->root, L"low.txt", name );
    swprintf( path, ARRAYSIZE(path), L"%ls\\plain\\file.txt", s->root );
    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &inherit, OPEN_EXISTING, 0, NULL ); s->file = (ULONG_PTR)file;

    if (!RegCreateKeyExW( HKEY_CURRENT_USER, KEY_NAME, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL )) RegCloseKey( key );
    swprintf( name, ARRAYSIZE(name), L"D:P(A;;KA;;;%ls)S:(ML;;NW;;;LW)", sid );
    if (!RegCreateKeyExW( HKEY_CURRENT_USER, KEY_NAME L"\\low", 0, NULL, 0, KEY_ALL_ACCESS, security( name ), &key, NULL )) RegCloseKey( key );
    if (!RegCreateKeyExW( HKEY_CURRENT_USER, KEY_NAME L"\\open", 0, NULL, 0, KEY_ALL_ACCESS, security( OPEN_SD ), &key, NULL )) RegCloseKey( key );

    for (k = 0; k < 2; k++)
    {
        SECURITY_ATTRIBUTES *sa = k ? security( OPEN_SD ) : NULL; const WCHAR *kind = k ? L"open" : L"default";
        swprintf( name, ARRAYSIZE(name), L"Local\\wex-containment-event-%ls", kind ); CreateEventW( sa, TRUE, FALSE, name );
        swprintf( name, ARRAYSIZE(name), L"Local\\wex-containment-mutex-%ls", kind ); CreateMutexW( sa, FALSE, name );
        swprintf( name, ARRAYSIZE(name), L"Local\\wex-containment-section-%ls", kind ); CreateFileMappingW( INVALID_HANDLE_VALUE, sa, PAGE_READWRITE, 0, 4096, name );
        for (i = 0; variants[i]; i++)
        {
            swprintf( name, ARRAYSIZE(name), L"\\\\.\\pipe\\wex-containment-%c-%ls", variants[i], kind );
            CreateNamedPipeW( name, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_REJECT_REMOTE_CLIENTS, 1, 64, 64, 0, sa );
        }
    }
    WSAStartup( MAKEWORD( 2, 2 ), &wsa ); listener = socket( AF_INET, SOCK_STREAM, 0 ); addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    bind( listener, (struct sockaddr *)&addr, sizeof(addr) ); listen( listener, 16 ); getsockname( listener, (struct sockaddr *)&addr, &size ); s->port = addr.sin_port;
    window_ready = CreateEventW( NULL, TRUE, FALSE, NULL ); CloseHandle( CreateThread( NULL, 0, window_thread, NULL, 0, NULL ) ); WaitForSingleObject( window_ready, 5000 );
    desktop = CreateDesktopW( L"wex-containment", NULL, NULL, 0, GENERIC_ALL, security( OPEN_SD ) );

    userenv = LoadLibraryW( L"userenv.dll" ); create_profile = (void *)GetProcAddress( userenv, "CreateAppContainerProfile" ); delete_profile = (void *)GetProcAddress( userenv, "DeleteAppContainerProfile" );
    if (strpbrk( variants, "def" ))
    {
        HRESULT hr = E_NOTIMPL;
        if (create_profile && delete_profile) { delete_profile( PROFILE ); hr = create_profile( PROFILE, L"containment probe", L"made and removed by a test", NULL, 0, &container ); }
        if (FAILED(hr)) { fprintf( stderr, "container profile: %08lx\n", hr ); container = NULL; }
    }

    for (i = 0; variants[i]; i++)
    {
        PROCESS_INFORMATION pi, sibling = { 0 }; HANDLE from, to, job, sibling_job = NULL; DWORD code = ~0u;
        CreatePipe( &from, &to, NULL, 0 ); SetHandleInformation( to, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT );
        s->sibling = start( variants[i], L"nothing", s, map, to, file, desktop, container, &sibling, &sibling_job ) ? sibling.dwProcessId : 0;
        fflush( stdout );
        if (start( variants[i], L"child", s, map, to, file, desktop, container, &pi, &job ))
        {
            thread = CreateThread( NULL, 0, copy_output, from, 0, NULL );
            if (WaitForSingleObject( pi.hProcess, 60000 )) { printf( "%c  END                                did not end\r\n", variants[i] ); TerminateProcess( pi.hProcess, 1 ); }
            else if (GetExitCodeProcess( pi.hProcess, &code ) && code) printf( "%c  END                                exit code %08lx\r\n", variants[i], code );
            if (sibling.hProcess) { TerminateProcess( sibling.hProcess, 0 ); WaitForSingleObject( sibling.hProcess, 5000 ); }
            CloseHandle( to ); WaitForSingleObject( thread, 5000 ); if (job) CloseHandle( job );
        }
        else { printf( "%c  START                              not possible\r\n", variants[i] ); if (sibling.hProcess) TerminateProcess( sibling.hProcess, 0 ); }
        if (sibling_job) CloseHandle( sibling_job );
        fflush( stdout );
    }

    CloseHandle( file ); if (container) delete_profile( PROFILE );
    RegDeleteTreeW( HKEY_CURRENT_USER, KEY_NAME ); remove_folder( s->root );
    fprintf( stderr, "left behind: %s\n", GetFileAttributesW( s->root ) == INVALID_FILE_ATTRIBUTES ? "nothing" : "the folder" );
    return 0;
}
