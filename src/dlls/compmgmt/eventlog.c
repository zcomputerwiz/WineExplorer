/*
 * Event Viewer - the event logs: the service, the thread that reads them, saved files
 *
 * The EventLog service serves the logs over a pipe of our own (include/wine/wex_eventlog.h, docs/EVENTLOG_DESIGN.md).
 * advapi32's OpenEventLog and its companions do not reach it yet (step L2 of that document), so this file speaks the
 * protocol itself; once they do, only this file changes. The service decides what each caller may read and clear.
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
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winerror.h>
#include <winnls.h>
#include <winternl.h>

#include "events.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(compmgmt);

#define RECORD_SIGNATURE 0x654c664c           /* "LfLe", in every record and in Windows' log files */
#define FILE_MAX         (256 * 1024 * 1024)  /* a larger saved file is refused */
#define COMMAND_TIMEOUT  30000                /* for a request the window waits for */

/* ------------------------------------------------------------------------------------------------ the service */

struct evt_conn
{
    HANDLE       pipe;
    HANDLE       stop;       /* ends every wait (the reading thread's), or NULL */
    DWORD        timeout;    /* of every wait */
    OVERLAPPED   ov;
    BOOL         reading;    /* a read is in flight (evt_subscribe) */
    unsigned int handle;     /* the open log */
    unsigned int arg;        /* the last reply's first argument */
    BYTE        *reply;      /* its header, then its body */
    const BYTE  *body;
    DWORD        body_size;
};

static DWORD connect_service( struct evt_conn *c )
{
    DWORD mode = PIPE_READMODE_MESSAGE, err, i;

    for (i = 0; ; i++)
    {
        /* the service needs to know who we are, never to act as us */
        c->pipe = CreateFileW( WEX_EVTLOG_PIPE, GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, 0, NULL,
                               OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL );
        if (c->pipe != INVALID_HANDLE_VALUE) break;
        err = GetLastError();
        if (err != ERROR_PIPE_BUSY || i == 25) return err;
        if (c->stop && !WaitForSingleObject( c->stop, 0 )) return ERROR_CANCELLED;
        WaitNamedPipeW( WEX_EVTLOG_PIPE, 200 );
    }
    return SetNamedPipeHandleState( c->pipe, &mode, NULL, NULL ) ? 0 : GetLastError();
}

/* the end of the read or write that was just started (ok: what the call returned) */
static DWORD finish_io( struct evt_conn *c, BOOL ok, DWORD *done )
{
    DWORD err = ok ? 0 : GetLastError(), ret;
    HANDLE wait[2];

    if (err && err != ERROR_IO_PENDING) return err;
    if (err)
    {
        wait[0] = c->ov.hEvent;
        wait[1] = c->stop;
        ret = WaitForMultipleObjects( c->stop ? 2 : 1, wait, FALSE, c->timeout );
        if (ret != WAIT_OBJECT_0)
        {
            CancelIo( c->pipe );
            GetOverlappedResult( c->pipe, &c->ov, done, TRUE );
            return ret == WAIT_OBJECT_0 + 1 ? ERROR_CANCELLED : ERROR_TIMEOUT;
        }
    }
    return GetOverlappedResult( c->pipe, &c->ov, done, TRUE ) ? 0 : GetLastError();
}

static DWORD send_request( struct evt_conn *c, unsigned int op, unsigned int arg0, unsigned int arg1,
                           const void *body, DWORD size )
{
    struct wex_evtlog_header hdr = { WEX_EVTLOG_MAGIC, WEX_EVTLOG_VERSION, op, sizeof(hdr) + size, 0, c->handle,
                                     { arg0, arg1 } };
    BYTE msg[sizeof(hdr) + sizeof(struct wex_evtlog_open) + EVT_NAME_MAX * sizeof(WCHAR)];
    DWORD done;

    if (size > sizeof(msg) - sizeof(hdr)) return ERROR_INVALID_PARAMETER;
    memcpy( msg, &hdr, sizeof(hdr) );
    if (size) memcpy( msg + sizeof(hdr), body, size );
    ResetEvent( c->ov.hEvent );
    return finish_io( c, WriteFile( c->pipe, msg, hdr.size, NULL, &c->ov ), &done );
}

