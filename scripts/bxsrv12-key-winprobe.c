/*
 * WineExplorer Desktop Environment - Windows probe for BXSRV-12 (docs/DPAPI_SECRETS.md, section 8): what CryptoAPI
 * gives for a stored key pair whose protecting key is out of reach, and for one that cannot be stored.
 * Build (reproducible: no PE time stamp):
 *   x86_64-w64-mingw32-gcc -O1 -Wall -Wl,--no-insert-timestamp -o keyprobe.exe bxsrv12-key-winprobe.c -ladvapi32
 *   -luserenv -lnetapi32 -lbcrypt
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
 * Limits: it runs only as the lab VM's user "lab", elevated, and never on a machine in use. It opens only key sets that
 * it made itself, by names of its own (WexKP...), and lists none; it reads no file of a key store. It prints return
 * values, whether a public key is the one it made and whether a signature fits, never key or signature bytes. The account it makes, WexKeyT, gets random
 * passwords that exist only in this process's memory: they go to CreateProcessWithLogonW and NetUserSetInfo, and into
 * no command line, environment, file or output. The account, its profile, the key sets and the folder go at the end.
 *
 *   keyprobe.exe run         everything; the result is C:\ProgramData\WexKeyProbe-result.txt
 *   keyprobe.exe step NAME   internal: one step as WexKeyT
 *
 * Questions:
 *  K1  is a key pair stored when it is made (the process ends without closing anything)?
 *  K2  after an administrator's reset of the password: the errors of CryptAcquireContext, CryptGetUserKey, CryptSignHash,
 *      a new key set of the same name, CryptGenKey and CryptImportKey over the closed pair, and into the set's other, empty
 *      place; what is stored then (the set is opened anew). A set of a new name is the control
 *  K3  the old password back: does an untouched key pair open again, and what is in the place that was written over?
 *  K4  a machine key set that the user may only read: the errors of CryptAcquireContext, CryptGetUserKey, CryptGenKey and
 *      CryptImportKey, and whether the stored key pair is still the same afterwards
 */

#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <sddl.h>
#include <userenv.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <lm.h>
#include <stdio.h>
#include <string.h>

#define DIR_W    L"C:\\ProgramData\\WexKeyProbe"
#define RESULT_W L"C:\\ProgramData\\WexKeyProbe-result.txt"
#define USER_W   L"WexKeyT"

static FILE *out;

static const struct { const char *name; DWORD type; DWORD keyx; } provs[] =
{
    { "rsa", PROV_RSA_AES, AT_KEYEXCHANGE },
    { "dss", PROV_DSS_DH, 0 },       /* its exchange keys are not kept in a key set */
};

static void say( const char *what, BOOL ok )
{
    DWORD err = ok ? 0 : GetLastError();
    fprintf( out, "%-44s %s", what, ok ? "ok" : "FAILED" );
    if (!ok) fprintf( out, " %lu (0x%08lx)", err, err );
    fprintf( out, "\n" );
    fflush( out );
}

static BOOL keep_handle;   /* K1: no handle of the key or the set is closed */

static const char *spec_name( DWORD spec ) { return spec == AT_SIGNATURE ? "sign" : "keyx"; }

/* the public key of SPEC in our own set is noted at the first look, and compared with the note later */
static void public_key( HCRYPTPROV prov, const char *set, DWORD spec, BOOL note )
{
    BYTE now[2048], then[2048];
    DWORD len = sizeof(now), got = 0;
    WCHAR path[MAX_PATH];
    char what[80];
    HCRYPTKEY key;
    HANDLE file;
    BOOL ok;

    sprintf( what, "%s get %s", set, spec_name( spec ) );
    ok = CryptGetUserKey( prov, spec, &key );
    say( what, ok );
    if (!ok) return;
    ok = CryptExportKey( key, 0, PUBLICKEYBLOB, 0, now, &len );
    if (!ok) say( "  export the public key", FALSE );
    if (!keep_handle) CryptDestroyKey( key );
    if (!ok) return;
    swprintf( path, MAX_PATH, DIR_W L"\\%hs-%hs.pub", set, spec_name( spec ) );
    file = CreateFileW( path, note ? GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ, NULL, note ? CREATE_ALWAYS : OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) { say( "  the note of the public key", FALSE ); return; }
    if (note) ok = WriteFile( file, now, len, &got, NULL );
    else
    {
        ok = ReadFile( file, then, sizeof(then), &got, NULL );
        if (ok) fprintf( out, "  it is %s\n", got == len && !memcmp( now, then, len ) ? "the first one" : "ANOTHER one" );
    }
    if (!ok) say( "  the note of the public key", FALSE );
    CloseHandle( file );
}

