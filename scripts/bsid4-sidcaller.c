/*
 * WineExplorer Desktop Environment - Windows probe for BSID-4 (docs/SID_TO_NAME_USER_SERVER.md): what LookupAccountSidW
 * answers a medium, a low-integrity and an AppContainer caller. Build: x86_64-w64-mingw32-gcc -O1 -Wall
 * -o sidcaller.exe bsid4-sidcaller.c -ladvapi32 -luserenv
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later
 * version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
 * warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program; if not, write to the Free
 * Software Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 * Usage: sidcaller.exe all        writes sidcaller-out.txt next to the exe: the lookups as the caller (medium), from a
 *                                 low-integrity child and from an AppContainer child
 *        sidcaller.exe lookup     the lookups only, to stdout (what the children run)
 * Looked up: the caller's own SID, the machine's RIDs 500, 501 and 1000 to 1004 (other local accounts), and an unused
 * RID 4999.
 */

#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <sddl.h>
#include <userenv.h>
#include <aclapi.h>
#include <stdio.h>

static void print_token(void)
{
    HANDLE token;
    BYTE buf[512];
    DWORD len;
    DWORD ac = 0;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return;
    if (GetTokenInformation( token, TokenIntegrityLevel, buf, sizeof(buf), &len ))
    {
        TOKEN_MANDATORY_LABEL *l = (TOKEN_MANDATORY_LABEL *)buf;
        char *s;
        if (ConvertSidToStringSidA( l->Label.Sid, &s )) { printf( "integrity=%s\n", s ); LocalFree( s ); }
    }
    if (GetTokenInformation( token, TokenIsAppContainer, &ac, sizeof(ac), &len )) printf( "appcontainer=%lu\n", ac );
    CloseHandle( token );
}

static void lookup( const char *label, PSID sid )
{
    WCHAR name[256], domain[256];
    DWORD n = 256, d = 256;
    SID_NAME_USE use;
    char *s = NULL;

    ConvertSidToStringSidA( sid, &s );
    if (LookupAccountSidW( NULL, sid, name, &n, domain, &d, &use ))
        printf( "%s %s: ok use=%d name=%ls domain=%ls\n", label, s ? s : "?", (int)use, name, domain );
    else
        printf( "%s %s: error %lu\n", label, s ? s : "?", GetLastError() );
    if (s) LocalFree( s );
}

static int do_lookups(void)
{
    HANDLE token;
    BYTE buf[256];
    DWORD len, count, i;
    PSID own, other;
    static const DWORD rids[] = { 500, 501, 1000, 1001, 1002, 1003, 1004, 4999 };
    static const char *labels[] = { "rid500", "rid501", "rid1000", "rid1001", "rid1002", "rid1003", "rid1004", "rid4999" };

    print_token();
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ) ||
        !GetTokenInformation( token, TokenUser, buf, sizeof(buf), &len ))
    {
        printf( "token error %lu\n", GetLastError() );
        return 1;
    }
    own = ((TOKEN_USER *)buf)->User.Sid;
    lookup( "own", own );
    count = *GetSidSubAuthorityCount( own );
    if (count != 5 || *GetSidSubAuthority( own, 0 ) != 21)
    {
        printf( "own SID is not a machine account SID\n" );
        return 0;
    }
    for (i = 0; i < ARRAYSIZE(rids); i++)
    {
        SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
        if (!AllocateAndInitializeSid( &nt, 5, 21, *GetSidSubAuthority( own, 1 ), *GetSidSubAuthority( own, 2 ),
                                       *GetSidSubAuthority( own, 3 ), rids[i], 0, 0, 0, &other )) continue;
        lookup( labels[i], other );
        FreeSid( other );
    }
    CloseHandle( token );
    fflush( stdout );
    return 0;
}

/* runs "exe lookup" with the token or attribute list given, its stdout into out */
static void run_child( FILE *out, const char *what, HANDLE token, LPPROC_THREAD_ATTRIBUTE_LIST attrs, const WCHAR *exe )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOEXW si;
    PROCESS_INFORMATION pi;
    HANDLE rd, wr;
    WCHAR cmd[MAX_PATH + 16];
    char data[4096];
    DWORD got;
    BOOL ok;

    fprintf( out, "== %s\n", what );
    if (!CreatePipe( &rd, &wr, &sa, 0 )) { fprintf( out, "pipe error %lu\n", GetLastError() ); return; }
    SetHandleInformation( rd, HANDLE_FLAG_INHERIT, 0 );
    memset( &si, 0, sizeof(si) );
    si.StartupInfo.cb = attrs ? sizeof(si) : sizeof(si.StartupInfo);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = wr;
    si.lpAttributeList = attrs;
    swprintf( cmd, MAX_PATH + 16, L"\"%ls\" lookup", exe );
    if (token)
        ok = CreateProcessAsUserW( token, exe, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si.StartupInfo, &pi );
    else
        ok = CreateProcessW( exe, cmd, NULL, NULL, TRUE, attrs ? EXTENDED_STARTUPINFO_PRESENT : 0, NULL, NULL,
                             &si.StartupInfo, &pi );
    CloseHandle( wr );
    if (!ok) { fprintf( out, "create error %lu\n", GetLastError() ); CloseHandle( rd ); return; }
    while (ReadFile( rd, data, sizeof(data), &got, NULL ) && got) fwrite( data, 1, got, out );
    WaitForSingleObject( pi.hProcess, 30000 );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
    CloseHandle( rd );
}

