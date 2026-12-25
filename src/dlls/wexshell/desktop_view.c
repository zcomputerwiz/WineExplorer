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
#include <shellapi.h>
#include <shlwapi.h>
#include <commctrl.h>

#include "wine/debug.h"
#include "resource.h"
#include "restrictions.h"
#include "wextheme.h"
#include <wincodec.h>
#include "desktop_view.h"
#include "linux_windows.h"
#include "path_job.h"
#include "shellfolders.h"
#include "shellres.h"
#include "wexwlan.h"

#include "module.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define DESKTOP_VIEW_CLASS L"SHELLDLL_DefView"
#define WM_RECYCLE_BIN_CHANGED (WM_APP + 61)
#define IDT_DESKTOP_FOLDERS 1
#define IDT_DESKTOP_WALLPAPER 2
#define IDT_DESKTOP_ACTIONS 3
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

static DESKTOP_VIEW g_desktop_view;

static void request_wallpaper(const WCHAR *path, int style);
static WCHAR type_prefix[MAX_PATH];
static DWORD type_tick;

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

/* the monitor of an item, by the middle of its cell */
static void get_item_monitor(const DESKTOP_ITEM *item, MONITORINFO *info)
{
    POINT pt = { item->pos.x + g_desktop_view.grid_cx / 2, item->pos.y + g_desktop_view.grid_cy / 2 };

    info->cbSize = sizeof(*info);
    if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), info)) return;
    SetRect(&info->rcMonitor, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    info->rcWork = info->rcMonitor;
}

static void update_item_bounds(DESKTOP_ITEM *item, int grid_cx, int grid_cy)
{
    item->bounds.left = item->pos.x;
    item->bounds.top = item->pos.y;
    item->bounds.right = item->pos.x + grid_cx;
    item->bounds.bottom = item->pos.y + grid_cy;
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

static void free_all_items(void)
{
    int i;
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        if (g_desktop_view.items[i])
        {
            if (g_desktop_view.items[i]->icon)
                DestroyIcon(g_desktop_view.items[i]->icon);
            free(g_desktop_view.items[i]);
        }
    }
    free(g_desktop_view.items);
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
    HICON icon;
};

struct desktop_listing
{
    WCHAR path[MAX_PATH];
    struct desktop_entry *entries;
    size_t count;
    BOOL show_hidden, show_super_hidden, complete;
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
    size_t i;

    if (!list) return;
    for (i = 0; i < list->count; i++)
        if (list->entries[i].icon) DestroyIcon(list->entries[i].icon);
    free(list->entries);
    free(list);
}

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
        list->complete = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        return;
    }

    do
    {
        WCHAR full_path[MAX_PATH];
        struct desktop_entry *entry;
        SHFILEINFOW sfi;
        BOOL is_hidden = (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
        BOOL is_super_hidden = is_hidden && (fd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) != 0;

        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..") || !wcscmp(fd.cFileName, L"desktop.ini"))
            continue;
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
        SHGetFileInfoW(full_path, fd.dwFileAttributes, &sfi, sizeof(sfi),
                       SHGFI_ICON | SHGFI_LARGEICON | SHGFI_DISPLAYNAME);

        lstrcpynW(entry->path, full_path, MAX_PATH);
        lstrcpynW(entry->name, sfi.szDisplayName[0] ? sfi.szDisplayName : fd.cFileName, MAX_PATH);
        entry->icon = sfi.hIcon;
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

static int g_rb_full = -1;
static ULONG recycle_bin_notify;
static struct path_job *recycle_job;
static int *recycle_result;
static BOOL recycle_reload;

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
    if (!g_desktop_view.host_monitors) return item->pos.x < GetSystemMetrics(SM_CXSCREEN);
    get_item_monitor(item, &info);
    return PtInRect(&info.rcMonitor, middle);
}

/* After a refresh the icons are where the user has put them, and still selected; new ones take the first free places. */
static void restore_positions(DESKTOP_ITEM **old, int old_count)
{
    int i, j, row = 0, col = 0;
    BOOL *placed = calloc(g_desktop_view.item_count + 1, sizeof(*placed));

    if (!placed) return;
    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];

        for (j = 0; j < old_count && !same_item(item, old[j]); j++) {}
        if (j == old_count) continue;
        item->selected = old[j]->selected;
        item->focused = old[j]->focused;
        if (!position_is_visible(old[j])) continue;
        item->pos = old[j]->pos;
        item->base = old[j]->base;
        item->grid_x = old[j]->grid_x;
        item->grid_y = old[j]->grid_y;
        update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
        placed[i] = TRUE;
    }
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
            if (j == g_desktop_view.item_count) break;
        }
        item->grid_x = col;
        item->grid_y = row;
        item->pos.x = col * g_desktop_view.grid_cx;
        item->pos.y = row * g_desktop_view.grid_cy;
        update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
        placed[i] = TRUE;
    }
    free(placed);
}

