/*
 * WineExplorer Desktop Environment - Desktop View Surface Implementation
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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

#define COBJMACROS
#include <windows.h>
#include <wexwayland.h>
#include <ntuser.h>
#include <shlobj.h>
#include <shldisp.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <commoncontrols.h>

#include "wine/debug.h"
#include "resource.h"
#include "restrictions.h"
#include "wextheme.h"
#include <wincodec.h>
#include "desktop_pictures.h"
#include "desktop_drag.h"
#include "desktop_view.h"
#include "shell_dpi.h"
#include "linux_windows.h"
#include "path_job.h"
#include "shellfolders.h"
#include "startmenu_view.h"
#include "toolbars.h"
#include "wexsafemode.h"
#include "wexsearch.h"
#include "wexwlan.h"
#include "wexres.h"

#include "module.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define DESKTOP_VIEW_CLASS L"SHELLDLL_DefView"
#define WM_RECYCLE_BIN_CHANGED (WM_APP + 61)
#define WM_DESKTOP_CHANGED     (WM_APP + 62)   /* the files, the special icons or their size: read them again */
#define IDT_DESKTOP_FOLDERS 1
#define IDT_DESKTOP_WALLPAPER 2
#define IDT_DESKTOP_ACTIONS 3
#define IDT_DESKTOP_CHANGED 4
#define IDT_DESKTOP_PICTURES 5
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef USER_DEFAULT_SCREEN_DPI
#define USER_DEFAULT_SCREEN_DPI 96
#endif

#define IDM_ARRANGE_NAME      101
#define IDM_ARRANGE_SIZE      102
#define IDM_ARRANGE_TYPE      103
#define IDM_ARRANGE_MODIFIED  104
#define IDM_ARRANGE_AUTO      105
#define IDM_ALIGN_TO_GRID     106
#define IDM_SHOW_ICONS        107
#define IDM_LINE_UP           108
#define IDM_REFRESH           109
#define IDM_PASTE             110
#define IDM_PASTE_SHORTCUT    111
#define IDM_NEW_FOLDER        112
#define IDM_NEW_SHORTCUT      113
#define IDM_NEW_TEXT          114
#define IDM_PROPERTIES        115
#define IDM_UNDO              116

static DESKTOP_VIEW g_desktop_view;

static void read_wallpaper(void);
static void refresh_items(DWORD budget);
static WCHAR type_prefix[MAX_PATH];
static DWORD type_tick;

static const WCHAR desktop_advanced_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
static const WCHAR desktop_bag_key[] = L"Software\\Microsoft\\Windows\\Shell\\Bags\\1\\Desktop";
static const WCHAR desktop_pos_key[] = L"Software\\WineExplorer\\Desktop\\ItemPositions";

enum { ARRANGE_NAME = 0, ARRANGE_SIZE, ARRANGE_TYPE, ARRANGE_MODIFIED };

typedef struct _SORT_ENTRY
{
    DESKTOP_ITEM *item;
    int rank;
    int orig;
} SORT_ENTRY;

static int g_sort_mode;

static int namespace_rank(int csidl)
{
    switch (csidl)
    {
    case CSIDL_PERSONAL:  return 0;
    case CSIDL_DRIVES:    return 1;
    case CSIDL_NETWORK:   return 2;
    case CSIDL_BITBUCKET: return 3;
    case CSIDL_INTERNET:  return 4;
    default:              return 5;
    }
}

static int compare_sort_entries(const void *pa, const void *pb)
{
    const SORT_ENTRY *a = pa;
    const SORT_ENTRY *b = pb;
    int cmp = 0;

    if (a->rank != b->rank) return a->rank - b->rank;
    if (a->rank >= 10)
    {
        switch (g_sort_mode)
        {
        case ARRANGE_SIZE:
            if (a->item->size != b->item->size) return a->item->size < b->item->size ? -1 : 1;
            break;
        case ARRANGE_TYPE:
            cmp = lstrcmpiW(a->item->type_name, b->item->type_name);
            break;
        case ARRANGE_MODIFIED:
            cmp = CompareFileTime(&a->item->modified, &b->item->modified);
            break;
        case ARRANGE_NAME:
        default:
            break;
        }
    }
    if (!cmp) cmp = StrCmpLogicalW(a->item->display_name, b->item->display_name);
    if (!cmp) cmp = a->orig - b->orig;
    return cmp;
}

static void desktop_load_settings(void)
{
    DWORD val, size;

    size = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER, desktop_advanced_key, L"HideIcons",
                     RRF_RT_REG_DWORD, NULL, &val, &size) == ERROR_SUCCESS)
        g_desktop_view.show_desktop_icons = (val == 0);

    size = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER, desktop_bag_key, L"FFlags",
                     RRF_RT_REG_DWORD, NULL, &val, &size) == ERROR_SUCCESS)
    {
        g_desktop_view.auto_arrange = (val & FWF_AUTOARRANGE) != 0;
        g_desktop_view.align_to_grid = (val & FWF_SNAPTOGRID) != 0;
    }
}

static void desktop_save_settings(void)
{
    DWORD hide = g_desktop_view.show_desktop_icons ? 0 : 1;
    DWORD fflags = 0, size = sizeof(fflags);
    HKEY key;

    RegSetKeyValueW(HKEY_CURRENT_USER, desktop_advanced_key, L"HideIcons",
                    REG_DWORD, &hide, sizeof(hide));

    /* Preserve any other FFlags bits written by shell32. */
    RegGetValueW(HKEY_CURRENT_USER, desktop_bag_key, L"FFlags",
                 RRF_RT_REG_DWORD, NULL, &fflags, &size);
    fflags &= ~(FWF_AUTOARRANGE | FWF_SNAPTOGRID);
    if (g_desktop_view.auto_arrange) fflags |= FWF_AUTOARRANGE;
    if (g_desktop_view.align_to_grid) fflags |= FWF_SNAPTOGRID;

    if (!RegCreateKeyExW(HKEY_CURRENT_USER, desktop_bag_key, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL))
    {
        RegSetValueExW(key, L"FFlags", 0, REG_DWORD, (BYTE *)&fflags, sizeof(fflags));
        RegCloseKey(key);
    }
}

static void item_pos_value_name(const DESKTOP_ITEM *item, WCHAR *out, int len)
{
    lstrcpynW(out, item->target_path, len);
    if (item->type != DESKTOP_ITEM_NAMESPACE) CharLowerW(out);
}

/* the stored names are in small letters, also those outside ASCII, which wcsicmp takes for different ones */
static BOOL same_name(const WCHAR *a, const WCHAR *b)
{
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

static const WCHAR grid_value[] = L"Grid";   /* the cell the places are counted in; no item has such a name */

static BOOL load_point(const WCHAR *name, POINT *pt)
{
    WCHAR data[64];
    DWORD size = sizeof(data);
    int x, y;

    if (RegGetValueW(HKEY_CURRENT_USER, desktop_pos_key, name,
                     RRF_RT_REG_SZ, NULL, data, &size) != ERROR_SUCCESS)
        return FALSE;
    if (swscanf(data, L"%d,%d", &x, &y) != 2) return FALSE;
    pt->x = x;
    pt->y = y;
    return TRUE;
}

static void store_point(HKEY key, const WCHAR *name, int x, int y)
{
    WCHAR data[64];

    swprintf(data, ARRAY_SIZE(data), L"%d,%d", x, y);
    RegSetValueExW(key, name, 0, REG_SZ, (BYTE *)data, (lstrlenW(data) + 1) * sizeof(WCHAR));
}

/* the grid the stored places are counted in: another one when the scale or the size of the icons has changed since */
static void get_stored_grid(POINT *grid)
{
    if (load_point(grid_value, grid) && grid->x > 0 && grid->y > 0) return;
    grid->x = g_desktop_view.grid_cx;
    grid->y = g_desktop_view.grid_cy;
}

static void get_place_monitor(POINT pos, MONITORINFO *info);

/* a stored place in the measure of today's grid, and the corner of the monitor it is counted from */
static BOOL load_place(const WCHAR *name, const POINT *grid, POINT *pt, POINT *base)
{
    MONITORINFO info;

    if (!load_point(name, pt)) return FALSE;
    base->x = base->y = 0;
    if (g_desktop_view.host_monitors)
    {
        get_place_monitor(*pt, &info);
        base->x = info.rcMonitor.left;
        base->y = info.rcMonitor.top;
    }
    if (grid->x != g_desktop_view.grid_cx) pt->x = base->x + MulDiv(pt->x - base->x, g_desktop_view.grid_cx, grid->x);
    if (grid->y != g_desktop_view.grid_cy) pt->y = base->y + MulDiv(pt->y - base->y, g_desktop_view.grid_cy, grid->y);
    return TRUE;
}

static BOOL files_are_known(const WCHAR *name);

/* The stored places that are not written now. Files that are gone lose theirs, or the key would grow for ever, but only when their
 * folder has been read: one that has not answered yet, or is not there, still has its files. A special folder can be shown again.
 * What stays is counted in the new grid, as the others. */
static void tidy_stored_places(HKEY key, const POINT *grid)
{
    BOOL scaled = grid->x != g_desktop_view.grid_cx || grid->y != g_desktop_view.grid_cy;
    WCHAR name[MAX_PATH];
    LSTATUS err;
    DWORD len, i = 0;
    int j;

    for (;;)
    {
        len = ARRAY_SIZE(name);
        err = RegEnumValueW(key, i, name, &len, NULL, NULL, NULL, NULL);
        if (err && err != ERROR_MORE_DATA) break;
        if (!err && wcscmp(name, grid_value))
        {
            BOOL gone;
            POINT pt, base;

            for (j = 0; j < g_desktop_view.item_count; j++)
                if (same_name(name, g_desktop_view.items[j]->target_path)) break;
            gone = j == g_desktop_view.item_count;
            if (gone && name[0] != '{' && files_are_known(name))
            {
                if (!RegDeleteValueW(key, name)) continue;
            }
            else if (scaled && (gone || g_desktop_view.items[j]->displaced) && load_place(name, grid, &pt, &base))
                store_point(key, name, pt.x, pt.y);
        }
        i++;
    }
}

static void save_positions(void)
{
    POINT grid;
    HKEY key;
    int i;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, desktop_pos_key, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL))
        return;
    get_stored_grid(&grid);
    tidy_stored_places(key, &grid);
    store_point(key, grid_value, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        const DESKTOP_ITEM *item = g_desktop_view.items[i];
        WCHAR name[MAX_PATH];

        if (!item->target_path[0] || item->displaced) continue;
        item_pos_value_name(item, name, ARRAY_SIZE(name));
        store_point(key, name, item->pos.x, item->pos.y);
    }
    RegCloseKey(key);
}

/* The part of the screen that the view covers: the primary monitor, or all of them on a desktop with the monitors of the
 * host. Items and mouse points are kept in screen coordinates; only the client area starts at the view's origin. */
static void get_view_rect(RECT *rect, int width, int height)
{
    if (g_desktop_view.host_monitors)
    {
        rect->left = GetSystemMetrics(SM_XVIRTUALSCREEN);
        rect->top = GetSystemMetrics(SM_YVIRTUALSCREEN);
        width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    }
    else rect->left = rect->top = 0;
    rect->right = rect->left + width;
    rect->bottom = rect->top + height;
}

static POINT view_point(LPARAM lparam)
{
    POINT pt = { (short)LOWORD(lparam) + g_desktop_view.origin.x, (short)HIWORD(lparam) + g_desktop_view.origin.y };
    return pt;
}

static void invalidate_screen_rect(const RECT *rect)
{
    RECT rc = *rect;
    OffsetRect(&rc, -g_desktop_view.origin.x, -g_desktop_view.origin.y);
    InvalidateRect(g_desktop_view.hwnd, &rc, FALSE);
}

/* the monitor of a place, by the middle of its cell */
static void get_place_monitor(POINT pos, MONITORINFO *info)
{
    POINT pt = { pos.x + g_desktop_view.grid_cx / 2, pos.y + g_desktop_view.grid_cy / 2 };

    info->cbSize = sizeof(*info);
    if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), info)) return;
    SetRect(&info->rcMonitor, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    info->rcWork = info->rcMonitor;
}

static void get_item_monitor(const DESKTOP_ITEM *item, MONITORINFO *info)
{
    get_place_monitor(item->pos, info);
}

static void update_item_bounds(DESKTOP_ITEM *item, int grid_cx, int grid_cy)
{
    item->bounds.left = item->pos.x;
    item->bounds.top = item->pos.y;
    item->bounds.right = item->pos.x + grid_cx;
    item->bounds.bottom = item->pos.y + grid_cy;
}

/* the desktop follows its own monitor where windows can have different scales (waylanddpi), else the system */
static UINT view_dpi(void)
{
    return g_desktop_view.dpi ? g_desktop_view.dpi : shell_dpi();
}

static int view_scale(int pixels)
{
    return wexres_scale(pixels, view_dpi());
}

/* the size of the icons before scaling: 32, or 48 with "Use large icons" (Display Properties) */
static int shell_icon_size(void)
{
    WCHAR value[16];
    DWORD size = sizeof(value);
    int ret;

    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop\\WindowMetrics", L"Shell Icon Size",
                     RRF_RT_REG_SZ, NULL, value, &size)) return 32;
    ret = _wtoi(value);
    return ret >= 16 && ret <= 256 ? ret : 32;
}

static void measure_grid(void)
{
    UINT dpi = view_dpi();
    int size = shell_icon_size();

    g_desktop_view.icon_size = MulDiv(size, dpi, USER_DEFAULT_SCREEN_DPI);
    /* XP measured: icon spacing 75 plus padding; larger icons need larger cells */
    g_desktop_view.grid_cx = g_desktop_view.grid_cy = MulDiv(81 + max(0, size - 32), dpi, USER_DEFAULT_SCREEN_DPI);
}

/* the scale or the size of the icons has changed: the icons keep their cells */
static void rescale_grid(void)
{
    int i, old_cx = max(1, g_desktop_view.grid_cx), old_cy = max(1, g_desktop_view.grid_cy);

    measure_grid();
    for (i = 0; !g_desktop_view.auto_arrange && i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];
        item->pos.x = item->base.x + (g_desktop_view.align_to_grid ? item->grid_x * g_desktop_view.grid_cx
                                      : MulDiv(item->pos.x - item->base.x, g_desktop_view.grid_cx, old_cx));
        item->pos.y = item->base.y + (g_desktop_view.align_to_grid ? item->grid_y * g_desktop_view.grid_cy
                                      : MulDiv(item->pos.y - item->base.y, g_desktop_view.grid_cy, old_cy));
        update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
    }
    /* the places are in the new measure, so a refresh keeps them */
    g_desktop_view.placed_cx = g_desktop_view.grid_cx;
    g_desktop_view.placed_cy = g_desktop_view.grid_cy;
}

static DESKTOP_ITEM *add_desktop_item(DESKTOP_ITEM_TYPE type, const WCHAR *display_name,
                                      const WCHAR *target_path, HICON icon, int gx, int gy)
{
    DESKTOP_ITEM *item;

    if (g_desktop_view.item_count >= g_desktop_view.item_capacity)
    {
        int new_cap = g_desktop_view.item_capacity ? g_desktop_view.item_capacity * 2 : 32;
        DESKTOP_ITEM **new_items = realloc(g_desktop_view.items, new_cap * sizeof(DESKTOP_ITEM*));
        if (!new_items) goto failed;
        g_desktop_view.items = new_items;
        g_desktop_view.item_capacity = new_cap;
    }

    item = calloc(1, sizeof(DESKTOP_ITEM));
    if (!item) goto failed;

    item->type = type;
    item->csidl = -1;
    lstrcpynW(item->display_name, display_name, MAX_PATH);
    if (target_path) lstrcpynW(item->target_path, target_path, MAX_PATH);
    item->icon = icon;
    item->grid_x = gx;
    item->grid_y = gy;
    item->pos.x = gx * g_desktop_view.grid_cx;
    item->pos.y = gy * g_desktop_view.grid_cy;
    update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);

    g_desktop_view.items[g_desktop_view.item_count++] = item;
    return item;

failed:
    if (icon) DestroyIcon(icon);
    return NULL;
}

static void free_items(DESKTOP_ITEM **items, int count)
{
    int i;

    for (i = 0; i < count; i++)
    {
        desktop_picture_release(items[i]->picture);
        if (items[i]->icon) DestroyIcon(items[i]->icon);
        free(items[i]);
    }
    free(items);
}

static void free_all_items(void)
{
    free_items(g_desktop_view.items, g_desktop_view.item_count);
    g_desktop_view.items = NULL;
    g_desktop_view.item_count = 0;
    g_desktop_view.item_capacity = 0;
}

static int rows_per_column(void)
{
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    return max(1, (work.bottom - work.top) / g_desktop_view.grid_cy);
}

static void next_cell(int *row, int *col)
{
    if (++*row >= rows_per_column())
    {
        *row = 0;
        ++*col;
    }
}

struct desktop_entry
{
    DESKTOP_ITEM_TYPE type;
    WCHAR name[MAX_PATH], path[MAX_PATH];
    WCHAR type_name[80];
    ULONGLONG size;
    FILETIME modified;
    const struct desktop_kind *kind;
};

/* the picture of a folder, or of the files with an extension */
struct desktop_kind
{
    struct desktop_kind *next;
    BOOL folder;
    HICON icon;
    WCHAR extension[MAX_PATH];
};

struct desktop_listing
{
    WCHAR path[MAX_PATH];
    struct desktop_entry *entries;
    size_t count;
    struct desktop_kind *kinds;
    int icon_size;
    BOOL asked;     /* for the files' own pictures, when it was shown first */
    BOOL show_hidden, show_super_hidden, complete;
    BOOL users;     /* the user's own folder, which can be on a share */
    BOOL missing;   /* complete, but the folder is not there, or there is nothing at all in the user's own, as in the place of a
                     * share that is not mounted: its files may come back */
};

static struct desktop_folder
{
    WCHAR path[MAX_PATH];
    struct path_job *job;
    struct desktop_listing *pending, *visible;
    BOOL reload;
} desktop_folders[2];

static void free_listing(void *arg)
{
    struct desktop_listing *list = arg;
    struct desktop_kind *kind;

    if (!list) return;
    while ((kind = list->kinds))
    {
        list->kinds = kind->next;
        if (kind->icon) DestroyIcon(kind->icon);
        free(kind);
    }
    free(list->entries);
    free(list);
}

static const struct desktop_kind *get_desktop_kind(struct desktop_listing *list, const WCHAR *name, DWORD attributes)
{
    BOOL folder = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const WCHAR *extension = folder ? L"" : PathFindExtensionW(name);
    struct desktop_kind *kind;

    for (kind = list->kinds; kind; kind = kind->next)
        if (kind->folder == folder && CompareStringOrdinal(kind->extension, -1, extension, -1, TRUE) == CSTR_EQUAL) return kind;
    if (!(kind = calloc(1, sizeof(*kind)))) return NULL;
    kind->folder = folder;
    lstrcpynW(kind->extension, extension, ARRAY_SIZE(kind->extension));
    kind->icon = desktop_kind_picture(name, attributes, list->icon_size);
    kind->next = list->kinds;
    return list->kinds = kind;
}

static HANDLE watch_again;   /* for watch_desktop: a folder was not found */

