/*
 * WineExplorer Desktop Environment - Explorer window (menus, toolbars, address bar, status bar)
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

#ifndef __WINE_EXPLORER_BROWSER_H
#define __WINE_EXPLORER_BROWSER_H

#include "wextheme.h"
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <commoncontrols.h>

struct search_ui;
struct categories;
struct cp_link;

typedef struct
{
    IExplorerBrowser *browser;
    HWND main_window, path_box;
    INT rebar_height;
    LPITEMIDLIST pidl;
    IImageList *icon_list;
    DWORD advise_cookie;

    IShellWindows *sw;
    LONG sw_cookie;

    /* XP style chrome */
    HWND rebar, toolbar, address_band, brand, status, taskpane;
    HIMAGELIST tb_normal, tb_hot;
    BOOL show_toolbar, show_address, show_status, show_folders;
    BOOL navigating;
    BOOL status_pending;
    HWND view_window;
    HWND last_focus;            /* the control that had the keyboard when another window became active */
    ULONG folder_notify;
    struct search_ui *search;   /* Search Companion and Search Results, when searching */
    BOOL search_started;         /* the window opened as Search Results: its first navigation keeps the results */
    struct categories *categories;   /* the Control Panel by category; NULL until the window has shown that folder */
    UINT brand_frame;
    int network_sort;            /* Network Connections: the column it is sorted by, counted from 1; 0: none, or downwards */
    int view_mode;
    UINT next_view_mode;   /* what the browser makes its next view with */
} explorer_info;

enum
{
    BACK_BUTTON = 100, FORWARD_BUTTON, UP_BUTTON, SEARCH_BUTTON, FOLDERS_BUTTON, VIEWS_BUTTON, GO_BUTTON,

    IDM_FILE_NEWFOLDER = 200, IDM_FILE_DELETE, IDM_FILE_RENAME, IDM_FILE_PROPERTIES, IDM_FILE_CLOSE,
    IDM_EDIT_CUT, IDM_EDIT_COPY, IDM_EDIT_PASTE, IDM_EDIT_SELECTALL, IDM_EDIT_INVERT,
    IDM_VIEW_STANDARD, IDM_VIEW_ADDRESS, IDM_VIEW_STATUS, IDM_VIEW_FOLDERS,
    IDM_VIEW_THUMBNAILS, IDM_VIEW_TILES, IDM_VIEW_ICONS, IDM_VIEW_LIST, IDM_VIEW_DETAILS,
    IDM_VIEW_REFRESH, IDM_GO_BACK, IDM_GO_FORWARD, IDM_GO_UP,
    IDM_TOOLS_FOLDEROPTIONS, IDM_HELP_ABOUT,
    IDM_EDIT_UNDO, IDM_EDIT_PASTELINK, IDM_EDIT_COPYTO, IDM_EDIT_MOVETO, IDM_VIEW_FILMSTRIP,
    /* Network Connections: verbs of the selected connection */
    IDM_NET_ENABLE, IDM_NET_DISABLE, IDM_NET_REPAIR, IDM_NET_STATUS, IDM_NET_WIRELESS,
    IDM_FAVORITES_FIRST = 400   /* one id per entry of the Favorites folder */
};

#define IDT_BROWSER_STATUS 1
#define IDT_BROWSER_BRAND  2
#define WM_BROWSER_FOLDER_CHANGED (WM_APP + 60)

#define TASKPANE_WIDTH theme_scale(210)  /* Windows XP's */

HWND taskpane_create(explorer_info *info);
void taskpane_update(explorer_info *info);
void taskpane_set_watermark(explorer_info *info);   /* XP's picture, music or video watermark in the view */

HMENU browser_create_menu(void);
void browser_create_bars(explorer_info *info, const WCHAR *address_label);
void browser_layout(explorer_info *info, int width, int height);
void browser_command(explorer_info *info, UINT id);
void browser_update_ui(explorer_info *info);
void browser_queue_update(explorer_info *info);
void browser_check_focus(explorer_info *info);         /* when no control has the keyboard, the files get it */
void browser_focus_files(explorer_info *info);
void browser_search(explorer_info *info, BOOL show);   /* the Search button: Search Companion on or off */
void browser_exit_search(explorer_info *info);         /* back to the folder */
void browser_navigation_state(explorer_info *info, BOOL navigating);
void browser_apply_folder_view(explorer_info *info);
UINT browser_folder_view_mode(explorer_info *info, const ITEMIDLIST *pidl);
void apply_view_mode(explorer_info *info, UINT mode);
void browser_view_command_done(explorer_info *info);
BOOL view_folder_path(explorer_info *info, WCHAR *path);   /* the shown folder's path; a folder shortcut's target */   /* the view remembered for the folder, else XP's default */
BOOL is_network_connections(const ITEMIDLIST *pidl);       /* the folder of netshell.dll */
BOOL browser_selection_verb(explorer_info *info, const WCHAR *verb);   /* the selection's menu has it, and not gray */
#define NETWORK_CONNECTIONS_PATH L"::{7007ACC7-3202-11D1-AAD2-00805FC1270E}"
BOOL is_control_panel(const ITEMIDLIST *pidl);
void browser_page_changed(explorer_info *info);          /* another page of the categories: title, address, task pane */
void browser_view_choice_changed(explorer_info *info);   /* classic view or categories */

int shell32_image(int id);                               /* one of shell32's icons in the system image list */

/* control_categories.c: the Control Panel by category */
void categories_update(explorer_info *info, BOOL navigated);
HWND categories_window(explorer_info *info);
void categories_refresh(HWND page);
void categories_destroy(explorer_info *info);
BOOL categories_visible(explorer_info *info);
BOOL categories_layout(explorer_info *info, const RECT *rect);
BOOL categories_take_focus(explorer_info *info);
const WCHAR *categories_title(explorer_info *info);
BOOL categories_go(explorer_info *info, int step);
BOOL categories_up(explorer_info *info);
int categories_state(explorer_info *info);
int categories_pane_links(explorer_info *info, BOOL see_also, const struct cp_link **links, int size);
const WCHAR *categories_link_text(const struct cp_link *link, BOOL *gray);
void categories_open_link(explorer_info *info, const struct cp_link *link);
void browser_init_menu_popup(explorer_info *info, HMENU menu);
LRESULT browser_toolbar_notify(explorer_info *info, NMHDR *nm);

#endif /* __WINE_EXPLORER_BROWSER_H */
