/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Notifications waiting to be shown: see toastqueue.h.
 */

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "toastqueue.h"

static BOOL same_source( const struct toast_source *a, const struct toast_source *b )
{
    return a->kind == b->kind && !wcscmp( a->key, b->key );
}

static BOOL same_world( const struct toast_source *source, BOOL linux_programs )
{
    return (source->kind == TOAST_LINUX) == !!linux_programs;
}

void toast_free( struct toast *toast )
{
    if (!toast) return;
    free( toast->picture );
    free( toast );
}

/* takes the toast *link points to out of the queue and ends it */
static void end_waiting( struct toast_queue *queue, struct toast **link, enum toast_end why )
{
    struct toast *toast = *link;

    *link = toast->next;
    toast->next = NULL;
    if (queue->ended) queue->ended( toast, why );
    toast_free( toast );
}

/* TRUE when the source may send one more now. The table keeps the sources that sent last; one that is dropped from it has
 * been quiet longest, and starts with a full allowance when it comes back. */
static BOOL rate_allows( struct toast_queue *queue, const struct toast_source *source, DWORD now )
{
    struct toast_rate *rate = NULL;
    DWORD more;
    UINT i;

    for (i = 0; i < queue->rate_count; i++)
        if (same_source( &queue->rates[i].source, source )) { rate = &queue->rates[i]; break; }
    if (!rate)
    {
        if (queue->rate_count < TOAST_SOURCES_MAX) rate = &queue->rates[queue->rate_count++];
        else for (i = 0; i < TOAST_SOURCES_MAX; i++)
            if (!rate || now - queue->rates[i].used > now - rate->used) rate = &queue->rates[i];
        rate->source = *source;
        rate->tokens = TOAST_RATE_BURST;
        rate->since = now;
    }
    rate->used = now;
    more = (now - rate->since) / TOAST_RATE_MS;
    if (more >= TOAST_RATE_BURST - rate->tokens)
    {
        rate->tokens = TOAST_RATE_BURST;
        rate->since = now;
    }
    else
    {
        rate->tokens += more;
        rate->since += more * TOAST_RATE_MS;
    }
    if (!rate->tokens) return FALSE;
    rate->tokens--;
    return TRUE;
}

static UINT count_source( const struct toast_queue *queue, const struct toast_source *source )
{
    const struct toast *toast;
    UINT count = 0;

    for (toast = queue->first; toast; toast = toast->next) if (same_source( &toast->source, source )) count++;
    return count;
}

UINT toast_queue_count( const struct toast_queue *queue, BOOL linux_programs )
{
    const struct toast *toast;
    UINT count = 0;

    for (toast = queue->first; toast; toast = toast->next) if (same_world( &toast->source, linux_programs )) count++;
    return count;
}

/* the oldest toast of a source, which has one */
static struct toast **oldest_of( struct toast_queue *queue, const struct toast_source *source )
{
    struct toast **link;

    for (link = &queue->first; !same_source( &(*link)->source, source ); link = &(*link)->next) ;
    return link;
}

/* The oldest toast of the source with the most of them, among the Windows or the Linux programs. Of sources with the same
 * number the one whose oldest is older. */
static struct toast **oldest_of_largest( struct toast_queue *queue, BOOL linux_programs )
{
    struct toast **link, **found = NULL;
    UINT count, most = 0;

    for (link = &queue->first; *link; link = &(*link)->next)
    {
        if (!same_world( &(*link)->source, linux_programs )) continue;
        if ((count = count_source( queue, &(*link)->source )) <= most) continue;
        most = count;
        found = link;
    }
    return found;
}

static void drop_expired( struct toast_queue *queue, DWORD now )
{
    struct toast **link = &queue->first;

    while (*link)
    {
        if ((*link)->has_expiry && (int)(now - (*link)->expires) >= 0) end_waiting( queue, link, TOAST_END_EXPIRED );
        else link = &(*link)->next;
    }
}

UINT toast_queue_add( struct toast_queue *queue, struct toast *toast, DWORD now )
{
    BOOL linux_program = toast->source.kind == TOAST_LINUX;
    struct toast **link;

    if (!rate_allows( queue, &toast->source, now ))
    {
        toast_free( toast );
        return 0;
    }
    drop_expired( queue, now );
    if (toast->tag[0])
    {
        link = &queue->first;
        while (*link)
        {
            if (same_source( &(*link)->source, &toast->source ) && !wcscmp( (*link)->tag, toast->tag ) &&
                !wcscmp( (*link)->group, toast->group ))
                end_waiting( queue, link, TOAST_END_REPLACED );
            else link = &(*link)->next;
        }
    }
    if (count_source( queue, &toast->source ) >= TOAST_SOURCE_MAX)
        end_waiting( queue, oldest_of( queue, &toast->source ), TOAST_END_CROWDED_OUT );
    if (toast_queue_count( queue, linux_program ) >= TOAST_WAITING_MAX)
        end_waiting( queue, oldest_of_largest( queue, linux_program ), TOAST_END_CROWDED_OUT );

    if (!++queue->next_id) queue->next_id = 1;
    toast->id = queue->next_id;
    toast->next = NULL;
    for (link = &queue->first; *link; link = &(*link)->next) ;
    *link = toast;
    return toast->id;
}

struct toast *toast_queue_next( struct toast_queue *queue, DWORD now )
{
    struct toast *toast;

    drop_expired( queue, now );
    if (!(toast = queue->first)) return NULL;
    queue->first = toast->next;
    toast->next = NULL;
    return toast;
}

BOOL toast_queue_cancel( struct toast_queue *queue, const struct toast_source *source, UINT id )
{
    struct toast **link;

    for (link = &queue->first; *link; link = &(*link)->next)
    {
        if ((*link)->id != id) continue;
        if (!same_source( &(*link)->source, source )) return FALSE;
        end_waiting( queue, link, TOAST_END_CANCELLED );
        return TRUE;
    }
    return FALSE;
}

void toast_queue_source_gone( struct toast_queue *queue, const struct toast_source *source )
{
    struct toast **link = &queue->first;

    while (*link)
    {
        if (same_source( &(*link)->source, source )) end_waiting( queue, link, TOAST_END_CANCELLED );
        else link = &(*link)->next;
    }
}

static BOOL is_override( WCHAR c )
{
    return (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
}

static BOOL is_break( WCHAR c )
{
    return c == '\r' || c == '\n' || c == 0x85 || c == 0x2028 || c == 0x2029;
}

void toast_clean_text( WCHAR *dst, size_t max, const WCHAR *src, size_t len, BOOL lines )
{
    size_t i, n = 0;

    for (i = 0; i < len && n < max; i++)
    {
        WCHAR c = src[i];

        if (is_break( c ))
        {
            if (c == '\r' && i + 1 < len && src[i + 1] == '\n') i++;
            dst[n++] = lines ? '\n' : ' ';
        }
        else if (c == '\t') dst[n++] = ' ';
        else if (c < 0x20 || (c >= 0x7f && c < 0xa0) || is_override( c )) continue;
        else if (c >= 0xd800 && c < 0xdc00)
        {
            if (i + 1 >= len || src[i + 1] < 0xdc00 || src[i + 1] > 0xdfff) continue;   /* no pair */
            if (n + 2 > max) break;
            dst[n++] = c;
            dst[n++] = src[++i];
        }
        else if (c >= 0xdc00 && c <= 0xdfff) continue;
        else dst[n++] = c;
    }
    dst[n] = 0;
}