/* Only the folder itself is read here: the picture of a shortcut is in its target, which may not answer (desktop_pictures.c). */
static void read_desktop_directory(void *arg)
{
    struct desktop_listing *list = arg;
    WIN32_FIND_DATAW fd;
    HANDLE hFind;
    WCHAR search_path[MAX_PATH];
    size_t capacity = 0;

    if (swprintf(search_path, MAX_PATH, L"%s\\*", list->path) < 0) return;
    hFind = FindFirstFileW(search_path, &fd);
    if (hFind == INVALID_HANDLE_VALUE)
    {
        DWORD error = GetLastError();
        list->complete = list->missing = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        if (list->missing && watch_again) SetEvent(watch_again);
        return;
    }

    list->missing = list->users;
    do
    {
        WCHAR full_path[MAX_PATH];
        struct desktop_entry *entry;
        SHFILEINFOW sfi;
        BOOL is_hidden = (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
        BOOL is_super_hidden = is_hidden && (fd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) != 0;

        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        list->missing = FALSE;
        if (!wcscmp(fd.cFileName, L"desktop.ini")) continue;
        if (is_super_hidden && !list->show_super_hidden)
            continue;
        if (is_hidden && !list->show_hidden)
            continue;

        if (swprintf(full_path, MAX_PATH, L"%s\\%s", list->path, fd.cFileName) < 0) continue;
        if (list->count == capacity)
        {
            size_t new_capacity = capacity ? capacity * 2 : 32;
            struct desktop_entry *entries = realloc(list->entries, new_capacity * sizeof(*entries));
            if (!entries) goto out;
            list->entries = entries;
            capacity = new_capacity;
        }
        entry = &list->entries[list->count++];

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            entry->type = DESKTOP_ITEM_FOLDER;
        else if (PathMatchSpecW(fd.cFileName, L"*.lnk"))
            entry->type = DESKTOP_ITEM_SHORTCUT;
        else
            entry->type = DESKTOP_ITEM_FILE;

        ZeroMemory(&sfi, sizeof(sfi));
        SHGetFileInfoW(full_path, fd.dwFileAttributes, &sfi, sizeof(sfi), SHGFI_DISPLAYNAME | SHGFI_TYPENAME);

        lstrcpynW(entry->path, full_path, MAX_PATH);
        lstrcpynW(entry->name, sfi.szDisplayName[0] ? sfi.szDisplayName : fd.cFileName, MAX_PATH);
        lstrcpynW(entry->type_name, sfi.szTypeName, ARRAY_SIZE(entry->type_name));
        entry->size = entry->type == DESKTOP_ITEM_FOLDER ? 0 : ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        entry->modified = fd.ftLastWriteTime;
        entry->kind = get_desktop_kind(list, fd.cFileName, fd.dwFileAttributes);
    } while (FindNextFileW(hFind, &fd));

    list->complete = GetLastError() == ERROR_NO_MORE_FILES;
out:
    FindClose(hFind);
}

static void start_listing(struct desktop_folder *folder)
{
    struct desktop_listing *list;
    SHELLSTATE ss = {0};

    if (folder->job || !folder->reload || !folder->path[0]) return;
    if (!(list = calloc(1, sizeof(*list)))) return;
    lstrcpynW(list->path, folder->path, MAX_PATH);
    list->icon_size = g_desktop_view.icon_size;
    list->users = folder == &desktop_folders[0];
    SHGetSetSettings(&ss, SSF_SHOWALLOBJECTS | SSF_SHOWSUPERHIDDEN, FALSE);
    list->show_hidden = ss.fShowAllObjects != 0;
    list->show_super_hidden = list->show_hidden && ss.fShowSuperHidden && !shell_restricted(L"DontShowSuperHidden");
    folder->job = path_job_start(list->path, list, read_desktop_directory, free_listing);
    if (!folder->job)
    {
        free_listing(list);
        return;
    }
    folder->pending = list;
    folder->reload = FALSE;
}

static BOOL collect_listing(struct desktop_folder *folder, DWORD timeout)
{
    struct desktop_listing *list = folder->pending;

    if (!path_job_wait(folder->job, timeout)) return FALSE;
    folder->pending = NULL;
    if (!folder->reload && list->complete)
    {
        free_listing(folder->visible);
        folder->visible = list;
        /* Transfer the result before releasing the job's final reference. */
        path_job_take_context(folder->job);
        path_job_release(folder->job);
        folder->job = NULL;
        return TRUE;
    }
    path_job_release(folder->job);
    folder->job = NULL;
    return FALSE;
}

/* Has the folder of this file been read, so that a file which is not listed is gone? Not when it has not answered yet, and not when it
 * is not there, as on a share that is not mounted (see missing). A file of another folder (the desktop was somewhere else) is gone when
 * both have answered. */
static BOOL files_are_known(const WCHAR *name)
{
    BOOL all = TRUE;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(desktop_folders); ++i)
    {
        const struct desktop_folder *folder = &desktop_folders[i];
        int len = lstrlenW(folder->path);

        if (!len) continue;
        if (folder->path[len - 1] == '\\') --len;
        if (lstrlenW(name) > len && name[len] == '\\' && !wcschr(name + len + 1, '\\') &&
            CompareStringOrdinal(name, len, folder->path, len, TRUE) == CSTR_EQUAL)
            return folder->visible && !folder->visible->missing;
        if (!folder->visible) all = FALSE;
    }
    return all;
}

static int g_rb_full = -1;
static ULONG recycle_bin_notify;
static struct path_job *recycle_job;
static int *recycle_result;
static BOOL recycle_reload;
static ULONG desktop_notify;
static BOOL refresh_pending;

/* The Recycle Bin icon shows whether it holds anything */
static void query_recycle_bin(void *arg)
{
    SHQUERYRBINFO info = { sizeof(info) };
    if (SUCCEEDED(SHQueryRecycleBinW(NULL, &info))) *(int *)arg = info.i64NumItems > 0;
}

static void update_recycle_bin_icon(BOOL full)
{
    int i;

    if (full == g_rb_full) return;
    g_rb_full = full;
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];
        if (item->csidl == CSIDL_BITBUCKET)
        {
            HICON icon = shellfolder_icon(CSIDL_BITBUCKET, full ? L"full" : L"empty", g_desktop_view.icon_size);
            if (icon) { if (item->icon) DestroyIcon(item->icon); item->icon = icon; }
        }
    }
    if (g_desktop_view.hwnd) InvalidateRect(g_desktop_view.hwnd, NULL, FALSE);
}

static void start_recycle_query(void)
{
    int *result;

    if (!recycle_reload || recycle_job || !(result = malloc(sizeof(*result)))) return;
    *result = -1;
    if (!(recycle_job = path_job_start(L"<desktop recycle bin>", result, query_recycle_bin, free)))
    {
        free(result);
        return;
    }
    recycle_result = result;
    recycle_reload = FALSE;
}

static void desktop_load_click_settings(void)
{
    SHELLSTATE ss;
    DWORD val = 3, size = sizeof(val);

    memset(&ss, 0, sizeof(ss));
    SHGetSetSettings(&ss, SSF_DOUBLECLICKINWEBVIEW, FALSE);
    g_desktop_view.single_click = !ss.fDoubleClickInWebView;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer",
                 L"IconUnderline", RRF_RT_REG_DWORD, NULL, &val, &size);
    g_desktop_view.underline_mode = (val == 2) ? 2 : 0;
}

static void keep_items_visible(void);

static BOOL same_item(const DESKTOP_ITEM *a, const DESKTOP_ITEM *b)
{
    return a->csidl == b->csidl && (a->csidl != -1 || !wcsicmp(a->target_path, b->target_path));
}

/* the work area of the monitor an item is on */
static void get_item_work(const DESKTOP_ITEM *item, RECT *work)
{
    MONITORINFO info;

    if (!g_desktop_view.host_monitors) SystemParametersInfoW(SPI_GETWORKAREA, 0, work, 0);
    else
    {
        get_item_monitor(item, &info);
        *work = info.rcWork;
    }
}

/* the place is on a monitor that is there, and the first line of the label above the taskbar */
static BOOL position_is_visible(const DESKTOP_ITEM *item)
{
    POINT middle = { item->pos.x + g_desktop_view.grid_cx / 2, item->pos.y + g_desktop_view.grid_cy / 2 };
    MONITORINFO info;
    RECT work;

    get_item_work(item, &work);
    if (item->pos.y + g_desktop_view.icon_size + g_desktop_view.grid_cy / 4 > work.bottom) return FALSE;
    if (!g_desktop_view.host_monitors)
        return middle.x >= 0 && middle.y >= 0 && item->pos.x < GetSystemMetrics(SM_CXSCREEN);
    get_item_monitor(item, &info);
    return PtInRect(&info.rcMonitor, middle);
}

/* the nearest place on one axis where the whole cell is on the screen, a cell of the grid with "Align to Grid" */
static int get_whole_coordinate(int pos, int base, int cell, int low, int high)
{
    if (pos >= low && pos + cell <= high) return pos;
    if (!g_desktop_view.align_to_grid) return max(low, min(pos, high - cell));
    low = (low - base + cell - 1) / cell;
    high = (high - base) / cell - 1;
    return base + max(low, min((pos - base) / cell, high)) * cell;
}

/* The place next to the item's where nothing of its cell, which has the name in it, is outside the monitor or under the taskbar.
 * FALSE: it is there already. */
static BOOL get_whole_place(const DESKTOP_ITEM *item, POINT *pos)
{
    RECT work;

    get_item_work(item, &work);
    if (!g_desktop_view.host_monitors)   /* the taskbar may not have followed a change of the screen yet */
    {
        work.right = min(work.right, GetSystemMetrics(SM_CXSCREEN));
        work.bottom = min(work.bottom, GetSystemMetrics(SM_CYSCREEN));
    }
    pos->x = get_whole_coordinate(item->pos.x, item->base.x, g_desktop_view.grid_cx, work.left, work.right);
    pos->y = get_whole_coordinate(item->pos.y, item->base.y, g_desktop_view.grid_cy, work.top, work.bottom);
    return pos->x != item->pos.x || pos->y != item->pos.y;
}

static void set_item_pos(DESKTOP_ITEM *item, POINT pos)
{
    item->pos = pos;
    item->grid_x = (pos.x - item->base.x) / max(1, g_desktop_view.grid_cx);
    item->grid_y = (pos.y - item->base.y) / max(1, g_desktop_view.grid_cy);
    update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
}

static BOOL cell_is_free(const DESKTOP_ITEM *item, const RECT *cell)
{
    RECT common;
    int i;

    for (i = 0; i < g_desktop_view.item_count; i++)
        if (g_desktop_view.items[i] != item && IntersectRect(&common, cell, &g_desktop_view.items[i]->bounds)) return FALSE;
    return TRUE;
}

static void move_item_to_free_cell(DESKTOP_ITEM *item);

/* The screen, the scale or the work area has changed, or an icon was stored partly outside: it goes to the next place where it is whole,
 * or to a free cell when somebody else is there. The stored place stays. */
static void keep_item_whole(DESKTOP_ITEM *item)
{
    POINT pos;

    if (!get_whole_place(item, &pos)) return;
    item->displaced = TRUE;
    set_item_pos(item, pos);
    if (!cell_is_free(item, &item->bounds)) move_item_to_free_cell(item);
}

/* Icons that had to leave their place go back when it is on the screen again, as after a larger scale for a while. */
static void restore_displaced_items(void)
{
    POINT grid;
    BOOL again;
    int i;

    if (g_desktop_view.auto_arrange) return;
    get_stored_grid(&grid);
    do
    {
        again = FALSE;
        for (i = 0; i < g_desktop_view.item_count; i++)
        {
            DESKTOP_ITEM *item = g_desktop_view.items[i], there = *item;
            WCHAR name[MAX_PATH];
            POINT pos;

            if (!item->displaced) continue;
            item_pos_value_name(item, name, ARRAY_SIZE(name));
            if (!name[0] || !load_place(name, &grid, &pos, &there.base)) continue;
            set_item_pos(&there, pos);
            if (!position_is_visible(&there) || get_whole_place(&there, &pos) || !cell_is_free(item, &there.bounds)) continue;
            item->base = there.base;
            set_item_pos(item, there.pos);
            item->displaced = FALSE;
            again = TRUE;
        }
    } while (again);

    /* those that the user has never placed: the first free cell, which is where they were */
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        WCHAR name[MAX_PATH];
        POINT pos;

        if (!g_desktop_view.items[i]->displaced) continue;
        item_pos_value_name(g_desktop_view.items[i], name, ARRAY_SIZE(name));
        if (!name[0] || !load_point(name, &pos)) move_item_to_free_cell(g_desktop_view.items[i]);
    }
}

/* The stored places of files that are not listed because their folder has not answered or is not there: nobody else may get them
 * meanwhile. */
static RECT *get_reserved_places(const POINT *grid, int *count)
{
    RECT *places = NULL, *new_places;
    WCHAR name[MAX_PATH];
    LSTATUS err;
    DWORD len, i;
    HKEY key;
    int j;

    *count = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, desktop_pos_key, 0, KEY_READ, &key)) return NULL;
    for (i = 0;; i++)
    {
        POINT pt, base;

        len = ARRAY_SIZE(name);
        err = RegEnumValueW(key, i, name, &len, NULL, NULL, NULL, NULL);
        if (err == ERROR_MORE_DATA) continue;
        if (err) break;
        if (name[0] == '{' || !wcscmp(name, grid_value) || files_are_known(name)) continue;
        for (j = 0; j < g_desktop_view.item_count; j++)
            if (same_name(name, g_desktop_view.items[j]->target_path)) break;
        if (j < g_desktop_view.item_count || !load_place(name, grid, &pt, &base)) continue;
        if (!(new_places = realloc(places, (*count + 1) * sizeof(*places)))) break;
        places = new_places;
        SetRect(&places[(*count)++], pt.x, pt.y, pt.x + g_desktop_view.grid_cx, pt.y + g_desktop_view.grid_cy);
    }
    RegCloseKey(key);
    return places;
}

/* Place items without saved positions into the first free cells. */
static void place_remaining_items(BOOL *placed, const RECT *reserved, int reserved_count)
{
    int i, j, k, row = 0, col = 0;

    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];

        if (placed[i]) continue;
        for (;; next_cell(&row, &col))
        {
            RECT cell, overlap;

            SetRect(&cell, col * g_desktop_view.grid_cx, row * g_desktop_view.grid_cy,
                    (col + 1) * g_desktop_view.grid_cx, (row + 1) * g_desktop_view.grid_cy);
            for (j = 0; j < g_desktop_view.item_count; j++)
                if (placed[j] && IntersectRect(&overlap, &cell, &g_desktop_view.items[j]->bounds)) break;
            for (k = 0; k < reserved_count; k++) if (IntersectRect(&overlap, &cell, &reserved[k])) break;
            if (j == g_desktop_view.item_count && k == reserved_count) break;
        }
        item->grid_x = col;
        item->grid_y = row;
        item->pos.x = col * g_desktop_view.grid_cx;
        item->pos.y = row * g_desktop_view.grid_cy;
        update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
        placed[i] = TRUE;
    }
}

typedef struct _POS_ORDER
{
    DESKTOP_ITEM *item;
    BOOL has_pos;
    int col;
    int row;
    int orig;
} POS_ORDER;

static int compare_pos_order(const void *pa, const void *pb)
{
    const POS_ORDER *a = pa;
    const POS_ORDER *b = pb;

    if (a->has_pos != b->has_pos) return a->has_pos ? -1 : 1;
    if (a->has_pos)
    {
        if (a->col != b->col) return a->col - b->col;
        if (a->row != b->row) return a->row - b->row;
    }
    return a->orig - b->orig;
}

struct item_place
{
    const DESKTOP_ITEM *old;   /* the same item before this refresh */
    int order;                 /* the place among the items before, new ones after them */
    BOOL stored;
    POINT place, base;         /* the stored one */
};

static void keep_place(DESKTOP_ITEM *item, const DESKTOP_ITEM *old)
{
    item->pos = old->pos;
    item->base = old->base;
    item->grid_x = old->grid_x;
    item->grid_y = old->grid_y;
    update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
}

/* FALSE when the place cannot be seen. The monitor can come back, so it stays stored until the user moves the icon. */
static BOOL use_stored_place(DESKTOP_ITEM *item, const struct item_place *place)
{
    POINT pos = item->pos, base = item->base;

    item->pos = place->place;
    item->base = place->base;
    if (position_is_visible(item))
    {
        item->grid_x = (item->pos.x - item->base.x) / max(1, g_desktop_view.grid_cx);
        item->grid_y = (item->pos.y - item->base.y) / max(1, g_desktop_view.grid_cy);
        update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
        return TRUE;
    }
    item->pos = pos;
    item->base = base;
    item->displaced = TRUE;
    return FALSE;
}

/* With Auto Arrange: in the order of before, new icons at the end. While icons with a stored place come in, the stored order counts. */
static void place_in_order(const struct item_place *places, BOOL by_place)
{
    POS_ORDER *order = calloc(g_desktop_view.item_count, sizeof(*order));
    int i;

    if (order)
    {
        for (i = 0; i < g_desktop_view.item_count; i++)
        {
            order[i].item = g_desktop_view.items[i];
            order[i].orig = places[i].order;
            if (!by_place || !places[i].stored) continue;
            order[i].has_pos = TRUE;
            order[i].col = places[i].place.x / max(1, g_desktop_view.grid_cx);
            order[i].row = places[i].place.y / max(1, g_desktop_view.grid_cy);
        }
        qsort(order, g_desktop_view.item_count, sizeof(*order), compare_pos_order);
        for (i = 0; i < g_desktop_view.item_count; i++) g_desktop_view.items[i] = order[i].item;
        free(order);
    }
    desktop_view_auto_arrange();
}

/* is one of the placed icons there? shown: only those that were shown before */
static BOOL place_is_taken(const RECT *bounds, const struct item_place *places, const BOOL *placed, BOOL shown)
{
    RECT common;
    int i;

    for (i = 0; i < g_desktop_view.item_count; i++)
        if (placed[i] && (!shown || places[i].old) && IntersectRect(&common, bounds, &g_desktop_view.items[i]->bounds)) return TRUE;
    return FALSE;
}

/* Files that were dropped on an empty place. Their icons come later, with the next look at the folder, perhaps with another name
 * ("Copy of a.txt", "Shortcut to a"), and go where the mouse was. */
static struct
{
    WCHAR (*names)[MAX_PATH];   /* without extensions */
    POINT *places;              /* where the mouse wants them, still beside the cells */
    int count;
    ULONGLONG until;
} expected;

static void forget_expected_files(void)
{
    free(expected.names);
    free(expected.places);
    memset(&expected, 0, sizeof(expected));
}

void desktop_view_expect_files(IDataObject *data, POINT pt)
{
    FORMATETC format = { CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM medium;
    int i, count;

    forget_expected_files();
    if (FAILED(IDataObject_GetData(data, &format, &medium))) return;
    count = DragQueryFileW(medium.hGlobal, ~0u, NULL, 0);
    if (count > 0)
    {
        expected.names = calloc(count, sizeof(*expected.names));
        expected.places = calloc(count, sizeof(*expected.places));
    }
    if (!expected.names || !expected.places)
    {
        ReleaseStgMedium(&medium);
        forget_expected_files();
        return;
    }
    for (i = 0; i < count; i++)
    {
        SHFILEINFOW info;

        DragQueryFileW(medium.hGlobal, i, expected.names[i], MAX_PATH);
        if (PathIsRootW(expected.names[i]) && SHGetFileInfoW(expected.names[i], 0, &info, sizeof(info), SHGFI_DISPLAYNAME))
        {
            /* a drive: only a shortcut is made of it, "Shortcut to Local Disk (E)" */
            WCHAR *to = expected.names[i];
            const WCHAR *from;

            for (from = info.szDisplayName; *from; from++) if (!wcschr(L"\\/:*?\"<>|", *from)) *to++ = *from;
            *to = 0;
        }
        else
        {
            PathStripPathW(expected.names[i]);
            PathRemoveExtensionW(expected.names[i]);
        }
        /* one below the other, when the program does not say more */
        expected.places[i].x = pt.x - g_desktop_view.grid_cx / 2;
        expected.places[i].y = pt.y - g_desktop_view.icon_size / 2 + i * g_desktop_view.grid_cy;
    }
    ReleaseStgMedium(&medium);

    /* the pattern they had in the folder's window, from the mouse, in pixels at the system's icon spacing */
    format.cfFormat = RegisterClipboardFormatW(CFSTR_SHELLIDLISTOFFSETW);
    if (SUCCEEDED(IDataObject_GetData(data, &format, &medium)))
    {
        const POINT *offsets = GlobalLock(medium.hGlobal);

        for (i = 0; offsets && i < count && (i + 2) * sizeof(*offsets) <= GlobalSize(medium.hGlobal); i++)
        {
            expected.places[i].x = pt.x + MulDiv(offsets[i + 1].x, g_desktop_view.grid_cx, max(1, GetSystemMetrics(SM_CXICONSPACING)));
            expected.places[i].y = pt.y + MulDiv(offsets[i + 1].y, g_desktop_view.grid_cy, max(1, GetSystemMetrics(SM_CYICONSPACING)));
        }
        if (offsets) GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
    }
    expected.count = count;
    expected.until = GetTickCount64() + 10 * 60 * 1000;   /* a large copy takes its time */
}

/* into the nearest cell, or when that is taken into the next free one below it and then in the next columns */
static BOOL place_expected_item(DESKTOP_ITEM *item, POINT pos, const struct item_place *places, const BOOL *placed)
{
    int k, col, row, first_col, first_row, cols, rows;
    POINT base = { 0 };
    MONITORINFO info;
    RECT work, cell;

    if (g_desktop_view.host_monitors)
    {
        get_place_monitor(pos, &info);
        work = info.rcWork;
        base.x = info.rcMonitor.left;
        base.y = info.rcMonitor.top;
    }
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    pos.x = max(base.x, min(pos.x, work.right - g_desktop_view.grid_cx));
    pos.y = max(base.y, min(pos.y, work.bottom - g_desktop_view.grid_cy));
    cols = max(1, (work.right - base.x) / g_desktop_view.grid_cx);
    rows = max(1, (work.bottom - base.y) / g_desktop_view.grid_cy);
    first_col = min(cols - 1, (pos.x - base.x + g_desktop_view.grid_cx / 2) / g_desktop_view.grid_cx);
    first_row = min(rows - 1, (pos.y - base.y + g_desktop_view.grid_cy / 2) / g_desktop_view.grid_cy);

    for (k = g_desktop_view.align_to_grid ? 0 : -1; k < cols * rows; k++)
    {
        if (k >= 0)
        {
            col = (first_col + (first_row + k) / rows) % cols;
            row = (first_row + k) % rows;
            pos.x = base.x + col * g_desktop_view.grid_cx;
            pos.y = base.y + row * g_desktop_view.grid_cy;
        }
        SetRect(&cell, pos.x, pos.y, pos.x + g_desktop_view.grid_cx, pos.y + g_desktop_view.grid_cy);
        if (place_is_taken(&cell, places, placed, FALSE)) continue;
        item->pos = pos;
        item->base = base;
        item->grid_x = (pos.x - base.x) / g_desktop_view.grid_cx;
        item->grid_y = (pos.y - base.y) / g_desktop_view.grid_cy;
        update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
        return TRUE;
    }
    return FALSE;
}

/* The file itself, or what was made of it: "Copy of NAME", "Copy (2) of NAME", "Shortcut to NAME" */
static BOOL is_expected(const WCHAR *path, const WCHAR *name)
{
    WCHAR file[MAX_PATH];
    int len, expected_len = lstrlenW(name);

    if (!expected_len) return FALSE;
    lstrcpynW(file, PathFindFileNameW(path), ARRAY_SIZE(file));
    PathRemoveExtensionW(file);
    len = lstrlenW(file);
    if (len < expected_len || lstrcmpiW(file + len - expected_len, name)) return FALSE;
    return len == expected_len || file[len - expected_len - 1] == ' ';
}

static BOOL place_expected_items(const struct item_place *places, BOOL *placed, int old_count)
{
    BOOL found = FALSE;
    int i, j, left = 0;

    if (!expected.count) return FALSE;
    if (GetTickCount64() > expected.until)
    {
        forget_expected_files();
        return FALSE;
    }
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];

        if (placed[i] || places[i].order < old_count || item->type == DESKTOP_ITEM_NAMESPACE) continue;
        for (j = 0; j < expected.count; j++)
            if (is_expected(item->target_path, expected.names[j])) break;
        if (j == expected.count) continue;
        expected.names[j][0] = 0;
        if (place_expected_item(item, expected.places[j], places, placed)) placed[i] = found = TRUE;
    }
    for (j = 0; j < expected.count; j++) if (expected.names[j][0]) left++;
    if (!left) forget_expected_files();
    return found;
}

