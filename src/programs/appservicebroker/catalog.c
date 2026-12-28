/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The app-service broker: what the package catalogs say about a service (docs/uwp/APP_SERVICES.md §1, §2).
 * The catalogs the caller can see: the user's own (the prefix's appx-catalog), then the machine's
 * (C:\ProgramData\WineExplorer\appx-catalog), the order the Wine server uses. A record is judged by the one shared
 * grammar (wine/wex_appx_record.h): a record that fails is corrupt, and its package has no services.
 */

#include "broker.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appsvcbroker);

/* Fixed paths, never what an inherited environment says (§2):
 *  - the machine's catalog is always C:\ProgramData\WineExplorer\appx-catalog, the path the Wine server reads
 *    (server/uwp_context.c, MACHINE_CATALOG_DIR), whatever %ProgramData% holds;
 *  - the user's is the prefix directory's appx-catalog. WINECONFIGDIR is not inherited: ntdll sets it from the
 *    prefix it runs in at every process start, over any value the parent passed (dlls/ntdll/unix/env.c,
 *    add_dynamic_environment, on both the first process's and a child's path). */
static BOOL catalog_dir( BOOL machine, WCHAR *path, size_t size )
{
    if (machine)
    {
        if (size < 64) return FALSE;
        wcscpy( path, L"C:\\ProgramData\\WineExplorer\\appx-catalog\\" );
        return TRUE;
    }
    else
    {
        const WCHAR *config = _wgetenv( L"WINECONFIGDIR" );

        if (!config || wcsncmp( config, L"\\??\\", 4 ) || wcslen( config ) + 20 > size) return FALSE;
        swprintf( path, size, L"\\\\?\\%s\\appx-catalog\\", config + 4 );
        return TRUE;
    }
}

/* Name_Version_Architecture_ResourceId_PublisherId: the name's length and the publisher id's offset */
static BOOL split_full_name( const WCHAR *name, size_t len, size_t *name_len, size_t *publisher )
{
    size_t i, count = 0, first = 0, last = 0;

    if (!len || len > WEX_RECORD_FULL_NAME_MAX) return FALSE;
    for (i = 0; i < len; i++)
    {
        if (name[i] == '_')
        {
            if (!count++) first = i;
            last = i;
        }
        else if (!wex_record_name_char( name[i] )) return FALSE;
    }
    if (count != 4 || !first || last + 1 == len || name[0] == '.') return FALSE;
    *name_len = first;
    *publisher = last + 1;
    return TRUE;
}

static WCHAR *load_record( const WCHAR *dir, const WCHAR *full_name, size_t *ret_len );

/* the package that counts of several registered ones of a family, as the server finds it (wex_record_pick), or -1 */
static int pick_version( const WCHAR *dir, WCHAR (*names)[WEX_RECORD_FULL_NAME_MAX + 1], unsigned int count )
{
    unsigned char replaced[WEX_RECORD_VERSIONS_MAX] = { 0 };
    unsigned int i, j;
    WCHAR *text;
    size_t len;

    for (i = 0; i < count; i++)
    {
        if (!(text = load_record( dir, names[i], &len ))) continue;   /* it replaces nobody */
        for (j = 0; j < count; j++)
        {
            struct wex_record_field other = { names[j], wcslen( names[j] ) };
            if (j != i && wex_record_replaces( text, len, &other )) replaced[j] = 1;
        }
        free( text );
    }
    return wex_record_pick( replaced, count );
}

/* the one package of the family in a catalog: TRUE and its full name; FALSE when there is none.
 * *collision: several packages of the family, and nothing says which one is meant */
static BOOL find_package( const WCHAR *dir, const WCHAR *family, size_t family_len, WCHAR *full_name, BOOL *collision )
{
    static const WCHAR suffix[] = L".wexappx";
    const size_t suffix_len = ARRAY_SIZE(suffix) - 1;
    WCHAR pattern[MAX_PATH + 16], names[WEX_RECORD_VERSIONS_MAX][WEX_RECORD_FULL_NAME_MAX + 1];
    WIN32_FIND_DATAW data;
    unsigned int found = 0;
    HANDLE find;
    int pick = 0;

    *collision = FALSE;
    if (swprintf( pattern, ARRAY_SIZE(pattern), L"%s*.wexappx", dir ) < 0) return FALSE;
    if ((find = FindFirstFileW( pattern, &data )) == INVALID_HANDLE_VALUE) return FALSE;
    do
    {
        size_t len = wcslen( data.cFileName ), name_len, publisher, i;

        if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (len <= suffix_len || wcsicmp( data.cFileName + len - suffix_len, suffix )) continue;
        len -= suffix_len;
        if (!split_full_name( data.cFileName, len, &name_len, &publisher )) continue;
        if (family_len != name_len + 1 + len - publisher) continue;
        for (i = 0; i < name_len; i++)
            if (wex_record_lower( family[i] ) != wex_record_lower( data.cFileName[i] )) break;
        if (i < name_len || family[name_len] != '_') continue;
        for (i = 0; i < len - publisher; i++)
            if (wex_record_lower( family[name_len + 1 + i] ) != wex_record_lower( data.cFileName[publisher + i] )) break;
        if (i < len - publisher) continue;
        if (found == WEX_RECORD_VERSIONS_MAX)
        {
            *collision = TRUE;
            break;
        }
        memcpy( names[found], data.cFileName, len * sizeof(WCHAR) );
        names[found++][len] = 0;
    } while (FindNextFileW( find, &data ));
    FindClose( find );
    if (!found || *collision) return FALSE;
    if (found > 1 && (pick = pick_version( dir, names, found )) == -1)
    {
        *collision = TRUE;
        return FALSE;
    }
    wcscpy( full_name, names[pick] );
    return TRUE;
}

