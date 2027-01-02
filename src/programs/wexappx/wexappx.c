/*
 * WineExplorer package registration command (wexappx.exe)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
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
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*
 * Per-user, per-prefix installation of an application package (.appx, .msix):
 *
 *   wexappx install [OPTION...] PACKAGE
 *   wexappx register PACKAGE_FULL_NAME
 *   wexappx uninstall PACKAGE_FULL_NAME
 *   wexappx list
 *   wexappx menu
 *
 * The package files go to %LOCALAPPDATA%\WineExplorer\WindowsApps\PackageFullName and the package is
 * published by a record in the catalog of the prefix (appx-catalog\PackageFullName.wexappx), which the
 * Wine server reads when an application is activated (wine/server/uwp_context.h).
 *
 * The signature is checked through WinVerifyTrust (appxsip.dll answers for packages, as AppxSip.dll does on Windows):
 * a package that is not signed, is signed by a publisher this system does not trust or has a signature that is not valid
 * is refused unless --development is given. What this does not do, and says so: it resolves no dependency that is not
 * installed (a package that declares one is refused), asks no consent for a package of this user (the flag is the
 * consent), and handles no bundle, encrypted package or licence.
 *
 * With --all-users the package goes to C:\Program Files\WindowsApps and the machine catalog
 * (C:\ProgramData\WineExplorer\appx-catalog), and every user can start it. That needs the full token of an
 * administrator, as provisioning a package does on Windows ("requires elevation", before the file is read): a limited
 * administrator's command is run again through the elevation broker, whose consent window describes the package, and
 * the elevated copy installs only the file the broker froze.
 *
 * A newer version takes the place of the installed one, whose data stays; the rules, and the exit codes, are those of
 * Windows (measured with Add-AppxPackage, docs/uwp/PACKAGE_UPDATES.md). Frameworks stay beside each other.
 *
 * "install --beside" only stages an application's package (StagePackageAsync): the files are there, the record has another
 * name (PackageFullName.wexstaged) that no reader of packages looks at, and the installed version goes on. "register" makes
 * it the installed one. In both an update and a registration one rename is the step that counts: the new record, which
 * names the versions whose place it takes ("x-replaces"), gets its name. Cut off before it, the old version is the one;
 * after it the new one, for every reader (wex_record_pick), and the next run takes the old one away (finish_updates).
 *
 * "menu" makes the Start menu of the user agree with the packages that are installed (menu.c). An installation or a
 * removal for this user does it too; for a package of every user, and whenever something was missed, the shell runs it.
 */

#define COBJMACROS
#include <windows.h>
#include <appmodel.h>
#include <psapi.h>
#include <objbase.h>
#include <initguid.h>
#include <xmllite.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <mssip.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <zlib.h>

#include "wine/wex_appx_record.h"   /* the record grammar, shared with the Wine server and the app-service broker */
#include "wine/wex_uwp.h"
#include "menu.h"

/*
 * The package family functions are looked up at run time and their flags are defined here: a Wine without them
 * (before the package information APIs, WineExplorer UWP U1.2) still builds and installs packages that have no
 * dependencies; a package that has one is then refused with a message.
 */
#ifndef PACKAGE_FILTER_HEAD
#define PACKAGE_FILTER_HEAD        0x00000010
#endif
#ifndef PACKAGE_INFORMATION_BASIC
#define PACKAGE_INFORMATION_BASIC  0x00000000
#endif

typedef LONG (WINAPI *PackageFamilyNameFromId_t)( const PACKAGE_ID *, UINT32 *, WCHAR * );
typedef LONG (WINAPI *FindPackagesByPackageFamily_t)( const WCHAR *, UINT32, UINT32 *, WCHAR **, UINT32 *, WCHAR *, UINT32 * );

static PackageFamilyNameFromId_t pPackageFamilyNameFromId;
static FindPackagesByPackageFamily_t pFindPackagesByPackageFamily;

static BOOL load_package_family_functions(void)
{
    HMODULE module = GetModuleHandleW( L"kernelbase.dll" );

    if (!module) return FALSE;
    pPackageFamilyNameFromId = (PackageFamilyNameFromId_t)GetProcAddress( module, "PackageFamilyNameFromId" );
    pFindPackagesByPackageFamily = (FindPackagesByPackageFamily_t)GetProcAddress( module, "FindPackagesByPackageFamily" );
    return pPackageFamilyNameFromId && pFindPackagesByPackageFamily;
}

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif

/* against damaged and hostile packages; Microsoft Teams has 11000 files and 400 MB */
#define MAX_ARCHIVE_SIZE   (2047u * 1024 * 1024)
#define MAX_ENTRIES        65535
#define MAX_FILE_SIZE      (1024u * 1024 * 1024)    /* one file is in memory at a time */
#define MAX_TOTAL_SIZE     (8ull * 1024 * 1024 * 1024)
#define MAX_RATIO          200
#define MAX_MANIFEST_SIZE  (1024 * 1024)
#define MAX_RECORD_CHARS   200000
#define MAX_ITEMS          4096

struct entry
{
    WCHAR  name[WEX_RECORD_REL_PATH_MAX + 1];   /* relative path with backslashes */
    DWORD  method, crc, comp_size, size, offset;
};

struct item   /* an application or an activatable class of the manifest */
{
    WCHAR id[256];
    WCHAR path[WEX_RECORD_REL_PATH_MAX + 1];
    WCHAR entry[257];   /* the EntryPoint of an application, if it has one */
};

#define MAX_DEPENDENCIES 16
/* the catalog reader's limits are the shared grammar's: WEX_RECORD_REL_PATH_MAX, WEX_RECORD_APPS_MAX,
 * WEX_RECORD_SERVICES_MAX, WEX_RECORD_FULLTRUST_MAX, WEX_RECORD_SERVICE_NAME_MAX, WEX_RECORD_PARAMETER_GROUP_MAX */

struct app_service   /* a windows.appService extension of an application */
{
    unsigned int app;               /* index in apps */
    WCHAR name[WEX_RECORD_SERVICE_NAME_MAX + 1];
    WCHAR entry[257];               /* the EntryPoint of a background task, if it has one */
};

struct fulltrust   /* a windows.fullTrustProcess extension of an application: one per parameter group */
{
    unsigned int app;               /* index in apps */
    WCHAR path[WEX_RECORD_REL_PATH_MAX + 1];
    WCHAR group[WEX_RECORD_PARAMETER_GROUP_MAX + 1];   /* "GroupId=Parameters", empty for the launch without a group */
};

struct file_type   /* one type of a windows.fileTypeAssociation extension of an application */
{
    unsigned int app;               /* index in apps */
    WCHAR name[WEX_RECORD_FILE_TYPE_NAME_MAX + 1];
    WCHAR ext[WEX_RECORD_EXTENSION_MAX + 1];
};

struct protocol   /* the scheme of a windows.protocol extension of an application */
{
    unsigned int app;               /* index in apps */
    WCHAR name[WEX_RECORD_PROTOCOL_MAX + 1];
};

struct dependency   /* a PackageDependency of the manifest */
{
    WCHAR name[PACKAGE_NAME_MAX_LENGTH + 1];
    WCHAR min_version[64];
    WCHAR publisher[PACKAGE_PUBLISHER_MAX_LENGTH + 1];
};

struct visual   /* the VisualElements of an application, for the Start menu; not in the record */
{
    WCHAR logo[WEX_RECORD_REL_PATH_MAX + 1];
    WCHAR color[32];
    BOOL  hidden;                   /* AppListEntry="none" */
};

struct manifest
{
    struct dependency *deps;       /* MAX_DEPENDENCIES, allocated when the manifest has any */
    unsigned int dep_count;
    BOOL         framework;        /* Properties/Framework: a package other packages depend on */
    WCHAR        name[PACKAGE_NAME_MAX_LENGTH + 1];
    WCHAR        publisher[PACKAGE_PUBLISHER_MAX_LENGTH + 1];
    WCHAR        display[256];     /* Properties/DisplayName, as written (it can be an ms-resource: reference) */
    WCHAR        resource[PACKAGE_RESOURCEID_MAX_LENGTH + 1];
    WCHAR        version[64];
    WCHAR        arch[32];
    struct item *apps, *classes;
    unsigned int app_count, class_count;
    struct visual *visuals;        /* WEX_RECORD_APPS_MAX, one for each of apps */
    struct app_service *services;  /* WEX_RECORD_SERVICES_MAX, allocated when the manifest has any */
    unsigned int service_count;
    struct fulltrust *fulltrust;   /* WEX_RECORD_FULLTRUST_MAX, allocated when the manifest has any */
    unsigned int fulltrust_count;
    struct file_type *types;       /* WEX_RECORD_FILE_TYPES_MAX, allocated when the manifest has any */
    unsigned int type_count;
    struct protocol *protocols;    /* WEX_RECORD_PROTOCOLS_MAX, allocated when the manifest has any */
    unsigned int protocol_count;
    BOOL         run_full_trust;   /* the restricted capability runFullTrust is declared */
};

static const BYTE *archive;
static DWORD archive_size;
static struct entry *entries;
static unsigned int entry_count;
static const WCHAR **entry_names;
static BOOL quiet;                 /* packages that are installed are read, and nobody waits for an answer */

static int fail( const WCHAR *format, ... )
{
    va_list args;

    if (quiet) return 1;
    fputws( L"wexappx: ", stderr );
    va_start( args, format );
    vfwprintf( stderr, format, args );
    va_end( args );
    fputws( L"\n", stderr );
    return 1;
}

/* something the manifest asks for that is not done */
static void tell( const WCHAR *format, ... )
{
    va_list args;

    if (quiet) return;
    va_start( args, format );
    vwprintf( format, args );
    va_end( args );
}

static WORD get_word( const BYTE *p ) { return p[0] | (p[1] << 8); }
static DWORD get_dword( const BYTE *p ) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((DWORD)p[3] << 24); }
static ULONGLONG get_qword( const BYTE *p ) { return get_dword( p ) | ((ULONGLONG)get_dword( p + 4 ) << 32); }

/* the record grammar (wine/wex_appx_record.h) on a NUL-terminated string */
static struct wex_record_field record_field( const WCHAR *str )
{
    struct wex_record_field field = { str, wcslen( str ) };
    return field;
}

/* A relative path as the catalog accepts it (the reader's own check): printable ASCII components separated by single
 * backslashes, none of them "." or "..", none ending in a dot or a space, none a DOS device name, no drive, stream or
 * wildcard syntax. */
static BOOL valid_relative_path( const WCHAR *path )
{
    struct wex_record_field field = record_field( path );
    return wex_record_valid_relative_path( &field );
}

/* the EntryPoint of an application: a class name, or the full-trust marker */
static BOOL valid_entry_point( const WCHAR *entry )
{
    size_t i, len = wcslen( entry );

    if (!len || len > 256) return FALSE;
    for (i = 0; i < len; i++)
    {
        WCHAR ch = entry[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '.' || ch == '_'))
            return FALSE;
    }
    return TRUE;
}

/* an application id or an activatable class id, as the reader accepts them */
static BOOL valid_id( const WCHAR *id, BOOL class_id )
{
    struct wex_record_field field = record_field( id );
    return class_id ? wex_record_valid_class_id( &field ) : wex_record_valid_app_id( &field );
}

/* an archive member name: UTF-8 restricted to ASCII, percent-encoded where the packaging rules require it */
static BOOL convert_entry_name( const BYTE *raw, unsigned int len, WCHAR *name )
{
    unsigned int i, pos = 0;

    for (i = 0; i < len; i++)
    {
        WCHAR ch = raw[i];

        if (ch == '%')
        {
            unsigned int j, value = 0;

            if (i + 2 >= len) return FALSE;
            for (j = 1; j <= 2; j++)
            {
                BYTE digit = raw[i + j];
                if (digit >= '0' && digit <= '9') value = value * 16 + digit - '0';
                else if (digit >= 'a' && digit <= 'f') value = value * 16 + digit - 'a' + 10;
                else if (digit >= 'A' && digit <= 'F') value = value * 16 + digit - 'A' + 10;
                else return FALSE;
            }
            ch = value;
            i += 2;
            if (ch == '/' || ch == '\\') return FALSE;   /* an encoded separator is not a separator */
        }
        else if (ch == '/') ch = '\\';
        else if (ch == '\\') return FALSE;
        if (pos >= WEX_RECORD_REL_PATH_MAX) return FALSE;
        name[pos++] = ch;
    }
    name[pos] = 0;
    return valid_relative_path( name );
}

/* The order of the names of files, without case; a directory comes right before what is in it. */
static int compare_names( const void *a, const void *b )
{
    const WCHAR *left = *(const WCHAR * const *)a, *right = *(const WCHAR * const *)b;
    int l, r;

    do
    {
        l = *left == '\\' ? 1 : towlower( *left );
        r = *right == '\\' ? 1 : towlower( *right );
        left++;
        right++;
    } while (l == r && l);
    return l - r;
}

/* the names of structures that begin with one, in order */
static const WCHAR **sort_names( const void *items, size_t size, unsigned int count )
{
    const WCHAR **names = malloc( (count + 1) * sizeof(*names) );
    unsigned int i;

    if (!names) return NULL;
    for (i = 0; i < count; i++) names[i] = (const WCHAR *)((const BYTE *)items + i * size);
    qsort( names, count, sizeof(*names), compare_names );
    return names;
}

/* the structure with this name */
static void *find_name( const WCHAR **names, unsigned int count, const WCHAR *name )
{
    const WCHAR **found = names ? bsearch( &name, names, count, sizeof(*names), compare_names ) : NULL;

    return found ? (void *)*found : NULL;
}

/* read the central directory; every member is checked before anything is written */
static int read_directory(void)
{
    const BYTE *end, *dir;
    ULONGLONG total = 0;
    DWORD pos, dir_size, dir_offset;
    unsigned int i, count;

    if (archive_size < 22) return fail( L"not a package archive" );
    /* the end record, searched backwards over a possible comment */
    for (pos = archive_size - 22; ; pos--)
    {
        if (get_dword( archive + pos ) == 0x06054b50 && pos + 22 + get_word( archive + pos + 20 ) == archive_size) break;
        if (!pos || archive_size - pos > 22 + 65535) return fail( L"not a package archive" );
    }
    end = archive + pos;
    /* with zip64 end records the plain ones may hold 0xffff in every field, the disk numbers too (checked below) */
    if (!(pos >= 20 && get_dword( end - 20 ) == 0x07064b50) &&
        (get_word( end + 4 ) || get_word( end + 6 ) || get_word( end + 8 ) != get_word( end + 10 )))
        return fail( L"multi-volume archives are not supported" );
    count = get_word( end + 10 );
    dir_size = get_dword( end + 12 );
    dir_offset = get_dword( end + 16 );
    if (pos >= 20 && get_dword( end - 20 ) == 0x07064b50)
    {
        /* the zip64 end records that a signing tool writes even for a small package: 0xffff and 0xffffffff above, the
         * values here; only the ones that fit this reader are accepted */
        ULONGLONG record = get_qword( end - 12 );

        if (pos < 76 || record > pos - 76 || get_dword( archive + record ) != 0x06064b50)
            return fail( L"damaged archive directory" );
        if (get_dword( archive + record + 16 ) || get_dword( archive + record + 20 ))
            return fail( L"multi-volume archives are not supported" );
        if (get_qword( archive + record + 24 ) != get_qword( archive + record + 32 ) ||
            get_qword( archive + record + 32 ) > MAX_ENTRIES || get_qword( archive + record + 40 ) >= 0xffffffff ||
            get_qword( archive + record + 48 ) >= 0xffffffff)
            return fail( L"64-bit archives are not supported" );
        count = (unsigned int)get_qword( archive + record + 32 );
        dir_size = (DWORD)get_qword( archive + record + 40 );
        dir_offset = (DWORD)get_qword( archive + record + 48 );
    }
    else if (count == 0xffff || dir_size == 0xffffffff || dir_offset == 0xffffffff)
        return fail( L"64-bit archives are not supported" );
    if (!count || count > MAX_ENTRIES) return fail( L"the archive has %u members (at most %u are accepted)", count, MAX_ENTRIES );
    if (dir_offset > pos || dir_size > pos - dir_offset) return fail( L"damaged archive directory" );
    if (!(entries = calloc( count, sizeof(*entries) ))) return fail( L"out of memory" );

    dir = archive + dir_offset;
    for (i = 0; i < count; i++)
    {
        struct entry *entry = &entries[entry_count];
        unsigned int name_len, extra_len, comment_len, flags;

        if (dir_size < 46 || get_dword( dir ) != 0x02014b50) return fail( L"damaged archive directory" );
        flags = get_word( dir + 8 );
        entry->method = get_word( dir + 10 );
        entry->crc = get_dword( dir + 16 );
        entry->comp_size = get_dword( dir + 20 );
        entry->size = get_dword( dir + 24 );
        name_len = get_word( dir + 28 );
        extra_len = get_word( dir + 30 );
        comment_len = get_word( dir + 32 );
        entry->offset = get_dword( dir + 42 );
        if (dir_size - 46 < name_len + extra_len + comment_len) return fail( L"damaged archive directory" );

        if (flags & 0x2041) return fail( L"encrypted or patched archive members are not supported" );
        if (entry->comp_size == 0xffffffff || entry->size == 0xffffffff || entry->offset == 0xffffffff)
        {
            /* a signing tool's package: the values are in the zip64 extra field (sizes, then the offset), in the order of
             * the fields that hold 0xffffffff; only values that fit this reader are accepted */
            ULONGLONG size = entry->size, csize = entry->comp_size, offset = entry->offset;
            const BYTE *extra = dir + 46 + name_len, *extra_end = extra + extra_len;
            BOOL found = FALSE;

            while (!found && extra_end - extra >= 4)
            {
                unsigned int id = get_word( extra ), len = get_word( extra + 2 );
                const BYTE *field = extra + 4;

                if (len > extra_end - field) break;
                if (id == 1)
                {
                    if (entry->size == 0xffffffff) { if (len < 8) break; size = get_qword( field ); field += 8; len -= 8; }
                    if (entry->comp_size == 0xffffffff) { if (len < 8) break; csize = get_qword( field ); field += 8; len -= 8; }
                    if (entry->offset == 0xffffffff) { if (len < 8) break; offset = get_qword( field ); }
                    found = TRUE;
                }
                else extra += 4 + len;
            }
            if (!found || size >= 0xffffffff || csize >= 0xffffffff || offset >= 0xffffffff)
                return fail( L"64-bit archives are not supported" );
            entry->size = (DWORD)size;
            entry->comp_size = (DWORD)csize;
            entry->offset = (DWORD)offset;
        }
        if (name_len && dir[46 + name_len - 1] == '/')
        {
            if (entry->size) return fail( L"damaged archive directory" );   /* a directory entry */
        }
        else
        {
            if (!convert_entry_name( dir + 46, name_len, entry->name ))
                return fail( L"unsupported member name in the archive (member %u)", i );
            if (entry->method != 0 && entry->method != 8)
                return fail( L"unsupported compression of %s", entry->name );
            if (entry->method == 0 && entry->comp_size != entry->size) return fail( L"damaged member %s", entry->name );
            if (entry->size > MAX_FILE_SIZE) return fail( L"%s is too large", entry->name );
            if (entry->size / MAX_RATIO > entry->comp_size) return fail( L"%s expands too much", entry->name );
            if ((total += entry->size) > MAX_TOTAL_SIZE) return fail( L"the package is too large" );
            if (entry->offset > dir_offset || dir_offset - entry->offset < 30) return fail( L"damaged member %s", entry->name );
            entry_count++;
        }
        dir += 46 + name_len + extra_len + comment_len;
        dir_size -= 46 + name_len + extra_len + comment_len;
    }

    /* names are compared without case: one file per name, and no file where a directory is needed */
    if (!(entry_names = sort_names( entries, sizeof(*entries), entry_count ))) return fail( L"out of memory" );
    for (i = 1; i < entry_count; i++)
    {
        size_t len = wcslen( entry_names[i - 1] );

        if (!wcsicmp( entry_names[i - 1], entry_names[i] )) return fail( L"%s is in the archive twice", entry_names[i] );
        if (!wcsnicmp( entry_names[i - 1], entry_names[i], len ) && entry_names[i][len] == '\\')
            return fail( L"%s is both a file and a directory", entry_names[i - 1] );
    }
    return 0;
}

