/*
 * probe-dir-sd.c: what DACL does a directory get when CreateDirectoryW is given an explicit descriptor?
 * Run on the Windows host and on a Wine guest; compare the rows. Creates and removes only its own directory.
 *
 * Usage: probe-dir-sd.exe <parent directory> <service name>
 * Copyright (C) the WineExplorer authors. License: GPL-2.0-or-later.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <wincrypt.h>
#include <stdio.h>
#include <wchar.h>

static void service_sid_string( const WCHAR *name, WCHAR *out, size_t len )
{
    HCRYPTPROV prov; HCRYPTHASH hash; BYTE digest[20]; DWORD dlen = 20, i, sub[5];
    WCHAR up[256];
    wcsncpy( up, name, 255 ); up[255] = 0; CharUpperW( up );
    CryptAcquireContextW( &prov, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT );
    CryptCreateHash( prov, CALG_SHA1, 0, 0, &hash );
    CryptHashData( hash, (BYTE *)up, (DWORD)wcslen( up ) * sizeof(WCHAR), 0 );
    CryptGetHashParam( hash, HP_HASHVAL, digest, &dlen, 0 );
    for (i = 0; i < 5; i++) memcpy( &sub[i], digest + i * 4, 4 );
    swprintf( out, len, L"S-1-5-80-%lu-%lu-%lu-%lu-%lu", sub[0], sub[1], sub[2], sub[3], sub[4] );
    CryptDestroyHash( hash ); CryptReleaseContext( prov, 0 );
}

static void dump( const WCHAR *label, const WCHAR *path, const WCHAR *svc_sid )
{
    PSECURITY_DESCRIPTOR sd = NULL; PACL dacl = NULL; PSID owner = NULL, group = NULL;
    SECURITY_DESCRIPTOR_CONTROL ctl; DWORD rev, err, i;
    WCHAR *s;
    err = GetNamedSecurityInfoW( path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                 DACL_SECURITY_INFORMATION, &owner, &group, &dacl, NULL, &sd );
    if (err) { wprintf( L"ROW %ls: GetNamedSecurityInfo error %lu\n", label, err ); return; }
    GetSecurityDescriptorControl( sd, &ctl, &rev );
    ConvertSidToStringSidW( owner, &s ); wprintf( L"ROW %ls: owner %ls\n", label, s ); LocalFree( s );
    wprintf( L"ROW %ls: control 0x%04x (protected %d, auto_inherited %d, dacl_present %d)\n", label, ctl,
             !!(ctl & SE_DACL_PROTECTED), !!(ctl & SE_DACL_AUTO_INHERITED), !!(ctl & SE_DACL_PRESENT) );
    if (!dacl) { wprintf( L"ROW %ls: null dacl\n", label ); LocalFree( sd ); return; }
    for (i = 0; i < dacl->AceCount; i++)
    {
        ACE_HEADER *h; ACCESS_ALLOWED_ACE *a;
        if (!GetAce( dacl, i, (void **)&h )) continue;
        a = (ACCESS_ALLOWED_ACE *)h;
        ConvertSidToStringSidW( (PSID)&a->SidStart, &s );
        wprintf( L"ROW %ls: ace %lu type %u flags 0x%02x mask 0x%08lx sid %ls\n", label, i, h->AceType, h->AceFlags,
                 a->Mask, s );
        LocalFree( s );
    }
    if (svc_sid)
    {
        PSID ssid; TRUSTEEW t; ACCESS_MASK eff = 0;
        if (ConvertStringSidToSidW( svc_sid, &ssid ))
        {
            BuildTrusteeWithSidW( &t, ssid );
            err = GetEffectiveRightsFromAclW( dacl, &t, &eff );
            wprintf( L"ROW %ls: effective rights of the service SID from the DACL: err %lu mask 0x%08lx\n", label, err, eff );
            LocalFree( ssid );
        }
    }
    LocalFree( sd );
}

static void run_case( const WCHAR *parent, const WCHAR *tag, const WCHAR *sddl_body, const WCHAR *svc_sid )
{
    WCHAR dir[MAX_PATH], sub[MAX_PATH], file[MAX_PATH], sddl[2048];
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    HANDLE h;
    DWORD err;
    BOOL ok;

    swprintf( sddl, 2048, L"D:%ls", sddl_body );
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, NULL ))
    { wprintf( L"ROW %ls: bad sddl, error %lu\n", tag, GetLastError() ); return; }
    swprintf( dir, MAX_PATH, L"%ls\\wexprobe-%ls", parent, tag );
    RemoveDirectoryW( dir );
    ok = CreateDirectoryW( dir, &sa ); err = GetLastError();
    wprintf( L"ROW %ls: CreateDirectoryW -> %d, error %lu\n", tag, ok, ok ? 0 : err );
    dump( tag, dir, svc_sid );
    swprintf( sub, MAX_PATH, L"%ls\\child", dir );
    ok = CreateDirectoryW( sub, NULL ); err = GetLastError();
    wprintf( L"ROW %ls: child CreateDirectoryW (no descriptor) -> %d, error %lu\n", tag, ok, ok ? 0 : err );
    dump( L"child-of-case", sub, svc_sid );
    swprintf( file, MAX_PATH, L"%ls\\f.txt", dir );
    h = CreateFileW( file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    err = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    wprintf( L"ROW %ls: file create in dir, error %lu\n", tag, err );
    if (h != INVALID_HANDLE_VALUE) { CloseHandle( h ); dump( L"file-of-case", file, svc_sid ); DeleteFileW( file ); }
    /* existing directory: the descriptor is not re-applied */
    ok = CreateDirectoryW( dir, &sa ); err = GetLastError();
    wprintf( L"ROW %ls: second CreateDirectoryW on existing dir -> %d, error %lu\n", tag, ok, ok ? 0 : err );
    /* clean up: the owner may always write the DACL; grant Everyone full control so the probe can delete its own files */
    {
        PSECURITY_DESCRIPTOR csd;
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW( L"D:(A;OICI;FA;;;WD)", SDDL_REVISION_1, &csd, NULL ))
        {
            BOOL present, def; PACL acl;
            GetSecurityDescriptorDacl( csd, &present, &acl, &def );
            SetNamedSecurityInfoW( sub, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, acl, NULL );
            SetNamedSecurityInfoW( dir, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, acl, NULL );
            LocalFree( csd );
        }
    }
    RemoveDirectoryW( sub );
    RemoveDirectoryW( dir );
    LocalFree( sa.lpSecurityDescriptor );
}

