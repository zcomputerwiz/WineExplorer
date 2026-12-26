/*
 * WineExplorer Desktop Environment - Automatic Updates Tray Applet
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#ifndef __WINE_UPDATETRAY_H
#define __WINE_UPDATETRAY_H

#include <windows.h>

BOOL updatetray_init(HWND hwnd_tray);
void updatetray_shutdown(void);
void updatetray_update(void);

#endif /* __WINE_UPDATETRAY_H */