static struct entry *find_entry( const WCHAR *name )
{
    return find_name( entry_names, entry_count, name );
}

/* Wine's zlib has no default allocator */
static void *zlib_alloc( void *opaque, uInt items, uInt size )
{
    return calloc( items, size );
}

static void zlib_free( void *opaque, void *ptr )
{
    free( ptr );
}

/* the data of a member, checked against its recorded size and checksum; NULL with a message */
static BYTE *read_entry( const struct entry *entry )
{
    const BYTE *local = archive + entry->offset, *data;
    DWORD data_offset;
    BYTE *out;

    if (get_dword( local ) != 0x04034b50 || (get_word( local + 6 ) & 0x2041) || get_word( local + 8 ) != entry->method)
        goto damaged;
    data_offset = entry->offset + 30 + get_word( local + 26 ) + get_word( local + 28 );
    if (data_offset > archive_size || archive_size - data_offset < entry->comp_size) goto damaged;
    data = archive + data_offset;

    if (!(out = malloc( entry->size + 1 )))
    {
        fail( L"out of memory" );
        return NULL;
    }
    if (entry->method == 0) memcpy( out, data, entry->size );
    else
    {
        z_stream stream;
        int ret;

        memset( &stream, 0, sizeof(stream) );
        stream.zalloc = zlib_alloc;
        stream.zfree = zlib_free;
        if (inflateInit2( &stream, -MAX_WBITS ) != Z_OK) goto failed;
        stream.next_in = (Bytef *)data;
        stream.avail_in = entry->comp_size;
        stream.next_out = out;
        stream.avail_out = entry->size + 1;   /* one more: a longer stream must not pass */
        ret = inflate( &stream, Z_FINISH );
        inflateEnd( &stream );
        if (ret != Z_STREAM_END || stream.total_out != entry->size || stream.avail_in) goto failed;
    }
    if (crc32( 0, out, entry->size ) != entry->crc) goto failed;
    return out;

failed:
    free( out );
damaged:
    fail( L"damaged member %s", entry->name );
    return NULL;
}

static struct item *add_item( struct item **items, unsigned int *count )
{
    if (*count >= MAX_ITEMS) return NULL;
    if (!*items && !(*items = calloc( MAX_ITEMS, sizeof(**items) ))) return NULL;
    return &(*items)[(*count)++];
}

static BOOL get_attribute( IXmlReader *reader, const WCHAR *name, WCHAR *value, unsigned int size )
{
    const WCHAR *str;
    UINT len;
    BOOL ret = FALSE;

    value[0] = 0;
    if (IXmlReader_MoveToAttributeByName( reader, name, NULL ) == S_OK &&
        IXmlReader_GetValue( reader, &str, &len ) == S_OK && len < size)
    {
        memcpy( value, str, (len + 1) * sizeof(WCHAR) );
        ret = TRUE;
    }
    IXmlReader_MoveToElement( reader );
    return ret;
}

/* plain printable ASCII of 1 to max characters (no tab or line feed: they separate the record's fields) */
static BOOL valid_record_text( const WCHAR *text, size_t max )
{
    size_t i, len = wcslen( text );

    if (!len || len > max) return FALSE;
    for (i = 0; i < len; i++) if (text[i] < 0x20 || text[i] > 0x7e) return FALSE;
    return TRUE;
}

/* a parameter group id: what the catalog reader accepts before the "=" */
static BOOL valid_group_id( const WCHAR *id )
{
    size_t i, len = wcslen( id );

    if (!len) return FALSE;
    for (i = 0; i < len; i++) if (!wex_record_name_char( id[i] )) return FALSE;
    return TRUE;
}

/* the app service extension of an application: uap:Extension Category="windows.appService" [EntryPoint] with a
 * uap:AppService Name child */
static int add_app_service( struct manifest *manifest, int app, const WCHAR *name, const WCHAR *entry )
{
    struct app_service *service;
    unsigned int i;

    if (app < 0) return fail( L"an app service outside an application in the manifest" );
    if (!valid_record_text( name, WEX_RECORD_SERVICE_NAME_MAX ) || (entry[0] && !valid_entry_point( entry )))
        return fail( L"unsupported app service declaration in the manifest" );
    /* the name is unique in the package, ignoring case (MakeAppx refuses a duplicate) */
    for (i = 0; i < manifest->service_count; i++)
        if (!wcsicmp( manifest->services[i].name, name ))
            return fail( L"the manifest declares the app service %s twice", name );
    if (!manifest->services && !(manifest->services = calloc( WEX_RECORD_SERVICES_MAX, sizeof(*manifest->services) )))
        return fail( L"out of memory" );
    if (manifest->service_count >= WEX_RECORD_SERVICES_MAX) return fail( L"the manifest declares too many app services" );
    service = &manifest->services[manifest->service_count++];
    service->app = app;
    wcscpy( service->name, name );
    wcscpy( service->entry, entry );
    return 0;
}

/* a file type of an application: uap:FileTypeAssociation Name, uap:SupportedFileTypes, uap:FileType. One that no
 * application may take, or that cannot stand in the record, is left out with a word; the package is installed all the same
 * (an application that opens twenty types is none the worse without .bat). */
static int add_file_type( struct manifest *manifest, int app, const WCHAR *name, const WCHAR *ext )
{
    struct wex_record_field ext_field = record_field( ext ), name_field = record_field( name );
    struct file_type *type;
    unsigned int i;

    if (app < 0) return fail( L"a file type outside an application in the manifest" );
    if (!wex_record_valid_file_type_name( &name_field ) || !wex_record_valid_extension( &ext_field ) ||
        wex_record_forbidden_extension( &ext_field ))
    {
        tell( L"File type %s of application %s left out: %s\n", ext, manifest->apps[app].id,
              wex_record_forbidden_extension( &ext_field ) ? L"no application may take it" : L"not supported" );
        return 0;
    }
    for (i = 0; i < manifest->type_count; i++)   /* two associations may name the same type: the first has it */
        if (manifest->types[i].app == app && !wcsicmp( manifest->types[i].ext, ext )) return 0;
    if (!manifest->types && !(manifest->types = calloc( WEX_RECORD_FILE_TYPES_MAX, sizeof(*manifest->types) )))
        return fail( L"out of memory" );
    if (manifest->type_count >= WEX_RECORD_FILE_TYPES_MAX)
    {
        tell( L"File type %s of application %s left out: too many\n", ext, manifest->apps[app].id );
        return 0;
    }
    type = &manifest->types[manifest->type_count++];
    type->app = app;
    wcscpy( type->name, name );
    wcscpy( type->ext, ext );
    return 0;
}

/* a protocol of an application: uap:Protocol Name. As with the file types, one that cannot be taken is left out with a word. */
static int add_protocol( struct manifest *manifest, int app, const WCHAR *name )
{
    struct wex_record_field field = record_field( name );
    struct protocol *protocol;
    unsigned int i;

    if (app < 0) return fail( L"a protocol outside an application in the manifest" );
    if (!wex_record_valid_protocol( &field ) || wex_record_forbidden_protocol( &field ))
    {
        tell( L"Protocol %s of application %s left out: %s\n", name[0] ? name : L"(none)", manifest->apps[app].id,
              wex_record_forbidden_protocol( &field ) ? L"no application may take it" : L"not supported" );
        return 0;
    }
    for (i = 0; i < manifest->protocol_count; i++)
        if (manifest->protocols[i].app == app && !wcscmp( manifest->protocols[i].name, name )) return 0;
    if (!manifest->protocols && !(manifest->protocols = calloc( WEX_RECORD_PROTOCOLS_MAX, sizeof(*manifest->protocols) )))
        return fail( L"out of memory" );
    if (manifest->protocol_count >= WEX_RECORD_PROTOCOLS_MAX)
    {
        tell( L"Protocol %s of application %s left out: too many\n", name, manifest->apps[app].id );
        return 0;
    }
    protocol = &manifest->protocols[manifest->protocol_count++];
    protocol->app = app;
    wcscpy( protocol->name, name );
    return 0;
}

/* one line of a full-trust process extension: the launch without a group (group empty) or one parameter group */
static int add_fulltrust( struct manifest *manifest, int app, const WCHAR *path, const WCHAR *group_id,
                          const WCHAR *parameters )
{
    struct fulltrust *line;
    unsigned int i;

    if (app < 0) return fail( L"a full-trust process outside an application in the manifest" );
    if (!valid_relative_path( path )) return fail( L"unsupported full-trust process executable %s in the manifest", path );
    if (group_id[0] && (!valid_group_id( group_id ) || (parameters[0] && !valid_record_text( parameters, WEX_RECORD_PARAMETER_GROUP_MAX )) ||
                        wcslen( group_id ) + 1 + wcslen( parameters ) > WEX_RECORD_PARAMETER_GROUP_MAX))
        return fail( L"unsupported parameter group %s in the manifest", group_id );
    for (i = 0; i < manifest->fulltrust_count; i++)
    {
        const struct fulltrust *other = &manifest->fulltrust[i];
        size_t len = wcslen( group_id );

        if (other->app != app) continue;
        if (wcsicmp( other->path, path ))
            return fail( L"application %s declares two full-trust executables", manifest->apps[app].id );
        if (!group_id[0] ? !other->group[0]
                         : other->group[0] && !_wcsnicmp( other->group, group_id, len ) && other->group[len] == '=')
            return fail( L"application %s declares the full-trust parameter group %s twice", manifest->apps[app].id,
                         group_id[0] ? group_id : L"(none)" );
    }
    if (!manifest->fulltrust && !(manifest->fulltrust = calloc( WEX_RECORD_FULLTRUST_MAX, sizeof(*manifest->fulltrust) )))
        return fail( L"out of memory" );
    if (manifest->fulltrust_count >= WEX_RECORD_FULLTRUST_MAX) return fail( L"the manifest declares too many full-trust processes" );
    line = &manifest->fulltrust[manifest->fulltrust_count++];
    line->app = app;
    wcscpy( line->path, path );
    if (group_id[0]) swprintf( line->group, ARRAY_SIZE(line->group), L"%s=%s", group_id, parameters );
    return 0;
}

