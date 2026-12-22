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
    printf( "test_restart: %u passed, %u failed\n", passed, failed );
    return failed ? 1 : 0;
}
