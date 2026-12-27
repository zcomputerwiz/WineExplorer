/*
 * Event Viewer - the snap-in: the logs and their events in the result pane, and the dialogs
 *
 * One pane shows either the list of the logs or one log. A thread reads the log in blocks and sends them here
 * (eventlog.c); the list is a virtual one over those blocks, so a large log costs neither time in the window nor an item
 * for each event. Events that are written meanwhile appear by themselves. The console (compmgmt.c) has the tree and the
 * menus; it shows this snap-in as a node of Computer Management and, for eventvwr.msc, by itself.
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
#include <wingdi.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlwapi.h>

#include "compmgmt.h"
#include "events.h"
#include "resource.h"

/* pictures of shell32.dll that stand for what user32 has none for */
#define ICON_LOG    152     /* a text file */
#define ICON_KEY    194
#define ICON_LOCK   200
#define ICON_COPY   243

#define HEADER_HEIGHT 20
#define ID_LIST       1

/* a log in the tree, with the view of it that was chosen */
struct evt_view
{
    struct evt_target target;
    WCHAR name[EVT_NAME_MAX];
    BOOL  added;                /* by the user: a saved file or a second view, which Delete takes away */
    BOOL  oldest_first;
    BOOL  filtered;
    struct evt_criteria filter;
    WCHAR size[32];
};

/* records as they came; a block goes when the log has dropped the last record in it */
struct block
{
    BYTE *data;
    DWORD last;
};

/* a row of the list, with the text of the column it is sorted by cached when sorting by text */
struct row_entry
{
    const EVENTLOGRECORD *rec;
    WCHAR *key;
};

static struct
{
    HWND hwnd, header, list, text, button, find;
    HWND event;                                 /* the page of Event Properties while it is open */
    HIMAGELIST images;
    struct evt_view views[EVT_MAX_VIEWS];
    int view_count, current;                    /* current: -1 the list of the logs, -2 nothing is shown */
    enum evt_column columns[EVT_COL_COUNT];     /* the ones shown, in their order */
    int column_count;

    struct evt_reader *reader;
    DWORD reader_id;
    BOOL loaded, reading;                       /* loaded: info is there, the log can be read */
    BOOL complete;                              /* the log was read to its end once: it can be saved */
    DWORD status;                               /* why it cannot */
    struct wex_evtlog_information info;

    struct block *blocks;
    size_t block_count, block_size;
    const EVENTLOGRECORD **records;             /* all of the log, the oldest first */
    size_t record_count, record_size;
    struct row_entry *rows;                     /* the ones the view shows */
    size_t row_count, row_size, sorted_count;
    int sort;                                   /* the column the rows are sorted by, or -1: as in the log */
    BOOL backwards;                             /* the last row is shown first */

    struct evt_criteria wanted;                 /* of the Find dialog */
    BOOL find_up;
    BOOL data_words;
} ev = { .current = -2, .sort = -1 };

/* ------------------------------------------------------------------------------------------------ helpers */

static struct evt_view *view( void )
{
    return ev.current >= 0 ? &ev.views[ev.current] : NULL;
}

/* the name of the log the shown records come from, for their message files; a saved file does not tell it */
static const WCHAR *log_name( void )
{
    return ev.current >= 0 && !view()->target.file ? view()->target.path : L"";
}

static void default_criteria( struct evt_criteria *c )
{
    memset( c, 0, sizeof(*c) );
    c->types = EVT_ALL_TYPES;
}

static HICON shell_icon( int id )
{
    HICON icon = NULL;

    ExtractIconExW( L"shell32.dll", -id, NULL, &icon, 1 );
    return icon;
}

HICON evt_log_icon( void )
{
    return shell_icon( ICON_LOG );
}

static void add_icon( HICON icon, BOOL destroy )
{
    ImageList_AddIcon( ev.images, icon );
    if (icon && destroy) DestroyIcon( icon );
}

/* one picture for each type, in the order of enum evt_type, then the one of a log */
static void create_images( void )
{
    static const WCHAR *system[] = { (const WCHAR *)IDI_INFORMATION, (const WCHAR *)IDI_WARNING, (const WCHAR *)IDI_ERROR };
    int cx = GetSystemMetrics( SM_CXSMICON ), cy = GetSystemMetrics( SM_CYSMICON );
    unsigned int i;

    ev.images = ImageList_Create( cx, cy, ILC_COLOR32 | ILC_MASK, 6, 1 );
    for (i = 0; i < ARRAY_SIZE(system); i++) add_icon( LoadImageW( NULL, system[i], IMAGE_ICON, cx, cy, LR_SHARED ), FALSE );
    add_icon( shell_icon( ICON_KEY ), TRUE );
    add_icon( shell_icon( ICON_LOCK ), TRUE );
    add_icon( shell_icon( ICON_LOG ), TRUE );
}

static const WCHAR *number_text( ULONGLONG number )
{
    static WCHAR buffer[2][48];
    static int next;
    WCHAR digits[32], decimal[8] = L".", thousand[8] = L",", *text = buffer[next++ % 2];
    NUMBERFMTW format = { 0, 0, 3, decimal, thousand, 1 };

    GetLocaleInfoW( LOCALE_USER_DEFAULT, LOCALE_STHOUSAND, thousand, ARRAY_SIZE(thousand) );
    swprintf( digits, ARRAY_SIZE(digits), L"%I64u", number );
    if (!GetNumberFormatW( LOCALE_USER_DEFAULT, 0, digits, &format, text, ARRAY_SIZE(buffer[0]) )) lstrcpyW( text, digits );
    return text;
}

static void message( HWND owner, UINT format, const WCHAR *name, DWORD err )
{
    WCHAR reason[400], text[1500];

    evt_error_text( err, reason, ARRAY_SIZE(reason) );
    swprintf( text, ARRAY_SIZE(text), cm_string( format ), name, reason );
    MessageBoxW( owner, text, cm_string( IDS_EVT_TITLE ), MB_OK | MB_ICONERROR );
}

static BOOL refused( DWORD err )
{
    return err == ERROR_ACCESS_DENIED || err == ERROR_PRIVILEGE_NOT_HELD;
}

/* The Security log is for those who hold this privilege, and as on Windows the program has to switch it on. Who does not
 * hold it gets nothing by this. */
static void enable_security_privilege( void )
{
    TOKEN_PRIVILEGES privileges = { 1 };
    HANDLE token;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token )) return;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW( NULL, L"SeSecurityPrivilege", &privileges.Privileges[0].Luid ))
        AdjustTokenPrivileges( token, FALSE, &privileges, 0, NULL, NULL );
    CloseHandle( token );
}

/* ------------------------------------------------------------------------------------------------ the logs */

int evt_view_count( void )
{
    return ev.view_count;
}

const WCHAR *evt_view_name( int index )
{
    return ev.views[index].name;
}

/* a new entry for the tree: its index, or -1 */
static int add_view( const WCHAR *path, BOOL file, const WCHAR *name, BOOL added )
{
    struct evt_view *v;

    if (ev.view_count == EVT_MAX_VIEWS) return -1;
    v = &ev.views[ev.view_count];
    memset( v, 0, sizeof(*v) );
    lstrcpynW( v->target.path, path, ARRAY_SIZE(v->target.path) );
    v->target.file = file;
    lstrcpynW( v->name, name, ARRAY_SIZE(v->name) );
    v->added = added;
    default_criteria( &v->filter );
    return ev.view_count++;
}

/* Windows' three logs, then the others the EventLog key names: the journal of the Linux system, and logs of programs */
static void find_logs( void )
{
    static const WCHAR *const standard[] = { L"Application", L"Security", L"System" };
    WCHAR name[EVT_NAME_MAX];
    DWORD i, len;
    HKEY key;

    for (i = 0; i < ARRAY_SIZE(standard); i++) add_view( standard[i], FALSE, standard[i], FALSE );
    if (RegOpenKeyExW( HKEY_LOCAL_MACHINE, EVENTLOG_KEY, 0, KEY_READ, &key )) return;
    for (i = 0; len = ARRAY_SIZE(name), !RegEnumKeyExW( key, i, name, &len, NULL, NULL, NULL, NULL ); i++)
        if (lstrcmpiW( name, standard[0] ) && lstrcmpiW( name, standard[1] ) && lstrcmpiW( name, standard[2] ) &&
            lstrcmpiW( name, L"Parameters" ))   /* the key of every service, also of this one */
            add_view( name, FALSE, name, FALSE );
    RegCloseKey( key );
}

static const WCHAR *view_description( const struct evt_view *v )
{
    if (v->target.file) return cm_string( IDS_EVT_DESC_FILE );
    if (!lstrcmpiW( v->target.path, L"Application" )) return cm_string( IDS_EVT_DESC_APP );
    if (!lstrcmpiW( v->target.path, L"System" )) return cm_string( IDS_EVT_DESC_SYSTEM );
    if (!lstrcmpiW( v->target.path, L"Security" )) return cm_string( IDS_EVT_DESC_SECURITY );
    if (!lstrcmpiW( v->target.path, L"Linux" )) return cm_string( IDS_EVT_DESC_LINUX );
    return cm_string( IDS_EVT_DESC_CUSTOM );
}

/* ------------------------------------------------------------------------------------------------ the rows */

/* room for one more element of an array */
static BOOL grow( void *array, size_t count, size_t *size, size_t element )
{
    size_t wanted = *size ? *size * 2 : 256;
    void *grown;

    if (count < *size) return TRUE;
    if (!(grown = realloc( *(void **)array, wanted * element ))) return FALSE;
    *(void **)array = grown;
    *size = wanted;
    return TRUE;
}

static const EVENTLOGRECORD *row( int index )
{
    if (index < 0 || (size_t)index >= ev.row_count) return NULL;
    return ev.rows[ev.backwards ? ev.row_count - 1 - index : index].rec;
}

static int selected_row( void )
{
    return (int)SendMessageW( ev.list, LVM_GETNEXTITEM, -1, LVNI_SELECTED );
}

/* the number of the selected record: rows move, records keep their number */
static DWORD selected_number( void )
{
    const EVENTLOGRECORD *rec = ev.current >= 0 ? row( selected_row() ) : NULL;

    return rec ? rec->RecordNumber : 0;
}

static void select_row( int index, BOOL show )
{
    LVITEMW item = {0};

    item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW( ev.list, LVM_SETITEMSTATE, -1, (LPARAM)&item );
    if (index < 0) return;
    item.state = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW( ev.list, LVM_SETITEMSTATE, index, (LPARAM)&item );
    if (show) SendMessageW( ev.list, LVM_ENSUREVISIBLE, index, FALSE );
}

static void show_header( void )
{
    WCHAR text[EVT_NAME_MAX + 200], count[100] = L"";

    if (ev.current < 0) lstrcpynW( text, cm_string( IDS_EVT_TITLE ), ARRAY_SIZE(text) );
    else
    {
        if (ev.loaded && ev.reading && !ev.record_count) lstrcpynW( count, cm_string( IDS_EVT_READING ), ARRAY_SIZE(count) );
        else if (ev.loaded && view()->filtered)
            swprintf( count, ARRAY_SIZE(count), cm_string( IDS_EVT_COUNT_FILTERED ), number_text( ev.row_count ),
                      number_text( ev.record_count ) );
        else if (ev.loaded) swprintf( count, ARRAY_SIZE(count), cm_string( IDS_EVT_COUNT ), number_text( ev.record_count ) );
        swprintf( text, ARRAY_SIZE(text), L" %ls     %ls", view()->name, count );
    }
    SetWindowTextW( ev.header, text );
}

