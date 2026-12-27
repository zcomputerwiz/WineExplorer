/*
 * Journal resume cursor regression (B309).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <assert.h>
#define main bridge_main
#include "wex-journal-bridge.c"
#undef main

static const char *queued_cursor(void)
{
    const char *source = out_tail->data + sizeof(struct wexj_header) + sizeof(struct wexj_event);

    return source + strlen( source ) + 1;
}

int main(void)
{
    const char *text[] = {"failure"};

    /* Slot order differs from journal order after a slot is reused. */
    strcpy( pendings[7].unit, "older.service" );
    strcpy( pendings[0].unit, "younger.service" );
#ifdef B309_BASELINE
    /* Compile this same test against the original bridge with -DB309_BASELINE. */
    strcpy( pendings[7].cursor, "older" );
    strcpy( pendings[0].cursor, "younger" );
#else
    strcpy( pendings[7].before, "before-older" );
    pendings[7].sequence = 1;
    strcpy( pendings[0].before, "between" );
    pendings[0].sequence = 2;
#endif
    strcpy( newest_cursor, "newest" );

    emit_pending( &pendings[0], 1 );
    assert( !strcmp( queued_cursor(), "before-older" ) );
    send_event( "service-start", WEXJ_LOG_SYSTEM, "Service Control Manager", EVT_ERROR, 7000, "newest", 1, text );
    assert( !strcmp( queued_cursor(), "before-older" ) );
    emit_pending( &pendings[7], 1 );
    assert( !strcmp( queued_cursor(), "newest" ) );
    drop_out();
    return 0;
}
