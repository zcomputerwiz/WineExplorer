/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Window calls of a program whose token, or whose first thread's token, is a sandbox's (restricted to the null SID): B399. user32 is
 * loaded only when it is needed; a program that links it has the table of the windows open before it gives up its rights, which is why
 * this is not one of Wine's own user32 tests. For window-table-denied.sh.
 *   window-table-denied            starts itself in the four ways
 *   window-table-denied plain      no such token
 *   window-table-denied thread     the first thread impersonates the token and is the first to use user32; then the process itself
 *   window-table-denied identify   as thread, but the token is only good for identification, as a server's thread has its client's
 *   window-table-denied process    the process has the token, its first thread had a stronger one to begin with */
#include <windows.h>
#include <stdio.h>

static HMODULE user32;
static BOOL null_token( HANDLE *token, HANDLE *thread )
{
    SID_IDENTIFIER_AUTHORITY authority = { SECURITY_NULL_SID_AUTHORITY };
    SID_AND_ATTRIBUTES sid = { 0 };
    HANDLE own, copy;
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &own )) return FALSE;
    AllocateAndInitializeSid( &authority, 1, SECURITY_NULL_RID, 0, 0, 0, 0, 0, 0, 0, &sid.Sid );
    if (!CreateRestrictedToken( own, 0, 0, NULL, 0, NULL, 1, &sid, token )) return FALSE;
    if (!thread) return TRUE;
    return DuplicateTokenEx( own, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &copy ) && ((*thread = copy), TRUE);
}

#define USER(name) ((typeof(&name))GetProcAddress( user32, #name ))
static LONG CALLBACK fault( EXCEPTION_POINTERS *info )
{
    printf( "  EXCEPTION %08lx at %p\n", info->ExceptionRecord->ExceptionCode, info->ExceptionRecord->ExceptionAddress ); fflush( stdout );
    return EXCEPTION_CONTINUE_SEARCH;
}

static void calls( const char *who )
{
    HWND desktop, window;
    MSG msg;
    printf( "%s: SM_CXSCREEN %d, SM_CXBORDER %d\n", who, USER(GetSystemMetrics)( SM_CXSCREEN ), USER(GetSystemMetrics)( SM_CXBORDER ) );
    desktop = USER(GetDesktopWindow)();
    printf( "%s: desktop %s, IsWindow %d, FindWindow %s\n", who, desktop ? "yes" : "no", USER(IsWindow)( desktop ), USER(FindWindowA)( "Shell_TrayWnd", NULL ) ? "yes" : "no" );
    SetLastError( 0 );
    window = USER(CreateWindowExA)( 0, "Static", "tab", WS_POPUP | WS_VISIBLE, 10, 10, 200, 100, 0, 0, 0, NULL );
    printf( "%s: window %s, error %lu, IsWindow %d, visible %d\n", who, window ? "yes" : "no", window ? 0 : GetLastError(), USER(IsWindow)( window ), USER(IsWindowVisible)( window ) );
    while (USER(PeekMessageA)( &msg, 0, 0, 0, PM_REMOVE )) USER(DispatchMessageA)( &msg );
    if (window) { SetLastError( 0 ); printf( "%s: destroyed %d\n", who, USER(DestroyWindow)( window ) ); }
    fflush( stdout );
}
static DWORD WINAPI other( void *arg ) { calls( "another thread" ); return 0; }

int main( int argc, char **argv )
{
    HANDLE token, thread;
    if (argc > 1)
    {
        AddVectoredExceptionHandler( 1, fault );
        if (!strcmp( argv[1], "process" )) RevertToSelf();
        if (!strcmp( argv[1], "thread" ) && !(null_token( &token, NULL ) && ImpersonateLoggedOnUser( token ))) { printf( "no token, error %lu\n", GetLastError() ); return 1; }
        if (!strcmp( argv[1], "identify" ) && !(null_token( &token, NULL ) && DuplicateTokenEx( token, TOKEN_ALL_ACCESS, NULL, SecurityIdentification,
                                                TokenImpersonation, &thread ) && SetThreadToken( NULL, thread ))) { printf( "no token, error %lu\n", GetLastError() ); return 1; }
        if (!(user32 = LoadLibraryA( "user32.dll" ))) { printf( "user32: error %lu\n", GetLastError() ); return 1; }
        calls( argv[1] );
        if (!strcmp( argv[1], "thread" ) || !strcmp( argv[1], "identify" ))
        {
            BOOL still = OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token );
            printf( "the thread still has its token: %d, restricted %d\n", still, still && IsTokenRestricted( token ) );
            RevertToSelf();
            WaitForSingleObject( CreateThread( NULL, 0, other, NULL, 0, NULL ), INFINITE );
            calls( "the first thread as itself" );
        }
        printf( "END\n" ); fflush( stdout );
        return 0;
    }
    for (int i = 0; i < 4; i++)
    {
        static const char * const kinds[] = { "plain", "thread", "identify", "process" };
        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        char self[MAX_PATH], command[MAX_PATH + 20];
        DWORD code;
        BOOL ok;
        GetModuleFileNameA( NULL, self, MAX_PATH ); sprintf( command, "\"%s\" %s", self, kinds[i] );
        printf( "== %s\n", kinds[i] ); fflush( stdout );
        if (i < 3) ok = CreateProcessA( NULL, command, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi );
        else
        {
            ok = null_token( &token, &thread ) && CreateProcessAsUserA( token, NULL, command, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &si, &pi );
            if (ok) { if (!SetThreadToken( &pi.hThread, thread )) printf( "first token: error %lu\n", GetLastError() ); ResumeThread( pi.hThread ); }
        }
        if (!ok) { printf( "not started, error %lu\n", GetLastError() ); continue; }
        if (WaitForSingleObject( pi.hProcess, 60000 )) { printf( "it hangs\n" ); TerminateProcess( pi.hProcess, 99 ); }
        GetExitCodeProcess( pi.hProcess, &code ); printf( "exit %lx\n", code );
    }
    return 0;
}