static int parse_manifest( const BYTE *data, DWORD size, struct manifest *manifest )
{
    WCHAR ext_entry[257] = L"", ext_exe[WEX_RECORD_REL_PATH_MAX + 1] = L"", group_id[WEX_RECORD_PARAMETER_GROUP_MAX + 1],
          parameters[WEX_RECORD_PARAMETER_GROUP_MAX + 1], service_name[WEX_RECORD_SERVICE_NAME_MAX + 1],
          type_name[WEX_RECORD_FILE_TYPE_NAME_MAX + 2] = L"", file_type[WEX_RECORD_EXTENSION_MAX + 2] = L"";
    int current_app = -1;   /* the Application element being read */
    IXmlReader *reader = NULL;
    IStream *stream = NULL;
    XmlNodeType type;
    WCHAR server_path[WEX_RECORD_REL_PATH_MAX + 1] = L"", category[128], value[256];
    BOOL in_server = FALSE, in_path = FALSE, have_identity = FALSE, in_framework = FALSE, in_display = FALSE,
         in_file_type = FALSE;
    unsigned int first_class = 0, i;
    const WCHAR *name, *text;
    HGLOBAL global;
    HRESULT hr;
    int ret = 1;

    if (!(global = GlobalAlloc( GMEM_MOVEABLE, size ))) return fail( L"out of memory" );
    memcpy( GlobalLock( global ), data, size );
    GlobalUnlock( global );
    if (FAILED(CreateStreamOnHGlobal( global, TRUE, &stream )))
    {
        GlobalFree( global );
        return fail( L"out of memory" );
    }
    if (FAILED(CreateXmlReader( &IID_IXmlReader, (void **)&reader, NULL )) ||
        FAILED(IXmlReader_SetProperty( reader, XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit )) ||
        FAILED(IXmlReader_SetProperty( reader, XmlReaderProperty_MaxElementDepth, 32 )) ||
        FAILED(IXmlReader_SetInput( reader, (IUnknown *)stream )))
    {
        fail( L"cannot read the manifest" );
        goto done;
    }

    while ((hr = IXmlReader_Read( reader, &type )) == S_OK)
    {
        if (type == XmlNodeType_Element)
        {
            BOOL empty = IXmlReader_IsEmptyElement( reader );

            if (FAILED(IXmlReader_GetLocalName( reader, &name, NULL ))) break;
            if (!wcscmp( name, L"Identity" ))
            {
                if (have_identity ||
                    !get_attribute( reader, L"Name", manifest->name, ARRAY_SIZE(manifest->name) ) ||
                    !get_attribute( reader, L"Publisher", manifest->publisher, ARRAY_SIZE(manifest->publisher) ) ||
                    !get_attribute( reader, L"Version", manifest->version, ARRAY_SIZE(manifest->version) ))
                {
                    fail( L"the manifest has no usable package identity" );
                    goto done;
                }
                if (!get_attribute( reader, L"ProcessorArchitecture", manifest->arch, ARRAY_SIZE(manifest->arch) ))
                    wcscpy( manifest->arch, L"neutral" );
                get_attribute( reader, L"ResourceId", manifest->resource, ARRAY_SIZE(manifest->resource) );
                have_identity = TRUE;
            }
            else if (!wcscmp( name, L"MainPackageDependency" ))
            {
                get_attribute( reader, L"Name", value, ARRAY_SIZE(value) );
                fail( L"the package is an add-on of the package %s; that is not supported", value );
                goto done;
            }
            else if (!wcscmp( name, L"PackageDependency" ))
            {
                struct dependency *dep;

                if (!manifest->deps) manifest->deps = calloc( MAX_DEPENDENCIES, sizeof(*manifest->deps) );
                if (!manifest->deps || manifest->dep_count >= MAX_DEPENDENCIES)
                {
                    fail( L"the manifest has too many package dependencies" );
                    goto done;
                }
                dep = &manifest->deps[manifest->dep_count];
                if (!get_attribute( reader, L"Name", dep->name, ARRAY_SIZE(dep->name) ) ||
                    !get_attribute( reader, L"Publisher", dep->publisher, ARRAY_SIZE(dep->publisher) ))
                {
                    fail( L"unsupported package dependency in the manifest" );
                    goto done;
                }
                if (!get_attribute( reader, L"MinVersion", dep->min_version, ARRAY_SIZE(dep->min_version) ))
                    wcscpy( dep->min_version, L"0.0.0.0" );
                manifest->dep_count++;
            }
            else if (!wcscmp( name, L"Framework" )) in_framework = !empty;
            else if (!wcscmp( name, L"DisplayName" )) in_display = !empty;
            else if (!wcscmp( name, L"Application" ))
            {
                struct item *app = add_item( &manifest->apps, &manifest->app_count );

                if (!app || !get_attribute( reader, L"Id", app->id, ARRAY_SIZE(app->id) ) ||
                    !valid_id( app->id, FALSE ) ||
                    !get_attribute( reader, L"Executable", app->path, ARRAY_SIZE(app->path) ) ||
                    !valid_relative_path( app->path ) ||
                    (get_attribute( reader, L"EntryPoint", app->entry, ARRAY_SIZE(app->entry) ) && !valid_entry_point( app->entry )))
                {
                    fail( L"unsupported application declaration in the manifest" );
                    goto done;
                }
                /* application ids are unique ignoring case (Windows refuses to register Client and client) */
                for (i = 0; i + 1 < manifest->app_count; i++)
                {
                    if (wcsicmp( manifest->apps[i].id, app->id )) continue;
                    fail( L"the manifest declares the application %s twice", app->id );
                    goto done;
                }
                if (manifest->app_count > WEX_RECORD_APPS_MAX)
                {
                    fail( L"the manifest declares more than %u applications", WEX_RECORD_APPS_MAX );
                    goto done;
                }
                if (!manifest->visuals && !(manifest->visuals = calloc( WEX_RECORD_APPS_MAX, sizeof(*manifest->visuals) )))
                {
                    fail( L"out of memory" );
                    goto done;
                }
                current_app = empty ? -1 : manifest->app_count - 1;
            }
            else if (!wcscmp( name, L"VisualElements" ) && current_app >= 0)
            {
                struct visual *visual = &manifest->visuals[current_app];

                /* Windows 8.1's manifests have a small logo of another size */
                if (!get_attribute( reader, L"Square44x44Logo", visual->logo, ARRAY_SIZE(visual->logo) ))
                    get_attribute( reader, L"Square30x30Logo", visual->logo, ARRAY_SIZE(visual->logo) );
                get_attribute( reader, L"BackgroundColor", visual->color, ARRAY_SIZE(visual->color) );
                visual->hidden = get_attribute( reader, L"AppListEntry", value, ARRAY_SIZE(value) ) && !wcscmp( value, L"none" );
            }
            else if (!wcscmp( name, L"Extension" ))
            {
                get_attribute( reader, L"Category", category, ARRAY_SIZE(category) );
                if (!wcscmp( category, L"windows.appService" ) &&
                    IXmlReader_MoveToAttributeByName( reader, L"EntryPoint", NULL ) == S_OK)
                {
                    IXmlReader_MoveToElement( reader );
                    if (!get_attribute( reader, L"EntryPoint", ext_entry, ARRAY_SIZE(ext_entry) ))
                    {
                        fail( L"unsupported app service declaration in the manifest" );
                        goto done;
                    }
                }
                else ext_entry[0] = 0;
                if (!wcscmp( category, L"windows.fullTrustProcess" ))
                {
                    /* the launch without a group, then one line per parameter group (children) */
                    if (!get_attribute( reader, L"Executable", ext_exe, ARRAY_SIZE(ext_exe) ))
                    {
                        if (IXmlReader_MoveToAttributeByName( reader, L"Executable", NULL ) == S_OK)
                        {
                            IXmlReader_MoveToElement( reader );
                            fail( L"the full-trust process executable in the manifest is too long" );
                        }
                        else fail( L"a full-trust process without an executable in the manifest" );
                        goto done;
                    }
                    if (add_fulltrust( manifest, current_app, ext_exe, L"", L"" )) goto done;
                }
                if (empty) category[0] = 0;
            }
            else if (!wcscmp( name, L"AppService" ) && !wcscmp( category, L"windows.appService" ))
            {
                if (!get_attribute( reader, L"Name", service_name, ARRAY_SIZE(service_name) ))
                {
                    fail( L"unsupported app service declaration in the manifest" );
                    goto done;
                }
                if (add_app_service( manifest, current_app, service_name, ext_entry )) goto done;
            }
            else if (!wcscmp( name, L"FileTypeAssociation" ) && !wcscmp( category, L"windows.fileTypeAssociation" ))
            {
                if (!get_attribute( reader, L"Name", type_name, ARRAY_SIZE(type_name) )) type_name[0] = 0;
            }
            else if (!wcscmp( name, L"FileType" ) && !wcscmp( category, L"windows.fileTypeAssociation" ))
            {
                in_file_type = !empty;
                file_type[0] = 0;
            }
            else if (!wcscmp( name, L"SupportsAnyFileType" ) && !wcscmp( category, L"windows.fileTypeAssociation" ))
                tell( L"Application %s opens any file type: not supported yet, only the types it names are taken.\n",
                      current_app >= 0 ? manifest->apps[current_app].id : L"(none)" );
            else if (!wcscmp( name, L"Protocol" ) && !wcscmp( category, L"windows.protocol" ))
            {
                /* a name that does not fit (schemas since 2019 have longer ones) is left out like any other */
                if (!get_attribute( reader, L"Name", value, ARRAY_SIZE(value) )) value[0] = 0;
                if (add_protocol( manifest, current_app, value )) goto done;
            }
            else if (!wcscmp( name, L"ParameterGroup" ) && !wcscmp( category, L"windows.fullTrustProcess" ))
            {
                if (!get_attribute( reader, L"GroupId", group_id, ARRAY_SIZE(group_id) ) || !group_id[0])
                {
                    fail( L"a full-trust parameter group without a GroupId in the manifest" );
                    goto done;
                }
                /* Parameters may be absent (or empty); one that does not fit is refused, never shortened to nothing */
                if (!get_attribute( reader, L"Parameters", parameters, ARRAY_SIZE(parameters) ) &&
                    IXmlReader_MoveToAttributeByName( reader, L"Parameters", NULL ) == S_OK)
                {
                    IXmlReader_MoveToElement( reader );
                    fail( L"the parameters of the full-trust parameter group %s in the manifest are too long", group_id );
                    goto done;
                }
                if (add_fulltrust( manifest, current_app, ext_exe, group_id, parameters )) goto done;
            }
            else if (!wcscmp( name, L"InProcessServer" ) && !wcscmp( category, L"windows.activatableClass.inProcessServer" ))
            {
                in_server = !empty;
                server_path[0] = 0;
                first_class = manifest->class_count;
            }
            else if (!wcscmp( name, L"Capability" ))
            {
                static const WCHAR rescap[] =
                    L"http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities";
                const WCHAR *ns = NULL;

                if (SUCCEEDED(IXmlReader_GetNamespaceUri( reader, &ns, NULL )) && ns && !wcscmp( ns, rescap ) &&
                    get_attribute( reader, L"Name", value, ARRAY_SIZE(value) ) && !wcscmp( value, L"runFullTrust" ))
                    manifest->run_full_trust = TRUE;
            }
            else if (in_server && !wcscmp( name, L"Path" )) in_path = !empty;
            else if (in_server && !wcscmp( name, L"ActivatableClass" ))
            {
                struct item *class = add_item( &manifest->classes, &manifest->class_count );

                if (!class || !get_attribute( reader, L"ActivatableClassId", class->id, ARRAY_SIZE(class->id) ) ||
                    !valid_id( class->id, TRUE ))
                {
                    fail( L"unsupported activatable class declaration in the manifest" );
                    goto done;
                }
            }
        }
        else if (type == XmlNodeType_Text && in_framework)
        {
            UINT len;

            if (FAILED(IXmlReader_GetValue( reader, &text, &len )) || len > 8) text = L"";
            manifest->framework = !wcscmp( text, L"true" ) || !wcscmp( text, L"1" );
        }
        else if (type == XmlNodeType_Text && in_display)
        {
            UINT len;

            /* shown to the person, so only plain printable text of a sensible length; anything else stays empty */
            if (SUCCEEDED(IXmlReader_GetValue( reader, &text, &len )) && len < ARRAY_SIZE(manifest->display))
                wcscpy( manifest->display, text );
        }
        else if (type == XmlNodeType_Text && in_file_type)
        {
            UINT len;

            /* too long for the record: kept cut, which add_file_type leaves out by its length */
            if (SUCCEEDED(IXmlReader_GetValue( reader, &text, &len ))) lstrcpynW( file_type, text, ARRAY_SIZE(file_type) );
        }
        else if (type == XmlNodeType_Text && in_path)
        {
            UINT len;

            if (FAILED(IXmlReader_GetValue( reader, &text, &len )) || len > WEX_RECORD_REL_PATH_MAX || server_path[0])
            {
                fail( L"unsupported in-process server path in the manifest" );
                goto done;
            }
            wcscpy( server_path, text );
        }
        else if (type == XmlNodeType_EndElement)
        {
            if (FAILED(IXmlReader_GetLocalName( reader, &name, NULL ))) break;
            if (!wcscmp( name, L"Path" )) in_path = FALSE;
            else if (!wcscmp( name, L"Framework" )) in_framework = FALSE;
            else if (!wcscmp( name, L"DisplayName" )) in_display = FALSE;
            else if (in_file_type && !wcscmp( name, L"FileType" ))
            {
                in_file_type = FALSE;
                if (add_file_type( manifest, current_app, type_name, file_type )) goto done;
            }
            else if (!wcscmp( name, L"Extension" )) category[0] = 0;
            else if (!wcscmp( name, L"Application" )) current_app = -1;
            else if (in_server && !wcscmp( name, L"InProcessServer" ))
            {
                if (!valid_relative_path( server_path ))
                {
                    fail( L"unsupported in-process server path in the manifest" );
                    goto done;
                }
                for (i = first_class; i < manifest->class_count; i++) wcscpy( manifest->classes[i].path, server_path );
                in_server = FALSE;
            }
        }
    }
    if (hr != S_FALSE) fail( L"the manifest is not well-formed (%#lx)", hr );
    else if (!have_identity) fail( L"the manifest has no package identity" );
    else if (!manifest->app_count && !manifest->framework) fail( L"the manifest declares no application" );
    else if (manifest->framework && manifest->dep_count) fail( L"a framework package with dependencies is not supported" );
    /* MakeAppx refuses a full-trust process without the capability, and so does this: the server's records then
     * have "fulltrust" lines only for packages that declare it, and such a line stands for the capability (the
     * app-service broker's launch check relies on that) */
    else if (manifest->fulltrust_count && !manifest->run_full_trust)
        fail( L"the manifest declares a full-trust process without the runFullTrust capability" );
    else ret = 0;

done:
    if (reader) IXmlReader_Release( reader );
    IStream_Release( stream );
    return ret;
}

/* "a.b.c.d" as the 64-bit number of PACKAGE_VERSION; ~0 when it is not a version */
static unsigned __int64 version_number( const WCHAR *text )
{
    unsigned __int64 value = 0;
    int part;

    for (part = 0; part < 4; part++)
    {
        WCHAR *end;
        unsigned long number = wcstoul( text, &end, 10 );

        if (end == text || number > 0xffff || (part < 3 && *end != '.') || (part == 3 && *end)) return ~(unsigned __int64)0;
        value = (value << 16) | number;
        text = end + 1;
    }
    return value;
}

/* The installed package a dependency names: the same name and publisher, the architecture of the dependent package
 * (or neutral), a version that is not below the minimum, the highest such version. */
static BOOL resolve_dependency( const struct manifest *manifest, const struct dependency *dep, WCHAR *best, unsigned int size )
{
    PACKAGE_ID id = {0};
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], *text = NULL, **names = NULL;
    UINT32 len = ARRAY_SIZE(family), count = 0, chars = 0, i, arch;
    unsigned __int64 minimum = version_number( dep->min_version ), best_version = 0;
    BOOL found = FALSE;

    if (minimum == ~(unsigned __int64)0) return FALSE;
    id.name = (WCHAR *)dep->name;
    id.publisher = (WCHAR *)dep->publisher;
    if (!load_package_family_functions()) return FALSE;
    if (pPackageFamilyNameFromId( &id, &len, family )) return FALSE;
    arch = !wcscmp( manifest->arch, L"x64" ) ? PROCESSOR_ARCHITECTURE_AMD64 :
           !wcscmp( manifest->arch, L"x86" ) ? PROCESSOR_ARCHITECTURE_INTEL : PROCESSOR_ARCHITECTURE_NEUTRAL;

    pFindPackagesByPackageFamily( family, PACKAGE_FILTER_HEAD | PACKAGE_INFORMATION_BASIC, &count, NULL, &chars, NULL, NULL );
    if (!count) return FALSE;
    names = calloc( count, sizeof(*names) );
    text = malloc( chars * sizeof(WCHAR) );
    if (names && text && !pFindPackagesByPackageFamily( family, PACKAGE_FILTER_HEAD | PACKAGE_INFORMATION_BASIC, &count,
                                                       names, &chars, text, NULL ))
    {
        for (i = 0; i < count; i++)
        {
            BYTE buffer[sizeof(PACKAGE_ID) + sizeof(WCHAR) * (PACKAGE_FULL_NAME_MAX_LENGTH + 32)];
            UINT32 buffer_len = sizeof(buffer);
            PACKAGE_ID *candidate = (PACKAGE_ID *)buffer;

            if (PackageIdFromFullName( names[i], PACKAGE_INFORMATION_BASIC, &buffer_len, buffer )) continue;
            if (candidate->processorArchitecture != arch && candidate->processorArchitecture != PROCESSOR_ARCHITECTURE_NEUTRAL &&
                arch != PROCESSOR_ARCHITECTURE_NEUTRAL)
                continue;
            if (candidate->version.Version < minimum) continue;
            if (!found || candidate->version.Version > best_version)
            {
                if (wcslen( names[i] ) >= size) continue;
                wcscpy( best, names[i] );
                best_version = candidate->version.Version;
                found = TRUE;
            }
        }
    }
    free( names );
    free( text );
    return found;
}

/* the package full name of the manifest's identity; the publisher id is derived by kernelbase */
static int get_full_name( const struct manifest *manifest, WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1] )
{
    unsigned int parts[4];
    UINT32 len = PACKAGE_FULL_NAME_MAX_LENGTH + 1;
    PACKAGE_ID id;
    WCHAR tail;
    LONG err;

    memset( &id, 0, sizeof(id) );
    if (swscanf( manifest->version, L"%u.%u.%u.%u%c", &parts[0], &parts[1], &parts[2], &parts[3], &tail ) != 4 ||
        parts[0] > 0xffff || parts[1] > 0xffff || parts[2] > 0xffff || parts[3] > 0xffff)
        return fail( L"unsupported package version %s", manifest->version );
    id.version.Major = parts[0];
    id.version.Minor = parts[1];
    id.version.Build = parts[2];
    id.version.Revision = parts[3];
    if (!wcscmp( manifest->arch, L"x86" )) id.processorArchitecture = PROCESSOR_ARCHITECTURE_INTEL;
    else if (!wcscmp( manifest->arch, L"x64" )) id.processorArchitecture = PROCESSOR_ARCHITECTURE_AMD64;
    else if (!wcscmp( manifest->arch, L"neutral" )) id.processorArchitecture = PROCESSOR_ARCHITECTURE_NEUTRAL;
    else return fail( L"unsupported processor architecture %s", manifest->arch );
    id.name = (WCHAR *)manifest->name;
    id.publisher = (WCHAR *)manifest->publisher;
    id.resourceId = manifest->resource[0] ? (WCHAR *)manifest->resource : NULL;
    if ((err = PackageFullNameFromId( &id, &len, full_name )))
        return fail( L"the package identity is not valid (error %ld)", err );
    return 0;
}

/* the catalog directory, with a trailing backslash: the prefix's (for this user), or with machine the machine's,
 * C:\ProgramData\WineExplorer\appx-catalog (WEX_RECORD_MACHINE_CATALOG, the one path the server, kernelbase and the
 * broker read, never %ProgramData%), which every user's server reads (only an administrator writes there).
 * The machine's is never made here: made by session 0 it would belong to session 0's account, which could then
 * change its permissions, and the components back end refuses such a folder (review N1). The machine root's setup
 * makes it, owned by root (scripts/setup-machine-root.sh); install() says so when it is missing. */
static BOOL get_catalog_dir( WCHAR *path, unsigned int size, BOOL machine )
{
    if (machine) return swprintf( path, size, L"%s\\", WEX_RECORD_MACHINE_CATALOG ) > 0;
    else
    {
        const WCHAR *config = _wgetenv( L"WINECONFIGDIR" );

        if (!config || wcsncmp( config, L"\\??\\", 4 ) || wcslen( config ) + 16 > size) return FALSE;
        swprintf( path, size, L"\\\\?\\%s\\appx-catalog\\", config + 4 );
        return TRUE;
    }
}

/* the package directory, with a trailing backslash; it has to be on drive C: (the user's own, or with machine
 * C:\Program Files\WindowsApps, where Windows keeps the packages of every user: the fixed WEX_RECORD_MACHINE_STORE,
 * never %ProgramFiles%, which the caller of an elevated install sets as it likes (W2); like the machine catalog, that
 * one is the machine root setup's to make, never made here) */
static BOOL get_store_dir( WCHAR *path, unsigned int size, BOOL machine )
{
    DWORD len;

    if (machine) return swprintf( path, size, L"%s\\", WEX_RECORD_MACHINE_STORE ) > 0;
    len = GetEnvironmentVariableW( L"LOCALAPPDATA", path, size );
    if (!len || len + 32 > size) return FALSE;
    if ((path[0] != 'C' && path[0] != 'c') || path[1] != ':' || path[2] != '\\') return FALSE;
    wcscat( path, L"\\WineExplorer" );
    CreateDirectoryW( path, NULL );
    wcscat( path, L"\\WindowsApps" );
    CreateDirectoryW( path, NULL );
    wcscat( path, L"\\" );
    return GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES;
}

/* a machine folder that the machine root's setup makes: there, and a directory */
static BOOL machine_dir_ready( const WCHAR *path )
{
    DWORD attr = GetFileAttributesW( path );

    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

/*
 * A package for every user needs the machine's directories, which only an administrator with the full token writes
 * (Windows: provisioning a package, "requires elevation", before it reads the file). A limited administrator asks the
 * elevation broker to run this same command line once: the consent window describes the package (consent.exe reads the
 * file the broker froze, as it does for msiexec), and the elevated copy installs only that file (WEXELEVATE_DOC_*).
 * Without the broker (a Wine without it, or no consent possible) nothing is installed.
 */
typedef DWORD (WINAPI *WexElevateRun_t)( const WCHAR *, const WCHAR *, const WCHAR *, const WCHAR *, DWORD, DWORD, DWORD,
                                         HANDLE *, DWORD * );

/* Is elevation enforced (HKLM\Software\Wine\Elevation\Helper names the broker's helper)? A Wine without one has no
 * boundary between a limited and a full token: nothing to ask for, and the command goes on as before (msi does the same). */
static BOOL elevation_enforced(void)
{
    /* B84: the server's answer is the one source (on a session 0 machine fixed for the server's life); the registry
     * read below is only for a Wine without that export */
    BOOL (CDECL *server_enforced)(void) = (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ),
                                                                  "__wine_elevation_enforced" );
    WCHAR value[MAX_PATH];
    DWORD type, size = sizeof(value) - sizeof(WCHAR);
    HKEY key;
    LSTATUS status;

    if (server_enforced) return server_enforced();
    status = RegOpenKeyExW( HKEY_LOCAL_MACHINE, L"Software\\Wine\\Elevation", 0, KEY_READ | KEY_WOW64_64KEY, &key );
    if (status == ERROR_FILE_NOT_FOUND) return FALSE;
    if (status) return TRUE;                       /* unreadable: nothing is assumed */
    value[0] = 0;
    status = RegQueryValueExW( key, L"Helper", NULL, &type, (BYTE *)value, &size );
    RegCloseKey( key );
    if (status == ERROR_FILE_NOT_FOUND) return FALSE;
    return !(status == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && !(size % sizeof(WCHAR)) &&
             (!size || !value[0]));
}

/* the full token, or no enforcement at all: nothing to ask the broker for */
static BOOL token_is_elevated(void)
{
    TOKEN_ELEVATION elevation;
    DWORD size;
    HANDLE token;
    BOOL ret = FALSE;

    if (!elevation_enforced()) return TRUE;
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    if (GetTokenInformation( token, TokenElevation, &elevation, sizeof(elevation), &size )) ret = elevation.TokenIsElevated;
    CloseHandle( token );
    return ret;
}