static void show_desktop_listings(void)
{
    DESKTOP_ITEM **old_items;
    int row = 0, col = 0, old_count, i;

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
        const struct desktop_listing *list = desktop_folders[i].visible;
        size_t j;
        if (!list) continue;
        for (j = 0; j < list->count; ++j)
        {
            const struct desktop_entry *entry = &list->entries[j];
            if (add_desktop_item(entry->type, entry->name, entry->path,
                                 entry->icon ? CopyIcon(entry->icon) : NULL, col, row))
            {
                TRACE("Published Desktop item %s\n", debugstr_w(entry->path));
                next_cell(&row, &col);
            }
        }
    }

    if (old_count && !g_desktop_view.auto_arrange && g_desktop_view.placed_cx == g_desktop_view.grid_cx && g_desktop_view.placed_cy == g_desktop_view.grid_cy)
        restore_positions(old_items, old_count);
    g_desktop_view.placed_cx = g_desktop_view.grid_cx;
    g_desktop_view.placed_cy = g_desktop_view.grid_cy;
    for (i = 0; i < old_count; i++)
    {
        if (old_items[i]->icon) DestroyIcon(old_items[i]->icon);
        free(old_items[i]);
    }
    free(old_items);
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
    if (redraw) show_desktop_listings();
}

static void clear_desktop_folder(struct desktop_folder *folder)
{
    path_job_release(folder->job);
    free_listing(folder->visible);
    memset(folder, 0, sizeof(*folder));
}

static void refresh_desktop(DWORD listing_budget)
{
    static const int csidls[] = {CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_DESKTOPDIRECTORY};
    THEME_CONFIG config;
    unsigned int i;

    /* A plain Wine desktop does not have a shell view. */
    if (!g_desktop_view.hwnd || !g_desktop_view.grid_cy) return;
    desktop_load_click_settings();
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
    check_desktop_listings(listing_budget, TRUE);
    theme_refresh_wallpaper();
    theme_get_current(&config);
    request_wallpaper(config.wallpaper_path, config.wallpaper_style);
}

void desktop_view_refresh(void)
{
    refresh_desktop(50);
}