/* the private half in use: the public one may be readable while the pair is closed. Tried without a key handle too */
static void sign( HCRYPTPROV prov, const char *set, DWORD spec )
{
    static const BYTE text[] = "WexKeyProbe test data";
    DWORD len;
    BYTE sig[1024];
    HCRYPTHASH hash;
    HCRYPTKEY key;
    char what[80];
    BOOL ok;

    if (!CryptCreateHash( prov, CALG_SHA1, 0, 0, &hash )) { say( "  a hash to sign", FALSE ); return; }
    if (!CryptHashData( hash, text, sizeof(text), 0 )) say( "  hash the text", FALSE );
    else
    {
        len = sizeof(sig);
        sprintf( what, "%s sign with %s", set, spec_name( spec ) );
        ok = CryptSignHashA( hash, spec, NULL, 0, sig, &len );
        say( what, ok );
        if (ok && CryptGetUserKey( prov, spec, &key ))
        {
            say( "  the signature fits", CryptVerifySignatureA( hash, sig, len, key, NULL, 0 ));
            CryptDestroyKey( key );
        }
    }
    CryptDestroyHash( hash );
}

static void look( HCRYPTPROV prov, const char *set, DWORD spec, BOOL note )
{
    public_key( prov, set, spec, note );
    sign( prov, set, spec );
}

static BOOL open_set( HCRYPTPROV *prov, const char *set, DWORD type, DWORD flags )
{
    char what[80];
    BOOL ok;

    sprintf( what, "%s acquire%s%s", set, flags & CRYPT_NEWKEYSET ? " new" : "", flags & CRYPT_MACHINE_KEYSET ? " machine" : "" );
    ok = CryptAcquireContextA( prov, set, NULL, type, flags | CRYPT_SILENT );
    say( what, ok );
    return ok;
}

static void generate( HCRYPTPROV prov, const char *set, DWORD spec )
{
    char what[80];
    HCRYPTKEY key;
    BOOL ok;

    sprintf( what, "%s generate %s", set, spec_name( spec ) );
    ok = CryptGenKey( prov, spec, 1024u << 16, &key );
    say( what, ok );
    if (ok && !keep_handle) CryptDestroyKey( key );
}

/* a private key made for this in a context without a key set */
static void import( HCRYPTPROV prov, const char *set, DWORD type, DWORD spec )
{
    static BYTE blob[4096];
    DWORD len = sizeof(blob);
    HCRYPTPROV temp;
    HCRYPTKEY key;
    char what[80];
    BOOL ok;

    if (!CryptAcquireContextA( &temp, NULL, NULL, type, CRYPT_VERIFYCONTEXT | CRYPT_SILENT )) { say( "  a context for the import", FALSE ); return; }
    ok = CryptGenKey( temp, spec, (1024u << 16) | CRYPT_EXPORTABLE, &key );
    if (ok)
    {
        ok = CryptExportKey( key, 0, PRIVATEKEYBLOB, 0, blob, &len );
        if (!ok) say( "  export the key for the import", FALSE );
        CryptDestroyKey( key );
    }
    else say( "  a key for the import", FALSE );
    if (ok)
    {
        sprintf( what, "%s import %s", set, spec_name( spec ) );
        ok = CryptImportKey( prov, blob, len, 0, 0, &key );
        say( what, ok );
        if (ok) CryptDestroyKey( key );
    }
    SecureZeroMemory( blob, sizeof(blob) );
    CryptReleaseContext( temp, 0 );
}

