/*
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2 of the License, or (at your option) any later version.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What WinVerifyTrust says about a file whose signature is in a catalog (KNOWN_BUGS B70), and what CryptCATEnumerateAttr
 * lists for the members of a catalog (B74). The catalogs are made here: a CTL signed with a key that lives only in this
 * process and a certificate nobody trusts, so "good" is CERT_E_UNTRUSTEDROOT (800b0109) and, with the hash-only flag, 0.
 * It changes no setting: it writes four files into a folder of its own in the temporary folder and deletes them.
 *
 * x86_64-w64-mingw32-gcc -O2 -Wall -o cattrust64.exe cattrust.c -lwintrust -lcrypt32 -ladvapi32
 * i686-w64-mingw32-gcc   -O2 -Wall -o cattrust32.exe cattrust.c -lwintrust -lcrypt32 -ladvapi32
 */
#define _WIN32_WINNT 0x0602
#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <mscat.h>
#include <stdio.h>

#define ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)
#define MEMBERS 8

struct catalog_info /* WINTRUST_CATALOG_INFO as it is since Windows 8 */
{
    DWORD size, version;
    const WCHAR *catalog, *tag, *path;
    HANDLE file;
    BYTE *hash;
    DWORD hash_len;
    PCCTL_CONTEXT ctl;
    HCATADMIN admin;
};

struct blob { BYTE data[8192]; DWORD len; };

static HCRYPTPROV prov;
static PCCERT_CONTEXT cert;
static WCHAR dir[MAX_PATH];

static void add( struct blob *b, const void *data, DWORD len )
{
    if (b->len + len > sizeof(b->data)) { printf( "blob is full\n" ); exit( 1 ); }
    memcpy( b->data + b->len, data, len );
    b->len += len;
}

/* one DER element */
static void put( struct blob *b, BYTE tag, const void *data, DWORD len )
{
    BYTE head[4] = { tag };
    DWORD n;

    if (len < 0x80) { head[1] = len; n = 2; }
    else if (len < 0x100) { head[1] = 0x81; head[2] = len; n = 3; }
    else { head[1] = 0x82; head[2] = len >> 8; head[3] = len; n = 4; }
    add( b, head, n );
    add( b, data, len );
}

static void put_oid( struct blob *b, const char *oid )
{
    BYTE out[64], *p = out;
    unsigned int first, second, v;
    int n;

    sscanf( oid, "%u.%u%n", &first, &second, &n );
    *p++ = first * 40 + second;
    for (oid += n; *oid; oid += n)
    {
        int shift;
        sscanf( oid, ".%u%n", &v, &n );
        for (shift = 28; shift; shift -= 7) if (v >> shift) *p++ = 0x80 | ((v >> shift) & 0x7f);
        *p++ = v & 0x7f;
    }
    put( b, 6, out, p - out );
}

static void put_algorithm( struct blob *b, const char *oid )
{
    struct blob s = { .len = 0 };
    put_oid( &s, oid );
    put( &s, 5, NULL, 0 );
    put( b, 0x30, s.data, s.len );
}

static void put_bmp( struct blob *b, BYTE tag, const WCHAR *str )
{
    BYTE out[512];
    DWORD i;
    for (i = 0; str[i]; i++) { out[2 * i] = str[i] >> 8; out[2 * i + 1] = str[i]; }
    put( b, tag, out, 2 * i );
}

/* one attribute with one value, or with the same value twice */
static void put_attribute( struct blob *b, const char *oid, const struct blob *value, int values )
{
    struct blob s = { .len = 0 }, set = { .len = 0 };
    while (values--) add( &set, value->data, value->len );
    put_oid( &s, oid );
    put( &s, 0x31, set.data, set.len );
    put( b, 0x30, s.data, s.len );
}

static void name_value( struct blob *b, const WCHAR *name, const WCHAR *value )
{
    static const BYTE flags[] = { 0x10, 0x01, 0x00, 0x01 };
    struct blob s = { .len = 0 };
    put_bmp( &s, 0x1e, name );
    put( &s, 2, flags, sizeof(flags) );
    put( &s, 4, value, (lstrlenW( value ) + 1) * sizeof(WCHAR) );
    put( b, 0x30, s.data, s.len );
}

