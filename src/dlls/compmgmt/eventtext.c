/*
 * Event Viewer - an event as text: its columns, its description, its data, and what Filter and Find compare
 *
 * A record holds the name of its source, a number and the insertion strings. The text belongs to the source: the key of the
 * source under the EventLog key names the files with the messages (EventMessageFile) and the categories
 * (CategoryMessageFile).
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winerror.h>
#include <winnls.h>
#include <winreg.h>
#include <sddl.h>
#include <shlwapi.h>

#include "compmgmt.h"
#include "events.h"
#include "resource.h"

/* ------------------------------------------------------------------------------------------------ text of any length */

static void add_chars( struct evt_text *text, const WCHAR *s, size_t len )
{
    WCHAR *grown;

    if (text->len + len + 1 > text->size)
    {
        size_t size = (text->len + len + 1) * 2;

        if (!(grown = realloc( text->s, size * sizeof(WCHAR) ))) return;
        text->s = grown;
        text->size = size;
    }
    memcpy( text->s + text->len, s, len * sizeof(WCHAR) );
    text->len += len;
    text->s[text->len] = 0;
}

void evt_add( struct evt_text *text, const WCHAR *s )
{
    add_chars( text, s, lstrlenW( s ) );
}

/* line ends of every kind as an edit control wants them */
static void add_lines( struct evt_text *text, const WCHAR *s )
{
    const WCHAR *start = s;

    for (; *s; s++)
    {
        if (*s != '\r' && *s != '\n') continue;
        add_chars( text, start, s - start );
        add_chars( text, L"\r\n", 2 );
        if (*s == '\r' && s[1] == '\n') s++;
        start = s + 1;
    }
    add_chars( text, start, s - start );
}

static void trim_end( WCHAR *s )
{
    int len = lstrlenW( s );

    while (len && (s[len - 1] == '\r' || s[len - 1] == '\n' || s[len - 1] == ' ')) s[--len] = 0;
}

void evt_error_text( DWORD err, WCHAR *buffer, int size )
{
    buffer[0] = 0;
    FormatMessageW( FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, err, 0, buffer, size, NULL );
    trim_end( buffer );
    if (!buffer[0]) swprintf( buffer, size, L"%lu", err );
}

/* ------------------------------------------------------------------------------------------------ the sources */

struct source
{
    struct source *next;
    HMODULE messages[8];
    HMODULE categories[2];
    int     message_count, category_count;
    WCHAR   log[EVT_NAME_MAX];
    WCHAR   name[1];
};
static struct source *sources;

/* the files a value of a source's key names, separated by semicolons */
static int load_files( HKEY key, const WCHAR *value, HMODULE *modules, int max )
{
    WCHAR raw[1024], expanded[2048], *file, *end;
    DWORD type, size = sizeof(raw) - sizeof(WCHAR);
    int count = 0;

    if (RegQueryValueExW( key, value, NULL, &type, (BYTE *)raw, &size ) || (type != REG_SZ && type != REG_EXPAND_SZ)) return 0;
    raw[size / sizeof(WCHAR)] = 0;
    if (!ExpandEnvironmentStringsW( raw, expanded, ARRAY_SIZE(expanded) )) return 0;
    for (file = expanded; file && count < max; file = end)
    {
        if ((end = wcschr( file, ';' ))) *end++ = 0;
        while (*file == ' ') file++;
        if (*file && (modules[count] = LoadLibraryExW( file, NULL, LOAD_LIBRARY_AS_DATAFILE ))) count++;
    }
    return count;
}

/* the key of a source: under the log it was read from, else (a saved file) under any log */
static HKEY open_source( const WCHAR *log, const WCHAR *name )
{
    WCHAR path[2 * EVT_NAME_MAX + ARRAY_SIZE(EVENTLOG_KEY)], other[EVT_NAME_MAX];
    DWORD i, len;
    HKEY key, logs;

    if (!name[0] || lstrlenW( name ) >= EVT_NAME_MAX) return NULL;
    if (log[0])
    {
        swprintf( path, ARRAY_SIZE(path), L"%ls\\%ls\\%ls", EVENTLOG_KEY, log, name );
        if (!RegOpenKeyExW( HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key )) return key;
    }
    if (RegOpenKeyExW( HKEY_LOCAL_MACHINE, EVENTLOG_KEY, 0, KEY_READ, &logs )) return NULL;
    for (i = 0, key = NULL; !key; i++)
    {
        len = ARRAY_SIZE(other);
        if (RegEnumKeyExW( logs, i, other, &len, NULL, NULL, NULL, NULL )) break;
        swprintf( path, ARRAY_SIZE(path), L"%ls\\%ls", other, name );
        if (RegOpenKeyExW( logs, path, 0, KEY_READ, &key )) key = NULL;
    }
    RegCloseKey( logs );
    return key;
}