/* ---- the steps, each a process of its own as WexKeyT ---- */

/* the sets of one provider: KEEP is never written over, GEN and IMP are, HALF has only a signature key, CRASH was made by
 * a process that ended without closing it */
static void set_name( char *buf, const char *what, int p ) { sprintf( buf, "WexKP-%s-%s", what, provs[p].name ); }

static void delete_set( const char *set, DWORD type )
{
    HCRYPTPROV prov;
    char what[80];

    sprintf( what, "%s delete", set );
    say( what, CryptAcquireContextA( &prov, set, NULL, type, CRYPT_DELETEKEYSET | CRYPT_SILENT ));
}

/* what is stored, not what a context has in memory */
static void look_again( const char *set, DWORD type, DWORD flags, DWORD spec )
{
    HCRYPTPROV prov;

    if (!open_set( &prov, set, type, flags )) return;
    look( prov, set, spec, FALSE );
    CryptReleaseContext( prov, 0 );
}

/* K2, one set */
static void after_reset( const char *kind, int p )
{
    DWORD type = provs[p].type, keyx = provs[p].keyx, spec = AT_SIGNATURE;
    BOOL half = !strcmp( kind, "half" );
    HCRYPTPROV prov;
    char set[64];

    set_name( set, kind, p );
    if (open_set( &prov, set, type, CRYPT_NEWKEYSET )) CryptReleaseContext( prov, 0 );
    if (!open_set( &prov, set, type, 0 ))
    {
        if (strcmp( kind, "imp" )) return;
        delete_set( set, type );   /* the way out that is left to a program */
        if (!open_set( &prov, set, type, CRYPT_NEWKEYSET )) return;
        generate( prov, set, spec );
        CryptReleaseContext( prov, 0 );
        look_again( set, type, 0, spec );
        return;
    }
    look( prov, set, AT_SIGNATURE, FALSE );
    if (keyx && !half) look( prov, set, keyx, FALSE );
    if (!strcmp( kind, "gen" )) generate( prov, set, spec );
    else if (!strcmp( kind, "imp" )) import( prov, set, type, spec );
    else if (half && keyx)
    {
        generate( prov, set, spec = keyx );
        public_key( prov, set, spec, TRUE );
    }
    CryptReleaseContext( prov, 0 );
    if (!strcmp( kind, "keep" )) return;
    look_again( set, type, 0, spec );
    if (spec != AT_SIGNATURE) look_again( set, type, 0, AT_SIGNATURE );
}