static void hex( WCHAR *out, const BYTE *data, DWORD len )
{
    static const WCHAR digits[] = L"0123456789ABCDEF";
    DWORD i;
    for (i = 0; i < len; i++) { out[2 * i] = digits[data[i] >> 4]; out[2 * i + 1] = digits[data[i] & 15]; }
    out[2 * i] = 0;
}

struct member
{
    const WCHAR *tag;           /* version 1 only */
    BYTE hash[32];
    DWORD len;
    BOOL pe, no_data;
    int attributes;             /* 1: two before the digest and one behind it, 2: one with two values, 4: one of a type of its own */
};

static void put_member( struct blob *b, const struct member *m, BOOL v2 )
{
    static const WCHAR pe_guid[] = L"{C689AAB8-8E78-11D0-8C47-00C04FC295EE}", flat_guid[] = L"{DE351A42-8E59-11D0-8C47-00C04FC295EE}";
    static const BYTE version[] = { 2, 0 }, pe_flags[] = { 0x03, 0x01, 0x00, 0xa0, 0x04, 0xa2, 0x02, 0x80, 0x00 };
    struct blob entry = { .len = 0 }, attrs = { .len = 0 }, value, s, t;

    if (v2) put( &entry, 4, m->hash, m->len );
    else put( &entry, 4, m->tag, (lstrlenW( m->tag ) + 1) * sizeof(WCHAR) );

    if (m->attributes & 1)
    {
        value.len = 0; name_value( &value, L"first", L"one" );
        put_attribute( &attrs, "1.3.6.1.4.1.311.12.2.1", &value, 1 );
        value.len = 0; name_value( &value, L"second", L"two" );
        put_attribute( &attrs, "1.3.6.1.4.1.311.12.2.1", &value, 1 );
    }
    if (!m->no_data)
    {
        /* SpcIndirectDataContent: what it is, and the digest */
        value.len = s.len = t.len = 0;
        put_oid( &t, m->pe ? "1.3.6.1.4.1.311.2.1.15" : "1.3.6.1.4.1.311.2.1.25" );
        if (m->pe) put( &t, 0x30, pe_flags, sizeof(pe_flags) );
        else
        {
            struct blob name = { .len = 0 };
            put_bmp( &name, 0x80, L"<<<Obsolete>>>" );
            put( &t, 0xa2, name.data, name.len );
        }
        put( &s, 0x30, t.data, t.len );
        t.len = 0;
        put_algorithm( &t, m->len == 32 ? szOID_NIST_sha256 : szOID_OIWSEC_sha1 );
        put( &t, 4, m->hash, m->len );
        put( &s, 0x30, t.data, t.len );
        put( &value, 0x30, s.data, s.len );
        put_attribute( &attrs, "1.3.6.1.4.1.311.2.1.4", &value, 1 );
    }
    value.len = 0;
    if (v2)
    {
        put( &value, m->pe ? 0x80 : 0x82, NULL, 0 );
        put_attribute( &attrs, "1.3.6.1.4.1.311.12.2.3", &value, 1 );
    }
    else
    {
        s.len = 0;
        put_bmp( &s, 0x1e, m->pe ? pe_guid : flat_guid );
        put( &s, 2, version, sizeof(version) );
        put( &value, 0x30, s.data, s.len );
        put_attribute( &attrs, "1.3.6.1.4.1.311.12.2.2", &value, 1 );
    }
    if (m->attributes & 1)
    {
        value.len = 0; name_value( &value, L"third", L"three" );
        put_attribute( &attrs, "1.3.6.1.4.1.311.12.2.1", &value, 1 );
    }
    if (m->attributes & 2)
    {
        value.len = 0; name_value( &value, L"twice", L"four" );
        put_attribute( &attrs, "1.3.6.1.4.1.311.12.2.1", &value, 2 );
    }
    if (m->attributes & 4)
    {
        value.len = 0; put( &value, 4, "x", 1 );
        put_attribute( &attrs, "1.2.3.4.5", &value, 1 );
    }
    put( &entry, 0x31, attrs.data, attrs.len );
    put( b, 0x30, entry.data, entry.len );
}

