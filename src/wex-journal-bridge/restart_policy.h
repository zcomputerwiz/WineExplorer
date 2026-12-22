/*
 * wex-journal-bridge: whether systemd's Restart= setting would restart a service for a failure result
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

#ifndef WEX_RESTART_POLICY_H
#define WEX_RESTART_POLICY_H

#include <string.h>

/* Whether systemd's Restart= setting would restart a service for this UNIT_RESULT.
 * No side effects; 0 when the setting cannot be read, is unknown, or would not restart.
 *
 * - success, exit-code, signal, core-dump, timeout, watchdog: from systemd.service(5) Table 1.
 * - protocol, resources: measured live on Debian 13 (systemd 257) with Type=notify exiting without
 *   READY=1 and with a missing EnvironmentFile=; both restarted under always, on-failure and
 *   on-abnormal only (matching timeout).
 * - start-limit-hit: never restarts (systemd.unit(5)).
 * - exec-condition: documented as skipping the service without restart (systemd.exec(5)); not
 *   measured here, returns 0.
 * - oom-kill: not measured here (OOM killer not provoked) and not in Table 1; returns 0.
 * - Type=oneshot rejects Restart=always and Restart=on-success (systemd.service(5)).
 * - RestartPreventExitStatus= and RestartForceExitStatus= are not checked here: MID_UNIT_FAILED
 *   does not say whether the exiting process was the main service process, and EXIT_STATUS holds
 *   signal names rather than D-Bus signal numbers. RestartForceExitStatus= still yields 7031
 *   whenever PID 1 logs a scheduled restart. */
static inline int restart_would_trigger( const char *restart, const char *type, const char *result )
{
    if (!restart || !restart[0] || !result || !result[0]) return 0;
    if (!strcmp( restart, "no" )) return 0;
    if (!strcmp( result, "start-limit-hit" ) || !strcmp( result, "exec-condition" )) return 0;
    if (type && !strcmp( type, "oneshot" ) && (!strcmp( restart, "always" ) || !strcmp( restart, "on-success" )))
        return 0;

    if (!strcmp( result, "success" ))
        return !strcmp( restart, "always" ) || !strcmp( restart, "on-success" );
    if (!strcmp( result, "exit-code" ))
        return !strcmp( restart, "always" ) || !strcmp( restart, "on-failure" );
    if (!strcmp( result, "signal" ) || !strcmp( result, "core-dump" ))
        return !strcmp( restart, "always" ) || !strcmp( restart, "on-failure" ) ||
               !strcmp( restart, "on-abnormal" ) || !strcmp( restart, "on-abort" );
    if (!strcmp( result, "timeout" ) || !strcmp( result, "protocol" ) || !strcmp( result, "resources" ))
        return !strcmp( restart, "always" ) || !strcmp( restart, "on-failure" ) ||
               !strcmp( restart, "on-abnormal" );
    if (!strcmp( result, "watchdog" ))
        return !strcmp( restart, "always" ) || !strcmp( restart, "on-failure" ) ||
               !strcmp( restart, "on-abnormal" ) || !strcmp( restart, "on-watchdog" );
    return 0;
}

#endif /* WEX_RESTART_POLICY_H */