int wmain( int argc, WCHAR **argv )
{
    WCHAR svc[128], body[1024];
    if (argc < 3) { wprintf( L"usage: probe-dir-sd <parent> <service name>\n" ); return 2; }
    service_sid_string( argv[2], svc, 128 );
    wprintf( L"ROW service SID for %ls: %ls\n", argv[2], svc );

    /* container-inherit only; (A;CI;FA;;;SY)(A;CI;FA;;;BA)(A;CI;SDGRGWGX... uses explicit masks) */
    swprintf( body, 1024, L"(A;CI;FA;;;SY)(A;CI;FA;;;BA)(A;CI;0x1301bf;;;%ls)(A;CI;SD;;;BO)", svc );
    run_case( argv[1], L"ci", body, svc );
    swprintf( body, 1024, L"(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;0x1301bf;;;%ls)(A;OICI;SD;;;BO)", svc );
    run_case( argv[1], L"oici", body, svc );
    /* protected (no inheritance from the parent) */
    swprintf( body, 1024, L"PAI(A;CI;FA;;;SY)(A;CI;FA;;;BA)(A;CI;0x1301bf;;;%ls)(A;CI;SD;;;BO)", svc );
    run_case( argv[1], L"prot", body, svc );
    {
        HANDLE tok; DWORD n = 0; TOKEN_USER *tu; WCHAR *us;
        OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &tok );
        GetTokenInformation( tok, TokenUser, NULL, 0, &n );
        tu = LocalAlloc( 0, n ); GetTokenInformation( tok, TokenUser, tu, n, &n );
        ConvertSidToStringSidW( tu->User.Sid, &us );
        swprintf( body, 1024, L"(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;%ls)(A;OICI;0x1301bf;;;%ls)(A;OICI;SD;;;BO)", us, svc );
        run_case( argv[1], L"self", body, svc );
        LocalFree( us ); LocalFree( tu ); CloseHandle( tok );
    }
    return 0;
}