/* Icons are where the user has put them, and still selected: those shown before stay where they are, others go to their stored
 * place, whenever their folder has been read, and new ones to the first free cells. An icon that was only given its cell makes room
 * for one whose stored place that is. */
static BOOL place_items(DESKTOP_ITEM **old, int old_count)
{
    BOOL same_grid = g_desktop_view.placed_cx == g_desktop_view.grid_cx && g_desktop_view.placed_cy == g_desktop_view.grid_cy;
    int i, j, count = g_desktop_view.item_count, reserved_count;
    struct item_place *places;
    BOOL *placed, new_stored = FALSE, dropped = FALSE;
    RECT *reserved;
    POINT grid;

    if (count <= 0) return FALSE;
    places = calloc(count, sizeof(*places));
    placed = calloc(count, sizeof(*placed));
    if (!places || !placed) goto done;

    get_stored_grid(&grid);
    for (i = 0; i < count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];
        WCHAR name[MAX_PATH];

        for (j = 0; j < old_count && !same_item(item, old[j]); j++) {}
        places[i].order = j < old_count ? j : old_count + i;
        if (j < old_count)
        {
            item->selected = old[j]->selected;
            item->focused = old[j]->focused;
            if (same_grid) places[i].old = old[j];
        }
        item_pos_value_name(item, name, ARRAY_SIZE(name));
        places[i].stored = name[0] && load_place(name, &grid, &places[i].place, &places[i].base);
        if (places[i].stored && !places[i].old) new_stored = TRUE;
    }

    if (g_desktop_view.auto_arrange)
    {
        place_in_order(places, new_stored);
        goto done;
    }

    /* the icons that were shown at their own place */
    for (i = 0; i < count; i++)
    {
        const DESKTOP_ITEM *before = places[i].old;

        if (!before) continue;
        g_desktop_view.items[i]->displaced = before->displaced || !position_is_visible(before);
        if (!places[i].stored || g_desktop_view.items[i]->displaced) continue;
        keep_place(g_desktop_view.items[i], before);
        placed[i] = TRUE;
    }
    /* those that have just been dropped here, whatever place a file of that name had before */
    dropped = place_expected_items(places, placed, old_count);
    /* those that come with a stored place */
    for (i = 0; i < count; i++)
    {
        if (placed[i] || places[i].old || !places[i].stored) continue;
        SetRect(&g_desktop_view.items[i]->bounds, places[i].place.x, places[i].place.y,
                places[i].place.x + g_desktop_view.grid_cx, places[i].place.y + g_desktop_view.grid_cy);
        if (!place_is_taken(&g_desktop_view.items[i]->bounds, places, placed, TRUE))
            placed[i] = use_stored_place(g_desktop_view.items[i], &places[i]);
    }
    /* those that were given a cell, or are elsewhere for now */
    for (i = 0; i < count; i++)
    {
        const DESKTOP_ITEM *before = places[i].old;

        if (placed[i] || !before || !position_is_visible(before) || place_is_taken(&before->bounds, places, placed, FALSE)) continue;
        keep_place(g_desktop_view.items[i], before);
        placed[i] = TRUE;
    }
    reserved = get_reserved_places(&grid, &reserved_count);
    place_remaining_items(placed, reserved, reserved_count);
    free(reserved);
    for (i = 0; i < count; i++) keep_item_whole(g_desktop_view.items[i]);

done:
    free(places);
    free(placed);
    return dropped;
}

/* The picture an item had stays until the new one has come, when the file is as it was. A picture that is still waited for is not asked
 * for again, or a target that does not answer would be asked at each refresh. */
static void ask_for_picture(DESKTOP_ITEM *item, const struct desktop_entry *entry, const struct desktop_listing *list,
                            DESKTOP_ITEM **old_items, int old_count)
{
    BOOL known = FALSE;
    int i;

    for (i = 0; i < old_count && !same_item(item, old_items[i]); i++) {}
    if (i < old_count && old_items[i]->type == item->type && old_items[i]->size == item->size &&
        (item->type == DESKTOP_ITEM_FOLDER || !CompareFileTime(&old_items[i]->modified, &item->modified)))
    {
        item->icon = old_items[i]->icon;
        item->picture = old_items[i]->picture;
        old_items[i]->icon = NULL;
        old_items[i]->picture = NULL;
        known = list->asked;
    }
    if (!item->icon && entry->kind && entry->kind->icon) item->icon = CopyIcon(entry->kind->icon);
    if (known) return;
    if (item->picture && desktop_picture_size(item->picture) != list->icon_size)
    {
        desktop_picture_release(item->picture);
        item->picture = NULL;
    }
    if (!item->picture) item->picture = desktop_picture_ask(item->target_path, item->type == DESKTOP_ITEM_SHORTCUT, list->icon_size);
}

/* The pictures that have come: only their own cells are drawn again, and the items stay, so that nothing the user does ends. TRUE while
 * others are waited for. */
static BOOL collect_pictures(BOOL *fresh)
{
    BOOL pending = FALSE;
    int i;

    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];
        HICON icon;

        if (!item->picture) continue;
        if (!desktop_picture_take(item->picture, &icon))
        {
            pending = TRUE;
            continue;
        }
        desktop_picture_release(item->picture);
        item->picture = NULL;
        *fresh = TRUE;
        if (!icon) continue;
        if (item->icon) DestroyIcon(item->icon);
        item->icon = icon;
        TRACE("Own picture of Desktop item %s\n", debugstr_w(item->target_path));
        invalidate_screen_rect(&item->bounds);
    }
    return pending;
}

/* until: how long this may wait, so that the first drawing has the pictures that come at once; when none comes for a while they are
 * those that hang */
static void check_desktop_pictures(ULONGLONG until, BOOL fresh)
{
    static ULONGLONG since;
    ULONGLONG last = GetTickCount64();

    for (;;)
    {
        BOOL arrived = FALSE, pending;
        ULONGLONG now;

        desktop_pictures_start();
        pending = collect_pictures(&arrived);
        now = GetTickCount64();
        if (arrived)
        {
            fresh = TRUE;
            last = now;
        }
        if (!pending)
        {
            since = 0;
            KillTimer(g_desktop_view.hwnd, IDT_DESKTOP_PICTURES);
            return;
        }
        if (now >= until || now - last >= 200) break;
        Sleep(5);
    }
    if (!SetTimer(g_desktop_view.hwnd, IDT_DESKTOP_PICTURES, path_job_poll_delay(&since, fresh), NULL))
        WARN("Could not schedule the desktop's pictures\n");
}

static void show_desktop_listings(void)
{
    DESKTOP_ITEM **old_items;
    int row = 0, col = 0, old_count, i;
    BOOL dropped;

    g_desktop_view.hover_index = -1;
    /* the items are made anew: a press or a drag of one of them ends here */
    if (g_desktop_view.drag_active || g_desktop_view.marquee_active)
    {
        g_desktop_view.drag_active = g_desktop_view.marquee_active = FALSE;
        SetRectEmpty(&g_desktop_view.marquee_rect);
        if (GetCapture() == g_desktop_view.hwnd) ReleaseCapture();
    }
    g_desktop_view.dragged_index = -1;
    old_items = g_desktop_view.items;
    old_count = g_desktop_view.item_count;
    g_desktop_view.items = NULL;
    g_desktop_view.item_count = g_desktop_view.item_capacity = 0;

    /* 1. The special folders shown on the desktop ("Desktop Items"), named and drawn by the namespace */
    {
        int csidls[8], n = shellfolder_desktop_items(csidls, ARRAY_SIZE(csidls)), i;
        WCHAR name[MAX_PATH];

        for (i = 0; i < n; i++)
        {
            DESKTOP_ITEM *item;
            if (!shellfolder_name(csidls[i], name, ARRAY_SIZE(name))) continue;
            if (csidls[i] == CSIDL_NETWORK && shell_restricted(L"NoNetHood")) continue;   /* Group Policy */
            item = add_desktop_item(DESKTOP_ITEM_NAMESPACE, name, shellfolder_clsid(csidls[i]),
                                    shellfolder_icon(csidls[i], csidls[i] == CSIDL_BITBUCKET ?
                                                     (g_rb_full > 0 ? L"full" : L"empty") : NULL,
                                                     g_desktop_view.icon_size), col, row);
            if (!item) continue;
            item->csidl = csidls[i];
            next_cell(&row, &col);
        }
    }

    for (i = 0; i < ARRAY_SIZE(desktop_folders); ++i)
    {
        struct desktop_listing *list = desktop_folders[i].visible;
        size_t j;
        if (!list) continue;
        for (j = 0; j < list->count; ++j)
        {
            const struct desktop_entry *entry = &list->entries[j];
            DESKTOP_ITEM *item = add_desktop_item(entry->type, entry->name, entry->path, NULL, col, row);
            if (!item) continue;
            item->size = entry->size;
            item->modified = entry->modified;
            lstrcpyW(item->type_name, entry->type_name);
            ask_for_picture(item, entry, list, old_items, old_count);
            TRACE("Published Desktop item %s\n", debugstr_w(entry->path));
            next_cell(&row, &col);
        }
        list->asked = TRUE;
    }

    dropped = place_items(old_items, old_count);
    g_desktop_view.placed_cx = g_desktop_view.grid_cx;
    g_desktop_view.placed_cy = g_desktop_view.grid_cy;
    free_items(old_items, old_count);
    if (dropped) save_positions();
    InvalidateRect(g_desktop_view.hwnd, NULL, TRUE);
}

static void check_desktop_listings(DWORD budget, BOOL redraw)
{
    static ULONGLONG since;
    ULONGLONG until = GetTickCount64() + budget;
    BOOL pending = FALSE, fresh = budget || redraw;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(desktop_folders); ++i)
    {
        struct desktop_folder *folder = &desktop_folders[i];
        ULONGLONG now = GetTickCount64();
        if (collect_listing(folder, now < until ? (DWORD)(until - now) : 0)) redraw = TRUE;
        start_listing(folder);
        pending |= !!folder->job || folder->reload;
    }
    if (path_job_wait(recycle_job, 0))
    {
        if (!recycle_reload && *recycle_result >= 0) update_recycle_bin_icon(*recycle_result);
        path_job_release(recycle_job);
        recycle_job = NULL;
        recycle_result = NULL;
    }
    start_recycle_query();
    pending |= !!recycle_job || recycle_reload;
    if (pending)
    {
        if (!SetTimer(g_desktop_view.hwnd, IDT_DESKTOP_FOLDERS, path_job_poll_delay(&since, fresh), NULL))
            WARN("Could not schedule desktop listing completion\n");
    }
    else
    {
        since = 0;
        KillTimer(g_desktop_view.hwnd, IDT_DESKTOP_FOLDERS);
    }
    if (!redraw) return;
    show_desktop_listings();
    check_desktop_pictures(until, TRUE);
}

static void clear_desktop_folder(struct desktop_folder *folder)
{
    path_job_release(folder->job);
    free_listing(folder->visible);
    memset(folder, 0, sizeof(*folder));
}

/* budget: how long this may wait for the files (milliseconds); what comes later is shown when it is there */
static void refresh_items(DWORD budget)
{
    static const int csidls[] = {CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_DESKTOPDIRECTORY};
    unsigned int i;

    desktop_load_click_settings();
    desktop_load_settings();
    if (g_desktop_view.icon_size != view_scale(shell_icon_size()))
    {
        rescale_grid();
        keep_items_visible();
        save_positions();
    }
    for (i = 0; i < ARRAY_SIZE(desktop_folders); ++i)
    {
        struct desktop_folder *folder = &desktop_folders[i];
        WCHAR path[MAX_PATH];
        if (FAILED(SHGetFolderPathW(NULL, csidls[i] | CSIDL_FLAG_DONT_VERIFY, NULL, 0, path)) ||
            (i && !wcsicmp(path, desktop_folders[0].path))) path[0] = 0;
        if (wcsicmp(path, folder->path))
        {
            clear_desktop_folder(folder);
            lstrcpynW(folder->path, path, MAX_PATH);
        }
        folder->reload = !!path[0];
        start_listing(folder);
    }
    /* Wine serializes directory reads within a process. Do not query trash
     * on the UI thread while a desktop listing might hold that lock. */
    recycle_reload = TRUE;
    start_recycle_query();
    check_desktop_listings(budget, TRUE);
}

static void refresh_desktop(DWORD listing_budget)
{
    /* A plain Wine desktop does not have a shell view. */
    if (!g_desktop_view.hwnd || !g_desktop_view.grid_cy) return;
    refresh_items(listing_budget);
    read_wallpaper();
}

void desktop_view_refresh(void)
{
    refresh_desktop(50);
}

/* The folders whose changes the desktop shows: the user's, the one for all users, and the files of the Recycle Bin in the home
 * folder (as shell32's recyclebin.c finds it). The bins of other disks are asked only at a refresh. */
static BOOL watched_folder(DWORD index, WCHAR path[MAX_PATH])
{
    const WCHAR *data = _wgetenv(L"WINE_HOST_XDG_DATA_HOME"), *home = _wgetenv(L"WINEHOMEDIR");
    WCHAR *p;

    if (index < 2)
        return SHGetFolderPathW(NULL, (index ? CSIDL_COMMON_DESKTOPDIRECTORY : CSIDL_DESKTOPDIRECTORY) | CSIDL_FLAG_DONT_VERIFY,
                                NULL, SHGFP_TYPE_CURRENT, path) == S_OK;
    if (data && data[0] == '/')
    {
        if (swprintf(path, MAX_PATH, L"\\\\?\\unix%s/Trash/files", data) < 0) return FALSE;
    }
    else
    {
        if (!home || swprintf(path, MAX_PATH, L"%s/.local/share/Trash/files", home) < 0) return FALSE;
        path[1] = '\\';   /* from \??\ to \\?\ */
    }
    for (p = path; *p; p++) if (*p == '/') *p = '\\';
    return TRUE;
}

/* What the desktop shows can be changed by any program: the files by all of them, the special icons by Display
 * Properties, whose SHChangeNotify does not leave its own process in Wine. The thread ends with the window. To open
 * a folder for its notifications can take for ever on a drive that does not answer, so that is done here as well.
 * A folder that is not there, or goes away, is tried again every few seconds. */
static DWORD CALLBACK watch_desktop(void *arg)
{
    static const WCHAR *const paths[] =
    {
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons",
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\CLSID",
    };
    struct { HANDLE handle; WCHAR path[MAX_PATH]; } folders[3] = {{0}};
    HANDLE handles[ARRAY_SIZE(paths) + 1 + ARRAY_SIZE(folders)];
    HKEY keys[ARRAY_SIZE(paths)];
    HWND hwnd = arg;
    DWORD i, count, key_count = 0;
    BOOL changed = TRUE;   /* also what changed since the first listing was read, and before this could see it */

    for (i = 0; i < ARRAY_SIZE(paths); i++)
    {
        if (RegCreateKeyExW(HKEY_CURRENT_USER, paths[i], 0, NULL, 0, KEY_NOTIFY, NULL, &keys[key_count], NULL)) continue;
        handles[key_count] = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (handles[key_count] && !RegNotifyChangeKeyValue(keys[key_count], TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET,
                                                           handles[key_count], TRUE)) key_count++;
        else
        {
            if (handles[key_count]) CloseHandle(handles[key_count]);
            RegCloseKey(keys[key_count]);
        }
    }
    for (;;)
    {
        BOOL missing = FALSE;

        for (i = 0; i < ARRAY_SIZE(folders); i++)
        {
            if (folders[i].handle) continue;
            if (!watched_folder(i, folders[i].path)) continue;
            folders[i].handle = FindFirstChangeNotificationW(folders[i].path, FALSE,
                                                             FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME);
            if (folders[i].handle != INVALID_HANDLE_VALUE) changed = TRUE;
            else
            {
                folders[i].handle = NULL;
                missing = TRUE;
            }
        }
        if (changed) PostMessageW(hwnd, WM_DESKTOP_CHANGED, 0, 0);
        changed = FALSE;

        count = key_count;
        if (watch_again) handles[count++] = watch_again;
        for (i = 0; i < ARRAY_SIZE(folders); i++) if (folders[i].handle) handles[count++] = folders[i].handle;
        if (!count) break;
        i = WaitForMultipleObjects(count, handles, FALSE, missing ? 5000 : INFINITE);
        if (!IsWindow(hwnd)) break;
        if (i == WAIT_TIMEOUT) continue;
        if (i >= count) break;
        changed = handles[i] != watch_again;
        Sleep(300);   /* a burst of changes is taken once */
        if (i < key_count)
        {
            if (!RegNotifyChangeKeyValue(keys[i], TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, handles[i], TRUE)) continue;
            /* gone: the others go on */
            CloseHandle(handles[i]);
            RegCloseKey(keys[i]);
            key_count--;
            handles[i] = handles[key_count];
            keys[i] = keys[key_count];
            continue;
        }
        for (count = 0; count < ARRAY_SIZE(folders); count++)
        {
            if (!folders[count].handle) continue;
            if (GetFileAttributesW(folders[count].path) != INVALID_FILE_ATTRIBUTES &&
                (folders[count].handle != handles[i] || FindNextChangeNotification(handles[i]))) continue;
            FindCloseChangeNotification(folders[count].handle);
            folders[count].handle = NULL;
        }
    }
    while (key_count--)
    {
        CloseHandle(handles[key_count]);
        RegCloseKey(keys[key_count]);
    }
    for (i = 0; i < ARRAY_SIZE(folders); i++) if (folders[i].handle) FindCloseChangeNotification(folders[i].handle);
    return 0;
}

void desktop_view_auto_arrange(void)
{
    RECT work;
    int i, row = 0, col = 0;
    int max_rows = rows_per_column();

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];
        item->grid_x = col;
        item->grid_y = row;
        item->base.x = work.left;
        item->base.y = work.top;
        item->displaced = FALSE;
        item->pos.x = work.left + col * g_desktop_view.grid_cx;
        item->pos.y = work.top + row * g_desktop_view.grid_cy;
        update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);

        row++;
        if (row >= max_rows)
        {
            row = 0;
            col++;
        }
    }

    if (g_desktop_view.hwnd)
        InvalidateRect(g_desktop_view.hwnd, NULL, TRUE);
}

/* With Auto Arrange an icon that is dropped somewhere gets the number of that cell, and the others move up */
static void insert_dropped_item(int index)
{
    DESKTOP_ITEM **items = g_desktop_view.items, *item = items[index];
    int rows = rows_per_column(), row, col, target;
    RECT work;

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    col = max(0, (item->pos.x + g_desktop_view.grid_cx / 2 - work.left) / g_desktop_view.grid_cx);
    row = max(0, min(rows - 1, (item->pos.y + g_desktop_view.grid_cy / 2 - work.top) / g_desktop_view.grid_cy));
    target = min(col * rows + row, g_desktop_view.item_count - 1);
    if (target < index) memmove(items + target + 1, items + target, (index - target) * sizeof(*items));
    else memmove(items + index, items + index + 1, (target - index) * sizeof(*items));
    items[target] = item;
    g_desktop_view.hover_index = -1;
    desktop_view_auto_arrange();
}

