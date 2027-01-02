/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* addpackage add|stage OPTIONS FILE-URI: PackageManager.AddPackageAsync or StagePackageAsync with these options (a number); prints the HRESULT of the operation
 * addpackage trust FILE: the certificate in this file is trusted in this prefix (test-updates.sh) */
#define COBJMACROS
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
#include <initguid.h>
#include <roapi.h>
#include <winstring.h>
#include <asyncinfo.h>
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include <windows.foundation.h>
#define WIDL_using_Windows_Management_Deployment
#define WIDL_using_Windows_ApplicationModel
#include <windows.management.deployment.h>

int wmain( int argc, WCHAR **argv )
{
    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress *operation = NULL;
    IUriRuntimeClassFactory *factory;
    IPackageManager2 *manager2;
    IPackageManager *manager;
    IUriRuntimeClass *uri = NULL;
    DeploymentOptions options;
    IInspectable *object;
    AsyncStatus status;
    IAsyncInfo *info;
    HSTRING str;
    HRESULT hr, error = E_FAIL;

    if (argc == 3 && !wcscmp( argv[1], L"trust" ))
    {
        HCERTSTORE store = CertOpenStore( CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_CURRENT_USER, L"Root" );
        static BYTE cert[8192];
        DWORD size = 0;
        HANDLE file = CreateFileW( argv[2], GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );

        return !(ReadFile( file, cert, sizeof(cert), &size, NULL ) &&
                 CertAddEncodedCertificateToStore( store, X509_ASN_ENCODING, cert, size, CERT_STORE_ADD_REPLACE_EXISTING, NULL ));
    }
    if (argc != 4) return 2;
    options = wcstoul( argv[2], NULL, 0 );
    RoInitialize( RO_INIT_MULTITHREADED );
    WindowsCreateString( L"Windows.Foundation.Uri", 22, &str );
    if (FAILED(hr = RoGetActivationFactory( str, &IID_IUriRuntimeClassFactory, (void **)&factory ))) goto done;
    WindowsCreateString( argv[3], wcslen( argv[3] ), &str );
    if (wcscmp( argv[1], L"register" ) && wcscmp( argv[1], L"provision" ) && FAILED(hr = IUriRuntimeClassFactory_CreateUri( factory, str, &uri ))) goto done;
    WindowsCreateString( L"Windows.Management.Deployment.PackageManager", 44, &str );
    if (FAILED(hr = RoActivateInstance( str, &object ))) goto done;
    if (!wcscmp( argv[1], L"provision" ))
    {
        IPackageManager6 *manager6;

        WindowsCreateString( argv[3], wcslen( argv[3] ), &str );
        if (FAILED(hr = IInspectable_QueryInterface( object, &IID_IPackageManager6, (void **)&manager6 ))) goto done;
        hr = IPackageManager6_ProvisionPackageForAllUsersAsync( manager6, str, &operation );
    }
    else if (!wcscmp( argv[1], L"register" ))
    {
        WindowsCreateString( argv[3], wcslen( argv[3] ), &str );
        if (FAILED(hr = IInspectable_QueryInterface( object, &IID_IPackageManager2, (void **)&manager2 ))) goto done;
        hr = IPackageManager2_RegisterPackageByFullNameAsync( manager2, str, NULL, options, &operation );
    }
    else if (!wcscmp( argv[1], L"stage" ))
    {
        if (FAILED(hr = IInspectable_QueryInterface( object, &IID_IPackageManager2, (void **)&manager2 ))) goto done;
        hr = IPackageManager2_StagePackageWithOptionsAsync( manager2, uri, NULL, options, &operation );
    }
    else
    {
        if (FAILED(hr = IInspectable_QueryInterface( object, &IID_IPackageManager, (void **)&manager ))) goto done;
        hr = IPackageManager_AddPackageAsync( manager, uri, NULL, options, &operation );
    }
    if (FAILED(hr)) goto done;
    if (FAILED(hr = IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info ))) goto done;
    while (SUCCEEDED(hr = IAsyncInfo_get_Status( info, &status )) && status == Started) Sleep( 50 );
    if (SUCCEEDED(hr)) hr = IAsyncInfo_get_ErrorCode( info, &error );
    if (SUCCEEDED(hr)) hr = status == Completed ? S_OK : error;
done:
    printf( "%08lx\n", (unsigned long)hr );
    return hr != S_OK;
}
