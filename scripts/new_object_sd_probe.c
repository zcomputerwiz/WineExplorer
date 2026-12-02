/*
 * B177 probe: what Windows checks in the descriptor of a new object at its creation. Run as a standard user (on
 * Windows, a non-elevated one): an owner the token may not assign (1307), an integrity label above the token's
 * (1299) and an audit ACE without SeSecurityPrivilege (1314) are refused for an event, a registry key and a named
 * pipe; the user as owner and a Low label are accepted; opening an existing key with such a descriptor works (the
 * descriptor is for a new object only). Leaves nothing behind (the test key is deleted).
 *
 * Usage: new_object_sd_probe
 * Output: one line per case, "name=OK" or "name=error N".
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 */

#include <windows.h>
#include <sddl.h>
#include <stdio.h>
#include <string.h>

#define TEST_KEY "Software\\WexB177Probe"

static char user_sid[256];

static PSECURITY_DESCRIPTOR make_sd( const char *sddl )
{
    PSECURITY_DESCRIPTOR sd = NULL;
    char buf[512];

    snprintf( buf, sizeof(buf), sddl, user_sid );
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA( buf, SDDL_REVISION_1, &sd, NULL ))
        printf( "note: %s does not convert (%lu)\n", buf, GetLastError() );
    return sd;
}

static void report( const char *name, DWORD err )
{
    if (err) printf( "%s=error %lu\n", name, err );
    else printf( "%s=OK\n", name );
}

static void try_event( const char *name, const char *sddl )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), make_sd( sddl ), FALSE };
    HANDLE h;

    SetLastError( 0 );
    h = CreateEventA( &sa, TRUE, FALSE, NULL );
    report( name, h ? 0 : GetLastError() );
    if (h) CloseHandle( h );
    LocalFree( sa.lpSecurityDescriptor );
}

static void try_key( const char *name, const char *sddl, BOOL existing )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), make_sd( sddl ), FALSE };
    DWORD disp = 0;
    LSTATUS ret;
    HKEY key;

    if (existing)
    {
        if (!RegCreateKeyExA( HKEY_CURRENT_USER, TEST_KEY "\\Existing", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL ))
            RegCloseKey( key );
        ret = RegCreateKeyExA( HKEY_CURRENT_USER, TEST_KEY "\\Existing", 0, NULL, 0, KEY_READ, &sa, &key, &disp );
    }
    else ret = RegCreateKeyExA( HKEY_CURRENT_USER, TEST_KEY "\\New", 0, NULL, 0, KEY_READ, &sa, &key, &disp );
    report( name, ret );
    if (!ret) RegCloseKey( key );
    RegDeleteKeyA( HKEY_CURRENT_USER, TEST_KEY "\\New" );
    LocalFree( sa.lpSecurityDescriptor );
}

static void try_pipe( const char *name, const char *sddl )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), make_sd( sddl ), FALSE };
    char path[MAX_PATH];
    HANDLE h;

    snprintf( path, sizeof(path), "\\\\.\\pipe\\WexB177Probe%lu", GetCurrentProcessId() );
    h = CreateNamedPipeA( path, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE, 1, 64, 64, 0, &sa );
    report( name, h != INVALID_HANDLE_VALUE ? 0 : GetLastError() );
    if (h != INVALID_HANDLE_VALUE) CloseHandle( h );
    LocalFree( sa.lpSecurityDescriptor );
}

int main( void )
{
    HANDLE token;
    char buf[512];
    TOKEN_USER *tu = (TOKEN_USER *)buf;
    DWORD len;
    char *str;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ) ||
        !GetTokenInformation( token, TokenUser, buf, sizeof(buf), &len ) ||
        !ConvertSidToStringSidA( tu->User.Sid, &str ))
    {
        printf( "no user SID (%lu)\n", GetLastError() );
        return 2;
    }
    strncpy( user_sid, str, sizeof(user_sid) - 1 );
    LocalFree( str );
    CloseHandle( token );

    try_event( "event_owner_self", "O:%sD:(A;;GA;;;WD)" );
    try_event( "event_owner_system", "O:SYD:(A;;GA;;;WD)" );
    try_event( "event_label_low", "D:(A;;GA;;;WD)S:(ML;;NW;;;LW)" );
    try_event( "event_label_high", "D:(A;;GA;;;WD)S:(ML;;NW;;;HI)" );
    try_event( "event_label_system", "D:(A;;GA;;;WD)S:(ML;;NW;;;SI)" );
    try_event( "event_audit", "D:(A;;GA;;;WD)S:(AU;SA;GA;;;WD)" );
    try_key( "key_owner_system", "O:SYD:(A;;GA;;;WD)", FALSE );
    try_key( "key_label_high", "D:(A;;GA;;;WD)S:(ML;;NW;;;HI)", FALSE );
    try_key( "key_existing_owner_system", "O:SYD:(A;;GA;;;WD)", TRUE );
    try_pipe( "pipe_owner_system", "O:SYD:(A;;GA;;;WD)" );
    RegDeleteKeyA( HKEY_CURRENT_USER, TEST_KEY "\\Existing" );
    RegDeleteKeyA( HKEY_CURRENT_USER, TEST_KEY );
    return 0;
}
