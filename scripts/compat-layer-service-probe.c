/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* compat-layer-service-probe MARKED OWN: for x11-compat-layers.sh (OS-136). What a service does: it impersonates another user and
 * starts a program for that user. The other user has "Run this program as an administrator" for MARKED, this one for OWN. Prints the
 * error (or "started") of both, and whose HKEY_CURRENT_USER this process has afterwards: it is let go before, so that it is as in a
 * service that has not used that key yet. The other user may use their own hive, as every user may.
 * Start it before elevation is enforced (a token can be made then); it waits until that is so. */
#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <stdio.h>

#define OTHER L"S-1-5-21-1111111111-2222222222-3333333333-4444"
#define LAYERS L"\\Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers"

static NTSTATUS (WINAPI *create_token)( HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *, TOKEN_TYPE, LUID *, LARGE_INTEGER *, TOKEN_USER *,
                                        TOKEN_GROUPS *, TOKEN_PRIVILEGES *, TOKEN_OWNER *, TOKEN_PRIMARY_GROUP *, TOKEN_DEFAULT_DACL *,
                                        TOKEN_SOURCE * );
static BOOL (CDECL *elevation_enforced)(void);

static HANDLE other_token(void)
{
    SECURITY_QUALITY_OF_SERVICE qos = { sizeof(qos), SecurityImpersonation, SECURITY_STATIC_TRACKING, FALSE };
    OBJECT_ATTRIBUTES attr = { sizeof(attr) };
    LARGE_INTEGER never = { .QuadPart = 0x7fffffffffffffffll };
    LUID logon = { 0x3e7, 0 };
    TOKEN_USER user = { { NULL, 0 } };
    TOKEN_GROUPS groups = { 0 };
    TOKEN_PRIVILEGES privs = { 0 };
    TOKEN_DEFAULT_DACL dacl = { NULL };
    TOKEN_SOURCE source = { "probe" };
    TOKEN_PRIMARY_GROUP group;
    TOKEN_OWNER owner;
    HANDLE full = NULL, token = NULL;
    NTSTATUS status;

    ConvertStringSidToSidW( OTHER, &user.User.Sid );
    owner.Owner = group.PrimaryGroup = user.User.Sid;
    attr.SecurityQualityOfService = &qos;
    if ((status = create_token( &full, TOKEN_ALL_ACCESS, &attr, TokenPrimary, &logon, &never, &user, &groups, &privs, &owner, &group,
                                &dacl, &source )))
        printf( "no token: %lx\n", (DWORD)status );
    /* one that is made this way counts as an elevated administrator's; this makes it a user's */
    else if (!CreateRestrictedToken( full, LUA_TOKEN, 0, NULL, 0, NULL, 0, NULL, &token )) printf( "no user's token: %lu\n", GetLastError() );
    return token;
}

/* a service has it; nobody else could give a program the token of another user */
static void enable_tcb( HANDLE token )
{
    TOKEN_PRIVILEGES privs = { 1 };

    LookupPrivilegeValueW( NULL, L"SeTcbPrivilege", &privs.Privileges[0].Luid );
    privs.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges( token, FALSE, &privs, 0, NULL, NULL );
    if (GetLastError()) printf( "no SeTcbPrivilege: %lu ", GetLastError() );
}

static void set_user( const WCHAR *sid, const WCHAR *name, const WCHAR *program )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    WCHAR path[400], sddl[300], *p;
    HKEY key;

    /* every level of the way has the user's own rights */
    swprintf( sddl, ARRAYSIZE(sddl), L"D:(A;OICI;KA;;;SY)(A;OICI;KA;;;BA)(A;OICI;KA;;;%ls)", sid );
    ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL );
    swprintf( path, ARRAYSIZE(path), L"%ls" LAYERS L"\\", sid );
    for (p = wcschr( path, '\\' ); p; p = wcschr( p + 1, '\\' ))
    {
        *p = 0;
        if (!RegCreateKeyExW( HKEY_USERS, path, 0, NULL, 0, KEY_QUERY_VALUE, &sa, &key, NULL )) RegCloseKey( key );
        *p = '\\';
    }
    LocalFree( sa.lpSecurityDescriptor );
    swprintf( path, ARRAYSIZE(path), L"%ls" LAYERS, sid );
    if (!RegCreateKeyExW( HKEY_USERS, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL ))
    {
        RegSetValueExW( key, program, 0, REG_SZ, (BYTE *)L"RUNASADMIN", sizeof(L"RUNASADMIN") );
        RegCloseKey( key );
    }
    if (!RegOpenKeyExW( HKEY_USERS, sid, 0, KEY_SET_VALUE, &key ))
    {
        RegSetValueExW( key, L"CompatLayerProbe", 0, REG_SZ, (const BYTE *)name, (wcslen( name ) + 1) * sizeof(WCHAR) );
        RegCloseKey( key );
    }
}

static void start( HANDLE token, const WCHAR *program )
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    if (!CreateProcessAsUserW( token, program, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, L"C:\\", &si, &pi ))
    {
        printf( "error %lu, ", GetLastError() );
        return;
    }
    TerminateProcess( pi.hProcess, 0 );
    printf( "started, " );
}

int wmain( int argc, WCHAR **argv )
{
    HMODULE ntdll = GetModuleHandleW( L"ntdll.dll" );
    WCHAR *own_sid, value[32] = L"nobody";
    BYTE buffer[256];
    DWORD size;
    HANDLE token, own;
    int i;

    if (argc < 3) return 2;
    create_token = (void *)GetProcAddress( ntdll, "NtCreateToken" );
    elevation_enforced = (void *)GetProcAddress( ntdll, "__wine_elevation_enforced" );
    if (!create_token || !elevation_enforced || !(token = other_token())) return 1;
    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, &own );
    GetTokenInformation( own, TokenUser, buffer, sizeof(buffer), &size );
    ConvertSidToStringSidW( ((TOKEN_USER *)buffer)->User.Sid, &own_sid );
    enable_tcb( own );
    set_user( OTHER, L"other", argv[1] );
    set_user( own_sid, L"own", argv[2] );
    printf( "ready " );
    fflush( stdout );
    for (i = 0; i < 600 && !elevation_enforced(); i++) Sleep( 100 );

    RegOverridePredefKey( HKEY_CURRENT_USER, NULL );
    if (!ImpersonateLoggedOnUser( token )) printf( "no impersonation: %lu ", GetLastError() );
    start( token, argv[1] );
    start( token, argv[2] );
    RevertToSelf();
    size = sizeof(value);
    RegGetValueW( HKEY_CURRENT_USER, NULL, L"CompatLayerProbe", RRF_RT_REG_SZ, NULL, value, &size );
    printf( "%ls\n", value );
    return 0;
}
