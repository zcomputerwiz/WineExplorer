/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * What the system says about the versions of a package (test-staged.sh):
 *
 *   staged-probe family FAMILY           the versions that GetPackagesByPackageFamily and FindPackagesByPackageFamily give
 *   staged-probe package FULL_NAME       the errors of the questions about one version
 *   staged-probe start APP_USER_MODEL_ID ActivateApplication, and the package the program says it runs as
 *
 * The questions are asked on a thread with a stack of 64 KB: kernelbase cannot know whose thread it is on.
 */
#define COBJMACROS
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <initguid.h>
#include <shobjidl.h>
#include <appmodel.h>
#include <stdio.h>
#include <stdlib.h>

typedef LONG (WINAPI *find_t)( const WCHAR *, UINT32, UINT32 *, WCHAR **, UINT32 *, WCHAR *, UINT32 * );
typedef LONG (WINAPI *path_t)( const WCHAR *, UINT32 *, WCHAR * );
typedef LONG (WINAPI *open_t)( const WCHAR *, UINT32, PACKAGE_INFO_REFERENCE * );
typedef LONG (WINAPI *close_t)( PACKAGE_INFO_REFERENCE );

static const WCHAR *command, *name;

static void *get_proc( const char *proc ) { return (void *)GetProcAddress( GetModuleHandleW( L"kernelbase.dll" ), proc ); }

static void print_family( BOOL find )
{
    find_t find_packages = (find_t)get_proc( "FindPackagesByPackageFamily" );
    UINT32 count = 0, len = 0, i;
    WCHAR **names, *text;
    LONG err;

    err = find ? find_packages( name, 0x10 /* PACKAGE_FILTER_HEAD */, &count, NULL, &len, NULL, NULL )
               : GetPackagesByPackageFamily( name, &count, NULL, &len, NULL );
    names = calloc( count + 1, sizeof(*names) );
    text = calloc( len + 1, sizeof(*text) );
    if (err == ERROR_INSUFFICIENT_BUFFER)
        err = find ? find_packages( name, 0x10, &count, names, &len, text, NULL ) : GetPackagesByPackageFamily( name, &count, names, &len, text );
    printf( "%s %ld:", find ? "find" : "get", err );
    for (i = 0; !err && i < count; i++) printf( " %ls", names[i] );
    printf( "\n" );
    free( names );
    free( text );
}

static DWORD WINAPI ask( void *arg )
{
    if (!wcscmp( command, L"family" ))
    {
        print_family( FALSE );
        print_family( TRUE );
    }
    else
    {
        open_t open = (open_t)get_proc( "OpenPackageInfoByFullName" );
        close_t close = (close_t)get_proc( "ClosePackageInfo" );
        PACKAGE_INFO_REFERENCE ref;
        WCHAR *path = calloc( 600, sizeof(*path) );
        UINT32 len = 600, staged_len = 600;
        LONG path_err = ((path_t)get_proc( "GetPackagePathByFullName" ))( name, &len, path );
        LONG staged_err = ((path_t)get_proc( "GetStagedPackagePathByFullName" ))( name, &staged_len, path );
        LONG open_err = open( name, 0, &ref );

        if (!open_err) close( ref );
        printf( "path %ld staged %ld open %ld\n", path_err, staged_err, open_err );
        free( path );
    }
    return 0;
}

static int start(void)
{
    IApplicationActivationManager *manager;
    DWORD pid = 0;
    HRESULT hr;

    CoInitializeEx( NULL, COINIT_APARTMENTTHREADED );
    hr = CoCreateInstance( &CLSID_ApplicationActivationManager, NULL, CLSCTX_INPROC_SERVER, &IID_IApplicationActivationManager, (void **)&manager );
    if (SUCCEEDED(hr))
    {
        hr = IApplicationActivationManager_ActivateApplication( manager, name, NULL, AO_NOERRORUI, &pid );
        IApplicationActivationManager_Release( manager );
    }
    if (FAILED(hr)) printf( "start %#lx\n", hr );
    else
    {
        char path[64], text[256] = "";
        FILE *file = NULL;
        int i;

        sprintf( path, "C:\\staged\\app-%lu.txt", pid );
        for (i = 0; i < 100 && !text[0]; i++)
        {
            Sleep( 100 );
            if (!(file = fopen( path, "r" ))) continue;
            if (!fgets( text, sizeof(text), file )) text[0] = 0;
            fclose( file );
        }
        text[strcspn( text, "\r\n" )] = 0;
        printf( "start %s\n", text[0] ? text : "nothing written" );
    }
    CoUninitialize();
    return FAILED(hr);
}

int wmain( int argc, WCHAR **argv )
{
    HANDLE thread;

    if (argc != 3) return 2;
    command = argv[1];
    name = argv[2];
    if (!wcscmp( command, L"start" )) return start();
    if (!(thread = CreateThread( NULL, 0x10000, ask, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL ))) return 1;
    WaitForSingleObject( thread, INFINITE );
    fflush( stdout );
    return 0;
}
