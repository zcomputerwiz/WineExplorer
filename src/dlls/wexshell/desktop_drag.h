/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#ifndef __WINE_EXPLORER_DESKTOP_DRAG_H
#define __WINE_EXPLORER_DESKTOP_DRAG_H

#include "desktop_view.h"

void desktop_drag_register(HWND hwnd);
void desktop_drag_revoke(HWND hwnd);
/* Drags the files, which are in one folder, until the button goes up. offsets: the mouse, and the place of each icon from there, in
 * pixels at the system's icon spacing. Returns FALSE when they could not be dragged. */
BOOL desktop_drag_files(HWND hwnd, WCHAR (*paths)[MAX_PATH], const POINT *offsets, int count);

/* What the view does for it. Points are in screen coordinates. */
const DESKTOP_ITEM *desktop_view_drop_item(POINT pt);        /* the icon there, none of those that are dragged */
void desktop_view_mark_drop_item(const WCHAR *path);         /* drawn as selected; NULL for none */
void desktop_view_move_dragged(POINT pt);                    /* the icons that are dragged follow the mouse */
void desktop_view_return_dragged(void);                      /* back to where they were */
void desktop_view_put_dragged(void);                         /* they stay where they are now */
void desktop_view_expect_files(IDataObject *data, POINT pt); /* dropped there; their icons come with the next look at the folder */
BOOL desktop_path_answers(const WCHAR *path, BOOL check_link);

#endif