/* one request and its reply: the service's status, or the error of the connection */
static DWORD call( struct evt_conn *c, unsigned int op, unsigned int arg0, unsigned int arg1, const void *body, DWORD size )
{
    struct wex_evtlog_header hdr;
    DWORD err, done = 0;

    if ((err = send_request( c, op, arg0, arg1, body, size ))) return err;
    ResetEvent( c->ov.hEvent );
    if ((err = finish_io( c, ReadFile( c->pipe, c->reply, WEX_EVTLOG_MAX_MSG, NULL, &c->ov ), &done ))) return err;
    if (done < sizeof(hdr)) return ERROR_INVALID_DATA;
    memcpy( &hdr, c->reply, sizeof(hdr) );
    if (hdr.magic != WEX_EVTLOG_MAGIC || hdr.size != done || hdr.op != op) return ERROR_INVALID_DATA;
    if (op == WEX_EVTLOG_OPEN) c->handle = hdr.handle;
    c->arg = hdr.arg[0];
    c->body = c->reply + sizeof(hdr);
    c->body_size = done - sizeof(hdr);
    return hdr.status;
}

/* connects and opens a log; the caller closes the connection also when this failed */
static DWORD open_log( struct evt_conn *c, const WCHAR *log, HANDLE stop, DWORD timeout )
{
    BYTE body[sizeof(struct wex_evtlog_open) + EVT_NAME_MAX * sizeof(WCHAR)];
    struct wex_evtlog_open open;
    DWORD err;

    memset( c, 0, sizeof(*c) );
    c->pipe = INVALID_HANDLE_VALUE;
    c->stop = stop;
    c->timeout = timeout;
    if (lstrlenW( log ) >= EVT_NAME_MAX) return ERROR_INVALID_NAME;
    if (!(c->reply = malloc( WEX_EVTLOG_MAX_MSG )) || !(c->ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL )))
        return ERROR_NOT_ENOUGH_MEMORY;
    if ((err = connect_service( c ))) return err;
    open.flags = WEX_EVTLOG_OPEN_LOG;
    open.name_size = (lstrlenW( log ) + 1) * sizeof(WCHAR);
    memcpy( body, &open, sizeof(open) );
    memcpy( body + sizeof(open), log, open.name_size );
    return call( c, WEX_EVTLOG_OPEN, 0, 0, body, sizeof(open) + open.name_size );
}

static void close_log( struct evt_conn *c )
{
    DWORD done;

    if (c->reading)
    {
        CancelIo( c->pipe );
        GetOverlappedResult( c->pipe, &c->ov, &done, TRUE );
    }
    if (c->pipe != INVALID_HANDLE_VALUE) CloseHandle( c->pipe );
    if (c->ov.hEvent) CloseHandle( c->ov.hEvent );
    free( c->reply );
    memset( c, 0, sizeof(*c) );
    c->pipe = INVALID_HANDLE_VALUE;
}

static DWORD query_info( struct evt_conn *c, struct wex_evtlog_information *info )
{
    DWORD err = call( c, WEX_EVTLOG_INFO, 0, 0, NULL, 0 );

    if (err) return err;
    if (c->body_size < sizeof(*info)) return ERROR_INVALID_DATA;
    memcpy( info, c->body, sizeof(*info) );
    return 0;
}

/* the records from the number *next on (0: the oldest) as the connection's body, and *next after them;
 * ERROR_HANDLE_EOF when there is none */
static DWORD next_records( struct evt_conn *c, DWORD *next )
{
    DWORD err = call( c, WEX_EVTLOG_STREAM, *next, 0, NULL, 0 );

    if (!err) *next = c->arg;
    return err;
}

/* asks for a word when a record is written; it sets c->ov.hEvent, also when the connection ends */
static DWORD subscribe( struct evt_conn *c )
{
    DWORD err;

    if ((err = send_request( c, WEX_EVTLOG_NOTIFY, 0, 0, NULL, 0 ))) return err;
    ResetEvent( c->ov.hEvent );
    if (!ReadFile( c->pipe, c->reply, WEX_EVTLOG_MAX_MSG, NULL, &c->ov ) && GetLastError() != ERROR_IO_PENDING)
        return GetLastError();
    c->reading = TRUE;
    return 0;
}

