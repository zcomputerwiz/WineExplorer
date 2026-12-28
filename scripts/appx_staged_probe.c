/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The calls of an installer that stages a package and then gives it to a user or to everybody (test_sysrun_server.sh, c5_appx_staged):
 *
 *   appx_staged_probe trust FILE.cer      a test certificate into this user's trusted roots; untrust takes it out
 *   appx_staged_probe stage FILE_URI      PackageManager.StagePackageAsync
 *   appx_staged_probe register FULL_NAME  PackageManager2.RegisterPackageByFullNameAsync
 *   appx_staged_probe provision FAMILY    PackageManager6.ProvisionPackageForAllUsersAsync
 *
 * One line on stdout, "COMMAND=ERROR" (an HRESULT, 00000000 for success); the error text of the deployment goes to stderr.
 * Raw vtable slots, so that a bare mingw builds it: x86_64-w64-mingw32-gcc -municode ... -lcrypt32
 */
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

typedef void *HSTRING_;
typedef HRESULT (WINAPI *activation_factory_t)( HSTRING_, const GUID *, void ** );
typedef HRESULT (WINAPI *create_string_t)( const WCHAR *, UINT32, HSTRING_ * );
typedef HRESULT (WINAPI *initialize_t)( int );
typedef const WCHAR *(WINAPI *raw_buffer_t)( HSTRING_, UINT32 * );

#define CALL( obj, slot, type, ... ) ((type)(*(void ***)(obj))[slot])( obj, __VA_ARGS__ )