static void write_file( const WCHAR *path, const void *data, DWORD len )
{
    HANDLE file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    DWORD written;
    if (file == INVALID_HANDLE_VALUE || !WriteFile( file, data, len, &written, NULL )) { printf( "no file %lu\n", GetLastError() ); exit( 1 ); }
    CloseHandle( file );
}

static void make_catalog( const WCHAR *path, const struct member *members, DWORD count, BOOL v2 )
{
    struct blob ctl = { .len = 0 }, s = { .len = 0 }, list = { .len = 0 };
    CMSG_SIGNER_ENCODE_INFO signer = { sizeof(signer) };
    CMSG_SIGNED_ENCODE_INFO info = { sizeof(info) };
    CERT_BLOB cert_blob = { cert->cbCertEncoded, cert->pbCertEncoded };
    HCRYPTMSG msg;
    BYTE *out;
    DWORD i, size = 0;

    put_oid( &s, "1.3.6.1.4.1.311.12.1.1" );
    put( &ctl, 0x30, s.data, s.len );
    put( &ctl, 4, "0123456789abcdef", 16 );
    put( &ctl, 0x17, "261226120000Z", 13 );
    put_algorithm( &ctl, v2 ? "1.3.6.1.4.1.311.12.1.3" : "1.3.6.1.4.1.311.12.1.2" );
    for (i = 0; i < count; i++) put_member( &list, &members[i], v2 );
    put( &ctl, 0x30, list.data, list.len );
    s.len = 0;
    put( &s, 0x30, ctl.data, ctl.len );

    signer.pCertInfo = cert->pCertInfo;
    signer.hCryptProv = prov;
    signer.dwKeySpec = AT_SIGNATURE;
    signer.HashAlgorithm.pszObjId = szOID_OIWSEC_sha1;
    info.cSigners = 1;
    info.rgSigners = &signer;
    info.cCertEncoded = 1;
    info.rgCertEncoded = &cert_blob;
    if (!(msg = CryptMsgOpenToEncode( ENCODING, 0, CMSG_SIGNED, &info, szOID_CTL, NULL )) ||
        !CryptMsgUpdate( msg, s.data, s.len, TRUE ) || !CryptMsgGetParam( msg, CMSG_CONTENT_PARAM, 0, NULL, &size ))
    {
        printf( "cannot sign the catalog, error %#lx\n", GetLastError() );
        exit( 1 );
    }
    out = malloc( size );
    CryptMsgGetParam( msg, CMSG_CONTENT_PARAM, 0, out, &size );
    CryptMsgClose( msg );
    write_file( path, out, size );
    free( out );
}

static HCATADMIN open_admin( const WCHAR *alg )
{
    BOOL (WINAPI *acquire)( HCATADMIN *, const GUID *, const WCHAR *, const void *, DWORD ) =
        (void *)GetProcAddress( GetModuleHandleA( "wintrust.dll" ), "CryptCATAdminAcquireContext2" );
    HCATADMIN admin = NULL;
    if (!acquire || !acquire( &admin, NULL, alg, NULL, 0 )) printf( "no catalog administrator, error %lu\n", GetLastError() );
    return admin;
}

static DWORD file_hash( const WCHAR *path, const WCHAR *alg, BYTE *hash )
{
    BOOL (WINAPI *calc)( HCATADMIN, HANDLE, DWORD *, BYTE *, DWORD ) =
        (void *)GetProcAddress( GetModuleHandleA( "wintrust.dll" ), "CryptCATAdminCalcHashFromFileHandle2" );
    HCATADMIN admin = open_admin( alg );
    HANDLE file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    DWORD len = 32;
    if (!calc( admin, file, &len, hash, 0 )) printf( "no hash, error %lu\n", GetLastError() );
    CloseHandle( file );
    CryptCATAdminReleaseContext( admin, 0 );
    return len;
}