static void write_header( struct evt_writer *w );

DWORD evt_clear( const WCHAR *log, struct evt_writer *w )
{
    DWORD err, next = 0, pos, tries;
    const EVENTLOGRECORD *rec;
    struct evt_conn c;

    err = open_log( &c, log, NULL, COMMAND_TIMEOUT );
    if (!w && !err) err = call( &c, WEX_EVTLOG_CLEAR, 0, 0, NULL, 0 );
    for (tries = 0; w && !err; tries++)
    {
        while (!(err = next_records( &c, &next )))
        {
            for (pos = 0; (rec = evt_next_record( c.body, c.body_size, &pos )); ) evt_writer_add( w, rec );
            if (pos != c.body_size) err = ERROR_INVALID_DATA;   /* a record that is not in the file must not be cleared */
            if (err || (err = w->err)) break;
        }
        if (err != ERROR_HANDLE_EOF) break;
        if (w->format == EVT_FORMAT_EVT)
        {
            LARGE_INTEGER zero = {{0}};

            /* Update the header with the records written so far before asking the service to clear, then return to EOF
             * in case ERROR_RETRY appends more records. */
            if (!SetFilePointerEx( w->file, zero, NULL, FILE_BEGIN ))
            {
                err = w->err = GetLastError();
                break;
            }
            write_header( w );
            if (w->err)
            {
                err = w->err;
                break;
            }
            if (!SetFilePointerEx( w->file, zero, NULL, FILE_END ))
            {
                err = w->err = GetLastError();
                break;
            }
        }
        if (!FlushFileBuffers( w->file ))
        {
            err = GetLastError();
            break;
        }
        /* The service says "retry" while it has records that are newer than the file's last. Against a program that
         * goes on writing, only what the file has is cleared in the end (mode 2). From here on the file may be the only
         * place that has the records, whatever comes back. */
        w->keep = TRUE;
        err = call( &c, WEX_EVTLOG_CLEAR, tries < 8 ? 1 : 2, w->last, NULL, 0 );
        if (err != ERROR_RETRY) break;
        err = 0;
    }
    close_log( &c );
    return err;
}

/* ------------------------------------------------------------------------------------------------ the records */

/* a terminated string from offset on, within the first size bytes: the offset after it, or 0 */
static DWORD skip_string( const BYTE *rec, DWORD offset, DWORD size )
{
    while (offset + sizeof(WCHAR) <= size)
    {
        const WCHAR *c = (const WCHAR *)(rec + offset);

        offset += sizeof(WCHAR);
        if (!*c) return offset;
    }
    return 0;
}

const EVENTLOGRECORD *evt_next_record( const BYTE *data, DWORD size, DWORD *pos )
{
    const EVENTLOGRECORD *rec;
    DWORD left, end, offset, i;

    /* a saved file may hold anything: nothing in a record is believed before it was looked at */
    if (*pos > size || (*pos % sizeof(DWORD))) return NULL;
    left = size - *pos;
    if (left < sizeof(*rec) + sizeof(DWORD)) return NULL;
    rec = (const EVENTLOGRECORD *)(data + *pos);
    if (rec->Length < sizeof(*rec) + sizeof(DWORD) || rec->Length > left || rec->Length % sizeof(DWORD) ||
        rec->Reserved != RECORD_SIGNATURE)
        return NULL;
    end = rec->Length - sizeof(DWORD);   /* the length again */
    if (*(const DWORD *)((const BYTE *)rec + end) != rec->Length) return NULL;
    if (!(offset = skip_string( (const BYTE *)rec, sizeof(*rec), end ))) return NULL;   /* the source */
    if (!skip_string( (const BYTE *)rec, offset, end )) return NULL;                    /* the computer */
    if (rec->NumStrings)
    {
        if (rec->StringOffset < sizeof(*rec) || rec->StringOffset > end || rec->StringOffset % sizeof(WCHAR)) return NULL;
        for (i = 0, offset = rec->StringOffset; i < rec->NumStrings; i++)
            if (!(offset = skip_string( (const BYTE *)rec, offset, end ))) return NULL;
    }
    if (rec->DataLength && (rec->DataOffset < sizeof(*rec) || rec->DataOffset > end || rec->DataLength > end - rec->DataOffset))
        return NULL;
    if (rec->UserSidLength)
    {
        const SID *sid;

        if (rec->UserSidOffset < sizeof(*rec) || rec->UserSidOffset > end || rec->UserSidLength > end - rec->UserSidOffset ||
            rec->UserSidLength < 8)
            return NULL;
        sid = (const SID *)((const BYTE *)rec + rec->UserSidOffset);
        if (sid->Revision != SID_REVISION || sid->SubAuthorityCount > SID_MAX_SUB_AUTHORITIES ||
            rec->UserSidLength < GetSidLengthRequired( sid->SubAuthorityCount ))
            return NULL;
    }
    *pos += rec->Length;
    return rec;
}

