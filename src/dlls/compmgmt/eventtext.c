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
#include <stdint.h>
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

    if (text->failed) return;
    if (len > SIZE_MAX / sizeof(WCHAR) / 2 || text->len + 1 > SIZE_MAX / sizeof(WCHAR) / 2 - len)
    {
        text->failed = TRUE;
        return;
    }
    if (text->len + len + 1 > text->size)
    {
        size_t size = (text->len + len + 1) * 2;

        if (!(grown = realloc( text->s, size * sizeof(WCHAR) )))
        {
            text->failed = TRUE;
            return;
        }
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

#define MAX_CSI_PARAMS 30

/* Length of an ANSI escape sequence starting at s[0] == 0x1b: CSI (ESC '[' + up to 30 bytes in 0x20..0x3f + one final
 * byte in 0x40..0x7e), or ESC + one non-'[' char; a malformed CSI drops only the ESC itself. */
static size_t ansi_escape_len( const WCHAR *s )
{
    size_t i = 1;

    if (s[i] == '[')
    {
        size_t n = 0;

        i++;
        while (n < MAX_CSI_PARAMS && s[i] >= 0x20 && s[i] <= 0x3f)
        {
            i++;
            n++;
        }
        if (s[i] >= 0x40 && s[i] <= 0x7e) return i + 1;
        return 1;
    }
    return s[i] ? 2 : 1;
}

static BOOL is_control_char( WCHAR ch )
{
    return ch < 0x20 || ch == 0x7f || (ch >= 0x80 && ch <= 0x9f);
}

static BOOL is_bidi_char( WCHAR ch )
{
    return (ch >= 0x202a && ch <= 0x202e) || (ch >= 0x2066 && ch <= 0x2069);
}

/* Replace unpaired UTF-16 surrogates so later UTF-8 conversion cannot emit invalid sequences. */
static size_t sanitize_surrogate( const WCHAR *s, WCHAR *out )
{
    WCHAR ch = s[0];

    if (ch >= 0xd800 && ch <= 0xdbff)
    {
        if (s[1] >= 0xdc00 && s[1] <= 0xdfff)
        {
            out[0] = ch;
            out[1] = s[1];
            return 2;
        }
        out[0] = 0xfffd;
        return 1;
    }
    if (ch >= 0xdc00 && ch <= 0xdfff)
    {
        out[0] = 0xfffd;
        return 1;
    }
    out[0] = ch;
    return 1;
}

/* Copy untrusted text into a single-line fixed buffer: strip ANSI escapes, drop bidi direction marks, replace control
 * characters with spaces, and replace unpaired UTF-16 surrogates with U+FFFD. */
static void sanitize_copy( WCHAR *dst, int size, const WCHAR *src )
{
    int out = 0;

    if (size <= 0) return;
    while (*src && out < size - 1)
    {
        if (*src == 0x1b)
        {
            src += ansi_escape_len( src );
            dst[out++] = ' ';
            continue;
        }
        if (is_bidi_char( *src ))
        {
            src++;
            continue;
        }
        if (is_control_char( *src ))
        {
            dst[out++] = ' ';
            src++;
            continue;
        }
        if (*src >= 0xd800 && *src <= 0xdbff && src[1] >= 0xdc00 && src[1] <= 0xdfff)
        {
            if (out + 2 >= size) break;
            dst[out++] = *src++;
            dst[out++] = *src++;
            continue;
        }
        dst[out++] = (*src >= 0xd800 && *src <= 0xdfff) ? 0xfffd : *src;
        src++;
    }
    dst[out] = 0;
}

/* line ends of every kind as an edit control wants them, with ANSI escapes, unsafe control characters and unpaired
 * UTF-16 surrogates sanitized */
static void add_lines( struct evt_text *text, const WCHAR *s )
{
    const WCHAR *start = s;
    WCHAR pair[2];

    for (; *s; s++)
    {
        if (*s == '\r' || *s == '\n')
        {
            add_chars( text, start, s - start );
            add_chars( text, L"\r\n", 2 );
            if (*s == '\r' && s[1] == '\n') s++;
            start = s + 1;
        }
        else if (*s == 0x1b)
        {
            add_chars( text, start, s - start );
            add_chars( text, L" ", 1 );
            s += ansi_escape_len( s ) - 1;
            start = s + 1;
        }
        else if (is_bidi_char( *s ))
        {
            add_chars( text, start, s - start );
            start = s + 1;
        }
        else if (*s != '\t' && is_control_char( *s ))
        {
            add_chars( text, start, s - start );
            add_chars( text, L" ", 1 );
            start = s + 1;
        }
        else if (*s >= 0xd800 && *s <= 0xdfff)
        {
            size_t n = sanitize_surrogate( s, pair );
            if (n == 2)
            {
                s++;
                continue;
            }
            add_chars( text, start, s - start );
            add_chars( text, pair, 1 );
            start = s + 1;
        }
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

#define MAX_SOURCES  512
#define MAX_ACCOUNTS 512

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
static int source_count;

/* the files a value of a source's key names, separated by semicolons */
static int load_files( HKEY key, const WCHAR *value, HMODULE *modules, int max )
{
    WCHAR raw[1024], expanded[2048], *file, *end;
    DWORD type, size = sizeof(raw) - sizeof(WCHAR), n;
    int count = 0;

    if (RegQueryValueExW( key, value, NULL, &type, (BYTE *)raw, &size ) || (type != REG_SZ && type != REG_EXPAND_SZ)) return 0;
    if (size < sizeof(WCHAR)) return 0;
    raw[size / sizeof(WCHAR)] = 0;
    n = ExpandEnvironmentStringsW( raw, expanded, ARRAY_SIZE(expanded) );
    if (!n || n > ARRAY_SIZE(expanded)) return 0;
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

    /* Untrusted source/log names must not traverse registry keys. */
    if (!name[0] || lstrlenW( name ) >= EVT_NAME_MAX || wcspbrk( name, L"\\/" )) return NULL;
    if (lstrlenW( log ) >= EVT_NAME_MAX || wcspbrk( log, L"\\/" )) return NULL;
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
    if (source_count >= MAX_SOURCES || lstrlenW( name ) >= EVT_NAME_MAX) return NULL;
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
    source_count++;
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
static int account_count;

static const struct account *find_account( PSID sid )
{
    DWORD name_len = EVT_NAME_MAX, domain_len = EVT_NAME_MAX;
    struct account *account;
    SID_NAME_USE use;
    WCHAR *string;

    for (account = accounts; account; account = account->next)
        if (EqualSid( (PSID)account->sid, sid )) return account;
    if (account_count >= MAX_ACCOUNTS) return NULL;
    if (!(account = calloc( 1, sizeof(*account) ))) return NULL;
    if (!CopySid( sizeof(account->sid), (PSID)account->sid, sid ))
    {
        free( account );
        return NULL;
    }
    if (!LookupAccountSidW( NULL, sid, account->name, &name_len, account->domain, &domain_len, &use ))
    {
        account->name[0] = account->domain[0] = 0;
        if (ConvertSidToStringSidW( sid, &string ))
        {
            lstrcpynW( account->name, string, ARRAY_SIZE(account->name) );
            LocalFree( string );
        }
    }
    account->name[ARRAY_SIZE(account->name) - 1] = 0;
    account->domain[ARRAY_SIZE(account->domain) - 1] = 0;
    account->next = accounts;
    accounts = account;
    account_count++;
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
    account_count = 0;
    while ((source = sources))
    {
        sources = source->next;
        for (i = 0; i < source->message_count; i++) FreeLibrary( source->messages[i] );
        for (i = 0; i < source->category_count; i++) FreeLibrary( source->categories[i] );
        free( source );
    }
    source_count = 0;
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
    WCHAR raw[2 * EVT_NAME_MAX + 2];

    if (size <= 0) return;
    if (rec->UserSidLength) account = find_account( (PSID)((const BYTE *)rec + rec->UserSidOffset) );
    if (!account) lstrcpynW( raw, cm_string( IDS_EVT_NO_USER ), ARRAY_SIZE(raw) );
    else if (domain && account->domain[0]) _snwprintf( raw, ARRAY_SIZE(raw), L"%ls\\%ls", account->domain, account->name );
    else lstrcpynW( raw, account->name, ARRAY_SIZE(raw) );
    raw[ARRAY_SIZE(raw) - 1] = 0;
    sanitize_copy( buffer, size, raw );
}

static void category_text( const WCHAR *log, const EVENTLOGRECORD *rec, WCHAR *buffer, int size )
{
    struct source *source;
    WCHAR raw[2 * EVT_NAME_MAX];
    int i;

    if (size <= 0) return;
    if (!rec->EventCategory)
    {
        lstrcpynW( buffer, cm_string( IDS_EVT_NONE ), size );
        return;
    }
    if ((source = find_source( log, evt_source( rec ) )))
        for (i = 0; i < source->category_count; i++)
        {
            if (!FormatMessageW( FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS, source->categories[i],
                                 rec->EventCategory, 0, raw, ARRAY_SIZE(raw), NULL ))
                continue;
            trim_end( raw );
            sanitize_copy( buffer, size, raw );
            return;
        }
    swprintf( buffer, size, L"(%u)", rec->EventCategory );
}

void evt_column_text( const WCHAR *log, const EVENTLOGRECORD *rec, enum evt_column column, WCHAR *buffer, int size )
{
    SYSTEMTIME time;

    if (size <= 0) return;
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
        sanitize_copy( buffer, size, evt_source( rec ) );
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
        sanitize_copy( buffer, size, evt_computer( rec ) );
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------------------------------------ the description */

#define MAX_FALLBACK_STRINGS_LEN 65536

WCHAR *evt_description( const WCHAR *log, const EVENTLOGRECORD *rec )
{
    const WCHAR *string = rec->NumStrings ? (const WCHAR *)((const BYTE *)rec + rec->StringOffset) : L"";
    struct source *source = find_source( log, evt_source( rec ) );
    struct evt_text text = { NULL }, strings = { NULL };
    WCHAR *message = NULL, *format, src_name[EVT_NAME_MAX];
    const WCHAR **args;
    size_t i, count = (size_t)rec->NumStrings + 128, format_len;

    /* a message may ask for more strings (%1 to %99) than the event has: the rest is empty */
    if (!(args = malloc( count * sizeof(*args) ))) return NULL;
    for (i = 0; i < count; i++)
    {
        args[i] = i < rec->NumStrings ? string : L"";
        if (i < rec->NumStrings) string += lstrlenW( string ) + 1;
    }
    for (i = 0; source && !message && i < (size_t)source->message_count; i++)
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
        sanitize_copy( src_name, ARRAY_SIZE(src_name), evt_source( rec ) );
        for (i = 0; i < rec->NumStrings; i++)
        {
            if (strings.len >= MAX_FALLBACK_STRINGS_LEN)
            {
                evt_add( &strings, L"..." );
                break;
            }
            if (i) evt_add( &strings, L", " );
            evt_add( &strings, args[i] );
        }
        if (strings.failed)
        {
            free( strings.s );
            free( args );
            return NULL;
        }
        format_len = 1024 + lstrlenW( src_name ) + strings.len + 20;
        if ((format = malloc( format_len * sizeof(WCHAR) )))
        {
            swprintf( format, format_len, cm_string( IDS_EVT_NO_DESCRIPTION ), rec->EventID & 0xffff, src_name,
                      strings.s ? strings.s : L"" );
            add_lines( &text, format );
            free( format );
        }
        else text.failed = TRUE;
        free( strings.s );
    }
    free( args );
    if (text.failed)
    {
        free( text.s );
        return NULL;
    }
    return text.s;
}

#define MAX_DATA_TEXT (64 * 1024)

WCHAR *evt_data_text( const EVENTLOGRECORD *rec, BOOL words )
{
    const BYTE *data = rec->DataLength ? (const BYTE *)rec + rec->DataOffset : NULL;
    DWORD shown = rec->DataLength > MAX_DATA_TEXT ? MAX_DATA_TEXT : rec->DataLength;
    DWORD per_line = words ? 16 : 8, i, j, n, word;
    struct evt_text text = { NULL };
    WCHAR line[128], note[256], *p;

    for (i = 0; i < shown; i += per_line)
    {
        n = shown - i < per_line ? shown - i : per_line;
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
    if (rec->DataLength > shown)
    {
        swprintf( note, ARRAY_SIZE(note), cm_string( IDS_EVT_DATA_TRUNCATED ), (unsigned long)rec->DataLength );
        evt_add( &text, note );
        evt_add( &text, L"\r\n" );
    }
    if (text.failed)
    {
        free( text.s );
        return NULL;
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

    if (!description) return NULL;
    for (i = 0; i < ARRAY_SIZE(order); i++)
    {
        if (order[i] == EVT_COL_USER) evt_user_text( rec, TRUE, buffer, ARRAY_SIZE(buffer) );
        else evt_column_text( log, rec, order[i], buffer, ARRAY_SIZE(buffer) );
        add_field( &text, buffer, csv );
        evt_add( &text, separator );
    }
    add_field( &text, description, csv );
    evt_add( &text, L"\r\n" );
    free( description );
    if (text.failed || !text.s)
    {
        free( text.s );
        return NULL;
    }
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
