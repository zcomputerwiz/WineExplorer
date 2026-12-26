/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The shell's queue of notifications (src/dlls/wexshell/toastqueue.c) by itself: limits, rate, replacing, expiry, text.
 * It opens no window and shows nothing. build: tests/toast/build-queuetest.sh
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "toastqueue.h"

static int failures, checks;
static UINT ended[8];
static UINT last_ended;

#define check( ok, ... ) do { checks++; if (!(ok)) { failures++; printf( "FAIL %d: ", __LINE__ ); printf( __VA_ARGS__ ); printf( "\n" ); } } while (0)

static void note_end( struct toast *toast, enum toast_end why )
{
    ended[why]++;
    last_ended = toast->id;
}

static void reset( struct toast_queue *queue )
{
    struct toast *toast;

    while ((toast = queue->first)) { queue->first = toast->next; toast_free( toast ); }
    memset( queue, 0, sizeof(*queue) );
    queue->ended = note_end;
    memset( ended, 0, sizeof(ended) );
    last_ended = 0;
}

static struct toast *make( enum toast_kind kind, const WCHAR *key, const WCHAR *tag )
{
    struct toast *toast = calloc( 1, sizeof(*toast) );

    toast->source.kind = kind;
    wcscpy( toast->source.key, key );
    wcscpy( toast->tag, tag );
    return toast;
}

static UINT count_of( const struct toast_queue *queue, const WCHAR *key )
{
    const struct toast *toast;
    UINT n = 0;

    for (toast = queue->first; toast; toast = toast->next) if (!wcscmp( toast->source.key, key )) n++;
    return n;
}

static void test_limits( struct toast_queue *queue )
{
    WCHAR key[16];
    UINT i, first, id;

    /* one source: five wait, a sixth pushes out its own oldest */
    reset( queue );
    first = toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"" ), 0 );
    for (i = 0; i < 4; i++) toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"" ), 0 );
    check( count_of( queue, L"a" ) == 5 && !ended[TOAST_END_CROWDED_OUT], "five of one source wait" );
    toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"" ), 0 );
    check( count_of( queue, L"a" ) == 5 && ended[TOAST_END_CROWDED_OUT] == 1 && last_ended == first, "the sixth pushes out the oldest" );

    /* the total: the source with the most loses its oldest, not a quiet one */
    reset( queue );
    toast_queue_add( queue, make( TOAST_PACKAGE, L"quiet", L"" ), 0 );
    first = toast_queue_add( queue, make( TOAST_PACKAGE, L"loud", L"" ), 0 );
    for (i = 0; i < 4; i++) toast_queue_add( queue, make( TOAST_PACKAGE, L"loud", L"" ), 0 );
    for (i = 0; i < 14; i++)
    {
        swprintf( key, 16, L"p%u", i );
        toast_queue_add( queue, make( TOAST_DESKTOP, key, L"" ), 0 );
    }
    check( toast_queue_count( queue, FALSE ) == 20 && !ended[TOAST_END_CROWDED_OUT], "twenty wait (%u)", toast_queue_count( queue, FALSE ) );
    toast_queue_add( queue, make( TOAST_PACKAGE, L"new", L"" ), 0 );
    check( toast_queue_count( queue, FALSE ) == 20 && last_ended == first && count_of( queue, L"loud" ) == 4 &&
           count_of( queue, L"quiet" ) == 1, "the largest source makes room" );

    /* Linux programs have their own total */
    id = toast_queue_add( queue, make( TOAST_LINUX, L":1.5", L"" ), 0 );
    check( id && toast_queue_count( queue, FALSE ) == 20 && toast_queue_count( queue, TRUE ) == 1 && ended[TOAST_END_CROWDED_OUT] == 1,
           "a Linux program takes no Windows program's place" );

    /* the same key of another kind is another source */
    reset( queue );
    for (i = 0; i < 5; i++) toast_queue_add( queue, make( TOAST_PACKAGE, L"x", L"" ), 0 );
    toast_queue_add( queue, make( TOAST_DESKTOP, L"x", L"" ), 0 );
    check( !ended[TOAST_END_CROWDED_OUT] && toast_queue_count( queue, FALSE ) == 6, "a desktop program with a package's name is another source" );
}

static void test_rate( struct toast_queue *queue )
{
    DWORD start = 0xfffff000;   /* the tick count wraps during the test */
    WCHAR key[16];
    UINT i, sent = 0;

    reset( queue );
    for (i = 0; i < 30; i++) if (toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"t" ), start )) sent++;
    check( sent == TOAST_RATE_BURST, "%u of 30 at once", sent );
    check( toast_queue_add( queue, make( TOAST_PACKAGE, L"b", L"t" ), start ), "another source is not held up" );
    check( !toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"t" ), start + TOAST_RATE_MS - 1 ), "none before its time" );
    check( toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"t" ), start + TOAST_RATE_MS ), "one after its time" );
    check( !toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"t" ), start + TOAST_RATE_MS ), "and only one" );
    for (i = sent = 0; i < 30; i++)
        if (toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"t" ), start + 100 * TOAST_RATE_MS )) sent++;
    check( sent == TOAST_RATE_BURST, "%u of 30 after a long pause", sent );

    /* more sources than are remembered: the table stays within its size */
    for (i = 0; i < 3 * TOAST_SOURCES_MAX; i++)
    {
        swprintf( key, 16, L"s%u", i );
        check( toast_queue_add( queue, make( TOAST_DESKTOP, key, L"" ), start + 200 * TOAST_RATE_MS + i ), "source %u", i );
    }
    check( queue->rate_count == TOAST_SOURCES_MAX && toast_queue_count( queue, FALSE ) == TOAST_WAITING_MAX, "%u remembered, %u wait",
           queue->rate_count, toast_queue_count( queue, FALSE ) );
}

