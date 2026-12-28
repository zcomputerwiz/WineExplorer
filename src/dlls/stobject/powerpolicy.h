/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * What the active power scheme makes the computer do (powerpolicy.c). All calls belong to the thread of the power icon.
 */
#ifndef __STOBJECT_POWERPOLICY_H
#define __STOBJECT_POWERPOLICY_H

#include <windows.h>

/* hwnd gets a WM_TIMER with timer_id for powerpolicy_timer */
void powerpolicy_start(HWND hwnd, UINT_PTR timer_id);
void powerpolicy_stop(void);
void powerpolicy_timer(void);
/* the settings changed: read them again */
void powerpolicy_apply(void);
/* plugged in or running on batteries */
void powerpolicy_set_source(BOOL on_battery);
/* WEX_HOST_CHANGE_SLEEP */
void powerpolicy_sleep_changed(void);

#endif
