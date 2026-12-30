/*
 * WineExplorer Desktop Environment - Desktop View Surface
 *
 * Implements complete feature parity with Windows Desktop:
 * - Icon grid layout, auto-arrange, align-to-grid, registry position persistence
 * - Namespace objects: My Computer, My Documents, Recycle Bin, Network Places
 * - Physical directory enumeration from CSIDL_DESKTOPDIRECTORY & CSIDL_COMMON_DESKTOPDIRECTORY
 * - Selection marquee (rubber-band selection box), multi-item selection, drag-and-drop
 * - Desktop context menu (Arrange, Line up, Refresh, New, Properties)
 * - Multi-mode wallpaper rendering engine (Center, Tile, Stretch, Fit, Fill)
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

#ifndef __WINE_EXPLORER_DESKTOP_VIEW_H
#define __WINE_EXPLORER_DESKTOP_VIEW_H

#include <windows.h>
#include <shlobj.h>

typedef enum _DESKTOP_ITEM_TYPE
{
    DESKTOP_ITEM_NAMESPACE,
    DESKTOP_ITEM_FILE,
    DESKTOP_ITEM_FOLDER,
    DESKTOP_ITEM_SHORTCUT
} DESKTOP_ITEM_TYPE;

struct desktop_picture;

typedef struct _DESKTOP_ITEM
{
    DESKTOP_ITEM_TYPE type;
    int csidl;                  /* the special folder of a DESKTOP_ITEM_NAMESPACE, else -1 */
    WCHAR display_name[MAX_PATH];
    WCHAR target_path[MAX_PATH];
    WCHAR arguments[MAX_PATH];
    HICON icon;                 /* that of its kind until its own has been read */
    struct desktop_picture *picture;   /* its own, asked for and not there yet (desktop_pictures.h) */
    POINT pos;
    RECT  bounds;
    POINT drag_from;            /* pos when the button went down */
    BOOL  selected;
    BOOL  focused;
    BOOL  dragged;              /* one of those that follow the mouse, from drag_from */
    POINT drag_from;
    BOOL  drop_here;            /* files are dragged over it, and it would take them */
    int   grid_x;               /* the cell on its monitor */
    int   grid_y;
    POINT base;                 /* the origin of its monitor, in screen coordinates as pos and bounds */
    BOOL  displaced;            /* its own place cannot be seen (the monitor is gone) and stays stored */
    ULONGLONG size;             /* what the icons are sorted by, read with the folder */
    FILETIME modified;
    WCHAR type_name[80];
} DESKTOP_ITEM;

typedef struct _DESKTOP_VIEW
{
    HWND hwnd;
    HWND parent_desktop;
    BOOL  host_monitors;        /* the desktop has the monitors of the host (explorer's /monitors) */
    POINT origin;               /* the screen position of the view's client area */

    DESKTOP_ITEM **items;
    int item_count;
    int item_capacity;

    int grid_cx;
    int grid_cy;
    int icon_size;
    int placed_cx;              /* the grid the items' places are counted in */
    int placed_cy;
    UINT dpi;

    BOOL auto_arrange;
    BOOL align_to_grid;
    BOOL show_desktop_icons;

    /* Selection marquee */
    BOOL  marquee_active;
    POINT marquee_start;
    POINT marquee_current;
    RECT  marquee_rect;

    /* Dragging item */
    BOOL  drag_active;
    POINT drag_start;
    int   dragged_index;
    BOOL  drag_right;       /* with the right button */
    BOOL  drag_moved;       /* farther than a click: it stays a drag when it comes back */
    BOOL  deselect;         /* at the next button up */
    BOOL  deselect;       /* at the next button up */
    BOOL  menu_open;        /* pointing at an icon selects none meanwhile */

    /* Folder Options click/underline state */
    BOOL  single_click;
    int   underline_mode;   /* 0 = always, 2 = hover only */
    int   hover_index;
    BOOL  tracking_leave;

    /* Wallpaper image */
    HBITMAP hbm_wallpaper;
    int     wallpaper_width;
    int     wallpaper_height;
    int     wallpaper_style;
} DESKTOP_VIEW;

/* Desktop View API */
HWND desktop_view_create(HWND parent_desktop, int width, int height);
void desktop_view_destroy(void);

void desktop_view_refresh(void);
void desktop_view_auto_arrange(void);
void desktop_view_align_to_grid(void);
/* Any picture format; NULL when it cannot be read. It reads the file: for a job (path_job.h), not for a window's thread. */
HBITMAP desktop_view_load_picture(const WCHAR *path);
void desktop_view_paint(HDC hdc, const RECT *clip_rect);
void desktop_view_on_display_change(int width, int height);
HWND desktop_view_get_hwnd(void);
void desktop_view_hold_icons(BOOL hold);
BOOL desktop_delete_path(HWND owner, const WCHAR *path);

#endif /* __WINE_EXPLORER_DESKTOP_VIEW_H */