static void test_replace( struct toast_queue *queue )
{
    struct toast_source other = { .kind = TOAST_PACKAGE, .key = L"b" };
    struct toast *toast;
    UINT one, two, id;

    reset( queue );
    one = toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"mail" ), 0 );
    two = toast_queue_add( queue, make( TOAST_PACKAGE, L"b", L"mail" ), 0 );
    check( !ended[TOAST_END_REPLACED], "the same tag of another source stays" );
    id = toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"mail" ), 0 );
    check( ended[TOAST_END_REPLACED] == 1 && last_ended == one && id != one, "the same tag of the same source is replaced" );
    toast = make( TOAST_PACKAGE, L"a", L"mail" );
    wcscpy( toast->group, L"g" );
    toast_queue_add( queue, toast, 0 );
    check( ended[TOAST_END_REPLACED] == 1, "another group stays" );

    check( !toast_queue_cancel( queue, &other, id ), "a source cannot take back another's" );
    check( toast_queue_cancel( queue, &other, two ) && ended[TOAST_END_CANCELLED] == 1, "its own it can" );
    check( !toast_queue_cancel( queue, &other, two ), "once" );
    other.key[0] = 'a';
    toast_queue_source_gone( queue, &other );
    check( !queue->first && ended[TOAST_END_CANCELLED] == 3, "a source that is gone has none left" );
}

static void test_expiry( struct toast_queue *queue )
{
    struct toast *toast;
    UINT id;

    reset( queue );
    toast = make( TOAST_PACKAGE, L"a", L"" );
    toast->has_expiry = TRUE;
    toast->expires = 50;                /* after the wrap */
    toast_queue_add( queue, toast, 0xffffff00 );
    id = toast_queue_add( queue, make( TOAST_PACKAGE, L"a", L"" ), 0xffffff00 );
    check( !ended[TOAST_END_EXPIRED], "not expired before its time" );
    toast = toast_queue_next( queue, 50 );
    check( ended[TOAST_END_EXPIRED] == 1 && toast && toast->id == id, "the expired one is passed over" );
    toast_free( toast );
    check( !toast_queue_next( queue, 50 ), "nothing left" );
}

static void check_text( const WCHAR *src, size_t max, BOOL lines, const WCHAR *expected, int line )
{
    WCHAR dst[64];

    wmemset( dst, 0xfffd, 64 );
    toast_clean_text( dst, max, src, wcslen( src ), lines );
    checks++;
    if (wcscmp( dst, expected ) || dst[max + 1] != 0xfffd)
    {
        failures++;
        printf( "FAIL %d: text cleaned to %u characters\n", line, (unsigned)wcslen( dst ) );
    }
}
#define TEXT_IS( src, max, lines, expected ) check_text( src, max, lines, expected, __LINE__ )

static void test_text(void)
{
    TEXT_IS( L"plain", 20, FALSE, L"plain" );
    TEXT_IS( L"", 20, FALSE, L"" );
    TEXT_IS( L"abcdef", 3, FALSE, L"abc" );
    TEXT_IS( L"a\r\nb\nc\x2028" L"d", 20, TRUE, L"a\nb\nc\nd" );
    TEXT_IS( L"a\r\nb\tc", 20, FALSE, L"a b c" );
    TEXT_IS( L"a\x01\x1b\x7f\x9f" L"b", 20, TRUE, L"ab" );
    TEXT_IS( L"exe.\x202e" L"gpj\x2066x\x2069", 20, FALSE, L"exe.gpjx" );
    TEXT_IS( L"a\xd83d\xde00" L"b", 20, FALSE, L"a\xd83d\xde00" L"b" );
    TEXT_IS( L"a\xd83d\xde00", 2, FALSE, L"a" );            /* no room for the pair */
    TEXT_IS( L"\xde00" L"a\xd83d", 20, FALSE, L"a" );       /* halves */
    TEXT_IS( L"\xd83d\xd83d\xde00", 20, FALSE, L"\xd83d\xde00" );
}

int main(void)
{
    static struct toast_queue queue;

    test_limits( &queue );
    test_rate( &queue );
    test_replace( &queue );
    test_expiry( &queue );
    test_text();
    reset( &queue );
    printf( "queuetest: %d checks, %d failures\n", checks, failures );
    return failures != 0;
}
