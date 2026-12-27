/*
 * WineExplorer package registration command (wexappx.exe): the Start menu entries
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef WEXAPPX_MENU_H
#define WEXAPPX_MENU_H

#include <windows.h>
#include "wine/wex_appx_record.h"

#define APP_MODEL_ID_MAX (WEX_RECORD_FULL_NAME_MAX + 1 + WEX_RECORD_APP_ID_MAX)

struct menu_app     /* an application of an installed package */
{
    WCHAR id[APP_MODEL_ID_MAX + 1];             /* family!application */
    WCHAR full_name[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR app_id[WEX_RECORD_APP_ID_MAX + 1];
    WCHAR version[24];
    WCHAR root[MAX_PATH];                       /* the package's folder */
    WCHAR executable[WEX_RECORD_REL_PATH_MAX + 1];
    WCHAR logo[WEX_RECORD_REL_PATH_MAX + 1];    /* Square44x44Logo as the manifest has it, or empty */
    WCHAR color[32];                            /* BackgroundColor */
    BOOL  hidden;                               /* AppListEntry="none" */
    BOOL  unreadable;                           /* the manifest cannot be read; id is "family!" then */
};

/* menu.c: makes the user's Start menu agree with the applications; without enabled the entries are taken away */
int update_menu( const struct menu_app *apps, unsigned int count, BOOL enabled );
/* menuicon.c: an icon file of an application's logo; FALSE without a usable picture */
BOOL write_logo_icon( const struct menu_app *app, const WCHAR *path );

#endif
