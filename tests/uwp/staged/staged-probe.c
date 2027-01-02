/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * What the system says about the versions of a package (test-staged.sh):
 *
 *   staged-probe family FAMILY           the versions that GetPackagesByPackageFamily and FindPackagesByPackageFamily give
 *   staged-probe package FULL_NAME       the errors of the questions about one version
 *   staged-probe manager FAMILY          the versions that the searches of PackageManager give: by family of the user and of everybody, by name and publisher
 *   staged-probe object FULL_NAME        what the Package of one version says
 *   staged-probe answers FAMILY          PackageManager's answers to types and to names and users that are none (those of Windows 11)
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

/* Windows.Management.Deployment by the slots of its interfaces, which MinGW's headers do not have */
typedef struct string *STR;
#define CALL(obj, slot, ...) ((HRESULT (WINAPI *)())(*(void ***)(obj))[slot])( obj, ##__VA_ARGS__ )
#define DROP(obj) IUnknown_Release( (IUnknown *)(obj) )
static const GUID iid_manager = { 0x9a7d4b65, 0x5e8f, 0x4fc7, { 0xa2, 0xe5, 0x7f, 0x69, 0x25, 0xcb, 0x8b, 0x53 } };
static const GUID iid_manager2 = { 0xf7aad08d, 0x0840, 0x46f2, { 0xb5, 0xd8, 0xca, 0xd4, 0x76, 0x93, 0xa0, 0x95 } };
static HRESULT (WINAPI *create_string)( const WCHAR *, UINT32, STR * );
static const WCHAR *(WINAPI *string_text)( STR, UINT32 * );
static void *manager, *manager2;

static STR str( const WCHAR *text )
{
    STR ret = NULL;
    create_string( text, wcslen( text ), &ret );
    return ret;
}

static BOOL get_manager(void)
{
    HMODULE combase = LoadLibraryW( L"combase.dll" );
    HRESULT (WINAPI *activate)( STR, void ** ) = (void *)GetProcAddress( combase, "RoActivateInstance" );
    HRESULT (WINAPI *init)( int ) = (void *)GetProcAddress( combase, "RoInitialize" );
    void *object;
    HRESULT hr;

    create_string = (void *)GetProcAddress( combase, "WindowsCreateString" );
    string_text = (void *)GetProcAddress( combase, "WindowsGetStringRawBuffer" );
    init( 1 );
    if (FAILED(hr = activate( str( L"Windows.Management.Deployment.PackageManager" ), &object ))) printf( "no manager %#lx\n", hr );
    else hr = CALL( object, 0, &iid_manager, &manager );
    if (SUCCEEDED(hr)) hr = CALL( object, 0, &iid_manager2, &manager2 );
    return SUCCEEDED(hr);
}

static void print_id( void *package )
{
    void *id;
    STR text = NULL;

    if (FAILED(CALL( package, 6, &id ))) return;
    CALL( id, 12, &text );
    printf( " %ls", string_text( text, NULL ) );
    DROP( id );
}

/* the error, and with names what is in the list, else how many are */
static void print_list( const char *what, HRESULT hr, void *list, BOOL names )
{
    unsigned int count = 0;
    BYTE more = 0;
    void *iter, *package;

    printf( "%s %lx:", what, hr );
    if (SUCCEEDED(hr) && list && SUCCEEDED(CALL( list, 6, &iter )))
    {
        for (CALL( iter, 7, &more ); more; CALL( iter, 8, &more ), count++)
        {
            if (FAILED(CALL( iter, 6, &package ))) break;
            if (names) print_id( package );
            DROP( package );
        }
        DROP( iter );
        DROP( list );
        if (!names) printf( " %u", count );
    }
    printf( "\n" );
}

static void print_manager(void)
{
    WCHAR *base = _wcsdup( name );
    void *list = NULL;
    HRESULT hr;

    *wcschr( base, '_' ) = 0;
    hr = CALL( manager, 20, NULL, str( name ), &list );
    print_list( "user", hr, list, TRUE );
    hr = CALL( manager, 19, str( name ), &list );
    print_list( "all", hr, list, TRUE );
    hr = CALL( manager, 14, NULL, str( base ), str( L"CN=WexStaged" ), &list );
    print_list( "name", hr, list, TRUE );
}