/* ERROR_SUCCESS with *code the exit code of the elevated copy, or the reason it did not run */
static DWORD run_elevated( DWORD *code )
{
    WCHAR image[MAX_PATH], cwd[MAX_PATH];
    DWORD err, pid;
    WexElevateRun_t run;
    HMODULE wexhost;
    HANDLE process = NULL;

    if (!GetModuleFileNameW( NULL, image, ARRAY_SIZE(image) ) || !GetCurrentDirectoryW( ARRAY_SIZE(cwd), cwd ))
        return ERROR_INVALID_PARAMETER;
    if (!(wexhost = LoadLibraryExW( L"wexhost.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32 )) ||
        !(run = (WexElevateRun_t)GetProcAddress( wexhost, "WexElevateRun" )))
    {
        if (wexhost) FreeLibrary( wexhost );
        return ERROR_NOT_SUPPORTED;
    }
    /* no environment: the elevated copy gets its token's own block, as an elevated process does on Windows; the
     * caller's block (%ProgramFiles%, %ProgramData%, ...) is the caller's to set and never steers a machine install
     * (W2). The over-the-shoulder path refuses an inherited block, so this is also what lets it install. */
    err = run( image, GetCommandLineW(), cwd, NULL, 0, SW_HIDE, 1 /* WEXELEVATE_WANT_HANDLE */, &process, &pid );
    FreeLibrary( wexhost );
    if (err) return err;
    WaitForSingleObject( process, INFINITE );
    if (!GetExitCodeProcess( process, code )) err = GetLastError();
    CloseHandle( process );
    return err;
}

/* Is this the elevated copy that the broker started after a consent? A program that is elevated itself runs wexappx directly. */
static BOOL started_by_broker(void)
{
    return GetEnvironmentVariableW( L"WEXELEVATE_DOC_NONE", NULL, 0 ) || GetEnvironmentVariableW( L"WEXELEVATE_DOC_PATH", NULL, 0 ) ||
           GetEnvironmentVariableW( L"WEXELEVATE_DOC_SHA256", NULL, 0 );
}

/* The elevated copy that the broker started for a frozen file installs that file only: the path in WEXELEVATE_DOC_PATH
 * has to be this package, and the bytes held here (the ones that are checked and installed) have to have the SHA-256
 * the broker computed when the user consented. TRUE without a broker's consent (a direct run by an elevated token). */
static BOOL package_is_frozen_file( const WCHAR *package, const BYTE *bytes, ULONGLONG length )
{
    WCHAR want[MAX_PATH], full_want[MAX_PATH], full[MAX_PATH], expected[65], hex[65];
    BYTE digest[32];
    HCRYPTPROV prov;
    HCRYPTHASH hash;
    DWORD len, size = sizeof(digest), i;
    ULONGLONG done;
    BOOL ok = FALSE;

    if (GetEnvironmentVariableW( L"WEXELEVATE_DOC_NONE", NULL, 0 )) return FALSE;   /* a consent that named no package */
    len = GetEnvironmentVariableW( L"WEXELEVATE_DOC_PATH", want, ARRAY_SIZE(want) );
    if (!len && !GetEnvironmentVariableW( L"WEXELEVATE_DOC_SHA256", expected, ARRAY_SIZE(expected) )) return TRUE;
    if (!len || len >= ARRAY_SIZE(want) || GetEnvironmentVariableW( L"WEXELEVATE_DOC_SHA256", expected, ARRAY_SIZE(expected) ) != 64)
        return FALSE;
    len = GetFullPathNameW( want, ARRAY_SIZE(full_want), full_want, NULL );
    if (!len || len >= ARRAY_SIZE(full_want)) return FALSE;
    len = GetFullPathNameW( package, ARRAY_SIZE(full), full, NULL );
    if (!len || len >= ARRAY_SIZE(full) || wcsicmp( full, full_want )) return FALSE;

    if (!CryptAcquireContextW( &prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT )) return FALSE;
    if (CryptCreateHash( prov, CALG_SHA_256, 0, 0, &hash ))
    {
        for (done = 0, ok = TRUE; done < length && ok; done += 0x100000)
            ok = CryptHashData( hash, bytes + done, (DWORD)(length - done < 0x100000 ? length - done : 0x100000), 0 );
        if (ok && CryptGetHashParam( hash, HP_HASHVAL, digest, &size, 0 ) && size == sizeof(digest))
        {
            for (i = 0; i < size; i++) swprintf( hex + 2 * i, 3, L"%02x", digest[i] );
            ok = !wcsicmp( hex, expected );
        }
        else ok = FALSE;
        CryptDestroyHash( hash );
    }
    CryptReleaseContext( prov, 0 );
    return ok;
}

/* remove a directory tree we created; links are removed, not followed */
static void remove_tree( const WCHAR *dir )
{
    WCHAR path[MAX_PATH * 2];
    WIN32_FIND_DATAW data;
    HANDLE find;

    if (swprintf( path, ARRAY_SIZE(path), L"%s\\*", dir ) < 0) return;
    if ((find = FindFirstFileW( path, &data )) != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
            if (swprintf( path, ARRAY_SIZE(path), L"%s\\%s", dir, data.cFileName ) < 0) continue;
            if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            {
                if (!RemoveDirectoryW( path )) DeleteFileW( path );
            }
            else if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree( path );
            else
            {
                SetFileAttributesW( path, FILE_ATTRIBUTE_NORMAL );
                DeleteFileW( path );
            }
        } while (FindNextFileW( find, &data ));
        FindClose( find );
    }
    RemoveDirectoryW( dir );
}

/* write one member below the staging directory, creating its directories */
/*
 * The block map (AppxBlockMap.xml): for every file of the package its size and the SHA-256 of each block of 64 KiB of its
 * content. Windows compares the files with it while it stages a package; so does this. The block map itself is covered by
 * the signature (the AXBM digest), so a file that agrees with it is the file that was signed, whatever the archive held
 * when the signature was checked (KNOWN_BUGS B68: the bytes behind the mapping can change in between).
 */
#define BLOCK_SIZE        65536
#define MAX_BLOCKMAP_SIZE (8u * 1024 * 1024)
#define MAX_BLOCKS        (1u << 17)

struct block_file
{
    WCHAR name[WEX_RECORD_REL_PATH_MAX + 1];
    ULONGLONG size;
    BYTE (*hashes)[32];
    unsigned int blocks;
};

static struct block_file *block_files;
static unsigned int block_file_count, block_total;
static const WCHAR **block_names;
static BOOL have_blockmap;

static HCRYPTPROV hash_prov;

static BOOL sha256( const BYTE *data, DWORD len, BYTE out[32] )
{
    HCRYPTHASH hash;
    DWORD size = 32;
    BOOL ok = FALSE;

    if (!hash_prov && !CryptAcquireContextW( &hash_prov, NULL, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_VERIFYCONTEXT ))
        return FALSE;
    if (CryptCreateHash( hash_prov, CALG_SHA_256, 0, 0, &hash ))
    {
        ok = CryptHashData( hash, data, len, 0 ) && CryptGetHashParam( hash, HP_HASHVAL, out, &size, 0 ) && size == 32;
        CryptDestroyHash( hash );
    }
    return ok;
}

/* the name of a block map file: backslashes as they are, percent escapes decoded; FALSE for a name that is no path */
static BOOL block_name( const WCHAR *text, WCHAR *name )
{
    unsigned int i, pos = 0;

    for (i = 0; text[i]; i++)
    {
        WCHAR ch = text[i];

        if (ch == '%')
        {
            unsigned int j, value = 0;

            for (j = 1; j <= 2; j++)
            {
                WCHAR digit = text[i + j];
                if (digit >= '0' && digit <= '9') value = value * 16 + digit - '0';
                else if (digit >= 'a' && digit <= 'f') value = value * 16 + digit - 'a' + 10;
                else if (digit >= 'A' && digit <= 'F') value = value * 16 + digit - 'A' + 10;
                else return FALSE;
            }
            ch = value;
            i += 2;
            if (ch == '/' || ch == '\\' || !ch) return FALSE;
        }
        else if (ch == '/') return FALSE;
        if (pos >= WEX_RECORD_REL_PATH_MAX) return FALSE;
        name[pos++] = ch;
    }
    name[pos] = 0;
    return pos != 0;
}

/* members that are not in the block map, by their rules (the signature, and the files that describe the package) */
static BOOL is_unlisted_member( const WCHAR *name )
{
    return !wcsicmp( name, L"[Content_Types].xml" ) || !wcsicmp( name, L"AppxBlockMap.xml" ) ||
           !wcsicmp( name, L"AppxSignature.p7x" ) || !wcsicmp( name, L"AppxMetadata\\CodeIntegrity.cat" );
}

/* reads the block map of the package (when it has one); a malformed one is an error */
static int load_blockmap(void)
{
    struct entry *entry = find_entry( L"AppxBlockMap.xml" );
    IXmlReader *reader = NULL;
    IStream *stream = NULL;
    HGLOBAL global;
    BYTE *data = NULL;
    XmlNodeType type;
    struct block_file *current = NULL;
    unsigned int capacity = 0, i;
    int ret = 1;

    if (!entry)
    {
        /* the signature covers the block map: a signed package without one has been stripped of what would compare its
         * files, and no flag makes that acceptable (an unsigned test package has no map and no signature) */
        if (find_entry( L"AppxSignature.p7x" )) return fail( L"the package is signed but has no block map" );
        return 0;
    }
    have_blockmap = TRUE;
    if (entry->size > MAX_BLOCKMAP_SIZE) return fail( L"the block map is too large" );
    if (!(data = read_entry( entry ))) return 1;
    if (!(global = GlobalAlloc( GMEM_MOVEABLE, entry->size ))) { free( data ); return fail( L"out of memory" ); }
    memcpy( GlobalLock( global ), data, entry->size );
    GlobalUnlock( global );
    free( data );
    if (FAILED(CreateStreamOnHGlobal( global, TRUE, &stream ))) { GlobalFree( global ); return fail( L"out of memory" ); }
    if (FAILED(CreateXmlReader( &IID_IXmlReader, (void **)&reader, NULL )) ||
        FAILED(IXmlReader_SetProperty( reader, XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit )) ||
        FAILED(IXmlReader_SetProperty( reader, XmlReaderProperty_MaxElementDepth, 8 )) ||
        FAILED(IXmlReader_SetInput( reader, (IUnknown *)stream )))
    {
        fail( L"cannot read the block map" );
        goto done;
    }
    while (IXmlReader_Read( reader, &type ) == S_OK)
    {
        const WCHAR *name;
        WCHAR text[WEX_RECORD_REL_PATH_MAX * 3 + 1], decoded[WEX_RECORD_REL_PATH_MAX + 1];

        if (type != XmlNodeType_Element || FAILED(IXmlReader_GetLocalName( reader, &name, NULL ))) continue;
        if (!wcscmp( name, L"File" ))
        {
            WCHAR size_text[32], *end;

            if (!get_attribute( reader, L"Name", text, ARRAY_SIZE(text) ) || !block_name( text, decoded ) ||
                !get_attribute( reader, L"Size", size_text, ARRAY_SIZE(size_text) ))
            {
                fail( L"the block map has a file without a usable name or size" );
                goto done;
            }
            if (block_file_count >= MAX_ENTRIES)
            {
                fail( L"the block map lists too many files" );
                goto done;
            }
            if (block_file_count == capacity)
            {
                void *tmp = realloc( block_files, (capacity = capacity ? capacity * 2 : 64) * sizeof(*block_files) );
                if (!tmp) { fail( L"out of memory" ); goto done; }
                block_files = tmp;
            }
            current = &block_files[block_file_count++];
            memset( current, 0, sizeof(*current) );
            wcscpy( current->name, decoded );
            current->size = _wcstoui64( size_text, &end, 10 );
            if (!size_text[0] || *end)
            {
                fail( L"the block map has a file without a usable size" );
                goto done;
            }
        }
        else if (!wcscmp( name, L"Block" ))
        {
            BYTE hash[32];
            DWORD len = sizeof(hash);
            void *tmp;

            if (!current || !get_attribute( reader, L"Hash", text, ARRAY_SIZE(text) ) ||
                !CryptStringToBinaryW( text, 0, CRYPT_STRING_BASE64, hash, &len, NULL, NULL ) || len != sizeof(hash) ||
                block_total >= MAX_BLOCKS)
            {
                fail( L"the block map has a block that is not usable" );
                goto done;
            }
            if (!(tmp = realloc( current->hashes, (current->blocks + 1) * sizeof(*current->hashes) )))
            {
                fail( L"out of memory" );
                goto done;
            }
            current->hashes = tmp;
            memcpy( current->hashes[current->blocks++], hash, sizeof(hash) );
            block_total++;
        }
    }
    if (!(block_names = sort_names( block_files, sizeof(*block_files), block_file_count )))
    {
        fail( L"out of memory" );
        goto done;
    }
    for (i = 1; i < block_file_count; i++)
    {
        if (wcsicmp( block_names[i - 1], block_names[i] )) continue;
        fail( L"the block map lists %s twice", block_names[i] );
        goto done;
    }
    ret = 0;

done:
    if (reader) IXmlReader_Release( reader );
    if (stream) IStream_Release( stream );
    return ret;
}

/* the content of a file of the package is what the block map says: its size and the hash of each block */
static int check_blocks( const struct entry *entry, const BYTE *data )
{
    const struct block_file *file;
    unsigned int i;

    if (!have_blockmap || is_unlisted_member( entry->name )) return 0;
    if (!(file = find_name( block_names, block_file_count, entry->name ))) return fail( L"%s is not in the block map of the package", entry->name );
    if (file->size != entry->size || file->blocks != (entry->size + BLOCK_SIZE - 1) / BLOCK_SIZE)
        return fail( L"%s does not agree with the block map of the package (size)", entry->name );
    for (i = 0; i < file->blocks; i++)
    {
        BYTE hash[32];
        DWORD len = (DWORD)(entry->size - (ULONGLONG)i * BLOCK_SIZE < BLOCK_SIZE ? entry->size - (ULONGLONG)i * BLOCK_SIZE : BLOCK_SIZE);

        if (!sha256( data + (ULONGLONG)i * BLOCK_SIZE, len, hash ) || memcmp( hash, file->hashes[i], 32 ))
            return fail( L"%s does not agree with the block map of the package (block %u): the package changed", entry->name, i );
    }
    return 0;
}

static int extract_entry( const WCHAR *staging, const struct entry *entry )
{
    WCHAR path[MAX_PATH * 2], *p;
    DWORD written;
    HANDLE file;
    BYTE *data;
    int ret = 0;

    if (swprintf( path, ARRAY_SIZE(path), L"%s\\%s", staging, entry->name ) < 0 || wcslen( path ) >= MAX_PATH)
        return fail( L"the path of %s is too long", entry->name );
    for (p = path + wcslen( staging ) + 1; (p = wcschr( p, '\\' )); p++)
    {
        *p = 0;
        if (!CreateDirectoryW( path, NULL ) && GetLastError() != ERROR_ALREADY_EXISTS)
            return fail( L"cannot create %s (error %lu)", path, GetLastError() );
        *p = '\\';
    }
    if (!(data = read_entry( entry ))) return 1;
    if (check_blocks( entry, data ))
    {
        free( data );
        return 1;
    }
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) ret = fail( L"cannot create %s (error %lu)", path, GetLastError() );
    else
    {
        if (!WriteFile( file, data, entry->size, &written, NULL ) || written != entry->size)
            ret = fail( L"cannot write %s (error %lu)", path, GetLastError() );
        CloseHandle( file );
    }
    free( data );
    return ret;
}

static BOOL append_record( WCHAR *record, const WCHAR *format, ... )
{
    size_t len = wcslen( record );
    va_list args;
    int ret;

    va_start( args, format );
    ret = vswprintf( record + len, MAX_RECORD_CHARS - len, format, args );
    va_end( args );
    return ret >= 0;
}

/*
 * The signature of the package is judged by WinVerifyTrust, as on Windows, where the module AppxSip.dll answers for
 * packages (here appxsip.dll). The file is the handle held since the archive was mapped, so the bytes judged are the ones
 * installed. What comes back:
 *   success            signed, the chain ends in a trusted root
 *   CERT_E_UNTRUSTEDROOT  signed, by a publisher this machine does not trust
 *   TRUST_E_NOSIGNATURE   not signed
 *   TRUST_E_BAD_DIGEST, TRUST_E_CERT_SIGNATURE ...  signed, but the package or the signature is not what was signed
 *   TRUST_E_SUBJECT_FORM_UNKNOWN  not a consistent package
 */
static const WCHAR *signature_note = L"The signature of the package was not verified.";

/* revocation of the chain (as the package deployment on Windows asks for it): the answers that mean it could not be
 * found out, not that the certificate is revoked */
#define E_CERT_REVOKED            ((LONG)0x800b010c)
#define E_CERT_REVOCATION_FAILURE ((LONG)0x800b010e)
#define E_CRYPT_REVOKED           ((LONG)0x80092010)
#define E_CRYPT_NO_REVOCATION     ((LONG)0x80092012)
#define E_CRYPT_REVOCATION_OFFLINE ((LONG)0x80092013)

static BOOL revocation_unknown( LONG status )
{
    return status == E_CERT_REVOCATION_FAILURE || status == E_CRYPT_NO_REVOCATION || status == E_CRYPT_REVOCATION_OFFLINE;
}

/* the subject of application packages (appxsip.dll), and the type of the signed data that belongs to it */
static const GUID appx_subject = { 0x0ac5df4b, 0xce07, 0x4de2, { 0xb7, 0x6e, 0x23, 0xc8, 0x39, 0xa0, 0x9f, 0xd1 }};
#define SIPINFO_OBJID "1.3.6.1.4.1.311.2.1.30"

/* two distinguished names are the same name: the same attributes in the same order, with the same text whatever string
 * type holds it (a certificate authority may use printable or UTF-8 strings); the case counts. reverse: b is written the
 * other way round. */
