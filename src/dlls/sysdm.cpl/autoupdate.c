/*
 * WineExplorer Desktop Environment - Automatic Updates Page (sysdm.cpl)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#define WEXUPDATE_PAGE_IMPL
#include "sysdm.h"

INT_PTR CALLBACK autoupdate_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    return wex_au_page_proc(hwnd, msg, wparam, lparam, g_hInstance,
                            ICO_UPDATE_MAIN, ICO_UPDATE_OK, ICO_UPDATE_WARN, ICO_UPDATE_OFF);
}
