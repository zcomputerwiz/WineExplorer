/*
 * WineExplorer Desktop Environment - windows of Linux programs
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

#ifndef __WINE_EXPLORER_LINUX_WINDOWS_H
#define __WINE_EXPLORER_LINUX_WINDOWS_H

#include <windows.h>

void linux_windows_start(void);
void linux_windows_stop(void);
/* WINE_EXPERIMENTAL=waylanddpi: win32u owns window scale, the shell converts only its own frames. */
BOOL wex_dpi_switch(void);
/* The output scale is now SCALE (120ths): the shell converts every window's placement, once per change (Wayland). */
void wex_scale_changed(UINT scale);
void wex_window_scale_changed(HWND hwnd);
/* Return an owned icon from X11 pixels, including windows of other Wine processes. */
HICON linux_windows_copy_icon(HWND hwnd, DWORD size);

/* desktop.c, from any thread: composition ended by itself */
extern void composition_ended( DWORD err );

#endif