/* the arrows of Event Properties go with the list; one that has the focus must not be grayed under it */
static void enable_arrows( void )
{
    HWND previous = GetDlgItem( ev.event, IDC_EVT_PREVIOUS ), next = GetDlgItem( ev.event, IDC_EVT_NEXT );
    int index = selected_row();
    BOOL up = index > 0, down = index >= 0 && row( index + 1 );

    if ((GetFocus() == previous && !up) || (GetFocus() == next && !down)) SetFocus( GetDlgItem( ev.event, IDC_EVT_COPY ) );
    EnableWindow( previous, up );
    EnableWindow( next, down );
}

/* the list after the rows changed; keep is the number of the record that was selected */
static void show_rows( DWORD keep )
{
    int count = ev.current >= 0 ? (int)ev.row_count : ev.view_count, i, index = -1, old = selected_row();

    for (i = 0; ev.current >= 0 && keep && index < 0 && i < count; i++)
        if (row( i ) && row( i )->RecordNumber == keep) index = i;
    SendMessageW( ev.list, LVM_SETITEMCOUNT, count, LVSICF_NOSCROLL );
    if (ev.current >= 0 && index != old) select_row( index, FALSE );
    if (ev.event) enable_arrows();
    show_header();
}

static WCHAR *dup_text( const WCHAR *s )
{
    size_t bytes = (lstrlenW( s ) + 1) * sizeof(WCHAR);
    WCHAR *copy = malloc( bytes );

    if (copy) memcpy( copy, s, bytes );
    return copy;
}

static BOOL sort_column_uses_text( int column )
{
    return column >= 0 && column != EVT_COL_DATE && column != EVT_COL_TIME && column != EVT_COL_EVENT;
}

static void fill_row_key( struct row_entry *entry )
{
    WCHAR text[EVT_NAME_MAX];

    if (entry->key || !sort_column_uses_text( ev.sort )) return;
    evt_column_text( log_name(), entry->rec, ev.sort, text, ARRAY_SIZE(text) );
    entry->key = dup_text( text );
}

static void free_row_keys( void )
{
    size_t i;

    for (i = 0; i < ev.row_count; i++)
    {
        free( ev.rows[i].key );
        ev.rows[i].key = NULL;
    }
    ev.sorted_count = 0;
}

static int compare_numbers( DWORD a, DWORD b )
{
    return a < b ? -1 : a > b;
}

static int __cdecl compare_rows( const void *a, const void *b )
{
    const struct row_entry *x = a, *y = b;
    WCHAR buf_x[EVT_NAME_MAX], buf_y[EVT_NAME_MAX];
    const WCHAR *text_x, *text_y;
    int ret;

    switch (ev.sort)
    {
    case EVT_COL_DATE:
    case EVT_COL_TIME:
        ret = compare_numbers( x->rec->TimeGenerated, y->rec->TimeGenerated );
        break;
    case EVT_COL_EVENT:
        ret = compare_numbers( x->rec->EventID & 0xffff, y->rec->EventID & 0xffff );
        break;
    default:
        text_x = x->key;
        text_y = y->key;
        if (!text_x)
        {
            evt_column_text( log_name(), x->rec, ev.sort, buf_x, ARRAY_SIZE(buf_x) );
            text_x = buf_x;
        }
        if (!text_y)
        {
            evt_column_text( log_name(), y->rec, ev.sort, buf_y, ARRAY_SIZE(buf_y) );
            text_y = buf_y;
        }
        ret = lstrcmpiW( text_x, text_y );
        break;
    }
    return ret ? ret : compare_numbers( x->rec->RecordNumber, y->rec->RecordNumber );
}

/* the records from first on that the view shows become rows; from 0 all rows are made again */
static void add_rows( size_t first )
{
    const struct evt_view *v = view();
    size_t i;

    if (!first)
    {
        free_row_keys();
        ev.row_count = 0;
    }
    for (i = first; i < ev.record_count; i++)
    {
        if (v->filtered && !evt_match( log_name(), ev.records[i], &v->filter )) continue;
        if (!grow( &ev.rows, ev.row_count, &ev.row_size, sizeof(*ev.rows) )) break;
        ev.rows[ev.row_count].rec = ev.records[i];
        ev.rows[ev.row_count].key = NULL;
        ev.row_count++;
    }
}

/* sorts only rows added since the last sort and merges them into the sorted prefix */
static void sort_rows( void )
{
    size_t i, new_count;
    struct row_entry *tmp;

    if (ev.sort < 0 || ev.sorted_count >= ev.row_count) return;
    new_count = ev.row_count - ev.sorted_count;
    if (sort_column_uses_text( ev.sort ))
        for (i = ev.sorted_count; i < ev.row_count; i++) fill_row_key( &ev.rows[i] );
    qsort( ev.rows + ev.sorted_count, new_count, sizeof(*ev.rows), compare_rows );
    if (ev.sorted_count && (tmp = malloc( new_count * sizeof(*ev.rows) )))
    {
        size_t a = ev.sorted_count, b = new_count, k = ev.row_count;

        memcpy( tmp, ev.rows + ev.sorted_count, new_count * sizeof(*ev.rows) );
        while (b > 0)
        {
            if (a > 0 && compare_rows( &ev.rows[a - 1], &tmp[b - 1] ) > 0) ev.rows[--k] = ev.rows[--a];
            else ev.rows[--k] = tmp[--b];
        }
        free( tmp );
    }
    else if (ev.sorted_count)
        qsort( ev.rows, ev.row_count, sizeof(*ev.rows), compare_rows );
    ev.sorted_count = ev.row_count;
}

/* keep: selected_number() from before anything of the view was changed */
static void rebuild_rows( DWORD keep )
{
    HCURSOR cursor = SetCursor( LoadCursorW( NULL, (LPCWSTR)IDC_WAIT ) );

    add_rows( 0 );
    sort_rows();
    show_rows( keep );
    SetCursor( cursor );
}

static void free_records( void )
{
    free_row_keys();
    while (ev.block_count) free( ev.blocks[--ev.block_count].data );
    ev.record_count = ev.row_count = 0;
}

/* takes the data over */
static void add_block( BYTE *data, DWORD size )
{
    size_t first = ev.record_count;
    const EVENTLOGRECORD *rec;
    DWORD pos = 0;

    if (!data)
    {
        if (size)
        {
            ev.complete = FALSE;
            if (!ev.status) ev.status = ERROR_NOT_ENOUGH_MEMORY;
        }
        return;
    }
    if (!grow( &ev.blocks, ev.block_count, &ev.block_size, sizeof(*ev.blocks) ))
    {
        ev.complete = FALSE;
        if (!ev.status) ev.status = ERROR_NOT_ENOUGH_MEMORY;
        free( data );
        return;
    }
    while ((rec = evt_next_record( data, size, &pos )))
    {
        if (!grow( &ev.records, ev.record_count, &ev.record_size, sizeof(*ev.records) ))
        {
            ev.complete = FALSE;
            if (!ev.status) ev.status = ERROR_NOT_ENOUGH_MEMORY;
            break;
        }
        ev.records[ev.record_count++] = rec;
    }
    if (pos != size)
    {
        ev.complete = FALSE;
        if (!ev.status) ev.status = ERROR_INVALID_DATA;
    }
    if (ev.record_count == first)
    {
        free( data );
        return;
    }
    ev.blocks[ev.block_count].data = data;
    ev.blocks[ev.block_count++].last = ev.records[ev.record_count - 1]->RecordNumber;
    add_rows( first );
}

/* the records the log itself has dropped to make room, or in a clear; TRUE when there were any */
static BOOL drop_records( const struct wex_evtlog_information *info )
{
    size_t gone = 0, blocks = 0;

    while (gone < ev.record_count && (!info->count || ev.records[gone]->RecordNumber < info->oldest)) gone++;
    if (!gone) return FALSE;
    ev.record_count -= gone;
    memmove( ev.records, ev.records + gone, ev.record_count * sizeof(*ev.records) );
    if (ev.sort >= 0)
    {
        size_t old_sorted = ev.sorted_count, kept = 0, kept_sorted = 0, i;

        for (i = 0; i < ev.row_count; i++)
        {
            if (!info->count || ev.rows[i].rec->RecordNumber < info->oldest) free( ev.rows[i].key );
            else
            {
                ev.rows[kept++] = ev.rows[i];
                if (i < old_sorted) kept_sorted++;
            }
        }
        ev.row_count = kept;
        ev.sorted_count = kept_sorted;
    }
    else add_rows( 0 );   /* before the memory of the old rows goes */
    while (blocks < ev.block_count && (!info->count || ev.blocks[blocks].last < info->oldest)) free( ev.blocks[blocks++].data );
    ev.block_count -= blocks;
    memmove( ev.blocks, ev.blocks + blocks, ev.block_count * sizeof(*ev.blocks) );
    return TRUE;
}

/* ------------------------------------------------------------------------------------------------ the pane */

static void layout( void )
{
    RECT client;
    int body;

    if (!GetClientRect( ev.hwnd, &client )) return;   /* the pane is only being made */
    body = client.bottom - HEADER_HEIGHT;
    if (body < 0) body = 0;
    MoveWindow( ev.header, 0, 0, client.right, HEADER_HEIGHT, TRUE );
    MoveWindow( ev.list, 0, HEADER_HEIGHT, client.right, body, TRUE );
    MoveWindow( ev.text, 0, HEADER_HEIGHT, client.right, refused( ev.status ) && body > 40 ? body - 40 : body, TRUE );
    MoveWindow( ev.button, 8, client.bottom - 32, 180, 24, TRUE );
}

/* the list, or the reason why there is none */
static void show_body( void )
{
    WCHAR text[1500] = L"", reason[400];
    BOOL failed = ev.current >= 0 && ev.status;

    if (failed)
    {
        evt_error_text( ev.status, reason, ARRAY_SIZE(reason) );
        if (refused( ev.status )) swprintf( text, ARRAY_SIZE(text), cm_string( IDS_EVT_DENIED ), view()->name );
        else if (ev.status == ERROR_EVENTLOG_FILE_CORRUPT)
            swprintf( text, ARRAY_SIZE(text), cm_string( IDS_EVT_BAD_FILE ), view()->target.path );
        else if (!view()->target.file && (ev.status == ERROR_FILE_NOT_FOUND || ev.status == ERROR_PIPE_NOT_CONNECTED ||
                                          ev.status == ERROR_BROKEN_PIPE || ev.status == ERROR_NO_DATA))
            lstrcpynW( text, cm_string( IDS_EVT_NO_SERVICE ), ARRAY_SIZE(text) );
        else swprintf( text, ARRAY_SIZE(text), cm_string( IDS_EVT_CANNOT_READ ), view()->name, reason );
        SetWindowTextW( ev.text, text );
    }
    layout();
    ShowWindow( ev.list, failed ? SW_HIDE : SW_SHOWNA );
    ShowWindow( ev.text, failed ? SW_SHOWNA : SW_HIDE );
    ShowWindow( ev.button, failed && refused( ev.status ) ? SW_SHOWNA : SW_HIDE );
}