/* the hash of all bytes, whatever they are */
static void plain_hash( const void *data, DWORD size, ALG_ID alg, BYTE *out, DWORD len )
{
    HCRYPTHASH hash;
    if (!CryptCreateHash( prov, alg, 0, 0, &hash ) || !CryptHashData( hash, data, size, 0 ) ||
        !CryptGetHashParam( hash, HP_HASHVAL, out, &len, 0 )) printf( "no plain hash, error %#lx\n", GetLastError() );
    CryptDestroyHash( hash );
}

static DWORD verify( struct catalog_info *info, DWORD flags, char *steps )
{
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_DATA data = { sizeof(data) };
    CRYPT_PROVIDER_DATA *state;
    DWORD i, status;

    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_CATALOG;
    data.pCatalog = (void *)info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | flags;
    status = WinVerifyTrust( INVALID_HANDLE_VALUE, &action, &data );
    if (steps && (state = WTHelperProvDataFromStateData( data.hWVTStateData )))
        for (i = 0; i < state->cdwTrustStepErrors; i++)
            if (state->padwTrustStepErrors[i]) steps += sprintf( steps, " %lu:%08lx", i, state->padwTrustStepErrors[i] );
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust( INVALID_HANDLE_VALUE, &action, &data );
    return status;
}

/* what: p = path, h = handle, a = catalog administrator, c = the right hash of the file as calculated by the caller,
 * w = a hash that is not the file's, m = the member's hash whatever the file is, s = the structure of Windows 7 */
static void one( const char *name, const char *what, const WCHAR *catalog, const WCHAR *tag, const WCHAR *path, const WCHAR *alg,
                 const BYTE *member_hash )
{
    struct catalog_info info = { sizeof(info) };
    BYTE hash[32] = { 0 };
    char steps[512] = "";
    DWORD full, hash_only;

    info.catalog = catalog;
    info.tag = tag;
    if (strchr( what, 's' )) info.size = FIELD_OFFSET( struct catalog_info, admin );
    if (strchr( what, 'p' )) info.path = path;
    if (strchr( what, 'h' )) info.file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    if (strchr( what, 'a' )) info.admin = open_admin( alg );
    if (strpbrk( what, "cwm" ))
    {
        info.hash = hash;
        info.hash_len = file_hash( path, alg, hash );
        if (strchr( what, 'w' )) hash[3] ^= 0x55;
        if (strchr( what, 'm' )) memcpy( hash, member_hash, info.hash_len );
    }
    full = verify( &info, 0, steps );
    hash_only = verify( &info, WTD_HASH_ONLY_FLAG, NULL );
    printf( "  %-44s %-4s %08lx hash-only %08lx steps%s\n", name, what, full, hash_only, steps );
    if (info.file) CloseHandle( info.file );
    if (info.admin) CryptCATAdminReleaseContext( info.admin, 0 );
}

/* an image that has a signature of its own besides the one in the catalog; the signature here is no signature at all */
static void signed_image( const WCHAR *catalog, const BYTE *image, DWORD size, const WCHAR *alg, BOOL v2 )
{
    BYTE *copy = calloc( 1, size + 80 );
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(copy + ((IMAGE_DOS_HEADER *)image)->e_lfanew);
    WCHAR other[MAX_PATH], path[MAX_PATH], tag[80];
    struct member member = { L"signed", .pe = TRUE };
    DWORD i;

    memcpy( copy, image, size );
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY].VirtualAddress = size;
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY].Size = 64;
    *(DWORD *)(copy + size) = 64;
    *(WORD *)(copy + size + 4) = WIN_CERT_REVISION_2_0;
    *(WORD *)(copy + size + 6) = WIN_CERT_TYPE_PKCS_SIGNED_DATA;
    for (i = 8; i < 80; i++) copy[size + i] = i;
    swprintf( path, MAX_PATH, L"%ls\\signed.dll", dir );
    swprintf( other, MAX_PATH, L"%ls.signed", catalog );
    write_file( path, copy, size + 64 );
    member.len = file_hash( path, alg, member.hash );
    make_catalog( other, &member, 1, v2 );
    if (v2) hex( tag, member.hash, member.len );
    else lstrcpyW( tag, member.tag );
    one( "image with a signature of its own", "p", other, tag, path, alg, NULL );
    copy[size + 30] ^= 0x55;
    write_file( path, copy, size + 64 );
    one( "the same, signature changed", "p", other, tag, path, alg, NULL );
    write_file( path, copy, size + 80 );
    one( "the same, bytes behind the signature", "p", other, tag, path, alg, NULL );
    write_file( path, copy, size + 32 );
    one( "the same, signature cut off", "p", other, tag, path, alg, NULL );
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY].VirtualAddress = 0;
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY].Size = 0;
    write_file( path, copy, size );
    one( "the same, signature taken out", "p", other, tag, path, alg, NULL );
    DeleteFileW( path );
    DeleteFileW( other );
    free( copy );
}

