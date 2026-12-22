/*
 * wex-journal-bridge: per-unit failure counts and deliberate-stop flags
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
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef WEX_UNIT_STATE_H
#define WEX_UNIT_STATE_H

#include <stdio.h>
#include <string.h>

#define UNIT_STATES_MAX 128

struct unit_state
{
    char unit[128];
    unsigned int failures;
    int stopping;
    char exit_status[32];
    char exit_code[16];
};

enum unit_state_mode { US_FIND, US_ALLOC, US_EVICT };

/* Find unit's slot; when absent, US_FIND returns NULL, US_ALLOC takes a free slot (else NULL),
 * and US_EVICT takes a free slot or overwrites slot 0. */
static inline struct unit_state *unit_state_lookup( struct unit_state *states, unsigned int count,
                                                    const char *unit, enum unit_state_mode mode )
{
    unsigned int i, slot = 0;

    for (i = 0; i < count; i++)
    {
        if (states[i].unit[0] && !strcmp( states[i].unit, unit )) return &states[i];
        if (!states[i].unit[0] && !slot) slot = i + 1;
    }
    if (mode == US_FIND || (!slot && mode != US_EVICT)) return NULL;
    i = slot ? slot - 1 : 0;
    memset( &states[i], 0, sizeof(states[i]) );
    snprintf( states[i].unit, sizeof(states[i].unit), "%s", unit );
    return &states[i];
}

/* Stopping units have a table of their own: the one with the failure counts can be full, because a unit that failed keeps its
 * slot there (a journal read from its oldest entry names hundreds), and a stop must neither push a count out nor be lost. */

/* Mark a unit as stopping. Its slot is free again when the stop has finished (unit_state_clear_stopping). */
static inline void unit_state_set_stopping( struct unit_state *states, unsigned int count, const char *unit )
{
    struct unit_state *us = unit_state_lookup( states, count, unit, US_ALLOC );

    if (us) us->stopping = 1;
}

/* Clear a unit's stopping flag; return the slot to the table if the unit has never failed. */
static inline void unit_state_clear_stopping( struct unit_state *states, unsigned int count, const char *unit )
{
    struct unit_state *us = unit_state_lookup( states, count, unit, US_FIND );

    if (!us) return;
    us->stopping = 0;
    if (!us->failures) memset( us, 0, sizeof(*us) );
}

static inline int unit_state_is_stopping( struct unit_state *states, unsigned int count, const char *unit )
{
    struct unit_state *us = unit_state_lookup( states, count, unit, US_FIND );

    return us && us->stopping;
}

#endif /* WEX_UNIT_STATE_H */