static void set_columns( void )
{
    static const int widths[EVT_COL_COUNT] = { 100, 80, 85, 140, 80, 55, 90, 110 };
    static const struct { UINT title; int width; } logs[] =
    {
        { IDS_COL_NAME, 150 }, { IDS_EVT_COL_TYPE, 90 }, { IDS_COL_DESCRIPTION, 220 }, { IDS_EVT_COL_SIZE, 80 },
    };
    int i, count = ev.current < 0 ? (int)ARRAY_SIZE(logs) : ev.column_count;
    LVCOLUMNW col = {0};

    while (SendMessageW( ev.list, LVM_DELETECOLUMN, 0, 0 )) {}
    for (i = 0; i < count; i++)
    {
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.iSubItem = i;
        col.cx = ev.current < 0 ? logs[i].width : widths[ev.columns[i]];
        col.pszText = (WCHAR *)cm_string( ev.current < 0 ? logs[i].title : IDS_EVT_COL + ev.columns[i] );
        SendMessageW( ev.list, LVM_INSERTCOLUMNW, i, (LPARAM)&col );
    }
}

static void default_columns( void )
{
    int i;

    for (i = 0; i < EVT_COL_COUNT; i++) ev.columns[i] = i;
    ev.column_count = EVT_COL_COUNT;
}

static void get_item( LVITEMW *item )
{
    const EVENTLOGRECORD *rec = ev.current >= 0 ? row( item->iItem ) : NULL;
    const struct evt_view *v = ev.current == -1 && item->iItem >= 0 && item->iItem < ev.view_count ? &ev.views[item->iItem] : NULL;

    if (item->mask & LVIF_IMAGE) item->iImage = rec ? (int)evt_type( rec ) : EVT_TYPE_COUNT;
    if (!(item->mask & LVIF_TEXT) || item->cchTextMax <= 0) return;
    item->pszText[0] = 0;
    if (rec && item->iSubItem >= 0 && item->iSubItem < ev.column_count)
        evt_column_text( log_name(), rec, ev.columns[item->iSubItem], item->pszText, item->cchTextMax );
    else if (v)
    {
        const WCHAR *text = L"";

        switch (item->iSubItem)
        {
        case 0: text = v->name; break;
        case 1: text = cm_string( v->target.file ? IDS_EVT_KIND_FILE : IDS_EVT_KIND_LOG ); break;
        case 2: text = view_description( v ); break;
        case 3: text = v->size; break;
        }
        lstrcpynW( item->pszText, text, item->cchTextMax );
    }
}

static void on_news( struct evt_news *news )
{
    DWORD keep = selected_number();

    switch (news->kind)
    {
    case EVT_NEWS_INFO:
        ev.info = news->info;
        if (news->again)
        {
            free_records();
            ev.complete = FALSE;
            ev.status = 0;
        }
        else drop_records( &ev.info );
        ev.reading = TRUE;
        if (!ev.loaded)
        {
            ev.loaded = TRUE;
            ev.status = 0;
            show_body();
        }
        else if (news->again) show_body();
        show_rows( keep );
        break;
    case EVT_NEWS_RECORDS:
        add_block( news->data, news->size );
        news->data = NULL;
        show_rows( keep );
        break;
    case EVT_NEWS_DONE:
        ev.reading = FALSE;
        if (!ev.status) ev.complete = TRUE;
        sort_rows();
        show_rows( keep );
        if (news->damaged)
        {
            WCHAR text[1500];

            swprintf( text, ARRAY_SIZE(text), cm_string( IDS_EVT_FILE_DAMAGED ), view()->target.path,
                      number_text( ev.record_count ) );
            MessageBoxW( GetParent( ev.hwnd ), text, cm_string( IDS_EVT_TITLE ), MB_OK | MB_ICONWARNING );
        }
        break;
    case EVT_NEWS_FAILED:
        ev.reading = ev.loaded = FALSE;
        if (ev.status == news->status) break;
        ev.status = news->status;
        show_body();
        show_header();
        break;
    case EVT_NEWS_SIZE:
        if (ev.current != -1 || news->index < 0 || news->index >= ev.view_count) break;
        StrFormatByteSizeW( news->info.file_size, ev.views[news->index].size, ARRAY_SIZE(ev.views[0].size) );
        SendMessageW( ev.list, LVM_REDRAWITEMS, news->index, news->index );
        break;
    }
}

static void stop( void )
{
    if (ev.find) DestroyWindow( ev.find );
    evt_stop_reader( ev.reader );
    ev.reader = NULL;
    ev.reader_id++;   /* news of the old thread that are still on their way are not for us */
}

/* reads what is shown from the start */
static void restart( void )
{
    struct evt_target *targets;
    int i;

    stop();
    SendMessageW( ev.list, LVM_SETITEMCOUNT, 0, 0 );
    free_records();
    ev.loaded = ev.complete = FALSE;
    ev.status = 0;
    ev.reading = TRUE;
    if (ev.current >= 0) ev.reader = evt_read( ev.hwnd, ev.reader_id, &view()->target );
    else if ((targets = malloc( EVT_MAX_VIEWS * sizeof(*targets) )))
    {
        for (i = 0; i < ev.view_count; i++) targets[i] = ev.views[i].target;
        ev.reader = evt_read_sizes( ev.hwnd, ev.reader_id, targets, ev.view_count );
        free( targets );
    }
    if (ev.current >= 0 && !ev.reader) ev.status = ERROR_NOT_ENOUGH_MEMORY;
    show_body();
    show_rows( 0 );
}

void evt_show( int index )
{
    if (index != ev.current) evt_free_text_caches();
    ev.current = index;
    ev.sort = -1;
    ev.backwards = index >= 0 && !view()->oldest_first;
    select_row( -1, FALSE );
    set_columns();
    restart();
    ShowWindow( ev.hwnd, SW_SHOW );
}

void evt_hide( void )
{
    ShowWindow( ev.hwnd, SW_HIDE );
    if (ev.current == -2) return;
    stop();
    SendMessageW( ev.list, LVM_SETITEMCOUNT, 0, 0 );
    free_records();
    ev.current = -2;
}

void evt_refresh( void )
{
    if (ev.current >= 0 && !view()->target.file) evt_wake_reader( ev.reader );
    else if (ev.current != -2) restart();
}

/* ------------------------------------------------------------------------------------------------ files */

static BOOL ask_path( HWND owner, BOOL save, UINT filter_id, WCHAR *path, enum evt_format *format )
{
    OPENFILENAMEW ofn = { sizeof(ofn) };
    WCHAR filter[300], *p;
    const WCHAR *ext;

    lstrcpynW( filter, cm_string( filter_id ), ARRAY_SIZE(filter) - 1 );
    filter[lstrlenW( filter ) + 1] = 0;
    for (p = filter; *p; p++) if (*p == '|') *p = 0;   /* a string of a resource cannot hold the separators */
    path[0] = 0;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = filter_id == IDS_EVT_LIST_FILTER ? L"txt" : L"evt";
    ofn.Flags = OFN_EXPLORER | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST |
                (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW( &ofn ) : GetOpenFileNameW( &ofn ))) return FALSE;
    /* the name decides; the type in the dialog only for a name with another ending */
    ext = PathFindExtensionW( path );
    if (!lstrcmpiW( ext, L".txt" )) *format = EVT_FORMAT_TEXT;
    else if (!lstrcmpiW( ext, L".csv" )) *format = EVT_FORMAT_CSV;
    else if (!lstrcmpiW( ext, L".evt" )) *format = EVT_FORMAT_EVT;
    else *format = ofn.nFilterIndex - 1 + (filter_id == IDS_EVT_LIST_FILTER ? EVT_FORMAT_TEXT : EVT_FORMAT_EVT);
    return TRUE;
}

static void open_file( HWND owner )
{
    enum evt_format format;
    WCHAR path[MAX_PATH];
    int index;

    if (!ask_path( owner, FALSE, IDS_EVT_OPEN_FILTER, path, &format )) return;
    if ((index = add_view( path, TRUE, PathFindFileNameW( path ), TRUE )) < 0)
    {
        MessageBoxW( owner, cm_string( IDS_EVT_TOO_MANY ), cm_string( IDS_EVT_TITLE ), MB_OK | MB_ICONWARNING );
        return;
    }
    cm_add_log( index );
    cm_select_log( index );
}

/* the whole log whatever the filter shows, as on Windows; or with rows_only the list as it is seen */
static void save( HWND owner, BOOL rows_only )
{
    struct evt_writer writer;
    enum evt_format format;
    WCHAR path[MAX_PATH];
    HCURSOR cursor;
    size_t i;
    DWORD err;

    if (!ask_path( owner, TRUE, rows_only ? IDS_EVT_LIST_FILTER : IDS_EVT_SAVE_FILTER, path, &format )) return;
    if (ev.current < 0) return;
    if (!ev.loaded || !ev.complete)
    {
        message( owner, IDS_EVT_SAVE_ERROR, path, ev.status ? ev.status : ERROR_NOT_READY );
        return;
    }
    if (rows_only && format == EVT_FORMAT_EVT) format = EVT_FORMAT_TEXT;   /* a list is not a log */
    cursor = SetCursor( LoadCursorW( NULL, (LPCWSTR)IDC_WAIT ) );
    evt_writer_open( &writer, path, format, log_name() );
    if (rows_only) for (i = 0; i < ev.row_count && !writer.err; i++) evt_writer_add( &writer, row( (int)i ) );
    else for (i = 0; i < ev.record_count && !writer.err; i++)
        evt_writer_add( &writer, ev.records[format != EVT_FORMAT_EVT && !view()->oldest_first ? ev.record_count - 1 - i : i] );
    err = evt_writer_close( &writer );
    SetCursor( cursor );
    if (err) message( owner, IDS_EVT_SAVE_ERROR, path, err );
}

/* asks to save the events first, and clears the log; TRUE when it is cleared */
static BOOL clear( HWND owner )
{
    struct evt_writer writer;
    enum evt_format format = EVT_FORMAT_EVT;
    WCHAR text[400], path[MAX_PATH], name[EVT_NAME_MAX], log[EVT_NAME_MAX];
    HCURSOR cursor;
    DWORD err;
    BOOL file;

    lstrcpynW( name, view()->name, ARRAY_SIZE(name) );
    lstrcpynW( log, log_name(), ARRAY_SIZE(log) );
    swprintf( text, ARRAY_SIZE(text), cm_string( IDS_EVT_CLEAR_ASK ), name );
    switch (MessageBoxW( owner, text, cm_string( IDS_EVT_TITLE ), MB_YESNOCANCEL | MB_ICONQUESTION ))
    {
    case IDYES: file = TRUE; break;
    case IDNO: file = FALSE; break;
    default: return FALSE;
    }
    if (file && !ask_path( owner, TRUE, IDS_EVT_SAVE_FILTER, path, &format )) return FALSE;
    cursor = SetCursor( LoadCursorW( NULL, (LPCWSTR)IDC_WAIT ) );
    if (file)
    {
        DWORD write_err;

        err = 0;
        if (!evt_writer_open( &writer, path, format, log ))
        {
            err = evt_clear( log, &writer );
            if (err && !writer.keep) writer.err = err;   /* the file has only a part of the log: it is removed */
        }
        write_err = evt_writer_close( &writer );
        SetCursor( cursor );
        if (write_err && !err)
        {
            message( owner, IDS_EVT_SAVE_ERROR, writer.keep ? writer.tmp_path : path, write_err );
            if (writer.keep) evt_refresh();
            return writer.keep;
        }
    }
    else
    {
        err = evt_clear( log, NULL );
        SetCursor( cursor );
    }
    if (refused( err )) cm_offer_elevation( owner );
    else if (err) message( owner, IDS_EVT_CLEAR_ERROR, name, err );
    else evt_refresh();
    return !err;
}

