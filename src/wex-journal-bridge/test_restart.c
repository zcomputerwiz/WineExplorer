/*
 * Unit tests for wex-journal-bridge's Restart= decision table (restart_policy.h)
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

#include <stdio.h>

#include "restart_policy.h"
#include "unit_state.h"

static int check( const char *name, int ok, unsigned int *passed, unsigned int *failed )
{
    if (ok) (*passed)++;
    else
    {
        fprintf( stderr, "FAIL: %s\n", name );
        (*failed)++;
    }
    return ok;
}

static void test_unit_states( unsigned int *passed, unsigned int *failed )
{
    static struct unit_state states[UNIT_STATES_MAX], stopping[UNIT_STATES_MAX];
    struct unit_state *us;
    char name[32];
    unsigned int i;

    /* 128 units fill the table (a failed unit in slot 0), then one more Stopping must not evict slot 0 */
    memset( states, 0, sizeof(states) );
    us = unit_state_lookup( states, UNIT_STATES_MAX, "failed-0.service", US_EVICT );
    us->failures = 3;
    snprintf( us->exit_status, sizeof(us->exit_status), "42" );
    snprintf( us->exit_code, sizeof(us->exit_code), "exited" );
    for (i = 1; i < UNIT_STATES_MAX; i++)
    {
        snprintf( name, sizeof(name), "stop-%u.service", i );
        unit_state_set_stopping( states, UNIT_STATES_MAX, name );
    }
    unit_state_set_stopping( states, UNIT_STATES_MAX, "stop-overflow.service" );
    check( "overflow stopping keeps slot 0 unit",
           !strcmp( states[0].unit, "failed-0.service" ), passed, failed );
    check( "overflow stopping keeps slot 0 count", states[0].failures == 3, passed, failed );
    check( "overflow stopping keeps slot 0 exit status",
           !strcmp( states[0].exit_status, "42" ) && !strcmp( states[0].exit_code, "exited" ), passed, failed );
    check( "overflow stopping allocates no slot",
           unit_state_lookup( states, UNIT_STATES_MAX, "stop-overflow.service", US_FIND ) == NULL,
           passed, failed );

    /* Stopping an already-tracked failed unit still sets stopping even when the table is full */
    unit_state_set_stopping( states, UNIT_STATES_MAX, "failed-0.service" );
    check( "full table sets stopping on existing failed unit", states[0].stopping == 1, passed, failed );
    check( "full table keeps failure count when setting stopping", states[0].failures == 3, passed, failed );

    /* Started clears stopping on the failed unit and keeps its count */
    unit_state_clear_stopping( states, UNIT_STATES_MAX, "failed-0.service" );
    check( "Started clears stopping on failed unit", states[0].stopping == 0, passed, failed );
    check( "Started keeps failure count on failed unit",
           !strcmp( states[0].unit, "failed-0.service" ) && states[0].failures == 3, passed, failed );

    /* A unit that only stopped gives its slot back on Stopped, allowing a new unit to take it */
    unit_state_clear_stopping( states, UNIT_STATES_MAX, "stop-1.service" );
    check( "Stopped frees slot of unit without failures",
           states[1].unit[0] == 0 &&
           unit_state_lookup( states, UNIT_STATES_MAX, "stop-1.service", US_FIND ) == NULL,
           passed, failed );
    unit_state_set_stopping( states, UNIT_STATES_MAX, "stop-overflow.service" );
    us = unit_state_lookup( states, UNIT_STATES_MAX, "stop-overflow.service", US_FIND );
    check( "freed slot is reused by next Stopping",
           us != NULL && us == &states[1] && us->stopping == 1, passed, failed );
    unit_state_clear_stopping( states, UNIT_STATES_MAX, "never-seen.service" );
    check( "clear on unknown unit does nothing",
           unit_state_lookup( states, UNIT_STATES_MAX, "never-seen.service", US_FIND ) == NULL,
           passed, failed );

    /* as in the bridge: a full table of units that failed, and a stop in the other one */
    memset( states, 0, sizeof(states) );
    memset( stopping, 0, sizeof(stopping) );
    for (i = 0; i < UNIT_STATES_MAX; i++)
    {
        snprintf( name, sizeof(name), "failed-%u.service", i );
        unit_state_lookup( states, UNIT_STATES_MAX, name, US_EVICT )->failures = 1;
    }
    unit_state_set_stopping( stopping, UNIT_STATES_MAX, "new.service" );
    unit_state_lookup( states, UNIT_STATES_MAX, "new.service", US_EVICT )->failures++;
    check( "a stop is known while the failure table is full",
           unit_state_is_stopping( stopping, UNIT_STATES_MAX, "new.service" ), passed, failed );
    check( "another unit is not stopping",
           !unit_state_is_stopping( stopping, UNIT_STATES_MAX, "failed-5.service" ), passed, failed );
    unit_state_clear_stopping( stopping, UNIT_STATES_MAX, "new.service" );
    check( "Stopped ends it and frees the slot",
           !unit_state_is_stopping( stopping, UNIT_STATES_MAX, "new.service" ) && !stopping[0].unit[0], passed, failed );
}