static const GUID iid_factory = {0x00000035, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID iid_async_info = {0x00000036, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const GUID iid_uri_factory = {0x44a9796f, 0x723e, 0x4fdf, {0xa2, 0x18, 0x03, 0x3e, 0x75, 0xb0, 0xc0, 0x84}};
static const GUID iid_manager2 = {0xf7aad08d, 0x0840, 0x46f2, {0xb5, 0xd8, 0xca, 0xd4, 0x76, 0x93, 0xa0, 0x95}};
static const GUID iid_manager6 = {0x0847e909, 0x53cd, 0x4e4f, {0x83, 0x2e, 0x57, 0xd1, 0x80, 0xf6, 0xe4, 0x47}};

static activation_factory_t get_factory;
static create_string_t create_string;
static raw_buffer_t raw_buffer;

static HSTRING_ string( const WCHAR *text )
{
    HSTRING_ ret = NULL;

    create_string( text, wcslen( text ), &ret );
    return ret;
}

static HRESULT query( void *obj, const GUID *iid, void **out )
{
    return CALL( obj, 0, HRESULT (WINAPI *)( void *, const GUID *, void ** ), iid, out );
}

/* the operation's end: its error, and what the deployment says about it */
static HRESULT finish( void *operation )
{
    void *info = NULL, *result = NULL;
    HRESULT hr, code = E_FAIL;
    int status = 0, i;

    if (FAILED(hr = query( operation, &iid_async_info, &info ))) return hr;
    for (i = 0; i < 1500; i++)   /* a consent window can be open for a while */
    {
        if (FAILED(hr = CALL( info, 7, HRESULT (WINAPI *)( void *, int * ), &status ))) return hr;
        if (status) break;
        Sleep( 100 );
    }
    if (!status) return HRESULT_FROM_WIN32( ERROR_TIMEOUT );
    CALL( info, 8, HRESULT (WINAPI *)( void *, HRESULT * ), &code );
    if (SUCCEEDED(CALL( operation, 10, HRESULT (WINAPI *)( void *, void ** ), &result )) && result)
    {
        HSTRING_ text = NULL;

        CALL( result, 6, HRESULT (WINAPI *)( void *, HSTRING_ * ), &text );
        fprintf( stderr, "text: %ls\n", raw_buffer( text, NULL ) );
    }
    fprintf( stderr, "status %d, error %08lx\n", status, (unsigned long)code );
    return status == 1 ? S_OK : FAILED(code) ? code : E_FAIL;
}

static HRESULT deploy( const WCHAR *command, const WCHAR *name )
{
    void *factory = NULL, *manager = NULL, *other = NULL, *operation = NULL, *uri = NULL;
    HRESULT hr;

    if (FAILED(hr = get_factory( string( L"Windows.Management.Deployment.PackageManager" ), &iid_factory, &factory ))) return hr;
    if (FAILED(hr = CALL( factory, 6, HRESULT (WINAPI *)( void *, void ** ), &manager ))) return hr;
    if (!wcscmp( command, L"stage" ))
    {
        void *uris = NULL;

        if (FAILED(hr = get_factory( string( L"Windows.Foundation.Uri" ), &iid_uri_factory, &uris ))) return hr;
        if (FAILED(hr = CALL( uris, 6, HRESULT (WINAPI *)( void *, HSTRING_, void ** ), string( name ), &uri ))) return hr;
        hr = CALL( manager, 9, HRESULT (WINAPI *)( void *, void *, void *, void ** ), uri, NULL, &operation );
    }
    else if (!wcscmp( command, L"register" ))
    {
        if (FAILED(hr = query( manager, &iid_manager2, &other ))) return hr;
        hr = CALL( other, 8, HRESULT (WINAPI *)( void *, HSTRING_, void *, int, void ** ), string( name ), NULL, 0, &operation );
    }
    else
    {
        if (FAILED(hr = query( manager, &iid_manager6, &other ))) return hr;
        hr = CALL( other, 6, HRESULT (WINAPI *)( void *, HSTRING_, void ** ), string( name ), &operation );
    }
    if (FAILED(hr)) return hr;
    return operation ? finish( operation ) : E_POINTER;
}

static HRESULT trust( const WCHAR *path, BOOL remove )
{
    const CERT_CONTEXT *cert = NULL, *found = NULL;
    static BYTE data[8192];
    HCERTSTORE store;
    DWORD size = 0;
    HANDLE file;
    BOOL ret;

    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE || !ReadFile( file, data, sizeof(data), &size, NULL )) return HRESULT_FROM_WIN32( GetLastError() );
    CloseHandle( file );
    if (!(store = CertOpenStore( CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_CURRENT_USER, L"Root" )) ||
        !(cert = CertCreateCertificateContext( X509_ASN_ENCODING, data, size )))
        return HRESULT_FROM_WIN32( GetLastError() );
    if (!remove) ret = CertAddCertificateContextToStore( store, cert, CERT_STORE_ADD_REPLACE_EXISTING, NULL );
    else ret = (found = CertFindCertificateInStore( store, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, cert, NULL )) &&
               CertDeleteCertificateFromStore( found );
    if (!ret) return HRESULT_FROM_WIN32( GetLastError() );
    CertFreeCertificateContext( cert );
    CertCloseStore( store, 0 );
    return S_OK;
}

int wmain( int argc, WCHAR **argv )
{
    HMODULE combase = LoadLibraryW( L"combase.dll" );
    HRESULT hr;

    if (argc != 3 || !combase) return 2;
    if (!wcscmp( argv[1], L"trust" )) hr = trust( argv[2], FALSE );
    else if (!wcscmp( argv[1], L"untrust" )) hr = trust( argv[2], TRUE );
    else
    {
        get_factory = (activation_factory_t)(void *)GetProcAddress( combase, "RoGetActivationFactory" );
        create_string = (create_string_t)(void *)GetProcAddress( combase, "WindowsCreateString" );
        raw_buffer = (raw_buffer_t)(void *)GetProcAddress( combase, "WindowsGetStringRawBuffer" );
        ((initialize_t)(void *)GetProcAddress( combase, "RoInitialize" ))( 1 /* RO_INIT_MULTITHREADED */ );
        hr = deploy( argv[1], argv[2] );
    }
    printf( "%ls=%08lx\n", argv[1], (unsigned long)hr );
    return FAILED(hr);
}