/* ------------------------------------------------------------------------------------------------ Event Properties */

static void fill_data( HWND dlg, const EVENTLOGRECORD *rec )
{
    WCHAR *data = evt_data_text( rec, ev.data_words );

    SetDlgItemTextW( dlg, IDC_EVT_DATA, data ? data : L"" );
    EnableWindow( GetDlgItem( dlg, IDC_EVT_BYTES ), rec->DataLength );
    EnableWindow( GetDlgItem( dlg, IDC_EVT_WORDS ), rec->DataLength );
    free( data );
}

static void fill_event( HWND dlg )
{
    static const struct { int id; enum evt_column column; } fields[] =
    {
        { IDC_EVT_DATE, EVT_COL_DATE }, { IDC_EVT_TIME, EVT_COL_TIME }, { IDC_EVT_TYPE_NAME, EVT_COL_TYPE },
        { IDC_EVT_SOURCE, EVT_COL_SOURCE }, { IDC_EVT_CATEGORY, EVT_COL_CATEGORY }, { IDC_EVT_ID, EVT_COL_EVENT },
        { IDC_EVT_COMPUTER, EVT_COL_COMPUTER },
    };
    const EVENTLOGRECORD *rec = row( selected_row() );
    WCHAR buffer[2 * EVT_NAME_MAX], *description;
    unsigned int i;

    enable_arrows();
    if (!rec) return;   /* the log has dropped it meanwhile: what was read stays */
    for (i = 0; i < ARRAY_SIZE(fields); i++)
    {
        evt_column_text( log_name(), rec, fields[i].column, buffer, ARRAY_SIZE(buffer) );
        SetDlgItemTextW( dlg, fields[i].id, buffer );
    }
    evt_user_text( rec, TRUE, buffer, ARRAY_SIZE(buffer) );
    SetDlgItemTextW( dlg, IDC_EVT_USER, buffer );
    description = evt_description( log_name(), rec );
    SetDlgItemTextW( dlg, IDC_EVT_DESCRIPTION, description ? description : L"" );
    free( description );
    fill_data( dlg, rec );
}

/* the text of a control of any length; free() it */
static WCHAR *control_text( HWND dlg, int id )
{
    HWND control = GetDlgItem( dlg, id );
    int len = GetWindowTextLengthW( control ) + 1;
    WCHAR *text = calloc( len, sizeof(*text) );

    if (text) GetWindowTextW( control, text, len );
    return text;
}

/* the event as Windows puts it on the clipboard: a line for each field, then the description and the data */
static void copy_event( HWND dlg )
{
    static const int fields[] = { IDC_EVT_TYPE_NAME, IDC_EVT_SOURCE, IDC_EVT_CATEGORY, IDC_EVT_ID, IDC_EVT_DATE, IDC_EVT_TIME,
                                  IDC_EVT_USER, IDC_EVT_COMPUTER, IDC_EVT_DESCRIPTION, IDC_EVT_DATA };
    struct evt_text text = { NULL };
    WCHAR labels[1024], *label, *end, *value;
    HGLOBAL memory;
    unsigned int i;

    lstrcpynW( labels, cm_string( IDS_EVT_COPY ), ARRAY_SIZE(labels) );
    for (i = 0, label = labels; i < ARRAY_SIZE(fields) && label; i++, label = end)
    {
        if ((end = wcschr( label, '|' ))) *end++ = 0;
        value = control_text( dlg, fields[i] );
        if (fields[i] != IDC_EVT_DATA || (value && value[0]))
        {
            evt_add( &text, label );
            evt_add( &text, value ? value : L"" );
            evt_add( &text, L"\r\n" );
        }
        free( value );
    }
    if (text.s && !text.failed && (memory = GlobalAlloc( GMEM_MOVEABLE, (text.len + 1) * sizeof(WCHAR) )))
    {
        void *dst = GlobalLock( memory );
        if (dst)
        {
            memcpy( dst, text.s, (text.len + 1) * sizeof(WCHAR) );
            GlobalUnlock( memory );
            if (OpenClipboard( dlg ))
            {
                EmptyClipboard();
                if (SetClipboardData( CF_UNICODETEXT, memory )) memory = NULL;
                CloseClipboard();
            }
        }
        if (memory) GlobalFree( memory );
    }
    free( text.s );
}

static INT_PTR CALLBACK event_proc( HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam )
{
    static HFONT arrows, fixed;
    static HICON copy;
    HDC dc;

    switch (msg)
    {
    case WM_INITDIALOG:
        ev.event = dlg;
        /* Marlett has the arrows of the scroll bars */
        arrows = CreateFontW( GetSystemMetrics( SM_CYSMICON ), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, SYMBOL_CHARSET,
                              0, 0, 0, 0, L"Marlett" );
        dc = GetDC( dlg );
        fixed = CreateFontW( -MulDiv( 9, GetDeviceCaps( dc, LOGPIXELSY ), 72 ), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, 0, 0, 0, FIXED_PITCH, L"Courier New" );
        ReleaseDC( dlg, dc );
        copy = shell_icon( ICON_COPY );
        SendDlgItemMessageW( dlg, IDC_EVT_PREVIOUS, WM_SETFONT, (WPARAM)arrows, FALSE );
        SendDlgItemMessageW( dlg, IDC_EVT_NEXT, WM_SETFONT, (WPARAM)arrows, FALSE );
        SendDlgItemMessageW( dlg, IDC_EVT_DATA, WM_SETFONT, (WPARAM)fixed, FALSE );
        SendDlgItemMessageW( dlg, IDC_EVT_COPY, BM_SETIMAGE, IMAGE_ICON, (LPARAM)copy );
        CheckRadioButton( dlg, IDC_EVT_BYTES, IDC_EVT_WORDS, ev.data_words ? IDC_EVT_WORDS : IDC_EVT_BYTES );
        fill_event( dlg );
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_EVT_PREVIOUS:
        case IDC_EVT_NEXT:
        {
            int index = selected_row() + (LOWORD(wparam) == IDC_EVT_NEXT ? 1 : -1);

            if (row( index )) select_row( index, TRUE );
            fill_event( dlg );
            return TRUE;
        }
        case IDC_EVT_BYTES:
        case IDC_EVT_WORDS:
        {
            const EVENTLOGRECORD *rec = row( selected_row() );

            ev.data_words = LOWORD(wparam) == IDC_EVT_WORDS;
            if (rec) fill_data( dlg, rec );
            return TRUE;
        }
        case IDC_EVT_COPY:
            copy_event( dlg );
            return TRUE;
        }
        break;

    case WM_DESTROY:
        ev.event = NULL;
        DeleteObject( arrows );
        DeleteObject( fixed );
        DestroyIcon( copy );
        break;
    }
    return FALSE;
}

static void show_event( HWND owner )
{
    PROPSHEETPAGEW page = { sizeof(page) };
    PROPSHEETHEADERW header = { sizeof(header) };

    if (!row( selected_row() )) return;
    page.hInstance = compmgmt_module;
    page.pszTemplate = MAKEINTRESOURCEW( IDD_EVT_EVENT );
    page.pfnDlgProc = event_proc;
    header.dwFlags = PSH_PROPSHEETPAGE | PSH_NOCONTEXTHELP;
    header.hwndParent = owner;
    header.hInstance = compmgmt_module;
    header.pszCaption = cm_string( IDS_EVT_EVENT_TITLE );
    header.nPages = 1;
    header.ppsp = &page;
    PropertySheetW( &header );
}

/* ------------------------------------------------------------------------------------------------ Filter and Find */

static void add_once( HWND combo, const WCHAR *text )
{
    if (SendMessageW( combo, CB_FINDSTRINGEXACT, -1, (LPARAM)text ) == CB_ERR) SendMessageW( combo, CB_ADDSTRING, 0, (LPARAM)text );
}

/* The sources that are registered for the log and the ones its events have; the categories the events of the chosen source
 * have. Both lists start with "(All)", which stands for an empty text in the criteria. */
static void fill_combo( HWND dlg, BOOL categories, const WCHAR *source, const WCHAR *chosen )
{
    HWND combo = GetDlgItem( dlg, categories ? IDC_EVT_CATEGORY : IDC_EVT_SOURCE );
    WCHAR text[EVT_NAME_MAX], last[EVT_NAME_MAX] = L"", path[MAX_PATH + ARRAY_SIZE(EVENTLOG_KEY)];
    DWORD len, n;
    HKEY key;
    size_t i;

    SendMessageW( combo, CB_RESETCONTENT, 0, 0 );
    if (!categories && log_name()[0])
    {
        swprintf( path, ARRAY_SIZE(path), L"%ls\\%ls", EVENTLOG_KEY, log_name() );
        if (!RegOpenKeyExW( HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key ))
        {
            for (n = 0; len = ARRAY_SIZE(text), !RegEnumKeyExW( key, n, text, &len, NULL, NULL, NULL, NULL ); n++)
                add_once( combo, text );
            RegCloseKey( key );
        }
    }
    for (i = 0; i < ev.record_count; i++)
    {
        if (categories && source[0] && lstrcmpiW( source, evt_source( ev.records[i] ) )) continue;
        evt_column_text( log_name(), ev.records[i], categories ? EVT_COL_CATEGORY : EVT_COL_SOURCE, text, ARRAY_SIZE(text) );
        if (!text[0] || !lstrcmpW( text, last )) continue;
        add_once( combo, text );
        lstrcpyW( last, text );
    }
    if (chosen[0]) add_once( combo, chosen );   /* the log may have none of them any more */
    SendMessageW( combo, CB_INSERTSTRING, 0, (LPARAM)cm_string( IDS_EVT_ALL ) );
    SendMessageW( combo, CB_SETCURSEL, chosen[0] ? SendMessageW( combo, CB_FINDSTRINGEXACT, -1, (LPARAM)chosen ) : 0, 0 );
}

/* the chosen entry of a combo box, empty for "(All)" */
static void combo_text( HWND dlg, int id, WCHAR *text )
{
    text[0] = 0;
    if (SendDlgItemMessageW( dlg, id, CB_GETCURSEL, 0, 0 ) > 0) GetDlgItemTextW( dlg, id, text, EVT_NAME_MAX );
}

static void enable_time( HWND dlg, int combo )
{
    BOOL on = SendDlgItemMessageW( dlg, combo, CB_GETCURSEL, 0, 0 ) == 1;

    /* the date and the time follow their combo box in resource.h */
    EnableWindow( GetDlgItem( dlg, combo + 1 ), on );
    EnableWindow( GetDlgItem( dlg, combo + 2 ), on );
}