static void arrange_items(int mode)
{
    SORT_ENTRY *entries;
    int i, n;

    /* sizes, dates and types come with the files, read by the listing's thread: as of now when the drive answers */
    refresh_items(250);
    if ((n = g_desktop_view.item_count) <= 0) return;
    entries = calloc(n, sizeof(*entries));
    if (!entries) return;

    for (i = 0; i < n; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];

        entries[i].item = item;
        entries[i].orig = i;
        if (item->type == DESKTOP_ITEM_NAMESPACE)
            entries[i].rank = namespace_rank(item->csidl);
        else if (item->type == DESKTOP_ITEM_FOLDER)
            entries[i].rank = 10;
        else
            entries[i].rank = 20;
    }

    g_sort_mode = mode;
    qsort(entries, n, sizeof(*entries), compare_sort_entries);
    for (i = 0; i < n; i++)
        g_desktop_view.items[i] = entries[i].item;
    free(entries);

    desktop_view_auto_arrange();
    save_positions();
}

void desktop_view_align_to_grid(void)
{
    int i;
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];
        MONITORINFO info;
        RECT work, common;
        int gx, gy, j;

        get_item_work(item, &work);
        if (g_desktop_view.host_monitors)
        {
            get_item_monitor(item, &info);
            item->base.x = info.rcMonitor.left;
            item->base.y = info.rcMonitor.top;
        }
        gx = max(0, (item->pos.x - item->base.x + g_desktop_view.grid_cx / 2) / g_desktop_view.grid_cx);
        gy = max(0, (item->pos.y - item->base.y + g_desktop_view.grid_cy / 2) / g_desktop_view.grid_cy);
        /* the last cell that is whole on the monitor; when that is taken, one above it */
        gx = min(gx, max(0, (work.right - item->base.x) / g_desktop_view.grid_cx - 1));
        if (gy > max(0, (work.bottom - item->base.y) / g_desktop_view.grid_cy - 1))
        {
            for (gy = max(0, (work.bottom - item->base.y) / g_desktop_view.grid_cy - 1); gy > 0; gy--)
            {
                RECT cell = { item->base.x + gx * g_desktop_view.grid_cx, item->base.y + gy * g_desktop_view.grid_cy };
                cell.right = cell.left + g_desktop_view.grid_cx;
                cell.bottom = cell.top + g_desktop_view.grid_cy;
                for (j = 0; j < g_desktop_view.item_count; j++)
                    if (j != i && IntersectRect(&common, &cell, &g_desktop_view.items[j]->bounds)) break;
                if (j == g_desktop_view.item_count) break;
            }
        }
        item->grid_x = gx;
        item->grid_y = gy;
        item->pos.x = item->base.x + gx * g_desktop_view.grid_cx;
        item->pos.y = item->base.y + gy * g_desktop_view.grid_cy;
        update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
    }

    if (g_desktop_view.hwnd)
        InvalidateRect(g_desktop_view.hwnd, NULL, TRUE);
}

/* The selected icons are dragged by one of them */
static void begin_item_drag(int index, POINT pt, BOOL right)
{
    int i;

    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];
        item->dragged = item->selected;
        item->drag_from = item->pos;
    }
    g_desktop_view.drag_active = TRUE;
    g_desktop_view.drag_right = right;
    g_desktop_view.drag_moved = FALSE;
    g_desktop_view.dragged_index = index;
    g_desktop_view.drag_start = pt;
}

static void end_item_drag(void)
{
    int i;

    for (i = 0; i < g_desktop_view.item_count; i++) g_desktop_view.items[i]->dragged = FALSE;
    g_desktop_view.drag_active = FALSE;
}

static void place_dragged_items(int dx, int dy)
{
    BOOL changed = FALSE;
    int i;

    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];

        if (!item->dragged || (item->pos.x == item->drag_from.x + dx && item->pos.y == item->drag_from.y + dy)) continue;
        item->pos.x = item->drag_from.x + dx;
        item->pos.y = item->drag_from.y + dy;
        update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
        changed = TRUE;
    }
    if (changed) InvalidateRect(g_desktop_view.hwnd, NULL, FALSE);
}

/* A special folder cannot be dropped on a window that lies over the desktop: as with a file, the pointer says so. */
static BOOL over_desktop(void)
{
    POINT pt;
    HWND under;

    GetCursorPos(&pt);
    under = WindowFromPoint(pt);
    return !under || under == g_desktop_view.hwnd || IsChild(under, g_desktop_view.hwnd) || IsChild(g_desktop_view.hwnd, under);
}

void desktop_view_move_dragged(POINT pt)
{
    place_dragged_items(pt.x - g_desktop_view.drag_start.x, pt.y - g_desktop_view.drag_start.y);
}

void desktop_view_return_dragged(void)
{
    place_dragged_items(0, 0);
}

void desktop_view_put_dragged(void)
{
    DESKTOP_ITEM **dragged = calloc(g_desktop_view.item_count + 1, sizeof(*dragged));
    int i, j, count = 0;

    if (!dragged) return;
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        if (!g_desktop_view.items[i]->dragged) continue;
        dragged[count++] = g_desktop_view.items[i];
        g_desktop_view.items[i]->displaced = g_desktop_view.items[i]->dragged = FALSE;
    }
    if (g_desktop_view.auto_arrange)
    {
        /* each by where it was dropped: arranging moves those that come later, too */
        POINT *pos = calloc(count + 1, sizeof(*pos));

        for (i = 0; pos && i < count; i++) pos[i] = dragged[i]->pos;
        for (i = 0; pos && i < count; i++)
        {
            for (j = 0; g_desktop_view.items[j] != dragged[i]; j++) {}
            dragged[i]->pos = pos[i];
            insert_dropped_item(j);
        }
        free(pos);
    }
    else if (g_desktop_view.align_to_grid) desktop_view_align_to_grid();
    else for (i = 0; i < count; i++)
    {
        POINT pos;
        if (get_whole_place(dragged[i], &pos)) set_item_pos(dragged[i], pos);
    }
    free(dragged);
    if (count) save_positions();
    InvalidateRect(g_desktop_view.hwnd, NULL, FALSE);
}

/* Files can be dropped in other windows as well. The special folders stay on the desktop, and so do files that are dragged together
 * with one. Returns FALSE when the icons are only moved about. */
static BOOL drag_selected_files(HWND hwnd)
{
    WCHAR (*paths)[MAX_PATH], folder[MAX_PATH], parent[MAX_PATH];
    int i, count = 0;
    BOOL ret = FALSE;
    POINT *offsets;

    paths = calloc(g_desktop_view.item_count, sizeof(*paths));
    offsets = calloc(g_desktop_view.item_count + 1, sizeof(*offsets));
    if (!paths || !offsets)
    {
        free(paths);
        free(offsets);
        return FALSE;
    }
    offsets[0] = g_desktop_view.drag_start;
    lstrcpynW(folder, g_desktop_view.items[g_desktop_view.dragged_index]->target_path, ARRAY_SIZE(folder));
    PathRemoveFileSpecW(folder);
    for (i = 0; i < g_desktop_view.item_count; i++)
        if (g_desktop_view.items[i]->dragged && g_desktop_view.items[i]->type == DESKTOP_ITEM_NAMESPACE) break;
    if (i == g_desktop_view.item_count)
    {
        for (i = 0; i < g_desktop_view.item_count; i++)
        {
            DESKTOP_ITEM *item = g_desktop_view.items[i];

            if (!item->dragged) continue;
            lstrcpynW(parent, item->target_path, ARRAY_SIZE(parent));
            PathRemoveFileSpecW(parent);
            /* a drag has the files of one folder: not those of all users with the user's own */
            if (!same_name(parent, folder))
            {
                item->dragged = FALSE;
                continue;
            }
            lstrcpyW(paths[count++], item->target_path);
            offsets[count].x = MulDiv(item->pos.x - g_desktop_view.drag_start.x, GetSystemMetrics(SM_CXICONSPACING), g_desktop_view.grid_cx);
            offsets[count].y = MulDiv(item->pos.y - g_desktop_view.drag_start.y, GetSystemMetrics(SM_CYICONSPACING), g_desktop_view.grid_cy);
        }
        ret = desktop_drag_files(hwnd, paths, offsets, count);
    }
    free(paths);
    free(offsets);
    return ret;
}

void desktop_view_mark_drop_item(const WCHAR *path)
{
    BOOL changed = FALSE;
    int i;

    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        BOOL here = path && !wcscmp(g_desktop_view.items[i]->target_path, path);
        if (here == g_desktop_view.items[i]->drop_here) continue;
        g_desktop_view.items[i]->drop_here = here;
        changed = TRUE;
    }
    if (changed) InvalidateRect(g_desktop_view.hwnd, NULL, FALSE);
}

/* The monitor of an item is gone or has become smaller: the item goes to the first free cell of the primary monitor. */
static void move_item_to_free_cell(DESKTOP_ITEM *item)
{
    int i, cell, rows = rows_per_column();

    item->displaced = TRUE;
    item->base.x = item->base.y = 0;
    for (cell = 0; cell <= g_desktop_view.item_count; cell++)
    {
        item->grid_x = cell / rows;
        item->grid_y = cell % rows;
        item->pos.x = item->grid_x * g_desktop_view.grid_cx;
        item->pos.y = item->grid_y * g_desktop_view.grid_cy;
        update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
        for (i = 0; i < g_desktop_view.item_count; i++)
        {
            RECT common;
            if (g_desktop_view.items[i] != item && IntersectRect(&common, &item->bounds, &g_desktop_view.items[i]->bounds)) break;
        }
        if (i == g_desktop_view.item_count) return;
    }
}

/* the taskbar has set another work area, which comes after the change of the screen */
static void keep_items_visible(void)
{
    int i;

    if (g_desktop_view.auto_arrange)
    {
        desktop_view_auto_arrange();
        return;
    }
    restore_displaced_items();
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        if (!position_is_visible(g_desktop_view.items[i])) move_item_to_free_cell(g_desktop_view.items[i]);
        else keep_item_whole(g_desktop_view.items[i]);
    }
    if (g_desktop_view.hwnd) InvalidateRect(g_desktop_view.hwnd, NULL, TRUE);
}

void desktop_view_on_display_change(int width, int height)
{
    int i;
    RECT rc, view;

    if (!width || !height)
    {
        width = GetSystemMetrics(SM_CXSCREEN);
        height = GetSystemMetrics(SM_CYSCREEN);
    }

    if (g_desktop_view.hwnd)
    {
        GetClientRect(g_desktop_view.hwnd, &rc);
        get_view_rect(&view, width, height);
        if (rc.right != view.right - view.left || rc.bottom != view.bottom - view.top ||
            g_desktop_view.origin.x != view.left || g_desktop_view.origin.y != view.top)
        {
            g_desktop_view.origin.x = view.left;
            g_desktop_view.origin.y = view.top;
            SetWindowPos(g_desktop_view.hwnd, NULL, view.left, view.top, view.right - view.left, view.bottom - view.top,
                         (g_desktop_view.host_monitors ? 0 : SWP_NOMOVE) | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    if (g_desktop_view.auto_arrange)
    {
        desktop_view_auto_arrange();
    }
    else
    {
        restore_displaced_items();
        for (i = 0; i < g_desktop_view.item_count; i++)
        {
            DESKTOP_ITEM *item = g_desktop_view.items[i];
            if (g_desktop_view.host_monitors && !position_is_visible(item)) move_item_to_free_cell(item);
            else keep_item_whole(item);
        }
        if (g_desktop_view.hwnd)
            InvalidateRect(g_desktop_view.hwnd, NULL, TRUE);
    }
}

/* Decode any picture format (JPEG, PNG, GIF ...) with the imaging component. For a job: it reads the file. */
HBITMAP desktop_view_load_picture(const WCHAR *path)
{
    static const GUID clsid_factory = { 0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a } };
    static const GUID iid_factory = { 0xec5ec8a9, 0xc395, 0x4314, { 0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70 } };
    static const GUID format_bgra = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f } };
    IWICImagingFactory *factory = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    HBITMAP bitmap = NULL;
    UINT w, h;

    if (FAILED(CoCreateInstance(&clsid_factory, NULL, CLSCTX_INPROC_SERVER, &iid_factory, (void **)&factory))) return NULL;
    if (SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(factory, path, NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame)) &&
        SUCCEEDED(IWICImagingFactory_CreateFormatConverter(factory, &converter)) &&
        SUCCEEDED(IWICFormatConverter_Initialize(converter, (IWICBitmapSource *)frame, &format_bgra, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(IWICFormatConverter_GetSize(converter, &w, &h)))
    {
        BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), (LONG)w, -(LONG)h, 1, 32, BI_RGB } };
        void *bits = NULL;
        HDC dc = GetDC(NULL);
        bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
        ReleaseDC(NULL, dc);
        if (bitmap && FAILED(IWICFormatConverter_CopyPixels(converter, NULL, w * 4, w * 4 * h, bits)))
        {
            DeleteObject(bitmap);
            bitmap = NULL;
        }
    }
    if (converter) IWICFormatConverter_Release(converter);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    IWICImagingFactory_Release(factory);
    return bitmap;
}

struct wallpaper_result
{
    WCHAR path[MAX_PATH];
    HBITMAP bitmap;
    BITMAP dimensions;
};

static struct
{
    WCHAR path[MAX_PATH];
    struct path_job *job;
    struct wallpaper_result *result;
    int style;
    BOOL reload;
    BOOL changed;   /* the setting: to be read again */
} wallpaper_request;

static void free_wallpaper_result(void *arg)
{
    struct wallpaper_result *result = arg;
    if (result->bitmap) DeleteObject(result->bitmap);
    free(result);
}

static void load_wallpaper(void *arg)
{
    struct wallpaper_result *result = arg;

    if (!PathFileExistsW(result->path)) return;
    result->bitmap = LoadImageW(NULL, result->path, IMAGE_BITMAP, 0, 0,
                                LR_LOADFROMFILE | LR_CREATEDIBSECTION);
    if (!result->bitmap) result->bitmap = desktop_view_load_picture(result->path);
    if (result->bitmap && !GetObjectW(result->bitmap, sizeof(result->dimensions), &result->dimensions))
    {
        DeleteObject(result->bitmap);
        result->bitmap = NULL;
    }
}

static void show_wallpaper(struct wallpaper_result *result, int style)
{
    if (g_desktop_view.hbm_wallpaper) DeleteObject(g_desktop_view.hbm_wallpaper);
    g_desktop_view.hbm_wallpaper = result ? result->bitmap : NULL;
    if (result) result->bitmap = NULL;
    g_desktop_view.wallpaper_width = result ? result->dimensions.bmWidth : 0;
    g_desktop_view.wallpaper_height = result ? result->dimensions.bmHeight : 0;
    g_desktop_view.wallpaper_style = style;
    InvalidateRect(g_desktop_view.hwnd, NULL, TRUE);
}

static void check_wallpaper(DWORD budget)
{
    static ULONGLONG since;

    if (!wallpaper_request.job && wallpaper_request.reload)
    {
        struct wallpaper_result *result = calloc(1, sizeof(*result));
        if (result)
        {
            lstrcpyW(result->path, wallpaper_request.path);
            wallpaper_request.job = path_job_start(result->path, result, load_wallpaper, free_wallpaper_result);
            if (wallpaper_request.job)
            {
                wallpaper_request.result = result;
                wallpaper_request.reload = FALSE;
            }
            else free(result);
        }
    }
    if (path_job_wait(wallpaper_request.job, budget))
    {
        /* the file can have changed since the job read it: then the next one's picture counts */
        if (!wallpaper_request.reload) show_wallpaper(wallpaper_request.result, wallpaper_request.style);
        path_job_release(wallpaper_request.job);
        wallpaper_request.job = NULL;
        wallpaper_request.result = NULL;
    }
    if (wallpaper_request.job || wallpaper_request.reload)
        SetTimer(g_desktop_view.hwnd, IDT_DESKTOP_WALLPAPER, path_job_poll_delay(&since, budget != 0), NULL);
    else
    {
        since = 0;
        KillTimer(g_desktop_view.hwnd, IDT_DESKTOP_WALLPAPER);
    }
}

static void drop_wallpaper_request(void)
{
    path_job_release(wallpaper_request.job);
    memset(&wallpaper_request, 0, sizeof(wallpaper_request));
}

static void request_wallpaper(const WCHAR *path, int style)
{
    if (wcscmp(path, wallpaper_request.path))
    {
        drop_wallpaper_request();
        lstrcpyW(wallpaper_request.path, path);
    }
    wallpaper_request.style = style;
    if (!path[0])
    {
        show_wallpaper(NULL, style);
        KillTimer(g_desktop_view.hwnd, IDT_DESKTOP_WALLPAPER);
        return;
    }
    wallpaper_request.reload = TRUE;
    check_wallpaper(50);
}

static void read_wallpaper(void)
{
    THEME_CONFIG config;

    wallpaper_request.changed = FALSE;
    theme_refresh_wallpaper();
    theme_get_current(&config);
    request_wallpaper(config.wallpaper_path, config.wallpaper_style);
}

/* A change can be told twice, to all windows and to the desktop window: a moment later, so that the picture is read once. */
void desktop_view_wallpaper_changed(void)
{
    if (!g_desktop_view.hwnd || !g_desktop_view.grid_cy) return;
    wallpaper_request.changed = TRUE;
    SetTimer(g_desktop_view.hwnd, IDT_DESKTOP_WALLPAPER, 50, NULL);
}

/* C2: no icons until the Safe Mode message box is answered */
static BOOL icons_held;

static BOOL icons_shown(void)
{
    return g_desktop_view.show_desktop_icons && !icons_held;
}

void desktop_view_hold_icons(BOOL hold)
{
    icons_held = hold;
    if (g_desktop_view.hwnd) InvalidateRect(g_desktop_view.hwnd, NULL, TRUE);
}

/* The Safe Mode desktop, as XP draws it: black, "Safe Mode" flush in the four corners of the work area (the bottom
 * ones just above the taskbar) and the version line centred on the top row, white, in the window caption font
 * smoothed in gray. The icons are drawn over it. The version line is WineExplorer's own. */
static void draw_safe_mode(HDC hdc, int screen_w, int screen_h)
{
    static const WCHAR safe_mode[] = L"Safe Mode";
    const char *(CDECL *wine_version)(void) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version");
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    RECT screen_rc = {0, 0, screen_w, screen_h}, work;
    WCHAR version[96] = L"WineExplorer", wine[48];
    HFONT font = NULL;
    int len = lstrlenW(safe_mode), state = SaveDC(hdc);

    FillRect(hdc, &screen_rc, GetStockObject(BLACK_BRUSH));
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) work = screen_rc;
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, view_dpi()))
    {
        ncm.lfCaptionFont.lfQuality = ANTIALIASED_QUALITY;
        if ((font = CreateFontIndirectW(&ncm.lfCaptionFont))) SelectObject(hdc, font);
    }
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    SetTextAlign(hdc, TA_LEFT | TA_TOP);
    TextOutW(hdc, work.left, work.top, safe_mode, len);
    SetTextAlign(hdc, TA_RIGHT | TA_TOP);
    TextOutW(hdc, work.right, work.top, safe_mode, len);
    SetTextAlign(hdc, TA_LEFT | TA_BOTTOM);
    TextOutW(hdc, work.left, work.bottom, safe_mode, len);
    SetTextAlign(hdc, TA_RIGHT | TA_BOTTOM);
    TextOutW(hdc, work.right, work.bottom, safe_mode, len);
    if (wine_version && MultiByteToWideChar(CP_ACP, 0, wine_version(), -1, wine, ARRAY_SIZE(wine)))
        swprintf(version, ARRAY_SIZE(version), L"WineExplorer (Wine %s)", wine);
    SetTextAlign(hdc, TA_CENTER | TA_TOP);
    TextOutW(hdc, (work.left + work.right) / 2, work.top, version, lstrlenW(version));
    RestoreDC(hdc, state);
    if (font) DeleteObject(font);
}

struct wallpaper
{
    HDC hdc, image;
    int width, height, style;
};

/* the wallpaper is centered or stretched on each monitor, tiles go on over all of them */
static BOOL CALLBACK draw_monitor_wallpaper(HMONITOR monitor, HDC dc, RECT *rect, LPARAM lparam)
{
    const struct wallpaper *paper = (const struct wallpaper *)lparam;
    int screen_w = rect->right - rect->left, screen_h = rect->bottom - rect->top;
    int w = paper->width, h = paper->height, x, y, state = SaveDC(paper->hdc);

    IntersectClipRect(paper->hdc, rect->left, rect->top, rect->right, rect->bottom);
    switch (paper->style)
    {
    case WALLPAPER_STYLE_CENTER:
        BitBlt(paper->hdc, rect->left + (screen_w - w) / 2, rect->top + (screen_h - h) / 2, w, h, paper->image, 0, 0, SRCCOPY);
        break;

    case WALLPAPER_STYLE_TILE:
        for (y = rect->top - ((rect->top % h) + h) % h; y < rect->bottom; y += h)
            for (x = rect->left - ((rect->left % w) + w) % w; x < rect->right; x += w)
                BitBlt(paper->hdc, x, y, w, h, paper->image, 0, 0, SRCCOPY);
        break;

    case WALLPAPER_STYLE_STRETCH:
    default:
        SetStretchBltMode(paper->hdc, HALFTONE);
        StretchBlt(paper->hdc, rect->left, rect->top, screen_w, screen_h, paper->image, 0, 0, w, h, SRCCOPY);
        break;
    }
    RestoreDC(paper->hdc, state);
    return TRUE;
}