static int step( const char *name )
{
    static const char *sets[] = { "keep", "gen", "imp", "half" };
    WCHAR path[MAX_PATH];
    HCRYPTPROV prov;
    char set[64];
    int p, i;

    swprintf( path, MAX_PATH, DIR_W L"\\step-%hs.txt", name );
    if (!(out = _wfopen( path, L"w" ))) return 3;
    for (p = 0; p < ARRAYSIZE(provs); p++)
    {
        DWORD type = provs[p].type;

        if (!strcmp( name, "make" ))
        {
            for (i = 0; i < ARRAYSIZE(sets); i++)
            {
                set_name( set, sets[i], p );
                if (!open_set( &prov, set, type, CRYPT_NEWKEYSET )) continue;
                generate( prov, set, AT_SIGNATURE );
                public_key( prov, set, AT_SIGNATURE, TRUE );
                if (provs[p].keyx && strcmp( sets[i], "half" ))
                {
                    generate( prov, set, provs[p].keyx );
                    public_key( prov, set, provs[p].keyx, TRUE );
                }
                CryptReleaseContext( prov, 0 );
            }
        }
        else if (!strncmp( name, "crash", 5 ))   /* K1; one provider in each process */
        {
            if (p != name[5] - '0') continue;
            set_name( set, "crash", p );
            keep_handle = TRUE;
            if (open_set( &prov, set, type, CRYPT_NEWKEYSET ))
            {
                generate( prov, set, AT_SIGNATURE );
                public_key( prov, set, AT_SIGNATURE, TRUE );
            }
            fclose( out );
            TerminateProcess( GetCurrentProcess(), 0 );
        }
        else if (!strcmp( name, "look" ) || !strcmp( name, "back" ))   /* before the reset; K3 */
        {
            for (i = 0; i < ARRAYSIZE(sets); i++)
            {
                set_name( set, sets[i], p );
                if (!open_set( &prov, set, type, 0 )) continue;
                look( prov, set, AT_SIGNATURE, FALSE );
                /* half's exchange key is there only after the reset */
                if (provs[p].keyx && (strcmp( sets[i], "half" ) || !strcmp( name, "back" ))) look( prov, set, provs[p].keyx, FALSE );
                CryptReleaseContext( prov, 0 );
            }
            set_name( set, "crash", p );
            look_again( set, type, 0, AT_SIGNATURE );
        }
        else if (!strcmp( name, "reset" ))   /* K2 */
        {
            set_name( set, "new", p );   /* the control: can this logon store a key at all? */
            if (open_set( &prov, set, type, CRYPT_NEWKEYSET ))
            {
                generate( prov, set, AT_SIGNATURE );
                public_key( prov, set, AT_SIGNATURE, TRUE );
                CryptReleaseContext( prov, 0 );
                look_again( set, type, 0, AT_SIGNATURE );
            }
            for (i = 0; i < ARRAYSIZE(sets); i++) after_reset( sets[i], p );
        }
        else if (!strcmp( name, "machine" ))   /* K4: made by the administrator, this account may read */
        {
            static const char *ro[] = { "rogen", "roimp", "roempty" };

            for (i = 0; i < ARRAYSIZE(ro); i++)
            {
                set_name( set, ro[i], p );
                if (!open_set( &prov, set, type, CRYPT_MACHINE_KEYSET )) continue;
                look( prov, set, AT_SIGNATURE, FALSE );
                if (!strcmp( ro[i], "roimp" )) import( prov, set, type, AT_SIGNATURE );
                else generate( prov, set, AT_SIGNATURE );
                CryptReleaseContext( prov, 0 );
                look_again( set, type, CRYPT_MACHINE_KEYSET, AT_SIGNATURE );
            }
        }
        else if (!strcmp( name, "delete" ))
        {
            for (i = 0; i < ARRAYSIZE(sets); i++)
            {
                set_name( set, sets[i], p );
                delete_set( set, type );
            }
            set_name( set, "crash", p );
            delete_set( set, type );
            set_name( set, "new", p );
            delete_set( set, type );
        }
    }
    fprintf( out, "end\n" );
    fclose( out );
    return 0;
}

/* ---- the administrator's side ---- */

static BOOL random_password( WCHAR pw[33] )
{
    static const WCHAR chars[] = L"ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789+-_=!.%";   /* 64 */
    BYTE rnd[28];
    int i;

    if (BCryptGenRandom( NULL, rnd, sizeof(rnd), BCRYPT_USE_SYSTEM_PREFERRED_RNG )) return FALSE;
    for (i = 0; i < 28; i++) pw[i] = chars[rnd[i] % 64];
    memcpy( pw + 28, L"aA1!", 5 * sizeof(WCHAR) );   /* the complexity rule */
    SecureZeroMemory( rnd, sizeof(rnd) );
    return TRUE;
}