static void fill_time( HWND dlg, int combo, UINT first, BOOL on, DWORD time )
{
    SYSTEMTIME st;

    SendDlgItemMessageW( dlg, combo, CB_RESETCONTENT, 0, 0 );
    SendDlgItemMessageW( dlg, combo, CB_ADDSTRING, 0, (LPARAM)cm_string( first ) );
    SendDlgItemMessageW( dlg, combo, CB_ADDSTRING, 0, (LPARAM)cm_string( IDS_EVT_EVENTS_ON ) );
    SendDlgItemMessageW( dlg, combo, CB_SETCURSEL, on, 0 );
    evt_local_time( time, &st );
    SendDlgItemMessageW( dlg, combo + 1, DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&st );
    SendDlgItemMessageW( dlg, combo + 2, DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&st );
    enable_time( dlg, combo );
}

static BOOL read_time( HWND dlg, int combo, DWORD *time )
{
    SYSTEMTIME date, clock;

    if (SendDlgItemMessageW( dlg, combo, CB_GETCURSEL, 0, 0 ) != 1) return FALSE;
    if (SendDlgItemMessageW( dlg, combo + 1, DTM_GETSYSTEMTIME, 0, (LPARAM)&date ) != GDT_VALID ||
        SendDlgItemMessageW( dlg, combo + 2, DTM_GETSYSTEMTIME, 0, (LPARAM)&clock ) != GDT_VALID)
        return FALSE;
    date.wHour = clock.wHour;
    date.wMinute = clock.wMinute;
    date.wSecond = clock.wSecond;
    date.wMilliseconds = 0;
    *time = evt_unix_time( &date );
    return TRUE;
}

/* the controls Filter and Find share */
static void fill_criteria( HWND dlg, const struct evt_criteria *c )
{
    unsigned int i;

    for (i = 0; i < EVT_TYPE_COUNT; i++) CheckDlgButton( dlg, IDC_EVT_TYPE + i, (c->types >> i) & 1 );
    fill_combo( dlg, FALSE, L"", c->source );
    fill_combo( dlg, TRUE, c->source, c->category );
    if (c->has_event) SetDlgItemInt( dlg, IDC_EVT_ID, c->event, FALSE );
    else SetDlgItemTextW( dlg, IDC_EVT_ID, L"" );
    SetDlgItemTextW( dlg, IDC_EVT_USER, c->user );
    SetDlgItemTextW( dlg, IDC_EVT_COMPUTER, c->computer );
    if (GetDlgItem( dlg, IDC_EVT_FROM ))
    {
        DWORD now, first, last;
        SYSTEMTIME st;

        GetLocalTime( &st );
        now = evt_unix_time( &st );
        first = ev.record_count ? ev.records[0]->TimeGenerated : now;
        last = ev.record_count ? ev.records[ev.record_count - 1]->TimeGenerated : now;
        fill_time( dlg, IDC_EVT_FROM, IDS_EVT_FIRST_EVENT, c->has_from, c->has_from ? c->from : first );
        fill_time( dlg, IDC_EVT_TO, IDS_EVT_LAST_EVENT, c->has_to, c->has_to ? c->to : last );
    }
    else SetDlgItemTextW( dlg, IDC_EVT_DESCRIPTION, c->description );
}

static void read_criteria( HWND dlg, struct evt_criteria *c )
{
    unsigned int i;

    memset( c, 0, sizeof(*c) );
    for (i = 0; i < EVT_TYPE_COUNT; i++) if (IsDlgButtonChecked( dlg, IDC_EVT_TYPE + i )) c->types |= 1 << i;
    combo_text( dlg, IDC_EVT_SOURCE, c->source );
    combo_text( dlg, IDC_EVT_CATEGORY, c->category );
    c->event = GetDlgItemInt( dlg, IDC_EVT_ID, &c->has_event, FALSE );
    GetDlgItemTextW( dlg, IDC_EVT_USER, c->user, ARRAY_SIZE(c->user) );
    GetDlgItemTextW( dlg, IDC_EVT_COMPUTER, c->computer, ARRAY_SIZE(c->computer) );
    if (GetDlgItem( dlg, IDC_EVT_FROM ))
    {
        c->has_from = read_time( dlg, IDC_EVT_FROM, &c->from );
        c->has_to = read_time( dlg, IDC_EVT_TO, &c->to );
    }
    else GetDlgItemTextW( dlg, IDC_EVT_DESCRIPTION, c->description, ARRAY_SIZE(c->description) );
}

static void init_criteria( HWND dlg )
{
    SendDlgItemMessageW( dlg, IDC_EVT_ID, EM_LIMITTEXT, 5, 0 );
    SendDlgItemMessageW( dlg, IDC_EVT_USER, EM_LIMITTEXT, EVT_NAME_MAX - 1, 0 );
    SendDlgItemMessageW( dlg, IDC_EVT_COMPUTER, EM_LIMITTEXT, EVT_NAME_MAX - 1, 0 );
    SendDlgItemMessageW( dlg, IDC_EVT_DESCRIPTION, EM_LIMITTEXT, EVT_NAME_MAX - 1, 0 );
}

/* a source was chosen: its categories */
static void source_chosen( HWND dlg )
{
    WCHAR source[EVT_NAME_MAX];

    combo_text( dlg, IDC_EVT_SOURCE, source );
    fill_combo( dlg, TRUE, source, L"" );
}

static BOOL is_default( const struct evt_criteria *c )
{
    struct evt_criteria all;

    default_criteria( &all );
    return !memcmp( c, &all, sizeof(all) );
}

/* DWLP_USER says whether something was changed: 0 while the page is being filled, 1 no, 2 yes */
static INT_PTR CALLBACK filter_proc( HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam )
{
    struct evt_criteria all;
    struct evt_view *v = view();
    BOOL changed = FALSE;

    switch (msg)
    {
    case WM_INITDIALOG:
        init_criteria( dlg );
        fill_criteria( dlg, &v->filter );
        /* View, Filter means the filter even if it stays as it was; a look at this page does not */
        SetWindowLongPtrW( dlg, DWLP_USER, ((PROPSHEETPAGEW *)lparam)->lParam ? 2 : 1 );
        return TRUE;

    case WM_COMMAND:
        if (!GetWindowLongPtrW( dlg, DWLP_USER )) break;
        if (LOWORD(wparam) == IDC_EVT_DEFAULTS)
        {
            default_criteria( &all );
            fill_criteria( dlg, &all );
            changed = TRUE;
        }
        else if (HIWORD(wparam) == CBN_SELCHANGE)
        {
            if (LOWORD(wparam) == IDC_EVT_SOURCE) source_chosen( dlg );
            else if (LOWORD(wparam) != IDC_EVT_CATEGORY) enable_time( dlg, LOWORD(wparam) );
            changed = TRUE;
        }
        else if (HIWORD(wparam) == EN_CHANGE) changed = TRUE;
        else if (HIWORD(wparam) == BN_CLICKED && LOWORD(wparam) - IDC_EVT_TYPE < EVT_TYPE_COUNT) changed = TRUE;
        break;

    case WM_NOTIFY:
        if (((NMHDR *)lparam)->code == DTN_DATETIMECHANGE) changed = GetWindowLongPtrW( dlg, DWLP_USER ) != 0;
        else if (((NMHDR *)lparam)->code == PSN_APPLY)
        {
            if (v && GetWindowLongPtrW( dlg, DWLP_USER ) == 2)
            {
                read_criteria( dlg, &v->filter );
                v->filtered = !is_default( &v->filter );
                rebuild_rows( selected_number() );
                SetWindowLongPtrW( dlg, DWLP_USER, 1 );
            }
            SetWindowLongPtrW( dlg, DWLP_MSGRESULT, PSNRET_NOERROR );
            return TRUE;
        }
        break;
    }
    if (changed)
    {
        SetWindowLongPtrW( dlg, DWLP_USER, 2 );
        SendMessageW( GetParent( dlg ), PSM_CHANGED, (WPARAM)dlg, 0 );
    }
    return changed;
}

static BOOL find_from( int index, int step, int end )
{
    for (; index != end; index += step)
    {
        if (!row( index ) || !evt_match( log_name(), row( index ), &ev.wanted )) continue;
        select_row( index, TRUE );
        if (ev.event) fill_event( ev.event );   /* Find stays usable next to it */
        return TRUE;
    }
    return FALSE;
}

static void find_next( HWND dlg )
{
    int count = (int)ev.row_count, start = selected_row(), step, end, first;
    HCURSOR cursor;
    BOOL found;

    read_criteria( dlg, &ev.wanted );
    ev.find_up = IsDlgButtonChecked( dlg, IDC_EVT_FIND_UP ) == BST_CHECKED;
    step = ev.find_up ? -1 : 1;
    end = ev.find_up ? -1 : count;
    first = ev.find_up ? count - 1 : 0;
    cursor = SetCursor( LoadCursorW( NULL, (LPCWSTR)IDC_WAIT ) );
    found = find_from( start < 0 ? first : start + step, step, end );
    SetCursor( cursor );
    if (found) return;
    /* the end of the list: once more from its other end, up to where this began */
    if (start >= 0 && start != first)
    {
        if (MessageBoxW( dlg, cm_string( IDS_EVT_FIND_WRAP ), cm_string( IDS_EVT_TITLE ), MB_YESNO | MB_ICONQUESTION ) != IDYES)
            return;
        /* the list may have changed while the question was open, or another log was chosen and this window is gone */
        if (!IsWindow( dlg )) return;
        count = (int)ev.row_count;
        first = ev.find_up ? count - 1 : 0;
        if (start > count) start = count;
        if (count && find_from( first, step, ev.find_up ? min( start, count - 1 ) : start )) return;
    }
    MessageBoxW( dlg, cm_string( IDS_EVT_FIND_NOTHING ), cm_string( IDS_EVT_TITLE ), MB_OK | MB_ICONINFORMATION );
}

static INT_PTR CALLBACK find_proc( HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam )
{
    WCHAR title[EVT_NAME_MAX + 50];

    switch (msg)
    {
    case WM_INITDIALOG:
        swprintf( title, ARRAY_SIZE(title), cm_string( IDS_EVT_FIND_TITLE ), view()->name );
        SetWindowTextW( dlg, title );
        init_criteria( dlg );
        fill_criteria( dlg, &ev.wanted );
        CheckRadioButton( dlg, IDC_EVT_FIND_UP, IDC_EVT_FIND_DOWN, ev.find_up ? IDC_EVT_FIND_UP : IDC_EVT_FIND_DOWN );
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDOK:
            find_next( dlg );
            return TRUE;
        case IDCANCEL:
            DestroyWindow( dlg );
            return TRUE;
        case IDC_EVT_DEFAULTS:
            default_criteria( &ev.wanted );
            fill_criteria( dlg, &ev.wanted );
            CheckRadioButton( dlg, IDC_EVT_FIND_UP, IDC_EVT_FIND_DOWN, IDC_EVT_FIND_DOWN );
            return TRUE;
        case IDC_EVT_SOURCE:
            if (HIWORD(wparam) == CBN_SELCHANGE) source_chosen( dlg );
            return TRUE;
        }
        break;

    case WM_DESTROY:
        ev.find = NULL;
        break;
    }
    return FALSE;
}

/* the console's message loop asks this for the Find window, which stays open next to the list, and for the keys of the
 * button that stands there when a log is refused: the console is no dialog box, which would see to them */