/* ------------------------------------------------------------------------------------------------ the files */

/* Our saved files are the service's own format (docs/EVENTLOG_DESIGN.md, "Storage"): this header, then each record with a
 * CRC32 of it and its number behind. */
struct wex_file_header
{
    char      magic[8];
    DWORD     version;
    DWORD     next;
    ULONGLONG created, written, read, reserved;
};
#define WEX_FILE_MAGIC "WXEVLOG1"

struct wex_file_trailer
{
    DWORD crc, number;
};

/* The header of a log file of Windows, as Microsoft documents it ("Event Log File Format"). The records are a ring: when
 * the end is before the start, they go on after the header, and a gap at the end of the file is filled with 0x27. */
struct nt_file_header
{
    DWORD header_size, signature, major, minor, start, end, next, oldest, max_size, flags, retention, header_size_end;
};
#define NT_FILE_FILLER 0x27

static ULONGLONG filetime( const FILETIME *time )
{
    return ((ULONGLONG)time->dwHighDateTime << 32) | time->dwLowDateTime;
}

/* moves the records of a file's contents together to the start of data; FALSE when it is no log file. As the service does
 * when it loads its logs, this ends at the first record that is not whole, and *damaged tells whether bytes remained. */
static BOOL gather_records( BYTE **data, DWORD size, DWORD *records, BOOL *damaged, DWORD *err )
{
    const struct wex_file_header *wex = (const struct wex_file_header *)*data;
    const struct nt_file_header *nt = (const struct nt_file_header *)*data;
    const EVENTLOGRECORD *rec;
    struct wex_file_trailer trailer;
    DWORD pos, used = 0, start, end, after;
    BOOL ours;
    BYTE *ring;

    *damaged = FALSE;
    *err = ERROR_EVENTLOG_FILE_CORRUPT;
    if (size < sizeof(*nt)) return FALSE;
    ours = !memcmp( wex->magic, WEX_FILE_MAGIC, sizeof(wex->magic) ) && wex->version == 1;
    if (ours) pos = sizeof(*wex);
    else
    {
        if (nt->header_size != sizeof(*nt) || nt->header_size_end != sizeof(*nt) || nt->signature != RECORD_SIGNATURE)
            return FALSE;
        start = nt->start;
        end = nt->end;
        if (start < sizeof(*nt) || start > size || end < sizeof(*nt) || end > size ||
            (start % sizeof(DWORD)) || (end % sizeof(DWORD)))
            return FALSE;
        pos = start;
        if (end < start)
        {
            if (!(ring = malloc( size )))
            {
                *err = ERROR_NOT_ENOUGH_MEMORY;
                return FALSE;
            }
            memcpy( ring, *data + start, size - start );
            memcpy( ring + size - start, *data + sizeof(*nt), end - sizeof(*nt) );
            free( *data );
            *data = ring;
            size = size - start + end - sizeof(*nt);
            pos = 0;
        }
        else size = end;
    }
    for (;;)
    {
        while (!ours && size - pos >= sizeof(DWORD) && *(const DWORD *)(*data + pos) == NT_FILE_FILLER) pos += sizeof(DWORD);
        after = pos;
        if (!(rec = evt_next_record( *data, size, &after ))) break;
        if (ours)
        {
            if (size - after < sizeof(trailer)) break;
            memcpy( &trailer, *data + after, sizeof(trailer) );
            if (trailer.crc != RtlComputeCrc32( 0, (const BYTE *)rec, rec->Length ) ||
                trailer.number != rec->RecordNumber)
                break;
        }
        end = after - pos;
        memmove( *data + used, *data + pos, end );
        used += end;
        pos = ours ? after + sizeof(trailer) : after;
    }
    *records = used;
    *damaged = pos != size;
    *err = 0;
    return TRUE;
}