static void run_step( const char *name, const WCHAR *pw )
{
    STARTUPINFOW si = { sizeof(si) };
    WCHAR cmd[MAX_PATH], path[MAX_PATH];
    PROCESS_INFORMATION pi;
    char line[512];
    DWORD code = ~0u;
    FILE *in;

    fprintf( out, "\n== %s\n", name );
    fflush( out );
    swprintf( cmd, MAX_PATH, L"\"" DIR_W L"\\keyprobe.exe\" step %hs", name );
    if (!CreateProcessWithLogonW( USER_W, L".", pw, LOGON_WITH_PROFILE, NULL, cmd, CREATE_NO_WINDOW, NULL, DIR_W, &si, &pi ))
    {
        say( "start", FALSE );
        return;
    }
    if (WaitForSingleObject( pi.hProcess, 90000 ))
    {
        fprintf( out, "stopped after 90 s\n" );
        TerminateProcess( pi.hProcess, 99 );
        WaitForSingleObject( pi.hProcess, 5000 );
    }
    GetExitCodeProcess( pi.hProcess, &code );
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    swprintf( path, MAX_PATH, DIR_W L"\\step-%hs.txt", name );
    if ((in = _wfopen( path, L"r" )))
    {
        while (fgets( line, sizeof(line), in )) fputs( line, out );
        fclose( in );
    }
    fprintf( out, "exit %lu\n", code );
    fflush( out );
    Sleep( 3000 );   /* the logon and its profile go */
}

static BOOL set_password( const WCHAR *pw )
{
    USER_INFO_1003 info = { (WCHAR *)pw };
    NET_API_STATUS status = NetUserSetInfo( NULL, USER_W, 1003, (BYTE *)&info, NULL );

    fprintf( out, "\n== the administrator sets the password: %lu\n", (DWORD)status );
    return !status;
}

static BOOL add_to_users( PSID sid )
{
    BYTE users[SECURITY_MAX_SID_SIZE];
    DWORD len = sizeof(users), name_len = 256, dom_len = 256;
    WCHAR name[256], dom[256];
    LOCALGROUP_MEMBERS_INFO_0 member = { sid };
    SID_NAME_USE use;

    return CreateWellKnownSid( WinBuiltinUsersSid, NULL, users, &len ) &&
           LookupAccountSidW( NULL, users, name, &name_len, dom, &dom_len, &use ) &&
           !NetLocalGroupAddMembers( NULL, name, 0, (BYTE *)&member, 1 );
}

/* K4's sets: administrators and SYSTEM everything, WexKeyT only reads */
static void machine_sets( const char *sid, BOOL make )
{
    static const char *ro[] = { "rogen", "roimp", "roempty" };
    PSECURITY_DESCRIPTOR sd;
    HCRYPTPROV prov;
    char set[64], sddl[256];
    int p, i;

    fprintf( out, "\n== the administrator %s the machine key sets\n", make ? "makes" : "looks at" );
    sprintf( sddl, "D:P(A;;GA;;;BA)(A;;GA;;;SY)(A;;GR;;;%s)", sid );
    for (p = 0; p < ARRAYSIZE(provs); p++) for (i = 0; i < ARRAYSIZE(ro); i++)
    {
        set_name( set, ro[i], p );
        if (!open_set( &prov, set, provs[p].type, CRYPT_MACHINE_KEYSET | (make ? CRYPT_NEWKEYSET : 0) )) continue;
        if (make && strcmp( ro[i], "roempty" )) generate( prov, set, AT_SIGNATURE );
        if (!make) look( prov, set, AT_SIGNATURE, FALSE );
        else if (strcmp( ro[i], "roempty" )) public_key( prov, set, AT_SIGNATURE, TRUE );
        if (make && ConvertStringSecurityDescriptorToSecurityDescriptorA( sddl, SDDL_REVISION_1, &sd, NULL ))
        {
            say( "  its access list", CryptSetProvParam( prov, PP_KEYSET_SEC_DESCR, sd, DACL_SECURITY_INFORMATION ));
            LocalFree( sd );
        }
        CryptReleaseContext( prov, 0 );
        if (!make) CryptAcquireContextA( &prov, set, NULL, provs[p].type, CRYPT_DELETEKEYSET | CRYPT_MACHINE_KEYSET | CRYPT_SILENT );
    }
}