static struct source *find_source( const WCHAR *log, const WCHAR *name )
{
    struct source *source;
    HKEY key;

    for (source = sources; source; source = source->next)
        if (!lstrcmpiW( source->name, name ) && !lstrcmpiW( source->log, log )) return source;
    if (!(source = calloc( 1, sizeof(*source) + lstrlenW( name ) * sizeof(WCHAR) ))) return NULL;
    lstrcpyW( source->name, name );
    lstrcpynW( source->log, log, ARRAY_SIZE(source->log) );
    if ((key = open_source( log, name )))
    {
        source->message_count = load_files( key, L"EventMessageFile", source->messages, ARRAY_SIZE(source->messages) );
        source->category_count = load_files( key, L"CategoryMessageFile", source->categories, ARRAY_SIZE(source->categories) );
        RegCloseKey( key );
    }
    source->next = sources;
    sources = source;
    return source;
}

/* ------------------------------------------------------------------------------------------------ the users */

struct account
{
    struct account *next;
    WCHAR name[EVT_NAME_MAX], domain[EVT_NAME_MAX];
    BYTE  sid[SECURITY_MAX_SID_SIZE];
};
static struct account *accounts;

static const struct account *find_account( PSID sid )
{
    DWORD name_len = EVT_NAME_MAX, domain_len = EVT_NAME_MAX;
    struct account *account;
    SID_NAME_USE use;
    WCHAR *string;

    for (account = accounts; account; account = account->next)
        if (EqualSid( (PSID)account->sid, sid )) return account;
    if (!(account = calloc( 1, sizeof(*account) ))) return NULL;
    CopySid( sizeof(account->sid), (PSID)account->sid, sid );
    if (!LookupAccountSidW( NULL, sid, account->name, &name_len, account->domain, &domain_len, &use ))
    {
        account->name[0] = account->domain[0] = 0;
        if (ConvertSidToStringSidW( sid, &string ))
        {
            lstrcpynW( account->name, string, ARRAY_SIZE(account->name) );
            LocalFree( string );
        }
    }
    account->next = accounts;
    accounts = account;
    return account;
}

void evt_free_text_caches( void )
{
    struct account *account;
    struct source *source;
    int i;

    while ((account = accounts))
    {
        accounts = account->next;
        free( account );
    }
    while ((source = sources))
    {
        sources = source->next;
        for (i = 0; i < source->message_count; i++) FreeLibrary( source->messages[i] );
        for (i = 0; i < source->category_count; i++) FreeLibrary( source->categories[i] );
        free( source );
    }
}

/* ------------------------------------------------------------------------------------------------ the fields */

enum evt_type evt_type( const EVENTLOGRECORD *rec )
{
    switch (rec->EventType)
    {
    case EVENTLOG_ERROR_TYPE: return EVT_ERROR;
    case EVENTLOG_WARNING_TYPE: return EVT_WARNING;
    case EVENTLOG_AUDIT_SUCCESS: return EVT_SUCCESS_AUDIT;
    case EVENTLOG_AUDIT_FAILURE: return EVT_FAILURE_AUDIT;
    default: return EVT_INFORMATION;
    }
}

const WCHAR *evt_source( const EVENTLOGRECORD *rec )
{
    return (const WCHAR *)(rec + 1);
}

const WCHAR *evt_computer( const EVENTLOGRECORD *rec )
{
    const WCHAR *source = evt_source( rec );

    return source + lstrlenW( source ) + 1;
}

/* the 100 ns between 1601 (FILETIME) and 1970 */
#define EPOCH (11644473600ull * 10000000)

void evt_local_time( DWORD time, SYSTEMTIME *local )
{
    ULONGLONG value = time * 10000000ull + EPOCH;
    FILETIME ft;
    SYSTEMTIME utc;

    ft.dwLowDateTime = (DWORD)value;
    ft.dwHighDateTime = value >> 32;
    FileTimeToSystemTime( &ft, &utc );
    if (!SystemTimeToTzSpecificLocalTime( NULL, &utc, local )) *local = utc;
}

DWORD evt_unix_time( const SYSTEMTIME *local )
{
    SYSTEMTIME copy = *local, utc;
    ULONGLONG value;
    FILETIME ft;

    if (!TzSpecificLocalTimeToSystemTime( NULL, &copy, &utc ) || !SystemTimeToFileTime( &utc, &ft )) return 0;
    value = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    if (value < EPOCH) return 0;
    value = (value - EPOCH) / 10000000;
    return value > 0xffffffff ? 0xffffffff : (DWORD)value;
}