void desktop_view_auto_arrange(void)
{
    int i, row = 0, col = 0;
    int max_rows = rows_per_column();

    for (i = 0; i < g_desktop_view.item_count; i++)
    {
        DESKTOP_ITEM *item = g_desktop_view.items[i];
        item->grid_x = col;
        item->grid_y = row;
        item->base.x = item->base.y = 0;
        item->pos.x = col * g_desktop_view.grid_cx;
        item->pos.y = row * g_desktop_view.grid_cy;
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

/* The monitor of an item is gone or has become smaller: the item goes to the first free cell of the primary monitor. */
static void move_item_to_free_cell(DESKTOP_ITEM *item)
{
    int i, cell, rows = rows_per_column();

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
    for (i = 0; i < g_desktop_view.item_count; i++)
        if (!position_is_visible(g_desktop_view.items[i])) move_item_to_free_cell(g_desktop_view.items[i]);
    if (g_desktop_view.hwnd) InvalidateRect(g_desktop_view.hwnd, NULL, TRUE);
}

void desktop_view_on_display_change(int width, int height)
{
    int i;
    int max_x, max_y;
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

    max_x = max(10, width - g_desktop_view.grid_cx);
    max_y = max(10, height - g_desktop_view.grid_cy - 40);

    if (g_desktop_view.auto_arrange)
    {
        desktop_view_auto_arrange();
    }
    else
    {
        for (i = 0; i < g_desktop_view.item_count; i++)
        {
            DESKTOP_ITEM *item = g_desktop_view.items[i];
            if (g_desktop_view.host_monitors)
            {
                if (!position_is_visible(item)) move_item_to_free_cell(item);
                continue;
            }
            if (item->pos.x > max_x) item->pos.x = max_x;
            if (item->pos.y > max_y) item->pos.y = max_y;
            update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
        }
        if (g_desktop_view.hwnd)
            InvalidateRect(g_desktop_view.hwnd, NULL, TRUE);
    }
}

/* Decode any picture format (JPEG, PNG, GIF ...) with the imaging component */
static HBITMAP load_picture(const WCHAR *path)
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
    if (!result->bitmap) result->bitmap = load_picture(result->path);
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

/* Safe Mode (docs/SAFE_MODE_WORKORDER.md C1): SM_CLEANBOOT once Wine reports it (B2), otherwise the session's
 * WEXMODE (scripts/wine-explorer-session.sh) */
BOOL desktop_view_safe_mode(void)
{
    WCHAR mode[16];

    if (GetSystemMetrics(SM_CLEANBOOT)) return TRUE;
    if (!GetEnvironmentVariableW(L"WEXMODE", mode, ARRAY_SIZE(mode))) return FALSE;
    return !wcscmp(mode, L"safe") || !wcscmp(mode, L"safenet");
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
    if (g_desktop_view.dpi
            ? SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, g_desktop_view.dpi)
            : SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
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

    if (desktop_view_safe_mode())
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

/* Icon and label rectangles of an item; the label is as wide as its (wrapped) text */
static void item_layout(HDC hdc, DESKTOP_ITEM *item, HFONT font, BOOL full_text, RECT *icon_rc, RECT *label_rc)
{
    int cell = g_desktop_view.grid_cx, size = g_desktop_view.icon_size, lines;
    RECT avail, calc;
    HFONT old = SelectObject(hdc, font);
    TEXTMETRICW tm;

    GetTextMetricsW(hdc, &tm);
    icon_rc->left = item->pos.x + (cell - size) / 2;
    icon_rc->top = item->pos.y + 4;
    icon_rc->right = icon_rc->left + size;
    icon_rc->bottom = icon_rc->top + size;

    SetRect(&avail, item->pos.x + 3, icon_rc->bottom + 4, item->pos.x + cell - 3, 0);
    avail.bottom = avail.top + 1000;
    calc = avail;
    DrawTextW(hdc, item->display_name, -1, &calc, DT_CALCRECT | DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
    lines = full_text ? 100 : 2;
    if (calc.bottom - calc.top > lines * tm.tmHeight) calc.bottom = calc.top + lines * tm.tmHeight;
    {
        int w = calc.right - calc.left;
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

    DrawIconEx(hdc, x, y, icon, size, size, 0, NULL, DI_NORMAL);
    if (!GetIconInfo(icon, &info)) return;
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
}

static void draw_desktop_item(HDC hdc, DESKTOP_ITEM *item, HFONT font, HFONT underline_font, BOOL hovered)
{
    RECT icon_rc, label_rc, text_rc;
    /* the selection is blue while no other window is active, gray otherwise */
    HWND fg = GetForegroundWindow();
    BOOL focus = !fg || GetAncestor(fg, GA_ROOT) == GetAncestor(g_desktop_view.hwnd, GA_ROOT);
    BOOL underline = g_desktop_view.single_click && underline_font &&
                     (g_desktop_view.underline_mode == 0 || hovered);
    HFONT old_font;

    item_layout(hdc, item, font, item->selected, &icon_rc, &label_rc);

    if (item->icon)
    {
        if (item->selected)
            draw_icon_tinted(hdc, item->icon, icon_rc.left, icon_rc.top, g_desktop_view.icon_size,
                             GetSysColor(focus ? COLOR_HIGHLIGHT : COLOR_BTNSHADOW));
        else
            DrawIconEx(hdc, icon_rc.left, icon_rc.top, item->icon, g_desktop_view.icon_size, g_desktop_view.icon_size,
                       0, NULL, DI_NORMAL);
    }

    old_font = SelectObject(hdc, underline ? underline_font : font);
    SetBkMode(hdc, TRANSPARENT);
    text_rc = label_rc;

    if (item->selected)
    {
        RECT back = label_rc;
        InflateRect(&back, 2, 1);
        FillRect(hdc, &back, GetSysColorBrush(focus ? COLOR_HIGHLIGHT : COLOR_BTNSHADOW));
        SetTextColor(hdc, GetSysColor(COLOR_HIGHLIGHTTEXT));
        DrawTextW(hdc, item->display_name, -1, &text_rc, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        if (focus && item->focused) DrawFocusRect(hdc, &back);
    }
    else
    {
        /* labels on the desktop have a shadow so they stay readable on any wallpaper */
        RECT shadow_rc = text_rc;
        OffsetRect(&shadow_rc, 1, 1);
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawTextW(hdc, item->display_name, -1, &shadow_rc, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
        SetTextColor(hdc, RGB(255, 255, 255));
        DrawTextW(hdc, item->display_name, -1, &text_rc, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    SelectObject(hdc, old_font);
}

static HFONT create_label_font(void)
{
    LOGFONTW lf;
    if (g_desktop_view.dpi)
        SystemParametersInfoForDpi(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0, g_desktop_view.dpi);
    else
        SystemParametersInfoW(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0);
    return CreateFontIndirectW(&lf);
}

/* An item is hit on its icon or its label, not on the empty part of its cell */
static BOOL item_hit(HDC hdc, DESKTOP_ITEM *item, HFONT font, POINT pt)
{
    RECT icon_rc, label_rc;
    item_layout(hdc, item, font, item->selected, &icon_rc, &label_rc);
    InflateRect(&icon_rc, 2, 2);
    InflateRect(&label_rc, 2, 1);
    return PtInRect(&icon_rc, pt) || PtInRect(&label_rc, pt);
}

/* topmost item under a screen point, or -1 */
static int item_at(HWND hwnd, POINT pt)
{
    HDC hdc;
    HFONT font;
    int i, found = -1;

    if (!icons_shown()) return -1;
    hdc = GetDC(hwnd);
    font = create_label_font();
    for (i = g_desktop_view.item_count - 1; i >= 0 && found < 0; i--)
        if (item_hit(hdc, g_desktop_view.items[i], font, pt)) found = i;
    DeleteObject(font);
    ReleaseDC(hwnd, hdc);
    return found;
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

static BOOL desktop_path_answers(const WCHAR *path, BOOL check_link)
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
    ShellExecuteW(NULL, L"open", item->target_path,
                  item->arguments[0] ? item->arguments : NULL,
                  NULL, SW_SHOWNORMAL);
}

static void show_desktop_context_menu(HWND hwnd, POINT pt)
{
    HMENU hMenu = CreatePopupMenu();
    HMENU hSubArrange = CreatePopupMenu();
    HMENU hSubNew = CreatePopupMenu();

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
    AppendMenuW(hMenu, MF_STRING, IDM_PASTE, L"&Paste");
    AppendMenuW(hMenu, MF_STRING, IDM_PASTE_SHORTCUT, L"Paste &Shortcut");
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

static void show_item_context_menu(HWND hwnd, DESKTOP_ITEM *item, POINT pt)
{
    HMENU hMenu = CreatePopupMenu();
    BOOL is_my_computer = item->csidl == CSIDL_DRIVES;
    BOOL is_my_network = item->csidl == CSIDL_NETWORK;
    BOOL is_recycle_bin = item->csidl == CSIDL_BITBUCKET;
    BOOL is_namespace = (item->type == DESKTOP_ITEM_NAMESPACE);
    DESKTOP_ITEM copy = *item;   /* a refresh while the menu is open makes the items anew */
    UINT cmd;

    AppendMenuW(hMenu, MF_STRING | MF_DEFAULT, IDM_ITEM_OPEN, L"&Open");
    if (item->type == DESKTOP_ITEM_FOLDER || (is_namespace && item->csidl != CSIDL_INTERNET))
        AppendMenuW(hMenu, MF_STRING, IDM_ITEM_EXPLORE, L"&Explore");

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
            ShellExecuteW(NULL, L"properties", item->target_path, NULL, NULL, SW_SHOWNORMAL);
        break;
    }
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

        if (wparam < 32 || (GetKeyState(VK_CONTROL) & 0x8000) || !icons_shown()) return 0;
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
        else if (wparam == SPI_SETDESKWALLPAPER ||
            (wparam == 0 && (!lparam ||
             !wcsicmp((const WCHAR *)lparam, L"ShellState") ||
             !wcsicmp((const WCHAR *)lparam, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\IconUnderline"))))
            desktop_view_refresh();
        else if (wparam == SPI_SETFONTSMOOTHING || wparam == SPI_SETFONTSMOOTHINGTYPE ||
                 wparam == SPI_SETFONTSMOOTHINGORIENTATION)
        {
            /* the default procedure lets win32u read the setting again (B320); then the labels are drawn with it */
            DefWindowProcW(hwnd, msg, wparam, lparam);
            InvalidateRect(hwnd, NULL, TRUE);
        }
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
        int i;

        if (dpi)
        {
            int icon_size = GetSystemMetricsForDpi(SM_CXICON, dpi), old_cx = max(1, g_desktop_view.grid_cx), old_cy = max(1, g_desktop_view.grid_cy);
            g_desktop_view.dpi = dpi;
            g_desktop_view.icon_size = icon_size > 0 ? icon_size : MulDiv(32, dpi, USER_DEFAULT_SCREEN_DPI);
            g_desktop_view.grid_cx = MulDiv(81, dpi, USER_DEFAULT_SCREEN_DPI);
            g_desktop_view.grid_cy = MulDiv(81, dpi, USER_DEFAULT_SCREEN_DPI);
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
            /* Item clicked */
            for (i = 0; i < g_desktop_view.item_count; i++)
                g_desktop_view.items[i]->selected = g_desktop_view.items[i]->focused = (i == hit_idx);

            g_desktop_view.drag_active = TRUE;
            g_desktop_view.dragged_index = hit_idx;
            g_desktop_view.drag_start = pt;
            g_desktop_view.drag_moved = FALSE;
            g_desktop_view.drag_offset.x = pt.x - g_desktop_view.items[hit_idx]->pos.x;
            g_desktop_view.drag_offset.y = pt.y - g_desktop_view.items[hit_idx]->pos.y;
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
            DESKTOP_ITEM *item = g_desktop_view.items[g_desktop_view.dragged_index];
            if (abs(pt.x - g_desktop_view.drag_start.x) >= GetSystemMetrics(SM_CXDRAG) ||
                abs(pt.y - g_desktop_view.drag_start.y) >= GetSystemMetrics(SM_CYDRAG)) g_desktop_view.drag_moved = TRUE;
            item->pos.x = pt.x - g_desktop_view.drag_offset.x;
            item->pos.y = pt.y - g_desktop_view.drag_offset.y;
            update_item_bounds(item, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
            InvalidateRect(hwnd, NULL, FALSE);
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
        check_desktop_listings(0, FALSE);
        return 0;
    }

    case WM_TIMER:
        if (wparam == IDT_DESKTOP_ACTIONS)
        {
            reap_desktop_actions(FALSE);
            return 0;
        }
        if (wparam == IDT_DESKTOP_WALLPAPER)
        {
            check_wallpaper(0);
            return 0;
        }
        if (wparam == IDT_DESKTOP_FOLDERS)
        {
            if (!g_desktop_view.drag_active && !g_desktop_view.marquee_active && !g_desktop_view.menu_open)
                check_desktop_listings(0, FALSE);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);

    case WM_DESTROY:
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
        free_all_items();
        g_desktop_view.hwnd = NULL;
        return 0;

    case WM_WEX_POLICY:
    {
        /* A policy refresh has been applied (RegisterGPNotification, see restrictions.c): the desktop is built again
         * with its restrictions, and the taskbar reads its own. */
        HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);

        desktop_view_refresh();
        if (tray) PostMessageW(tray, WM_SETTINGCHANGE, 0, 0);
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
            g_desktop_view.drag_active = FALSE;
            if (g_desktop_view.single_click && !(wparam & (MK_CONTROL | MK_SHIFT)) &&
                clicked_idx >= 0 && clicked_idx < g_desktop_view.item_count &&
                !g_desktop_view.drag_moved)
            {
                /* a click, not a drag: the icon stays where it was */
                clicked = g_desktop_view.items[clicked_idx];
                clicked->pos.x = g_desktop_view.drag_start.x - g_desktop_view.drag_offset.x;
                clicked->pos.y = g_desktop_view.drag_start.y - g_desktop_view.drag_offset.y;
                update_item_bounds(clicked, g_desktop_view.grid_cx, g_desktop_view.grid_cy);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            if (g_desktop_view.align_to_grid)
                desktop_view_align_to_grid();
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
            for (i = 0; i < g_desktop_view.item_count; i++)
                g_desktop_view.items[i]->selected = g_desktop_view.items[i]->focused = (i == hit_idx);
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
        case IDM_ARRANGE_AUTO:
            g_desktop_view.auto_arrange = !g_desktop_view.auto_arrange;
            if (g_desktop_view.auto_arrange) desktop_view_auto_arrange();
            break;
        case IDM_ALIGN_TO_GRID:
            g_desktop_view.align_to_grid = !g_desktop_view.align_to_grid;
            if (g_desktop_view.align_to_grid) desktop_view_align_to_grid();
            break;
        case IDM_SHOW_ICONS:
            g_desktop_view.show_desktop_icons = !g_desktop_view.show_desktop_icons;
            InvalidateRect(hwnd, NULL, TRUE);
            break;
        case IDM_LINE_UP:
            desktop_view_align_to_grid();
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
            ShellExecuteW(NULL, L"open", L"rundll32.exe", L"appwiz.cpl,NewLinkHere_RunDLL", NULL, SW_SHOWNORMAL);
            break;
        case IDM_PROPERTIES:
            ShellExecuteW(NULL, L"open", L"control.exe", L"desk.cpl", NULL, SW_SHOWNORMAL);
            break;
        }
        return 0;

    case WM_KEYDOWN:
    {
        int i;
        /* icons that are not shown are not opened or deleted either */
        if (!icons_shown() && wparam != VK_F3 && wparam != VK_F5) return DefWindowProcW(hwnd, msg, wparam, lparam);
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
            if (GetKeyState(VK_CONTROL) & 0x8000)
            {
                for (i = 0; i < g_desktop_view.item_count; i++)
                    g_desktop_view.items[i]->selected = TRUE;
                InvalidateRect(hwnd, NULL, FALSE);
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

HWND desktop_view_create(HWND parent_desktop, int width, int height)
{
    USEROBJECTFLAGS uof;
    WNDCLASSW wc;
    RECT view;

    memset(&g_desktop_view, 0, sizeof(g_desktop_view));
    g_desktop_view.host_monitors = GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_FLAGS, &uof,
                                                             sizeof(uof), NULL) && (uof.dwFlags & DF_WINE_HOST_MONITORS) &&
                                   (uof.dwFlags & DF_WINE_VIRTUAL_DESKTOP); /* on Wayland the view stays on the primary output */
    get_view_rect(&view, width, height);
    g_desktop_view.origin.x = view.left;
    g_desktop_view.origin.y = view.top;
    g_desktop_view.parent_desktop = parent_desktop;
    g_desktop_view.grid_cx = 81;   /* XP measured: icon spacing 75 plus padding */
    g_desktop_view.grid_cy = 81;
    g_desktop_view.icon_size = 32;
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
    if (g_desktop_view.hwnd && wex_dpi_switch())
    {
        UINT dpi = GetDpiForWindow(g_desktop_view.hwnd);
        int icon_size = GetSystemMetricsForDpi(SM_CXICON, dpi);

        g_desktop_view.dpi = dpi;
        g_desktop_view.icon_size = icon_size > 0 ? icon_size : MulDiv(32, dpi, USER_DEFAULT_SCREEN_DPI);
        g_desktop_view.grid_cx = g_desktop_view.grid_cy = MulDiv(81, dpi, USER_DEFAULT_SCREEN_DPI);
    }

    if (g_desktop_view.hwnd)
    {
        LPITEMIDLIST bitbucket;

        if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_BITBUCKET, &bitbucket)))
        {
            SHChangeNotifyEntry entry = { bitbucket, TRUE };
            recycle_bin_notify = SHChangeNotifyRegister(g_desktop_view.hwnd,
                SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
                SHCNE_ALLEVENTS, WM_RECYCLE_BIN_CHANGED, 1, &entry);
            ILFree(bitbucket);
        }
        if (!recycle_bin_notify) WARN("Could not watch Recycle Bin changes\n");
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
