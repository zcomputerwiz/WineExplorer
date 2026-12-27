/*
 * WineExplorer Desktop Environment - Power Management & Display Manager Integration
 *
 * Implements authentic "Shut Down Windows" dialog and Linux power management
 * (systemd-logind D-Bus, systemctl poweroff/reboot, session termination).
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#ifndef __WINE_EXPLORER_POWER_MGMT_H
#define __WINE_EXPLORER_POWER_MGMT_H

#include <windows.h>

#define POWER_ACTION_SHUTDOWN 0
#define POWER_ACTION_RESTART  1
#define POWER_ACTION_LOGOFF   2
#define POWER_ACTION_STANDBY  3
#define POWER_ACTION_SWITCHUSER 4
#define POWER_ACTION_LOCK     5

/* Power Management API */
typedef void (__cdecl *WEX_POWER_SHOW_DIALOG)(HWND parent);
void power_mgmt_show_shutdown_dialog(HWND parent);
/* Every shut down, restart and log off goes through this: it asks the programs first (WM_QUERYENDSESSION) and tells the user
 * when one refuses. About one that does not answer for 20 s the user is asked ("End Program"). TRUE when the action has begun. */
BOOL power_mgmt_execute_action(int action);
void power_mgmt_show_logoff_dialog(HWND parent);

#endif /* __WINE_EXPLORER_POWER_MGMT_H */
