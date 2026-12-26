/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Notifications waiting to be shown (docs/uwp/TOAST_DESIGN.md): the records, the limits on what programs may have
 * waiting, and the cleaning of their text. No windows and no pipes here, so that it can be tested by itself
 * (tests/toast). One thread uses a queue, the shell's; whoever else has a notification hands it to that thread.
 */

#ifndef WEXSHELL_TOASTQUEUE_H
#define WEXSHELL_TOASTQUEUE_H

#include <stddef.h>
#include <windef.h>

#define TOAST_TITLE_MAX     128     /* characters */
#define TOAST_TEXT_MAX      1024
#define TOAST_NAME_MAX      128     /* what the source is called */
#define TOAST_KEY_MAX       256     /* a package's family name, or the process or connection */
#define TOAST_TAG_MAX       64      /* Tag and Group, each */

#define TOAST_WAITING_MAX   20      /* waiting at once: Windows programs; the same again for Linux programs */
#define TOAST_SOURCE_MAX    5       /* of them, one source's */
#define TOAST_RATE_BURST    10      /* a source may send this many at once ... */
#define TOAST_RATE_MS       2000    /* ... and then one for every this many milliseconds */
#define TOAST_SOURCES_MAX   64      /* sources remembered for the rate */

enum toast_kind { TOAST_PACKAGE, TOAST_DESKTOP, TOAST_LINUX };

/* Who sent it. The key is what the program cannot choose: the package family from its token, the process of a desktop
 * program, the D-Bus connection of a Linux one. The name of a package comes from its manifest; for the others it is what
 * they call themselves, and shown together with proof, the program's file or the sender's process. */
struct toast_source
{
    enum toast_kind kind;
    WCHAR key[TOAST_KEY_MAX + 1];
    WCHAR name[TOAST_NAME_MAX + 1];
    WCHAR proof[TOAST_NAME_MAX + 1];    /* empty for a package */
};

struct toast
{
    struct toast *next;
    UINT id;                            /* never 0, unique in the queue's life */
    struct toast_source source;
    WCHAR title[TOAST_TITLE_MAX + 1];
    WCHAR text[TOAST_TEXT_MAX + 1];
    WCHAR tag[TOAST_TAG_MAX + 1];
    WCHAR group[TOAST_TAG_MAX + 1];
    UINT  picture_width, picture_height;
    BYTE *picture;                      /* 32-bit pixels, top down, rows of 4 * width bytes; malloc()ed, may be NULL */
    DWORD expires;                      /* a tick count, when has_expiry */
    BOOL  has_expiry;
    UINT  timeout_ms;                   /* 0 with has_timeout: stays until dismissed (yields after 30s if queued) */
    BOOL  has_timeout;
    void *context;                      /* the sender's */
};

enum toast_end { TOAST_END_SHOWN, TOAST_END_EXPIRED, TOAST_END_CANCELLED, TOAST_END_REPLACED, TOAST_END_CROWDED_OUT };

struct toast_rate
{
    struct toast_source source;         /* kind and key count */
    UINT  tokens;
    DWORD since;                        /* when tokens was last right */
    DWORD used;                         /* the last time, for giving the slot to another */
};

struct toast_queue
{
    struct toast *first;                /* the oldest */
    UINT next_id;
    struct toast_rate rates[TOAST_SOURCES_MAX];
    UINT rate_count;
    /* a waiting toast ends without having been shown; it is freed after the call */
    void (*ended)( struct toast *toast, enum toast_end why );
};

/* Takes over toast (made with calloc()) and gives it an id, which is returned; 0 when the source sends too fast, and the
 * toast is freed then. One of the same source with the same Tag and Group is replaced. */
extern UINT toast_queue_add( struct toast_queue *queue, struct toast *toast, DWORD now );
/* the next to show, taken out of the queue (toast_free it), or NULL */
extern struct toast *toast_queue_next( struct toast_queue *queue, DWORD now );
/* the source takes one back; FALSE when it is not waiting or another source's */
extern BOOL toast_queue_cancel( struct toast_queue *queue, const struct toast_source *source, UINT id );
/* everything a source (its kind and key) has waiting */
extern void toast_queue_source_gone( struct toast_queue *queue, const struct toast_source *source );
extern UINT toast_queue_count( const struct toast_queue *queue, BOOL linux_programs );
extern void toast_free( struct toast *toast );

/* Copies at most max characters of src (len of them, no terminator needed) to dst, which has room for max + 1: without
 * control characters and direction overrides, line breaks kept as \n when lines is set and as spaces otherwise, never
 * half a surrogate pair. */
extern void toast_clean_text( WCHAR *dst, size_t max, const WCHAR *src, size_t len, BOOL lines );

#endif /* WEXSHELL_TOASTQUEUE_H */