static void print_object(void)
{
    void *package = NULL, *view, *other, *folder, *item;
    static const GUID iid_item = { 0x4207a996, 0xca2f, 0x42f7, { 0xbd, 0xe8, 0x8b, 0x10, 0x45, 0x7a, 0x7f, 0x30 } };
    static const GUID iid_package2 = { 0xa6612fb6, 0x7688, 0x4ace, { 0x95, 0xfb, 0x35, 0x95, 0x38, 0xe7, 0xaa, 0x01 } };
    BYTE framework = 9;
    UINT32 count = 0, i;
    STR text = NULL;
    HRESULT hr = CALL( manager, 21, NULL, str( name ), &package );

    printf( "object %lx:", hr );
    if (!package) { printf( " none\n" ); return; }
    print_id( package );
    CALL( package, 8, &framework );
    printf( " framework %d needs", framework );
    if (SUCCEEDED(CALL( package, 9, &view )))
    {
        CALL( view, 7, &count );
        for (i = 0; i < count; i++) if (SUCCEEDED(CALL( view, 6, i, &other ))) { print_id( other ); DROP( other ); }
        DROP( view );
    }
    if (SUCCEEDED(CALL( package, 0, &iid_package2, &other )))
    {
        CALL( other, 6, &text );
        printf( " display %ls", string_text( text, NULL ) );
        DROP( other );
    }
    if (SUCCEEDED(CALL( package, 7, &folder )))
    {
        if (SUCCEEDED(CALL( folder, 0, &iid_item, &item )))
        {
            const WCHAR *path;
            CALL( item, 12, &text );
            path = string_text( text, NULL );
            printf( " in %ls", wcsrchr( path, '\\' ) ? wcsrchr( path, '\\' ) + 1 : path );
            DROP( item );
        }
        DROP( folder );
    }
    DROP( package );
    printf( "\n" );
}

/* the thread goes on without the administrators' rights */
static void ordinary_user(void)
{
    BYTE sid[SECURITY_MAX_SID_SIZE];
    SID_AND_ATTRIBUTES admins = { sid };
    DWORD size = sizeof(sid);
    HANDLE token, limited, copy;

    if (!CreateWellKnownSid( WinBuiltinAdministratorsSid, NULL, sid, &size ) || !OpenProcessToken( GetCurrentProcess(), TOKEN_ALL_ACCESS, &token ) ||
        !CreateRestrictedToken( token, 0, 1, &admins, 0, NULL, 0, NULL, &limited ) ||
        !DuplicateTokenEx( limited, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation, &copy ) || !SetThreadToken( NULL, copy ))
        printf( "no ordinary user: error %lu\n", GetLastError() );
}

static void print_answers(void)
{
    static const UINT32 types[] = { 0, 1, 2, 4, 8, 3, 0xffffffff };
    WCHAR *base = _wcsdup( name );
    void *list = NULL;
    char what[32];
    unsigned int i;
    HRESULT hr;

    *wcschr( base, '_' ) = 0;
    for (i = 0; i < ARRAYSIZE(types); i++)
    {
        sprintf( what, "types %x", types[i] );
        hr = CALL( manager2, 14, NULL, str( name ), types[i], &list );
        print_list( what, hr, list, FALSE );
    }
#define ASK( what, call ) list = NULL; hr = call; print_list( what, hr, list, FALSE )
    ASK( "no user", CALL( manager, 12, str( L"nobody" ), &list ) );
    ASK( "another user", CALL( manager, 12, str( L"S-1-5-18" ), &list ) );
    ASK( "empty family", CALL( manager, 20, NULL, NULL, &list ) );
    ASK( "no family", CALL( manager, 20, NULL, str( L"nonsense" ), &list ) );
    ASK( "empty publisher", CALL( manager, 14, NULL, str( base ), NULL, &list ) );
    ASK( "publisher in small letters", CALL( manager, 14, NULL, str( base ), str( L"cn=wexstaged" ), &list ) );
    ASK( "NAME in capitals", CALL( manager, 14, NULL, str( _wcsupr( base ) ), str( L"CN=WexStaged" ), &list ) );
    list = NULL;
    hr = CALL( manager, 21, NULL, NULL, &list );
    printf( "empty full name %lx\n", hr );
    ordinary_user();
    ASK( "everybody's, for an ordinary user", CALL( manager, 19, str( name ), &list ) );
    ASK( "the own ones", CALL( manager, 20, NULL, str( name ), &list ) );
#undef ASK
}

static DWORD WINAPI ask( void *arg )
{
    if (!wcscmp( command, L"manager" ) || !wcscmp( command, L"object" ) || !wcscmp( command, L"answers" ))
    {
        if (!get_manager()) return 1;
        if (!wcscmp( command, L"manager" )) print_manager();
        else if (!wcscmp( command, L"object" )) print_object();
        else print_answers();
        return 0;
    }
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