BOOL evt_dialog_message( MSG *msg )
{
    if (msg->message == WM_KEYDOWN && ev.button && msg->hwnd == ev.button && (msg->wParam == VK_TAB || msg->wParam == VK_RETURN))
    {
        if (msg->wParam == VK_TAB) SetFocus( GetParent( ev.hwnd ) );   /* the console gives it to the tree */
        else PostMessageW( ev.button, BM_CLICK, 0, 0 );
        return TRUE;
    }
    return ev.find && IsDialogMessageW( ev.find, msg );
}

/* ------------------------------------------------------------------------------------------------ the properties of a log */

static void set_time( HWND dlg, int id, ULONGLONG time )
{
    FILETIME ft = { (DWORD)time, time >> 32 };
    WCHAR date[80], clock[80], text[170] = L"";
    SYSTEMTIME utc, local;

    if (time && FileTimeToSystemTime( &ft, &utc ) && SystemTimeToTzSpecificLocalTime( NULL, &utc, &local ))
    {
        GetDateFormatW( LOCALE_USER_DEFAULT, DATE_LONGDATE, &local, NULL, date, ARRAY_SIZE(date) );
        GetTimeFormatW( LOCALE_USER_DEFAULT, 0, &local, NULL, clock, ARRAY_SIZE(clock) );
        swprintf( text, ARRAY_SIZE(text), L"%ls %ls", date, clock );
    }
    SetDlgItemTextW( dlg, id, text );
}

/* where the service keeps a log (docs/EVENTLOG_DESIGN.md, "Storage") */
static void log_file( const WCHAR *log, WCHAR *path, int size )
{
    WCHAR dir[MAX_PATH];

    if (!GetSystemDirectoryW( dir, ARRAY_SIZE(dir) )) dir[0] = 0;
    if (!lstrcmpiW( log, L"Application" )) log = L"AppEvent";
    else if (!lstrcmpiW( log, L"System" )) log = L"SysEvent";
    else if (!lstrcmpiW( log, L"Security" )) log = L"SecEvent";
    swprintf( path, size, L"%ls\\config\\%ls.evt", dir, log );
}

#define DAY           (24 * 60 * 60)
#define NEVER         0xffffffff     /* Retention: a full log takes nothing more */
#define DEFAULT_KB    512
#define MIN_KB        64             /* the service's smallest, and Windows' step */
#define MAX_KB        4194240
#define MAX_DAYS      365

static void set_retention( HWND dlg, DWORD retention )
{
    int choice = !retention ? IDC_EVT_AS_NEEDED : retention == NEVER ? IDC_EVT_NEVER : IDC_EVT_OLDER;

    CheckDlgButton( dlg, IDC_EVT_AS_NEEDED, choice == IDC_EVT_AS_NEEDED );
    CheckDlgButton( dlg, IDC_EVT_OLDER, choice == IDC_EVT_OLDER );
    CheckDlgButton( dlg, IDC_EVT_NEVER, choice == IDC_EVT_NEVER );
    SetDlgItemInt( dlg, IDC_EVT_DAYS, choice == IDC_EVT_OLDER ? (retention + DAY - 1) / DAY : 7, FALSE );
    EnableWindow( GetDlgItem( dlg, IDC_EVT_DAYS ), choice == IDC_EVT_OLDER );
    EnableWindow( GetDlgItem( dlg, IDC_EVT_DAYS_SPIN ), choice == IDC_EVT_OLDER );
}

static void fill_general( HWND dlg )
{
    static const int settings[] = { IDC_EVT_MAXSIZE, IDC_EVT_MAXSIZE_SPIN, IDC_EVT_AS_NEEDED, IDC_EVT_OLDER, IDC_EVT_DAYS,
                                    IDC_EVT_DAYS_SPIN, IDC_EVT_NEVER, IDC_EVT_DEFAULTS, IDC_EVT_CLEAR };
    const struct evt_view *v = view();
    WCHAR text[MAX_PATH + 100], size[32];
    unsigned int i;

    SetDlgItemTextW( dlg, IDC_EVT_DISPLAY, v->name );
    if (v->target.file) lstrcpynW( text, v->target.path, ARRAY_SIZE(text) );
    else log_file( v->target.path, text, ARRAY_SIZE(text) );
    SetDlgItemTextW( dlg, IDC_EVT_FILE, text );
    StrFormatByteSizeW( ev.info.file_size, size, ARRAY_SIZE(size) );
    swprintf( text, ARRAY_SIZE(text), cm_string( IDS_EVT_SIZE ), size, number_text( ev.info.file_size ) );
    SetDlgItemTextW( dlg, IDC_EVT_SIZE, text );
    set_time( dlg, IDC_EVT_CREATED, ev.info.created );
    set_time( dlg, IDC_EVT_MODIFIED, ev.info.written );
    set_time( dlg, IDC_EVT_ACCESSED, ev.info.read );
    if (v->target.file)   /* a saved file has no settings */
    {
        for (i = 0; i < ARRAY_SIZE(settings); i++) EnableWindow( GetDlgItem( dlg, settings[i] ), FALSE );
        return;
    }
    SetDlgItemInt( dlg, IDC_EVT_MAXSIZE, ev.info.max_size / 1024, FALSE );
    set_retention( dlg, ev.info.retention );
}

/* the log's key: the service watches it and follows at once */
static DWORD write_settings( DWORD max_size, DWORD retention )
{
    WCHAR path[MAX_PATH + ARRAY_SIZE(EVENTLOG_KEY)];
    HKEY key;
    DWORD err;

    if (!log_name()[0] || lstrlenW( log_name() ) >= EVT_NAME_MAX || wcspbrk( log_name(), L"\\/" ))
        return ERROR_INVALID_PARAMETER;
    swprintf( path, ARRAY_SIZE(path), L"%ls\\%ls", EVENTLOG_KEY, log_name() );
    if ((err = RegOpenKeyExW( HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE, &key ))) return err;
    if (!(err = RegSetValueExW( key, L"MaxSize", 0, REG_DWORD, (const BYTE *)&max_size, sizeof(max_size) )))
        err = RegSetValueExW( key, L"Retention", 0, REG_DWORD, (const BYTE *)&retention, sizeof(retention) );
    RegCloseKey( key );
    return err;
}

static BOOL apply_general( HWND dlg )
{
    DWORD kb, days, retention, err;
    BOOL ok;

    kb = GetDlgItemInt( dlg, IDC_EVT_MAXSIZE, &ok, FALSE );
    if (!ok || kb < MIN_KB || kb > MAX_KB)
    {
        MessageBoxW( dlg, cm_string( IDS_EVT_SIZE_RANGE ), cm_string( IDS_EVT_TITLE ), MB_OK | MB_ICONWARNING );
        SetFocus( GetDlgItem( dlg, IDC_EVT_MAXSIZE ) );
        return FALSE;
    }
    kb = (kb + MIN_KB - 1) / MIN_KB * MIN_KB;
    if (IsDlgButtonChecked( dlg, IDC_EVT_NEVER )) retention = NEVER;
    else if (!IsDlgButtonChecked( dlg, IDC_EVT_OLDER )) retention = 0;
    else
    {
        days = GetDlgItemInt( dlg, IDC_EVT_DAYS, &ok, FALSE );
        if (!ok || !days || days > MAX_DAYS)
        {
            MessageBoxW( dlg, cm_string( IDS_EVT_DAYS_RANGE ), cm_string( IDS_EVT_TITLE ), MB_OK | MB_ICONWARNING );
            SetFocus( GetDlgItem( dlg, IDC_EVT_DAYS ) );
            return FALSE;
        }
        retention = days * DAY;
    }
    if (kb * 1024 == ev.info.max_size && retention == ev.info.retention) return TRUE;
    if ((err = write_settings( kb * 1024, retention )))
    {
        if (refused( err )) cm_offer_elevation( dlg );
        else message( dlg, IDS_EVT_PROPS_ERROR, view()->name, err );
        return FALSE;
    }
    ev.info.max_size = kb * 1024;
    ev.info.retention = retention;
    SetDlgItemInt( dlg, IDC_EVT_MAXSIZE, kb, FALSE );
    return TRUE;
}

/* DWLP_USER as in filter_proc */
static INT_PTR CALLBACK general_proc( HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam )
{
    BOOL changed = FALSE;

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        UDACCEL accel = { 0, MIN_KB };

        SendDlgItemMessageW( dlg, IDC_EVT_MAXSIZE_SPIN, UDM_SETRANGE32, MIN_KB, MAX_KB );
        SendDlgItemMessageW( dlg, IDC_EVT_MAXSIZE_SPIN, UDM_SETACCEL, 1, (LPARAM)&accel );
        SendDlgItemMessageW( dlg, IDC_EVT_DAYS_SPIN, UDM_SETRANGE32, 1, MAX_DAYS );
        fill_general( dlg );
        SetWindowLongPtrW( dlg, DWLP_USER, 1 );
        return TRUE;
    }

    case WM_COMMAND:
        if (!GetWindowLongPtrW( dlg, DWLP_USER )) break;
        switch (LOWORD(wparam))
        {
        case IDC_EVT_AS_NEEDED: set_retention( dlg, 0 ); changed = TRUE; break;
        case IDC_EVT_OLDER:
            if (IsWindowEnabled( GetDlgItem( dlg, IDC_EVT_DAYS ) )) break;   /* it is the choice already: the days stay */
            set_retention( dlg, 7 * DAY );
            changed = TRUE;
            break;
        case IDC_EVT_NEVER: set_retention( dlg, NEVER ); changed = TRUE; break;
        case IDC_EVT_MAXSIZE:
        case IDC_EVT_DAYS:
            changed = HIWORD(wparam) == EN_CHANGE;
            break;
        case IDC_EVT_DEFAULTS:
            /* what the service does with a log that has no settings */
            SetDlgItemInt( dlg, IDC_EVT_MAXSIZE, DEFAULT_KB, FALSE );
            set_retention( dlg, 0 );
            changed = TRUE;
            break;
        case IDC_EVT_CLEAR:
            if (view() && !view()->target.file) clear( dlg );
            return TRUE;
        }
        break;

    case WM_NOTIFY:
        if (((NMHDR *)lparam)->code == PSN_APPLY)
        {
            BOOL ok = !view() || GetWindowLongPtrW( dlg, DWLP_USER ) != 2 || apply_general( dlg );

            if (ok) SetWindowLongPtrW( dlg, DWLP_USER, 1 );
            SetWindowLongPtrW( dlg, DWLP_MSGRESULT, ok ? PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE );
            return TRUE;
        }
        break;
    }
    if (changed)
    {
        SetWindowLongPtrW( dlg, DWLP_USER, 2 );
        SendMessageW( GetParent( dlg ), PSM_CHANGED, (WPARAM)dlg, 0 );
    }
    return changed;
}

