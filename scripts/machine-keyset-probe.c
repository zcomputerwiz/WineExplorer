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
 *   link     tries to create a registry link named NAME below Crypto\RSA2 or DSS2 ("32": the 32-bit view; "keep": a
 *            lasting one), BXSRV-17 M1
 *   haslink  opens that link itself (N1: none is left after session 0 starts)
 *   reg      opens the key set's registry key directly, one narrow right at a time, by absolute path, relative to the
 *            key sets' key and with REG_OPTION_BACKUP_RESTORE, and looks for its name in the list of the key sets
 *            ("32": the 32-bit view; "destroy": also tries to delete and rename it)
 *   share    the key set's owner grants KEY_QUERY_VALUE on its key to the SID given after the name ("deny": denies
 *            that SID KEY_QUERY_VALUE instead; "32": the 32-bit view)
 *   dirlink  replaces the (empty) key sets' key itself with a lasting registry link to HKLM\Software\NAME ("32": the
 *            32-bit view; N1's ancestor case: session 0 removes it when it starts)
 * One line per step: "<mode> <type> <name> <step>=<error in hex, 0 for success>[ detail]". It makes and deletes only
 * key sets with the names it is given.
 */
#include <windows.h>
#include <wincrypt.h>
#include <sddl.h>
#include <aclapi.h>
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
        snprintf( path, sizeof(path), "Software\\Wine\\Crypto\\%s\\%s", strcmp( type, "dss" ) ? "RSA2" : "DSS2", name );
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
    else if (!strcmp( mode, "reg" ) || !strcmp( mode, "share" ) || !strcmp( mode, "dirlink" ))
    {
        static const struct { const char *step; REGSAM access; } rights[] =
        {
            { "query", KEY_QUERY_VALUE }, { "set", KEY_SET_VALUE }, { "subkey", KEY_CREATE_SUB_KEY },
            { "delete", DELETE }, { "dac", WRITE_DAC }, { "owner", WRITE_OWNER }, { "readsd", READ_CONTROL },
        };
        char dir[MAX_PATH], path[2 * MAX_PATH], sub[MAX_PATH + 1];
        WCHAR wide[2 * MAX_PATH];
        HKEY hdir, hkey;
        REGSAM view = 0;
        BOOL destroy = FALSE, deny = FALSE;
        DWORD i, len;
        LONG err;
        int a;

        for (a = 4; a < argc; a++)
        {
            if (!strcmp( argv[a], "32" )) view = KEY_WOW64_32KEY;
            if (!strcmp( argv[a], "destroy" )) destroy = TRUE;
            if (!strcmp( argv[a], "deny" )) deny = TRUE;
        }
        snprintf( dir, sizeof(dir), "Software\\Wine\\Crypto\\%s", strcmp( type, "dss" ) ? "RSA2" : "DSS2" );
        snprintf( path, sizeof(path), "%s\\%s", dir, name );

        if (!strcmp( mode, "dirlink" ))
        {
            err = RegDeleteKeyExA( HKEY_LOCAL_MACHINE, dir, view, 0 );
            printf( "%s %s %s delete=%lx\n", mode, type, name, (unsigned long)err );
            err = RegCreateKeyExA( HKEY_LOCAL_MACHINE, dir, 0, NULL, REG_OPTION_CREATE_LINK | REG_OPTION_NON_VOLATILE,
                                   KEY_ALL_ACCESS | KEY_CREATE_LINK | view, NULL, &hkey, NULL );
            printf( "%s %s %s create=%lx\n", mode, type, name, (unsigned long)err );
            if (err) return 1;
            lstrcpyW( wide, L"\\Registry\\Machine\\Software\\" );
            len = lstrlenW( wide );
            MultiByteToWideChar( CP_ACP, 0, name, -1, wide + len, ARRAYSIZE(wide) - len );
            err = RegSetValueExW( hkey, L"SymbolicLinkValue", 0, REG_LINK, (const BYTE *)wide,
                                  lstrlenW( wide ) * sizeof(WCHAR) );
            printf( "%s %s %s target=%lx\n", mode, type, name, (unsigned long)err );
            RegCloseKey( hkey );
            return err ? 1 : 0;
        }

        if (!strcmp( mode, "share" ))
        {
            PSECURITY_DESCRIPTOR sd = NULL;
            PACL dacl = NULL, new_dacl = NULL;
            PSID sid = NULL;
            EXPLICIT_ACCESSA ea;

            if (argc < 5 || !ConvertStringSidToSidA( argv[4], &sid )) return 2;
            err = RegOpenKeyExA( HKEY_LOCAL_MACHINE, path, 0, READ_CONTROL | WRITE_DAC | view, &hkey );
            if (!err)
            {
                err = GetSecurityInfo( hkey, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &sd );
                if (!err)
                {
                    memset( &ea, 0, sizeof(ea) );
                    ea.grfAccessPermissions = KEY_QUERY_VALUE;
                    ea.grfAccessMode = deny ? DENY_ACCESS : GRANT_ACCESS;
                    ea.grfInheritance = NO_INHERITANCE;
                    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
                    ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
                    ea.Trustee.ptstrName = (LPSTR)sid;
                    err = SetEntriesInAclA( 1, &ea, dacl, &new_dacl );
                }
                if (!err) err = SetSecurityInfo( hkey, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, NULL, NULL, new_dacl, NULL );
                RegCloseKey( hkey );
            }
            printf( "%s %s %s share=%lx\n", mode, type, name, (unsigned long)err );
            LocalFree( new_dacl );
            LocalFree( sd );
            LocalFree( sid );
            return err ? 1 : 0;
        }

        for (i = 0; i < sizeof(rights) / sizeof(rights[0]); i++)
        {
            err = RegOpenKeyExA( HKEY_LOCAL_MACHINE, path, 0, rights[i].access | view, &hkey );
            printf( "%s %s %s %s=%lx\n", mode, type, name, rights[i].step, (unsigned long)err );
            if (!err) RegCloseKey( hkey );
        }
        /* (the key exists: this opens it) */
        err = RegCreateKeyExA( HKEY_LOCAL_MACHINE, path, 0, NULL, REG_OPTION_BACKUP_RESTORE, KEY_QUERY_VALUE | view,
                               NULL, &hkey, NULL );
        printf( "%s %s %s backup=%lx\n", mode, type, name, (unsigned long)err );
        if (!err) RegCloseKey( hkey );

        /* the key sets' key's descriptor, for the record (the caller may not read it) */
        err = RegOpenKeyExA( HKEY_LOCAL_MACHINE, dir, 0, READ_CONTROL | view, &hdir );
        if (!err)
        {
            static const SECURITY_INFORMATION info = OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
            BYTE sd[4096];
            DWORD size = sizeof(sd);
            char *sddl = NULL;

            err = RegGetKeySecurity( hdir, info, sd, &size );
            if (!err && !ConvertSecurityDescriptorToStringSecurityDescriptorA( sd, SDDL_REVISION_1, info, &sddl, NULL ))
                err = GetLastError();
            printf( "%s %s %s dirsd=%lx %s\n", mode, type, name, (unsigned long)err, sddl ? sddl : "" );
            LocalFree( sddl );
            RegCloseKey( hdir );
        }
        else printf( "%s %s %s dirsd=%lx\n", mode, type, name, (unsigned long)err );
        err = RegOpenKeyExA( HKEY_LOCAL_MACHINE, dir, 0, KEY_ENUMERATE_SUB_KEYS | view, &hdir );
        printf( "%s %s %s list=%lx\n", mode, type, name, (unsigned long)err );
        if (err) return 0;
        err = RegOpenKeyExA( hdir, name, 0, KEY_QUERY_VALUE | view, &hkey );
        printf( "%s %s %s relative=%lx\n", mode, type, name, (unsigned long)err );
        if (!err) RegCloseKey( hkey );
        for (i = 0, a = 0; ; i++)
        {
            len = sizeof(sub);
            if (RegEnumKeyExA( hdir, i, sub, &len, NULL, NULL, NULL, NULL )) break;
            if (!_stricmp( sub, name )) a = 1;
        }
        printf( "%s %s %s listed=%s\n", mode, type, name, a ? "yes" : "no" );
        if (destroy)
        {
            LSTATUS (WINAPI *rename_key)( HKEY, LPCWSTR, LPCWSTR ) =
                (void *)GetProcAddress( GetModuleHandleA( "advapi32.dll" ), "RegRenameKey" );

            err = RegDeleteKeyExA( hdir, name, view, 0 );
            printf( "%s %s %s remove=%lx\n", mode, type, name, (unsigned long)err );
            MultiByteToWideChar( CP_ACP, 0, name, -1, wide, ARRAYSIZE(wide) );
            err = rename_key ? rename_key( hdir, wide, L"WexMkRenamed" ) : ERROR_PROC_NOT_FOUND;
            printf( "%s %s %s rename=%lx\n", mode, type, name, (unsigned long)err );
        }
        RegCloseKey( hdir );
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