static void show_attribute( const char *what, CRYPTCATATTRIBUTE *attr )
{
    DWORD error = GetLastError();
    if (!attr) { printf( "    %s: none, error %#lx\n", what, error ); return; }
    printf( "    %s: %ls = %ls size %lu flags %#lx reserved %lu cb %s\n", what, attr->pwszReferenceTag, (WCHAR *)attr->pbValue,
            attr->cbValue, attr->dwAttrTypeAndAction, attr->dwReserved, attr->cbStruct == sizeof(*attr) ? "ok" : "wrong" );
}

static void attributes( const WCHAR *path )
{
    HANDLE cat = CryptCATOpen( (WCHAR *)path, CRYPTCAT_OPEN_EXISTING, 0, 0, 0 ), other;
    CRYPTCATMEMBER *member = NULL, *found;
    CRYPTCATATTRIBUTE *attr, *first, *saved = NULL;
    WCHAR tag[80];
    int count = 0;

    if (cat == INVALID_HANDLE_VALUE) { printf( "  CryptCATOpen failed %#lx\n", GetLastError() ); return; }
    while ((member = CryptCATEnumerateMember( cat, member )))
    {
        printf( "  member %d %ls\n", count++, member->pwszReferenceTag );
        SetLastError( 0xdeadbeef );
        first = attr = CryptCATEnumerateAttr( cat, member, NULL );
        while (attr)
        {
            show_attribute( "attribute", attr );
            SetLastError( 0xdeadbeef );
            attr = CryptCATEnumerateAttr( cat, member, attr );
        }
        printf( "    end, error %#lx\n", GetLastError() );
        if (!first) continue;
        saved = first;
        show_attribute( "the first one, kept", first );
        attr = CryptCATEnumerateAttr( cat, member, NULL );
        printf( "    asked again: %s\n", attr == first ? "the same pointer" : "another pointer" );
        SetLastError( 0xdeadbeef );
        show_attribute( "GetAttrInfo second", CryptCATGetAttrInfo( cat, member, (WCHAR *)L"second" ) );
        SetLastError( 0xdeadbeef );
        show_attribute( "GetAttrInfo SECOND", CryptCATGetAttrInfo( cat, member, (WCHAR *)L"SECOND" ) );
        SetLastError( 0xdeadbeef );
        show_attribute( "GetAttrInfo nothing", CryptCATGetAttrInfo( cat, member, (WCHAR *)L"nothing" ) );
        lstrcpynW( tag, member->pwszReferenceTag, 80 );
        SetLastError( 0xdeadbeef );
        found = CryptCATGetMemberInfo( cat, tag );
        printf( "    GetMemberInfo: %s, error %#lx\n", !found ? "none" : found == member ? "the same pointer" : "another pointer", GetLastError() );
        if (found) printf( "      tag %ls, file %ls, reserved %lu\n", found->pwszReferenceTag, found->pwszFileName, found->dwReserved );
        if (found) show_attribute( "attribute of that", CryptCATEnumerateAttr( cat, found, NULL ) );
        CharLowerW( tag );
        SetLastError( 0xdeadbeef );
        found = CryptCATGetMemberInfo( cat, tag );
        printf( "    GetMemberInfo in small letters: %s, error %#lx\n", found ? "found" : "none", GetLastError() );
    }
    if (saved) show_attribute( "kept to the end of the members", saved );
    SetLastError( 0xdeadbeef );
    attr = CryptCATEnumerateAttr( cat, NULL, NULL );
    printf( "  no member: %s, error %#lx\n", attr ? "an attribute" : "none", GetLastError() );
    SetLastError( 0xdeadbeef );
    found = CryptCATGetMemberInfo( cat, (WCHAR *)L"nothing" );
    printf( "  GetMemberInfo nothing: %s, error %#lx\n", found ? "found" : "none", GetLastError() );
    other = CryptCATOpen( (WCHAR *)path, CRYPTCAT_OPEN_EXISTING, 0, 0, 0 );
    CryptCATClose( other );
    CryptCATClose( cat );
}