static void show_log( HWND owner, BOOL filter )
{
    PROPSHEETPAGEW pages[2] = {{0}};
    PROPSHEETHEADERW header = { sizeof(header) };
    WCHAR title[EVT_NAME_MAX + 50];
    int i;

    if (!ev.loaded || ev.current < 0) return;
    for (i = 0; i < 2; i++)
    {
        pages[i].dwSize = sizeof(pages[i]);
        pages[i].hInstance = compmgmt_module;
        pages[i].pszTemplate = MAKEINTRESOURCEW( i ? IDD_EVT_FILTER : IDD_EVT_GENERAL );
        pages[i].pfnDlgProc = i ? filter_proc : general_proc;
        pages[i].lParam = filter;
    }
    swprintf( title, ARRAY_SIZE(title), cm_string( IDS_EVT_LOG_TITLE ), view()->name );
    header.dwFlags = PSH_PROPSHEETPAGE | PSH_NOCONTEXTHELP;
    header.hwndParent = owner;
    header.hInstance = compmgmt_module;
    header.pszCaption = title;
    header.nPages = 2;
    header.nStartPage = filter ? 1 : 0;
    header.ppsp = pages;
    PropertySheetW( &header );
}

/* ------------------------------------------------------------------------------------------------ the columns */

static void add_column( HWND dlg, int id, int index, enum evt_column column )
{
    index = (int)SendDlgItemMessageW( dlg, id, LB_INSERTSTRING, index, (LPARAM)cm_string( IDS_EVT_COL + column ) );
    SendDlgItemMessageW( dlg, id, LB_SETITEMDATA, index, column );
    SendDlgItemMessageW( dlg, id, LB_SETCURSEL, index, 0 );
}

static void fill_columns( HWND dlg, const enum evt_column *columns, int count )
{
    int i, j;

    SendDlgItemMessageW( dlg, IDC_EVT_HIDDEN, LB_RESETCONTENT, 0, 0 );
    SendDlgItemMessageW( dlg, IDC_EVT_SHOWN, LB_RESETCONTENT, 0, 0 );
    for (i = 0; i < count; i++) add_column( dlg, IDC_EVT_SHOWN, -1, columns[i] );
    for (i = 0; i < EVT_COL_COUNT; i++)
    {
        for (j = 0; j < count && (int)columns[j] != i; j++) {}
        if (j == count) add_column( dlg, IDC_EVT_HIDDEN, -1, i );
    }
}

/* the first column has the picture and stays where it is, as in Windows' console */
static void enable_columns( HWND dlg )
{
    int hidden = (int)SendDlgItemMessageW( dlg, IDC_EVT_HIDDEN, LB_GETCURSEL, 0, 0 );
    int shown = (int)SendDlgItemMessageW( dlg, IDC_EVT_SHOWN, LB_GETCURSEL, 0, 0 );
    int count = (int)SendDlgItemMessageW( dlg, IDC_EVT_SHOWN, LB_GETCOUNT, 0, 0 );

    EnableWindow( GetDlgItem( dlg, IDC_EVT_ADD ), hidden >= 0 );
    EnableWindow( GetDlgItem( dlg, IDC_EVT_REMOVE ), shown > 0 );
    EnableWindow( GetDlgItem( dlg, IDC_EVT_MOVE_UP ), shown > 1 );
    EnableWindow( GetDlgItem( dlg, IDC_EVT_MOVE_DOWN ), shown > 0 && shown < count - 1 );
    /* a button that is grayed under the focus loses it, and the keyboard would reach nothing any more */
    if (!GetFocus()) SetFocus( GetDlgItem( dlg, IDC_EVT_SHOWN ) );
}

/* the chosen column of one list goes to a place in the other list, or in the same one */
static void move_column( HWND dlg, int from, int to, int place )
{
    int index = (int)SendDlgItemMessageW( dlg, from, LB_GETCURSEL, 0, 0 );
    int column;

    if (index < 0) return;
    column = (int)SendDlgItemMessageW( dlg, from, LB_GETITEMDATA, index, 0 );
    SendDlgItemMessageW( dlg, from, LB_DELETESTRING, index, 0 );
    add_column( dlg, to, place, column );
    if (from != to && SendDlgItemMessageW( dlg, from, LB_SETCURSEL, index, 0 ) == LB_ERR)
        SendDlgItemMessageW( dlg, from, LB_SETCURSEL, index - 1, 0 );
}