static void draw_wallpaper(HDC hdc, const RECT *view)
{
    RECT screen_rc = *view;
    HBRUSH bg_brush;

    if (wex_safe_mode())
    {
        FillRect(hdc, &screen_rc, GetStockObject(BLACK_BRUSH));
        draw_safe_mode(hdc, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
        return;
    }
    bg_brush = CreateSolidBrush(GetSysColor(COLOR_BACKGROUND));
    FillRect(hdc, &screen_rc, bg_brush);
    DeleteObject(bg_brush);

    if (g_desktop_view.hbm_wallpaper)
    {
        HDC mem_dc = CreateCompatibleDC(hdc);
        HBITMAP old_bm = SelectObject(mem_dc, g_desktop_view.hbm_wallpaper);
        struct wallpaper paper = { hdc, mem_dc, max(1, g_desktop_view.wallpaper_width), max(1, g_desktop_view.wallpaper_height),
                                   g_desktop_view.wallpaper_style };

        if (!g_desktop_view.host_monitors) draw_monitor_wallpaper(NULL, NULL, &screen_rc, (LPARAM)&paper);
        else EnumDisplayMonitors(NULL, NULL, draw_monitor_wallpaper, (LPARAM)&paper);

        SelectObject(mem_dc, old_bm);
        DeleteDC(mem_dc);
    }
}

/* A name is never wider than its cell, as in the list of Windows (comctl32 6), whatever the scale: a word that is too long ends with "...",
 * and with the whole name (the selected icon) it goes on in the next line. */
static UINT label_format(BOOL full_text)
{
    return DT_CENTER | DT_WORDBREAK | DT_NOPREFIX | (full_text ? DT_EDITCONTROL : DT_END_ELLIPSIS | DT_WORD_ELLIPSIS);
}

/* Icon and label rectangles of an item; the label is as wide as its (wrapped) text */
static void item_layout(HDC hdc, DESKTOP_ITEM *item, HFONT font, BOOL full_text, RECT *icon_rc, RECT *label_rc)
{
    int cell = g_desktop_view.grid_cx, size = g_desktop_view.icon_size, lines;
    RECT avail, calc;
    HFONT old = SelectObject(hdc, font);
    TEXTMETRICW tm;

    GetTextMetricsW(hdc, &tm);
    icon_rc->left = item->pos.x + (cell - size) / 2;
    icon_rc->top = item->pos.y + view_scale(4);
    icon_rc->right = icon_rc->left + size;
    icon_rc->bottom = icon_rc->top + size;

    SetRect(&avail, item->pos.x + view_scale(3), icon_rc->bottom + view_scale(4), item->pos.x + cell - view_scale(3), 0);
    avail.bottom = avail.top + 1000;
    calc = avail;
    DrawTextW(hdc, item->display_name, -1, &calc, DT_CALCRECT | label_format(full_text));
    lines = full_text ? 100 : 2;
    if (calc.bottom - calc.top > lines * tm.tmHeight) calc.bottom = calc.top + lines * tm.tmHeight;
    {
        int w = min(calc.right - calc.left, avail.right - avail.left);
        label_rc->left = item->pos.x + (cell - w) / 2;
        label_rc->right = label_rc->left + w;
        label_rc->top = calc.top;
        label_rc->bottom = calc.bottom;
    }
    SelectObject(hdc, old);
}

/* Draw an icon with its opaque pixels blended 50% with a color (the selected look) */
static void draw_icon_tinted(HDC hdc, HICON icon, int x, int y, int size, COLORREF tint)
{
    ICONINFO info;
    BITMAP bm;
    BITMAPINFO bi = {{ sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB }};
    DWORD *color_bits = NULL, *mask_bits = NULL, *overlay = NULL;
    HBITMAP dib = NULL;
    HDC mem;
    int i, n = size * size;
    BOOL has_alpha = FALSE;
    HICON scaled = shellres_scaled_icon(icon, size);

    if (scaled) icon = scaled;
    DrawIconEx(hdc, x, y, icon, size, size, 0, NULL, DI_NORMAL);
    if (!GetIconInfo(icon, &info)) goto done;
    color_bits = calloc(n, sizeof(DWORD));
    mask_bits = calloc(n, sizeof(DWORD));
    mem = CreateCompatibleDC(hdc);
    dib = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, (void **)&overlay, NULL, 0);
    if (color_bits && mask_bits && dib && overlay && info.hbmColor && GetObjectW(info.hbmColor, sizeof(bm), &bm) &&
        bm.bmWidth == size && bm.bmHeight == size)
    {
        GetDIBits(hdc, info.hbmColor, 0, size, color_bits, &bi, DIB_RGB_COLORS);
        GetDIBits(hdc, info.hbmMask, 0, size, mask_bits, &bi, DIB_RGB_COLORS);
        for (i = 0; i < n; i++) if (color_bits[i] >> 24) { has_alpha = TRUE; break; }
        for (i = 0; i < n; i++)
        {
            BOOL opaque = has_alpha ? (color_bits[i] >> 24) != 0 : (mask_bits[i] & 0xffffff) == 0;
            DWORD a = opaque ? 128 : 0;
            overlay[i] = (a << 24) | ((GetRValue(tint) * a / 255) << 16) | ((GetGValue(tint) * a / 255) << 8) | (GetBValue(tint) * a / 255);
        }
        {
            HBITMAP prev = SelectObject(mem, dib);
            BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
            AlphaBlend(hdc, x, y, size, size, mem, 0, 0, size, size, blend);
            SelectObject(mem, prev);
        }
    }
    if (dib) DeleteObject(dib);
    DeleteDC(mem);
    free(color_bits);
    free(mask_bits);
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
done:
    if (scaled) DestroyIcon(scaled);
}

/* Names on the desktop are white with a shadow, which stays readable on any wallpaper. In high contrast, and on a light
 * desktop colour without a wallpaper, they are black or white, whichever the desktop colour asks for, without a shadow.
 * In high contrast they also stand on the desktop colour, for a wallpaper set there. */
static BOOL label_has_shadow(COLORREF *text, BOOL *box)
{
    COLORREF desk = GetSysColor(COLOR_DESKTOP);
    BOOL light = GetRValue(desk) * 299 + GetGValue(desk) * 587 + GetBValue(desk) * 114 > 160 * 1000;

    *box = theme_is_high_contrast();
    if (wex_safe_mode()) *box = light = FALSE;
    *text = light && (*box || !g_desktop_view.hbm_wallpaper) ? RGB(0, 0, 0) : RGB(255, 255, 255);
    return !*box && *text;
}

static void draw_desktop_item(HDC hdc, DESKTOP_ITEM *item, HFONT font, HFONT underline_font, BOOL hovered)
{
    RECT icon_rc, label_rc, text_rc;
    /* the selection is blue while no other window is active, gray otherwise */
    HWND fg = GetForegroundWindow();
    BOOL focus = !fg || GetAncestor(fg, GA_ROOT) == GetAncestor(g_desktop_view.hwnd, GA_ROOT);
    BOOL underline = g_desktop_view.single_click && underline_font &&
                     (g_desktop_view.underline_mode == 0 || hovered);
    BOOL selected = item->selected || item->drop_here;
    HFONT old_font;

    item_layout(hdc, item, font, selected, &icon_rc, &label_rc);

    if (item->icon)
    {
        if (selected)
            draw_icon_tinted(hdc, item->icon, icon_rc.left, icon_rc.top, g_desktop_view.icon_size,
                             GetSysColor(focus ? COLOR_HIGHLIGHT : COLOR_BTNSHADOW));
        else
            shellres_draw_icon(hdc, icon_rc.left, icon_rc.top, item->icon, g_desktop_view.icon_size);
    }

    old_font = SelectObject(hdc, underline ? underline_font : font);
    SetBkMode(hdc, TRANSPARENT);
    text_rc = label_rc;

    if (selected)
    {
        RECT back = label_rc;
        InflateRect(&back, view_scale(2), view_scale(1));
        FillRect(hdc, &back, GetSysColorBrush(focus ? COLOR_HIGHLIGHT : COLOR_BTNSHADOW));
        SetTextColor(hdc, GetSysColor(COLOR_HIGHLIGHTTEXT));
        DrawTextW(hdc, item->display_name, -1, &text_rc, label_format(TRUE));
        if (focus && item->focused) DrawFocusRect(hdc, &back);
    }
    else
    {
        RECT shadow_rc = text_rc;
        COLORREF color;
        BOOL box, shadow = label_has_shadow(&color, &box);

        if (box) FillRect(hdc, &text_rc, GetSysColorBrush(COLOR_DESKTOP));
        if (shadow)
        {
            OffsetRect(&shadow_rc, view_scale(1), view_scale(1));
            SetTextColor(hdc, RGB(0, 0, 0));
            DrawTextW(hdc, item->display_name, -1, &shadow_rc, label_format(FALSE));
        }
        SetTextColor(hdc, color);
        DrawTextW(hdc, item->display_name, -1, &text_rc, label_format(FALSE));
    }
    SelectObject(hdc, old_font);
}

static HFONT create_label_font(void)
{
    LOGFONTW lf;
    SystemParametersInfoForDpi(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0, view_dpi());
    return CreateFontIndirectW(&lf);
}

/* An item is hit on its icon or its label, not on the empty part of its cell */
static BOOL item_hit(HDC hdc, DESKTOP_ITEM *item, HFONT font, POINT pt)
{
    RECT icon_rc, label_rc;
    item_layout(hdc, item, font, item->selected, &icon_rc, &label_rc);
    InflateRect(&icon_rc, view_scale(2), view_scale(2));
    InflateRect(&label_rc, view_scale(2), view_scale(1));
    return PtInRect(&icon_rc, pt) || PtInRect(&label_rc, pt);
}

/* topmost item under a screen point, or -1 */
static int find_item_at(HWND hwnd, POINT pt, BOOL dragged_too)
{
    HDC hdc;
    HFONT font;
    int i, found = -1;

    if (!icons_shown()) return -1;
    hdc = GetDC(hwnd);
    font = create_label_font();
    for (i = g_desktop_view.item_count - 1; i >= 0 && found < 0; i--)
        if ((dragged_too || !g_desktop_view.items[i]->dragged) && item_hit(hdc, g_desktop_view.items[i], font, pt)) found = i;
    DeleteObject(font);
    ReleaseDC(hwnd, hdc);
    return found;
}

static int item_at(HWND hwnd, POINT pt)
{
    return find_item_at(hwnd, pt, TRUE);
}

const DESKTOP_ITEM *desktop_view_drop_item(POINT pt)
{
    int i = find_item_at(g_desktop_view.hwnd, pt, FALSE);
    return i < 0 ? NULL : g_desktop_view.items[i];
}

void desktop_view_paint(HDC hdc, const RECT *clip_rect)
{
    RECT view, clip = *clip_rect;
    HDC mem_dc = CreateCompatibleDC(hdc);
    HBITMAP mem_bm, old_bm;
    HFONT font;
    int i;

    get_view_rect(&view, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    mem_bm = CreateCompatibleBitmap(hdc, view.right - view.left, view.bottom - view.top);
    old_bm = SelectObject(mem_dc, mem_bm);
    /* everything is drawn in screen coordinates */
    SetViewportOrgEx(mem_dc, -view.left, -view.top, NULL);
    OffsetRect(&clip, view.left, view.top);

    font = create_label_font();

    /* 1. Paint wallpaper & solid background */
    draw_wallpaper(mem_dc, &view);

    /* 2. Paint desktop icons */
    if (icons_shown())
    {
        HFONT underline_font = NULL;

        if (g_desktop_view.single_click)
        {
            LOGFONTW lf;
            if (GetObjectW(font, sizeof(lf), &lf))
            {
                lf.lfUnderline = TRUE;
                underline_font = CreateFontIndirectW(&lf);
            }
        }
        for (i = 0; i < g_desktop_view.item_count; i++)
        {
            DESKTOP_ITEM *item = g_desktop_view.items[i];
            RECT intersect;
            if (IntersectRect(&intersect, &clip, &item->bounds))
                draw_desktop_item(mem_dc, item, font, underline_font, i == g_desktop_view.hover_index);
        }
        if (underline_font) DeleteObject(underline_font);
    }

    /* 3. Draw selection marquee */
    if (g_desktop_view.marquee_active)
    {
        DrawFocusRect(mem_dc, &g_desktop_view.marquee_rect);
    }

    /* Transfer back buffer to screen */
    BitBlt(hdc, clip_rect->left, clip_rect->top,
           clip_rect->right - clip_rect->left, clip_rect->bottom - clip_rect->top,
           mem_dc, clip.left, clip.top, SRCCOPY);

    DeleteObject(font);
    SelectObject(mem_dc, old_bm);
    DeleteObject(mem_bm);
    DeleteDC(mem_dc);
}

struct desktop_probe
{
    WCHAR path[MAX_PATH];
    BOOL check_link;
    BOOL answered;
};

static void probe_desktop_path(void *arg)
{
    struct desktop_probe *probe = arg;
    IShellLinkW *link;
    IPersistFile *file;

    if (GetFileAttributesW(probe->path) != INVALID_FILE_ATTRIBUTES && probe->check_link &&
        SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link)))
    {
        if (SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file)))
        {
            if (SUCCEEDED(IPersistFile_Load(file, probe->path, STGM_READ)))
            {
                WCHAR path[MAX_PATH];

                if (IShellLinkW_GetPath(link, path, ARRAY_SIZE(path), NULL, SLGP_RAWPATH) == S_OK && path[0])
                    GetFileAttributesW(path);
                if (SUCCEEDED(IShellLinkW_GetWorkingDirectory(link, path, ARRAY_SIZE(path))) && path[0])
                    GetFileAttributesW(path);
            }
            IPersistFile_Release(file);
        }
        IShellLinkW_Release(link);
    }
    /* A prompt error or missing target still counts as a reply. */
    probe->answered = TRUE;
}

BOOL desktop_path_answers(const WCHAR *path, BOOL check_link)
{
    struct path_job *job;
    struct desktop_probe *probe = calloc(1, sizeof(*probe));
    BOOL answered;

    if (!probe) return FALSE;
    lstrcpyW(probe->path, path);
    probe->check_link = check_link;
    if (!(job = path_job_start(probe->path, probe, probe_desktop_path, free)))
    {
        free(probe);
        return FALSE;
    }
    answered = path_job_wait(job, 250) && probe->answered;
    path_job_release(job);
    return answered;
}

struct desktop_launch
{
    WCHAR path[MAX_PATH];
    WCHAR app[MAX_PATH], command[4 * MAX_PATH + 64];
    HANDLE process;
};

static struct
{
    HANDLE process;
    struct path_job *job;
    struct desktop_launch *launch;
    WCHAR path[MAX_PATH];
    BOOL deleting;
} desktop_actions[MAX_DESKTOP_ACTION_JOBS];

static void free_desktop_launch(void *arg)
{
    struct desktop_launch *launch = arg;

    if (launch->process) CloseHandle(launch->process);
    free(launch);
}

