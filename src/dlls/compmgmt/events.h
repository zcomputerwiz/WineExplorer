/*
 * Event Viewer - what the parts of the snap-in share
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

#ifndef __COMPMGMT_EVENTS_H
#define __COMPMGMT_EVENTS_H

#include <windef.h>
#include <winbase.h>

#include "wine/wex_eventlog.h"

#define EVENTLOG_KEY  L"System\\CurrentControlSet\\Services\\EventLog"
#define EVT_NAME_MAX  256

/* ---- eventlog.c: the service, the reading thread, the files ---- */

/* what is read: a log of the service by its name, or a saved file by its path */
struct evt_target
{
    BOOL  file;
    WCHAR path[MAX_PATH];
};

/* what the reading thread tells its window: WM_EVT_NEWS, lparam a struct evt_news to free with evt_free_news() */
#define WM_EVT_NEWS (WM_APP + 1)

enum evt_news_kind
{
    EVT_NEWS_INFO,      /* info: the log as it is now; again: it is another one than before, records follow from the start */
    EVT_NEWS_RECORDS,   /* data, size: whole records, the oldest first */
    EVT_NEWS_DONE,      /* every record there is now has been sent */
    EVT_NEWS_FAILED,    /* status: why the log cannot be read; more news follow when it can again */
    EVT_NEWS_SIZE,      /* info.file_size of the target number index (evt_read_sizes) */
};

struct evt_news
{
    enum evt_news_kind kind;
    DWORD  reader;
    DWORD  status;
    BOOL   again;
    BOOL   damaged;
    int    index;
    struct wex_evtlog_information info;
    BYTE  *data;
    DWORD  size;
};

struct evt_reader;

/* a thread that reads the target and goes on with the records written later; id comes back in the news */
struct evt_reader *evt_read( HWND notify, DWORD id, const struct evt_target *target );
struct evt_reader *evt_read_sizes( HWND notify, DWORD id, const struct evt_target *targets, int count );
void evt_wake_reader( struct evt_reader *reader );   /* look again now */
void evt_stop_reader( struct evt_reader *reader );
void evt_free_news( struct evt_news *news );

/* the record at *pos of size bytes, checked to be whole and well formed, and *pos after it; NULL at the end */
const EVENTLOGRECORD *evt_next_record( const BYTE *data, DWORD size, DWORD *pos );

/* a file that records are written to; every call after a failure does nothing, and closing then removes the file, unless
 * the log was cleared on the strength of it (keep) */
enum evt_format { EVT_FORMAT_EVT, EVT_FORMAT_TEXT, EVT_FORMAT_CSV };

struct evt_writer
{
    HANDLE          file;
    enum evt_format format;
    DWORD           err;
    DWORD           last;       /* the highest record number written */
    BOOL            keep;
    const WCHAR    *log;        /* where the sources' message files are looked for first */
    WCHAR           path[MAX_PATH];
    WCHAR           tmp_path[MAX_PATH];
};

DWORD evt_writer_open( struct evt_writer *w, const WCHAR *path, enum evt_format format, const WCHAR *log );
void evt_writer_add( struct evt_writer *w, const EVENTLOGRECORD *rec );
DWORD evt_writer_close( struct evt_writer *w );

/* clears a log of the service; with a writer every record is in its file first, also those written meanwhile */
DWORD evt_clear( const WCHAR *log, struct evt_writer *w );

/* ---- eventtext.c: a record as text ---- */

enum evt_type { EVT_INFORMATION, EVT_WARNING, EVT_ERROR, EVT_SUCCESS_AUDIT, EVT_FAILURE_AUDIT, EVT_TYPE_COUNT };

enum evt_column
{
    EVT_COL_TYPE, EVT_COL_DATE, EVT_COL_TIME, EVT_COL_SOURCE, EVT_COL_CATEGORY, EVT_COL_EVENT, EVT_COL_USER,
    EVT_COL_COMPUTER, EVT_COL_COUNT
};

/* what Filter and Find ask for; an empty text means every one */
struct evt_criteria
{
    DWORD types;                /* bits: 1 << enum evt_type */
    WCHAR source[EVT_NAME_MAX];
    WCHAR category[EVT_NAME_MAX];
    WCHAR user[EVT_NAME_MAX];
    WCHAR computer[EVT_NAME_MAX];
    WCHAR description[EVT_NAME_MAX];
    DWORD event;                /* when has_event */
    BOOL  has_event;
    DWORD from, to;             /* seconds since 1970, when has_from and has_to */
    BOOL  has_from, has_to;
};
#define EVT_ALL_TYPES ((1 << EVT_TYPE_COUNT) - 1)

/* text of any length; s is NULL while nothing was added, or when memory ran out; failed remembers an allocation error */
struct evt_text
{
    WCHAR *s;
    size_t len, size;
    BOOL   failed;
};
void evt_add( struct evt_text *text, const WCHAR *s );

enum evt_type evt_type( const EVENTLOGRECORD *rec );
const WCHAR *evt_source( const EVENTLOGRECORD *rec );
const WCHAR *evt_computer( const EVENTLOGRECORD *rec );
void evt_column_text( const WCHAR *log, const EVENTLOGRECORD *rec, enum evt_column column, WCHAR *buffer, int size );
void evt_user_text( const EVENTLOGRECORD *rec, BOOL domain, WCHAR *buffer, int size );
WCHAR *evt_description( const WCHAR *log, const EVENTLOGRECORD *rec );          /* free() it; NULL without memory */
WCHAR *evt_data_text( const EVENTLOGRECORD *rec, BOOL words );                  /* free() it; NULL without data */
WCHAR *evt_line( const WCHAR *log, const EVENTLOGRECORD *rec, BOOL csv );       /* a line of a list; free() it; NULL on failure */
BOOL evt_match( const WCHAR *log, const EVENTLOGRECORD *rec, const struct evt_criteria *c );
void evt_local_time( DWORD time, SYSTEMTIME *local );
DWORD evt_unix_time( const SYSTEMTIME *local );
void evt_error_text( DWORD err, WCHAR *buffer, int size );
void evt_free_text_caches( void );

#endif