static INT_PTR CALLBACK columns_proc( HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam )
{
    int i, shown;

    switch (msg)
    {
    case WM_INITDIALOG:
        fill_columns( dlg, ev.columns, ev.column_count );
        enable_columns( dlg );
        return TRUE;

    case WM_COMMAND:
        shown = (int)SendDlgItemMessageW( dlg, IDC_EVT_SHOWN, LB_GETCURSEL, 0, 0 );
        switch (LOWORD(wparam))
        {
        case IDC_EVT_ADD: move_column( dlg, IDC_EVT_HIDDEN, IDC_EVT_SHOWN, -1 ); break;
        case IDC_EVT_REMOVE: move_column( dlg, IDC_EVT_SHOWN, IDC_EVT_HIDDEN, -1 ); break;
        case IDC_EVT_MOVE_UP: move_column( dlg, IDC_EVT_SHOWN, IDC_EVT_SHOWN, shown - 1 ); break;
        case IDC_EVT_MOVE_DOWN: move_column( dlg, IDC_EVT_SHOWN, IDC_EVT_SHOWN, shown + 1 ); break;
        case IDC_EVT_DEFAULTS:
        {
            enum evt_column all[EVT_COL_COUNT];

            for (i = 0; i < EVT_COL_COUNT; i++) all[i] = i;
            fill_columns( dlg, all, EVT_COL_COUNT );
            break;
        }
        case IDOK:
            ev.column_count = (int)SendDlgItemMessageW( dlg, IDC_EVT_SHOWN, LB_GETCOUNT, 0, 0 );
            for (i = 0; i < ev.column_count; i++)
                ev.columns[i] = (enum evt_column)SendDlgItemMessageW( dlg, IDC_EVT_SHOWN, LB_GETITEMDATA, i, 0 );
            EndDialog( dlg, IDOK );
            return TRUE;
        case IDCANCEL:
            EndDialog( dlg, IDCANCEL );
            return TRUE;
        }
        enable_columns( dlg );
        return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------------------------------------ the menus */

/* the snap-in's commands at the top of the Action menu (or of the tree's menu), and the state of the console's own */
void evt_update_action( HMENU menu, BOOL shown )
{
    static const UINT ids[] = { IDM_EVT_OPEN, IDM_EVT_SAVEAS, IDM_EVT_NEWVIEW, IDM_EVT_CLEAR, IDM_EVT_DELETE, IDM_EVT_CONNECT };
    const struct evt_view *v = view();
    UINT readable = MF_BYPOSITION | (ev.loaded ? MF_ENABLED : MF_GRAYED);
    BOOL whole = ev.loaded && ev.complete;   /* half of a log must not be saved as the log */
    unsigned int i, n = 0;

    for (i = 0; i < ARRAY_SIZE(ids); i++) DeleteMenu( menu, ids[i], MF_BYCOMMAND );
    /* of a submenu GetMenuState also gives the number of items, which can look like a separator */
    if (!GetSubMenu( menu, 0 ) && (GetMenuState( menu, 0, MF_BYPOSITION ) & MF_SEPARATOR)) DeleteMenu( menu, 0, MF_BYPOSITION );
    EnableMenuItem( menu, IDM_EXPORT, MF_BYCOMMAND | (shown && v && whole && ev.row_count ? MF_ENABLED : MF_GRAYED) );
    if (!shown) return;
    /* there is one computer: the logs of others would come over Windows' remote procedure calls */
    if (!v) InsertMenuW( menu, n++, MF_BYPOSITION | MF_GRAYED, IDM_EVT_CONNECT, L"&Connect to another computer..." );
    InsertMenuW( menu, n++, MF_BYPOSITION, IDM_EVT_OPEN, L"&Open Log File..." );
    if (v)
    {
        InsertMenuW( menu, n++, MF_BYPOSITION | (whole ? MF_ENABLED : MF_GRAYED), IDM_EVT_SAVEAS, L"Save Log File &As..." );
        InsertMenuW( menu, n++, MF_BYPOSITION, IDM_EVT_NEWVIEW, L"New Log &View" );
        InsertMenuW( menu, n++, v->target.file ? MF_BYPOSITION | MF_GRAYED : readable, IDM_EVT_CLEAR, L"&Clear all Events" );
        InsertMenuW( menu, n++, MF_BYPOSITION | (v->added ? MF_ENABLED : MF_GRAYED), IDM_EVT_DELETE, L"&Delete" );
    }
    InsertMenuW( menu, n, MF_BYPOSITION | MF_SEPARATOR, 0, NULL );
    EnableMenuItem( menu, IDM_PROPERTIES, MF_BYCOMMAND | (v && ev.loaded ? MF_ENABLED : MF_GRAYED) );
}

/* the whole View menu; menu is empty */
void evt_fill_view_menu( HMENU menu )
{
    const struct evt_view *v = view();
    UINT flags = v ? MF_STRING : MF_STRING | MF_GRAYED;

    AppendMenuW( menu, flags, IDM_EVT_COLUMNS, L"A&dd/Remove Columns..." );
    AppendMenuW( menu, MF_SEPARATOR, 0, NULL );
    AppendMenuW( menu, flags, IDM_EVT_ALL, L"&All Records" );
    AppendMenuW( menu, ev.loaded ? flags : flags | MF_GRAYED, IDM_EVT_FILTER, L"Fi&lter..." );
    AppendMenuW( menu, MF_SEPARATOR, 0, NULL );
    AppendMenuW( menu, flags, IDM_EVT_NEWEST, L"&Newest First" );
    AppendMenuW( menu, flags, IDM_EVT_OLDEST, L"&Oldest First" );
    AppendMenuW( menu, MF_SEPARATOR, 0, NULL );
    AppendMenuW( menu, ev.loaded ? flags : flags | MF_GRAYED, IDM_EVT_FIND, L"&Find..." );
    if (!v) return;
    CheckMenuRadioItem( menu, IDM_EVT_ALL, IDM_EVT_FILTER, v->filtered ? IDM_EVT_FILTER : IDM_EVT_ALL, MF_BYCOMMAND );
    if (ev.sort < 0)
        CheckMenuRadioItem( menu, IDM_EVT_NEWEST, IDM_EVT_OLDEST, ev.backwards ? IDM_EVT_NEWEST : IDM_EVT_OLDEST, MF_BYCOMMAND );
}

/* the menu of a node of the tree; its commands go to the console's window */
void evt_tree_menu( HWND owner, int x, int y )
{
    HMENU menu = CreatePopupMenu(), view_menu = CreatePopupMenu();

    evt_fill_view_menu( view_menu );
    AppendMenuW( menu, MF_POPUP, (UINT_PTR)view_menu, L"&View" );
    AppendMenuW( menu, MF_SEPARATOR, 0, NULL );
    AppendMenuW( menu, MF_STRING, IDM_REFRESH, L"R&efresh" );
    AppendMenuW( menu, MF_STRING, IDM_EXPORT, L"Export &List..." );
    AppendMenuW( menu, MF_SEPARATOR, 0, NULL );
    AppendMenuW( menu, MF_STRING, IDM_EVT_LOG, L"P&roperties" );
    evt_update_action( menu, TRUE );
    EnableMenuItem( menu, IDM_EVT_LOG, MF_BYCOMMAND | (view() && ev.loaded ? MF_ENABLED : MF_GRAYED) );
    TrackPopupMenu( menu, TPM_RIGHTBUTTON, x, y, 0, owner, NULL );
    DestroyMenu( menu );
}

static void list_menu( HWND owner, int x, int y )
{
    HMENU menu;
    RECT rect = {0};
    POINT pt;
    int index = selected_row();

    if (ev.current < 0) return;
    if (x == -1 && y == -1)   /* from the keyboard: at the selected event */
    {
        if (index < 0) return;
        rect.left = LVIR_LABEL;
        SendMessageW( ev.list, LVM_GETITEMRECT, index, (LPARAM)&rect );
        pt.x = rect.left;
        pt.y = rect.bottom;
        ClientToScreen( ev.list, &pt );
        x = pt.x;
        y = pt.y;
    }
    menu = CreatePopupMenu();
    if (index >= 0)
    {
        AppendMenuW( menu, MF_STRING, IDM_EVT_EVENT, L"P&roperties" );
        SetMenuDefaultItem( menu, IDM_EVT_EVENT, FALSE );
    }
    else evt_fill_view_menu( menu );
    AppendMenuW( menu, MF_SEPARATOR, 0, NULL );
    AppendMenuW( menu, MF_STRING, IDM_REFRESH, L"R&efresh" );
    TrackPopupMenu( menu, TPM_RIGHTBUTTON, x, y, 0, owner, NULL );
    DestroyMenu( menu );
}

static void set_order( BOOL backwards )
{
    DWORD keep = selected_number();

    view()->oldest_first = !backwards;
    ev.backwards = backwards;
    if (ev.sort >= 0)
    {
        ev.sort = -1;
        add_rows( 0 );
    }
    show_rows( keep );
    if (selected_row() >= 0) SendMessageW( ev.list, LVM_ENSUREVISIBLE, selected_row(), FALSE );
}

static void new_view( HWND owner )
{
    const struct evt_view *v = view();
    WCHAR name[EVT_NAME_MAX];
    int index, n = 2, i;

    /* "System (2)", or the next number that is free */
    do
    {
        swprintf( name, ARRAY_SIZE(name), cm_string( IDS_EVT_COPY_VIEW ), v->name, n++ );
        name[ARRAY_SIZE(name) - 1] = 0;
        for (i = 0; i < ev.view_count && lstrcmpiW( ev.views[i].name, name ); i++) {}
    } while (i < ev.view_count && n < 100);
    if ((index = add_view( v->target.path, v->target.file, name, TRUE )) < 0)
    {
        MessageBoxW( owner, cm_string( IDS_EVT_TOO_MANY ), cm_string( IDS_EVT_TITLE ), MB_OK | MB_ICONWARNING );
        return;
    }
    cm_add_log( index );
    cm_select_log( index );
}

/* takes a view that was added out of the tree; no log and no file is deleted */
static void delete_view( void )
{
    int index = ev.current;

    if (!view()->added) return;
    cm_select_log( -1 );
    ev.view_count--;
    memmove( &ev.views[index], &ev.views[index + 1], (ev.view_count - index) * sizeof(*ev.views) );
    cm_remove_log( index );
    evt_refresh();
}

void evt_command( HWND owner, UINT command )
{
    if (command == IDM_EVT_OPEN) open_file( owner );
    if (ev.current < 0) return;
    switch (command)
    {
    case IDM_EVT_SAVEAS: if (ev.loaded && ev.complete) save( owner, FALSE ); break;
    case IDM_EXPORT: if (ev.loaded && ev.complete && ev.row_count) save( owner, TRUE ); break;
    case IDM_EVT_CLEAR: if (ev.loaded && !view()->target.file) clear( owner ); break;
    case IDM_EVT_NEWVIEW: new_view( owner ); break;
    case IDM_EVT_DELETE: delete_view(); break;
    case IDM_EVT_FILTER: show_log( owner, TRUE ); break;
    case IDM_EVT_LOG: show_log( owner, FALSE ); break;
    case IDM_EVT_EVENT: show_event( owner ); break;
    case IDM_PROPERTIES:
        /* of what has the focus, as in Windows' console: an event of the list, or the log in the tree */
        if (GetFocus() == ev.list && selected_row() >= 0) show_event( owner );
        else show_log( owner, FALSE );
        break;
    case IDM_EVT_ALL:
        view()->filtered = FALSE;
        rebuild_rows( selected_number() );
        break;
    case IDM_EVT_NEWEST:
    case IDM_EVT_OLDEST:
        set_order( command == IDM_EVT_NEWEST );
        break;
    case IDM_EVT_FIND:
        if (!ev.loaded) break;
        if (ev.find) SetForegroundWindow( ev.find );
        else if ((ev.find = CreateDialogParamW( compmgmt_module, MAKEINTRESOURCEW( IDD_EVT_FIND ), owner, find_proc, 0 )))
            ShowWindow( ev.find, SW_SHOW );
        break;
    case IDM_EVT_COLUMNS:
    {
        DWORD keep = selected_number();

        if (DialogBoxParamW( compmgmt_module, MAKEINTRESOURCEW( IDD_EVT_COLUMNS ), owner, columns_proc, 0 ) != IDOK) break;
        if (!IsWindow( ev.list )) break;
        set_columns();
        show_rows( keep );
        break;
    }
    }
}

/* ------------------------------------------------------------------------------------------------ the pane's window */

static LRESULT on_notify( NMHDR *hdr )
{
    NMLISTVIEW *nm = (NMLISTVIEW *)hdr;

    if (hdr->hwndFrom != ev.list) return 0;
    switch (hdr->code)
    {
    case LVN_GETDISPINFOW:
        get_item( &((NMLVDISPINFOW *)hdr)->item );
        break;
    case LVN_ODFINDITEMW:
        return -1;   /* typing does not search; Find does */
    case NM_DBLCLK:
    case NM_RETURN:
        if (ev.current >= 0) show_event( GetParent( ev.hwnd ) );
        else if (selected_row() >= 0) cm_select_log( selected_row() );
        break;
    case NM_RCLICK:
    {
        POINT pt;

        GetCursorPos( &pt );
        list_menu( GetParent( ev.hwnd ), pt.x, pt.y );
        break;
    }
    case LVN_KEYDOWN:
        if (((NMLVKEYDOWN *)hdr)->wVKey == VK_F5) evt_refresh();
        if (((NMLVKEYDOWN *)hdr)->wVKey == VK_TAB) SetFocus( GetParent( ev.hwnd ) );   /* the console gives it to the tree */
        break;
    case LVN_COLUMNCLICK:
    {
        DWORD keep = selected_number();

        if (ev.current < 0 || nm->iSubItem < 0 || nm->iSubItem >= ev.column_count) break;
        if (ev.sort == (int)ev.columns[nm->iSubItem])
        {
            ev.backwards = !ev.backwards;
            sort_rows();
            show_rows( keep );
        }
        else
        {
            ev.backwards = FALSE;
            ev.sort = ev.columns[nm->iSubItem];
            rebuild_rows( keep );
        }
        break;
    }
    }
    return 0;
}

static LRESULT CALLBACK pane_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    switch (msg)
    {
    case WM_SIZE:
        layout();
        return 0;

    case WM_SETFOCUS:
        SetFocus( ev.status && refused( ev.status ) ? ev.button : ev.list );
        return 0;

    case WM_NOTIFY:
        return on_notify( (NMHDR *)lparam );

    case WM_EVT_NEWS:
    {
        struct evt_news *news = (struct evt_news *)lparam;

        if (news->reader == ev.reader_id) on_news( news );
        evt_free_news( news );
        return 0;
    }

    case WM_COMMAND:
        if (LOWORD(wparam) == IDM_EVT_ELEVATE) cm_offer_elevation( GetParent( hwnd ) );
        return 0;

    case WM_CONTEXTMENU:
        if ((HWND)wparam == ev.list && (short)LOWORD(lparam) == -1) list_menu( GetParent( hwnd ), -1, -1 );
        return 0;

    case WM_CTLCOLORSTATIC:
        if ((HWND)lparam != ev.text) break;
        SetBkColor( (HDC)wparam, GetSysColor( COLOR_WINDOW ) );
        return (LRESULT)GetSysColorBrush( COLOR_WINDOW );

    case WM_DESTROY:
    {
        MSG pending;

        stop();
        while (PeekMessageW( &pending, hwnd, WM_EVT_NEWS, WM_EVT_NEWS, PM_REMOVE ))
        {
            if (pending.message == WM_QUIT)   /* comes through every filter; it is for the console's loop */
            {
                PostQuitMessage( (int)pending.wParam );
                break;
            }
            evt_free_news( (struct evt_news *)pending.lParam );
        }
        ev.current = -2;
        ev.loaded = ev.reading = ev.complete = FALSE;
        ev.status = 0;
        free_records();
        free( ev.blocks );
        free( ev.records );
        free( ev.rows );
        ev.blocks = NULL;
        ev.records = NULL;
        ev.rows = NULL;
        ev.block_size = ev.record_size = ev.row_size = 0;
        evt_free_text_caches();
        ImageList_Destroy( ev.images );   /* the list has LVS_SHAREIMAGELISTS */
        return 0;
    }
    }
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

HWND evt_create_view( HWND parent )
{
    INITCOMMONCONTROLSEX icex = { sizeof(icex), ICC_DATE_CLASSES | ICC_UPDOWN_CLASS };
    WPARAM font = (WPARAM)GetStockObject( DEFAULT_GUI_FONT );
    WNDCLASSEXW wc = { sizeof(wc) };

    InitCommonControlsEx( &icex );
    wc.lpfnWndProc = pane_proc;
    wc.hInstance = compmgmt_module;
    wc.hCursor = LoadCursorW( NULL, (LPCWSTR)IDC_ARROW );
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"WexEventPane";
    RegisterClassExW( &wc );

    enable_security_privilege();
    if (!ev.view_count) find_logs();
    default_columns();
    default_criteria( &ev.wanted );
    create_images();
    ev.hwnd = CreateWindowExW( WS_EX_CONTROLPARENT, wc.lpszClassName, NULL, WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, NULL,
                               compmgmt_module, NULL );
    ev.header = CreateWindowExW( 0, L"STATIC", NULL, WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP | SS_NOPREFIX | SS_CENTERIMAGE,
                                 0, 0, 0, 0, ev.hwnd, NULL, compmgmt_module, NULL );
    ev.list = CreateWindowExW( WS_EX_CLIENTEDGE, WC_LISTVIEWW, NULL, WS_CHILD | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
                               LVS_SHOWSELALWAYS | LVS_SINGLESEL | LVS_SHAREIMAGELISTS, 0, 0, 0, 0, ev.hwnd,
                               (HMENU)ID_LIST, compmgmt_module, NULL );
    ev.text = CreateWindowExW( WS_EX_CLIENTEDGE, L"STATIC", NULL, WS_CHILD | SS_LEFT | SS_NOPREFIX, 0, 0, 0, 0, ev.hwnd, NULL,
                               compmgmt_module, NULL );
    ev.button = CreateWindowExW( 0, L"BUTTON", cm_string( IDS_EVT_ELEVATE ), WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 0,
                                 ev.hwnd, (HMENU)IDM_EVT_ELEVATE, compmgmt_module, NULL );
    SendMessageW( ev.header, WM_SETFONT, font, FALSE );
    SendMessageW( ev.text, WM_SETFONT, font, FALSE );
    SendMessageW( ev.button, WM_SETFONT, font, FALSE );
    SendMessageW( ev.list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT );
    SendMessageW( ev.list, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)ev.images );
    return ev.hwnd;
}
