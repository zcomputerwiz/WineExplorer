/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Which token does a packaged program get from ActivateApplication? On Windows an ordinary one, also when the caller is
 * elevated (measured on Windows 10 22H2: medium integrity, not elevated). For Wine's x64 and x86 builds; one executable:
 *
 *   acttest main FAMILY OUTDIR       activates the application, then starts the next role with the elevated token that
 *                                    belongs to its own (only where elevation is not enforced); prints PASS/FAIL lines
 *   acttest elevated FAMILY OUTDIR   the same from an elevated program; may be started by hand on an installed machine
 *   acttest app OUTDIR NAME          activated: writes what its token says to OUTDIR\\NAME.txt
 *
 * MinGW build and run: run-activation.sh.
 */

#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <sddl.h>
#include <shobjidl.h>

/* from an elevated program; an ordinary one of a prefix that does not enforce elevation has a higher level itself */
#define EXPECTED "elevated 0 level 0x2000 administrators off restricted 0 package 1"

static int failures;

static void check( BOOL ok, const char *what, const char *detail )
{
    printf( "%s %s: %s\n", ok ? "PASS" : "FAIL", what, detail );
    fflush( stdout );
    if (!ok) failures++;
}

static BOOL is_elevated( HANDLE token )
{
    TOKEN_ELEVATION elevation = { 0 };
    DWORD len;

    return GetTokenInformation( token, TokenElevation, &elevation, sizeof(elevation), &len ) && elevation.TokenIsElevated;
}

static void describe( char *text )
{
    LONG (WINAPI *full_name)( UINT32 *, WCHAR * ) = (void *)GetProcAddress( GetModuleHandleW( L"kernel32.dll" ), "GetCurrentPackageFullName" );
    BYTE label[128], groups[16384];
    TOKEN_GROUPS *list = (TOKEN_GROUPS *)groups;
    const char *administrators = "absent";
    WCHAR name[256];
    UINT32 chars = 256;
    DWORD level = 0, len, i;
    HANDLE token;
    PSID sid = NULL;

    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token );
    if (GetTokenInformation( token, TokenIntegrityLevel, label, sizeof(label), &len ))
    {
        PSID s = ((TOKEN_MANDATORY_LABEL *)label)->Label.Sid;
        level = *GetSidSubAuthority( s, *GetSidSubAuthorityCount( s ) - 1 );
    }
    ConvertStringSidToSidW( L"S-1-5-32-544", &sid );
    if (sid && GetTokenInformation( token, TokenGroups, groups, sizeof(groups), &len ))
        for (i = 0; i < list->GroupCount; i++)
            if (EqualSid( list->Groups[i].Sid, sid )) administrators = (list->Groups[i].Attributes & SE_GROUP_ENABLED) ? "on" : "off";
    sprintf( text, "elevated %d level 0x%lx administrators %s restricted %d package %d", is_elevated( token ), level, administrators,
             IsTokenRestricted( token ) != 0, full_name && !full_name( &chars, name ) );
    CloseHandle( token );
}

static int run_app( const WCHAR *outdir, const WCHAR *name )
{
    WCHAR path[MAX_PATH], tmp[MAX_PATH];
    char text[300];
    FILE *f;

    describe( text );
    swprintf( path, MAX_PATH, L"%ls\\%ls.txt", outdir, name );
    swprintf( tmp, MAX_PATH, L"%ls\\%ls.tmp", outdir, name );
    if (!(f = _wfopen( tmp, L"wb" ))) return 1;
    fputs( text, f );
    fclose( f );
    return !MoveFileExW( tmp, path, MOVEFILE_REPLACE_EXISTING );
}

/* activates the application and compares what it says about its token */
static void activate( const WCHAR *family, const WCHAR *outdir, const WCHAR *name, const char *what )
{
    IApplicationActivationManager *manager = NULL;
    WCHAR aumid[256], args[MAX_PATH + 32], path[MAX_PATH];
    char text[300] = "";
    DWORD pid = 0;
    HRESULT hr;
    FILE *f;
    int i;

    swprintf( aumid, 256, L"%ls!App", family );
    swprintf( args, MAX_PATH + 32, L"app \"%ls\" %ls", outdir, name );
    swprintf( path, MAX_PATH, L"%ls\\%ls.txt", outdir, name );
    DeleteFileW( path );
    hr = CoCreateInstance( &CLSID_ApplicationActivationManager, NULL, CLSCTX_LOCAL_SERVER | CLSCTX_INPROC_SERVER,
                           &IID_IApplicationActivationManager, (void **)&manager );
    if (SUCCEEDED(hr))
    {
        hr = IApplicationActivationManager_ActivateApplication( manager, aumid, args, AO_NOERRORUI, &pid );
        IApplicationActivationManager_Release( manager );
    }
    if (FAILED(hr) || !pid)
    {
        sprintf( text, "activation 0x%08lx, process %lu", (unsigned long)hr, pid );
        check( FALSE, what, text );
        return;
    }
    for (i = 0; i < 300 && !(f = _wfopen( path, L"rb" )); i++) Sleep( 100 );
    if (f)
    {
        if (!fgets( text, sizeof(text), f )) text[0] = 0;
        fclose( f );
    }
    if (!wcscmp( name, L"from-elevated" )) check( !strcmp( text, EXPECTED ), what, text[0] ? text : "(nothing)" );
    else check( !strncmp( text, "elevated 0 ", 11 ) && strstr( text, " restricted 0 package 1" ), what, text[0] ? text : "(nothing)" );
}

static int run_elevated( const WCHAR *family, const WCHAR *outdir )
{
    HANDLE token;
    BOOL elevated;

    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token );
    elevated = is_elevated( token );
    CloseHandle( token );
    check( elevated, "this program is elevated", elevated ? "yes" : "no" );
    if (elevated) activate( family, outdir, L"from-elevated", "an elevated program activates an ordinary one" );
    return failures;
}

static int run_main( const WCHAR *family, const WCHAR *outdir )
{
    WCHAR path[MAX_PATH], cmdline[3 * MAX_PATH];
    TOKEN_LINKED_TOKEN linked = { 0 };
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD len, code = 99;
    HANDLE token;

    activate( family, outdir, L"from-ordinary", "an ordinary program activates an ordinary one" );
    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token );
    GetTokenInformation( token, TokenLinkedToken, &linked, sizeof(linked), &len );
    CloseHandle( token );
    GetModuleFileNameW( NULL, path, MAX_PATH );
    swprintf( cmdline, 3 * MAX_PATH, L"\"%ls\" elevated %ls \"%ls\"", path, family, outdir );
    if (linked.LinkedToken && CreateProcessAsUserW( linked.LinkedToken, path, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        WaitForSingleObject( pi.hProcess, 120000 );
        GetExitCodeProcess( pi.hProcess, &code );
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
        if (code) failures++;
    }
    else printf( "SKIP the elevated half (error %lu): start the role \"elevated\" from an elevated program\n", GetLastError() );
    printf( failures ? "FAILURES %d\n" : "ALL PASS\n", failures );
    return failures != 0;
}

int wmain( int argc, WCHAR *argv[] )
{
    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    if (argc >= 4 && !wcscmp( argv[1], L"main" )) return run_main( argv[2], argv[3] );
    if (argc >= 4 && !wcscmp( argv[1], L"elevated" )) return run_elevated( argv[2], argv[3] );
    if (argc >= 4 && !wcscmp( argv[1], L"app" )) return run_app( argv[2], argv[3] );
    fprintf( stderr, "usage: acttest main FAMILY OUTDIR | elevated FAMILY OUTDIR | app OUTDIR NAME\n" );
    return 2;
}