static void start_desktop_helper(void *arg)
{
    struct desktop_launch *launch = arg;
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process;

    /* CreateProcess can itself wait for the drive lookup held by the preflight. */
    if (!CreateProcessW(launch->app, launch->command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
    {
        WARN("Cannot start the desktop action helper: %lu\n", GetLastError());
        return;
    }
    CloseHandle(process.hThread);
    TRACE("Started Desktop action helper pid %lu for %s\n", process.dwProcessId, debugstr_w(launch->path));
    launch->process = process.hProcess;
}

/* Destination allows two characters for every input character, plus quotes. */
static WCHAR *quote_action_argument(WCHAR *out, const WCHAR *arg)
{
    *out++ = '"';
    for (;;)
    {
        size_t slashes = 0, i;

        while (*arg == '\\') { ++slashes; ++arg; }
        if (!*arg || *arg == '"') slashes *= 2;
        if (*arg == '"') ++slashes;
        for (i = 0; i < slashes; ++i) *out++ = '\\';
        if (!*arg) break;
        *out++ = *arg++;
    }
    *out++ = '"';
    *out = 0;
    return out;
}

static void reap_desktop_actions(BOOL closing)
{
    unsigned int i;
    BOOL active = FALSE, changed = FALSE;

    for (i = 0; i < ARRAY_SIZE(desktop_actions); ++i)
    {
        if (desktop_actions[i].job)
        {
            struct desktop_launch *launch = desktop_actions[i].launch;
            if (!closing && !path_job_wait(desktop_actions[i].job, 0))
            {
                active = TRUE;
                continue;
            }
            if (!closing)
            {
                desktop_actions[i].process = launch->process;
                launch->process = NULL;
            }
            path_job_release(desktop_actions[i].job);
            desktop_actions[i].job = NULL;
            desktop_actions[i].launch = NULL;
        }
        if (!desktop_actions[i].process) continue;
        if (closing || WaitForSingleObject(desktop_actions[i].process, 0) != WAIT_TIMEOUT)
        {
            changed |= desktop_actions[i].deleting;
            CloseHandle(desktop_actions[i].process);
            desktop_actions[i].process = NULL;
        }
        else active = TRUE;
    }
    if (!active) KillTimer(g_desktop_view.hwnd, IDT_DESKTOP_ACTIONS);
    if (changed && !closing) desktop_view_refresh();
}

static BOOL desktop_action_pending(const WCHAR *path)
{
    unsigned int i;

    reap_desktop_actions(FALSE);
    for (i = 0; i < ARRAY_SIZE(desktop_actions); ++i)
        if ((desktop_actions[i].process || desktop_actions[i].job) &&
            !wcsicmp(desktop_actions[i].path, path)) return TRUE;
    return FALSE;
}

static void hand_off_action(const WCHAR *path, const WCHAR *args, BOOL deleting)
{
    struct desktop_launch *launch;
    UINT len, i, slot = ARRAY_SIZE(desktop_actions);
    WCHAR *end;

    reap_desktop_actions(FALSE);
    for (i = 0; i < ARRAY_SIZE(desktop_actions); ++i)
    {
        if (!desktop_actions[i].process && !desktop_actions[i].job) slot = i;
        else if (!wcsicmp(desktop_actions[i].path, path)) return;
    }
    if (slot == ARRAY_SIZE(desktop_actions))
    {
        WARN("Too many pending desktop actions for %s\n", debugstr_w(path));
        return;
    }
    if (!(launch = calloc(1, sizeof(*launch)))) return;
    len = GetSystemDirectoryW(launch->app, ARRAY_SIZE(launch->app));
    if (!len || len + ARRAY_SIZE(L"\\explorer.exe") > ARRAY_SIZE(launch->app))
    {
        WARN("Cannot find the desktop action helper\n");
        free(launch);
        return;
    }
    lstrcpyW(launch->path, path);
    lstrcpyW(launch->app + len, L"\\explorer.exe");
    lstrcpyW(launch->command, deleting ? L"explorer.exe /wex-desktop-delete " : L"explorer.exe /wex-desktop-open ");
    end = quote_action_argument(launch->command + lstrlenW(launch->command), path);
    if (!deleting)
    {
        *end++ = ' ';
        quote_action_argument(end, args);
    }
    if (!(desktop_actions[slot].job = path_job_start_kind(PATH_JOB_ACTION, path, launch,
                                                        start_desktop_helper, free_desktop_launch)))
    {
        WARN("Cannot queue the desktop action helper for %s\n", debugstr_w(path));
        free(launch);
        return;
    }
    desktop_actions[slot].launch = launch;
    lstrcpyW(desktop_actions[slot].path, path);
    desktop_actions[slot].deleting = deleting;
    SetTimer(g_desktop_view.hwnd, IDT_DESKTOP_ACTIONS, 200, NULL);
}

static void execute_item(DESKTOP_ITEM *item)
{
    WCHAR param[MAX_PATH * 2];

    if (!item) return;

    TRACE("Executing desktop item: %s (%s)\n", debugstr_w(item->display_name), debugstr_w(item->target_path));

    /* 1. Special folders open through the namespace */
    if (item->type == DESKTOP_ITEM_NAMESPACE)
    {
        shellfolder_open(item->csidl, FALSE);
        return;
    }

    if (item->type == DESKTOP_ITEM_SHORTCUT)
    {
        if (desktop_action_pending(item->target_path)) return;
        if (desktop_path_answers(item->target_path, TRUE))
            ShellExecuteW(NULL, L"open", item->target_path,
                          item->arguments[0] ? item->arguments : NULL, NULL, SW_SHOWNORMAL);
        else hand_off_action(item->target_path, item->arguments, FALSE);
        return;
    }

    /* 2. Directory / Folder */
    if (item->type == DESKTOP_ITEM_FOLDER || PathIsDirectoryW(item->target_path))
    {
        swprintf(param, ARRAY_SIZE(param), L"\"%s\"", item->target_path);
        ShellExecuteW(NULL, L"open", L"explorer.exe", param, NULL, SW_SHOWNORMAL);
        return;
    }

    /* 3. General file / shortcut / application */
    lstrcpynW(param, item->target_path, ARRAY_SIZE(param));
    PathRemoveFileSpecW(param);     /* it starts in its own folder, as on Windows */
    ShellExecuteW(NULL, L"open", item->target_path, item->arguments[0] ? item->arguments : NULL, param, SW_SHOWNORMAL);
}

static BOOL clipboard_can_paste(void)
{
    static UINT cf_shellidlist;

    if (!cf_shellidlist)
        cf_shellidlist = RegisterClipboardFormatW(CFSTR_SHELLIDLISTW);
    return IsClipboardFormatAvailable(CF_HDROP) ||
           (cf_shellidlist && IsClipboardFormatAvailable(cf_shellidlist));
}

/* the names, a null behind each and one more at the end; NULL when there are none */
static WCHAR *get_hdrop_paths(HDROP hdrop, int *count, size_t *len)
{
    UINT i, n = DragQueryFileW(hdrop, 0xffffffff, NULL, 0);
    size_t size = 1;
    WCHAR *paths;

    *count = 0;
    *len = 0;
    for (i = 0; i < n; i++) size += DragQueryFileW(hdrop, i, NULL, 0) + 1;
    if (!(paths = calloc(size, sizeof(*paths)))) return NULL;
    for (i = 0; i < n; i++)
    {
        UINT copied = DragQueryFileW(hdrop, i, paths + *len, size - *len);
        if (!copied) continue;
        *len += copied + 1;
        ++*count;
    }
    if (*count) return paths;
    free(paths);
    return NULL;
}

static WCHAR *clipboard_get_paths(HWND hwnd, int *out_count)
{
    static UINT cf_shellidlist;
    WCHAR *buf = NULL;
    size_t cap = 0, len = 0;
    int count = 0;

    *out_count = 0;
    if (!cf_shellidlist)
        cf_shellidlist = RegisterClipboardFormatW(CFSTR_SHELLIDLISTW);
    if (!OpenClipboard(hwnd)) return NULL;

    if (IsClipboardFormatAvailable(CF_HDROP))
    {
        HDROP hdrop = (HDROP)GetClipboardData(CF_HDROP);
        if (hdrop) buf = get_hdrop_paths(hdrop, &count, &len);
    }
    else if (cf_shellidlist && IsClipboardFormatAvailable(cf_shellidlist))
    {
        HGLOBAL hmem = (HGLOBAL)GetClipboardData(cf_shellidlist);
        if (hmem)
        {
            SIZE_T size = GlobalSize(hmem);
            const CIDA *cida = (const CIDA *)GlobalLock(hmem);
            if (cida && size >= sizeof(CIDA) &&
                cida->cidl <= (size - sizeof(CIDA)) / sizeof(UINT))
            {
                LPCITEMIDLIST parent = (LPCITEMIDLIST)((const BYTE *)cida + cida->aoffset[0]);
                UINT i;
                for (i = 0; cida->aoffset[0] < size && i < cida->cidl; i++)
                {
                    LPITEMIDLIST abs;
                    WCHAR path[MAX_PATH];
                    size_t plen;

                    if (cida->aoffset[i + 1] >= size) continue;
                    abs = ILCombine(parent, (LPCITEMIDLIST)((const BYTE *)cida + cida->aoffset[i + 1]));
                    if (!abs) continue;
                    if (SHGetPathFromIDListW(abs, path) && path[0])
                    {
                        plen = lstrlenW(path);
                        if (len + plen + 2 > cap)
                        {
                            size_t ncap = max(cap * 2, len + plen + 256);
                            WCHAR *nbuf = realloc(buf, ncap * sizeof(WCHAR));
                            if (!nbuf) { ILFree(abs); break; }
                            buf = nbuf;
                            cap = ncap;
                        }
                        memcpy(buf + len, path, (plen + 1) * sizeof(WCHAR));
                        len += plen + 1;
                        count++;
                    }
                    ILFree(abs);
                }
            }
            if (cida) GlobalUnlock(hmem);
        }
    }
    CloseClipboard();

    if (buf && count > 0)
    {
        buf[len] = 0;
        *out_count = count;
        return buf;
    }
    free(buf);
    return NULL;
}

static DWORD clipboard_drop_effect(HWND hwnd)
{
    static UINT cf_effect;
    DWORD effect = DROPEFFECT_COPY;
    HGLOBAL hmem;
    const DWORD *ptr;

    if (!cf_effect)
        cf_effect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECTW);
    if (!cf_effect || !OpenClipboard(hwnd)) return effect;
    hmem = (HGLOBAL)GetClipboardData(cf_effect);
    if (hmem && GlobalSize(hmem) >= sizeof(DWORD) && (ptr = GlobalLock(hmem)))
    {
        effect = *ptr;
        GlobalUnlock(hmem);
    }
    CloseClipboard();
    return effect;
}

static BOOL all_in_folder(const WCHAR *paths, const WCHAR *folder)
{
    const WCHAR *p;

    for (p = paths; *p; p += lstrlenW(p) + 1)
    {
        WCHAR parent[MAX_PATH];
        lstrcpynW(parent, p, ARRAY_SIZE(parent));
        PathRemoveFileSpecW(parent);
        if (wcsicmp(parent, folder) != 0) return FALSE;
    }
    return TRUE;
}

static BOOL create_desktop_shortcut(const WCHAR *desktop_dir, const WCHAR *src)
{
    WCHAR fmt[64], fmt_n[64], base[MAX_PATH], name[MAX_PATH], lnk_path[MAX_PATH];
    WCHAR work_dir[MAX_PATH];
    SHFILEINFOW sfi;
    IShellLinkW *link = NULL;
    IPersistFile *file = NULL;
    BOOL ret = FALSE;
    DWORD attrs;
    int idx = 1;

    if (!LoadStringW(WexResModule(), IDS_SHORTCUT_TO, fmt, ARRAY_SIZE(fmt)))
        lstrcpyW(fmt, L"Shortcut to %s");
    if (!LoadStringW(WexResModule(), IDS_SHORTCUT_TO_N, fmt_n, ARRAY_SIZE(fmt_n)))
        lstrcpyW(fmt_n, L"Shortcut (%d) to %s");

    ZeroMemory(&sfi, sizeof(sfi));
    if (SHGetFileInfoW(src, 0, &sfi, sizeof(sfi), SHGFI_DISPLAYNAME) && sfi.szDisplayName[0])
        lstrcpynW(base, sfi.szDisplayName, ARRAY_SIZE(base));
    else
        lstrcpynW(base, PathFindFileNameW(src), ARRAY_SIZE(base));

    {
        WCHAR *ext = PathFindExtensionW(base);
        if (ext && !wcsicmp(ext, L".lnk")) *ext = 0;
    }

    swprintf(name, ARRAY_SIZE(name), fmt, base);
    swprintf(lnk_path, ARRAY_SIZE(lnk_path), L"%s\\%s.lnk", desktop_dir, name);
    while (GetFileAttributesW(lnk_path) != INVALID_FILE_ATTRIBUTES)
    {
        idx++;
        swprintf(name, ARRAY_SIZE(name), fmt_n, idx, base);
        swprintf(lnk_path, ARRAY_SIZE(lnk_path), L"%s\\%s.lnk", desktop_dir, name);
    }

    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IShellLinkW, (void **)&link)))
        return FALSE;
    IShellLinkW_SetPath(link, src);
    attrs = GetFileAttributesW(src);
    if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY))
    {
        lstrcpynW(work_dir, src, ARRAY_SIZE(work_dir));
        PathRemoveFileSpecW(work_dir);
        IShellLinkW_SetWorkingDirectory(link, work_dir);
    }
    if (SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file)))
    {
        ret = SUCCEEDED(IPersistFile_Save(file, lnk_path, TRUE));
        if (ret) SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, lnk_path, NULL);
        IPersistFile_Release(file);
    }
    IShellLinkW_Release(link);
    return ret;
}

struct paste
{
    HWND hwnd;
    WCHAR *paths;
    WCHAR folder[MAX_PATH + 1];   /* and the second null of a list */
    BOOL shortcut;
    BOOL move;
    BOOL in_place;
    DWORD clipboard;              /* its state when the files were taken from it */
};

/* SHFileOperation shows its own errors; this is for the shortcuts */
static void show_paste_error(HWND hwnd)
{
    WCHAR text[256], title[64];

    LoadStringW(WexResModule(), IDS_PASTE_FAILED, text, ARRAY_SIZE(text));
    LoadStringW(WexResModule(), IDS_PASTE_TITLE, title, ARRAY_SIZE(title));
    MessageBoxW(hwnd, text, title, MB_OK | MB_ICONERROR);
}

/* On its own thread: many files, or files on another drive, take time, and the desktop and the taskbar go on meanwhile */
static DWORD CALLBACK paste_files(void *arg)
{
    struct paste *paste = arg;
    HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    SHFILEOPSTRUCTW op;
    int ret;

    /* a question or an error it shows gets the keyboard, as if the desktop itself had asked */
    AttachThreadInput(GetCurrentThreadId(), GetWindowThreadProcessId(paste->hwnd, NULL), TRUE);
    if (paste->shortcut)
    {
        const WCHAR *p;
        BOOL ok = TRUE;

        for (p = paste->paths; *p; p += lstrlenW(p) + 1)
            if (!create_desktop_shortcut(paste->folder, p)) ok = FALSE;
        PostMessageW(paste->hwnd, WM_DESKTOP_CHANGED, 0, 0);
        if (!ok) show_paste_error(paste->hwnd);
        goto done;
    }

    memset(&op, 0, sizeof(op));
    op.hwnd = paste->hwnd;
    op.wFunc = paste->move ? FO_MOVE : FO_COPY;
    op.pFrom = paste->paths;
    op.pTo = paste->folder;
    /* a copy beside its original becomes "Copy of ..."; elsewhere the user is asked before a file is replaced */
    op.fFlags = FOF_ALLOWUNDO | (paste->in_place ? FOF_RENAMEONCOLLISION : 0);
    ret = SHFileOperationW(&op);
    /* what was cut is moved once; it stays on the clipboard when the user cancels, as does what another program has
     * put there by now */
    if (!ret && !op.fAnyOperationsAborted && paste->move &&
        GetClipboardSequenceNumber() == paste->clipboard && OpenClipboard(NULL))
    {
        EmptyClipboard();
        CloseClipboard();
    }
    PostMessageW(paste->hwnd, WM_DESKTOP_CHANGED, 0, 0);
done:
    free(paste->paths);
    free(paste);
    if (SUCCEEDED(init)) CoUninitialize();
    return 0;
}

/* Takes over paths. effect: DROPEFFECT_COPY, _MOVE or _LINK into folder. */
static void start_paste(HWND hwnd, WCHAR *paths, const WCHAR *folder, DWORD effect)
{
    struct paste *paste;
    HANDLE thread = NULL;

    if ((paste = calloc(1, sizeof(*paste))))
    {
        paste->hwnd = hwnd;
        paste->paths = paths;
        lstrcpynW(paste->folder, folder, MAX_PATH);
        paste->shortcut = (effect & DROPEFFECT_LINK) && !(effect & (DROPEFFECT_COPY | DROPEFFECT_MOVE));
        paste->move = (effect & DROPEFFECT_MOVE) && !(effect & DROPEFFECT_COPY);
        paste->in_place = all_in_folder(paths, folder);
        paste->clipboard = GetClipboardSequenceNumber();
        /* Moving items onto the folder they are already in is a no-op. */
        if (!(paste->move && paste->in_place))
        {
            if ((thread = CreateThread(NULL, 0, paste_files, paste, 0, NULL)))
            {
                CloseHandle(thread);
                return;
            }
            show_paste_error(hwnd);
        }
        free(paste);
    }
    free(paths);
}

/* The newest file operation of any window: shell32 offers to take it back in the menu of a folder's background. text: only how the menu
 * calls it ("Undo Copy"); FALSE when there is none. */
static BOOL desktop_undo(HWND hwnd, WCHAR *text, int size)
{
    static const UINT undo_id = 1 + FCIDM_SHVIEW_UNDO - 0x7000;   /* the menu's first id is 1 */
    CMINVOKECOMMANDINFO info = {sizeof(info), CMIC_MASK_ASYNCOK, hwnd, "undo", NULL, NULL, SW_SHOWNORMAL};
    HMENU temp = CreatePopupMenu();
    IContextMenu *background;
    IShellFolder *folder;
    ITEMIDLIST *pidl;
    WCHAR name[64];
    BOOL found = FALSE;

    if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_DESKTOPDIRECTORY, &pidl)))
    {
        if (SUCCEEDED(SHBindToObject(NULL, pidl, NULL, &IID_IShellFolder, (void **)&folder)))
        {
            if (SUCCEEDED(IShellFolder_CreateViewObject(folder, hwnd, &IID_IContextMenu, (void **)&background)))
            {
                IContextMenu_QueryContextMenu(background, temp, 0, 1, 0x7fff, CMF_NORMAL);
                found = GetMenuStringW(temp, undo_id, text ? text : name, text ? size : ARRAYSIZE(name), MF_BYCOMMAND) > 0;
                if (found && !text) IContextMenu_InvokeCommand(background, &info);
                IContextMenu_Release(background);
            }
            IShellFolder_Release(folder);
        }
        CoTaskMemFree(pidl);
    }
    DestroyMenu(temp);
    return found;
}

static void paste_from_clipboard(HWND hwnd, BOOL shortcut)
{
    WCHAR folder[MAX_PATH], *paths;
    int count = 0;

    if (FAILED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY | CSIDL_FLAG_DONT_VERIFY, NULL, 0, folder)) ||
        !(paths = clipboard_get_paths(hwnd, &count)))
        /* what is there has no files behind it, such as a part of Control Panel */
        MessageBeep(MB_OK);
    else
        start_paste(hwnd, paths, folder, shortcut ? DROPEFFECT_LINK : clipboard_drop_effect(hwnd));
}

static void show_desktop_context_menu(HWND hwnd, POINT pt)
{
    WCHAR undo_text[64];
    HMENU hMenu = CreatePopupMenu();
    HMENU hSubArrange = CreatePopupMenu();
    HMENU hSubNew = CreatePopupMenu();
    UINT paste_flags = clipboard_can_paste() ? MF_STRING : (MF_STRING | MF_GRAYED);

    AppendMenuW(hSubArrange, MF_STRING, IDM_ARRANGE_NAME, L"by &Name");
    AppendMenuW(hSubArrange, MF_STRING, IDM_ARRANGE_SIZE, L"by &Size");
    AppendMenuW(hSubArrange, MF_STRING, IDM_ARRANGE_TYPE, L"by &Type");
    AppendMenuW(hSubArrange, MF_STRING, IDM_ARRANGE_MODIFIED, L"by &Modified");
    AppendMenuW(hSubArrange, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hSubArrange, MF_STRING | (g_desktop_view.auto_arrange ? MF_CHECKED : 0),
                IDM_ARRANGE_AUTO, L"&Auto Arrange");
    AppendMenuW(hSubArrange, MF_STRING | (g_desktop_view.align_to_grid ? MF_CHECKED : 0),
                IDM_ALIGN_TO_GRID, L"Align to &Grid");
    AppendMenuW(hSubArrange, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hSubArrange, MF_STRING | (g_desktop_view.show_desktop_icons ? MF_CHECKED : 0),
                IDM_SHOW_ICONS, L"Show &Desktop Icons");

    AppendMenuW(hSubNew, MF_STRING, IDM_NEW_FOLDER, L"&Folder");
    AppendMenuW(hSubNew, MF_STRING, IDM_NEW_SHORTCUT, L"&Shortcut");
    AppendMenuW(hSubNew, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hSubNew, MF_STRING, IDM_NEW_TEXT, L"&Text Document");

    AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hSubArrange, L"Arrange &Icons By");
    AppendMenuW(hMenu, MF_STRING, IDM_LINE_UP, L"&Line Up Icons");
    AppendMenuW(hMenu, MF_STRING, IDM_REFRESH, L"&Refresh");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, paste_flags, IDM_PASTE, L"&Paste");
    AppendMenuW(hMenu, paste_flags, IDM_PASTE_SHORTCUT, L"Paste &Shortcut");
    if (desktop_undo(hwnd, undo_text, ARRAYSIZE(undo_text))) AppendMenuW(hMenu, MF_STRING, IDM_UNDO, undo_text);
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_POPUP, (UINT_PTR)hSubNew, L"&New");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, IDM_PROPERTIES, L"P&roperties");

    g_desktop_view.menu_open = TRUE;
    TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    g_desktop_view.menu_open = FALSE;
    DestroyMenu(hMenu);
}

static void delete_file(HWND hwnd, const WCHAR *path)
{
    if (desktop_action_pending(path)) return;
    if (desktop_path_answers(path, FALSE)) desktop_delete_path(hwnd, path);
    else hand_off_action(path, NULL, TRUE);
}

static void delete_selected_items(HWND hwnd)
{
    WCHAR (*paths)[MAX_PATH];
    int i, count = 0;

    /* first what is selected now: while a question is open the icons can be made anew, and others be selected */
    if (!(paths = malloc((g_desktop_view.item_count + 1) * sizeof(*paths)))) return;
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        const DESKTOP_ITEM *item = g_desktop_view.items[i];
        if (item->selected && item->type != DESKTOP_ITEM_NAMESPACE && item->target_path[0]) lstrcpyW(paths[count++], item->target_path);
    }
    /* A modal delete prompt can dispatch WM_CLOSE before it returns. */
    for (i = 0; i < count && g_desktop_view.hwnd == hwnd; i++) delete_file(hwnd, paths[i]);
    free(paths);
    if (g_desktop_view.hwnd == hwnd) desktop_view_refresh();
}

/* What a folder window does with its files, the desktop has from the shell as well: their menu, the data that is dragged or copied,
 * and what a folder does with a drop. */

/* The shell's object for the selected files. A shell folder answers for its own items only: they are the ones in the folder of
 * first, the user's desktop or that of all users. */
static HRESULT get_items_object(HWND hwnd, const DESKTOP_ITEM *first, REFIID iid, void **out)
{
    WCHAR folder_path[MAX_PATH], path[MAX_PATH];
    LPITEMIDLIST pidl, *children;
    IShellFolder *folder;
    UINT count = 0, i;
    HRESULT hr;

    *out = NULL;
    lstrcpynW(folder_path, first->target_path, ARRAY_SIZE(folder_path));
    PathRemoveFileSpecW(folder_path);
    if (FAILED(hr = SHParseDisplayName(folder_path, NULL, &pidl, 0, NULL))) return hr;
    hr = SHBindToObject(NULL, pidl, NULL, &IID_IShellFolder, (void **)&folder);
    ILFree(pidl);
    if (FAILED(hr)) return hr;
    if (!(children = calloc(g_desktop_view.item_count, sizeof(*children)))) hr = E_OUTOFMEMORY;
    for (i = 0; children && i < g_desktop_view.item_count; i++)
    {
        const DESKTOP_ITEM *item = g_desktop_view.items[i];

        if (!item->selected || item->type == DESKTOP_ITEM_NAMESPACE) continue;
        lstrcpynW(path, item->target_path, ARRAY_SIZE(path));
        PathRemoveFileSpecW(path);
        if (!same_name(path, folder_path)) continue;
        lstrcpynW(path, PathFindFileNameW(item->target_path), ARRAY_SIZE(path));
        if (SUCCEEDED(IShellFolder_ParseDisplayName(folder, hwnd, NULL, path, NULL, &children[count], NULL))) count++;
    }
    if (SUCCEEDED(hr))
        hr = count ? IShellFolder_GetUIObjectOf(folder, hwnd, count, (LPCITEMIDLIST *)children, iid, NULL, out) : E_FAIL;
    for (i = 0; i < count; i++) ILFree(children[i]);
    free(children);
    IShellFolder_Release(folder);
    return hr;
}

static DESKTOP_ITEM *first_selected_file(void)
{
    int i;

    for (i = 0; i < g_desktop_view.item_count; i++)
        if (g_desktop_view.items[i]->selected && g_desktop_view.items[i]->type != DESKTOP_ITEM_NAMESPACE)
            return g_desktop_view.items[i];
    return NULL;
}

/* Ctrl+C and Ctrl+X */
static void invoke_item_verb(HWND hwnd, const char *verb)
{
    CMINVOKECOMMANDINFO info = { sizeof(info), 0, hwnd, verb, NULL, NULL, SW_SHOWNORMAL };
    DESKTOP_ITEM *item = first_selected_file();
    IContextMenu *menu;

    if (!item || !desktop_path_answers(item->target_path, FALSE) ||
        FAILED(get_items_object(hwnd, item, &IID_IContextMenu, (void **)&menu)))
    {
        MessageBeep(MB_OK);
        return;
    }
    IContextMenu_InvokeCommand(menu, &info);
    IContextMenu_Release(menu);
}