/* a copy of the exe where ALL APPLICATION PACKAGES may read and run it (the shared folder has no ACLs) */
static BOOL stage_copy( const WCHAR *exe, WCHAR *copy, FILE *out )
{
    PSID aap = NULL;
    EXPLICIT_ACCESSW ea;
    PACL old = NULL, acl = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    DWORD err;

    ExpandEnvironmentStringsW( L"%PUBLIC%\\WexSidProbe", copy, MAX_PATH );
    CreateDirectoryW( copy, NULL );
    wcscat( copy, L"\\sidcaller.exe" );
    if (!CopyFileW( exe, copy, FALSE )) { fprintf( out, "copy error %lu\n", GetLastError() ); return FALSE; }
    if (!ConvertStringSidToSidW( L"S-1-15-2-1", &aap )) return FALSE;
    if ((err = GetNamedSecurityInfoW( copy, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &old, NULL, &sd )))
    { fprintf( out, "getsd error %lu\n", err ); return FALSE; }
    memset( &ea, 0, sizeof(ea) );
    ea.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.ptstrName = aap;
    if ((err = SetEntriesInAclW( 1, &ea, old, &acl )) ||
        (err = SetNamedSecurityInfoW( copy, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, acl, NULL )))
    { fprintf( out, "setsd error %lu\n", err ); return FALSE; }
    LocalFree( acl ); LocalFree( sd ); LocalFree( aap );
    return TRUE;
}

static int do_all(void)
{
    WCHAR exe[MAX_PATH], outpath[MAX_PATH], copy[MAX_PATH], *p;
    FILE *out;
    HANDLE token, low;
    PSID low_sid = NULL, ac_sid = NULL;
    TOKEN_MANDATORY_LABEL tml;
    SECURITY_CAPABILITIES caps;
    SIZE_T size = 0;
    LPPROC_THREAD_ATTRIBUTE_LIST attrs;
    HRESULT hr;

    GetModuleFileNameW( NULL, exe, MAX_PATH );
    wcscpy( outpath, exe );
    if ((p = wcsrchr( outpath, '\\' ))) p[1] = 0;
    wcscat( outpath, L"sidcaller-out.txt" );
    if (!(out = _wfopen( outpath, L"w" ))) return 1;
    if (!stage_copy( exe, copy, out )) { fclose( out ); return 1; }

    run_child( out, "medium (same token)", NULL, NULL, copy );

    if (OpenProcessToken( GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &token ) &&
        DuplicateTokenEx( token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &low ) &&
        ConvertStringSidToSidW( L"S-1-16-4096", &low_sid ))
    {
        tml.Label.Attributes = SE_GROUP_INTEGRITY;
        tml.Label.Sid = low_sid;
        if (SetTokenInformation( low, TokenIntegrityLevel, &tml, sizeof(tml) + GetLengthSid( low_sid ) ))
            run_child( out, "low integrity", low, NULL, copy );
        else
            fprintf( out, "== low integrity\nset integrity error %lu\n", GetLastError() );
    }
    else fprintf( out, "== low integrity\ntoken error %lu\n", GetLastError() );

    hr = CreateAppContainerProfile( L"WexSidProbe", L"WexSidProbe", L"BSID-4 probe", NULL, 0, &ac_sid );
    if (hr == HRESULT_FROM_WIN32( ERROR_ALREADY_EXISTS ))
        hr = DeriveAppContainerSidFromAppContainerName( L"WexSidProbe", &ac_sid );
    if (SUCCEEDED( hr ))
    {
        memset( &caps, 0, sizeof(caps) );
        caps.AppContainerSid = ac_sid;
        InitializeProcThreadAttributeList( NULL, 1, 0, &size );
        attrs = HeapAlloc( GetProcessHeap(), 0, size );
        if (InitializeProcThreadAttributeList( attrs, 1, 0, &size ) &&
            UpdateProcThreadAttribute( attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps, sizeof(caps), NULL, NULL ))
            run_child( out, "appcontainer (no capabilities)", NULL, attrs, copy );
        else
            fprintf( out, "== appcontainer\nattribute error %lu\n", GetLastError() );
        DeleteProcThreadAttributeList( attrs );
        FreeSid( ac_sid );
        DeleteAppContainerProfile( L"WexSidProbe" );
    }
    else fprintf( out, "== appcontainer\nprofile error 0x%08lx\n", (unsigned long)hr );
    DeleteFileW( copy );
    fprintf( out, "done\n" );
    fclose( out );
    return 0;
}

int main( int argc, char **argv )
{
    if (argc == 2 && !strcmp( argv[1], "lookup" )) return do_lookups();
    if (argc == 2 && !strcmp( argv[1], "all" )) return do_all();
    fprintf( stderr, "usage: sidcaller.exe all|lookup\n" );
    return 2;
}