static DWORD read_file( const WCHAR *path, BYTE **data, DWORD *size, struct wex_evtlog_information *info, BOOL *damaged )
{
    HANDLE file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL );
    FILETIME created, accessed, written;
    LARGE_INTEGER length;
    DWORD err = 0, done;

    *data = NULL;
    *damaged = FALSE;
    if (file == INVALID_HANDLE_VALUE) return GetLastError();
    if (!GetFileSizeEx( file, &length )) err = GetLastError();
    else if (length.QuadPart < 0 || length.QuadPart > FILE_MAX) err = ERROR_FILE_TOO_LARGE;
    else if (!(*data = malloc( length.LowPart + 1 ))) err = ERROR_NOT_ENOUGH_MEMORY;
    else if (!ReadFile( file, *data, length.LowPart, &done, NULL )) err = GetLastError();
    else gather_records( data, done, size, damaged, &err );
    if (!err)
    {
        info->file_size = length.QuadPart;
        if (GetFileTime( file, &created, &accessed, &written ))
        {
            info->created = filetime( &created );
            info->written = filetime( &written );
            info->read = filetime( &accessed );
        }
    }
    CloseHandle( file );
    if (err)
    {
        free( *data );
        *data = NULL;
    }
    return err;
}

static void write_bytes( struct evt_writer *w, const void *data, DWORD size )
{
    DWORD done;

    if (w->err || !size) return;
    if (!WriteFile( w->file, data, size, &done, NULL )) w->err = GetLastError();
    else if (done != size) w->err = ERROR_HANDLE_DISK_FULL;
}

static void write_header( struct evt_writer *w )
{
    struct wex_file_header hdr = { WEX_FILE_MAGIC, 1 };
    FILETIME now;

    GetSystemTimeAsFileTime( &now );
    hdr.next = w->last + 1;
    hdr.created = hdr.written = hdr.read = filetime( &now );
    write_bytes( w, &hdr, sizeof(hdr) );
}

/* Write to a sibling temporary file created with CREATE_NEW, then atomically replace path on close so a failed write
 * or clear never truncates or deletes a pre-existing file. */