static BOOL names_equal( const CERT_NAME_BLOB *a, const CERT_NAME_BLOB *b, BOOL reverse )
{
    CERT_NAME_INFO *x = NULL, *y = NULL;
    DWORD size, i, j;
    BOOL ret = FALSE;

    if (!CryptDecodeObjectEx( X509_ASN_ENCODING, X509_NAME, a->pbData, a->cbData, CRYPT_DECODE_ALLOC_FLAG, NULL, &x, &size ) ||
        !CryptDecodeObjectEx( X509_ASN_ENCODING, X509_NAME, b->pbData, b->cbData, CRYPT_DECODE_ALLOC_FLAG, NULL, &y, &size ))
        goto done;
    if (!x->cRDN || x->cRDN != y->cRDN) goto done;
    for (i = 0; i < x->cRDN; i++)
    {
        CERT_RDN *rdn = &y->rgRDN[reverse ? y->cRDN - 1 - i : i];

        if (x->rgRDN[i].cRDNAttr != rdn->cRDNAttr) goto done;
        for (j = 0; j < x->rgRDN[i].cRDNAttr; j++)
        {
            CERT_RDN_ATTR *p = &x->rgRDN[i].rgRDNAttr[j], *q = &rdn->rgRDNAttr[j];
            WCHAR text_p[512], text_q[512];
            DWORD len_p, len_q;

            if (!p->pszObjId || !q->pszObjId || strcmp( p->pszObjId, q->pszObjId )) goto done;
            len_p = CertRDNValueToStrW( p->dwValueType, &p->Value, text_p, ARRAY_SIZE(text_p) );
            len_q = CertRDNValueToStrW( q->dwValueType, &q->Value, text_q, ARRAY_SIZE(text_q) );
            if (len_p < 2 || len_q < 2 || len_p >= ARRAY_SIZE(text_p) || len_q >= ARRAY_SIZE(text_q) ||
                len_p != len_q || wcscmp( text_p, text_q ))
                goto done;
        }
    }
    ret = TRUE;

done:
    if (x) LocalFree( x );
    if (y) LocalFree( y );
    return ret;
}

/* whether the signer's subject is the publisher the manifest names (a text: it is made a name and the names compared, so a
 * long text cannot match by its beginning, an embedded zero does not cut it short, and spacing and quoting do not matter).
 * A manifest has the common name first ("CN=..., C=US"), which is the last part of a real certificate's name; a certificate
 * that was made from the same text may have it in the order of the text. */
static BOOL subject_is_publisher( const WCHAR *publisher, CERT_NAME_BLOB *subject )
{
    CERT_NAME_BLOB want = { 0 };
    BOOL ret = FALSE;

    if (!publisher[0] || !subject->cbData || wcslen( publisher ) >= PACKAGE_PUBLISHER_MAX_LENGTH) return FALSE;
    if (!CertStrToNameW( X509_ASN_ENCODING, publisher, CERT_X500_NAME_STR, NULL, NULL, &want.cbData, NULL ) || !want.cbData ||
        !(want.pbData = malloc( want.cbData )))
        return FALSE;
    if (CertStrToNameW( X509_ASN_ENCODING, publisher, CERT_X500_NAME_STR, NULL, want.pbData, &want.cbData, NULL ))
        ret = names_equal( &want, subject, TRUE ) || names_equal( &want, subject, FALSE );
    free( want.pbData );
    return ret;
}

/* WinVerifyTrust on the package, as a package (the subject is given, not guessed from the file: a signed program with an
 * archive behind it must not pass for a package). *signed_by_publisher is TRUE when there is a signer and it is the
 * publisher; signer is the signer's name for display ("" without one). */
static LONG verify_package( HANDLE file, const WCHAR *path, WCHAR *signer, DWORD signer_len, BOOL revocation,
                            const WCHAR *publisher, BOOL *signed_by_publisher )
{
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_FILE_INFO info = { sizeof(info) };
    WINTRUST_DATA data = { sizeof(data) };
    LONG status;

    info.pcwszFilePath = path;
    info.hFile = file;
    info.pgKnownSubject = (GUID *)&appx_subject;
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = revocation ? WTD_REVOKE_WHOLECHAIN : WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = revocation ? WTD_REVOCATION_CHECK_CHAIN : WTD_REVOCATION_CHECK_NONE;
    signer[0] = 0;
    *signed_by_publisher = FALSE;
    status = WinVerifyTrust( INVALID_HANDLE_VALUE, &action, &data );
    if (data.hWVTStateData)
    {
        CRYPT_PROVIDER_DATA *prov = WTHelperProvDataFromStateData( data.hWVTStateData );
        CRYPT_PROVIDER_SGNR *signer_info = prov ? WTHelperGetProvSignerFromChain( prov, 0, FALSE, 0 ) : NULL;
        CRYPT_PROVIDER_CERT *cert = signer_info ? WTHelperGetProvCertFromChain( signer_info, 0 ) : NULL;

        if (cert && cert->pCert)
        {
            if (!CertNameToStrW( X509_ASN_ENCODING, &cert->pCert->pCertInfo->Subject, CERT_X500_NAME_STR, signer, signer_len ))
                signer[0] = 0;
            *signed_by_publisher = subject_is_publisher( publisher, &cert->pCert->pCertInfo->Subject );
        }
        /* what was signed has to be the information of a package, however well the signature itself verifies */
        if ((status == ERROR_SUCCESS || status == CERT_E_UNTRUSTEDROOT) &&
            (!prov || !prov->pPDSip || !prov->pPDSip->psIndirectData || !prov->pPDSip->psIndirectData->Data.pszObjId ||
             strcmp( prov->pPDSip->psIndirectData->Data.pszObjId, SIPINFO_OBJID )))
            status = TRUST_E_SUBJECT_FORM_UNKNOWN;
        data.dwStateAction = WTD_STATEACTION_CLOSE;
        WinVerifyTrust( INVALID_HANDLE_VALUE, &action, &data );
    }
    else if (status == ERROR_SUCCESS || status == CERT_E_UNTRUSTEDROOT)
        status = TRUST_E_SUBJECT_FORM_UNKNOWN;
    return status;
}


/* what the signature comes to, for the install and for the installer window (query) */
enum sig_class { SIG_TRUSTED, SIG_UNTRUSTED, SIG_UNSIGNED, SIG_INVALID, SIG_INCONSISTENT, SIG_MISMATCH, SIG_REVOKED };

static const WCHAR *sig_class_name( enum sig_class sig )
{
    static const WCHAR *names[] = { L"trusted", L"untrusted", L"unsigned", L"invalid", L"inconsistent", L"mismatch", L"revoked" };
    return names[sig];
}

static enum sig_class judge_signature( HANDLE file, const WCHAR *package, const struct manifest *manifest, WCHAR *signer,
                                       DWORD signer_len, WCHAR *note, DWORD note_len, const WCHAR **problem )
{
    BOOL by_publisher;
    LONG status = verify_package( file, package, signer, signer_len, TRUE, manifest->publisher, &by_publisher );
    const WCHAR *revocation = L"";

    if (revocation_unknown( status ))
    {
        /* no revocation information, or nobody to ask: judged without it, and said so */
        revocation = L" Revocation could not be checked.";
        status = verify_package( file, package, signer, signer_len, FALSE, manifest->publisher, &by_publisher );
    }

    if (status == TRUST_E_SUBJECT_FORM_UNKNOWN)
    {
        swprintf( note, note_len, L"Signature: not checked, the members, content types and block map of the package do not agree." );
        *problem = L"the package is not consistent, its signature cannot be checked";
        return SIG_INCONSISTENT;
    }
    if (status == ERROR_SUCCESS || status == CERT_E_UNTRUSTEDROOT)
    {
        if (!by_publisher)
        {
            swprintf( note, note_len, L"Signature: the signer %s is not the publisher %s of the manifest.", signer,
                      manifest->publisher );
            *problem = L"the signer is not the publisher of the package";
            return SIG_MISMATCH;
        }
        if (status == ERROR_SUCCESS)
        {
            swprintf( note, note_len, L"Signature: valid, signed by %s (trusted).%s", signer, revocation );
            return SIG_TRUSTED;
        }
        swprintf( note, note_len, L"Signature: valid, signed by %s, a publisher this system does not trust.%s", signer, revocation );
        *problem = L"the publisher is not trusted";
        return SIG_UNTRUSTED;
    }
    if (status == TRUST_E_NOSIGNATURE)
    {
        swprintf( note, note_len, L"Signature: none, the package is not signed." );
        *problem = L"the package is not signed";
        return SIG_UNSIGNED;
    }
    if (status == E_CERT_REVOKED || status == E_CRYPT_REVOKED)
    {
        swprintf( note, note_len, L"Signature: valid, but the certificate of %s was revoked.", signer );
        *problem = L"the certificate of the publisher was revoked";
        return SIG_REVOKED;
    }
    swprintf( note, note_len, L"Signature: invalid (%08lx), the package or its signature was changed.", (ULONG)status );
    *problem = L"the signature is not valid";
    return SIG_INVALID;
}

static int check_signature( HANDLE file, const WCHAR *package, const struct manifest *manifest, BOOL development )
{
    static WCHAR note[512];
    WCHAR signer[256];
    const WCHAR *problem = NULL;

    judge_signature( file, package, manifest, signer, ARRAY_SIZE(signer), note, ARRAY_SIZE(note), &problem );
    signature_note = note;
    if (problem && !development)
        return fail( L"%s: %s (--development installs it anyway)", package, problem );
    return 0;
}

/* the one full-name grammar, the header's (the server and the broker use it too) */
static BOOL valid_full_name( const WCHAR *name )
{
    struct wex_record_field field = { name, wcslen( name ) };

    return wex_record_valid_full_name( &field );
}

struct version   /* an installed package that has the family of another, and is not that one */
{
    WCHAR     full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    ULONGLONG number;
};

#define MAX_VERSIONS 16   /* there is one, or a few that were installed when they did not replace each other */

static BOOL parse_full_name( const WCHAR *full_name, BYTE *buffer, UINT32 size )
{
    return !PackageIdFromFullName( full_name, PACKAGE_INFORMATION_BASIC, &size, buffer );
}

static BOOL same_part( const WCHAR *a, const WCHAR *b )
{
    return !wcsicmp( a ? a : L"", b ? b : L"" );
}

/* the record of a package in a catalog; staged: of one that is only staged */
static BOOL get_record_path( WCHAR *path, unsigned int size, const WCHAR *catalog, const WCHAR *full_name, BOOL staged )
{
    return swprintf( path, size, staged ? L"%s%s.wexstaged" : L"%s%s.wexappx", catalog, full_name ) > 0;
}

static BOOL has_record( const WCHAR *catalog, const WCHAR *full_name, BOOL staged )
{
    WCHAR path[MAX_PATH];

    return get_record_path( path, ARRAY_SIZE(path), catalog, full_name, staged ) &&
           GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES;
}

static void delete_staged_record( const WCHAR *catalog, const WCHAR *full_name )
{
    WCHAR path[MAX_PATH];

    if (get_record_path( path, ARRAY_SIZE(path), catalog, full_name, TRUE )) DeleteFileW( path );
}

/* the text of a record, with a NUL behind it, when it is a good one; the caller frees it */
static WCHAR *load_record( const WCHAR *catalog, const WCHAR *full_name, BOOL staged )
{
    struct wex_record_field name = record_field( full_name ), root, root_rel;
    WCHAR path[MAX_PATH], *text = NULL;
    LARGE_INTEGER size;
    DWORD read = 0;
    HANDLE file;

    if (!get_record_path( path, ARRAY_SIZE(path), catalog, full_name, staged )) return NULL;
    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx( file, &size ) && size.QuadPart > 0 && size.QuadPart <= WEX_RECORD_MAX_BYTES && !(size.QuadPart & 1) &&
        (text = calloc( size.QuadPart / sizeof(WCHAR) + 1, sizeof(WCHAR) )) &&
        (!ReadFile( file, text, size.QuadPart, &read, NULL ) || read != size.QuadPart ||
         !wex_record_check( text, read / sizeof(WCHAR), &name, &root, &root_rel )))
    {
        free( text );
        text = NULL;
    }
    CloseHandle( file );
    return text;
}

/* does the record of one package say that it takes the place of the other? */
static BOOL package_replaces( const WCHAR *catalog, const WCHAR *full_name, const WCHAR *other )
{
    struct wex_record_field field = record_field( other );
    WCHAR *text = load_record( catalog, full_name, FALSE );
    BOOL ret = text && wex_record_replaces( text, wcslen( text ), &field );

    free( text );
    return ret;
}

/* the test build stops at these places, as a power cut would, or waits until C:\staged\go is there (tests/uwp/staged) */
#ifdef WEXAPPX_TEST_STOP
static void step( int number )
{
    const WCHAR *stop = _wgetenv( L"WEXAPPX_STOP" ), *wait = _wgetenv( L"WEXAPPX_WAIT" );
    int i;

    if (stop && _wtoi( stop ) == number) TerminateProcess( GetCurrentProcess(), 99 );
    if (!wait || _wtoi( wait ) != number) return;
    CloseHandle( CreateFileW( L"C:\\staged\\waiting", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL ) );
    for (i = 0; i < 600 && GetFileAttributesW( L"C:\\staged\\go" ) == INVALID_FILE_ATTRIBUTES; i++) Sleep( 100 );
}
#else
#define step( number )
#endif

/* Writes a record. It is on disk before it gets its name: after a crash a renamed record must never be empty or partial, since a
 * corrupt framework record stops every dependent package from starting (review N3). */