/* the record of full_name in dir, checked; free() it */
static WCHAR *load_record( const WCHAR *dir, const WCHAR *full_name, size_t *ret_len )
{
    struct wex_record_field name_field = { full_name, wcslen( full_name ) }, root, root_rel;
    WCHAR path[MAX_PATH + WEX_RECORD_FULL_NAME_MAX + 16];
    LARGE_INTEGER size;
    WCHAR *text = NULL;
    DWORD done;
    HANDLE file;

    if (swprintf( path, ARRAY_SIZE(path), L"%s%s.wexappx", dir, full_name ) < 0) return NULL;
    file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT, NULL );
    if (file == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx( file, &size ) && size.QuadPart > 0 && size.QuadPart <= WEX_RECORD_MAX_BYTES &&
        !(size.QuadPart & 1) && (text = malloc( size.QuadPart )) &&
        (!ReadFile( file, text, size.QuadPart, &done, NULL ) || done != size.QuadPart))
    {
        free( text );
        text = NULL;
    }
    CloseHandle( file );
    if (!text) return NULL;
    *ret_len = size.QuadPart / sizeof(WCHAR);
    if (!wex_record_check( text, *ret_len, &name_field, &root, &root_rel ))
    {
        WARN( "the record of %s is corrupt\n", debugstr_w( full_name ) );
        free( text );
        return NULL;
    }
    return text;
}