DWORD evt_writer_open( struct evt_writer *w, const WCHAR *path, enum evt_format format, const WCHAR *log )
{
    static const BYTE utf8_mark[] = { 0xef, 0xbb, 0xbf };
    static LONG seq;
    DWORD attempt, err = ERROR_FILE_EXISTS;
    int path_len;

    memset( w, 0, sizeof(*w) );
    w->file = INVALID_HANDLE_VALUE;
    w->format = format;
    w->log = log;
    path_len = lstrlenW( path );
    if (path_len <= 0 || path_len >= MAX_PATH) return w->err = ERROR_INVALID_NAME;
    lstrcpyW( w->path, path );
    if (path_len + 22 >= MAX_PATH) return w->err = ERROR_FILENAME_EXCED_RANGE;
    for (attempt = 0; attempt < 32; attempt++)
    {
        swprintf( w->tmp_path, ARRAY_SIZE(w->tmp_path), L"%ls.tmp.%lu.%lu", path,
                  (unsigned long)GetCurrentProcessId(), (unsigned long)InterlockedIncrement( &seq ) );
        w->file = CreateFileW( w->tmp_path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
        if (w->file != INVALID_HANDLE_VALUE) break;
        err = GetLastError();
        if (err != ERROR_FILE_EXISTS) return w->err = err;
    }
    if (w->file == INVALID_HANDLE_VALUE) return w->err = err;
    if (format == EVT_FORMAT_EVT) write_header( w );
    else write_bytes( w, utf8_mark, sizeof(utf8_mark) );
    return w->err;
}

void evt_writer_add( struct evt_writer *w, const EVENTLOGRECORD *rec )
{
    struct wex_file_trailer trailer;
    WCHAR *line;
    char *utf8;
    int len;

    if (w->err) return;
    if (rec->RecordNumber > w->last) w->last = rec->RecordNumber;
    if (w->format == EVT_FORMAT_EVT)
    {
        trailer.crc = RtlComputeCrc32( 0, (const BYTE *)rec, rec->Length );
        trailer.number = rec->RecordNumber;
        write_bytes( w, rec, rec->Length );
        write_bytes( w, &trailer, sizeof(trailer) );
        return;
    }
    if (!(line = evt_line( w->log, rec, w->format == EVT_FORMAT_CSV )))
    {
        w->err = ERROR_NOT_ENOUGH_MEMORY;
        return;
    }
    len = WideCharToMultiByte( CP_UTF8, 0, line, -1, NULL, 0, NULL, NULL );
    if (len <= 0)
    {
        w->err = GetLastError();
        if (!w->err) w->err = ERROR_INVALID_DATA;
    }
    else if ((utf8 = malloc( (size_t)len )))
    {
        int written = WideCharToMultiByte( CP_UTF8, 0, line, -1, utf8, len, NULL, NULL );
        if (written <= 0)
        {
            w->err = GetLastError();
            if (!w->err) w->err = ERROR_INVALID_DATA;
        }
        else write_bytes( w, utf8, (DWORD)(written - 1) );
        free( utf8 );
    }
    else w->err = ERROR_NOT_ENOUGH_MEMORY;
    free( line );
}

DWORD evt_writer_close( struct evt_writer *w )
{
    if (w->file == INVALID_HANDLE_VALUE) return w->err;
    if (w->format == EVT_FORMAT_EVT && !w->err)
    {
        LARGE_INTEGER zero = {{0}};

        if (!SetFilePointerEx( w->file, zero, NULL, FILE_BEGIN )) w->err = GetLastError();
        else write_header( w );   /* with the number after the last record */
    }
    if (!w->err && !FlushFileBuffers( w->file )) w->err = GetLastError();
    CloseHandle( w->file );
    w->file = INVALID_HANDLE_VALUE;
    if (!w->err || w->keep)
    {
        if (!MoveFileExW( w->tmp_path, w->path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH ))
        {
            if (!w->err) w->err = GetLastError();
            if (!w->keep) DeleteFileW( w->tmp_path );
        }
    }
    else DeleteFileW( w->tmp_path );   /* half a file would pass for a whole one */
    return w->err;
}

/* ------------------------------------------------------------------------------------------------ the reading thread */

struct evt_reader
{
    HWND      notify;
    DWORD     id;
    HANDLE    thread, stop, wake;
    DWORD     next;          /* the number of the first record not sent yet */
    ULONGLONG created;       /* of the log the records came from */
    BOOL      started;       /* at least one EVT_NEWS_INFO has been seen */
    int       count;
    struct evt_target targets[1];
};

void evt_free_news( struct evt_news *news )
{
    if (news) free( news->data );
    free( news );
}

static struct evt_news *new_news( struct evt_reader *r, enum evt_news_kind kind )
{
    struct evt_news *news = calloc( 1, sizeof(*news) );

    if (!news) return NULL;
    news->kind = kind;
    news->reader = r->id;
    return news;
}

static BOOL post_news( struct evt_reader *r, struct evt_news *news )
{
    int tries;

    if (!news) return FALSE;
    for (tries = 0; tries < 200; tries++)
    {
        if (PostMessageW( r->notify, WM_EVT_NEWS, 0, (LPARAM)news )) return TRUE;
        /* Backpressure when the UI thread's message queue is full on a large log. */
        if (WaitForSingleObject( r->stop, 50 ) == WAIT_OBJECT_0) break;
    }
    evt_free_news( news );
    return FALSE;
}

static BOOL post_info( struct evt_reader *r, const struct wex_evtlog_information *info, BOOL again )
{
    struct evt_news *news = new_news( r, EVT_NEWS_INFO );

    if (!news) return FALSE;
    news->info = *info;
    news->again = again;
    return post_news( r, news );
}

static void post_failed( struct evt_reader *r, DWORD status )
{
    struct evt_news *news = new_news( r, EVT_NEWS_FAILED );

    if (!news) return;
    news->status = status;
    post_news( r, news );
}

/* sends what the open log has and what is written to it later, until the connection ends or the thread shall stop */
static DWORD follow_log( struct evt_reader *r, struct evt_conn *c )
{
    struct wex_evtlog_information info, now;
    struct evt_news *news;
    struct evt_conn sub;
    HANDLE wait[3];
    BOOL again, subscribed, changed;
    DWORD err, ret, old_next;

    for (;;)
    {
        if ((err = query_info( c, &info ))) return err;
        /* the service may have started with a new file meanwhile: then nothing that was sent is right */
        again = !r->started || info.created != r->created || info.next < r->next;
        if (again) r->next = 0;
        r->started = TRUE;
        r->created = info.created;
        if (!post_info( r, &info, again )) return WaitForSingleObject( r->stop, 0 ) == WAIT_OBJECT_0 ? ERROR_CANCELLED : ERROR_NOT_ENOUGH_QUOTA;
        while ((old_next = r->next, !(err = next_records( c, &r->next ))))
        {
            if (!(news = new_news( r, EVT_NEWS_RECORDS ))) return ERROR_NOT_ENOUGH_MEMORY;
            if (!(news->data = malloc( c->body_size )))
            {
                evt_free_news( news );
                return ERROR_NOT_ENOUGH_MEMORY;
            }
            memcpy( news->data, c->body, c->body_size );
            news->size = c->body_size;
            if (!post_news( r, news ))
            {
                r->next = old_next;
                return WaitForSingleObject( r->stop, 0 ) == WAIT_OBJECT_0 ? ERROR_CANCELLED : ERROR_NOT_ENOUGH_QUOTA;
            }
            if (!WaitForSingleObject( r->stop, 0 )) return ERROR_CANCELLED;
        }
        if (err != ERROR_HANDLE_EOF) return err;
        if (!post_news( r, new_news( r, EVT_NEWS_DONE ) ))
            return WaitForSingleObject( r->stop, 0 ) == WAIT_OBJECT_0 ? ERROR_CANCELLED : ERROR_NOT_ENOUGH_QUOTA;

        /* A subscription takes a connection of its own. A record written between the read above and the subscription
         * gives no word, so the log is looked at once more; without a subscription it is looked at every 5 seconds. */
        subscribed = !open_log( &sub, r->targets[0].path, r->stop, INFINITE ) && !subscribe( &sub );
        err = query_info( c, &now );
        changed = !err && (now.created != info.created || now.next != (r->next > info.next ? r->next : info.next) ||
                           now.oldest != info.oldest);
        wait[0] = r->stop;
        wait[1] = r->wake;
        wait[2] = sub.ov.hEvent;
        ret = err ? WAIT_TIMEOUT : WaitForMultipleObjects( subscribed ? 3 : 2, wait, FALSE,
                                                           changed ? 0 : subscribed ? INFINITE : 5000 );
        close_log( &sub );
        if (ret == WAIT_OBJECT_0) return ERROR_CANCELLED;
        if (err) return err;
        /* a program that writes without a pause gives a few updates a second, not one for each record */
        if (!WaitForSingleObject( r->stop, 200 )) return ERROR_CANCELLED;
    }
}

static DWORD CALLBACK read_log_thread( void *arg )
{
    struct evt_reader *r = arg;
    struct evt_conn c;
    HANDLE wait[2];
    DWORD err;

    wait[0] = r->stop;
    wait[1] = r->wake;
    for (;;)
    {
        if (!(err = open_log( &c, r->targets[0].path, r->stop, INFINITE ))) err = follow_log( r, &c );
        close_log( &c );
        if (err == ERROR_CANCELLED) break;
        TRACE( "%s: %lu\n", debugstr_w(r->targets[0].path), err );
        post_failed( r, err );
        /* a service that starts later is found by itself; a refusal stays one until the user asks again */
        if (!WaitForMultipleObjects( 2, wait, FALSE, err == ERROR_ACCESS_DENIED ? INFINITE : 3000 )) break;
    }
    return 0;
}

static DWORD CALLBACK read_file_thread( void *arg )
{
    struct evt_reader *r = arg;
    struct wex_evtlog_information info;
    struct evt_news *news = new_news( r, EVT_NEWS_RECORDS ), *done;
    BOOL damaged = FALSE;
    DWORD err;

    if (!news)
    {
        post_failed( r, ERROR_NOT_ENOUGH_MEMORY );
        return 0;
    }
    memset( &info, 0, sizeof(info) );
    if ((err = read_file( r->targets[0].path, &news->data, &news->size, &info, &damaged )))
    {
        evt_free_news( news );
        post_failed( r, err );
        return 0;
    }
    if (!post_info( r, &info, TRUE ))
    {
        evt_free_news( news );
        return 0;
    }
    if (!post_news( r, news )) return 0;
    if ((done = new_news( r, EVT_NEWS_DONE )))
    {
        done->damaged = damaged;
        post_news( r, done );
    }
    return 0;
}

static DWORD CALLBACK read_sizes_thread( void *arg )
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    struct evt_reader *r = arg;
    struct evt_news *news;
    struct evt_conn c;
    DWORD err;
    int i;

    for (i = 0; i < r->count && WaitForSingleObject( r->stop, 0 ); i++)
    {
        if (!(news = new_news( r, EVT_NEWS_SIZE ))) break;
        news->index = i;
        if (r->targets[i].file)
        {
            err = GetFileAttributesExW( r->targets[i].path, GetFileExInfoStandard, &data ) ? 0 : GetLastError();
            if (!err) news->info.file_size = ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
        }
        else
        {
            if (!(err = open_log( &c, r->targets[i].path, r->stop, INFINITE ))) err = query_info( &c, &news->info );
            close_log( &c );
        }
        if (err) evt_free_news( news );   /* the size stays empty: opening the log says why */
        else post_news( r, news );
    }
    return 0;
}

