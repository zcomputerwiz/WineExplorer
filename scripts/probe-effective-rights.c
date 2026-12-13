/*
 * probe-effective-rights.c: what GetEffectiveRightsFromAclW returns for a trustee and an ACL (WO-B follow-up).
 * Run on the Windows host and in Wine; compare the rows. Prints one "ROW <case> | err=<n> mask=<hex>" line per case.
 *
 * Usage: probe-effective-rights.exe
 *
 * Copyright (C) the WineExplorer authors.
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either version 2 of the License, or (at your option) any
 * later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied
 * warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>
#include <stdio.h>
#include <wchar.h>

static WCHAR user_sid[256];

static void row_sid( const WCHAR *label, const WCHAR *dacl_sddl, const WCHAR *trustee_sid )
{
    PSECURITY_DESCRIPTOR sd = NULL;
    BOOL present = FALSE, defaulted;
    PACL acl = NULL;
    PSID sid = NULL;
    TRUSTEEW t;
    ACCESS_MASK mask = 0xdeadbeef;
    DWORD err;
    WCHAR full[2048];

    swprintf( full, 2048, L"D:%ls", dacl_sddl );
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( full, SDDL_REVISION_1, &sd, NULL ))
    {
        wprintf( L"ROW %ls | bad sddl %lu\n", label, GetLastError() );
        return;
    }
    GetSecurityDescriptorDacl( sd, &present, &acl, &defaulted );
    ConvertStringSidToSidW( trustee_sid, &sid );
    BuildTrusteeWithSidW( &t, sid );
    err = GetEffectiveRightsFromAclW( acl, &t, &mask );
    wprintf( L"ROW %ls | err=%lu mask=%#lx\n", label, err, mask );
    LocalFree( sid );
    LocalFree( sd );
}

static void row_name( const WCHAR *label, const WCHAR *dacl_sddl, WCHAR *name )
{
    PSECURITY_DESCRIPTOR sd = NULL;
    BOOL present = FALSE, defaulted;
    PACL acl = NULL;
    TRUSTEEW t;
    ACCESS_MASK mask = 0xdeadbeef;
    DWORD err;
    WCHAR full[2048];

    swprintf( full, 2048, L"D:%ls", dacl_sddl );
    ConvertStringSecurityDescriptorToSecurityDescriptorW( full, SDDL_REVISION_1, &sd, NULL );
    GetSecurityDescriptorDacl( sd, &present, &acl, &defaulted );
    BuildTrusteeWithNameW( &t, name );
    err = GetEffectiveRightsFromAclW( acl, &t, &mask );
    wprintf( L"ROW %ls | err=%lu mask=%#lx\n", label, err, mask );
    LocalFree( sd );
}

int wmain( void )
{
    WCHAR acl[1024], *s;
    HANDLE tok;
    DWORD n = 0;
    TOKEN_USER *tu;
    ACCESS_MASK mask = 0xdeadbeef;
    TRUSTEEW t;
    PSID sid;
    DWORD err;
    WCHAR everyone[] = L"Everyone", cu[] = L"CURRENT_USER", bogus[] = L"NoSuchAccount-wex";

    setvbuf( stdout, NULL, _IONBF, 0 );
    OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &tok );
    GetTokenInformation( tok, TokenUser, NULL, 0, &n );
    tu = LocalAlloc( 0, n );
    GetTokenInformation( tok, TokenUser, tu, n, &n );
    ConvertSidToStringSidW( tu->User.Sid, &s );
    wcscpy( user_sid, s );
    LocalFree( s );
    wprintf( L"# probe-effective-rights %d-bit\n", (int)sizeof(void *) * 8 );

    /* the trustee's own allow ACE */
    row_sid( L"own-allow", L"(A;;0x1301bf;;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    /* no ACE for the trustee */
    row_sid( L"no-ace", L"(A;;FA;;;SY)(A;;FA;;;BA)", L"S-1-5-80-1-2-3-4-5" );
    /* two allow ACEs add up */
    row_sid( L"two-allow", L"(A;;FR;;;S-1-5-80-1-2-3-4-5)(A;;0x2;;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    /* deny first, then allow */
    row_sid( L"deny-then-allow", L"(D;;0x2;;;S-1-5-80-1-2-3-4-5)(A;;FA;;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    /* allow first, then deny (not canonical) */
    row_sid( L"allow-then-deny", L"(A;;FA;;;S-1-5-80-1-2-3-4-5)(D;;0x2;;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    /* Everyone counts for any trustee? */
    row_sid( L"everyone-only", L"(A;;FR;;;WD)", L"S-1-5-80-1-2-3-4-5" );
    row_sid( L"authusers-only", L"(A;;FR;;;AU)", L"S-1-5-80-1-2-3-4-5" );
    row_sid( L"users-only", L"(A;;FR;;;BU)", L"S-1-5-80-1-2-3-4-5" );
    row_sid( L"everyone-deny", L"(D;;0x2;;;WD)(A;;FA;;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    /* generic rights in the ACE */
    row_sid( L"generic-all", L"(A;;GA;;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    row_sid( L"generic-read", L"(A;;GR;;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    /* inherit-only ACEs and inherited ACEs */
    row_sid( L"inherit-only", L"(A;CIIO;FA;;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    row_sid( L"inherited", L"(A;ID;FR;;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    row_sid( L"container-inherit", L"(A;CI;FR;;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    /* CREATOR OWNER */
    row_sid( L"creator-owner", L"(A;;FA;;;CO)", L"S-1-5-80-1-2-3-4-5" );
    /* a group trustee */
    row_sid( L"group-BA", L"(A;;FA;;;BA)(A;;FR;;;BU)", L"S-1-5-32-544" );
    row_sid( L"group-WD", L"(A;;FR;;;WD)(A;;FA;;;BA)", L"S-1-1-0" );
    /* the current user: are the token's groups counted for a SID trustee? */
    swprintf( acl, 1024, L"(A;;0x1;;;%ls)(A;;0x2;;;BU)(A;;0x4;;;BA)(A;;0x8;;;AU)(A;;0x10;;;IU)(A;;0x20;;;WD)", user_sid );
    row_sid( L"current-user-groups", acl, user_sid );
    row_sid( L"system-groups", L"(A;;0x1;;;SY)(A;;0x2;;;BU)(A;;0x4;;;BA)(A;;0x8;;;AU)(A;;0x20;;;WD)", L"S-1-5-18" );
    row_sid( L"admins-groups", L"(A;;0x2;;;BU)(A;;0x4;;;BA)(A;;0x8;;;AU)(A;;0x20;;;WD)", L"S-1-5-32-544" );
    /* by name */
    row_name( L"name-Everyone", L"(A;;FR;;;WD)(A;;FA;;;BA)", everyone );
    row_name( L"name-CURRENT_USER", acl, cu );
    row_name( L"name-unknown", L"(A;;FR;;;WD)", bogus );
    /* empty ACL, and an ACE of another type (audit in a DACL is not allowed; an object ACE is) */
    row_sid( L"empty-acl", L"", L"S-1-5-80-1-2-3-4-5" );
    row_sid( L"allow-object", L"(OA;;0x1;bf967aba-0de6-11d0-a285-00aa003049e2;;S-1-5-80-1-2-3-4-5)", L"S-1-5-80-1-2-3-4-5" );
    /* NULL ACL */
    ConvertStringSidToSidW( L"S-1-5-80-1-2-3-4-5", &sid );
    BuildTrusteeWithSidW( &t, sid );
    err = GetEffectiveRightsFromAclW( NULL, &t, &mask );
    wprintf( L"ROW null-acl | err=%lu mask=%#lx\n", err, mask );
    mask = 0xdeadbeef;
    err = GetEffectiveRightsFromAclW( NULL, NULL, &mask );
    wprintf( L"ROW null-trustee | err=%lu mask=%#lx\n", err, mask );
    LocalFree( sid );
    return 0;
}