static void remove_folder(void)
{
    WIN32_FIND_DATAW fd;
    WCHAR path[MAX_PATH];
    HANDLE find = FindFirstFileW( DIR_W L"\\*", &fd );

    if (find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            swprintf( path, MAX_PATH, DIR_W L"\\%s", fd.cFileName );
            DeleteFileW( path );
        } while (FindNextFileW( find, &fd ));
        FindClose( find );
    }
    RemoveDirectoryW( DIR_W );
}

static int run(void)
{
    USER_INFO_1 info = { 0 };
    WCHAR user[UNLEN + 1], self[MAX_PATH], dom[256], first[33], second[33];
    DWORD len = UNLEN + 1, dom_len = 256;
    BYTE sid[SECURITY_MAX_SID_SIZE];
    DWORD sid_len = sizeof(sid);
    SID_NAME_USE use;
    char *sid_str = NULL;
    OSVERSIONINFOW ver = { sizeof(ver) };
    LONG (WINAPI *get_version)( OSVERSIONINFOW * ) = (void *)GetProcAddress( GetModuleHandleW( L"ntdll" ), "RtlGetVersion" );
    NET_API_STATUS status;

    if (!GetUserNameW( user, &len ) || wcsicmp( user, L"lab" )) { printf( "only in the lab VM, as its user\n" ); return 2; }
    if (GetFileAttributesW( DIR_W ) != INVALID_FILE_ATTRIBUTES) { printf( "the folder exists\n" ); return 2; }
    if (!(out = _wfopen( RESULT_W, L"w" ))) return 3;
    get_version( &ver );
    fprintf( out, "Windows %lu.%lu.%lu\n", ver.dwMajorVersion, ver.dwMinorVersion, ver.dwBuildNumber );
    /* ProgramData's own rules: users may read here and add files, and change only their own */
    if (!CreateDirectoryW( DIR_W, NULL ) || !GetModuleFileNameW( NULL, self, MAX_PATH ) || !CopyFileW( self, DIR_W L"\\keyprobe.exe", TRUE ) ||
        !random_password( first ) || !random_password( second )) { say( "setup", FALSE ); return 3; }

    info.usri1_name = (WCHAR *)USER_W;
    info.usri1_password = first;
    info.usri1_priv = USER_PRIV_USER;
    info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    status = NetUserAdd( NULL, 1, (BYTE *)&info, NULL );
    fprintf( out, "make the account: %lu\n", (DWORD)status );
    if (!status)   /* an account of that name that was there before is not ours */
    {
        if (LookupAccountNameW( NULL, USER_W, sid, &sid_len, dom, &dom_len, &use ) && ConvertSidToStringSidA( sid, &sid_str ) && add_to_users( sid ))
        {
            run_step( "make", first );
            run_step( "crash0", first );
            run_step( "crash1", first );
            run_step( "look", first );
            machine_sets( sid_str, TRUE );
            run_step( "machine", first );
            machine_sets( sid_str, FALSE );
            if (set_password( second ))
            {
                run_step( "reset", second );
                if (set_password( first )) run_step( "back", first );
            }
            run_step( "delete", first );
        }
        else say( "the account's SID or group", FALSE );
        fprintf( out, "\n== clean up\n" );
        if (sid_str) say( "delete the profile", DeleteProfileA( sid_str, NULL, NULL ));
        fprintf( out, "delete the account: %lu\n", (DWORD)NetUserDel( NULL, USER_W ));
        LocalFree( sid_str );
    }
    SecureZeroMemory( first, sizeof(first) );
    SecureZeroMemory( second, sizeof(second) );
    remove_folder();
    fprintf( out, "all done\n" );
    fclose( out );
    return 0;
}

int main( int argc, char **argv )
{
    if (argc == 2 && !strcmp( argv[1], "run" )) return run();
    if (argc == 3 && !strcmp( argv[1], "step" )) return step( argv[2] );
    printf( "keyprobe.exe run (docs/DPAPI_SECRETS.md, section 8)\n" );
    return 2;
}