/* Rename: the name is edited on the icon */
static HWND rename_edit;
static HFONT rename_font;
static WNDPROC rename_edit_proc;
static WCHAR rename_path[MAX_PATH];
static WCHAR rename_ext[MAX_PATH];   /* that is not shown, and stays */

static void end_rename(BOOL keep)
{
    WCHAR name[MAX_PATH], from[MAX_PATH + 1] = {0}, to[MAX_PATH + 1] = {0};
    HWND edit = rename_edit;
    SHFILEOPSTRUCTW op = {0};
    int i;

    if (!edit) return;
    rename_edit = NULL;   /* it loses the focus when it goes, which leads here again */
    GetWindowTextW(edit, name, ARRAY_SIZE(name));
    DestroyWindow(edit);
    DeleteObject(rename_font);
    if (!keep) return;
    StrTrimW(name, L" ");
    lstrcpynW(from, rename_path, MAX_PATH);
    lstrcpynW(to, rename_path, MAX_PATH);
    PathRemoveFileSpecW(to);
    if (!name[0] || lstrlenW(to) + lstrlenW(name) + lstrlenW(rename_ext) + 1 >= MAX_PATH)
    {
        MessageBeep(MB_OK);
        return;
    }
    lstrcatW(to, L"\\");
    lstrcatW(to, name);
    lstrcatW(to, rename_ext);
    if (!wcscmp(from, to)) return;

    op.hwnd = g_desktop_view.hwnd;
    op.wFunc = FO_RENAME;
    op.pFrom = from;
    op.pTo = to;
    op.fFlags = FOF_ALLOWUNDO;
    if (!SHFileOperationW(&op) && !op.fAnyOperationsAborted)
    {
        /* it keeps its place */
        for (i = 0; i < g_desktop_view.item_count; i++)
            if (same_name(g_desktop_view.items[i]->target_path, from)) lstrcpynW(g_desktop_view.items[i]->target_path, to, MAX_PATH);
        save_positions();
    }
    desktop_view_refresh();
}

static LRESULT CALLBACK rename_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_KILLFOCUS || (msg == WM_KEYDOWN && (wparam == VK_RETURN || wparam == VK_ESCAPE)))
    {
        end_rename(msg == WM_KILLFOCUS || wparam == VK_RETURN);
        return 0;
    }
    return CallWindowProcW(rename_edit_proc, hwnd, msg, wparam, lparam);
}

static void begin_rename(HWND hwnd, DESKTOP_ITEM *item)
{
    const WCHAR *file = PathFindFileNameW(item->target_path);
    size_t len = lstrlenW(item->display_name);
    RECT icon_rc, label_rc;
    int height;
    HDC hdc;

    end_rename(TRUE);
    if (item->type == DESKTOP_ITEM_NAMESPACE) return;
    lstrcpyW(rename_path, item->target_path);
    /* the name as it is shown, and the rest of it */
    rename_ext[0] = 0;
    if (!wcsnicmp(file, item->display_name, len) && file[len] == '.') lstrcpyW(rename_ext, file + len);

    rename_font = create_label_font();
    hdc = GetDC(hwnd);
    item_layout(hdc, item, rename_font, TRUE, &icon_rc, &label_rc);
    ReleaseDC(hwnd, hdc);
    height = 20 * view_dpi() / USER_DEFAULT_SCREEN_DPI;
    rename_edit = CreateWindowExW(0, L"Edit", rename_ext[0] ? item->display_name : file,
                                  WS_CHILD | WS_BORDER | WS_VISIBLE | ES_AUTOHSCROLL | ES_CENTER,
                                  item->bounds.left - g_desktop_view.origin.x, label_rc.top - g_desktop_view.origin.y,
                                  g_desktop_view.grid_cx, height, hwnd, NULL, explorer_hInstance, NULL);
    if (!rename_edit)
    {
        DeleteObject(rename_font);
        return;
    }
    rename_edit_proc = (WNDPROC)SetWindowLongPtrW(rename_edit, GWLP_WNDPROC, (LONG_PTR)rename_proc);
    SendMessageW(rename_edit, WM_SETFONT, (WPARAM)rename_font, FALSE);
    SendMessageW(rename_edit, EM_LIMITTEXT, MAX_PATH - 1, 0);
    SendMessageW(rename_edit, EM_SETSEL, 0, -1);
    SetFocus(rename_edit);
}

static IContextMenu3 *item_menu;   /* while it is open */

/* The menu that a folder window shows for the selected files. FALSE: the shell gives none, or its folder does not answer. */
static BOOL show_shell_item_menu(HWND hwnd, DESKTOP_ITEM *item, POINT pt)
{
    CMINVOKECOMMANDINFOEX info = { sizeof(info), CMIC_MASK_UNICODE, hwnd };
    WCHAR verb[32] = {0}, folder[MAX_PATH];
    DESKTOP_ITEM copy = *item;   /* a refresh while the menu is open makes the items anew */
    char folderA[MAX_PATH];
    IContextMenu *menu;
    HMENU popup;
    int i, count = 0;
    UINT cmd;

    if (!desktop_path_answers(item->target_path, FALSE) ||
        FAILED(get_items_object(hwnd, item, &IID_IContextMenu, (void **)&menu))) return FALSE;
    popup = CreatePopupMenu();
    if (FAILED(IContextMenu_QueryContextMenu(menu, popup, 0, 1, 0x7fff, CMF_NORMAL)) || !GetMenuItemCount(popup))
    {
        DestroyMenu(popup);
        IContextMenu_Release(menu);
        return FALSE;
    }
    for (i = 0; i < g_desktop_view.item_count; i++) count += g_desktop_view.items[i]->selected;

    if (FAILED(IContextMenu_QueryInterface(menu, &IID_IContextMenu3, (void **)&item_menu))) item_menu = NULL;
    SetForegroundWindow(hwnd);
    g_desktop_view.menu_open = TRUE;
    cmd = TrackPopupMenu(popup, TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, NULL);
    g_desktop_view.menu_open = FALSE;
    if (item_menu) IContextMenu3_Release(item_menu);
    item_menu = NULL;

    if (cmd && g_desktop_view.hwnd == hwnd)
    {
        if (FAILED(IContextMenu_GetCommandString(menu, cmd - 1, GCS_VERBW, NULL, (char *)verb, ARRAY_SIZE(verb)))) verb[0] = 0;
        /* these the desktop does itself: they do not make it wait for a folder that does not answer, or change its icons */
        if (!wcscmp(verb, L"open") && count == 1) execute_item(&copy);
        else if (!wcscmp(verb, L"delete")) delete_selected_items(hwnd);
        else if (!wcscmp(verb, L"rename")) begin_rename(hwnd, &copy);
        else if (!wcscmp(verb, L"properties") && count == 1) SHObjectProperties(hwnd, SHOP_FILEPATH, copy.target_path, NULL);
        else
        {
            lstrcpynW(folder, copy.target_path, ARRAY_SIZE(folder));
            PathRemoveFileSpecW(folder);
            WideCharToMultiByte(CP_ACP, 0, folder, -1, folderA, ARRAY_SIZE(folderA), NULL, NULL);
            info.lpVerb = MAKEINTRESOURCEA(cmd - 1);
            info.lpVerbW = MAKEINTRESOURCEW(cmd - 1);
            info.lpDirectory = folderA;
            info.lpDirectoryW = folder;
            info.nShow = SW_SHOWNORMAL;
            IContextMenu_InvokeCommand(menu, (CMINVOKECOMMANDINFO *)&info);
        }
    }
    DestroyMenu(popup);
    IContextMenu_Release(menu);
    return TRUE;
}

static void show_item_context_menu(HWND hwnd, DESKTOP_ITEM *item, POINT pt)
{
    HMENU hMenu = CreatePopupMenu();
    BOOL is_my_computer = item->csidl == CSIDL_DRIVES;
    BOOL is_my_network = item->csidl == CSIDL_NETWORK;
    BOOL is_recycle_bin = item->csidl == CSIDL_BITBUCKET;
    BOOL is_namespace = (item->type == DESKTOP_ITEM_NAMESPACE);
    DESKTOP_ITEM copy = *item;   /* a refresh while the menu is open makes the items anew */
    UINT cmd;

    if (!is_namespace && show_shell_item_menu(hwnd, item, pt))
    {
        DestroyMenu(hMenu);
        return;
    }
    AppendMenuW(hMenu, MF_STRING | MF_DEFAULT, IDM_ITEM_OPEN, L"&Open");
    if (item->type == DESKTOP_ITEM_FOLDER || (is_namespace && item->csidl != CSIDL_INTERNET))
        AppendMenuW(hMenu, MF_STRING, IDM_ITEM_EXPLORE, L"&Explore");
    if ((item->type == DESKTOP_ITEM_FOLDER || item->csidl == CSIDL_PERSONAL || is_my_computer) && !shell_restricted(L"NoFind"))
        AppendMenuW(hMenu, MF_STRING, IDM_ITEM_SEARCH, L"&Search...");

    if (is_my_computer)
    {
        AppendMenuW(hMenu, MF_STRING, IDM_ITEM_MANAGE, L"&Manage");
    }
    else if (is_recycle_bin)
    {
        AppendMenuW(hMenu, MF_STRING, IDM_ITEM_EMPTY_RECYCLE, L"&Empty Recycle Bin");
    }
    else if (!is_namespace)
    {
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(hMenu, MF_STRING, IDM_ITEM_DELETE, L"&Delete");
    }

    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, IDM_ITEM_PROPERTIES, L"P&roperties");

    SetForegroundWindow(hwnd);
    g_desktop_view.menu_open = TRUE;
    cmd = TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD,
                         pt.x, pt.y, 0, hwnd, NULL);
    g_desktop_view.menu_open = FALSE;
    DestroyMenu(hMenu);
    if (g_desktop_view.hwnd != hwnd) return;
    item = &copy;

    switch (cmd)
    {
    case IDM_ITEM_EXPLORE:
        /* the folder with the Folders pane */
        if (is_namespace) shellfolder_open(item->csidl, TRUE);
        else
        {
            WCHAR param[MAX_PATH + 8];
            swprintf(param, ARRAY_SIZE(param), L"/e,%s", item->target_path);
            ShellExecuteW(NULL, L"open", L"explorer.exe", param, NULL, SW_SHOWNORMAL);
        }
        break;
    case IDM_ITEM_SEARCH:
        if (is_namespace) startmenu_search_folder(item->csidl);
        else
        {
            /* (not SHFindFiles: the folder can be on a computer that does not answer, and the desktop would wait for it) */
            WCHAR param[ARRAY_SIZE(FIND_FOLDER_PATH) + MAX_PATH + 3];
            swprintf(param, ARRAY_SIZE(param), L"%s,\"%s\"", FIND_FOLDER_PATH, item->target_path);
            ShellExecuteW(NULL, L"open", L"explorer.exe", param, NULL, SW_SHOWNORMAL);
        }
        break;
    case IDM_ITEM_OPEN:
        execute_item(item);
        break;
    case IDM_ITEM_MANAGE:
        ShellExecuteW(NULL, L"open", L"compmgmt.msc", NULL, NULL, SW_SHOWNORMAL);
        break;
    case IDM_ITEM_EMPTY_RECYCLE:
        SHEmptyRecycleBinW(hwnd, NULL, 0);
        break;
    case IDM_ITEM_DELETE:
        /* the icon the menu was opened for, whatever is selected by now */
        if (item->type != DESKTOP_ITEM_NAMESPACE && item->target_path[0]) delete_file(hwnd, item->target_path);
        if (g_desktop_view.hwnd == hwnd) desktop_view_refresh();
        break;
    case IDM_ITEM_PROPERTIES:
        if (is_my_computer)
            ShellExecuteW(NULL, L"open", L"control.exe", L"sysdm.cpl", NULL, SW_SHOWNORMAL);
        else if (is_my_network)
            ShellExecuteW(NULL, L"open", L"control.exe", L"ncpa.cpl", NULL, SW_SHOWNORMAL);
        else if (is_recycle_bin)
            SHObjectProperties(hwnd, SHOP_FILEPATH, L"::{645FF040-5081-101B-9F08-00AA002F954E}", NULL);
        else
            SHObjectProperties(hwnd, SHOP_FILEPATH, item->target_path, NULL);
        break;
    }
}

/* The icons are not made anew under the user's hand: a drag would end. Who asks sets a timer and looks again. */
static BOOL user_is_busy(void)
{
    return g_desktop_view.drag_active || g_desktop_view.marquee_active || g_desktop_view.menu_open || rename_edit;
}

/* Ctrl for a shortcut; with Alt it is AltGr, which types a character */
static BOOL ctrl_down(void)
{
    return GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0;
}