void evt_user_text( const EVENTLOGRECORD *rec, BOOL domain, WCHAR *buffer, int size )
{
    const struct account *account = NULL;

    if (rec->UserSidLength) account = find_account( (PSID)((const BYTE *)rec + rec->UserSidOffset) );
    if (!account) lstrcpynW( buffer, cm_string( IDS_EVT_NO_USER ), size );
    else if (domain && account->domain[0]) _snwprintf( buffer, size, L"%ls\\%ls", account->domain, account->name );
    else lstrcpynW( buffer, account->name, size );
    buffer[size - 1] = 0;
}

static void category_text( const WCHAR *log, const EVENTLOGRECORD *rec, WCHAR *buffer, int size )
{
    struct source *source;
    int i;

    if (!rec->EventCategory)
    {
        lstrcpynW( buffer, cm_string( IDS_EVT_NONE ), size );
        return;
    }
    if ((source = find_source( log, evt_source( rec ) )))
        for (i = 0; i < source->category_count; i++)
        {
            if (!FormatMessageW( FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS, source->categories[i],
                                 rec->EventCategory, 0, buffer, size, NULL ))
                continue;
            trim_end( buffer );
            return;
        }
    swprintf( buffer, size, L"(%u)", rec->EventCategory );
}

void evt_column_text( const WCHAR *log, const EVENTLOGRECORD *rec, enum evt_column column, WCHAR *buffer, int size )
{
    SYSTEMTIME time;

    buffer[0] = 0;
    switch (column)
    {
    case EVT_COL_TYPE:
        lstrcpynW( buffer, cm_string( IDS_EVT_TYPE + evt_type( rec ) ), size );
        break;
    case EVT_COL_DATE:
        evt_local_time( rec->TimeGenerated, &time );
        GetDateFormatW( LOCALE_USER_DEFAULT, DATE_SHORTDATE, &time, NULL, buffer, size );
        break;
    case EVT_COL_TIME:
        evt_local_time( rec->TimeGenerated, &time );
        GetTimeFormatW( LOCALE_USER_DEFAULT, 0, &time, NULL, buffer, size );
        break;
    case EVT_COL_SOURCE:
        lstrcpynW( buffer, evt_source( rec ), size );
        break;
    case EVT_COL_CATEGORY:
        category_text( log, rec, buffer, size );
        break;
    case EVT_COL_EVENT:
        swprintf( buffer, size, L"%lu", rec->EventID & 0xffff );   /* the high word is the severity and the facility */
        break;
    case EVT_COL_USER:
        evt_user_text( rec, FALSE, buffer, size );
        break;
    case EVT_COL_COMPUTER:
        lstrcpynW( buffer, evt_computer( rec ), size );
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------------------------------------ the description */

WCHAR *evt_description( const WCHAR *log, const EVENTLOGRECORD *rec )
{
    const WCHAR *string = (const WCHAR *)((const BYTE *)rec + rec->StringOffset);
    struct source *source = find_source( log, evt_source( rec ) );
    struct evt_text text = { NULL }, strings = { NULL };
    WCHAR *message = NULL, *format;
    const WCHAR **args;
    int i, count = rec->NumStrings + 128;

    /* a message may ask for more strings (%1 to %99) than the event has: the rest is empty */
    if (!(args = malloc( count * sizeof(*args) ))) return NULL;
    for (i = 0; i < count; i++)
    {
        args[i] = i < rec->NumStrings ? string : L"";
        if (i < rec->NumStrings) string += lstrlenW( string ) + 1;
    }
    for (i = 0; source && !message && i < source->message_count; i++)
        FormatMessageW( FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_ARGUMENT_ARRAY,
                        source->messages[i], rec->EventID, 0, (WCHAR *)&message, 0, (va_list *)args );
    if (message)
    {
        trim_end( message );
        add_lines( &text, message );
        LocalFree( message );
    }
    else
    {
        for (i = 0; i < rec->NumStrings; i++)
        {
            if (i) evt_add( &strings, L", " );
            evt_add( &strings, args[i] );
        }
        count = 1024 + lstrlenW( evt_source( rec ) ) + (int)strings.len + 20;
        if ((format = malloc( count * sizeof(WCHAR) )))
        {
            swprintf( format, count, cm_string( IDS_EVT_NO_DESCRIPTION ), rec->EventID & 0xffff, evt_source( rec ),
                      strings.s ? strings.s : L"" );
            add_lines( &text, format );
            free( format );
        }
        free( strings.s );
    }
    free( args );
    return text.s;
}

WCHAR *evt_data_text( const EVENTLOGRECORD *rec, BOOL words )
{
    const BYTE *data = (const BYTE *)rec + rec->DataOffset;
    DWORD per_line = words ? 16 : 8, i, j, n, word;
    struct evt_text text = { NULL };
    WCHAR line[128], *p;

    for (i = 0; i < rec->DataLength; i += per_line)
    {
        n = rec->DataLength - i < per_line ? rec->DataLength - i : per_line;
        p = line + swprintf( line, ARRAY_SIZE(line), L"%04lx:", i );
        if (words)
            for (j = 0; j < n; j += sizeof(word))
            {
                word = 0;
                memcpy( &word, data + i + j, n - j < sizeof(word) ? n - j : sizeof(word) );
                p += swprintf( p, line + ARRAY_SIZE(line) - p, L" %08lx", word );
            }
        else
        {
            for (j = 0; j < per_line; j++)
                p += j < n ? swprintf( p, line + ARRAY_SIZE(line) - p, L" %02x", data[i + j] )
                           : swprintf( p, line + ARRAY_SIZE(line) - p, L"   " );
            *p++ = ' ';
            *p++ = ' ';
            for (j = 0; j < n; j++) *p++ = data[i + j] >= 0x20 && data[i + j] < 0x7f ? data[i + j] : '.';
            *p = 0;
        }
        evt_add( &text, line );
        evt_add( &text, L"\r\n" );
    }
    return text.s;
}

/* a field of a saved list: in quotation marks where commas separate them, else without tabs and line ends */
static void add_field( struct evt_text *text, const WCHAR *s, BOOL csv )
{
    if (csv && wcspbrk( s, L",\"\r\n" ))
    {
        add_chars( text, L"\"", 1 );
        for (; *s; s++) add_chars( text, *s == '"' ? L"\"\"" : s, *s == '"' ? 2 : 1 );
        add_chars( text, L"\"", 1 );
        return;
    }
    for (; *s; s++)
    {
        if (*s == '\r' && s[1] == '\n') continue;
        add_chars( text, *s == '\t' || *s == '\r' || *s == '\n' ? L" " : s, 1 );
    }
}

WCHAR *evt_line( const WCHAR *log, const EVENTLOGRECORD *rec, BOOL csv )
{
    static const enum evt_column order[] =   /* Windows' order in a saved list */
    {
        EVT_COL_DATE, EVT_COL_TIME, EVT_COL_SOURCE, EVT_COL_TYPE, EVT_COL_CATEGORY, EVT_COL_EVENT, EVT_COL_USER,
        EVT_COL_COMPUTER
    };
    const WCHAR *separator = csv ? L"," : L"\t";
    WCHAR *description = evt_description( log, rec ), buffer[2 * EVT_NAME_MAX];
    struct evt_text text = { NULL };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(order); i++)
    {
        if (order[i] == EVT_COL_USER) evt_user_text( rec, TRUE, buffer, ARRAY_SIZE(buffer) );
        else evt_column_text( log, rec, order[i], buffer, ARRAY_SIZE(buffer) );
        add_field( &text, buffer, csv );
        evt_add( &text, separator );
    }
    if (description) add_field( &text, description, csv );
    evt_add( &text, L"\r\n" );
    free( description );
    return text.s;
}

/* ------------------------------------------------------------------------------------------------ Filter and Find */

BOOL evt_match( const WCHAR *log, const EVENTLOGRECORD *rec, const struct evt_criteria *c )
{
    WCHAR buffer[2 * EVT_NAME_MAX], *description;
    BOOL found;

    if (!(c->types & (1 << evt_type( rec )))) return FALSE;
    if (c->has_event && (rec->EventID & 0xffff) != c->event) return FALSE;
    if (c->has_from && rec->TimeGenerated < c->from) return FALSE;
    if (c->has_to && rec->TimeGenerated > c->to) return FALSE;
    if (c->source[0] && lstrcmpiW( c->source, evt_source( rec ) )) return FALSE;
    if (c->computer[0] && lstrcmpiW( c->computer, evt_computer( rec ) )) return FALSE;
    if (c->category[0])
    {
        category_text( log, rec, buffer, ARRAY_SIZE(buffer) );
        if (lstrcmpiW( c->category, buffer )) return FALSE;
    }
    if (c->user[0])
    {
        /* with or without the domain */
        evt_user_text( rec, wcschr( c->user, '\\' ) != NULL, buffer, ARRAY_SIZE(buffer) );
        if (lstrcmpiW( c->user, buffer )) return FALSE;
    }
    if (!c->description[0]) return TRUE;
    if (!(description = evt_description( log, rec ))) return FALSE;
    found = StrStrIW( description, c->description ) != NULL;
    free( description );
    return found;
}