/* ordinal, ignoring ASCII case (application ids are letters, digits and dots: measured, APP_SERVICES.md) */
static int compare_field( const struct wex_record_field *a, const struct wex_record_field *b )
{
    size_t i;

    for (i = 0; i < a->len && i < b->len; i++)
    {
        WCHAR ca = wex_record_lower( a->str[i] ), cb = wex_record_lower( b->str[i] );
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    return a->len < b->len ? -1 : a->len > b->len ? 1 : 0;
}

/* walk a checked record: the host application (the first in-process declarer by id) and, when name is given,
 * whether that service exists (*declared) and is in-process (*in_process) */
static void scan_record( const WCHAR *text, size_t len, const struct wex_record_field *name,
                         struct wex_record_field *host, BOOL *declared, BOOL *in_process )
{
    const WCHAR *pos = text, *end = text + len;
    struct wex_record_field fields[4];
    int ret;

    host->str = NULL;
    host->len = 0;
    *declared = *in_process = FALSE;
    while ((ret = wex_record_next_line( &pos, end, fields )) > 0)
    {
        if (!wex_record_is_keyword( &fields[0], "appservice" ) || ret < 3) continue;
        if (ret == 3 && (!host->str || compare_field( &fields[1], host ) < 0)) *host = fields[1];
        if (name && wex_record_equal_field( &fields[2], name ))
        {
            *declared = TRUE;
            *in_process = ret == 3;
        }
    }
}

UINT32 catalog_find_service( const WCHAR *family, size_t family_len, const WCHAR *name, size_t name_len,
                             struct service_target *target )
{
    struct wex_record_field name_field = { name, name_len }, host;
    WCHAR dir[MAX_PATH], *text;
    BOOL collision, declared, in_process;
    size_t len;
    int machine;

    for (machine = 0; machine < 2; machine++)
    {
        if (!catalog_dir( machine, dir, ARRAY_SIZE(dir) )) continue;
        if (find_package( dir, family, family_len, target->full_name, &collision )) break;
        if (collision) return APPSERVICE_STATUS_UNKNOWN;
    }
    if (machine == 2) return APPSERVICE_STATUS_APP_NOT_INSTALLED;
    /* a corrupt record: the package is there, its services are not usable */
    if (!(text = load_record( dir, target->full_name, &len ))) return APPSERVICE_STATUS_APP_SERVICE_UNAVAILABLE;
    scan_record( text, len, &name_field, &host, &declared, &in_process );
    if (host.str)
    {
        memcpy( target->host_app, host.str, host.len * sizeof(WCHAR) );
        target->host_app[host.len] = 0;
    }
    free( text );
    /* an out-of-process service (a background task EntryPoint) is not served yet (§2) */
    if (!declared || !in_process || !host.str) return APPSERVICE_STATUS_APP_SERVICE_UNAVAILABLE;
    return APPSERVICE_STATUS_SUCCESS;
}

/* the full-trust process of the application app (ignoring case) of the package full_name, parameter group group
 * (exact; empty for the default). S_OK with *parameters (malloc'ed, maybe empty: the record's text as it is) and
 * the application id as the record has it; else the HRESULT FullTrustProcessLauncher gives (measured, §5) */
HRESULT catalog_find_fulltrust( const WCHAR *full_name, const WCHAR *app, size_t app_len, const WCHAR *group,
                                size_t group_len, WCHAR record_app[WEX_RECORD_APP_ID_MAX + 1], WCHAR **parameters )
{
    struct wex_record_field app_field = { app, app_len }, fields[4], found_params = { NULL, 0 };
    const WCHAR *pos, *end;
    WCHAR dir[MAX_PATH], *text;
    BOOL app_found = FALSE, any_fulltrust = FALSE, group_found = FALSE;
    size_t len, i;
    int machine, ret;

    *parameters = NULL;
    for (machine = 0; machine < 2; machine++)
    {
        if (!catalog_dir( machine, dir, ARRAY_SIZE(dir) )) continue;
        if ((text = load_record( dir, full_name, &len ))) break;
    }
    if (machine == 2) return E_FAIL;   /* the caller's own package has no readable record */

    pos = text;
    end = text + len;
    while ((ret = wex_record_next_line( &pos, end, fields )) > 0)
    {
        if (wex_record_is_keyword( &fields[0], "app" ) && wex_record_equal_field( &fields[1], &app_field ))
        {
            app_found = TRUE;
            memcpy( record_app, fields[1].str, fields[1].len * sizeof(WCHAR) );
            record_app[fields[1].len] = 0;
        }
        /* A "fulltrust" line stands for the runFullTrust capability: wexappx writes it only for a package that
         * declares it (as MakeAppx refuses the extension without it), into a catalog only it writes. */
        else if (wex_record_is_keyword( &fields[0], "fulltrust" ) && wex_record_equal_field( &fields[1], &app_field ))
        {
            struct wex_record_field line_group = { ret == 4 ? fields[3].str : NULL, 0 };

            any_fulltrust = TRUE;
            if (ret == 4) while (line_group.len < fields[3].len && fields[3].str[line_group.len] != '=') line_group.len++;
            if (line_group.len != group_len) continue;
            for (i = 0; i < group_len; i++) if (line_group.str[i] != group[i]) break;
            if (i < group_len) continue;
            group_found = TRUE;
            if (ret == 4)
            {
                found_params.str = fields[3].str + line_group.len + 1;
                found_params.len = fields[3].len - line_group.len - 1;
            }
        }
    }
    if (group_found && !(*parameters = malloc( (found_params.len + 1) * sizeof(WCHAR) )))
    {
        free( text );
        return E_OUTOFMEMORY;
    }
    if (group_found)
    {
        if (found_params.len) memcpy( *parameters, found_params.str, found_params.len * sizeof(WCHAR) );
        (*parameters)[found_params.len] = 0;
    }
    free( text );
    if (!app_found) return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );       /* 0x80070490 */
    if (!any_fulltrust) return 0x80080204;                               /* the application has no full-trust process */
    if (!group_found) return E_INVALIDARG;                               /* 0x80070057 */
    return S_OK;
}

BOOL catalog_host_app( const WCHAR *full_name, WCHAR host_app[WEX_RECORD_APP_ID_MAX + 1] )
{
    struct wex_record_field host;
    WCHAR dir[MAX_PATH], *text;
    BOOL declared, in_process;
    size_t len;
    int machine;

    for (machine = 0; machine < 2; machine++)
    {
        if (!catalog_dir( machine, dir, ARRAY_SIZE(dir) )) continue;
        if ((text = load_record( dir, full_name, &len ))) break;
    }
    if (machine == 2) return FALSE;
    scan_record( text, len, NULL, &host, &declared, &in_process );
    if (host.str)
    {
        memcpy( host_app, host.str, host.len * sizeof(WCHAR) );
        host_app[host.len] = 0;
    }
    free( text );
    return host.str != NULL;
}