static BOOL store_record( const WCHAR *catalog, const WCHAR *full_name, BOOL staged, const WCHAR *text )
{
    WCHAR path[MAX_PATH], temp_path[MAX_PATH];
    DWORD written = 0, bytes = wcslen( text ) * sizeof(WCHAR), err;
    HANDLE file;
    BOOL ret;

    if (!get_record_path( path, ARRAY_SIZE(path), catalog, full_name, staged ) ||
        swprintf( temp_path, ARRAY_SIZE(temp_path), L"%s.%lu.tmp", catalog, GetCurrentProcessId() ) < 0)
        return FALSE;
    file = CreateFileW( temp_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    ret = WriteFile( file, text, bytes, &written, NULL ) && written == bytes && FlushFileBuffers( file );
    err = GetLastError();
    CloseHandle( file );
    step( 2 );
    if (ret && !(ret = MoveFileExW( temp_path, path, MOVEFILE_REPLACE_EXISTING ))) err = GetLastError();
    if (!ret) DeleteFileW( temp_path );
    SetLastError( err );
    return ret;
}

/* A copy of a record without the x-replaces lines and, without_dependencies, without the dependency lines. With published, the
 * package that is about to take the place of this record's: only without the lines that name it, or a package which is no longer
 * there. There is room for MAX_RECORD_CHARS. */
static WCHAR *copy_record( const WCHAR *catalog, const WCHAR *text, const WCHAR *published, BOOL without_dependencies )
{
    const WCHAR *line, *next;
    WCHAR *copy = calloc( MAX_RECORD_CHARS, sizeof(WCHAR) ), name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    size_t used = 0;

    if (!copy) return NULL;
    for (line = text; *line; line = next)
    {
        const WCHAR *end = wcschr( line, '\n' );

        if (!end) break;
        next = end + 1;
        if (without_dependencies && !wcsncmp( line, L"dependency\t", 11 )) continue;
        if (!wcsncmp( line, L"x-replaces\t", 11 ))
        {
            if (!published || end - line - 11 >= ARRAY_SIZE(name)) continue;
            lstrcpynW( name, line + 11, end - line - 11 + 1 );
            if (!wcsicmp( name, published ) || !has_record( catalog, name, FALSE )) continue;
        }
        if (used + (next - line) >= MAX_RECORD_CHARS)
        {
            free( copy );
            return NULL;
        }
        memcpy( copy + used, line, (next - line) * sizeof(WCHAR) );
        used += next - line;
    }
    return copy;
}

/* The other packages in the catalog with the name, the publisher and the resource id of full_name; *number is its version */
static unsigned int find_versions( const WCHAR *catalog, const WCHAR *full_name, struct version *found, ULONGLONG *number )
{
    BYTE buffer[sizeof(PACKAGE_ID) + sizeof(WCHAR) * (PACKAGE_FULL_NAME_MAX_LENGTH + 32)], other[sizeof(buffer)];
    const PACKAGE_ID *id = (const PACKAGE_ID *)buffer, *other_id = (const PACKAGE_ID *)other;
    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW data;
    unsigned int count = 0;
    HANDLE find;

    *number = 0;
    if (!parse_full_name( full_name, buffer, sizeof(buffer) )) return 0;
    *number = id->version.Version;
    if (swprintf( pattern, ARRAY_SIZE(pattern), L"%s%s_*.wexappx", catalog, id->name ) < 0) return 0;
    if ((find = FindFirstFileW( pattern, &data )) == INVALID_HANDLE_VALUE) return 0;
    do
    {
        size_t len = wcslen( data.cFileName );

        if (len <= 8 || len - 8 > PACKAGE_FULL_NAME_MAX_LENGTH || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        data.cFileName[len - 8] = 0;
        if (!valid_full_name( data.cFileName ) || !wcsicmp( data.cFileName, full_name )) continue;
        if (!parse_full_name( data.cFileName, other, sizeof(other) ) || !same_part( id->name, other_id->name ) ||
            !same_part( id->publisherId, other_id->publisherId ) || !same_part( id->resourceId, other_id->resourceId )) continue;
        wcscpy( found[count].full_name, data.cFileName );
        found[count].number = other_id->version.Version;
        count++;
    } while (count < MAX_VERSIONS && FindNextFileW( find, &data ));
    FindClose( find );
    return count;
}

/* a line of the query file: one line, no control characters (the values come from an untrusted package) */
static void query_line( HANDLE out, const WCHAR *key, const WCHAR *value )
{
    WCHAR line[1024];
    DWORD written, n, i;

    n = swprintf( line, ARRAY_SIZE(line) - 2, L"%s=%.600s", key, value );
    for (i = 0; i < n; i++) if (line[i] < 0x20) line[i] = ' ';
    line[n++] = '\n';
    WriteFile( out, line, n * sizeof(WCHAR), &written, NULL );
}

/*
 * wexappx query PACKAGE RESULT: what the installer window shows, written to the file RESULT as UTF-16 lines key=value
 * (state: trusted, untrusted, unsigned, invalid, inconsistent, mismatch, revoked; name, display, publisher, signer,
 * version, problem, note, one line missing=NAME version VERSION for each dependency that is not installed, and when this user
 * has the package in some version, installed=VERSION and relation: older, newer, same, or other for the same version for
 * another processor). Installs nothing and changes nothing but RESULT.
 */
static int query( const WCHAR *package, const WCHAR *result )
{
    WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1], signer[256], note[512];
    const WCHAR *problem = L"";
    struct manifest manifest;
    struct entry *entry;
    LARGE_INTEGER size;
    HANDLE file, mapping, out;
    BYTE *data;
    enum sig_class sig;
    static const BYTE bom[2] = { 0xff, 0xfe };
    WCHAR resolved[PACKAGE_FULL_NAME_MAX_LENGTH + 1], missing[512], catalog[MAX_PATH];
    ULONGLONG number;
    unsigned int i;
    DWORD written;

    memset( &manifest, 0, sizeof(manifest) );
    file = CreateFileW( package, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return fail( L"cannot open %s (error %lu)", package, GetLastError() );
    if (!GetFileSizeEx( file, &size ) || !size.QuadPart || size.QuadPart > MAX_ARCHIVE_SIZE)
        return fail( L"%s is empty or too large", package );
    archive_size = size.QuadPart;
    mapping = CreateFileMappingW( file, NULL, PAGE_READONLY, 0, 0, NULL );
    if (!mapping || !(archive = MapViewOfFile( mapping, FILE_MAP_READ, 0, 0, 0 )))
        return fail( L"cannot read %s (error %lu)", package, GetLastError() );
    if (read_directory()) return 1;
    if (!(entry = find_entry( L"AppxManifest.xml" ))) return fail( L"the archive has no AppxManifest.xml" );
    if (entry->size > MAX_MANIFEST_SIZE) return fail( L"the manifest is too large" );
    if (!(data = read_entry( entry ))) return 1;
    if (parse_manifest( data, entry->size, &manifest )) return 1;
    free( data );
    if (get_full_name( &manifest, full_name )) return 1;
    sig = judge_signature( file, package, &manifest, signer, ARRAY_SIZE(signer), note, ARRAY_SIZE(note), &problem );

    out = CreateFileW( result, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    if (out == INVALID_HANDLE_VALUE) return fail( L"cannot write %s (error %lu)", result, GetLastError() );
    WriteFile( out, bom, sizeof(bom), &written, NULL );
    query_line( out, L"state", sig_class_name( sig ) );
    query_line( out, L"name", manifest.name );
    query_line( out, L"display", manifest.display );
    query_line( out, L"publisher", manifest.publisher );
    query_line( out, L"signer", signer );
    query_line( out, L"version", manifest.version );
    query_line( out, L"problem", problem );
    query_line( out, L"note", note );
    for (i = 0; i < manifest.dep_count; i++)
    {
        if (resolve_dependency( &manifest, &manifest.deps[i], resolved, ARRAY_SIZE(resolved) )) continue;
        swprintf( missing, ARRAY_SIZE(missing), L"%s version %s", manifest.deps[i].name, manifest.deps[i].min_version );
        query_line( out, L"missing", missing );
    }
    if (get_catalog_dir( catalog, ARRAY_SIZE(catalog), FALSE ) && !manifest.framework &&
        swprintf( missing, ARRAY_SIZE(missing), L"%s%s.wexappx", catalog, full_name ) > 0)
    {
        struct version versions[MAX_VERSIONS], *highest = NULL;
        unsigned int count = find_versions( catalog, full_name, versions, &number );

        /* not one whose place another one has taken, while it is still there */
        for (i = 0; i < count; i++)
        {
            unsigned int j;

            for (j = 0; j < count && (j == i || !package_replaces( catalog, versions[j].full_name, versions[i].full_name )); j++) ;
            if (j < count || package_replaces( catalog, full_name, versions[i].full_name )) continue;
            if (!highest || versions[i].number > highest->number) highest = &versions[i];
        }
        if (GetFileAttributesW( missing ) != INVALID_FILE_ATTRIBUTES && (!highest || highest->number <= number))
        {
            query_line( out, L"installed", manifest.version );
            query_line( out, L"relation", L"same" );
        }
        else if (highest)
        {
            swprintf( missing, ARRAY_SIZE(missing), L"%u.%u.%u.%u", (UINT)(highest->number >> 48), (UINT)(highest->number >> 32) & 0xffff,
                      (UINT)(highest->number >> 16) & 0xffff, (UINT)highest->number & 0xffff );
            query_line( out, L"installed", missing );
            query_line( out, L"relation", highest->number < number ? L"older" : highest->number > number ? L"newer" : L"other" );
        }
    }
    CloseHandle( out );
    return 0;
}

/* a handle of the process when it is one of the package */
static HANDLE open_package_process( DWORD pid, const WCHAR *full_name )
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    UINT32 length = ARRAY_SIZE(name);
    HANDLE process;

    /* a command that the application itself has started has its package as well */
    if (pid == GetCurrentProcessId()) return NULL;
    if (!(process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid ))) return NULL;
    if (!GetPackageFullName( process, &length, name ) && !wcsicmp( name, full_name )) return process;
    CloseHandle( process );
    return NULL;
}

/* The processes of a package end with its removal, as on Windows: they have the files open, which would stay behind. The
 * full-trust programs of a package are its processes too. FALSE if one of them is still there. */
static BOOL end_package_processes( const WCHAR *full_name )
{
    DWORD pids[8192], size, i;
    unsigned int pass, found = 1;
    BOOL ended = TRUE;

    /* again until none is found: one that is ending may have started another */
    for (pass = 0; pass < 5 && found && ended; pass++)
    {
        found = 0;
        if (!K32EnumProcesses( pids, sizeof(pids), &size )) return FALSE;
        for (i = 0; i < size / sizeof(*pids); i++)
        {
            HANDLE process = open_package_process( pids[i], full_name ), handle;

            if (!process) continue;
            /* the number can belong to another process by now, but not while the first handle is open */
            if ((handle = OpenProcess( PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pids[i] )))
            {
                found++;
                TerminateProcess( handle, 1 );
                if (WaitForSingleObject( handle, 10000 ) != WAIT_OBJECT_0) ended = FALSE;
                CloseHandle( handle );
            }
            else if (GetLastError() != ERROR_INVALID_PARAMETER) ended = FALSE;
            CloseHandle( process );
        }
    }
    return ended && !found;
}

static BYTE *read_small_file( const WCHAR *path, DWORD max, DWORD *size )
{
    HANDLE file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    BYTE *data = NULL;
    DWORD read = 0;

    if (file == INVALID_HANDLE_VALUE) return NULL;
    *size = GetFileSize( file, NULL );
    if (*size && *size <= max && (data = malloc( *size )) && (!ReadFile( file, data, *size, &read, NULL ) || read != *size))
    {
        free( data );
        data = NULL;
    }
    CloseHandle( file );
    return data;
}

/* TRUE as well when that cannot be said */
static BOOL package_is_running( const WCHAR *full_name )
{
    DWORD pids[8192], size, i;
    HANDLE process;

    if (!K32EnumProcesses( pids, sizeof(pids), &size )) return TRUE;
    for (i = 0; i < size / sizeof(*pids); i++)
    {
        if (!(process = open_package_process( pids[i], full_name ))) continue;
        CloseHandle( process );
        return TRUE;
    }
    return FALSE;
}

/* An installation leaves the programs of the package alone, as on Windows, and says which package is in use; with end they are
 * ended (DeploymentOptions_ForceApplicationShutdown). */
static int close_programs( const WCHAR *full_name, BOOL end )
{
    DWORD pids[8192], size, i;
    HANDLE process;

    if (!K32EnumProcesses( pids, sizeof(pids), &size ))
    {
        fail( L"it is not known whether %s is running (error %lu)", full_name, GetLastError() );
        return ERROR_PACKAGES_IN_USE;
    }
    for (i = 0; i < size / sizeof(*pids); i++)
    {
        if (!(process = open_package_process( pids[i], full_name ))) continue;
        CloseHandle( process );
        if (end && end_package_processes( full_name )) return 0;
        fail( end ? L"a program of %s could not be ended" : L"%s is running, close it first", full_name );
        return ERROR_PACKAGES_IN_USE;
    }
    return 0;
}

/* does the archive have every file below DIR, which is TARGET or a directory in it */
static BOOL no_other_files( const WCHAR *target, const WCHAR *dir )
{
    WCHAR path[MAX_PATH * 2];
    WIN32_FIND_DATAW data;
    BOOL ret = TRUE;
    HANDLE find;

    if (swprintf( path, ARRAY_SIZE(path), L"%s\\*", dir ) < 0) return FALSE;
    if ((find = FindFirstFileW( path, &data )) == INVALID_HANDLE_VALUE) return FALSE;
    do
    {
        if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
        if (swprintf( path, ARRAY_SIZE(path), L"%s\\%s", dir, data.cFileName ) < 0) ret = FALSE;
        else if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ret = no_other_files( target, path );
        else ret = find_entry( path + wcslen( target ) + 1 ) != NULL;
    } while (ret && FindNextFileW( find, &data ));
    FindClose( find );
    return ret;
}

/* Is the installed package this one? The block map has the hashes of the files; a package without one is compared whole, in both
 * directions: one that only lacks a file is another package. */
static BOOL same_contents( const WCHAR *target )
{
    const struct entry *map = find_entry( L"AppxBlockMap.xml" );
    WCHAR path[MAX_PATH];
    LARGE_INTEGER size;
    unsigned int i;
    BOOL same = TRUE;

    for (i = 0; i < entry_count && same; i++)
    {
        BYTE *data, *installed = NULL;
        DWORD read = 0;
        HANDLE file;

        if (map && &entries[i] != map) continue;
        if (swprintf( path, ARRAY_SIZE(path), L"%s\\%s", target, entries[i].name ) < 0) return FALSE;
        file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL );
        if (file == INVALID_HANDLE_VALUE) return FALSE;
        same = GetFileSizeEx( file, &size ) && size.QuadPart == entries[i].size && (installed = malloc( entries[i].size + 1 )) &&
               ReadFile( file, installed, entries[i].size, &read, NULL ) && read == entries[i].size;
        CloseHandle( file );
        if (same && (data = read_entry( &entries[i] )))
        {
            same = !memcmp( data, installed, read );
            free( data );
        }
        else same = FALSE;
        free( installed );
    }
    return same && (map || no_other_files( target, target ));
}

static void print_installed( const WCHAR *full_name, const struct manifest *manifest )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    const WCHAR *first = wcschr( full_name, '_' ), *last = wcsrchr( full_name, '_' );
    unsigned int i;

    wprintf( L"Installed %s\n", full_name );
    wprintf( L"%s\n", signature_note );
    swprintf( family, ARRAY_SIZE(family), L"%.*s%s", (int)(first - full_name), full_name, last );
    for (i = 0; i < manifest->app_count; i++) wprintf( L"Application: %s!%s\n", family, manifest->apps[i].id );
}

static int uninstall( const WCHAR *full_name, BOOL machine );

/* One installation or removal of this user after the other, until this program ends: an installation would take the files of
 * another one, or of a removal that is not over, for what an earlier removal left behind. FALSE when it is still held after
 * that time. */
static BOOL lock_installations( DWORD timeout )
{
    HANDLE mutex = CreateMutexW( NULL, FALSE, L"Local\\WexAppxInstall" );

    return !mutex || WaitForSingleObject( mutex, timeout ) != WAIT_TIMEOUT;
}

/* the full names of the records in a catalog; the array is allocated, the caller frees it. FALSE when it cannot be read. */
static BOOL catalog_names( const WCHAR *catalog, BOOL staged, WCHAR (**names)[PACKAGE_FULL_NAME_MAX_LENGTH + 1], unsigned int *count )
{
    const WCHAR *suffix = staged ? L".wexstaged" : L".wexappx";
    const size_t suffix_len = wcslen( suffix );
    unsigned int size = 0;
    WCHAR pattern[MAX_PATH];
    WIN32_FIND_DATAW data;
    BOOL ret = TRUE;
    HANDLE find;

    *names = NULL;
    *count = 0;
    if (swprintf( pattern, ARRAY_SIZE(pattern), L"%s*%s", catalog, suffix ) < 0) return FALSE;
    if ((find = FindFirstFileW( pattern, &data )) == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
    do
    {
        size_t len = wcslen( data.cFileName );

        if (len <= suffix_len || len - suffix_len > PACKAGE_FULL_NAME_MAX_LENGTH) continue;
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || wcsicmp( data.cFileName + len - suffix_len, suffix )) continue;
        data.cFileName[len - suffix_len] = 0;
        if (!valid_full_name( data.cFileName )) continue;
        if (*count == size)
        {
            void *more = realloc( *names, (size = size ? size * 2 : 32) * sizeof(**names) );

            if (!more)
            {
                ret = FALSE;
                break;
            }
            *names = more;
        }
        wcscpy( (*names)[(*count)++], data.cFileName );
    } while (FindNextFileW( find, &data ));
    if (ret) ret = GetLastError() == ERROR_NO_MORE_FILES;
    FindClose( find );
    return ret;
}

static BOOL same_family( const WCHAR *a, const WCHAR *b )
{
    struct wex_record_field field_a = record_field( a ), field_b = record_field( b );

    return wex_record_same_family( &field_a, &field_b );
}

/* Leaves out the packages whose place another one of the catalog has taken (wex_record_pick has the rule); returns the number
 * that is left. */
static unsigned int drop_replaced( const WCHAR *catalog, WCHAR (*names)[PACKAGE_FULL_NAME_MAX_LENGTH + 1], unsigned int count )
{
    unsigned int i, j, left = 0;
    BYTE *replaced = calloc( count + 1, 1 );

    if (!replaced) return count;
    for (i = 0; i < count; i++)
        for (j = 0; j < count; j++)
            if (j != i && same_family( names[i], names[j] ) && package_replaces( catalog, names[i], names[j] )) replaced[j] = 1;
    for (i = 0; i < count; i++)
    {
        /* all of a family: they name each other, and none is left out */
        for (j = 0; replaced[i] && j < count; j++) if (!(replaced[j] & 1) && same_family( names[i], names[j] )) break;
        if (replaced[i] && j == count) replaced[i] = 3;
    }
    for (i = 0; i < count; i++)
    {
        if (replaced[i] == 1) continue;
        if (left != i) wcscpy( names[left], names[i] );
        left++;
    }
    free( replaced );
    return left;
}

/* Takes away what an update or a registration has left behind that was cut off after the new record had its name: the versions
 * whose place it took, and its staged record. Nobody has asked for it now, so no program ends for it: while one of the old
 * version runs, that version stays, and the next run comes back to it. Only with full_name, whose programs the caller is asked
 * to end, the old versions of that family go with their programs. With the lock held. */
