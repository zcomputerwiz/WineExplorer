/*
 * Who may use a machine key set (CRYPT_MACHINE_KEYSET), on Windows and here: F2 of BXSRV-10's review.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 *
 * Usage: probe MODE rsa|dss NAME [user]     "user": the user's own key set instead of the machine's
 *   create   a new key set with a signature key; prints its descriptor
 *   open     opens it, reads its descriptor, gets and exports the key
 *   enum     lists the names of the key sets that start with NAME (Windows; Wine lists no machine key sets)
 *   delete   deletes it
 *   link     tries to create a registry link named NAME below Crypto\RSA or DSS ("32": the 32-bit view; "keep": a
 *            lasting one), BXSRV-17 M1
 *   haslink  opens that link itself (N1: none is left after session 0 starts)
 * One line per step: "<mode> <type> <name> <step>=<error in hex, 0 for success>[ detail]". It makes and deletes only
 * key sets with the names it is given.
 */
#include <windows.h>
#include <wincrypt.h>
#include <sddl.h>
#include <stdio.h>
#include <string.h>

static const char *mode, *type, *name;

static void report( const char *step, BOOL ok, const char *detail )
{
    DWORD err = ok ? 0 : GetLastError();
    printf( "%s %s %s %s=%lx%s%s\n", mode, type, name, step, (unsigned long)err, detail ? " " : "", detail ? detail : "" );
}

static void show_descriptor( HCRYPTPROV prov )
{
    static const SECURITY_INFORMATION info = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    BYTE sd[4096];
    DWORD size = sizeof(sd);
    char *sddl = NULL;
    BOOL ok = CryptGetProvParam( prov, PP_KEYSET_SEC_DESCR, sd, &size, info );

    if (ok) ok = ConvertSecurityDescriptorToStringSecurityDescriptorA( sd, SDDL_REVISION_1, info, &sddl, NULL );
    report( "descriptor", ok, sddl );
    LocalFree( sddl );
}

int main( int argc, char **argv )
{
    const char *provider;
    DWORD prov_type, flags, size, enum_flags = CRYPT_FIRST;
    HCRYPTPROV prov = 0;
    HCRYPTKEY key = 0;
    BYTE blob[8192];
    char container[MAX_PATH + 1];
    int found = 0;
    BOOL ok;

    if (argc < 4) return 2;
    mode = argv[1];
    type = argv[2];
    name = argv[3];
    provider = strcmp( type, "dss" ) ? MS_ENHANCED_PROV_A : MS_ENH_DSS_DH_PROV_A;
    prov_type = strcmp( type, "dss" ) ? PROV_RSA_FULL : PROV_DSS_DH;
    /* (Wine's dssenh refuses CRYPT_SILENT; Windows was measured with it for both) */
    flags = (strcmp( type, "dss" ) ? CRYPT_SILENT : 0) | (argc > 4 && !strcmp( argv[4], "user" ) ? 0 : CRYPT_MACHINE_KEYSET);

    if (!strcmp( mode, "create" ))
    {
        ok = CryptAcquireContextA( &prov, name, provider, prov_type, flags | CRYPT_NEWKEYSET );
        report( "acquire", ok, NULL );
        if (!ok) return 1;
        ok = CryptGenKey( prov, AT_SIGNATURE, (1024 << 16) | CRYPT_EXPORTABLE, &key );
        report( "generate", ok, NULL );
        show_descriptor( prov );
    }
    else if (!strcmp( mode, "open" ))
    {
        ok = CryptAcquireContextA( &prov, name, provider, prov_type, flags );
        report( "acquire", ok, NULL );
        if (!ok) return 1;
        show_descriptor( prov );
        ok = CryptGetUserKey( prov, AT_SIGNATURE, &key );
        report( "getkey", ok, NULL );
        size = sizeof(blob);
        if (ok) report( "export", CryptExportKey( key, 0, PRIVATEKEYBLOB, 0, blob, &size ), NULL );
        SecureZeroMemory( blob, sizeof(blob) );
    }
    else if (!strcmp( mode, "enum" ))
    {
        ok = CryptAcquireContextA( &prov, NULL, provider, prov_type, flags | CRYPT_VERIFYCONTEXT );
        report( "acquire", ok, NULL );
        if (!ok) return 1;
        for (;;)
        {
            size = sizeof(container);
            ok = CryptGetProvParam( prov, PP_ENUMCONTAINERS, (BYTE *)container, &size, enum_flags );
            if (!ok) break;
            enum_flags = 0;
            if (strncmp( container, name, strlen( name ))) continue;
            found++;
            report( "name", TRUE, container );
        }
        report( "end", FALSE, found ? "some" : "none" );
    }
    else if (!strcmp( mode, "link" ) || !strcmp( mode, "haslink" ))
    {
        /* NAME below the key sets' key of the type (a path: "set\\sub" for below a set); options: "32", the 32-bit
         * view; "keep", a link kept (not volatile, not deleted). link: reports the creation of a registry link there,
         * deleted again unless kept; haslink: reports the open of that link itself (2: there is none) */
        char path[MAX_PATH + 64];
        HKEY hkey;
        LONG err;
        REGSAM view = 0;
        BOOL keep = FALSE;
        int i;

        for (i = 4; i < argc; i++)
        {
            if (!strcmp( argv[i], "32" )) view = KEY_WOW64_32KEY;
            if (!strcmp( argv[i], "keep" )) keep = TRUE;
        }
        snprintf( path, sizeof(path), "Software\\Wine\\Crypto\\%s\\%s", strcmp( type, "dss" ) ? "RSA" : "DSS", name );
        if (!strcmp( mode, "haslink" ))
        {
            err = RegOpenKeyExA( HKEY_LOCAL_MACHINE, path, REG_OPTION_OPEN_LINK, KEY_READ | view, &hkey );
            printf( "%s %s %s open=%lx\n", mode, type, name, (unsigned long)err );
            if (!err) RegCloseKey( hkey );
            return 0;
        }
        err = RegCreateKeyExA( HKEY_LOCAL_MACHINE, path, 0, NULL,
                               REG_OPTION_CREATE_LINK | (keep ? REG_OPTION_NON_VOLATILE : REG_OPTION_VOLATILE),
                               KEY_ALL_ACCESS | KEY_CREATE_LINK | view, NULL, &hkey, NULL );
        printf( "%s %s %s create=%lx\n", mode, type, name, (unsigned long)err );
        if (!err)
        {
            if (!keep) RegDeleteKeyExA( hkey, "", view, 0 );
            RegCloseKey( hkey );
        }
        return 0;
    }
    else if (!strcmp( mode, "delete" ))
    {
        report( "delete", CryptAcquireContextA( &prov, name, provider, prov_type, flags | CRYPT_DELETEKEYSET ), NULL );
        return 0;
    }
    else return 2;
    if (key) CryptDestroyKey( key );
    CryptReleaseContext( prov, 0 );
    return 0;
}