struct test_case
{
    const char *restart;
    const char *type;
    const char *result;
    int expected;
};

int main(void)
{
    static const char *const restarts[] = {
        "no", "always", "on-success", "on-failure", "on-abnormal", "on-abort", "on-watchdog"
    };
    static const char *const results[] = {
        "success", "exit-code", "signal", "core-dump", "timeout", "watchdog",
        "start-limit-hit", "exec-condition", "oom-kill", "protocol", "resources", "unknown"
    };
    /* systemd.service(5) Table 1, plus protocol and resources measured on systemd 257; rows indexed by results[],
     * columns by restarts[] */
    static const int table[12][7] = {
        /*                    no  always  on-succ  on-fail  on-abn  on-abt  on-wd */
        /* success */       {  0,      1,       1,       0,      0,      0,     0 },
        /* exit-code */     {  0,      1,       0,       1,      0,      0,     0 },
        /* signal */        {  0,      1,       0,       1,      1,      1,     0 },
        /* core-dump */     {  0,      1,       0,       1,      1,      1,     0 },
        /* timeout */       {  0,      1,       0,       1,      1,      0,     0 },
        /* watchdog */      {  0,      1,       0,       1,      1,      0,     1 },
        /* start-limit-hit*/{  0,      0,       0,       0,      0,      0,     0 },
        /* exec-condition */{  0,      0,       0,       0,      0,      0,     0 },
        /* oom-kill */      {  0,      0,       0,       0,      0,      0,     0 },
        /* protocol */      {  0,      1,       0,       1,      1,      0,     0 },
        /* resources */     {  0,      1,       0,       1,      1,      0,     0 },
        /* unknown */       {  0,      0,       0,       0,      0,      0,     0 },
    };
    static const struct test_case extra[] = {
        /* Type=oneshot rejects always and on-success, keeps the other settings */
        { "always",      "oneshot", "success",   0 },
        { "always",      "oneshot", "exit-code", 0 },
        { "always",      "oneshot", "signal",    0 },
        { "on-success",  "oneshot", "success",   0 },
        { "on-success",  "oneshot", "exit-code", 0 },
        { "on-failure",  "oneshot", "exit-code", 1 },
        { "on-failure",  "oneshot", "success",   0 },
        { "on-abnormal", "oneshot", "timeout",   1 },
        { "on-abort",    "oneshot", "core-dump", 1 },
        { "on-watchdog", "oneshot", "watchdog",  1 },
        { "always",      "oneshot", "protocol",  0 },
        { "on-failure",  "oneshot", "protocol",  1 },
        { "on-abnormal", "oneshot", "resources", 1 },
        /* Unreadable or unknown Restart= / result keeps today's behaviour (0) */
        { NULL,          "simple",  "exit-code", 0 },
        { "",            "simple",  "exit-code", 0 },
        { "bogus",       "simple",  "exit-code", 0 },
        { "always",      "simple",  NULL,        0 },
        { "always",      "simple",  "",          0 },
        { "on-failure",  NULL,      "exit-code", 1 },
        { "always",      "",        "exit-code", 1 },
    };
    unsigned int i, j, passed = 0, failed = 0;

    for (i = 0; i < sizeof(results) / sizeof(results[0]); i++)
    {
        for (j = 0; j < sizeof(restarts) / sizeof(restarts[0]); j++)
        {
            int got = restart_would_trigger( restarts[j], "simple", results[i] );
            if (got != table[i][j])
            {
                fprintf( stderr, "FAIL: restart=%s type=simple result=%s: got %d, expected %d\n",
                         restarts[j], results[i], got, table[i][j] );
                failed++;
            }
            else passed++;
        }
    }
    for (i = 0; i < sizeof(extra) / sizeof(extra[0]); i++)
    {
        int got = restart_would_trigger( extra[i].restart, extra[i].type, extra[i].result );
        if (got != extra[i].expected)
        {
            fprintf( stderr, "FAIL: restart=%s type=%s result=%s: got %d, expected %d\n",
                     extra[i].restart ? extra[i].restart : "(null)",
                     extra[i].type ? extra[i].type : "(null)",
                     extra[i].result ? extra[i].result : "(null)",
                     got, extra[i].expected );
            failed++;
        }
        else passed++;
    }
    test_unit_states( &passed, &failed );
    printf( "test_restart: %u passed, %u failed\n", passed, failed );
    return failed ? 1 : 0;
}
