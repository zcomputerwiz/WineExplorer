/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Helpers exported by systray.c to other files in wexshell.
 */

#ifndef WEXSHELL_SYSTRAY_H
#define WEXSHELL_SYSTRAY_H

#include <windows.h>

HICON wex_icon_from_argb(const DWORD *pixels, UINT w, UINT h);

#endif /* WEXSHELL_SYSTRAY_H */