static LRESULT CALLBACK desktop_view_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_WINDOWPOSCHANGING:
        /* The focusable desktop surface must remain behind application windows. */
        if (!(((WINDOWPOS *)lparam)->flags & SWP_NOZORDER))
            ((WINDOWPOS *)lparam)->hwndInsertAfter = HWND_BOTTOM;
        return 0;

    case WM_WINDOWPOSCHANGED:
        /* Activation can use SWP_NOSENDCHANGING and bypass the handler above.
         * Keep Win32 hit testing consistent with the compositor's desktop band
         * even when the desktop takes keyboard focus. */
        if (!(((WINDOWPOS *)lparam)->flags & SWP_NOZORDER) &&
            ((WINDOWPOS *)lparam)->hwndInsertAfter != HWND_BOTTOM)
            SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return 0;

    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        type_prefix[0] = 0;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_CHAR:
    {
        DWORD now = GetTickCount();
        int i, current = -1, length = lstrlenW(type_prefix), start;
        BOOL cycle;

        if (wparam < 32 || ctrl_down() || !icons_shown()) return 0;
        if (now - type_tick > 1000) length = 0;
        cycle = length == 1 && towupper(type_prefix[0]) == towupper((WCHAR)wparam);
        if (!cycle && length < ARRAY_SIZE(type_prefix) - 1) type_prefix[length++] = wparam;
        type_prefix[length] = 0;
        type_tick = now;
        for (i = 0; i < g_desktop_view.item_count; i++)
            if (g_desktop_view.items[i]->focused) current = i;
        start = (cycle || length == 1) ? current + 1 : max(current, 0);
        for (i = 0; i < g_desktop_view.item_count; i++)
        {
            int index = (start + i) % g_desktop_view.item_count, j;
            if (CompareStringOrdinal(g_desktop_view.items[index]->display_name, length,
                                     type_prefix, length, TRUE) != CSTR_EQUAL) continue;
            for (j = 0; j < g_desktop_view.item_count; j++)
                g_desktop_view.items[j]->selected = g_desktop_view.items[j]->focused = (j == index);
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        }
        return 0;
    }

    case WM_SETTINGCHANGE:
        if (wparam == SPI_SETWORKAREA) keep_items_visible();
        else if (wparam == SPI_SETDESKWALLPAPER) SendMessageW(GetDesktopWindow(), msg, wparam, 0);
        else if (wparam == 0 && (!lparam ||
             !wcsicmp((const WCHAR *)lparam, L"ShellState") ||
             !wcsicmp((const WCHAR *)lparam, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\IconUnderline")))
            desktop_view_refresh();
        else if (wparam == SPI_SETFONTSMOOTHING || wparam == SPI_SETFONTSMOOTHINGTYPE ||
                 wparam == SPI_SETFONTSMOOTHINGORIENTATION)
        {
            /* the default procedure lets win32u read the setting again (B320); then the labels are drawn with it */
            DefWindowProcW(hwnd, msg, wparam, lparam);
            InvalidateRect(hwnd, NULL, TRUE);
        }
        else if (wparam == SPI_SETICONMETRICS)
        {
            /* "Shell Icon Size" goes with it, and may be written only after this message */
            DefWindowProcW(hwnd, msg, wparam, lparam);
            PostMessageW(hwnd, WM_DESKTOP_CHANGED, 0, 0);
        }
        return 0;

    case WM_DESKTOP_CHANGED:
        if (!refresh_pending) refresh_pending = SetTimer(hwnd, IDT_DESKTOP_CHANGED, 300, NULL) != 0;
        return 0;

    case WM_DISPLAYCHANGE:
    {
        int w = LOWORD(lparam);
        int h = HIWORD(lparam);
        desktop_view_on_display_change(w, h);
        return 0;
    }

    case WM_DPICHANGED:
    {
        UINT dpi = HIWORD(wparam);
        int screen_w = GetSystemMetrics(SM_CXSCREEN);
        int screen_h = GetSystemMetrics(SM_CYSCREEN);

        if (dpi)
        {
            g_desktop_view.dpi = dpi;
            rescale_grid();
        }
        /* Desktop surface fills the screen from (0,0): take the screen size only, never the suggested position. */
        desktop_view_on_display_change(screen_w, screen_h);
        RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
        return 0;
    }

    case WM_SIZE:
    {
        int w = LOWORD(lparam);
        int h = HIWORD(lparam);
        if (w && h && (wparam == SIZE_RESTORED || wparam == SIZE_MAXIMIZED))
        {
            desktop_view_on_display_change(w, h);
        }
        return 0;
    }

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        desktop_view_paint(hdc, &ps.rcPaint);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_LBUTTONDOWN:
    {
        POINT pt = view_point(lparam);
        int i, hit_idx = -1;

        SetFocus(hwnd);
        SetCapture(hwnd);

        hit_idx = item_at(hwnd, pt);

        if (hit_idx != -1)
        {
            /* Several selected items stay so when one of them is pressed: they may be dragged. A click selects it alone (WM_LBUTTONUP). */
            BOOL keep = g_desktop_view.items[hit_idx]->selected, ctrl = (wparam & MK_CONTROL) != 0;

            for (i = 0; i < g_desktop_view.item_count; i++)
            {
                if (ctrl) g_desktop_view.items[i]->selected |= i == hit_idx;
                else if (!keep) g_desktop_view.items[i]->selected = i == hit_idx;
                g_desktop_view.items[i]->focused = i == hit_idx;
            }
            /* Ctrl takes a selected item out of the selection when the button goes up: until then it may be dragged, for a copy */
            g_desktop_view.deselect = keep && ctrl;

            begin_item_drag(hit_idx, pt, FALSE);
        }
        else
        {
            /* Empty area clicked: clear selections and start selection marquee */
            for (i = 0; i < g_desktop_view.item_count; i++)
                g_desktop_view.items[i]->selected = FALSE;

            g_desktop_view.marquee_active = TRUE;
            g_desktop_view.marquee_start = pt;
            g_desktop_view.marquee_current = pt;
            SetRectEmpty(&g_desktop_view.marquee_rect);
        }

        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_RBUTTONDOWN:
    {
        POINT pt = view_point(lparam);
        int i, hit = item_at(hwnd, pt);

        if (hit < 0 || g_desktop_view.drag_active || g_desktop_view.marquee_active) return 0;
        SetFocus(hwnd);
        if (!g_desktop_view.items[hit]->selected)
            for (i = 0; i < g_desktop_view.item_count; i++)
                g_desktop_view.items[i]->selected = g_desktop_view.items[i]->focused = (i == hit);
        SetCapture(hwnd);
        begin_item_drag(hit, pt, TRUE);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_MOUSEMOVE:
    {
        POINT pt = view_point(lparam);

        if (!g_desktop_view.tracking_leave)
        {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            g_desktop_view.tracking_leave = TrackMouseEvent(&tme);
        }

        if (g_desktop_view.drag_active && g_desktop_view.dragged_index >= 0 && g_desktop_view.dragged_index < g_desktop_view.item_count)
        {
            if (!g_desktop_view.drag_moved && (abs(pt.x - g_desktop_view.drag_start.x) >= GetSystemMetrics(SM_CXDRAG) ||
                                               abs(pt.y - g_desktop_view.drag_start.y) >= GetSystemMetrics(SM_CYDRAG)))
            {
                g_desktop_view.drag_moved = TRUE;
                ReleaseCapture();
                if (drag_selected_files(hwnd))   /* until the button is up */
                {
                    if (g_desktop_view.hwnd != hwnd) return 0;
                    desktop_view_return_dragged();
                    end_item_drag();
                    return 0;
                }
                SetCapture(hwnd);
            }
            if (g_desktop_view.drag_moved && !g_desktop_view.drag_right)
            {
                desktop_view_move_dragged(pt);
                SetCursor(LoadCursorW(NULL, over_desktop() ? (const WCHAR *)IDC_ARROW : (const WCHAR *)IDC_NO));
            }
        }
        else if (g_desktop_view.marquee_active)
        {
            int i;
            RECT old_rc = g_desktop_view.marquee_rect;

            g_desktop_view.marquee_current = pt;
            g_desktop_view.marquee_rect.left = min(g_desktop_view.marquee_start.x, pt.x);
            g_desktop_view.marquee_rect.top = min(g_desktop_view.marquee_start.y, pt.y);
            g_desktop_view.marquee_rect.right = max(g_desktop_view.marquee_start.x, pt.x);
            g_desktop_view.marquee_rect.bottom = max(g_desktop_view.marquee_start.y, pt.y);

            for (i = 0; i < g_desktop_view.item_count; i++)
            {
                RECT intersect;
                g_desktop_view.items[i]->selected =
                    IntersectRect(&intersect, &g_desktop_view.marquee_rect, &g_desktop_view.items[i]->bounds);
            }

            invalidate_screen_rect(&old_rc);
            invalidate_screen_rect(&g_desktop_view.marquee_rect);
        }
        else if (g_desktop_view.single_click)
        {
            int hit = item_at(hwnd, pt);
            if (hit != g_desktop_view.hover_index)
            {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE | TME_HOVER, hwnd, HOVER_DEFAULT };

                g_desktop_view.hover_index = hit;
                g_desktop_view.tracking_leave = TrackMouseEvent(&tme);
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    }

    case WM_MOUSEHOVER:
    {
        /* single click: the icon pointed at gets selected */
        POINT pt = view_point(lparam);
        int hit = item_at(hwnd, pt), i;

        if (!g_desktop_view.single_click || g_desktop_view.menu_open || hit < 0 || g_desktop_view.items[hit]->selected || g_desktop_view.drag_active ||
            g_desktop_view.marquee_active || (wparam & (MK_CONTROL | MK_SHIFT | MK_LBUTTON | MK_RBUTTON))) return 0;
        for (i = 0; i < g_desktop_view.item_count; i++)
            g_desktop_view.items[i]->selected = g_desktop_view.items[i]->focused = (i == hit);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_MOUSELEAVE:
        g_desktop_view.tracking_leave = FALSE;
        if (g_desktop_view.hover_index != -1)
        {
            g_desktop_view.hover_index = -1;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;

    case WM_RECYCLE_BIN_CHANGED:
    {
        PIDLIST_ABSOLUTE *pidls;
        LONG event;
        HANDLE lock = SHChangeNotification_Lock((HANDLE)wparam, (DWORD)lparam, &pidls, &event);
        if (lock) SHChangeNotification_Unlock(lock);
        recycle_reload = TRUE;
        start_recycle_query();
        if (user_is_busy()) SetTimer(hwnd, IDT_DESKTOP_FOLDERS, 50, NULL);
        else check_desktop_listings(0, FALSE);
        return 0;
    }

    case WM_TIMER:
        if (wparam == IDT_DESKTOP_CHANGED)
        {
            if (user_is_busy()) return 0;
            KillTimer(hwnd, IDT_DESKTOP_CHANGED);
            refresh_pending = FALSE;
            refresh_items(0);
            toolbars_refresh();   /* the Desktop toolbar shows the same */
            return 0;
        }
        if (wparam == IDT_DESKTOP_ACTIONS)
        {
            reap_desktop_actions(FALSE);
            return 0;
        }
        if (wparam == IDT_DESKTOP_WALLPAPER)
        {
            if (wallpaper_request.changed) read_wallpaper();
            else check_wallpaper(0);
            return 0;
        }
        if (wparam == IDT_DESKTOP_PICTURES)
        {
            check_desktop_pictures(0, FALSE);
            return 0;
        }
        if (wparam == IDT_DESKTOP_FOLDERS)
        {
            if (!user_is_busy()) check_desktop_listings(0, FALSE);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);

    case WM_INITMENUPOPUP:
    case WM_DRAWITEM:
    case WM_MEASUREITEM:
    case WM_MENUCHAR:
    {
        LRESULT result = 0;

        /* the shell's own submenus, such as Open With */
        if (item_menu && SUCCEEDED(IContextMenu3_HandleMenuMsg2(item_menu, msg, wparam, lparam, &result))) return result;
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    case WM_DESTROY:
        desktop_drag_revoke(hwnd);
        forget_expected_files();
        end_rename(FALSE);
        reap_desktop_actions(TRUE);
        KillTimer(hwnd, IDT_DESKTOP_WALLPAPER);
        drop_wallpaper_request();
        if (g_desktop_view.hbm_wallpaper) DeleteObject(g_desktop_view.hbm_wallpaper);
        g_desktop_view.hbm_wallpaper = NULL;
        KillTimer(hwnd, IDT_DESKTOP_FOLDERS);
        clear_desktop_folder(&desktop_folders[0]);
        clear_desktop_folder(&desktop_folders[1]);
        path_job_release(recycle_job);
        recycle_job = NULL;
        recycle_result = NULL;
        recycle_reload = FALSE;
        if (recycle_bin_notify) SHChangeNotifyDeregister(recycle_bin_notify);
        recycle_bin_notify = 0;
        if (desktop_notify) SHChangeNotifyDeregister(desktop_notify);
        desktop_notify = 0;
        KillTimer(hwnd, IDT_DESKTOP_CHANGED);
        refresh_pending = FALSE;
        KillTimer(hwnd, IDT_DESKTOP_PICTURES);
        free_all_items();
        desktop_pictures_stop();
        g_desktop_view.hwnd = NULL;
        return 0;

    case WM_WEX_POLICY:
    {
        /* A policy refresh has been applied (RegisterGPNotification, see restrictions.c): the desktop is built again
         * with its restrictions, and the taskbar reads its own. */
        HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);

        desktop_view_refresh();
        if (tray) SendMessageW(tray, WM_SETTINGCHANGE, 0, 0);   /* it cannot be posted */
        return 0;
    }

    case WM_LBUTTONUP:
    {
        int clicked_idx = -1;

        ReleaseCapture();

        if (g_desktop_view.drag_active)
        {
            DESKTOP_ITEM *clicked = NULL;

            clicked_idx = g_desktop_view.dragged_index;
            if (clicked_idx >= 0 && clicked_idx < g_desktop_view.item_count)
            {
                if (g_desktop_view.drag_moved)
                {
                    if (over_desktop()) desktop_view_put_dragged();
                    else desktop_view_return_dragged();
                    SetCursor(LoadCursorW(NULL, (const WCHAR *)IDC_ARROW));
                }
                else if (!(wparam & (MK_CONTROL | MK_SHIFT)))
                {
                    /* a click, not a drag: only this one is selected now */
                    int i;

                    for (i = 0; i < g_desktop_view.item_count; i++) g_desktop_view.items[i]->selected = (i == clicked_idx);
                    InvalidateRect(hwnd, NULL, FALSE);
                    if (g_desktop_view.single_click) clicked = g_desktop_view.items[clicked_idx];
                }
                else if (g_desktop_view.deselect)
                {
                    g_desktop_view.items[clicked_idx]->selected = FALSE;
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            end_item_drag();
            if (clicked)
            {
                DESKTOP_ITEM copy = *clicked;
                execute_item(&copy);
                return 0;
            }
        }

        if (g_desktop_view.marquee_active)
        {
            g_desktop_view.marquee_active = FALSE;
            invalidate_screen_rect(&g_desktop_view.marquee_rect);
            SetRectEmpty(&g_desktop_view.marquee_rect);
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK:
    {
        POINT pt = view_point(lparam);
        int i;

        if (g_desktop_view.single_click) return 0;
        i = item_at(hwnd, pt);
        if (i >= 0)
        {
            DESKTOP_ITEM copy = *g_desktop_view.items[i];
            execute_item(&copy);
        }
        return 0;
    }

    case WM_RBUTTONUP:
    {
        POINT pt = view_point(lparam);
        int i, hit_idx = -1;

        if (g_desktop_view.drag_active && g_desktop_view.drag_right)
        {
            BOOL moved = g_desktop_view.drag_moved;

            ReleaseCapture();
            end_item_drag();
            if (moved) return 0;   /* the special folders have no menu for that */
        }
        SetFocus(hwnd);

        hit_idx = item_at(hwnd, pt);

        /* Group Policy "Remove the shortcut menu of folders": the desktop has none either (the item is still selected) */
        if (hit_idx != -1 && shell_restricted(L"NoViewContextMenu"))
        {
            for (i = 0; i < g_desktop_view.item_count; i++)
                g_desktop_view.items[i]->selected = g_desktop_view.items[i]->focused = (i == hit_idx);
            InvalidateRect(hwnd, NULL, FALSE);
        }
        else if (hit_idx != -1)
        {
            /* the menu is for all that is selected when it is opened on one of them */
            BOOL keep = g_desktop_view.items[hit_idx]->selected;

            for (i = 0; i < g_desktop_view.item_count; i++)
            {
                g_desktop_view.items[i]->focused = i == hit_idx;
                if (!keep) g_desktop_view.items[i]->selected = i == hit_idx;
            }
            InvalidateRect(hwnd, NULL, FALSE);
            show_item_context_menu(hwnd, g_desktop_view.items[hit_idx], pt);
        }
        else if (!shell_restricted(L"NoViewContextMenu"))
        {
            show_desktop_context_menu(hwnd, pt);
        }
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDM_REFRESH:
            desktop_view_refresh();
            break;
        case IDM_ARRANGE_NAME:
            arrange_items(ARRANGE_NAME);
            break;
        case IDM_ARRANGE_SIZE:
            arrange_items(ARRANGE_SIZE);
            break;
        case IDM_ARRANGE_TYPE:
            arrange_items(ARRANGE_TYPE);
            break;
        case IDM_ARRANGE_MODIFIED:
            arrange_items(ARRANGE_MODIFIED);
            break;
        case IDM_ARRANGE_AUTO:
            g_desktop_view.auto_arrange = !g_desktop_view.auto_arrange;
            desktop_save_settings();
            if (g_desktop_view.auto_arrange)
            {
                desktop_view_auto_arrange();
                save_positions();
            }
            break;
        case IDM_ALIGN_TO_GRID:
            g_desktop_view.align_to_grid = !g_desktop_view.align_to_grid;
            desktop_save_settings();
            if (g_desktop_view.align_to_grid)
            {
                desktop_view_align_to_grid();
                save_positions();
            }
            break;
        case IDM_SHOW_ICONS:
            g_desktop_view.show_desktop_icons = !g_desktop_view.show_desktop_icons;
            desktop_save_settings();
            InvalidateRect(hwnd, NULL, TRUE);
            break;
        case IDM_LINE_UP:
            desktop_view_align_to_grid();
            save_positions();
            break;
        case IDM_PASTE:
            if (clipboard_can_paste()) paste_from_clipboard(hwnd, FALSE);
            break;
        case IDM_UNDO:
            desktop_undo(hwnd, NULL, 0);
            break;
        case IDM_PASTE_SHORTCUT:
            if (clipboard_can_paste()) paste_from_clipboard(hwnd, TRUE);
            break;
        case IDM_NEW_FOLDER:
        {
            WCHAR desktop_dir[MAX_PATH];
            if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desktop_dir) == S_OK)
            {
                WCHAR new_path[MAX_PATH];
                int idx = 1;
                swprintf(new_path, ARRAY_SIZE(new_path), L"%s\\New Folder", desktop_dir);
                while (GetFileAttributesW(new_path) != INVALID_FILE_ATTRIBUTES)
                {
                    idx++;
                    swprintf(new_path, ARRAY_SIZE(new_path), L"%s\\New Folder (%d)", desktop_dir, idx);
                }
                CreateDirectoryW(new_path, NULL);
                desktop_view_refresh();
            }
            break;
        }
        case IDM_NEW_TEXT:
        {
            WCHAR desktop_dir[MAX_PATH];
            if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desktop_dir) == S_OK)
            {
                WCHAR new_path[MAX_PATH];
                HANDLE hFile;
                int idx = 1;
                swprintf(new_path, ARRAY_SIZE(new_path), L"%s\\New Text Document.txt", desktop_dir);
                while (GetFileAttributesW(new_path) != INVALID_FILE_ATTRIBUTES)
                {
                    idx++;
                    swprintf(new_path, ARRAY_SIZE(new_path), L"%s\\New Text Document (%d).txt", desktop_dir, idx);
                }
                hFile = CreateFileW(new_path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
                if (hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
                desktop_view_refresh();
            }
            break;
        }
        case IDM_NEW_SHORTCUT:
        {
            WCHAR desktop_dir[MAX_PATH], param[MAX_PATH + 40];
            if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desktop_dir) == S_OK)
            {
                swprintf(param, ARRAY_SIZE(param), L"appwiz.cpl,NewLinkHere %s", desktop_dir);
                ShellExecuteW(NULL, L"open", L"rundll32.exe", param, NULL, SW_SHOWNORMAL);
            }
            break;
        }
        case IDM_PROPERTIES:
            ShellExecuteW(NULL, L"open", L"control.exe", L"desk.cpl", NULL, SW_SHOWNORMAL);
            break;
        }
        return 0;

    case WM_KEYDOWN:
    {
        int i;
        /* icons that are not shown are not opened or deleted either */
        if (!icons_shown() && wparam != VK_F3 && wparam != VK_F5 &&
            !(wparam == 'V' && ctrl_down()))
            return DefWindowProcW(hwnd, msg, wparam, lparam);
        switch (wparam)
        {
        case VK_F3:
            if (shell_restricted(L"NoFind")) break;
            ShellExecuteW(NULL, L"open", L"explorer.exe", L"::{E17D4FC0-5564-11D1-83F2-00A0C90DC849}", NULL, SW_SHOWNORMAL);
            break;
        case VK_RETURN:
            for (i = 0; i < g_desktop_view.item_count; i++)
            {
                if (g_desktop_view.items[i]->selected)
                {
                    DESKTOP_ITEM copy = *g_desktop_view.items[i];
                    execute_item(&copy);
                    break;
                }
            }
            return 0;

        case VK_DELETE:
            delete_selected_items(hwnd);
            return 0;

        case VK_F5:
            desktop_view_refresh();
            return 0;

        case 'A':
            if (ctrl_down())
            {
                for (i = 0; i < g_desktop_view.item_count; i++)
                    g_desktop_view.items[i]->selected = TRUE;
                InvalidateRect(hwnd, NULL, FALSE);
                return 0;
            }
            break;

        case 'C':
        case 'X':
            if (ctrl_down())
            {
                invoke_item_verb(hwnd, wparam == 'C' ? "copy" : "cut");
                return 0;
            }
            break;

        case VK_F2:
            for (i = 0; i < g_desktop_view.item_count; i++)
                if (g_desktop_view.items[i]->selected) break;
            if (i < g_desktop_view.item_count) begin_rename(hwnd, g_desktop_view.items[i]);
            return 0;

        case 'Z':
            if (ctrl_down())
            {
                desktop_undo(hwnd, NULL, 0);
                return 0;
            }
            break;

        case 'V':
            if (ctrl_down())
            {
                if (clipboard_can_paste()) paste_from_clipboard(hwnd, FALSE);
                return 0;
            }
            break;

        case VK_UP:
        case VK_DOWN:
        case VK_LEFT:
        case VK_RIGHT:
        {
            int current_idx = -1;
            int new_idx = -1;
            for (i = 0; i < g_desktop_view.item_count; i++)
            {
                if (g_desktop_view.items[i]->selected)
                {
                    current_idx = i;
                    break;
                }
            }

            if (current_idx == -1)
            {
                new_idx = 0;
            }
            else
            {
                if (wparam == VK_DOWN || wparam == VK_RIGHT)
                    new_idx = min(current_idx + 1, g_desktop_view.item_count - 1);
                else
                    new_idx = max(current_idx - 1, 0);
            }

            if (new_idx >= 0 && new_idx < g_desktop_view.item_count)
            {
                for (i = 0; i < g_desktop_view.item_count; i++)
                    g_desktop_view.items[i]->selected = g_desktop_view.items[i]->focused = (i == new_idx);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    case WM_ERASEBKGND:
        return 1; /* Handled in WM_PAINT double-buffering */

    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

/* Programs that read the printers in the registry or win.ini, without a call into winspool, need them listed there. The first call of
 * winspool that wants printers does it otherwise, so nothing waits for CUPS here, and a machine without it is done at once. */
static DWORD CALLBACK list_printers(void *arg)
{
    BOOL (CDECL *sync_printers)(void);
    HMODULE winspool;
    int i;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    if (!(winspool = LoadLibraryW(L"winspool.drv"))) return 0;
    if ((sync_printers = (void *)GetProcAddress(winspool, "__wine_cups_sync_printers")))
        for (i = 0; !sync_printers() && i < 2; i++) Sleep(31000);   /* winspool asks again after 30 s at the earliest */
    FreeLibrary(winspool);
    return 0;
}

HWND desktop_view_create(HWND parent_desktop, int width, int height)
{
    USEROBJECTFLAGS uof;
    WNDCLASSW wc;
    RECT view;

    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Wine\\ShellUndo");   /* shell32's undo.c: an undo ends with the shell, as on Windows */
    memset(&g_desktop_view, 0, sizeof(g_desktop_view));
    g_desktop_view.host_monitors = GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_FLAGS, &uof,
                                                             sizeof(uof), NULL) && (uof.dwFlags & DF_WINE_HOST_MONITORS) &&
                                   (uof.dwFlags & DF_WINE_VIRTUAL_DESKTOP); /* on Wayland the view stays on the primary output */
    get_view_rect(&view, width, height);
    g_desktop_view.origin.x = view.left;
    g_desktop_view.origin.y = view.top;
    g_desktop_view.parent_desktop = parent_desktop;
    measure_grid();
    g_desktop_view.align_to_grid = TRUE;
    g_desktop_view.show_desktop_icons = TRUE;

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = desktop_view_proc;
    wc.hInstance = explorer_hInstance;
    wc.lpszClassName = DESKTOP_VIEW_CLASS;
    wc.hCursor = LoadCursorW(NULL, (const WCHAR *)IDC_ARROW);
    wc.style = CS_DBLCLKS;
    RegisterClassW(&wc);

    /* Wine cannot focus a child directly under its special desktop window. */
    g_desktop_view.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, DESKTOP_VIEW_CLASS, NULL,
                                          WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                          view.left, view.top, view.right - view.left, view.bottom - view.top,
                                          parent_desktop, NULL, wc.hInstance, NULL);

    /* waylanddpi: start at the DPI of the view's monitor; WM_DPICHANGED follows changes */
    if (g_desktop_view.hwnd && wex_dpi_switch()) g_desktop_view.dpi = GetDpiForWindow(g_desktop_view.hwnd);
    measure_grid();

    if (g_desktop_view.hwnd)
    {
        LPITEMIDLIST bitbucket, desktop;
        HANDLE watcher;

        desktop_drag_register(g_desktop_view.hwnd);
        if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_BITBUCKET, &bitbucket)))
        {
            SHChangeNotifyEntry entry = { bitbucket, TRUE };
            recycle_bin_notify = SHChangeNotifyRegister(g_desktop_view.hwnd,
                SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
                SHCNE_ALLEVENTS, WM_RECYCLE_BIN_CHANGED, 1, &entry);
            ILFree(bitbucket);
        }
        if (!recycle_bin_notify) WARN("Could not watch Recycle Bin changes\n");
        /* what this process reports itself; watch_desktop sees what the others do */
        if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_DESKTOP, &desktop)))
        {
            SHChangeNotifyEntry entry = { desktop, FALSE };
            desktop_notify = SHChangeNotifyRegister(g_desktop_view.hwnd, SHCNRF_ShellLevel | SHCNRF_InterruptLevel,
                                                    SHCNE_UPDATEDIR | SHCNE_ASSOCCHANGED, WM_DESKTOP_CHANGED, 1, &entry);
            ILFree(desktop);
        }
        if (!watch_again) watch_again = CreateEventW(NULL, FALSE, FALSE, NULL);
        if ((watcher = CreateThread(NULL, 0, watch_desktop, g_desktop_view.hwnd, 0, NULL))) CloseHandle(watcher);
        SetPropW(g_desktop_view.hwnd, WEX_WAYLAND_ROLE_PROP, (HANDLE)WEX_WAYLAND_DESKTOP);
        shell_restrictions_watch(g_desktop_view.hwnd, WM_WEX_POLICY);
        SetWindowPos(g_desktop_view.hwnd, HWND_BOTTOM, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        /* A shell started again (B120) must not take the activation, and with it the keyboard focus, from a program
         * that ran across the restart (B124); at the first logon nothing else is in front and the desktop is active,
         * as on XP, so that the arrow keys, F2, Enter and Shift+F10 work on the icons at once. */
        {
            HWND fg = GetForegroundWindow();
            DWORD pid = 0;

            if (fg) GetWindowThreadProcessId(fg, &pid);
            ShowWindow(g_desktop_view.hwnd, (fg && pid != GetCurrentProcessId() && IsWindowVisible(fg) &&
                                             fg != GetDesktopWindow()) ? SW_SHOWNA : SW_SHOW);
        }
    }

    /* A cold icon cache may take longer than a refresh. Give the first
     * paint a longer but bounded chance to contain all the local icons. */
    refresh_desktop(1000);
    if (g_desktop_view.hwnd)
    {
        static LONG listed;
        HANDLE thread;

        if (!InterlockedExchange(&listed, 1) && (thread = CreateThread(NULL, 0, list_printers, NULL, 0, NULL))) CloseHandle(thread);
    }
    return g_desktop_view.hwnd;
}

void desktop_view_destroy(void)
{
    if (g_desktop_view.hwnd) DestroyWindow(g_desktop_view.hwnd);
}

HWND desktop_view_get_hwnd(void)
{
    return g_desktop_view.hwnd;
}