static struct evt_reader *start_reader( HWND notify, DWORD id, const struct evt_target *targets, int count,
                                        LPTHREAD_START_ROUTINE proc )
{
    struct evt_reader *r = calloc( 1, offsetof( struct evt_reader, targets[count > 0 ? count : 1] ) );

    if (!r) return NULL;
    r->notify = notify;
    r->id = id;
    r->count = count;
    memcpy( r->targets, targets, count * sizeof(*targets) );
    r->stop = CreateEventW( NULL, TRUE, FALSE, NULL );
    r->wake = CreateEventW( NULL, FALSE, FALSE, NULL );
    if (r->stop && r->wake) r->thread = CreateThread( NULL, 0, proc, r, 0, NULL );
    if (!r->thread)
    {
        evt_stop_reader( r );
        return NULL;
    }
    return r;
}

struct evt_reader *evt_read( HWND notify, DWORD id, const struct evt_target *target )
{
    return start_reader( notify, id, target, 1, target->file ? read_file_thread : read_log_thread );
}

struct evt_reader *evt_read_sizes( HWND notify, DWORD id, const struct evt_target *targets, int count )
{
    return start_reader( notify, id, targets, count, read_sizes_thread );
}

void evt_wake_reader( struct evt_reader *r )
{
    if (r) SetEvent( r->wake );
}

void evt_stop_reader( struct evt_reader *r )
{
    if (!r) return;
    if (r->thread)
    {
        /* the thread only posts messages, so waiting for it here cannot lock up; the news it posted come later and are
         * known by their number */
        SetEvent( r->stop );
        WaitForSingleObject( r->thread, INFINITE );
        CloseHandle( r->thread );
    }
    if (r->stop) CloseHandle( r->stop );
    if (r->wake) CloseHandle( r->wake );
    free( r );
}
