/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * What the active power scheme makes the computer do (powerpolicy.c). All calls belong to the thread of the power icon.
 */
#ifndef __STOBJECT_POWERPOLICY_H
#define __STOBJECT_POWERPOLICY_H

#include <windows.h>

/* hwnd gets a WM_TIMER with timer_id or requests_timer_id for powerpolicy_timer, and requests_msg for
 * powerpolicy_requests_changed: a Windows program asked that the monitor or the computer stays awake, or does not any more */
void powerpolicy_start(HWND hwnd, UINT_PTR timer_id, UINT_PTR requests_timer_id, UINT requests_msg);
void powerpolicy_requests_changed(void);
void powerpolicy_stop(void);
void powerpolicy_timer(UINT_PTR id);
/* the settings changed: read them again */
void powerpolicy_apply(void);
/* plugged in or running on batteries */
void powerpolicy_set_source(BOOL on_battery);
/* WEX_HOST_CHANGE_SLEEP */
void powerpolicy_sleep_changed(void);

#endif