static void finish_updates( BOOL machine, const WCHAR *full_name )
{
    WCHAR catalog[MAX_PATH], (*names)[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    unsigned int count, i, j;

    if (!get_catalog_dir( catalog, ARRAY_SIZE(catalog), machine )) return;
    catalog_names( catalog, FALSE, &names, &count );
    for (i = 0; i < count; i++)
    {
        BOOL end = full_name && same_family( names[i], full_name );

        if (has_record( catalog, names[i], TRUE )) delete_staged_record( catalog, names[i] );   /* it is the registered one */
        for (j = 0; j < count; j++)
        {
            if (j == i || !same_family( names[i], names[j] ) || !has_record( catalog, names[j], FALSE )) continue;
            if (!package_replaces( catalog, names[i], names[j] ) || package_replaces( catalog, names[j], names[i] )) continue;
            if (end || !package_is_running( names[j] )) uninstall( names[j], machine );
        }
    }
    free( names );
}

/* Takes away the staged versions of the family of a package, except one (or NULL). There is one at most: a newer one takes
 * its place, and it goes when a version is registered or the installed one is removed (measured on Windows 10 22H2). */
static void remove_staged( const WCHAR *catalog, const WCHAR *store, const WCHAR *family_of, const WCHAR *except )
{
    WCHAR target[MAX_PATH], (*names)[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    unsigned int count, i;

    catalog_names( catalog, TRUE, &names, &count );
    for (i = 0; i < count; i++)
    {
        if (!same_family( names[i], family_of ) || (except && !wcsicmp( names[i], except ))) continue;
        delete_staged_record( catalog, names[i] );
        if (!has_record( catalog, names[i], FALSE ) && swprintf( target, ARRAY_SIZE(target), L"%s%s", store, names[i] ) >= 0)
            remove_tree( target );
    }
    free( names );
}

/* the staged version of the family that is higher than this one */
static BOOL higher_is_staged( const WCHAR *catalog, const WCHAR *full_name, ULONGLONG number, WCHAR *found )
{
    BYTE buffer[sizeof(PACKAGE_ID) + sizeof(WCHAR) * (PACKAGE_FULL_NAME_MAX_LENGTH + 32)];
    WCHAR (*names)[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    unsigned int count, i;
    BOOL ret = FALSE;

    catalog_names( catalog, TRUE, &names, &count );
    for (i = 0; i < count && !ret; i++)
    {
        ret = same_family( names[i], full_name ) && parse_full_name( names[i], buffer, sizeof(buffer) ) &&
              ((const PACKAGE_ID *)buffer)->version.Version > number;
        if (ret) wcscpy( found, names[i] );
    }
    free( names );
    return ret;
}

/* A package that was installed for every user is no longer only staged for this one (ProvisionPackageForAllUsersAsync after
 * StagePackageAsync). The elevated copy leaves the user's things alone, so the user's own run does it. */
static void remove_provisioned(void)
{
    WCHAR store[MAX_PATH], catalog[MAX_PATH], machine_catalog[MAX_PATH], (*names)[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    unsigned int count, i;

    if (!get_store_dir( store, ARRAY_SIZE(store), FALSE ) || !get_catalog_dir( catalog, ARRAY_SIZE(catalog), FALSE ) ||
        !get_catalog_dir( machine_catalog, ARRAY_SIZE(machine_catalog), TRUE ))
        return;
    lock_installations( INFINITE );
    catalog_names( catalog, TRUE, &names, &count );
    for (i = 0; i < count; i++) if (has_record( machine_catalog, names[i], FALSE )) remove_staged( catalog, store, names[i], NULL );
    free( names );
}

/* may the package with this version take the place of the others? 0, or the error of the deployment */
static int check_versions( const struct version *versions, unsigned int count, ULONGLONG number, BOOL any_version, BOOL end_programs )
{
    unsigned int i;
    int ret;

    for (i = 0; i < count; i++)
    {
        if (versions[i].number > number && !any_version)
        {
            fail( L"a higher version of this package is already installed: %s", versions[i].full_name );
            return ERROR_INSTALL_PACKAGE_DOWNGRADE;
        }
        if (versions[i].number == number)
        {
            fail( L"this version is already installed for another processor: %s, remove it first", versions[i].full_name );
            return ERROR_INSTALL_RESOLVE_DEPENDENCY_FAILED;
        }
        if (!end_programs && (ret = close_programs( versions[i].full_name, FALSE ))) return ret;
    }
    return 0;
}

/* Makes full_name the registered package in the place of the others: TEXT is its record, without x-replaces lines. After it the
 * others only have to be taken away. */
static BOOL publish_record( const WCHAR *catalog, const WCHAR *full_name, const WCHAR *text, const struct version *versions,
                            unsigned int count )
{
    struct wex_record_field name = record_field( full_name ), root, root_rel;
    WCHAR *copy, *old;
    unsigned int i;
    BOOL ret = FALSE;

    /* Two packages must not name each other: version 2 has taken the place of version 1 once, and version 1 comes back
     * (--any-version), or is still there, because a program of it ran until now. So the old records forget it first, and what is
     * gone. */
    for (i = 0; i < count; i++)
    {
        if (!(old = load_record( catalog, versions[i].full_name, FALSE ))) continue;   /* it replaces nobody */
        copy = copy_record( catalog, old, full_name, FALSE );
        ret = copy && (!wcscmp( copy, old ) || store_record( catalog, versions[i].full_name, FALSE, copy ));
        free( copy );
        free( old );
        if (!ret) return FALSE;
    }
    step( 1 );
    if (!(copy = copy_record( catalog, text, NULL, FALSE ))) return FALSE;
    ret = TRUE;
    for (i = 0; i < count && ret; i++) ret = append_record( copy, L"x-replaces\t%s\n", versions[i].full_name );
    ret = ret && wex_record_check( copy, wcslen( copy ), &name, &root, &root_rel ) &&
          store_record( catalog, full_name, FALSE, copy );      /* the step that counts */
    step( 3 );
    free( copy );
    return ret;
}

/* what installations that were cut off have written; with the lock held there is no other one */
static void remove_staging( const WCHAR *store )
{
    WCHAR path[MAX_PATH];
    WIN32_FIND_DATAW data;
    HANDLE find;

    if (swprintf( path, ARRAY_SIZE(path), L"%s.staging-*", store ) < 0) return;
    if ((find = FindFirstFileW( path, &data )) == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (swprintf( path, ARRAY_SIZE(path), L"%s%s", store, data.cFileName ) >= 0) remove_tree( path );
    } while (FindNextFileW( find, &data ));
    FindClose( find );
}

enum install_flags
{
    INSTALL_DEVELOPMENT  = 0x01,   /* whatever the signature is */
    INSTALL_MACHINE      = 0x02,   /* for every user */
    INSTALL_ANY_VERSION  = 0x04,   /* also in the place of a higher version (DeploymentOptions_ForceUpdateFromAnyVersion) */
    INSTALL_END_PROGRAMS = 0x08,   /* the programs of the package are ended (DeploymentOptions_ForceApplicationShutdown) */
    INSTALL_BESIDE       = 0x10,   /* an application's package is staged only; other versions stay and may run (StagePackageAsync) */
};

/* The versions whose place another one has taken. What is not gone after this goes with a later run (finish_updates): so does a
 * version of which a program was started after the last look and before the step that counts, when nobody has asked for the end
 * of the programs. */
static void remove_versions( const struct version *versions, unsigned int count, BOOL machine, BOOL end_programs )
{
    unsigned int i;

    for (i = 0; i < count; i++)
    {
        if (!end_programs && package_is_running( versions[i].full_name ))
        {
            wprintf( L"%s is running and goes later\n", versions[i].full_name );
            continue;
        }
        if (uninstall( versions[i].full_name, machine )) fail( L"%s is still there beside it", versions[i].full_name );
        step( 5 );
    }
}

/* 0, or the error of the deployment (1 when there is none for it) */
static int install( const WCHAR *package, unsigned int flags )
{
    WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1], store[MAX_PATH], catalog[MAX_PATH];
    WCHAR staging[MAX_PATH], target[MAX_PATH], *record = NULL;
    struct manifest manifest;
    struct entry *entry;
    LARGE_INTEGER size;
    HANDLE file, mapping;
    BYTE *data;
    unsigned int i;
    WCHAR resolved[MAX_DEPENDENCIES][PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    BOOL machine = !!(flags & INSTALL_MACHINE), end_programs = !!(flags & INSTALL_END_PROGRAMS), stage_only, have_files = FALSE;
    struct version versions[MAX_VERSIONS];
    unsigned int version_count = 0;
    ULONGLONG number;
    int ret = 1;

    memset( &manifest, 0, sizeof(manifest) );
    file = CreateFileW( package, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return fail( L"cannot open %s (error %lu)", package, GetLastError() );
    if (!GetFileSizeEx( file, &size ) || !size.QuadPart || size.QuadPart > MAX_ARCHIVE_SIZE)
    {
        CloseHandle( file );
        return fail( L"%s is empty or too large", package );
    }
    archive_size = size.QuadPart;
    mapping = CreateFileMappingW( file, NULL, PAGE_READONLY, 0, 0, NULL );
    /* the file stays open until the program ends and the signature is checked on this handle. The share mode keeps other
     * Windows programs from writing to it; a program of the host system ignores share modes, so the bytes behind the mapping
     * can still change between the check and the extraction (KNOWN_BUGS B68: the block map's hashes are not yet compared). */
    if (!mapping || !(archive = MapViewOfFile( mapping, FILE_MAP_READ, 0, 0, 0 )))
        return fail( L"cannot read %s (error %lu)", package, GetLastError() );

    /* everything is checked before anything is written */
    if (machine && !package_is_frozen_file( package, archive, archive_size ))
        return fail( L"%s is not the file the elevation broker froze when the consent was given", package );
    if (read_directory()) return 1;
    if (load_blockmap()) return 1;   /* a package without one (an unsigned test package) is not compared */
    if (!(entry = find_entry( L"AppxManifest.xml" ))) return fail( L"the archive has no AppxManifest.xml" );
    if (entry->size > MAX_MANIFEST_SIZE) return fail( L"the manifest is too large" );
    if (!(data = read_entry( entry ))) return 1;
    if (parse_manifest( data, entry->size, &manifest )) return 1;
    free( data );
    if (get_full_name( &manifest, full_name )) return 1;
    if (check_signature( file, package, &manifest, !!(flags & INSTALL_DEVELOPMENT) )) return 1;
    /* every dependency has to be installed (a framework package is installed before the packages that need it) */
    for (i = 0; i < manifest.dep_count; i++)
        if (!resolve_dependency( &manifest, &manifest.deps[i], resolved[i], ARRAY_SIZE(resolved[i]) ))
            return fail( L"the package depends on %s (version %s or later), which is not installed; install that package first, "
                         L"from its own file", manifest.deps[i].name, manifest.deps[i].min_version );

    if (!get_store_dir( store, ARRAY_SIZE(store), machine ))
        return fail( machine ? L"no package directory on drive C: (Program Files\\WindowsApps)" : L"no per-user package directory on drive C:" );
    if (!get_catalog_dir( catalog, ARRAY_SIZE(catalog), machine ))
        return fail( machine ? L"the machine catalog is not known" : L"the prefix directory is not known" );
    if (machine && (!machine_dir_ready( store ) || !machine_dir_ready( catalog )))
        return fail( L"%s or %s is missing: the machine root's setup makes them (wex-setup-machine.sh --update)", store,
                     catalog );
    if (!machine)
    {
        CreateDirectoryW( catalog, NULL );
        remove_staging( store );
    }
    /* a framework stays beside its other versions and is never started: staged, it is there for the packages that need it
     * (docs/uwp/PACKAGE_UPDATES.md) */
    stage_only = (flags & INSTALL_BESIDE) && !manifest.framework;
    finish_updates( machine, end_programs ? full_name : NULL );
    step( 6 );
    /* a package for every user can use only what every user has: its dependencies are in the machine catalog too */
    for (i = 0; machine && i < manifest.dep_count; i++)
    {
        WCHAR dep_record[MAX_PATH];

        if (swprintf( dep_record, ARRAY_SIZE(dep_record), L"%s%s.wexappx", catalog, resolved[i] ) < 0 ||
            GetFileAttributesW( dep_record ) == INVALID_FILE_ATTRIBUTES)
            return fail( L"the package depends on %s, which is installed for this user only", resolved[i] );
    }
    if (swprintf( target, ARRAY_SIZE(target), L"%s%s", store, full_name ) < 0 ||
        swprintf( staging, ARRAY_SIZE(staging), L"%s.staging-%lu-%lu", store, GetCurrentProcessId(), GetTickCount() ) < 0)
        return fail( L"path too long" );
    /* the other versions of an application's package: the new one takes their place, a framework stays beside them */
    if (!manifest.framework) version_count = find_versions( catalog, full_name, versions, &number );
    if (stage_only)
    {
        /* what is older than the installed version is not kept, and that is no error (measured, Windows 10 22H2) */
        for (i = 0; i < version_count; i++)
        {
            if (versions[i].number < number) continue;
            wprintf( L"%s is not kept: %s is installed\n", full_name, versions[i].full_name );
            return 0;
        }
        version_count = 0;
        if (higher_is_staged( catalog, full_name, number, versions[0].full_name ))
        {
            wprintf( L"%s is not kept: %s is staged\n", full_name, versions[0].full_name );
            return 0;
        }
    }
    /* now, and not after a large package was written */
    if ((ret = check_versions( versions, version_count, number, !!(flags & INSTALL_ANY_VERSION), end_programs ))) return ret;
    if (has_record( catalog, full_name, FALSE ))
    {
        /* the same package once more is no error, another one that says it is the same is */
        if (!same_contents( target ))
        {
            fail( L"%s is already installed, and this package has other contents", full_name );
            return ERROR_PACKAGE_ALREADY_EXISTS;
        }
        if (!(flags & INSTALL_BESIDE) && (ret = close_programs( full_name, end_programs ))) return ret;
        if (version_count)   /* several are there and it takes the place of the others now */
        {
            if (!(record = load_record( catalog, full_name, FALSE )) ||
                !publish_record( catalog, full_name, record, versions, version_count ))
            {
                ret = fail( L"cannot change the catalog record (error %lu)", GetLastError() );
                goto done;
            }
        }
        print_installed( full_name, &manifest );
        goto replace;
    }
    if (has_record( catalog, full_name, TRUE ))
    {
        if (!same_contents( target ))
        {
            fail( L"%s is already staged, and this package has other contents", full_name );
            return ERROR_PACKAGE_ALREADY_EXISTS;
        }
        if (stage_only)
        {
            wprintf( L"Staged %s\n%s\n", full_name, signature_note );
            return 0;
        }
        have_files = TRUE;
    }
    else if (GetFileAttributesW( target ) != INVALID_FILE_ATTRIBUTES)
    {
        /* what a removal left behind (lock_installations) */
        if (!machine) remove_tree( target );
        if (GetFileAttributesW( target ) != INVALID_FILE_ATTRIBUTES)
            return fail( L"files of an earlier installation are in %s", target );
    }
    ret = 1;

    /* the record, with the names as they are in the archive */
    if (!(record = calloc( MAX_RECORD_CHARS, sizeof(WCHAR) ))) return fail( L"out of memory" );
    if (!append_record( record, L"WEXAPPX 1\nroot\t%s\n", target )) goto too_long;
    /* the publisher, for the package APIs (kernelbase): only when it is plain printable text */
    for (i = 0; manifest.publisher[i] >= 0x20 && manifest.publisher[i] <= 0x7e; i++) ;
    if (!manifest.publisher[i] && i && !append_record( record, L"publisher\t%s\n", manifest.publisher )) goto too_long;
    if (manifest.framework && !append_record( record, L"framework\t1\n" )) goto too_long;
    for (i = 0; i < manifest.dep_count; i++)
        if (!append_record( record, L"dependency\t%s\n", resolved[i] )) goto too_long;
    for (i = 0; i < manifest.app_count; i++)
    {
        if (!(entry = find_entry( manifest.apps[i].path )))
        {
            fail( L"the executable %s of application %s is not in the package", manifest.apps[i].path, manifest.apps[i].id );
            goto done;
        }
        if (manifest.apps[i].entry[0])
        {
            if (!append_record( record, L"app\t%s\t%s\t%s\n", manifest.apps[i].id, entry->name, manifest.apps[i].entry )) goto too_long;
        }
        else if (!append_record( record, L"app\t%s\t%s\n", manifest.apps[i].id, entry->name )) goto too_long;
    }
    for (i = 0; i < manifest.class_count; i++)
    {
        /* a declared server that is not in the package stays declared: activation reports the missing module */
        entry = find_entry( manifest.classes[i].path );
        if (!append_record( record, L"class\t%s\t%s\n", manifest.classes[i].id,
                            entry ? entry->name : manifest.classes[i].path )) goto too_long;
    }
    /* information for the app-service broker and FullTrustProcessLauncher (the reader checks them since phase 0) */
    for (i = 0; i < manifest.service_count; i++)
    {
        const struct app_service *service = &manifest.services[i];

        if (service->entry[0])
        {
            if (!append_record( record, L"appservice\t%s\t%s\t%s\n", manifest.apps[service->app].id, service->name,
                                service->entry )) goto too_long;
        }
        else if (!append_record( record, L"appservice\t%s\t%s\n", manifest.apps[service->app].id, service->name ))
            goto too_long;
    }
    for (i = 0; i < manifest.fulltrust_count; i++)
    {
        const struct fulltrust *line = &manifest.fulltrust[i];

        if (!(entry = find_entry( line->path )))
        {
            fail( L"the full-trust executable %s of application %s is not in the package", line->path,
                  manifest.apps[line->app].id );
            goto done;
        }
        if (line->group[0])
        {
            if (!append_record( record, L"fulltrust\t%s\t%s\t%s\n", manifest.apps[line->app].id, entry->name,
                                line->group )) goto too_long;
        }
        else if (!append_record( record, L"fulltrust\t%s\t%s\n", manifest.apps[line->app].id, entry->name ))
            goto too_long;
    }
    for (i = 0; i < manifest.type_count; i++)
    {
        const struct file_type *type = &manifest.types[i];

        if (!append_record( record, L"x-filetype\t%s\t%s\t%s\n", manifest.apps[type->app].id, type->name, type->ext ))
            goto too_long;
    }
    for (i = 0; i < manifest.protocol_count; i++)
    {
        const struct protocol *protocol = &manifest.protocols[i];

        if (!append_record( record, L"x-protocol\t%s\t%s\n", manifest.apps[protocol->app].id, protocol->name )) goto too_long;
    }
    for (i = 0; record[i]; i++)
    {
        if (record[i] != '\t' && record[i] != '\n' && (record[i] < 0x20 || record[i] > 0x7e))
        {
            fail( L"the package directory or a declared name is not plain ASCII; that is not supported yet" );
            goto done;
        }
    }
    /* the record as the readers will judge it, before anything is published */
    {
        struct wex_record_field name_field = record_field( full_name ), root, root_rel;

        if (!wex_record_check( record, wcslen( record ), &name_field, &root, &root_rel ))
        {
            fail( L"internal error: the record for %s does not pass the catalog's checks", full_name );
            goto done;
        }
    }

    /* stage beside the destination, publish the directory, then the record */
    if (!have_files && !CreateDirectoryW( staging, NULL ))
    {
        fail( L"cannot create %s (error %lu)", staging, GetLastError() );
        goto done;
    }
    for (i = 0; i < entry_count && !have_files; i++)
    {
        if (extract_entry( staging, &entries[i] ))
        {
            remove_tree( staging );
            goto done;
        }
    }
    /* they can have been started since; one that starts from here on goes on (remove_versions) */
    for (i = 0; i < version_count; i++)
    {
        if (!(ret = close_programs( versions[i].full_name, end_programs ))) continue;
        if (!have_files) remove_tree( staging );
        goto done;
    }
    ret = 1;
    if (!have_files && !MoveFileW( staging, target ))
    {
        fail( L"cannot publish %s (error %lu)", target, GetLastError() );
        remove_tree( staging );
        goto done;
    }
    if (!(stage_only ? store_record( catalog, full_name, TRUE, record ) :
                       publish_record( catalog, full_name, record, versions, version_count )))
    {
        fail( L"cannot write the catalog record (error %lu)", GetLastError() );
        if (!have_files) remove_tree( target );
        goto done;
    }
    if (stage_only)
    {
        remove_staged( catalog, store, full_name, full_name );
        wprintf( L"Staged %s\n%s\n", full_name, signature_note );
        ret = 0;
        goto done;
    }

    print_installed( full_name, &manifest );
replace:
    if (manifest.framework) delete_staged_record( catalog, full_name );
    else remove_staged( catalog, store, full_name, NULL );
    step( 4 );
    remove_versions( versions, version_count, machine, end_programs );
    ret = 0;
    goto done;

too_long:
    fail( L"the package declares too much" );
done:
    free( record );
    return ret;
}

/*
 * wexappx register: a staged package becomes the user's (RegisterPackageByFullNameAsync), in the place of the installed version.
 * NAME is its full name, or the name of a family: then its highest staged version. 0, or the error of the deployment.
 */
static int register_package( const WCHAR *name, unsigned int flags )
{
    WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1], store[MAX_PATH], catalog[MAX_PATH], machine_catalog[MAX_PATH], path[MAX_PATH];
    WCHAR resolved[PACKAGE_FULL_NAME_MAX_LENGTH + 1], *text = NULL, *record = NULL;
    BOOL end_programs = !!(flags & INSTALL_END_PROGRAMS), found = FALSE;
    struct version versions[MAX_VERSIONS];
    unsigned int count, version_count, i;
    struct manifest manifest;
    ULONGLONG number;
    BYTE *data;
    DWORD size;
    int ret = 1;

    memset( &manifest, 0, sizeof(manifest) );
    if (!get_store_dir( store, ARRAY_SIZE(store), FALSE ) || !get_catalog_dir( catalog, ARRAY_SIZE(catalog), FALSE ) ||
        !get_catalog_dir( machine_catalog, ARRAY_SIZE(machine_catalog), TRUE ))
        return fail( L"the package directories are not known" );
    finish_updates( FALSE, NULL );
    if (valid_full_name( name )) wcscpy( full_name, name );
    else
    {
        WCHAR (*names)[PACKAGE_FULL_NAME_MAX_LENGTH + 1], version[24];
        ULONGLONG highest = 0;
        BOOL staged;

        /* the staged ones first, then what is installed already */
        for (staged = TRUE; !found && staged >= FALSE; staged--)
        {
            catalog_names( catalog, staged, &names, &count );
            for (i = 0; i < count; i++)
            {
                const WCHAR *first = wcschr( names[i], '_' ), *last = wcsrchr( names[i], '_' ), *end = wcschr( first + 1, '_' );

                if (wcslen( name ) != first - names[i] + wcslen( last ) || wcsnicmp( name, names[i], first - names[i] ) ||
                    wcsicmp( name + (first - names[i]), last ) || end - first > ARRAY_SIZE(version))
                    continue;
                lstrcpynW( version, first + 1, end - first );
                if (found && version_number( version ) <= highest) continue;
                highest = version_number( version );
                wcscpy( full_name, names[i] );
                found = TRUE;
            }
            free( names );
        }
        if (!found)
        {
            fail( L"no package of the family %s is staged", name );
            return ERROR_INSTALL_PACKAGE_NOT_FOUND;
        }
    }
    if (end_programs) finish_updates( FALSE, full_name );
    if (!has_record( catalog, full_name, TRUE ))
    {
        if (has_record( catalog, full_name, FALSE ) || has_record( machine_catalog, full_name, FALSE ))
        {
            wprintf( L"Installed %s\n", full_name );
            return 0;
        }
        fail( L"%s is not staged", full_name );
        return ERROR_INSTALL_PACKAGE_NOT_FOUND;
    }
    if (!(text = load_record( catalog, full_name, TRUE )) ||
        swprintf( path, ARRAY_SIZE(path), L"%s%s\\AppxManifest.xml", store, full_name ) < 0 ||
        !(data = read_small_file( path, MAX_MANIFEST_SIZE, &size )))
    {
        fail( L"the staged package %s is not complete, stage it again", full_name );
        goto done;
    }
    ret = parse_manifest( data, size, &manifest );
    free( data );
    if (ret) goto done;
    ret = 1;
    /* what it needs can have gone since, or have a newer version */
    if (!(record = copy_record( catalog, text, NULL, TRUE ))) goto done;
    for (i = 0; i < manifest.dep_count; i++)
    {
        if (!resolve_dependency( &manifest, &manifest.deps[i], resolved, ARRAY_SIZE(resolved) ))
        {
            fail( L"the package depends on %s (version %s or later), which is not installed", manifest.deps[i].name,
                  manifest.deps[i].min_version );
            ret = ERROR_INSTALL_RESOLVE_DEPENDENCY_FAILED;
            goto done;
        }
        if (!append_record( record, L"dependency\t%s\n", resolved )) goto done;
    }
    version_count = find_versions( catalog, full_name, versions, &number );
    if ((ret = check_versions( versions, version_count, number, !!(flags & INSTALL_ANY_VERSION), end_programs ))) goto done;
    for (i = 0; i < version_count && end_programs; i++) if ((ret = close_programs( versions[i].full_name, TRUE ))) goto done;
    if (!publish_record( catalog, full_name, record, versions, version_count ))
    {
        ret = fail( L"cannot write the catalog record (error %lu)", GetLastError() );
        goto done;
    }
    remove_staged( catalog, store, full_name, NULL );
    step( 4 );
    signature_note = L"The signature was checked when the package was staged.";
    print_installed( full_name, &manifest );
    remove_versions( versions, version_count, FALSE, end_programs );

done:
    free( text );
    free( record );
    return ret;
}

/* A package that is only staged goes, or a registered one, and before it what it had taken the place of: with only the new
 * version gone the old one would be back. */
static int remove_package( const WCHAR *full_name, BOOL machine )
{
    WCHAR store[MAX_PATH], catalog[MAX_PATH], target[MAX_PATH], (*names)[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    BOOL replaced = FALSE;
    unsigned int count, i;
    int ret;

    if (!valid_full_name( full_name )) return fail( L"%s is not a package full name", full_name );
    if (!get_store_dir( store, ARRAY_SIZE(store), machine ) || !get_catalog_dir( catalog, ARRAY_SIZE(catalog), machine ))
        return fail( L"the package directories are not known" );
    if (!has_record( catalog, full_name, FALSE ) && has_record( catalog, full_name, TRUE ))
    {
        delete_staged_record( catalog, full_name );
        if (swprintf( target, ARRAY_SIZE(target), L"%s%s", store, full_name ) < 0) return fail( L"path too long" );
        remove_tree( target );
        if (GetFileAttributesW( target ) != INVALID_FILE_ATTRIBUTES)
            return fail( L"%s is no longer staged, but files remain in %s", full_name, target );
        wprintf( L"Removed %s\n", full_name );
        return 0;
    }
    catalog_names( catalog, FALSE, &names, &count );
    for (i = 0; i < count; i++)
    {
        BOOL by_other;

        if (!wcsicmp( names[i], full_name ) || !same_family( names[i], full_name )) continue;
        by_other = package_replaces( catalog, names[i], full_name );
        if (by_other) replaced = TRUE;
        else if (package_replaces( catalog, full_name, names[i] )) uninstall( names[i], machine );
    }
    free( names );
    if (!(ret = uninstall( full_name, machine )))
    {
        /* What is staged of an application goes with the installed version, and not with one that was only still there because it
         * ran. A framework has other versions beside it, and none is only staged. */
        if (!replaced) remove_staged( catalog, store, full_name, NULL );
    }
    return ret;
}

static int uninstall( const WCHAR *full_name, BOOL machine )
{
    WCHAR store[MAX_PATH], catalog[MAX_PATH], target[MAX_PATH], record_path[MAX_PATH];

    if (!valid_full_name( full_name )) return fail( L"%s is not a package full name", full_name );
    if (!get_store_dir( store, ARRAY_SIZE(store), machine ) || !get_catalog_dir( catalog, ARRAY_SIZE(catalog), machine ))
        return fail( L"the package directories are not known" );
    if (swprintf( target, ARRAY_SIZE(target), L"%s%s", store, full_name ) < 0 ||
        swprintf( record_path, ARRAY_SIZE(record_path), L"%s%s.wexappx", catalog, full_name ) < 0)
        return fail( L"path too long" );
    /* the record goes first: the package stops being visible, and nothing of it is started any more; then its processes, and
     * then only the directory of that name */
    if (!DeleteFileW( record_path ))
    {
        if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND)
            return fail( L"%s is not installed", full_name );
        return fail( L"cannot remove the catalog record (error %lu)", GetLastError() );
    }
    if (!end_package_processes( full_name )) wprintf( L"A program of %s could not be ended.\n", full_name );
    remove_tree( target );
    if (GetFileAttributesW( target ) != INVALID_FILE_ATTRIBUTES)
        return fail( L"%s is no longer registered, but files remain in %s", full_name, target );
    wprintf( L"Removed %s\n", full_name );
    return 0;
}

static int list( BOOL machine, BOOL staged )
{
    WCHAR catalog[MAX_PATH], (*names)[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    unsigned int count, i;

    if (!get_catalog_dir( catalog, ARRAY_SIZE(catalog), machine )) return fail( L"the catalog directory is not known" );
    catalog_names( catalog, staged, &names, &count );
    if (!staged) count = drop_replaced( catalog, names, count );
    for (i = 0; i < count; i++) wprintf( L"%s\n", names[i] );
    free( names );
    return 0;
}

/* ---- the Start menu ---- */

struct menu_apps
{
    struct menu_app *apps;
    unsigned int count, size;
};

static struct menu_app *add_menu_app( struct menu_apps *list )
{
    if (list->count == list->size)
    {
        unsigned int size = max( 16, list->size * 2 );
        struct menu_app *apps = realloc( list->apps, size * sizeof(*apps) );

        if (!apps) return NULL;
        list->apps = apps;
        list->size = size;
    }
    memset( &list->apps[list->count], 0, sizeof(*list->apps) );
    return &list->apps[list->count++];
}

/* the applications of an installed package. The first ones of the list are those of the user's own catalog, which comes before
 * the machine's when an application is started. Of two versions in one catalog that do not know of each other, which cannot be
 * started, those of the newer one. */
static BOOL add_package( struct menu_apps *list, unsigned int first_count, const WCHAR *full_name, const WCHAR *store )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 2], version[24], path[MAX_PATH], root[MAX_PATH];
    const WCHAR *first = wcschr( full_name, '_' ), *last = wcsrchr( full_name, '_' ), *end = wcschr( first + 1, '_' );
    struct manifest manifest;
    struct menu_app *app;
    unsigned int i, j;
    BOOL ret = FALSE;
    size_t len;
    BYTE *data;
    DWORD size;

    if (end - first > ARRAY_SIZE(version)) return TRUE;
    lstrcpynW( version, first + 1, end - first );
    swprintf( family, ARRAY_SIZE(family), L"%.*s%s!", (int)(first - full_name), full_name, last );
    if (swprintf( root, ARRAY_SIZE(root), L"%s%s", store, full_name ) < 0) return TRUE;

    for (i = j = 0, len = wcslen( family ); i < list->count; i++)
    {
        if (!wcsnicmp( list->apps[i].id, family, len ))
        {
            if (i < first_count || version_number( list->apps[i].version ) >= version_number( version )) return TRUE;
            continue;       /* the older one goes */
        }
        if (i != j) list->apps[j] = list->apps[i];
        j++;
    }
    list->count = j;

    memset( &manifest, 0, sizeof(manifest) );
    if (swprintf( path, ARRAY_SIZE(path), L"%s\\AppxManifest.xml", root ) < 0 ||
        !(data = read_small_file( path, MAX_MANIFEST_SIZE, &size )) || parse_manifest( data, size, &manifest ))
    {
        if (!(app = add_menu_app( list ))) goto done;
        wcscpy( app->id, family );
        wcscpy( app->version, version );
        app->unreadable = TRUE;
        ret = TRUE;
        goto done;
    }
    for (i = 0; i < manifest.app_count; i++)
    {
        if (!(app = add_menu_app( list ))) goto done;
        swprintf( app->id, ARRAY_SIZE(app->id), L"%s%s", family, manifest.apps[i].id );
        wcscpy( app->full_name, full_name );
        wcscpy( app->app_id, manifest.apps[i].id );
        wcscpy( app->version, version );
        wcscpy( app->root, root );
        wcscpy( app->executable, manifest.apps[i].path );
        wcscpy( app->logo, manifest.visuals[i].logo );
        wcscpy( app->color, manifest.visuals[i].color );
        app->hidden = manifest.visuals[i].hidden;
    }
    ret = TRUE;

done:
    free( manifest.deps );
    free( manifest.apps );
    free( manifest.classes );
    free( manifest.visuals );
    free( manifest.services );
    free( manifest.fulltrust );
    free( manifest.types );
    free( manifest.protocols );
    return ret;
}

static BOOL add_catalog( struct menu_apps *list, BOOL machine )
{
    WCHAR catalog[MAX_PATH], store[MAX_PATH], (*names)[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    unsigned int count, i, first_count = list->count;
    BOOL ret;

    if (!get_catalog_dir( catalog, ARRAY_SIZE(catalog), machine ) || !get_store_dir( store, ARRAY_SIZE(store), machine )) return FALSE;
    if ((ret = catalog_names( catalog, FALSE, &names, &count )))
    {
        count = drop_replaced( catalog, names, count );
        for (i = 0; i < count && ret; i++) ret = add_package( list, first_count, names[i], store );
    }
    free( names );
    return ret;
}

/* The Start menu is the user's: an elevated copy (an installation for every user, the setup) leaves it alone, and the
 * shell of each user sees to it. With a catalog that cannot be read nothing is changed. */
static int refresh_menu(void)
{
    struct menu_apps list = { 0 };
    BOOL enabled = wex_uwp_enabled(), was_quiet = quiet;
    HRESULT init;
    int ret = 1;

    if (elevation_enforced() && token_is_elevated()) return 0;
    init = CoInitializeEx( NULL, COINIT_MULTITHREADED );
    quiet = TRUE;
    if (!enabled || (add_catalog( &list, FALSE ) && add_catalog( &list, TRUE ))) ret = update_menu( list.apps, list.count, enabled );
    quiet = was_quiet;
    free( list.apps );
    if (SUCCEEDED(init)) CoUninitialize();
    return ret;
}

static int usage(void)
{
    fputws( L"Usage:\n"
            L"  wexappx install [--development] [--all-users] [--any-version] [--end-programs] [--beside] PACKAGE\n"
            L"                                            install an .appx or .msix package for this user, or for every user\n"
            L"                                            (an administrator's consent through the elevation broker)\n"
            L"                                            It takes the place of an older version, with --any-version of a newer\n"
            L"                                            one too; --end-programs ends the package's programs that are running,\n"
            L"                                            --beside only stages an application's package: the installed\n"
            L"                                            version stays until the new one is registered\n"
            L"  wexappx register [--any-version] [--end-programs] PACKAGE_FULL_NAME | PACKAGE_FAMILY_NAME\n"
            L"                                            make a staged package the installed one\n"
            L"  wexappx query PACKAGE RESULT              write what the installer window shows (key=value, UTF-16)\n"
            L"  wexappx uninstall [--all-users] PACKAGE_FULL_NAME\n"
            L"                                            remove an installed package\n"
            L"  wexappx list [--all-users | --staged]     list the installed packages, or those that are only staged\n"
            L"  wexappx menu                              make this user's Start menu agree with the installed packages\n"
            L"\n"
            L"The signature of the package is checked: a package that is not signed, whose publisher this system does not\n"
            L"trust, or whose signature is not valid is refused. --development installs it anyway (and says what the\n"
            L"signature is).\n", stderr );
    return 2;
}

int __cdecl wmain( int argc, WCHAR **argv )
{
    int ret;

    if (argc < 2) return usage();
    /* query only reads a package and writes the file it is given: the consent window and the installer window ask it
     * from accounts (session 0's, the elevation broker's child) that have not set the gate */
    if (!wcscmp( argv[1], L"query" ) && argc == 4 && argv[2][0] != '-')
    {
        if (FAILED(CoInitializeEx( NULL, COINIT_MULTITHREADED ))) return fail( L"COM is not available" );
        ret = query( argv[2], argv[3] );
        CoUninitialize();
        return ret;
    }
    /* also without the compatibility, whose end takes the entries away */
    if (!wcscmp( argv[1], L"menu" ) && argc == 2)
    {
        ret = refresh_menu();
        /* the shell runs this when it starts: what an update has left behind that was cut off. Another run that holds the lock
         * is not waited for, and what is for every user is an administrator's. */
        if (wex_uwp_enabled() && !(elevation_enforced() && token_is_elevated()) && lock_installations( 0 ))
        {
            quiet = TRUE;
            finish_updates( FALSE, NULL );
        }
        return ret;
    }
    if (!wex_uwp_enabled())
        return fail( L"packaged applications are switched off (Software\\WineExplorer\\Shell, UwpCompatibility)" );

    if (!wcscmp( argv[1], L"install" ))
    {
        static const struct { const WCHAR *name; unsigned int flag; } options[] =
        {
            { L"--development", INSTALL_DEVELOPMENT }, { L"--all-users", INSTALL_MACHINE }, { L"--any-version", INSTALL_ANY_VERSION },
            { L"--end-programs", INSTALL_END_PROGRAMS }, { L"--beside", INSTALL_BESIDE },
        };
        unsigned int flags = 0, option;
        BOOL machine;
        int i;

        /* options, then the package: a package path is never an option */
        for (i = 2; i < argc - 1; i++)
        {
            for (option = 0; option < ARRAY_SIZE(options) && wcscmp( argv[i], options[option].name ); option++) ;
            if (option < ARRAY_SIZE(options) && !(flags & options[option].flag)) flags |= options[option].flag;
            else return usage();
        }
        if (argc < 3 || argv[argc - 1][0] == '-') return usage();
        machine = !!(flags & INSTALL_MACHINE);
        if (machine && !token_is_elevated())
        {
            DWORD code = 1, err = run_elevated( &code );

            if (err == ERROR_CANCELLED)
            {
                fail( L"the installation for all users was not allowed" );
                return ERROR_CANCELLED;
            }
            if (err == ERROR_NOT_SUPPORTED)
            {
                fail( L"installing for all users requires elevation, which is not available here (an administrator, "
                      L"and the elevation broker, are needed)" );
                return ERROR_ELEVATION_REQUIRED;
            }
            if (err) return fail( L"the installation for all users could not be started (error %lu)", err );
            if (!code) remove_provisioned();
            return code;
        }
        if (FAILED(CoInitializeEx( NULL, COINIT_MULTITHREADED ))) return fail( L"COM is not available" );
        if (!machine) lock_installations( INFINITE );
        ret = install( argv[argc - 1], flags );
        CoUninitialize();
        /* a direct run, of an installer that is elevated itself: the staged package is of the same account */
        if (!ret && machine && !started_by_broker()) remove_provisioned();
        if (!ret && !machine && refresh_menu()) fputws( L"wexappx: the Start menu could not be brought up to date\n", stderr );
        return ret;
    }
    if (!wcscmp( argv[1], L"register" ))
    {
        unsigned int flags = 0;
        int i;

        for (i = 2; i < argc - 1; i++)
        {
            if (!wcscmp( argv[i], L"--any-version" ) && !(flags & INSTALL_ANY_VERSION)) flags |= INSTALL_ANY_VERSION;
            else if (!wcscmp( argv[i], L"--end-programs" ) && !(flags & INSTALL_END_PROGRAMS)) flags |= INSTALL_END_PROGRAMS;
            else return usage();
        }
        if (argc < 3 || argv[argc - 1][0] == '-') return usage();
        if (FAILED(CoInitializeEx( NULL, COINIT_MULTITHREADED ))) return fail( L"COM is not available" );
        lock_installations( INFINITE );
        ret = register_package( argv[argc - 1], flags );
        CoUninitialize();
        if (!ret && refresh_menu()) fputws( L"wexappx: the Start menu could not be brought up to date\n", stderr );
        return ret;
    }
    if (!wcscmp( argv[1], L"uninstall" ) && (argc == 3 || (argc == 4 && !wcscmp( argv[2], L"--all-users" ))))
    {
        BOOL machine = argc == 4;

        if (machine && !token_is_elevated())
        {
            DWORD code = 1, err = run_elevated( &code );

            if (err == ERROR_CANCELLED) return fail( L"the removal for all users was not allowed" );
            if (err) return fail( L"the removal for all users could not be started (error %lu)", err );
            return code;
        }
        if (!machine) lock_installations( INFINITE );
        ret = remove_package( argv[argc - 1], machine );
        if (!ret && !machine && refresh_menu()) fputws( L"wexappx: the Start menu could not be brought up to date\n", stderr );
        return ret;
    }
    if (!wcscmp( argv[1], L"list" ) && argc == 3 && !wcscmp( argv[2], L"--staged" )) return list( FALSE, TRUE );
    if (!wcscmp( argv[1], L"list" ) && (argc == 2 || (argc == 3 && !wcscmp( argv[2], L"--all-users" ))))
        return list( argc == 3, FALSE );
    return usage();
}
