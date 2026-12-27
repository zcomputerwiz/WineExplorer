/*
 * Copyright 2022 Rémi Bernon for CodeWeavers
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
 *
 */

#ifndef __WINE_DESKCPL_PRIVATE_H
#define __WINE_DESKCPL_PRIVATE_H

#include <stdarg.h>
#include <stddef.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"

#include "resource.h"
#include "preview.h"

extern INT_PTR CALLBACK theme_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
/* "/Action:OpenTheme /file:X": the Themes page opens with X selected and changed, ready to apply */
extern void theme_page_open_file(const WCHAR *file);
extern INT_PTR CALLBACK desktop_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
extern INT_PTR CALLBACK appearance_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
extern INT_PTR CALLBACK settings_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
/* "Advanced" on the Settings page; device is the display's name, or empty */
extern void display_advanced(HWND parent, const WCHAR *device);

#endif /* __WINE_DESKCPL_PRIVATE_H */