/* self-signed */
static PCCERT_CONTEXT make_certificate(void)
{
    BYTE name[64], serial[] = { 1, 2, 3, 4 }, public_key[1024], out[2048];
    CERT_INFO info = { CERT_V3 };
    DWORD len = sizeof(public_key), size = sizeof(out);
    SYSTEMTIME now;

    info.Issuer.pbData = name;
    info.Issuer.cbData = sizeof(name);
    if (!CertStrToNameW( X509_ASN_ENCODING, L"CN=cattrust", CERT_X500_NAME_STR, NULL, name, &info.Issuer.cbData, NULL )) return NULL;
    if (!CryptExportPublicKeyInfo( prov, AT_SIGNATURE, X509_ASN_ENCODING, (CERT_PUBLIC_KEY_INFO *)public_key, &len )) return NULL;
    info.Subject = info.Issuer;
    info.SerialNumber.pbData = serial;
    info.SerialNumber.cbData = sizeof(serial);
    info.SignatureAlgorithm.pszObjId = (char *)szOID_RSA_SHA1RSA; /* Windows makes no SHA-256 signature with an unstored key here */
    info.SubjectPublicKeyInfo = *(CERT_PUBLIC_KEY_INFO *)public_key;
    GetSystemTime( &now );
    now.wDay = 1;
    now.wYear--;
    SystemTimeToFileTime( &now, &info.NotBefore );
    now.wYear += 3;
    SystemTimeToFileTime( &now, &info.NotAfter );
    if (!CryptSignAndEncodeCertificate( prov, AT_SIGNATURE, X509_ASN_ENCODING, X509_CERT_TO_BE_SIGNED, &info,
                                        &info.SignatureAlgorithm, NULL, out, &size )) return NULL;
    return CertCreateCertificateContext( X509_ASN_ENCODING, out, size );
}
int wmain( int argc, WCHAR **argv )
{
    WCHAR flat[MAX_PATH], pe[MAX_PATH], cat1[MAX_PATH], cat2[MAX_PATH], self[MAX_PATH], tag[MEMBERS][80], lower[80];
    BYTE *image;
    struct member members[MEMBERS];
    DWORD size, checksum, read, v;
    HCRYPTKEY key;
    HANDLE file;

    setvbuf( stdout, NULL, _IONBF, 0 );
    if (!CryptAcquireContextW( &prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT ) ||
        !CryptGenKey( prov, AT_SIGNATURE, 2048 << 16, &key ) ||
        !(cert = make_certificate()))
    {
        printf( "no certificate, error %#lx\n", GetLastError() );
        return 1;
    }
    GetTempPathW( MAX_PATH - 64, dir );
    swprintf( dir + lstrlenW( dir ), 64, L"cattrust-%lu", GetCurrentProcessId() );
    if (!CreateDirectoryW( dir, NULL )) { printf( "no folder, error %lu\n", GetLastError() ); return 1; }
    swprintf( flat, MAX_PATH, L"%ls\\flat.txt", dir );
    swprintf( pe, MAX_PATH, L"%ls\\image.dll", dir );
    swprintf( cat1, MAX_PATH, L"%ls\\one.cat", dir );
    swprintf( cat2, MAX_PATH, L"%ls\\two.cat", dir );

    GetModuleFileNameW( NULL, self, MAX_PATH );
    file = CreateFileW( self, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    size = GetFileSize( file, NULL ) & ~7; /* the unpadded and the padded digest are the same */
    image = malloc( size );
    ReadFile( file, image, size, &read, NULL );
    CloseHandle( file );
    checksum = ((IMAGE_DOS_HEADER *)image)->e_lfanew + FIELD_OFFSET( IMAGE_NT_HEADERS32, OptionalHeader.CheckSum );
    write_file( pe, image, size );
    write_file( flat, "the right content", 17 );

    for (v = 1; v <= 2; v++)
    {
        const WCHAR *algs = v == 1 ? L"SHA1" : L"SHA256", *cat = v == 1 ? cat1 : cat2;
        const char *full = v == 1 ? "p" : "pa";
        BYTE copy[32];

        write_file( pe, image, size );
        write_file( flat, "the right content", 17 );
        memset( members, 0, sizeof(members) );
        members[0].tag = L"flat.txt";
        members[0].len = file_hash( flat, algs, members[0].hash );
        members[1].tag = L"image.dll";
        members[1].len = file_hash( pe, algs, members[1].hash );
        members[1].pe = TRUE;
        /* the tag is the hash of nothing we have */
        members[2].tag = L"other";
        members[2].len = members[0].len;
        memset( members[2].hash, 0x42, 32 );
        /* a file that is listed by its tag alone; in version 1 that is a broken member */
        members[3] = members[2];
        members[3].tag = L"alone";
        write_file( flat, "listed alone", 12 );
        file_hash( flat, algs, members[3].hash );
        write_file( flat, "the right content", 17 );
        members[3].no_data = TRUE;
        /* an image listed as a flat file, with either digest, and as an image with the digest of a flat file */
        members[4] = members[1];
        members[4].tag = L"plain hash";
        members[4].pe = FALSE;
        plain_hash( image, size, v == 1 ? CALG_SHA1 : CALG_SHA_256, members[4].hash, members[4].len );
        members[5] = members[4];
        members[5].tag = L"image hash";
        members[5].hash[0] ^= 1;     /* the tags of version 2 must differ */
        members[6] = members[4];
        members[6].tag = L"plain as image";
        members[6].pe = TRUE;
        /* the digest of the other algorithm */
        members[7].tag = L"other algorithm";
        members[7].len = v == 1 ? 32 : 20;
        plain_hash( "the right content", 17, v == 1 ? CALG_SHA_256 : CALG_SHA1, members[7].hash, members[7].len );
        for (read = 0; read < MEMBERS; read++)
        {
            struct member list[4];
            WCHAR name[MAX_PATH];
            int n = 0;

            if (read < 4 || read == 5) continue;
            list[n++] = members[0];
            list[n++] = members[read];
            swprintf( name, MAX_PATH, L"%ls.%lu", cat, read );
            make_catalog( name, list, n, v == 2 );
        }
        make_catalog( cat, members, v == 1 ? 3 : 4, v == 2 );
        for (read = 0; read < MEMBERS; read++)
        {
            if (v == 1) lstrcpyW( tag[read], members[read].tag );
            else hex( tag[read], members[read].hash, members[read].len );
        }

        printf( "%d bits, catalog version %lu, %ls\n", (int)sizeof(void *) * 8, v, algs );
        one( "good flat file", full, cat, tag[0], flat, algs, NULL );
        one( "good flat file", "p", cat, tag[0], flat, algs, NULL );
        one( "good flat file", "pa", cat, tag[0], flat, algs, NULL );
        one( "good flat file", "psa", cat, tag[0], flat, algs, NULL );
        one( "good flat file", "ha", cat, tag[0], flat, algs, NULL );
        one( "good flat file", "pha", cat, tag[0], flat, algs, NULL );
        one( "good flat file, right hash given", "pc", cat, tag[0], flat, algs, NULL );
        one( "good flat file, right hash given", "pac", cat, tag[0], flat, algs, NULL );
        one( "good flat file, wrong hash given", "paw", cat, tag[0], flat, algs, NULL );
        one( "no file, right hash given", "c", cat, tag[0], flat, algs, NULL );
        one( "no file, right hash given", "ac", cat, tag[0], flat, algs, NULL );
        one( "no file, wrong hash given", "aw", cat, tag[0], flat, algs, NULL );
        one( "neither file nor hash", "a", cat, tag[0], flat, algs, NULL );
        lstrcpyW( lower, tag[0] );
        if (v == 1) CharUpperW( lower ); else CharLowerW( lower );
        one( "good flat file, tag in the other case", full, cat, lower, flat, algs, NULL );
        one( "good flat file, another member's tag", full, cat, tag[2], flat, algs, NULL );
        one( "good flat file, a tag not in the catalog", full, cat, L"0000", flat, algs, NULL );
        one( "good flat file, no tag", full, cat, NULL, flat, algs, NULL );
        one( "good image", full, cat, tag[1], pe, algs, NULL );
        one( "good image", "ha", cat, tag[1], pe, algs, NULL );
        one( "the flat file under the image's tag", full, cat, tag[1], flat, algs, NULL );
        one( "the image under the flat file's tag", full, cat, tag[0], pe, algs, NULL );
        one( "a file that is not there", full, cat, tag[0], L"C:\\no\\such\\file", algs, NULL );
        if (v == 2) one( "wrong file, tag without indirect data", full, cat, tag[3], flat, algs, NULL );

        for (read = 4; read < MEMBERS; read++)
        {
            static const char *names[] = { "image listed as a flat file, plain digest", "", "image listed as one, plain digest",
                                           "the other algorithm" };
            WCHAR other[MAX_PATH];
            if (read == 5) continue;
            swprintf( other, MAX_PATH, L"%ls.%lu", cat, read );
            one( names[read - 4], "p", other, tag[read], read == 7 ? flat : pe, algs, NULL );
            one( names[read - 4], "pa", other, tag[read], read == 7 ? flat : pe, algs, NULL );
            DeleteFileW( other );
        }
        write_file( flat, "the wrong content", 17 );
        one( "changed flat file", full, cat, tag[0], flat, algs, NULL );
        one( "changed flat file", "p", cat, tag[0], flat, algs, NULL );
        one( "changed flat file", "ha", cat, tag[0], flat, algs, NULL );
        one( "changed flat file, its hash given", "pac", cat, tag[0], flat, algs, NULL );
        one( "changed flat file, the member's hash given", "pam", cat, tag[0], flat, algs, members[0].hash );
        one( "changed flat file, the member's hash given", "am", cat, tag[0], flat, algs, members[0].hash );
        if (v == 2)
        {
            write_file( flat, "listed alone", 12 );
            one( "good file, tag without indirect data", full, cat, tag[3], flat, algs, NULL );
        }
        write_file( flat, "", 0 );
        one( "emptied flat file", full, cat, tag[0], flat, algs, NULL );

        memcpy( copy, image + checksum, 4 );
        image[checksum] ^= 0x55;
        write_file( pe, image, size );
        one( "image with another checksum", full, cat, tag[1], pe, algs, NULL );
        memcpy( image + checksum, copy, 4 );
        image[size - 1] ^= 0x55;
        write_file( pe, image, size );
        one( "changed image", full, cat, tag[1], pe, algs, NULL );
        image[size - 1] ^= 0x55;

        signed_image( cat, image, size, algs, v == 2 );

        for (read = 0; read < 8; read++)
        {
            printf( " attributes %lu\n", read );
            members[0].attributes = read;
            members[2].attributes = read & 1;
            make_catalog( cat, members, v == 1 ? 3 : 4, v == 2 );
            attributes( cat );
        }
    }
    DeleteFileW( flat );
    DeleteFileW( pe );
    DeleteFileW( cat1 );
    DeleteFileW( cat2 );
    RemoveDirectoryW( dir );
    return 0;
}
