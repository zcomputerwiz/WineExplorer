/*
 * WineExplorer Desktop Environment - Flexible Start Menu Implementation
 *
 * Implements multi-style Start Menu engine:
 * 1. Classic Server 2003 / NT single-column cascading menu with vertical banner
 * 2. Windows XP / 2003 two-column layout (pinned/recent on left, shell folders on right)
 * 3. Open-Shell inspired modern hybrid layout with integrated search box
 * Authentic Start button with Windows flag icon and theme-aware rendering.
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

#define COBJMACROS
#include <windows.h>
#include <ntuser.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <uxtheme.h>

#include <wexhost.h>

#include "resource.h"
#include "restrictions.h"
#include "wextheme.h"
#include "wexpower.h"
#include "desktop_pictures.h"
#include "desktop_view.h"
#include "shell_dpi.h"
#include "shellfolders.h"
#include "startmenu_acc.h"
#include "startmenu_view.h"
#include "startsettings.h"
#include "startskin.h"
#include "taskbar_props.h"
#include "toolbars.h"
#include "wexwlan.h"
#include "module.h"
#include "path_job.h"
#include "wexres.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(startmenu);

#define STARTBUTTON_CLASS L"Start"
#define STARTMENU_WND_CLASS L"WineStartMenuWnd"
#define STARTMENU_BANNER_CLASS L"WineStartMenuBanner"

static HWND g_startbutton_hwnd = NULL;
static HWND g_startmenu_wnd = NULL;
static HWND g_banner_wnd = NULL;
static BOOL g_startmenu_open = FALSE;
static BOOL g_button_pressed = FALSE;
static void update_startbutton_tip(void);
static BOOL g_button_hovered = FALSE;
static HICON g_winlogo_icon = NULL;
static DWORD g_last_close_tick = 0;
static HHOOK g_mouse_hook = NULL;


#define MAX_PROGRAM_ENTRIES 256
static WCHAR g_program_paths[MAX_PROGRAM_ENTRIES][MAX_PATH];
static HMENU g_program_menus[MAX_PROGRAM_ENTRIES];
static FILETIME g_program_times[MAX_PROGRAM_ENTRIES];
static HBITMAP g_program_bitmaps[MAX_PROGRAM_ENTRIES];
static BOOL g_program_icon_shown[MAX_PROGRAM_ENTRIES];
static int g_program_icon_size;
static UINT g_program_count = 0;

#define MAX_LINUX_PROGRAMS 512
#define LINUX_PROGRAM_FIRST 8000
static WCHAR g_linux_ids[MAX_LINUX_PROGRAMS][WEX_APP_ID_MAX];
static UINT g_linux_count;

static LRESULT CALLBACK mouse_hook_proc(int nCode, WPARAM wParam, LPARAM lParam)
{
    if (nCode >= 0 && g_startmenu_open)
    {
        if (wParam == WM_LBUTTONDOWN || wParam == WM_NCLBUTTONDOWN ||
            wParam == WM_RBUTTONDOWN || wParam == WM_NCRBUTTONDOWN)
        {
            MOUSEHOOKSTRUCT *mhs = (MOUSEHOOKSTRUCT *)lParam;
            if (mhs->hwnd != g_startmenu_wnd && !IsChild(g_startmenu_wnd, mhs->hwnd))
            {
                WCHAR cls[64];
                cls[0] = L'\0';
                GetClassNameW(mhs->hwnd, cls, ARRAY_SIZE(cls));
                if (lstrcmpW(cls, L"#32768") != 0)
                {
                    startmenu_view_hide();
                }
            }
        }
    }
    return CallNextHookEx(g_mouse_hook, nCode, wParam, lParam);
}

/* The account's display name and picture (AccountsService and a file), read by a job: neither the bus nor a drive that does not
 * answer holds the shell up. What was read last is shown until the new ones are there. */
struct user_info
{
    WCHAR name[128];
    HBITMAP picture;   /* NULL when the account has none */
};

static struct
{
    struct user_info info;
    BOOL known, reload;
    struct path_job *job;
    struct user_info *pending;
} shown_user;

#define IDT_SHOWN_USER 2   /* of the Start button, beside IDT_PROGRAM_ICONS */

static void free_user_info(void *arg)
{
    struct user_info *info = arg;

    if (info->picture) DeleteObject(info->picture);
    free(info);
}

static void read_user_info(void *arg)
{
    struct user_info *info = arg;
    WCHAR path[MAX_PATH], dir[MAX_PATH], user[64];
    WEX_USER u;
    DWORD len = ARRAY_SIZE(info->name);
    BOOL found = !WexUserGet(&u);

    if (found && u.real_name[0])
        MultiByteToWideChar(CP_UTF8, 0, u.real_name, -1, info->name, ARRAY_SIZE(info->name));
    else if (!GetUserNameW(info->name, &len))
        lstrcpyW(info->name, L"User");
    if (found) info->picture = wexres_unix_account_picture(u.icon_file, 96);   /* twice what is drawn, for a high DPI */
    /* where Windows XP keeps it */
    len = ARRAY_SIZE(user);
    if (!info->picture && SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_COMMON_APPDATA, NULL, SHGFP_TYPE_CURRENT, dir)) &&
        GetUserNameW(user, &len) &&
        swprintf(path, ARRAY_SIZE(path), L"%s\\Microsoft\\User Account Pictures\\%s.bmp", dir, user) > 0)
        info->picture = LoadImageW(NULL, path, IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
}

static void CALLBACK update_shown_user(HWND hwnd, UINT msg, UINT_PTR id, DWORD time);

static void check_shown_user(DWORD budget)
{
    static ULONGLONG since;

    if (!shown_user.job && shown_user.reload)
    {
        struct user_info *info = calloc(1, sizeof(*info));

        if (info && (shown_user.job = path_job_start(L"<start menu user>", info, read_user_info, free_user_info)))
        {
            shown_user.pending = info;
            shown_user.reload = FALSE;
        }
        else free(info);
    }
    if (path_job_wait(shown_user.job, budget))
    {
        if (!shown_user.reload)   /* else it has changed since: the next answer counts */
        {
            if (shown_user.info.picture) DeleteObject(shown_user.info.picture);
            shown_user.info = *shown_user.pending;
            shown_user.pending->picture = NULL;
            shown_user.known = TRUE;
            if (g_startmenu_wnd) InvalidateRect(g_startmenu_wnd, NULL, FALSE);
        }
        path_job_release(shown_user.job);
        shown_user.job = NULL;
        shown_user.pending = NULL;
    }
    if (!g_startbutton_hwnd) return;
    if (shown_user.job || shown_user.reload)
        SetTimer(g_startbutton_hwnd, IDT_SHOWN_USER, path_job_poll_delay(&since, budget != 0), update_shown_user);
    else
    {
        since = 0;
        KillTimer(g_startbutton_hwnd, IDT_SHOWN_USER);
    }
}

static void CALLBACK update_shown_user(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    check_shown_user(0);
}

void startmenu_view_user_changed(void)
{
    shown_user.reload = TRUE;
    check_shown_user(0);
}

static void clear_shown_user(void)
{
    if (g_startbutton_hwnd) KillTimer(g_startbutton_hwnd, IDT_SHOWN_USER);
    path_job_release(shown_user.job);
    if (shown_user.info.picture) DeleteObject(shown_user.info.picture);
    memset(&shown_user, 0, sizeof(shown_user));
}

/* the logon name until the account's own has been read */
static void get_display_user_name(WCHAR *buf, DWORD count)
{
    DWORD len = count;

    if (shown_user.known) lstrcpynW(buf, shown_user.info.name, count);
    else if (!GetUserNameW(buf, &len)) lstrcpynW(buf, L"User", count);
}

/* --- Helpers for Loading Shell and System Icons --- */

/* an icon of a file in the size it will be drawn in, at any DPI (ExtractIconExW only knows the system's two sizes) */
static HICON extract_icon(const WCHAR *file, int index, int size)
{
    HICON icon = NULL;

    if (PrivateExtractIconsW(file, index, size, size, &icon, NULL, 1, 0) != 1) return NULL;
    return icon;
}

static HICON load_shell_icon(int index, int size)
{
    HICON icon = index < 0 ? shellres_icon(-index, size) : NULL;

    return icon ? icon : extract_icon(L"shell32.dll", index, size);
}

/* Where a program given by its name is: on the search path or, like Media Player and WordPad, registered under App Paths */
static BOOL find_program(const WCHAR *exe, WCHAR path[MAX_PATH])
{
    WCHAR key[MAX_PATH + 64], value[MAX_PATH];
    DWORD len = SearchPathW(NULL, exe, L".exe", MAX_PATH, path, NULL), size = sizeof(value);

    if (len && len < MAX_PATH) return TRUE;
    if (wcschr(exe, '\\') || lstrlenW(exe) >= MAX_PATH) return FALSE;
    swprintf(key, ARRAY_SIZE(key), L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\%s", exe);
    if (RegGetValueW(HKEY_CURRENT_USER, key, NULL, RRF_RT_REG_SZ, NULL, value, &size))
    {
        size = sizeof(value);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key, NULL, RRF_RT_REG_SZ, NULL, value, &size)) return FALSE;
    }
    PathUnquoteSpacesW(value);
    if (GetFileAttributesW(value) == INVALID_FILE_ATTRIBUTES) return FALSE;
    lstrcpynW(path, value, MAX_PATH);
    return TRUE;
}

static HICON load_app_icon(const WCHAR *exe_name, int fallback_shell_idx, int size)
{
    WCHAR path[MAX_PATH];
    HICON icon = shellres_app_icon(exe_name, size);

    if (!icon && find_program(exe_name, path)) icon = extract_icon(path, 0, size);
    return icon ? icon : load_shell_icon(fallback_shell_idx, size);
}

#define MAX_MENU_BITMAPS 512
static struct
{
    HBITMAP bitmap;
    HICON icon;
    int x, y, size;
} g_menu_bitmaps[MAX_MENU_BITMAPS];
static UINT g_menu_bitmap_count = 0;

static void free_menu_bitmaps(void)
{
    UINT i;
    for (i = 0; i < g_menu_bitmap_count; i++)
    {
        DeleteObject(g_menu_bitmaps[i].bitmap);
        if (g_menu_bitmaps[i].icon) DestroyIcon(g_menu_bitmaps[i].icon);
    }
    g_menu_bitmap_count = 0;
    memset(g_program_bitmaps, 0, sizeof(g_program_bitmaps));
}

static HBITMAP retain_menu_icon(HBITMAP bitmap, HICON icon, int x, int y, int size)
{
    if (!bitmap || g_menu_bitmap_count == MAX_MENU_BITMAPS)
    {
        if (bitmap) DeleteObject(bitmap);
        if (icon) DestroyIcon(icon);
        return NULL;
    }
    g_menu_bitmaps[g_menu_bitmap_count].bitmap = bitmap;
    g_menu_bitmaps[g_menu_bitmap_count].icon = icon;
    g_menu_bitmaps[g_menu_bitmap_count].x = x;
    g_menu_bitmaps[g_menu_bitmap_count].y = y;
    g_menu_bitmaps[g_menu_bitmap_count++].size = size;
    return bitmap;
}

/* A normal menu bitmap uses Wine's legacy NOTSRCCOPY highlight. Draw just the
 * icon through the menu bitmap callback, preserving its mask/alpha and colors
 * over the menu's normal or highlighted background. */
BOOL startmenu_view_menu_icon(UINT msg, LPARAM lp)
{
    ULONG_PTR data;
    UINT i;
    BITMAP bitmap;

    if (msg == WM_MEASUREITEM)
    {
        MEASUREITEMSTRUCT *measure = (MEASUREITEMSTRUCT *)lp;
        if (measure->CtlType != ODT_MENU) return FALSE;
        data = measure->itemData;
    }
    else if (msg == WM_DRAWITEM)
    {
        DRAWITEMSTRUCT *draw = (DRAWITEMSTRUCT *)lp;
        if (draw->CtlType != ODT_MENU) return FALSE;
        data = draw->itemData;
    }
    else return FALSE;
    for (i = 0; i < g_menu_bitmap_count; i++)
        if ((ULONG_PTR)g_menu_bitmaps[i].bitmap == data) break;
    if (i == g_menu_bitmap_count || !GetObjectW(g_menu_bitmaps[i].bitmap, sizeof(bitmap), &bitmap)) return FALSE;
    if (msg == WM_MEASUREITEM)
    {
        MEASUREITEMSTRUCT *measure = (MEASUREITEMSTRUCT *)lp;
        measure->itemWidth = bitmap.bmWidth;
        measure->itemHeight = bitmap.bmHeight;
    }
    else
    {
        DRAWITEMSTRUCT *draw = (DRAWITEMSTRUCT *)lp;
        int top = draw->rcItem.top + (draw->rcItem.bottom - draw->rcItem.top - bitmap.bmHeight) / 2;
        if (g_menu_bitmaps[i].icon)
            shellres_draw_icon(draw->hDC, draw->rcItem.left + g_menu_bitmaps[i].x, top + g_menu_bitmaps[i].y,
                       g_menu_bitmaps[i].icon, g_menu_bitmaps[i].size);
    }
    return TRUE;
}

static HBITMAP icon_to_menu_bitmap(HICON hIcon, int size)
{
    HDC screen_dc, hdc;
    HBITMAP hbm, old_bm;
    RECT rc;

    if (!hIcon) return NULL;

    /* one pixel above and below and a gap before the text, like the menus of Windows (rows of 20 pixels), more for bigger icons */
    rc.left = 0;
    rc.top = 0;
    rc.right = size + size * 6 / 16;
    rc.bottom = size + size * 2 / 16;

    screen_dc = GetDC(NULL);
    hdc = CreateCompatibleDC(screen_dc);
    hbm = CreateCompatibleBitmap(screen_dc, rc.right, rc.bottom);
    old_bm = SelectObject(hdc, hbm);

    FillRect(hdc, &rc, GetSysColorBrush(COLOR_MENU));
    shellres_draw_icon(hdc, 0, (rc.bottom - size) / 2, hIcon, size);

    SelectObject(hdc, old_bm);
    DeleteDC(hdc);
    ReleaseDC(NULL, screen_dc);
    return retain_menu_icon(hbm, hIcon, 0, (rc.bottom - size) / 2, size);
}

/* an icon on a canvas of the menu color, with room around it (the classic Start menu has 32 pixel icons and a gap) */
static HBITMAP get_padded_icon_bitmap_app(const WCHAR *app, int id, int size, int left, int right);

static HBITMAP get_padded_icon_bitmap(int id, int size, int left, int right)
{
    return get_padded_icon_bitmap_app(NULL, id, size, left, right);
}

static HBITMAP get_padded_icon_bitmap_app(const WCHAR *app, int id, int size, int left, int right)
{
    HICON icon = app ? shellres_app_icon(app, size) : NULL;
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, left + size + right, size), old = SelectObject(dc, bmp);
    RECT rc = { 0, 0, left + size + right, size };

    if (!icon) icon = load_shell_icon(-id, size);
    FillRect(dc, &rc, GetSysColorBrush(COLOR_MENU));
    if (icon)
    {
        shellres_draw_icon(dc, left, 0, icon, size);
    }
    SelectObject(dc, old);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    return retain_menu_icon(bmp, icon, left, 0, size);
}

static HBITMAP get_shell32_icon_bitmap(int index, int size)
{
    /* shell32 resource id, like the Windows shell */
    HICON hIcon = load_shell_icon(-index, size);
    return icon_to_menu_bitmap(hIcon, size);
}

/* the target of a shortcut, "" if it cannot be read */
static void shortcut_target(const WCHAR *file_path, WCHAR *target)
{
    IShellLinkW *psl;
    IPersistFile *ppf;

    target[0] = 0;
    if (!PathMatchSpecW(file_path, L"*.lnk") ||
        FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&psl)))
        return;
    if (SUCCEEDED(psl->lpVtbl->QueryInterface(psl, &IID_IPersistFile, (void **)&ppf)))
    {
        if (SUCCEEDED(ppf->lpVtbl->Load(ppf, file_path, STGM_READ)))
            psl->lpVtbl->GetPath(psl, target, MAX_PATH, NULL, 0);
        ppf->lpVtbl->Release(ppf);
    }
    psl->lpVtbl->Release(psl);
}

static HICON get_file_icon(const WCHAR *file_path, int size, BOOL *generic)
{
    SHFILEINFOW sfi;
    WCHAR target[MAX_PATH];
    HICON hIcon = NULL;

    if (PathIsDirectoryW(file_path)) hIcon = shellres_icon(20, size);           /* folder of the Programs menu */
    if (!hIcon)
    {
        shortcut_target(file_path, target);
        if (target[0] && !PathIsDirectoryW(target)) hIcon = shellres_app_icon(target, size);
        else if (target[0]) hIcon = shellres_icon(4, size);
    }
    if (!hIcon)
    {
        memset(&sfi, 0, sizeof(sfi));
        desktop_picture_wait_for_target(file_path);
        if (SHGetFileInfoW(file_path, 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_SMALLICON) && sfi.hIcon)
        {
            /* shell32 has a picture for a missing target too */
            if (target[0] && GetFileAttributesW(target) == INVALID_FILE_ATTRIBUTES) *generic = TRUE;
            hIcon = sfi.hIcon;
        }
        else
        {
            if (target[0]) hIcon = extract_icon(target, 0, size);
            if (!hIcon)
            {
                *generic = TRUE;
                hIcon = load_shell_icon(0, size);
            }
        }
    }

    return hIcon;
}

/* a popup menu without room for check marks: the pictures start at the left edge, like on Windows */
static HMENU create_picture_menu(void)
{
    HMENU menu = CreatePopupMenu();
    MENUINFO info = { sizeof(info), MIM_STYLE, MNS_NOCHECK };

    SetMenuInfo(menu, &info);
    return menu;
}

static void append_menu_item_icon(HMENU hMenu, UINT uFlags, UINT_PTR uIDNewItem,
                                  LPCWSTR lpNewItem, HBITMAP hbm)
{
    MENUITEMINFOW mii;

    memset(&mii, 0, sizeof(mii));
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_STRING | MIIM_FTYPE | MIIM_ID;
    mii.fType = MFT_STRING;
    mii.wID = (UINT)uIDNewItem;
    mii.dwTypeData = (LPWSTR)lpNewItem;

    if (uFlags & MF_POPUP)
    {
        mii.fMask |= MIIM_SUBMENU;
        mii.hSubMenu = (HMENU)uIDNewItem;
    }

    if (uFlags & (MF_GRAYED | MF_DISABLED))
    {
        mii.fMask |= MIIM_STATE;
        mii.fState = MFS_GRAYED;
    }

    if (hbm)
    {
        mii.fMask |= MIIM_BITMAP | MIIM_DATA;
        mii.hbmpItem = HBMMENU_CALLBACK;
        mii.dwItemData = (ULONG_PTR)hbm;
    }

    InsertMenuItemW(hMenu, GetMenuItemCount(hMenu), TRUE, &mii);
}

struct file_menu_icon
{
    WCHAR path[MAX_PATH];
    int size;
    HICON icon;
    BOOL generic;
};

static void read_file_menu_icon(void *arg)
{
    struct file_menu_icon *result = arg;
    result->icon = get_file_icon(result->path, result->size, &result->generic);
}

static void free_file_menu_icon(void *arg)
{
    struct file_menu_icon *result = arg;
    if (result->icon) DestroyIcon(result->icon);
    free(result);
}

static void fill_file_menu_icons(HMENU top, HMENU const *menus, UINT first, const WCHAR (*paths)[MAX_PATH],
                                 UINT count, ULONGLONG until)
{
    struct
    {
        struct path_job *job;
        struct file_menu_icon *result;
        HICON icon;
    } icons[MAX_PROGRAM_ENTRIES] = {0};
    UINT i, pass, done = 0;

    /* Poll the batch, not each path in turn. A dead target shouldn't
     * use up the wait budget before we even submit the healthy ones. */
    do
    {
        for (pass = 0; pass < 2; ++pass)
        {
            for (i = 0; i < count; ++i)
            {
                struct file_menu_icon *result;

                if ((menus[i] == top) != (pass == 0) || icons[i].job) continue;
                if (!(result = calloc(1, sizeof(*result)))) break;
                lstrcpyW(result->path, paths[i]);
                result->size = shell_scale(16);
                icons[i].job = path_job_start_kind(PATH_JOB_RECENT_ICON, result->path, result, read_file_menu_icon, free_file_menu_icon);
                if (icons[i].job) icons[i].result = result;
                else free(result);
            }
        }
        for (i = 0; i < count; ++i)
        {
            if (!icons[i].result || !path_job_wait(icons[i].job, 0)) continue;
            icons[i].icon = icons[i].result->icon;
            icons[i].result->icon = NULL;
            icons[i].result = NULL;
            ++done;
        }
        if (done == count || GetTickCount64() >= until) break;
        Sleep(1);
    } while (TRUE);

    for (i = 0; i < count; ++i)
    {
        MENUITEMINFOW item = { sizeof(item), MIIM_BITMAP | MIIM_DATA };
        HBITMAP bitmap;

        path_job_release(icons[i].job);
        bitmap = icons[i].icon ? icon_to_menu_bitmap(icons[i].icon, shell_scale(16)) : get_shell32_icon_bitmap(0, shell_scale(16));
        if (!bitmap) continue;
        item.hbmpItem = HBMMENU_CALLBACK;
        item.dwItemData = (ULONG_PTR)bitmap;
        SetMenuItemInfoW(menus[i], first + i, FALSE, &item);
    }
}

#define IDT_PROGRAM_ICONS 1
#define MAX_PROGRAM_ICONS (2 * MAX_PROGRAM_ENTRIES)

/* The icons to be read are in a queue, and up to MAX_PROGRAM_ICON_JOBS workers take them one by one: a thread for each icon was several
 * times slower. A link whose target does not answer holds its worker only. An item belongs to its entry and to the queue or worker. */
struct icon_item
{
    LONG refs, done, dropped;
    struct icon_item *next;
    struct file_menu_icon file;
};

static SRWLOCK icon_queue_lock = SRWLOCK_INIT;
static struct icon_item *icon_queue, **icon_queue_tail = &icon_queue;
static struct path_job *icon_workers[MAX_PROGRAM_ICON_JOBS];

static void release_icon_item(struct icon_item *item)
{
    if (!item || InterlockedDecrement(&item->refs)) return;
    if (item->file.icon) DestroyIcon(item->file.icon);
    free(item);
}

static struct icon_item *take_icon_item(void)
{
    struct icon_item *item;

    AcquireSRWLockExclusive(&icon_queue_lock);
    if ((item = icon_queue) && !(icon_queue = item->next)) icon_queue_tail = &icon_queue;
    ReleaseSRWLockExclusive(&icon_queue_lock);
    return item;
}

static struct icon_item *queue_icon_item(const WCHAR *path, int size)
{
    struct icon_item *item = calloc(1, sizeof(*item));

    if (!item) return NULL;
    item->refs = 2;
    item->file.size = size;
    lstrcpyW(item->file.path, path);
    AcquireSRWLockExclusive(&icon_queue_lock);
    *icon_queue_tail = item;
    icon_queue_tail = &item->next;
    ReleaseSRWLockExclusive(&icon_queue_lock);
    return item;
}

static void read_icon_queue(void *arg)
{
    struct icon_item *item;

    while ((item = take_icon_item()))
    {
        if (!InterlockedCompareExchange(&item->dropped, 0, 0)) read_file_menu_icon(&item->file);
        InterlockedExchange(&item->done, TRUE);
        release_icon_item(item);
    }
}

static BOOL icon_queue_pending(void)
{
    BOOL pending;

    AcquireSRWLockShared(&icon_queue_lock);
    pending = !!icon_queue;
    ReleaseSRWLockShared(&icon_queue_lock);
    return pending;
}

/* a worker that ends while something is put into the queue is replaced at the next look */
static void start_icon_workers(void)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(icon_workers); ++i)
    {
        WCHAR name[32];
        void *context;

        if (path_job_wait(icon_workers[i], 0))
        {
            path_job_release(icon_workers[i]);
            icon_workers[i] = NULL;
        }
        if (icon_workers[i] || !icon_queue_pending() || !(context = malloc(1))) continue;
        swprintf(name, ARRAY_SIZE(name), L"<program icons %u>", i);
        if (!(icon_workers[i] = path_job_start_kind(PATH_JOB_PROGRAM_ICON, name, context, read_icon_queue, free))) free(context);
    }
}

static void discard_icon_queue(void)
{
    struct icon_item *item;

    while ((item = take_icon_item())) release_icon_item(item);
}

static void stop_icon_workers(void)
{
    unsigned int i;

    discard_icon_queue();
    for (i = 0; i < ARRAY_SIZE(icon_workers); ++i)
    {
        path_job_release(icon_workers[i]);
        icon_workers[i] = NULL;
    }
}

static struct program_icon
{
    WCHAR path[MAX_PATH];
    FILETIME time;
    int size;
    HICON icon;
    struct icon_item *item;
    ULONGLONG used;
    BOOL ready, generic;
} program_icons[MAX_PROGRAM_ICONS];
static ULONGLONG program_icon_serial;
static BOOL prefetch_programs_again;
static ULONGLONG program_icons_since;

static void clear_program_icon(struct program_icon *entry)
{
    if (entry->item)
    {
        InterlockedExchange(&entry->item->dropped, TRUE);
        release_icon_item(entry->item);
    }
    if (entry->icon) DestroyIcon(entry->icon);
    memset(entry, 0, sizeof(*entry));
}

static struct program_icon *find_program_icon(const WCHAR *path, FILETIME time, int size, BOOL request)
{
    struct program_icon *oldest = NULL;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(program_icons); ++i)
    {
        struct program_icon *entry = &program_icons[i];
        if (entry->used && entry->size == size && !CompareFileTime(&entry->time, &time) &&
            !wcscmp(entry->path, path))
        {
            if (request)
            {
                entry->used = ++program_icon_serial;
                if (entry->generic) entry->ready = FALSE;   /* the target did not answer or had no icon: ask again */
            }
            return entry;
        }
        if (!entry->item && (!oldest || entry->used < oldest->used)) oldest = entry;
    }
    if (!request || !oldest) return NULL;
    clear_program_icon(oldest);
    lstrcpyW(oldest->path, path);
    oldest->time = time;
    oldest->size = size;
    oldest->used = ++program_icon_serial;
    return oldest;
}

static BOOL pump_program_icons(void)
{
    unsigned int i;
    BOOL pending = FALSE;

    for (i = 0; i < ARRAY_SIZE(program_icons); ++i)
    {
        struct program_icon *entry = &program_icons[i];

        if (entry->item && InterlockedCompareExchange(&entry->item->done, 0, 0))
        {
            if (entry->icon) DestroyIcon(entry->icon);
            entry->icon = entry->item->file.icon;
            entry->generic = entry->item->file.generic;
            entry->item->file.icon = NULL;
            entry->ready = TRUE;
            release_icon_item(entry->item);
            entry->item = NULL;
            program_icons_since = GetTickCount64();   /* many icons, but they do come */
        }
        if (!entry->used || entry->ready) continue;
        if (!entry->item) entry->item = queue_icon_item(entry->path, entry->size);
        pending = TRUE;
    }
    start_icon_workers();
    return pending;
}

static BOOL CALLBACK repaint_program_popup(HWND hwnd, LPARAM unused)
{
    WCHAR name[16];
    if (GetClassNameW(hwnd, name, ARRAY_SIZE(name)) && !wcscmp(name, L"#32768"))
        InvalidateRect(hwnd, NULL, FALSE);
    return TRUE;
}

static void publish_program_icons(BOOL reset)
{
    unsigned int i, j;
    BOOL redraw = FALSE;

    for (i = 0; i < g_program_count; ++i)
    {
        struct program_icon *entry;
        HICON icon;
        if (!g_program_bitmaps[i] || g_program_icon_shown[i] == !reset) continue;
        entry = reset ? NULL : find_program_icon(g_program_paths[i], g_program_times[i], g_program_icon_size, FALSE);
        icon = reset ? load_shell_icon(0, g_program_icon_size) : entry && entry->ready && entry->icon ? CopyIcon(entry->icon) : NULL;
        if (!icon) continue;
        for (j = 0; j < g_menu_bitmap_count; ++j)
        {
            if (g_menu_bitmaps[j].bitmap != g_program_bitmaps[i]) continue;
            if (g_menu_bitmaps[j].icon) DestroyIcon(g_menu_bitmaps[j].icon);
            g_menu_bitmaps[j].icon = icon;
            g_program_icon_shown[i] = !reset;
            if (!reset) TRACE("late Programs icon %s %s\n", debugstr_w(g_program_paths[i]), entry->generic ? "generic" : "loaded");
            redraw = TRUE;
            break;
        }
        if (j == g_menu_bitmap_count) DestroyIcon(icon);
    }
    if (redraw) EnumThreadWindows(GetCurrentThreadId(), repaint_program_popup, 0);
}

/* Re-enumerate on every opening so installed and removed desktop entries are reflected.
 * Keep desktop IDs separate from Windows paths: launching through ShellExecute would
 * inherit the desktop prefix and cannot interpret freedesktop Exec field codes. */
static void populate_linux_programs(HMENU programs)
{
    char *buffer = NULL, *line, *next, *fields[5];
    DWORD needed = 0, err;
    unsigned int attempt, field;
    HMENU menu;

    g_linux_count = 0;
    err = WexAppsList(NULL, 0, &needed);
    for (attempt = 0; err == ERROR_MORE_DATA && attempt < 3; attempt++)
    {
        free(buffer);
        if (!needed || needed > 16 * 1024 * 1024) return;
        if (!(buffer = malloc(needed))) return;
        err = WexAppsList(buffer, needed, &needed);
    }
    if (err) { free(buffer); return; }
    menu = create_picture_menu();
    if (!menu) { free(buffer); return; }
    for (line = buffer; *line && g_linux_count < MAX_LINUX_PROGRAMS; line = next)
    {
        WCHAR name[512], label[1024], existing[1024];
        MENUITEMINFOW item = {sizeof(item)};
        unsigned int i, j;
        int position;

        next = strchr(line, '\n');
        if (!next) break;
        *next++ = 0;
        fields[0] = line;
        for (field = 1; field < ARRAY_SIZE(fields); field++)
        {
            fields[field] = strchr(fields[field - 1], '\t');
            if (!fields[field]) break;
            *fields[field]++ = 0;
        }
        if (field != ARRAY_SIZE(fields) || !*fields[0] || !*fields[1]) continue;
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, fields[0], -1,
                                 g_linux_ids[g_linux_count], WEX_APP_ID_MAX) ||
            !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, fields[1], -1, name, ARRAY_SIZE(name))) continue;
        /* Application names are literal text, not menu accelerators. */
        for (i = j = 0; name[i]; i++)
        {
            if (name[i] == '&') label[j++] = '&';
            label[j++] = name[i];
        }
        label[j] = 0;
        for (position = 0; position < GetMenuItemCount(menu); position++)
        {
            GetMenuStringW(menu, position, existing, ARRAY_SIZE(existing), MF_BYPOSITION);
            if (CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, label, -1, existing, -1) == CSTR_LESS_THAN) break;
        }
        item.fMask = MIIM_STRING | MIIM_ID;
        item.dwTypeData = label;
        item.wID = LINUX_PROGRAM_FIRST + g_linux_count;
        if (InsertMenuItemW(menu, position, TRUE, &item)) g_linux_count++;
    }
    free(buffer);
    if (g_linux_count)
        append_menu_item_icon(programs, MF_POPUP, (UINT_PTR)menu, L"Linux Applications", get_shell32_icon_bitmap(20, g_program_icon_size));
    else DestroyMenu(menu);
}

static BOOL launch_linux_program(UINT cmd, HWND owner)
{
    DWORD err;
    WCHAR message[256];
    if (cmd < LINUX_PROGRAM_FIRST || cmd - LINUX_PROGRAM_FIRST >= g_linux_count) return FALSE;
    err = WexAppsLaunch(g_linux_ids[cmd - LINUX_PROGRAM_FIRST]);
    if (err)
    {
        if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                            NULL, err, 0, message, ARRAY_SIZE(message), NULL))
            lstrcpyW(message, L"The application could not be started.");
        MessageBoxW(owner, message, L"Start Application", MB_OK | MB_ICONERROR);
    }
    return TRUE;
}

static HMENU find_existing_submenu(HMENU hMenu, const WCHAR *name)
{
    int count = GetMenuItemCount(hMenu);
    int i;
    for (i = 0; i < count; i++)
    {
        HMENU hSub = GetSubMenu(hMenu, i);
        if (hSub)
        {
            WCHAR buf[256];
            buf[0] = L'\0';
            if (GetMenuStringW(hMenu, i, buf, ARRAY_SIZE(buf), MF_BYPOSITION) > 0)
            {
                if (_wcsicmp(buf, name) == 0)
                    return hSub;
            }
        }
    }
    return NULL;
}

static BOOL menu_has_item(HMENU hMenu, const WCHAR *title)
{
    int count = GetMenuItemCount(hMenu);
    int i;
    for (i = 0; i < count; i++)
    {
        WCHAR buf[256];
        buf[0] = L'\0';
        if (GetMenuStringW(hMenu, i, buf, ARRAY_SIZE(buf), MF_BYPOSITION) > 0)
        {
            if (_wcsicmp(buf, title) == 0)
                return TRUE;
        }
    }
    return FALSE;
}

static void create_shortcut(const WCHAR *dir, const WCHAR *name, const WCHAR *target)
{
    WCHAR lnk_path[MAX_PATH];
    WCHAR full_target[MAX_PATH];
    IShellLinkW *psl;
    IPersistFile *ppf;
    BOOL found = find_program(target, full_target);

    _snwprintf(lnk_path, MAX_PATH, L"%s\\%s.lnk", dir, name);
    if (GetFileAttributesW(lnk_path) != INVALID_FILE_ATTRIBUTES)
    {
        /* one made before the program could be found leads nowhere: made again */
        WCHAR old[MAX_PATH];

        if (!found) return;
        shortcut_target(lnk_path, old);
        if (lstrcmpiW(PathFindFileNameW(old), target) || GetFileAttributesW(old) != INVALID_FILE_ATTRIBUTES) return;
    }
    if (!found) lstrcpynW(full_target, target, MAX_PATH);

    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                   &IID_IShellLinkW, (void **)&psl)))
    {
        psl->lpVtbl->SetPath(psl, full_target);
        psl->lpVtbl->SetIconLocation(psl, full_target, 0);
        if (SUCCEEDED(psl->lpVtbl->QueryInterface(psl, &IID_IPersistFile, (void **)&ppf)))
        {
            ppf->lpVtbl->Save(ppf, lnk_path, TRUE);
            ppf->lpVtbl->Release(ppf);
        }
        psl->lpVtbl->Release(psl);
    }
}

static void ensure_default_shortcuts(const WCHAR *prog_dir)
{
    WCHAR acc_dir[MAX_PATH];
    WCHAR ent_dir[MAX_PATH];
    WCHAR sys_dir[MAX_PATH];
    WCHAR adm_dir[MAX_PATH];
    WCHAR gam_dir[MAX_PATH];
    WCHAR stu_dir[MAX_PATH];

    _snwprintf(acc_dir, MAX_PATH, L"%s\\Accessories", prog_dir);
    CreateDirectoryW(acc_dir, NULL);
    _snwprintf(ent_dir, MAX_PATH, L"%s\\Entertainment", acc_dir);
    CreateDirectoryW(ent_dir, NULL);
    _snwprintf(sys_dir, MAX_PATH, L"%s\\System Tools", acc_dir);
    CreateDirectoryW(sys_dir, NULL);
    _snwprintf(adm_dir, MAX_PATH, L"%s\\Administrative Tools", prog_dir);
    CreateDirectoryW(adm_dir, NULL);
    _snwprintf(gam_dir, MAX_PATH, L"%s\\Games", prog_dir);
    CreateDirectoryW(gam_dir, NULL);
    _snwprintf(stu_dir, MAX_PATH, L"%s\\Startup", prog_dir);
    CreateDirectoryW(stu_dir, NULL);

    /* Accessories items */
    create_shortcut(acc_dir, L"Calculator", L"calc.exe");
    create_shortcut(acc_dir, L"Paint", L"mspaint.exe");
    create_shortcut(acc_dir, L"Notepad", L"notepad.exe");
    create_shortcut(acc_dir, L"WordPad", L"wordpad.exe");
    create_shortcut(acc_dir, L"Command Prompt", L"cmd.exe");
    create_shortcut(acc_dir, L"Windows Explorer", L"explorer.exe");

    /* Entertainment items */
    create_shortcut(ent_dir, L"Volume Control", L"sndvol32.exe");
    create_shortcut(ent_dir, L"Windows Media Player", L"wmplayer.exe");

    /* System Tools items */
    create_shortcut(sys_dir, L"Task Manager", L"taskmgr.exe");
    create_shortcut(sys_dir, L"Registry Editor", L"regedit.exe");

    /* Administrative Tools items */
    create_shortcut(adm_dir, L"Event Viewer", L"eventvwr.exe");
    create_shortcut(adm_dir, L"Wine Configuration", L"winecfg.exe");

    /* Games items */
    create_shortcut(gam_dir, L"Minesweeper", L"winemine.exe");

    /* Root Programs items (XP standard: direct shortcuts under folders) */
    create_shortcut(prog_dir, L"Internet Explorer", L"iexplore.exe");
    create_shortcut(prog_dir, L"Windows Media Player", L"wmplayer.exe");
    create_shortcut(prog_dir, L"Notepad", L"notepad.exe");
}

struct file_menu_entry
{
    WCHAR path[MAX_PATH];
    FILETIME time;
    size_t next;
    BOOL directory;
};

struct file_menu_listing
{
    WCHAR path[MAX_PATH];
    struct file_menu_entry *entries;
    size_t count, capacity;
    BOOL recent, seed, complete;
};

static struct file_menu_slot
{
    WCHAR path[MAX_PATH];
    struct path_job *job;
    struct file_menu_listing *pending, *visible;
} programs_slots[2], recent_slot;

static void free_file_menu_listing(void *arg)
{
    struct file_menu_listing *listing = arg;
    if (!listing) return;
    free(listing->entries);
    free(listing);
}

static void clear_file_menu_slot(struct file_menu_slot *slot)
{
    path_job_release(slot->job);
    free_file_menu_listing(slot->visible);
    memset(slot, 0, sizeof(*slot));
}

static void queue_program_icons(void);

void startmenu_reset_program_icons(void)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(program_icons); ++i) clear_program_icon(&program_icons[i]);
    /* Workers held on dead paths cannot drain obsolete jobs on a theme change. */
    discard_icon_queue();
    publish_program_icons(TRUE);
    for (i = 0; i < g_program_count; ++i)
        if (g_program_bitmaps[i])
            find_program_icon(g_program_paths[i], g_program_times[i], g_program_icon_size, TRUE);
    prefetch_programs_again = TRUE;
    queue_program_icons();
}

void startmenu_clear_file_menus(void)
{
    unsigned int i;

    clear_shown_user();
    if (g_startbutton_hwnd) KillTimer(g_startbutton_hwnd, IDT_PROGRAM_ICONS);
    for (i = 0; i < ARRAY_SIZE(program_icons); ++i) clear_program_icon(&program_icons[i]);
    stop_icon_workers();
    clear_file_menu_slot(&programs_slots[0]);
    clear_file_menu_slot(&programs_slots[1]);
    clear_file_menu_slot(&recent_slot);
}

static BOOL scan_file_menu(struct file_menu_listing *listing, const WCHAR *path)
{
    WIN32_FIND_DATAW fd;
    HANDLE hFind;
    WCHAR search_path[MAX_PATH];
    unsigned int pass;

    if (swprintf(search_path, MAX_PATH, L"%s\\%s", path, listing->recent ? L"*.lnk" : L"*") < 0)
        return TRUE;
    for (pass = listing->recent ? 1 : 0; pass < 2; ++pass)
    {
        hFind = FindFirstFileW(search_path, &fd);
        if (hFind == INVALID_HANDLE_VALUE)
        {
            DWORD error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return TRUE;
            return FALSE;
        }
        do
        {
            WCHAR full[MAX_PATH];
            BOOL directory = !!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
            size_t i;

            if (directory != (pass == 0) || !wcscmp(fd.cFileName, L".") ||
                !wcscmp(fd.cFileName, L"..") || !wcscmp(fd.cFileName, L"desktop.ini")) continue;
            if (!directory && !PathMatchSpecW(fd.cFileName, L"*.lnk") &&
                (listing->recent || !PathMatchSpecW(fd.cFileName, L"*.exe"))) continue;
            if (swprintf(full, MAX_PATH, L"%s\\%s", path, fd.cFileName) < 0) continue;
            if (listing->count == listing->capacity)
            {
                size_t capacity = listing->capacity ? 2 * listing->capacity : 64;
                struct file_menu_entry *entries = realloc(listing->entries, capacity * sizeof(*entries));
                if (!entries)
                {
                    FindClose(hFind);
                    return FALSE;
                }
                listing->entries = entries;
                listing->capacity = capacity;
            }
            i = listing->count++;
            lstrcpyW(listing->entries[i].path, full);
            listing->entries[i].time = fd.ftLastWriteTime;
            listing->entries[i].directory = directory;
            if (directory) scan_file_menu(listing, full);
            listing->entries[i].next = listing->count;
        } while ((!listing->recent || listing->count < 64) && FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    return TRUE;
}

static int compare_recent(const void *a, const void *b)
{
    return CompareFileTime(&((const struct file_menu_entry *)b)->time, &((const struct file_menu_entry *)a)->time);
}

static void read_file_menu(void *arg)
{
    static LONG seeded;
    struct file_menu_listing *listing = arg;

    if (listing->seed && !InterlockedCompareExchange(&seeded, 0, 0))
    {
        DWORD attrs = GetFileAttributesW(listing->path);
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) &&
            !InterlockedCompareExchange(&seeded, 1, 0))
            ensure_default_shortcuts(listing->path);
    }
    listing->complete = scan_file_menu(listing, listing->path);
    if (listing->recent && listing->count > 1)
        qsort(listing->entries, listing->count, sizeof(*listing->entries), compare_recent);
}

static const struct file_menu_listing *collect_file_menu(struct file_menu_slot *slot, ULONGLONG until);

static void start_file_menu(struct file_menu_slot *slot, int csidl, BOOL seed)
{
    struct file_menu_listing *listing;
    WCHAR path[MAX_PATH] = L"";

    SHGetFolderPathW(NULL, csidl | CSIDL_FLAG_DONT_VERIFY, NULL, 0, path);
    if (wcsicmp(slot->path, path))
    {
        clear_file_menu_slot(slot);
        lstrcpyW(slot->path, path);
    }
    collect_file_menu(slot, 0);
    if (slot->job || !path[0] || !(listing = calloc(1, sizeof(*listing)))) return;
    lstrcpyW(listing->path, path);
    listing->recent = csidl == CSIDL_RECENT;
    listing->seed = seed;
    slot->job = path_job_start(path, listing, read_file_menu, free_file_menu_listing);
    if (slot->job) slot->pending = listing;
    else free_file_menu_listing(listing);
}

static const struct file_menu_listing *collect_file_menu(struct file_menu_slot *slot, ULONGLONG until)
{
    ULONGLONG now = GetTickCount64();

    if (path_job_wait(slot->job, now < until ? (DWORD)(until - now) : 0))
    {
        if (slot->pending->complete)
        {
            free_file_menu_listing(slot->visible);
            slot->visible = slot->pending;
            path_job_take_context(slot->job);
            if (!slot->visible->recent) prefetch_programs_again = TRUE;
        }
        path_job_release(slot->job);
        slot->job = NULL;
        slot->pending = NULL;
    }
    return slot->visible;
}

static int program_icon_size(void)
{
    return max(16, shell_metric(SM_CXSMICON));
}

static void prefetch_program_icons(const struct file_menu_listing *listing, int size)
{
    unsigned int i, count = 0;

    for (i = 0; i < listing->count && count < MAX_PROGRAM_ENTRIES; ++i)
    {
        if (listing->entries[i].directory) continue;
        find_program_icon(listing->entries[i].path, listing->entries[i].time, size, TRUE);
        ++count;
    }
}

static void CALLBACK update_program_icons(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    unsigned int i;
    BOOL pending = FALSE;
    int size = program_icon_size();
    static int previous_size;

    for (i = 0; i < ARRAY_SIZE(programs_slots); ++i) collect_file_menu(&programs_slots[i], 0);

    for (i = 0; i < ARRAY_SIZE(programs_slots); ++i)
    {
        struct file_menu_slot *slot = &programs_slots[i];
        if (slot->visible && (prefetch_programs_again || size != previous_size))
            prefetch_program_icons(slot->visible, size);
        pending |= !!slot->job;
    }
    prefetch_programs_again = FALSE;
    previous_size = size;
    pending |= pump_program_icons();
    publish_program_icons(FALSE);
    if (pending)
    {
        UINT delay = path_job_poll_delay(&program_icons_since, FALSE);
        SetTimer(hwnd, id, delay > 50 ? delay : 10, update_program_icons);
    }
    else
    {
        program_icons_since = 0;
        KillTimer(hwnd, id);
    }
}

static void queue_program_icons(void)
{
    program_icons_since = GetTickCount64();
    if (g_startbutton_hwnd) SetTimer(g_startbutton_hwnd, IDT_PROGRAM_ICONS, 10, update_program_icons);
}

static void set_program_menu_icons(ULONGLONG until)
{
    unsigned int i;

    do
    {
        pump_program_icons();
        for (i = 0; i < g_program_count; ++i)
        {
            struct program_icon *entry = find_program_icon(g_program_paths[i], g_program_times[i], g_program_icon_size, FALSE);
            if (entry && !entry->ready) break;
        }
        if (i == g_program_count || GetTickCount64() >= until) break;
        Sleep(1);
    } while (TRUE);
    for (i = 0; i < g_program_count; ++i)
    {
        MENUITEMINFOW item = {sizeof(item), MIIM_BITMAP | MIIM_DATA};
        struct program_icon *entry = find_program_icon(g_program_paths[i], g_program_times[i], g_program_icon_size, FALSE);
        HICON icon = entry && entry->icon ? CopyIcon(entry->icon) : NULL;

        g_program_icon_shown[i] = icon && entry->ready;   /* a stand-in is replaced when the program's own comes */
        g_program_bitmaps[i] = icon ? icon_to_menu_bitmap(icon, g_program_icon_size)
                                    : get_shell32_icon_bitmap(0, g_program_icon_size);
        if (!g_program_bitmaps[i]) continue;
        item.hbmpItem = HBMMENU_CALLBACK;
        item.dwItemData = (ULONG_PTR)g_program_bitmaps[i];
        SetMenuItemInfoW(g_program_menus[i], 2000 + i, FALSE, &item);
        TRACE("initial Programs icon %s %s\n", debugstr_w(g_program_paths[i]),
              icon && !entry->generic ? "loaded" : "generic");
    }
    queue_program_icons();
}

static void append_programs(HMENU menu, const struct file_menu_entry *entries, size_t i, size_t end)
{
    for (; i < end; i = entries[i].next)
    {
        const WCHAR *filename = PathFindFileNameW(entries[i].path);

        if (entries[i].directory)
        {
            HMENU sub = find_existing_submenu(menu, filename);
            if (!sub)
            {
                if (!(sub = create_picture_menu())) continue;
                append_menu_item_icon(menu, MF_POPUP, (UINT_PTR)sub, filename, get_shell32_icon_bitmap(20, g_program_icon_size));
            }
            append_programs(sub, entries, i + 1, entries[i].next);
        }
        else if (g_program_count < MAX_PROGRAM_ENTRIES)
        {
            WCHAR title[MAX_PATH], *dot;
            lstrcpyW(title, filename);
            if ((dot = wcsrchr(title, '.'))) *dot = 0;
            if (menu_has_item(menu, title)) continue;
            lstrcpyW(g_program_paths[g_program_count], entries[i].path);
            g_program_times[g_program_count] = entries[i].time;
            g_program_menus[g_program_count] = menu;
            find_program_icon(entries[i].path, entries[i].time, g_program_icon_size, TRUE);
            append_menu_item_icon(menu, MF_STRING, 2000 + g_program_count++, title, NULL);
        }
    }
}

static void start_programs_listing(void)
{
    start_file_menu(&programs_slots[0], CSIDL_PROGRAMS, TRUE);
    start_file_menu(&programs_slots[1], CSIDL_COMMON_PROGRAMS, !programs_slots[0].path[0]);
    queue_program_icons();
}

static void populate_programs_menu(HMENU menu)
{
    ULONGLONG until = GetTickCount64() + 50;
    unsigned int i;

    g_program_count = 0;
    g_program_icon_size = program_icon_size();
    start_programs_listing();
    for (i = 0; i < ARRAY_SIZE(programs_slots); ++i)
    {
        const struct file_menu_listing *listing = collect_file_menu(&programs_slots[i], until);
        if (listing) append_programs(menu, listing->entries, 0, listing->count);
    }
    set_program_menu_icons(until);
}

/* ========================================================================= */
/*                         CLASSIC START MENU BANNER                         */
/* ========================================================================= */

static LRESULT CALLBACK startmenu_banner_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        HFONT font_bold, font_norm, old_font;
        LOGFONTW lf;
        int h, y;

        GetClientRect(hwnd, &rc);
        h = rc.bottom - rc.top;

        {
            struct start_skin *skin = startskin_get_active(STARTSKIN_TYPE_CLASSIC1);
            if (skin)
            {
                startskin_paint_banner(hdc, skin, &rc, L"Windows XP");
                EndPaint(hwnd, &ps);
                return 0;
            }
        }

        {
            /* the picture of the Windows shell (21 x 233), at the bottom of the menu; what is above is its top color */
            HBITMAP pic = shellres_bitmap(L"explorer", 167, 0);

            if (pic)
            {
                BITMAP bm;
                HDC mem = CreateCompatibleDC(hdc);
                HBITMAP prev = SelectObject(mem, pic);
                COLORREF top;
                HBRUSH brush;
                RECT fill = rc;

                GetObjectW(pic, sizeof(bm), &bm);
                top = GetPixel(mem, 0, 0);
                brush = CreateSolidBrush(top);
                fill.bottom = h - bm.bmHeight;
                if (fill.bottom > 0) FillRect(hdc, &fill, brush);
                DeleteObject(brush);
                BitBlt(hdc, 0, h - bm.bmHeight, bm.bmWidth, bm.bmHeight, mem, 0, 0, SRCCOPY);
                SelectObject(mem, prev);
                DeleteDC(mem);
                DeleteObject(pic);
                EndPaint(hwnd, &ps);
                return 0;
            }
        }

        /* Paint authentic Windows XP Classic banner gradient:
         * Black at top, transitioning through dark navy to vibrant blue, back to navy at bottom */
        for (y = 0; y < h; y++)
        {
            RECT line_rc;
            COLORREF col;
            float t = (float)y / (float)(h > 0 ? h : 1);

            line_rc.left = rc.left;
            line_rc.top = y;
            line_rc.right = rc.right;
            line_rc.bottom = y + 1;

            if (t < 0.35f)
            {
                float local_t = t / 0.35f;
                col = RGB(0, 0, (int)(128.0f * local_t));
            }
            else if (t < 0.80f)
            {
                float local_t = (t - 0.35f) / 0.45f;
                int r = (int)(16.0f * local_t);
                int g = (int)(132.0f * local_t);
                int b = 128 + (int)(80.0f * local_t);
                col = RGB(r, g, b);
            }
            else
            {
                float local_t = (t - 0.80f) / 0.20f;
                int r = (int)(16.0f * (1.0f - local_t));
                int g = (int)(132.0f * (1.0f - local_t));
                int b = 208 - (int)(80.0f * local_t);
                col = RGB(r, g, b);
            }

            SetBkColor(hdc, col);
            ExtTextOutW(hdc, 0, y, ETO_OPAQUE, &line_rc, NULL, 0, NULL);
        }

        /* 3D Bevel Edge: Top, Left, Bottom (flush with menu on right) */
        DrawEdge(hdc, &rc, EDGE_RAISED, BF_TOP | BF_LEFT | BF_BOTTOM);

        /* Rotated 90-degree vertical typography: "Windows XP" (Bold) and "Professional" (Regular) */
        memset(&lf, 0, sizeof(lf));
        lf.lfHeight = -shell_scale(14);
        lf.lfEscapement = 900;
        lf.lfOrientation = 900;
        lf.lfWeight = FW_BOLD;
        lstrcpyW(lf.lfFaceName, L"Tahoma");
        font_bold = CreateFontIndirectW(&lf);

        lf.lfWeight = FW_NORMAL;
        font_norm = CreateFontIndirectW(&lf);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));

        old_font = SelectObject(hdc, font_bold);
        TextOutW(hdc, shell_scale(4), h - shell_scale(8), L"Windows XP", 10);

        SelectObject(hdc, font_norm);
        TextOutW(hdc, shell_scale(4), h - shell_scale(110), L"Professional", 12);

        SelectObject(hdc, old_font);
        DeleteObject(font_bold);
        DeleteObject(font_norm);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

static void ensure_banner_class(void)
{
    static BOOL registered = FALSE;
    if (!registered)
    {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = startmenu_banner_proc;
        wc.hInstance = explorer_hInstance;
        wc.lpszClassName = STARTMENU_BANNER_CLASS;
        wc.hCursor = LoadCursorW(NULL, (const WCHAR *)IDC_ARROW);
        RegisterClassW(&wc);
        registered = TRUE;
    }
}

void startmenu_on_enter_menu_loop(void)
{
    HWND hMenuWnd = FindWindowW(L"#32768", NULL);
    if (hMenuWnd && g_banner_wnd)
    {
        RECT rcMenu;
        if (GetWindowRect(hMenuWnd, &rcMenu))
        {
            int menu_h = rcMenu.bottom - rcMenu.top;
            if (menu_h > 50)
            {
                int banner_w = shell_scale(22);
                int banner_overlap = shell_scale(2);
                SetWindowPos(g_banner_wnd, HWND_TOPMOST,
                             rcMenu.left - banner_w + banner_overlap, rcMenu.top,
                             banner_w, menu_h,
                             SWP_NOACTIVATE | SWP_SHOWWINDOW);
                InvalidateRect(g_banner_wnd, NULL, TRUE);
            }
        }
    }
}

/* Bringing the Start menu to the front when the Windows key or Ctrl+Esc opened it. The key went to the program in front, so
 * Wine takes the last input for that program's and refuses us the foreground: the Start menu showed, but the keyboard and a
 * full-screen program's hold on the pointer stayed with the program (BINT-48). Any program can post SC_TASKLIST to the shell, so
 * the refusal is overruled only when the keyboard hook saw the key, once per key. Attaching to the other program's input instead, as Alt+Tab does, would wait for a program that hangs. */
static LONG shell_key_pending;
static DWORD shell_key_time;

void shell_key_pressed(void)
{
    shell_key_time = GetTickCount();
    InterlockedExchange(&shell_key_pending, TRUE);
}

/* The program that was in front when the Start menu or the Run box opened: it is again when that is closed without a choice */
static HWND g_return_to;

static void remember_foreground(void)
{
    HWND hwnd = GetForegroundWindow();
    WCHAR cls[32];

    if (!hwnd || hwnd == g_startmenu_wnd) return;
    /* the taskbar is no window to return to: Run opened from the Start menu keeps the program from before the menu */
    if (GetClassNameW(hwnd, cls, ARRAY_SIZE(cls)) && !wcscmp(cls, L"Shell_TrayWnd")) return;
    g_return_to = hwnd;
}

static void take_foreground(HWND hwnd)
{
    BOOL key = InterlockedExchange(&shell_key_pending, FALSE);

    if (!SetForegroundWindow(hwnd) && key && GetTickCount() - shell_key_time <= 2000) NtUserSetForegroundWindowInternal(hwnd);
}

static void return_foreground(HWND from)
{
    HWND hwnd = g_return_to;

    g_return_to = NULL;
    if (hwnd && GetForegroundWindow() == from && IsWindowVisible(hwnd) && !IsIconic(hwnd)) SetForegroundWindow(hwnd);
}

/* XP opens the Run box in the lower-left corner just above the taskbar when started from the Start menu.
 * shell32 centers it, so move it from a CBT hook the first time its window is activated. */
static HHOOK g_run_hook;
static HWND g_run_owner;
static BOOL g_run_cancelled;

static LRESULT CALLBACK run_subclass_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR data)
{
    if (msg == WM_COMMAND && LOWORD(wparam) == IDCANCEL) g_run_cancelled = TRUE;
    return DefSubclassProc(hwnd, msg, wparam, lparam);
}

static LRESULT CALLBACK run_cbt_proc(int code, WPARAM wparam, LPARAM lparam)
{
    if (code == HCBT_ACTIVATE)
    {
        HWND dlg = (HWND)wparam;
        WCHAR cls[16];

        if (GetClassNameW(dlg, cls, ARRAY_SIZE(cls)) && !wcscmp(cls, L"#32770"))
        {
            RECT rc, tray;
            GetWindowRect(dlg, &rc);
            GetWindowRect(g_run_owner, &tray);
            SetWindowPos(dlg, NULL, tray.left + 14, tray.top - (rc.bottom - rc.top) - 14,
                         0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            SetWindowSubclass(dlg, run_subclass_proc, 0, 0);
            UnhookWindowsHookEx(g_run_hook);
            g_run_hook = NULL;
        }
    }
    return CallNextHookEx(g_run_hook, code, wparam, lparam);
}

static void run_dialog_inproc(HWND owner)
{
    void (WINAPI *pRunFileDlg)(HWND owner, HICON icon, const WCHAR *dir,
                               const WCHAR *title, const WCHAR *desc, DWORD flags);
    HMODULE hShell32 = LoadLibraryW(L"shell32.dll");
    if (hShell32)
    {
        pRunFileDlg = (void *)GetProcAddress(hShell32, (LPCSTR)61);
        if (pRunFileDlg)
        {
            g_run_owner = owner;
            g_run_cancelled = FALSE;
            remember_foreground();
            g_run_hook = SetWindowsHookExW(WH_CBT, run_cbt_proc, NULL, GetCurrentThreadId());
            pRunFileDlg(owner, NULL, NULL, NULL, NULL, 0);
            if (g_run_hook) { UnhookWindowsHookEx(g_run_hook); g_run_hook = NULL; }
            if (g_run_cancelled) return_foreground(owner);
        }
        FreeLibrary(hShell32);
    }
}

/* ========================================================================= */
/*                         CLASSIC START MENU POPUP                          */
/* ========================================================================= */

/* The special folder behind a Start menu command, -1 for others */
static int command_csidl(UINT cmd)
{
    switch (cmd)
    {
    case STARTMENU_CMD_MYDOCS:      return CSIDL_PERSONAL;
    case STARTMENU_CMD_RECENT_DOCS: return CSIDL_RECENT;
    case STARTMENU_CMD_PICTURES:    return CSIDL_MYPICTURES;
    case STARTMENU_CMD_MUSIC:       return CSIDL_MYMUSIC;
    case STARTMENU_CMD_MYCOMP:      return CSIDL_DRIVES;
    case STARTMENU_CMD_MYNET:       return CSIDL_NETWORK;
    case STARTMENU_CMD_PRINTERS:    return CSIDL_PRINTERS;
    default:                        return -1;
    }
}

/* The Group Policy restriction (Policies\Explorer) that removes a command of the Start menu, or NULL. What Windows
 * does: the command is gone from the menu, and a program or a shortcut that asks for it is refused too. */
static const WCHAR *command_restriction(UINT cmd)
{
    switch (cmd)
    {
    case STARTMENU_CMD_RUN:          return L"NoRun";
    case STARTMENU_CMD_SHUTDOWN:     return L"NoClose";
    case STARTMENU_CMD_LOGOFF:       return L"NoLogoff";
    case STARTMENU_CMD_CONTROLPANEL: return L"NoControlPanel";
    case STARTMENU_CMD_NETWORK:
    case STARTMENU_CMD_PRINTERS:     return L"NoSetFolders";
    case STARTMENU_CMD_TASKBAR_PROPS: return L"NoSetTaskbar";
    case STARTMENU_CMD_SEARCH:
    case STARTMENU_CMD_SEARCH_COMPUTERS: return L"NoFind";
    case STARTMENU_CMD_HELP:         return L"NoSMHelp";
    case STARTMENU_CMD_PROGACCESS:   return L"NoSMConfigurePrograms";
    case STARTMENU_CMD_UPDATE:       return L"NoWindowsUpdate";
    case STARTMENU_CMD_MYDOCS:       return L"NoSMMyDocs";
    case STARTMENU_CMD_RECENT_DOCS:  return L"NoRecentDocsMenu";
    case STARTMENU_CMD_MYNET:        return L"NoNetHood";
    }
    return NULL;
}

/* Commands whose target does not exist on Wine/Linux yet (kept with their IDs for later work). */
static BOOL command_unavailable(UINT cmd)
{
    switch (cmd)
    {
    case STARTMENU_CMD_HELP:
    case STARTMENU_CMD_PROGACCESS:
    case STARTMENU_CMD_UPDATE:
    case STARTMENU_CMD_CATALOG:
    case STARTMENU_CMD_SEARCH_COMPUTERS:
        return TRUE;
    default:
        return FALSE;
    }
}

static BOOL command_allowed(UINT cmd)
{
    const WCHAR *name = command_restriction(cmd);

    /* Control Panel and Printers are removed from the Settings menu by NoSetFolders too */
    if (cmd == STARTMENU_CMD_CONTROLPANEL && shell_restricted(L"NoSetFolders")) return FALSE;
    return !name || !shell_restricted(name);
}

/* a command of the Classic menu, unless a restriction removes it */
static void append_allowed(HMENU menu, UINT_PTR cmd, const WCHAR *label, HBITMAP bitmap)
{
    UINT flags = MF_STRING | (command_unavailable((UINT)cmd) ? MF_GRAYED : 0);
    if (command_allowed((UINT)cmd)) append_menu_item_icon(menu, flags, cmd, label, bitmap);
}

/* a cascade, left out when every item of it is */
static void append_cascade(HMENU menu, HMENU sub, const WCHAR *label, HBITMAP bitmap)
{
    if (GetMenuItemCount(sub) > 0) append_menu_item_icon(menu, MF_POPUP, (UINT_PTR)sub, label, bitmap);
    else DestroyMenu(sub);
}

static void launch_start_client(const WCHAR *category, const WCHAR *fallback_file, const WCHAR *fallback_params)
{
    START_CLIENT client;

    if (startclients_resolve(category, &client) && client.cmd[0])
    {
        WCHAR exe[MAX_PATH], args[MAX_PATH * 2];
        startclients_split_cmd(client.cmd, exe, ARRAY_SIZE(exe), args, ARRAY_SIZE(args));
        if (exe[0])
        {
            ShellExecuteW(NULL, L"open", exe, args[0] ? args : NULL, NULL, SW_SHOWNORMAL);
            return;
        }
    }
    ShellExecuteW(NULL, L"open", fallback_file, fallback_params, NULL, SW_SHOWNORMAL);
}

/* What a command of either Start menu (Classic or Windows XP style) does */
static void run_start_command(UINT cmd, HWND tray)
{
    static const struct { UINT cmd; const WCHAR *file, *params; } programs[] =
    {
        { 3001,                       L"wmplayer.exe", NULL },
        { 3002,                       L"notepad.exe", NULL },
        { 3003,                       L"calc.exe", NULL },
        { 3004,                       L"mspaint.exe", NULL },
        { 3005,                       L"cmd.exe", NULL },
        { STARTMENU_CMD_CONTROLPANEL, L"control.exe", NULL },
        { STARTMENU_CMD_NETWORK,      L"control.exe", L"ncpa.cpl" },
        { STARTMENU_CMD_PROGACCESS,   L"control.exe", L"appwiz.cpl,,3" },
        { STARTMENU_CMD_HELP,         L"hh.exe", NULL },
        { STARTMENU_CMD_CATALOG,      L"iexplore.exe", L"http://go.microsoft.com/fwlink/?LinkId=374" },
        { STARTMENU_CMD_UPDATE,       L"wupdmgr.exe", NULL },
        /* the Search Companion; SHFindFiles is still a stub in Wine */
        { STARTMENU_CMD_SEARCH,       L"explorer.exe", L"::{e17d4fc0-5564-11d1-83f2-00a0c90dc849}" },
        { STARTMENU_CMD_SEARCH_COMPUTERS, L"explorer.exe", L"::{e17d4fc0-5564-11d1-83f2-00a0c90dc849}" },
    };
    int i, csidl = command_csidl(cmd);

    if (!command_allowed(cmd) || command_unavailable(cmd)) return;
    if (cmd == STARTMENU_CMD_INTERNET)
    {
        launch_start_client(L"StartMenuInternet", L"iexplore.exe", NULL);
        return;
    }
    if (cmd == STARTMENU_CMD_EMAIL)
    {
        launch_start_client(L"Mail", L"mailto:", NULL);
        return;
    }

    if (csidl >= 0)
    {
        shellfolder_open(csidl, FALSE);
        return;
    }
    for (i = 0; i < ARRAY_SIZE(programs); i++)
    {
        if (programs[i].cmd != cmd) continue;
        ShellExecuteW(NULL, L"open", programs[i].file, programs[i].params, NULL, SW_SHOWNORMAL);
        return;
    }
    switch (cmd)
    {
    case STARTMENU_CMD_CONNECT_TO:
        wlan_dialog_show(tray);
        break;
    case STARTMENU_CMD_RUN:
        run_dialog_inproc(tray);
        break;
    case STARTMENU_CMD_TASKBAR_PROPS:
        taskbar_props_show(tray);
        break;
    case STARTMENU_CMD_LOGOFF:
        power_mgmt_show_logoff_dialog(tray);
        break;
    case STARTMENU_CMD_SHUTDOWN:
        power_mgmt_show_shutdown_dialog(tray);
        break;
    }
}

/* Esc, or the key or button that opened the menu */
static void close_start_menu(void)
{
    HWND hwnd = GetForegroundWindow() == g_startmenu_wnd ? g_return_to : NULL;

    InterlockedExchange(&shell_key_pending, FALSE);   /* the key that closes the menu is used up by that */
    if (!g_startmenu_wnd || !IsWindowVisible(g_startmenu_wnd))
    {
        EndMenu();   /* the classic menu: show_classic_start_menu does the rest */
        return;
    }
    g_return_to = NULL;
    /* hidden first: hiding the active window activates the taskbar, which could take the front from the program again */
    startmenu_view_hide();
    if (hwnd && IsWindowVisible(hwnd) && !IsIconic(hwnd)) SetForegroundWindow(hwnd);
}

static BOOL g_classic_menu_tracking;
static START_SETTINGS g_start;

static HHOOK g_menu_hook;
static BOOL g_menu_mouse_move;   /* the menu is handling a movement of the mouse */
static HMENU g_held_menu;        /* the cascade that movement has selected, kept closed */
static UINT g_held_pos;

static void panel_menu_mouse_move(const MSG *msg);

static void release_held_cascade(void)
{
    if (g_held_menu) EnableMenuItem(g_held_menu, g_held_pos, MF_BYPOSITION | MF_ENABLED);
    g_held_menu = NULL;
}

/* sees every message of the menu loop before the menu does */
static LRESULT CALLBACK menu_filter_proc(int code, WPARAM wparam, LPARAM lparam)
{
    if (code == MSGF_MENU)
    {
        const MSG *msg = (const MSG *)lparam;

        release_held_cascade();
        g_menu_mouse_move = msg->message == WM_MOUSEMOVE;
        if (g_menu_mouse_move) panel_menu_mouse_move(msg);
    }
    return CallNextHookEx(g_menu_hook, code, wparam, lparam);
}

/* "Open submenus when I pause on them with my mouse" switched off: a click or a key opens them. The menus of win32u
 * open a cascade as soon as the mouse selects it (MenuShowDelay is not looked at), but not one that is disabled: so
 * it is, from its WM_MENUSELECT to the next message. That concerns this menu alone, no setting of the system. */
void startmenu_view_menu_select(WPARAM wparam, LPARAM lparam)
{
    UINT flags = HIWORD(wparam);

    if (!g_menu_hook || g_start.hover_open || !g_menu_mouse_move || flags == 0xffff || !lparam) return;
    if (!(flags & MF_POPUP) || (flags & (MF_GRAYED | MF_DISABLED | MF_MOUSESELECT))) return;
    g_held_menu = (HMENU)lparam;
    g_held_pos = LOWORD(wparam);
    EnableMenuItem(g_held_menu, g_held_pos, MF_BYPOSITION | MF_DISABLED);
}

/* a menu of the Start menu, with the hover setting */
static UINT track_start_popup(HMENU menu, UINT flags, int x, int y, HWND hwnd)
{
    UINT cmd;

    g_menu_mouse_move = FALSE;
    g_menu_hook = SetWindowsHookExW(WH_MSGFILTER, menu_filter_proc, NULL, GetCurrentThreadId());
    cmd = TrackPopupMenu(menu, flags, x, y, 0, hwnd, NULL);
    if (g_menu_hook) UnhookWindowsHookEx(g_menu_hook);
    g_menu_hook = NULL;
    release_held_cascade();
    return cmd;
}

/* The taskbar is not the active window any more. The classic menu ends then, like the two-column one: on Wayland its menu loop never
 * sees a click on a window of another program (BINT-56). */
void startmenu_view_tray_deactivated(void)
{
    if (g_classic_menu_tracking) EndMenu();
}

static void show_classic_start_menu(HWND tray_hwnd, const RECT *btn_rect)
{
    HMENU hMenu = CreatePopupMenu();
    HMENU hPrograms = create_picture_menu();
    HMENU hDocuments = create_picture_menu();
    HMENU hSettings = create_picture_menu();
    HMENU hSearch = create_picture_menu();
    WCHAR my_docs[MAX_PATH];
    WCHAR username[128];
    WCHAR logoff_label[256];
    UINT cmd;
    int banner_w = shell_scale(22);
    int banner_overlap = shell_scale(2);
    int estimated_h = shell_scale(360);
    int banner_x = btn_rect->left;
    int banner_y = btn_rect->top - estimated_h;
    struct start_skin *skin = startskin_get_active(STARTSKIN_TYPE_CLASSIC1);

    if (skin)
    {
        if (skin->main_bitmap_slices_x[1] == 0 && skin->caption_bitmap.hbmp == NULL && skin->caption_width == 0)
            banner_w = 0;
        else if (skin->caption_width > 0)
            banner_w = skin->caption_width;
    }

    HBITMAP bm_progacc;
    HBITMAP bm_catalog;
    HBITMAP bm_update;
    HBITMAP bm_prog;
    HBITMAP bm_doc;
    HBITMAP bm_set;
    HBITMAP bm_srch;
    HBITMAP bm_help;
    HBITMAP bm_run;
    HBITMAP bm_logoff;
    HBITMAP bm_shut;

    startsettings_load(&g_start);

    /* Current username */
    get_display_user_name(username, ARRAY_SIZE(username));
    _snwprintf(logoff_label, 256, L"&Log Off %s...", username);

    /* Enumerate Programs hierarchy */
    populate_programs_menu(hPrograms);
    populate_linux_programs(hPrograms);

    /* Documents Submenu */
    if (SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, my_docs) == S_OK)
        append_allowed(hDocuments, STARTMENU_CMD_MYDOCS, L"My &Documents", get_shell32_icon_bitmap(235, shell_scale(16)));

    /* Settings Submenu */
    append_allowed(hSettings, STARTMENU_CMD_CONTROLPANEL, L"&Control Panel", get_shell32_icon_bitmap(137, shell_scale(16)));
    append_allowed(hSettings, STARTMENU_CMD_NETWORK, L"&Network Connections", get_shell32_icon_bitmap(175, shell_scale(16)));
    append_allowed(hSettings, STARTMENU_CMD_PRINTERS, L"&Printers and Faxes", get_shell32_icon_bitmap(138, shell_scale(16)));
    if (GetMenuItemCount(hSettings) > 0 && command_allowed(STARTMENU_CMD_TASKBAR_PROPS))
        AppendMenuW(hSettings, MF_SEPARATOR, 0, NULL);
    append_allowed(hSettings, STARTMENU_CMD_TASKBAR_PROPS, L"&Taskbar and Start Menu", get_shell32_icon_bitmap(40, shell_scale(16)));

    /* Search Submenu */
    append_allowed(hSearch, STARTMENU_CMD_SEARCH, L"For &Files or Folders...", get_shell32_icon_bitmap(23, shell_scale(16)));
    append_allowed(hSearch, STARTMENU_CMD_SEARCH_COMPUTERS, L"For &Computers...", get_shell32_icon_bitmap(135, shell_scale(16)));

    /* Load authentic icon bitmaps from shell32 (24x24 for authentic Windows XP classic scale) */
    bm_progacc = get_padded_icon_bitmap_app(L"setprogramaccess.exe", 37, shell_scale(32), shell_scale(2), shell_scale(8)); /* Set Program Access and Defaults */

    bm_catalog = get_padded_icon_bitmap(14, shell_scale(32), shell_scale(2), shell_scale(8));  /* Windows Catalog */
    bm_update  = get_padded_icon_bitmap(47, shell_scale(32), shell_scale(2), shell_scale(8));  /* Windows Update */
    bm_prog    = get_padded_icon_bitmap(20, shell_scale(32), shell_scale(2), shell_scale(8));   /* Programs */
    bm_doc     = get_padded_icon_bitmap(21, shell_scale(32), shell_scale(2), shell_scale(8));   /* Documents */
    bm_set     = get_padded_icon_bitmap(22, shell_scale(32), shell_scale(2), shell_scale(8));  /* Settings */
    bm_srch    = get_padded_icon_bitmap(23, shell_scale(32), shell_scale(2), shell_scale(8));  /* Search */
    bm_help    = get_padded_icon_bitmap(24, shell_scale(32), shell_scale(2), shell_scale(8));  /* Help */
    bm_run     = get_padded_icon_bitmap(25, shell_scale(32), shell_scale(2), shell_scale(8));  /* Run */
    bm_logoff  = get_padded_icon_bitmap(45, shell_scale(32), shell_scale(2), shell_scale(8));  /* Log Off key */
    bm_shut    = get_padded_icon_bitmap(28, shell_scale(32), shell_scale(2), shell_scale(8));  /* Turn Off red button */

    {
        /* no room for check marks: the pictures start at the left edge, like on Windows */
        MENUINFO mi = { sizeof(mi), MIM_STYLE, MNS_NOCHECK };
        SetMenuInfo(hMenu, &mi);
    }
    /* Top Pinned Items */
    append_allowed(hMenu, STARTMENU_CMD_PROGACCESS, L"Set Pr&ogram Access and Defaults", bm_progacc);
    append_allowed(hMenu, STARTMENU_CMD_CATALOG, L"Windows &Catalog", bm_catalog);
    append_allowed(hMenu, STARTMENU_CMD_UPDATE, L"Windows &Update", bm_update);
    if (GetMenuItemCount(hMenu) > 0) AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);

    /* Cascading and Single Standard Items */
    append_menu_item_icon(hMenu, MF_POPUP, (UINT_PTR)hPrograms, L"&Programs", bm_prog);
    append_cascade(hMenu, hDocuments, L"&Documents", bm_doc);
    append_cascade(hMenu, hSettings, L"&Settings", bm_set);
    append_cascade(hMenu, hSearch, L"Sea&rch", bm_srch);
    append_allowed(hMenu, STARTMENU_CMD_HELP, L"&Help and Support", bm_help);
    append_allowed(hMenu, STARTMENU_CMD_RUN, L"&Run...", bm_run);
    if (command_allowed(STARTMENU_CMD_LOGOFF) || command_allowed(STARTMENU_CMD_SHUTDOWN))
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    append_allowed(hMenu, STARTMENU_CMD_LOGOFF, logoff_label, bm_logoff);
    append_allowed(hMenu, STARTMENU_CMD_SHUTDOWN, L"T&urn Off Computer...", bm_shut);

    /* Show Companion Vertical Gradient Banner Window */
    if (banner_w > 0)
    {
        ensure_banner_class();
        if (!g_banner_wnd)
        {
            g_banner_wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                                           STARTMENU_BANNER_CLASS, NULL,
                                           WS_POPUP | WS_CLIPSIBLINGS,
                                           banner_x, banner_y, banner_w, estimated_h,
                                           tray_hwnd, NULL, explorer_hInstance, NULL);
        }
        else
        {
            SetWindowPos(g_banner_wnd, HWND_TOPMOST, banner_x, banner_y, banner_w, estimated_h,
                         SWP_NOACTIVATE);
        }
        ShowWindow(g_banner_wnd, SW_SHOWNOACTIVATE);
    }

    g_startmenu_open = TRUE;
    g_button_pressed = TRUE;
    update_startbutton_tip();
    InvalidateRect(g_startbutton_hwnd, NULL, FALSE);
    UpdateWindow(g_startbutton_hwnd);

    g_return_to = NULL;
    remember_foreground();
    take_foreground(tray_hwnd);
    SetTimer(tray_hwnd, 9999, 15, NULL);
    g_classic_menu_tracking = TRUE;
    cmd = track_start_popup(hMenu, TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_RETURNCMD,
                            btn_rect->left + banner_w - banner_overlap, btn_rect->top, tray_hwnd);
    g_classic_menu_tracking = FALSE;
    KillTimer(tray_hwnd, 9999);
    /* closed by a click elsewhere: what was clicked gets the front */
    if (!cmd && GetAsyncKeyState(VK_LBUTTON) >= 0 && GetAsyncKeyState(VK_RBUTTON) >= 0) return_foreground(tray_hwnd);

    if (banner_w > 0 && g_banner_wnd)
        ShowWindow(g_banner_wnd, SW_HIDE);
    g_startmenu_open = FALSE;
    g_button_pressed = FALSE;
    update_startbutton_tip();
    g_last_close_tick = GetTickCount();
    InvalidateRect(g_startbutton_hwnd, NULL, FALSE);
    UpdateWindow(g_startbutton_hwnd);

    DestroyMenu(hMenu);
    free_menu_bitmaps();

    if (cmd >= 2000 && (cmd - 2000) < g_program_count)
        ShellExecuteW(NULL, L"open", g_program_paths[cmd - 2000], NULL, NULL, SW_SHOWNORMAL);
    else if (cmd && !launch_linux_program(cmd, tray_hwnd))
        run_start_command(cmd, tray_hwnd);
}

/* ========================================================================= */
/*                   TWO-COLUMN WINDOWS XP START MENU                        */
/* ========================================================================= */

static HWND g_tray_parent = NULL;

/* ---- Start panel: layout and drawing come from the visual style's StartPanel class ----
 * Sizes, margins, colors and images are read from the active style (DefaultPaneSize, ContentMargins, TextColor,
 * HotTracking ...).  Without a visual style the panel uses plain system colors with the same layout. */

enum { ZONE_USER, ZONE_PROG, ZONE_MORE, ZONE_PLACES, ZONE_LOGOFF, ZONE_COUNT };

#define CMD_ALL_PROGRAMS 100
#define START_SIZE(name) panel_scale(g_start_sizes->name)   /* a size of the present style, see wextheme.h */
#define PANEL_PINNED_H   panel_row_height(g_start_sizes->client_row, 2)
#define PANEL_MFU_H      panel_row_height(g_start.large_icons ? g_start_sizes->program_row : g_start_sizes->program_row_small, 1)
#define PANEL_PLACE_H    panel_row_height(g_start_sizes->place_row, 1)
#define PANEL_SEP_H      START_SIZE(separator)
#define PANEL_MAX_PINNED 100   /* as many as are kept (startsettings.c) */
#define PANEL_MAX_MFU    30
#define PANEL_MAX_ITEMS  (PANEL_MAX_PINNED + PANEL_MAX_MFU + 24)

typedef struct _PANEL_ITEM
{
    RECT rc;
    const WCHAR *title;
    const WCHAR *subtitle;
    const WCHAR *exe;
    int icon_idx;
    int zone;
    UINT cmd;
    BOOL bold;
    BOOL sep;
    BOOL gray;
} PANEL_ITEM;

typedef struct _LEFT_ITEM
{
    const WCHAR *title;
    const WCHAR *exe;
    int shell_icon_idx;
    UINT cmd;
} LEFT_ITEM;

static const LEFT_ITEM g_left_frequent[] =
{
    { L"Windows Media Player", NULL, -2, 3001 },
    { L"Notepad",              L"notepad.exe",  -152, 3002 },
    { L"Calculator",           L"calc.exe",     -2, 3003 },
    { L"Paint",                L"mspaint.exe",  -226, 3004 },
    { L"Command Prompt",       L"cmd.exe",      -3,  3005 }
};
#define NUM_LEFT_FREQUENT (sizeof(g_left_frequent)/sizeof(g_left_frequent[0]))

typedef struct _RIGHT_ITEM
{
    const WCHAR *title;
    int icon_idx;
    BOOL is_bold;
    BOOL is_separator;
    UINT cmd;
} RIGHT_ITEM;

static const RIGHT_ITEM g_right_items[] =
{
    { L"My Documents",                 -235, TRUE,  FALSE, STARTMENU_CMD_MYDOCS },
    { L"My Recent Documents",          -21, FALSE, FALSE, STARTMENU_CMD_RECENT_DOCS },
    { L"My Pictures",                  -236, FALSE, FALSE, STARTMENU_CMD_PICTURES },
    { L"My Music",                     -237, FALSE, FALSE, STARTMENU_CMD_MUSIC },
    { L"My Computer",                  -16, TRUE,  FALSE, STARTMENU_CMD_MYCOMP },
    { L"My Network Places",            -18, FALSE, FALSE, STARTMENU_CMD_MYNET },
    { NULL,                            0,   FALSE, TRUE,  0 },
    { L"Control Panel",                -137, FALSE, FALSE, STARTMENU_CMD_CONTROLPANEL },
    { L"Set Program Access and Defaults", -37, FALSE, FALSE, STARTMENU_CMD_PROGACCESS },
    { L"Connect To",                   -175, FALSE, FALSE, STARTMENU_CMD_CONNECT_TO },
    { L"Printers and Faxes",           -138, FALSE, FALSE, STARTMENU_CMD_PRINTERS },
    { NULL,                            0,   FALSE, TRUE,  0 },
    { L"Help and Support",             -24, FALSE, FALSE, STARTMENU_CMD_HELP },
    { L"Search",                       -23, FALSE, FALSE, STARTMENU_CMD_SEARCH },
    { L"Run...",                       -25, FALSE, FALSE, STARTMENU_CMD_RUN }
};
#define NUM_RIGHT_ITEMS (sizeof(g_right_items)/sizeof(g_right_items[0]))

static const THEME_START_SIZES *g_start_sizes;    /* chosen in panel_layout() */
static int g_text_height;        /* of a name in the modern menu, whose rows grow with it */
static PANEL_ITEM g_panel[PANEL_MAX_ITEMS];
static int g_panel_n;
/* The item of the keyboard and the one under the mouse.  Most styles have one mark for both: it is where the focus is, and a mouse that
 * moves takes the focus along.  In the modern menu the mouse has a plate and leaves the focus alone, which has a frame. */
static int g_panel_focus = -1;
static int g_panel_mouse = -1;
static BOOL g_panel_keys;        /* the modern menu shows the frame and the underlined letters once the keyboard is used */
static int g_panel_press = -1;   /* the item on which the button of the mouse went down */
static int g_panel_sub = -1;     /* the item whose submenu is open */
static RECT g_zone[ZONE_COUNT];
static SIZE g_panel_size = { 380, 440 };
static POINT g_panel_corner;     /* of the screen: the lower left one */
static int g_panel_room;         /* the height there is above it */
static int g_panel_wide;         /* the width of the work area */

/* The two columns between the user and the footer.  Each scrolls for itself when its items need more height than the screen has;
 * "All Programs" stays below the programs. */
static struct panel_column
{
    RECT view;       /* where its items can be seen */
    int height;      /* of all of them */
    int pos;         /* scrolled down by */
    HWND bar;
} g_column[2];

static struct panel_column *zone_column(int zone)
{
    return zone == ZONE_PROG ? &g_column[0] : zone == ZONE_PLACES ? &g_column[1] : NULL;
}

static BOOL column_scrolls(const struct panel_column *col)
{
    return col->height > col->view.bottom - col->view.top;
}

/* The area of a column, less the scroll bar if it needs one; gives the place of the first item */
static int column_begin(struct panel_column *col, RECT *c, int height)
{
    int room = max(c->bottom - c->top, 0);

    if (height > room) c->right -= GetSystemMetrics(SM_CXVSCROLL);
    col->view = *c;
    col->height = height;
    col->pos = min(col->pos, max(height - room, 0));
    return c->top - col->pos;
}

/* A skin follows the DPI as the panel does: startskin_load() gives its pictures and measures at the DPI */
#define panel_scale shell_scale

static int panel_row_height(int row, int lines)
{
    return max(panel_scale(row), lines * g_text_height + (g_text_height ? panel_scale(8) : 0));
}

/* The entries of the places that open a menu beside them */
static BOOL has_flyout(UINT cmd)
{
    return cmd == STARTMENU_CMD_RECENT_DOCS || (cmd == STARTMENU_CMD_CONNECT_TO && g_start.connect_to == START_MENU);
}

static BOOL pane_size(HTHEME theme, int part, int *w, int *h)
{
    RECT r;
    if (!theme || FAILED(GetThemeRect(theme, part, 0, TMT_DEFAULTPANESIZE, &r))) return FALSE;
    if (r.right - r.left <= 0 || r.bottom - r.top <= 0) return FALSE;
    *w = panel_scale(r.right - r.left);
    *h = panel_scale(r.bottom - r.top);
    return TRUE;
}

static MARGINS content_margins(HTHEME theme, int part)
{
    MARGINS m = {0};
    if (theme) GetThemeMargins(theme, NULL, part, 0, TMT_CONTENTMARGINS, NULL, &m);
    m.cxLeftWidth = panel_scale(m.cxLeftWidth);
    m.cxRightWidth = panel_scale(m.cxRightWidth);
    m.cyTopHeight = panel_scale(m.cyTopHeight);
    m.cyBottomHeight = panel_scale(m.cyBottomHeight);
    return m;
}

static HFONT panel_font(BOOL bold)
{
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    shell_nonclient_metrics(&ncm);
    ncm.lfMessageFont.lfWeight = bold ? FW_BOLD : FW_NORMAL;
    return CreateFontIndirectW(&ncm.lfMessageFont);
}

static int text_width(HDC hdc, HFONT font, const WCHAR *s)
{
    SIZE size;
    HFONT old = SelectObject(hdc, font);
    GetTextExtentPoint32W(hdc, s, lstrlenW(s), &size);
    SelectObject(hdc, old);
    return size.cx;
}

static PANEL_ITEM *panel_add(int zone, const RECT *rc, UINT cmd)
{
    PANEL_ITEM *item;
    if (g_panel_n >= PANEL_MAX_ITEMS) return &g_panel[PANEL_MAX_ITEMS - 1];
    item = &g_panel[g_panel_n++];
    memset(item, 0, sizeof(*item));
    item->zone = zone;
    item->rc = *rc;
    item->cmd = cmd;
    return item;
}

static START_PROGRAM g_dyn[PANEL_MAX_PINNED + PANEL_MAX_MFU];
static int g_dyn_n;
static int g_pinned_n;
static WCHAR g_internet_name[128];
static WCHAR g_internet_exe[MAX_PATH];
static WCHAR g_email_name[128];
static WCHAR g_email_exe[MAX_PATH];

static BOOL right_item_visible(UINT cmd)
{
    if (!command_allowed(cmd)) return FALSE;
    switch (cmd)
    {
    case STARTMENU_CMD_MYDOCS:       return g_start.my_docs != START_HIDE;
    case STARTMENU_CMD_RECENT_DOCS:  return g_start.recent_docs;
    case STARTMENU_CMD_PICTURES:     return g_start.my_pics != START_HIDE;
    case STARTMENU_CMD_MUSIC:        return g_start.my_music != START_HIDE;
    case STARTMENU_CMD_MYCOMP:       return g_start.my_computer != START_HIDE;
    case STARTMENU_CMD_MYNET:        return g_start.net_places != START_HIDE;
    case STARTMENU_CMD_CONTROLPANEL: return g_start.control_panel != START_HIDE;
    case STARTMENU_CMD_PROGACCESS:   return g_start.program_access != START_HIDE;
    case STARTMENU_CMD_CONNECT_TO:   return g_start.connect_to != START_HIDE;
    case STARTMENU_CMD_PRINTERS:     return g_start.printers != START_HIDE;
    case STARTMENU_CMD_HELP:         return g_start.help != START_HIDE;
    case STARTMENU_CMD_SEARCH:       return g_start.search != START_HIDE;
    case STARTMENU_CMD_RUN:          return g_start.run != START_HIDE;
    }
    return TRUE;
}

static int places_height(void)
{
    BOOL any_before = FALSE, sep_pending = FALSE;
    unsigned int i;
    int height = 0;

    for (i = 0; i < NUM_RIGHT_ITEMS; i++)
    {
        if (g_right_items[i].is_separator) { sep_pending = any_before; continue; }
        if (!right_item_visible(g_right_items[i].cmd)) continue;
        if (sep_pending) height += PANEL_SEP_H;
        height += PANEL_PLACE_H;
        sep_pending = FALSE;
        any_before = TRUE;
    }
    return height;
}

/* The columns of the modern menu: the right one is as wide as its longest name needs; where the screen has no room for both the left one
 * gives way first */
static void modern_columns(HDC hdc, HFONT font, int *left, int *right)
{
    int room = max(g_panel_wide - 2 * START_SIZE(gap), 0), wide = START_SIZE(right_width);
    unsigned int i;

    for (i = 0; i < NUM_RIGHT_ITEMS; i++)
    {
        UINT cmd = g_right_items[i].cmd;

        if (g_right_items[i].is_separator || !right_item_visible(cmd)) continue;
        wide = max(wide, 2 * START_SIZE(margin) + 2 * START_SIZE(icon_left) + START_SIZE(place_icon) + START_SIZE(place_icon_gap) +
                         text_width(hdc, font, g_right_items[i].title) + (has_flyout(cmd) ? panel_scale(16) : 0));
    }
    *left = START_SIZE(left_width);
    if (*left + wide > room) *left = max(START_SIZE(left_least), room - wide);
    *right = min(wide, max(room - *left, START_SIZE(left_least)));
}

/* Build zones and item rectangles from the style's pane sizes.  The columns grow with what is in them up to the room on the screen.  As on
 * Windows XP the most used programs give way then, the last one first; what still has no room, scrolls (XP leaves it out). */
static void panel_layout(void)
{
    HTHEME theme = theme_open(NULL, L"StartPanel");
    struct start_skin *skin = startskin_get_active(STARTSKIN_TYPE_CLASSIC2);
    int W, hu, hp, hm, hpl, hl, wl, w, h;
    MARGINS mp, mm, mpl;
    RECT r, c;
    HDC hdc = GetDC(NULL);
    HFONT bold;
    BOOL own_bold = FALSE;
    unsigned int i;
    int y, row, sep_h, fixed_h, places_h, grow, mfu, room;

    startsettings_load(&g_start);
    g_start_sizes = theme_start_sizes(skin != NULL);
    g_text_height = 0;
    W = panel_scale(g_start_sizes->left_width + g_start_sizes->right_width); wl = START_SIZE(left_width);
    hu = START_SIZE(user_height); hm = START_SIZE(more_height); hpl = START_SIZE(middle_height); hl = START_SIZE(footer_height);
    hp = panel_scale(g_start_sizes->middle_height - g_start_sizes->more_height);
    if (g_start_sizes->modern)
    {
        MARGINS round_rows = { START_SIZE(margin), START_SIZE(margin), START_SIZE(margin), START_SIZE(margin) };
        TEXTMETRICW tm;
        HFONT font = panel_font(FALSE), old = SelectObject(hdc, font);
        int wr;

        if (GetTextMetricsW(hdc, &tm)) g_text_height = tm.tmHeight;
        SelectObject(hdc, old);
        modern_columns(hdc, font, &wl, &wr);
        DeleteObject(font);
        W = wl + wr;
        hm = PANEL_SEP_H + PANEL_PINNED_H + START_SIZE(margin);
        hp = hpl - hm;
        mp = mm = mpl = round_rows;
        mp.cyBottomHeight = 0;
        mm.cyTopHeight = PANEL_SEP_H;
    }
    else if (skin)
    {
        startskin_get_panel_metrics(skin, &W, &hu, &wl, &hp, &hpl, &hl);
        if (skin->main_padding.left || skin->main_padding.right || skin->main_padding.top || skin->main_padding.bottom)
        {
            mp.cxLeftWidth = skin->main_padding.left;
            mp.cxRightWidth = skin->main_padding.right;
            mp.cyTopHeight = skin->main_padding.top;
            mp.cyBottomHeight = skin->main_padding.bottom;
        }
        else
        {
            mp = content_margins(theme, SPP_PROGLIST);
        }
        mm = content_margins(theme, SPP_MOREPROGRAMS);
        if (skin->main2_padding.left || skin->main2_padding.right || skin->main2_padding.top || skin->main2_padding.bottom)
        {
            mpl.cxLeftWidth = skin->main2_padding.left;
            mpl.cxRightWidth = skin->main2_padding.right;
            mpl.cyTopHeight = skin->main2_padding.top;
            mpl.cyBottomHeight = skin->main2_padding.bottom;
        }
        else
        {
            mpl = content_margins(theme, SPP_PLACESLIST);
        }
    }
    else
    {
        if (pane_size(theme, SPP_USERPANE, &w, &h)) { W = w; hu = h; }
        if (pane_size(theme, SPP_PROGLIST, &w, &h)) { wl = w; hp = h; }
        if (pane_size(theme, SPP_MOREPROGRAMS, &w, &h)) hm = h;
        if (pane_size(theme, SPP_PLACESLIST, &w, &h)) hpl = h;
        if (pane_size(theme, SPP_LOGOFF, &w, &h)) hl = h;
        mp = content_margins(theme, SPP_PROGLIST);
        mm = content_margins(theme, SPP_MOREPROGRAMS);
        mpl = content_margins(theme, SPP_PLACESLIST);
    }
    if (theme) CloseThemeData(theme);

    if (skin && skin->main_item.font)
        bold = skin->main_item.font;
    else
    {
        bold = panel_font(g_start_sizes->bold);
        own_bold = TRUE;
    }

    row = PANEL_MFU_H;
    g_pinned_n = startprograms_pinned(g_dyn, PANEL_MAX_PINNED);
    mfu = min(startprograms_mfu(g_dyn + g_pinned_n, PANEL_MAX_MFU), g_start.min_mfu);
    fixed_h = (!!g_start.show_internet + !!g_start.show_email) * PANEL_PINNED_H + g_pinned_n * row;
    sep_h = fixed_h ? PANEL_SEP_H : 0;
    places_h = places_height();
    grow = max(fixed_h + sep_h + mfu * row - (hp - mp.cyTopHeight - mp.cyBottomHeight), places_h - (hpl - mpl.cyTopHeight - mpl.cyBottomHeight));
    grow = max(grow, 0);
    room = max(g_panel_room - START_SIZE(gap) - START_SIZE(room_above), 0);
    if (g_panel_room) grow = min(grow, room - hu - hl - hpl);
    grow = max(grow, PANEL_PINNED_H - min(hp, hpl));    /* a screen for ants still gets a row */
    hp += grow;
    hpl += grow;
    y = hp - mp.cyTopHeight - mp.cyBottomHeight;
    while (mfu && fixed_h + sep_h + mfu * row > y) mfu--;
    if (!mfu && fixed_h + sep_h > y) sep_h = 0;

    SetRect(&g_zone[ZONE_USER], 0, 0, W, hu);
    SetRect(&g_zone[ZONE_PROG], 0, hu, wl, hu + hp);
    SetRect(&g_zone[ZONE_MORE], 0, hu + hp, wl, hu + hp + hm);
    SetRect(&g_zone[ZONE_PLACES], wl, hu, W, hu + hpl);
    SetRect(&g_zone[ZONE_LOGOFF], 0, hu + hpl, W, hu + hpl + hl);
    g_panel_size.cx = W;
    g_panel_size.cy = hu + hpl + hl;
    g_panel_n = 0;

    /* programs: pinned browser and mail, the user's pinned programs, separator, most frequently used */
    c = g_zone[ZONE_PROG];
    c.left += mp.cxLeftWidth; c.right -= mp.cxRightWidth; c.top += mp.cyTopHeight; c.bottom -= mp.cyBottomHeight;
    y = column_begin(&g_column[0], &c, fixed_h + sep_h + mfu * row);
    if (g_start.show_internet)
    {
        START_CLIENT client;
        WCHAR args[MAX_PATH * 2];

        lstrcpyW(g_internet_name, L"Web Browser");
        lstrcpyW(g_internet_exe, L"iexplore.exe");
        if (startclients_resolve(L"StartMenuInternet", &client))
        {
            if (client.name[0]) lstrcpynW(g_internet_name, client.name, ARRAY_SIZE(g_internet_name));
            if (client.cmd[0])
            {
                WCHAR exe[MAX_PATH];
                startclients_split_cmd(client.cmd, exe, ARRAY_SIZE(exe), args, ARRAY_SIZE(args));
                if (exe[0]) lstrcpynW(g_internet_exe, exe, ARRAY_SIZE(g_internet_exe));
            }
        }
        SetRect(&r, c.left, y, c.right, y + PANEL_PINNED_H);
        { PANEL_ITEM *it = panel_add(ZONE_PROG, &r, STARTMENU_CMD_INTERNET); it->title = L"Internet"; it->subtitle = g_internet_name; it->exe = g_internet_exe; it->icon_idx = -178; it->bold = TRUE; }
        y += PANEL_PINNED_H;
    }
    if (g_start.show_email)
    {
        START_CLIENT client;
        WCHAR args[MAX_PATH * 2];

        lstrcpyW(g_email_name, L"Mail Client");
        lstrcpyW(g_email_exe, L"winebrowser.exe");
        if (startclients_resolve(L"Mail", &client))
        {
            if (client.name[0]) lstrcpynW(g_email_name, client.name, ARRAY_SIZE(g_email_name));
            if (client.cmd[0])
            {
                WCHAR exe[MAX_PATH];
                startclients_split_cmd(client.cmd, exe, ARRAY_SIZE(exe), args, ARRAY_SIZE(args));
                if (exe[0]) lstrcpynW(g_email_exe, exe, ARRAY_SIZE(g_email_exe));
            }
        }
        SetRect(&r, c.left, y, c.right, y + PANEL_PINNED_H);
        { PANEL_ITEM *it = panel_add(ZONE_PROG, &r, STARTMENU_CMD_EMAIL); it->title = L"E-mail"; it->subtitle = g_email_name; it->exe = g_email_exe; it->icon_idx = -178; it->bold = TRUE; }
        y += PANEL_PINNED_H;
    }
    {
        int i;

        for (i = 0; i < g_pinned_n; i++, y += row)
        {
            PANEL_ITEM *it;
            SetRect(&r, c.left, y, c.right, y + row);
            it = panel_add(ZONE_PROG, &r, 4000 + i);
            it->title = g_dyn[i].title; it->exe = g_dyn[i].path; it->icon_idx = -3; it->bold = TRUE;
        }
        if (sep_h)
        {
            SetRect(&r, c.left, y, c.right, y + PANEL_SEP_H);
            panel_add(ZONE_PROG, &r, 0)->sep = TRUE;
            y += PANEL_SEP_H;
        }
        for (i = g_pinned_n; i < g_pinned_n + mfu; i++, y += row)
        {
            PANEL_ITEM *it;
            SetRect(&r, c.left, y, c.right, y + row);
            it = panel_add(ZONE_PROG, &r, 4000 + i);
            it->title = g_dyn[i].title; it->exe = g_dyn[i].path; it->icon_idx = -3; it->bold = TRUE;
        }
        g_dyn_n = g_pinned_n + mfu;
    }

    /* "All Programs" */
    c = g_zone[ZONE_MORE];
    c.left += mm.cxLeftWidth; c.right -= mm.cxRightWidth; c.top += mm.cyTopHeight; c.bottom -= mm.cyBottomHeight;
    { PANEL_ITEM *it = panel_add(ZONE_MORE, &c, CMD_ALL_PROGRAMS); it->title = L"All Programs"; it->bold = TRUE; }

    /* places */
    c = g_zone[ZONE_PLACES];
    c.left += mpl.cxLeftWidth; c.right -= mpl.cxRightWidth; c.top += mpl.cyTopHeight; c.bottom -= mpl.cyBottomHeight;
    y = column_begin(&g_column[1], &c, places_h);
    {
        BOOL any_before = FALSE, sep_pending = FALSE;
        for (i = 0; i < NUM_RIGHT_ITEMS; i++)
        {
            PANEL_ITEM *it;
            int ih;

            if (g_right_items[i].is_separator) { sep_pending = any_before; continue; }
            if (!right_item_visible(g_right_items[i].cmd)) continue;
            if (sep_pending)
            {
                SetRect(&r, c.left, y, c.right, y + PANEL_SEP_H);
                panel_add(ZONE_PLACES, &r, 0)->sep = TRUE;
                y += PANEL_SEP_H;
                sep_pending = FALSE;
            }
            ih = PANEL_PLACE_H;
            SetRect(&r, c.left, y, c.right, y + ih);
            it = panel_add(ZONE_PLACES, &r, g_right_items[i].cmd);
            it->title = g_right_items[i].title;
            it->icon_idx = g_right_items[i].icon_idx;
            if (it->cmd == STARTMENU_CMD_PROGACCESS) it->exe = L"setprogramaccess.exe";
            it->bold = g_right_items[i].is_bold;
            it->gray = command_unavailable(it->cmd);
            any_before = TRUE;
            y += ih;
        }
    }

    /* log off / turn off, right aligned in the footer */
    {
        int bh = START_SIZE(button_height), by = g_zone[ZONE_LOGOFF].top + (hl - bh) / 2;
        int before = panel_scale(g_start_sizes->button_left + 24 + g_start_sizes->button_gap), after = START_SIZE(button_right);
        int shut_w = before + text_width(hdc, bold, L"Turn Off Computer") + after;
        int off_w = before + text_width(hdc, bold, L"Log Off") + after;
        int right = W - panel_scale(8);
        PANEL_ITEM *it;

        /* NoClose and NoLogoff remove their buttons; the other one then takes the right edge */
        if (command_allowed(STARTMENU_CMD_SHUTDOWN))
        {
            SetRect(&r, right - shut_w, by, right, by + bh);
            it = panel_add(ZONE_LOGOFF, &r, STARTMENU_CMD_SHUTDOWN); it->title = L"Turn Off Computer"; it->bold = TRUE;
            right -= shut_w + START_SIZE(button_space);
        }
        if (command_allowed(STARTMENU_CMD_LOGOFF))
        {
            SetRect(&r, right - off_w, by, right, by + bh);
            it = panel_add(ZONE_LOGOFF, &r, STARTMENU_CMD_LOGOFF); it->title = L"Log Off"; it->bold = TRUE;
        }
    }
    if (own_bold) DeleteObject(bold);
    ReleaseDC(NULL, hdc);
}

static BOOL panel_selectable(int i)
{
    return !g_panel[i].sep && !g_panel[i].gray;
}

/* Whether some of an item can be seen, or whether a point of the panel is on what can be seen of it */
static BOOL panel_item_seen(int i, const POINT *pt)
{
    const struct panel_column *col = zone_column(g_panel[i].zone);
    RECT seen = g_panel[i].rc;

    if (col && !IntersectRect(&seen, &seen, &col->view)) return FALSE;
    return !pt || PtInRect(&seen, *pt);
}

static int panel_hit_test(int x, int y)
{
    POINT pt = { x, y };
    int i;
    for (i = 0; i < g_panel_n; i++)
        if (panel_selectable(i) && panel_item_seen(i, &pt)) return i;
    return -1;
}

static COLORREF theme_color(HTHEME theme, int part, int prop, int fallback)
{
    COLORREF c;
    if (theme && SUCCEEDED(GetThemeColor(theme, part, 0, prop, &c))) return c;
    return GetSysColor(fallback);
}

static void panel_text(HDC hdc, RECT rc, const WCHAR *s, HFONT font, COLORREF color)
{
    HFONT old = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);
    DrawTextW(hdc, s, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | DT_LEFT);
    SelectObject(hdc, old);
}

/* The letter that is underlined in an entry, on Windows XP from the start (measured 2026-12-28), or 0 */
static WCHAR panel_underlined(const PANEL_ITEM *item)
{
    switch (item->cmd)
    {
    case STARTMENU_CMD_RECENT_DOCS:  return 'D';
    case STARTMENU_CMD_CONTROLPANEL: return 'C';
    case STARTMENU_CMD_HELP:         return 'H';
    case STARTMENU_CMD_SEARCH:       return 'S';
    case STARTMENU_CMD_RUN:          return 'R';
    case CMD_ALL_PROGRAMS:           return 'P';
    case STARTMENU_CMD_LOGOFF:       return 'L';
    case STARTMENU_CMD_SHUTDOWN:     return 'u';
    default:                         return 0;
    }
}

static void panel_title(HDC hdc, RECT rc, const PANEL_ITEM *item, HFONT font, COLORREF color)
{
    WCHAR letter = panel_underlined(item), text[64];
    const WCHAR *at = letter ? wcschr(item->title, letter) : NULL;
    HFONT old;

    if (!at || lstrlenW(item->title) + 2 > ARRAY_SIZE(text))
    {
        panel_text(hdc, rc, item->title, font, color);
        return;
    }
    lstrcpynW(text, item->title, at - item->title + 1);
    lstrcatW(text, L"&");
    lstrcatW(text, at);
    old = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);
    DrawTextW(hdc, text, -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_LEFT | (g_start_sizes->modern && !g_panel_keys ? DT_HIDEPREFIX : 0));
    SelectObject(hdc, old);
}

static void panel_draw_icon(HDC hdc, const PANEL_ITEM *item, int x, int y, int size)
{
    HICON icon = item->exe ? load_app_icon(item->exe, item->icon_idx, size) : load_shell_icon(item->icon_idx, size);
    if (!icon && item->exe) icon = load_shell_icon(item->icon_idx, size);
    if (!icon && item->exe)
    {
        /* the generic program icon */
        SHFILEINFOW info = { 0 };
        if (SHGetFileInfoW(L"program.exe", FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                           SHGFI_ICON | SHGFI_USEFILEATTRIBUTES | (size >= 32 ? SHGFI_LARGEICON : SHGFI_SMALLICON)))
            icon = info.hIcon;
    }
    if (!icon) return;
    shellres_draw_icon(hdc, x, y, icon, size);
    DestroyIcon(icon);
}

/* A picture as a circle with a smooth edge */
static void draw_round_picture(HDC hdc, HBITMAP picture, int x, int y, int size)
{
    BITMAPINFO info = { { sizeof(info.bmiHeader), size, -size, 1, 32, BI_RGB } };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    HDC from = CreateCompatibleDC(hdc), to = CreateCompatibleDC(hdc);
    BYTE *bits;
    BITMAP bm;
    HBITMAP round = CreateDIBSection(hdc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0), prev, prev_from;
    int i, j, k, n;

    if (round && GetObjectW(picture, sizeof(bm), &bm))
    {
        prev = SelectObject(to, round);
        prev_from = SelectObject(from, picture);
        SetStretchBltMode(to, HALFTONE);
        StretchBlt(to, 0, 0, size, size, from, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
        GdiFlush();
        for (j = 0; j < size; j++)
            for (i = 0; i < size; i++, bits += 4)
            {
                /* sixteen points of each pixel, in eighths of a pixel from the middle */
                for (k = n = 0; k < 16; k++)
                {
                    int dx = 8 * i + 2 * (k % 4) + 1 - 4 * size, dy = 8 * j + 2 * (k / 4) + 1 - 4 * size;
                    if (dx * dx + dy * dy <= 16 * size * size) n++;
                }
                for (k = 0; k < 3; k++) bits[k] = bits[k] * n / 16;
                bits[3] = 255 * n / 16;
            }
        GdiAlphaBlend(hdc, x, y, size, size, to, 0, 0, size, size, blend);
        SelectObject(from, prev_from);
        SelectObject(to, prev);
    }
    if (round) DeleteObject(round);
    DeleteDC(from);
    DeleteDC(to);
}

/* The user of the modern menu, at the left of the lower part, in line with the programs */
static void panel_draw_modern_user(HDC hdc, HFONT font, COLORREF color)
{
    int size = START_SIZE(user_icon), i;
    int middle = START_SIZE(margin) + START_SIZE(icon_left) + START_SIZE(program_icon) / 2;
    RECT rc = g_zone[ZONE_LOGOFF];
    int x = middle - size / 2, y = (rc.top + rc.bottom - size) / 2;
    HBITMAP avatar = shown_user.info.picture;
    WCHAR name[128];
    HICON icon;

    if (avatar) draw_round_picture(hdc, avatar, x, y, size);
    else if ((icon = shellres_icon(220, size)))
    {
        shellres_draw_icon(hdc, x, y, icon, size);
        DestroyIcon(icon);
    }
    rc.left = START_SIZE(margin) + START_SIZE(icon_left) + START_SIZE(program_icon) + START_SIZE(icon_gap);
    for (i = 0; i < g_panel_n; i++) if (g_panel[i].zone == ZONE_LOGOFF) rc.right = min(rc.right, g_panel[i].rc.left);
    rc.right -= START_SIZE(margin);
    get_display_user_name(name, ARRAY_SIZE(name));
    panel_text(hdc, rc, name, font, color);
}

/* What is under a row or a button of the modern menu: the plate of the mouse, and the frame of the keyboard over it */
static void panel_draw_plate(HDC hdc, HTHEME theme, int idx)
{
    const PANEL_ITEM *item = &g_panel[idx];
    BOOL button = item->zone == ZONE_LOGOFF, pressed = idx == g_panel_press && idx == g_panel_mouse;

    if (pressed || idx == g_panel_mouse || idx == g_panel_sub)
        DrawThemeBackground(theme, hdc, button ? SPP_LOGOFFBUTTONS : SPP_MOREPROGRAMSTAB,
                            button ? pressed ? SPLS_PRESSED : SPLS_HOT : pressed ? SPMPT_SELECTED : SPMPT_HOT, &item->rc, NULL);
    if (idx == g_panel_focus && g_panel_keys) DrawThemeBackground(theme, hdc, SPP_MOREPROGRAMSTAB, SPMPT_FOCUSED, &item->rc, NULL);
}

/* The line around the modern menu, just inside of its corners */
static void panel_draw_edge(HDC hdc, HTHEME theme)
{
    int round = 2 * START_SIZE(corner), wide = panel_scale(1);
    HRGN shape = CreateRoundRectRgn(0, 0, g_panel_size.cx + 1, g_panel_size.cy + 1, round, round);
    HBRUSH brush = CreateSolidBrush(theme_color(theme, 0, TMT_BORDERCOLORHINT, COLOR_BTNSHADOW));

    FrameRgn(hdc, shape, brush, wide, wide);
    DeleteObject(brush);
    DeleteObject(shape);
}

/* The arrow of an entry that opens a menu, for styles without a picture of it */
static void panel_draw_triangle(HDC hdc, const RECT *rc, COLORREF color)
{
    POINT tri[3];
    int ay = rc->top + (rc->bottom - rc->top) / 2;
    HBRUSH ab = CreateSolidBrush(color), ap = SelectObject(hdc, ab);
    HPEN pen = CreatePen(PS_SOLID, 1, color), pp = SelectObject(hdc, pen);

    tri[0].x = rc->right - panel_scale(10); tri[0].y = ay - panel_scale(4);
    tri[1].x = rc->right - panel_scale(10); tri[1].y = ay + panel_scale(4);
    tri[2].x = rc->right - panel_scale(6);  tri[2].y = ay;
    Polygon(hdc, tri, 3);
    SelectObject(hdc, pp); DeleteObject(pen);
    SelectObject(hdc, ap); DeleteObject(ab);
}

static BOOL panel_draw_theme_arrow(HDC hdc, HTHEME theme, const RECT *rc, int state)
{
    RECT arrow;
    SIZE sz;

    if (!theme || !shell_theme_part_size(theme, hdc, SPP_MOREPROGRAMSARROW, state, &sz)) return FALSE;
    SetRect(&arrow, rc->right - sz.cx - START_SIZE(icon_left), rc->top + (rc->bottom - rc->top - sz.cy) / 2, rc->right - START_SIZE(icon_left), 0);
    arrow.bottom = arrow.top + sz.cy;
    shell_draw_theme_part(theme, hdc, SPP_MOREPROGRAMSARROW, state, &arrow);
    return TRUE;
}

static void panel_draw_user(HDC hdc, HTHEME theme, struct start_skin *skin)
{
    RECT zone, tile, content;
    WCHAR name[128];
    HFONT font = NULL;
    BOOL own_font = FALSE;
    LOGFONTW lf;
    COLORREF color = RGB(255, 255, 255), shadow = 0;
    POINT offset;
    int shadow_type = 0;
    MARGINS m;
    HBITMAP avatar;
    BITMAP bm;

    zone = g_zone[ZONE_USER];
    offset.x = panel_scale(2);
    offset.y = panel_scale(2);

    if (skin && skin->caption_bitmap.hbmp)
    {
        color = skin->user_text_color;
    }
    else if (theme)
    {
        DrawThemeBackground(theme, hdc, SPP_USERPANE, 0, &zone, NULL);
    }
    else
    {
        FillRect(hdc, &zone, GetSysColorBrush(COLOR_ACTIVECAPTION));
        color = GetSysColor(COLOR_CAPTIONTEXT);
    }

    if (skin)
    {
        int isz = skin->user_image_size > 0 ? skin->user_image_size : panel_scale(48);
        int tx = (skin->user_frame_pos.x > 0) ? skin->user_frame_pos.x : panel_scale(6);
        int ty = (skin->user_frame_pos.y > 0) ? skin->user_frame_pos.y : (zone.bottom - isz) / 2;
        tx += skin->user_image_offset.x;
        ty += skin->user_image_offset.y;
        SetRect(&tile, tx, ty, tx + isz, ty + isz);
        content = tile;
    }
    else
    {
        SetRect(&tile, panel_scale(6), panel_scale(4), panel_scale(66), zone.bottom - panel_scale(4));
        m = content_margins(theme, SPP_USERPICTURE);
        if (theme) DrawThemeBackground(theme, hdc, SPP_USERPICTURE, 0, &tile, NULL);
        content = tile;
        content.left += m.cxLeftWidth; content.right -= m.cxRightWidth; content.top += m.cyTopHeight; content.bottom -= m.cyBottomHeight;
    }

    /* the account picture: the one set in User Accounts, which the Welcome screen shows too; else <all users>\Microsoft\
     * User Account Pictures\<user name>.bmp, else the users icon */
    avatar = shown_user.info.picture;
    if (avatar && GetObjectW(avatar, sizeof(bm), &bm))
    {
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP prev = SelectObject(mem, avatar);
        int old_mode = SetStretchBltMode(hdc, HALFTONE);
        StretchBlt(hdc, content.left, content.top, content.right - content.left, content.bottom - content.top,
                   mem, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
        SetStretchBltMode(hdc, old_mode);
        SelectObject(mem, prev);
        DeleteDC(mem);
    }
    else
    {
        int size = panel_scale(32);
        HICON icon = shellres_icon(220, size);
        if (icon)
        {
            shellres_draw_icon(hdc, content.left + (content.right - content.left - size) / 2, content.top + (content.bottom - content.top - size) / 2,
                       icon, size);
            DestroyIcon(icon);
        }
    }

    if (skin && skin->user_bitmap.hbmp)
    {
        startskin_draw_slices(hdc, &skin->user_bitmap, &tile, &tile, NULL, TRUE);
    }

    if ((!skin || !skin->caption_bitmap.hbmp) && theme)
    {
        GetThemeColor(theme, SPP_USERPANE, 0, TMT_TEXTCOLOR, &color);
        GetThemeEnumValue(theme, SPP_USERPANE, 0, TMT_TEXTSHADOWTYPE, &shadow_type);
        GetThemeColor(theme, SPP_USERPANE, 0, TMT_TEXTSHADOWCOLOR, &shadow);
        GetThemePosition(theme, SPP_USERPANE, 0, TMT_TEXTSHADOWOFFSET, &offset);
    }

    if (skin && skin->user_font)
    {
        font = skin->user_font;
    }
    else if (theme && SUCCEEDED(GetThemeFont(theme, hdc, SPP_USERPANE, 0, TMT_FONT, &lf)))
    {
        font = CreateFontIndirectW(&lf);
        own_font = TRUE;
    }
    else
    {
        font = panel_font(TRUE);
        own_font = TRUE;
    }

    get_display_user_name(name, ARRAY_SIZE(name));
    if (skin && (skin->user_name_pos.left != 0 || skin->user_name_pos.right != 0))
    {
        SetRect(&content, skin->user_name_pos.left, skin->user_name_pos.top,
                          skin->user_name_pos.right, skin->user_name_pos.bottom);
    }
    else
    {
        SetRect(&content, tile.right + panel_scale(8), zone.top, zone.right - panel_scale(8), zone.bottom);
    }

    if (shadow_type)
    {
        RECT sr = content;
        OffsetRect(&sr, offset.x, offset.y);
        panel_text(hdc, sr, name, font, shadow);
    }
    panel_text(hdc, content, name, font, color);
    if (own_font && font) DeleteObject(font);
}

static void panel_paint(HDC hdc)
{
    HTHEME theme = theme_open(NULL, L"StartPanel");
    struct start_skin *skin = startskin_get_active(STARTSKIN_TYPE_CLASSIC2);
    HFONT font, bold;
    BOOL own_font = FALSE, own_bold = FALSE;
    int i;

    if (skin && skin->main_item.font)
    {
        font = skin->main_item.font;
        bold = skin->main_item.font;
    }
    else
    {
        font = panel_font(FALSE);
        bold = panel_font(g_start_sizes->bold);
        own_font = TRUE;
        own_bold = TRUE;
    }

    /* zone backgrounds */
    if (skin)
    {
        startskin_paint_panel(hdc, skin,
                              &g_zone[ZONE_USER], &g_zone[ZONE_PROG],
                              &g_zone[ZONE_MORE], &g_zone[ZONE_PLACES],
                              &g_zone[ZONE_LOGOFF], g_panel_size.cx, g_panel_size.cy);
        if (!skin->shutdown_bitmap.hbmp)
        {
            if (theme)
                DrawThemeBackground(theme, hdc, SPP_LOGOFF, 0, &g_zone[ZONE_LOGOFF], NULL);
            else
                FillRect(hdc, &g_zone[ZONE_LOGOFF], GetSysColorBrush(COLOR_ACTIVECAPTION));
        }
        panel_draw_user(hdc, theme, skin);
    }
    else
    {
        if (!g_start_sizes->modern) panel_draw_user(hdc, theme, NULL);
        if (theme)
        {
            DrawThemeBackground(theme, hdc, SPP_PROGLIST, 0, &g_zone[ZONE_PROG], NULL);
            DrawThemeBackground(theme, hdc, SPP_MOREPROGRAMS, 0, &g_zone[ZONE_MORE], NULL);
            DrawThemeBackground(theme, hdc, SPP_PLACESLIST, 0, &g_zone[ZONE_PLACES], NULL);
            DrawThemeBackground(theme, hdc, SPP_LOGOFF, 0, &g_zone[ZONE_LOGOFF], NULL);
        }
        else
        {
            FillRect(hdc, &g_zone[ZONE_PROG], GetSysColorBrush(COLOR_WINDOW));
            FillRect(hdc, &g_zone[ZONE_MORE], GetSysColorBrush(COLOR_WINDOW));
            FillRect(hdc, &g_zone[ZONE_PLACES], GetSysColorBrush(COLOR_MENU));
            FillRect(hdc, &g_zone[ZONE_LOGOFF], GetSysColorBrush(COLOR_ACTIVECAPTION));
        }
    }

    for (i = 0; i < g_panel_n; i++)
    {
        const PANEL_ITEM *item = &g_panel[i];
        BOOL hot = !g_start_sizes->modern && i == g_panel_focus;
        int part = item->zone == ZONE_PROG ? SPP_PROGLIST : item->zone == ZONE_MORE ? SPP_MOREPROGRAMS :
                   item->zone == ZONE_PLACES ? SPP_PLACESLIST : SPP_LOGOFF;
        COLORREF text = theme_color(theme, part, TMT_TEXTCOLOR, item->zone == ZONE_PLACES ? COLOR_MENUTEXT :
                                    item->zone == ZONE_LOGOFF ? COLOR_CAPTIONTEXT : COLOR_WINDOWTEXT);
        COLORREF sub = theme_color(theme, part, TMT_CAPTIONTEXT, COLOR_GRAYTEXT);
        COLORREF hot_bg = theme_color(theme, part, TMT_HOTTRACKING, COLOR_HIGHLIGHT);
        const struct panel_column *col = zone_column(item->zone);
        RECT rc = item->rc, tr;

        if (!panel_item_seen(i, NULL)) continue;
        SelectClipRgn(hdc, NULL);
        if (col && column_scrolls(col)) IntersectClipRect(hdc, col->view.left, col->view.top, col->view.right, col->view.bottom);
        if (item->sep)
        {
            if (skin)
            {
                const struct start_skin_item_settings *item_set =
                    (item->zone == ZONE_PLACES) ? &skin->main2_item : &skin->main_item;
                if (item_set->bmp_separator.hbmp)
                {
                    startskin_draw_separator(hdc, &item_set->bmp_separator, &rc,
                                             item_set->sep_slices_x, item_set->bmp_separator.height, TRUE);
                    continue;
                }
            }
            {
                SIZE sz = {0, 2};
                RECT line = rc;
                HTHEME sep = theme ? theme : NULL;
                int sep_part = item->zone == ZONE_PROG ? SPP_PROGLISTSEPARATOR : SPP_PLACESLISTSEPARATOR;
                if (sep)
                {
                    shell_theme_part_size(sep, hdc, sep_part, 0, &sz);
                    line.top = rc.top + (rc.bottom - rc.top - sz.cy) / 2;
                    line.bottom = line.top + sz.cy;
                    shell_draw_theme_part(sep, hdc, sep_part, 0, &line);
                }
                else
                {
                    line.top = rc.top + (rc.bottom - rc.top) / 2;
                    line.bottom = line.top + panel_scale(1);
                    FillRect(hdc, &line, GetSysColorBrush(COLOR_BTNSHADOW));
                }
            }
            continue;
        }

        if (g_start_sizes->modern) panel_draw_plate(hdc, theme, i);
        if (item->zone == ZONE_LOGOFF)
        {
            BOOL is_logoff = item->cmd == STARTMENU_CMD_LOGOFF;
            HBITMAP strip = shellres_bitmap(L"explorer", hot ? 7011 : 7010, 0);
            int size = panel_scale(24), y = rc.top + (rc.bottom - rc.top - size) / 2;

            if (hot)
            {
                if (skin && skin->shutdown_btn.bmp_selection.hbmp)
                {
                    startskin_draw_selection(hdc, &skin->shutdown_btn.bmp_selection, &rc,
                                             skin->shutdown_btn.sel_slices_x, skin->shutdown_btn.sel_slices_y, TRUE);
                }
                else if (theme)
                    DrawThemeBackground(theme, hdc, SPP_LOGOFFBUTTONS, SPLS_HOT, &rc, NULL);
                else
                {
                    HBRUSH br = CreateSolidBrush(hot_bg);
                    FillRect(hdc, &rc, br);
                    DeleteObject(br);
                }
            }

            if (strip)
            {
                /* three 24 pixel pictures (undock, log off, turn off) on an olive key colour */
                HDC mem = CreateCompatibleDC(hdc);
                HBITMAP prev = SelectObject(mem, strip);
                TransparentBlt(hdc, rc.left + START_SIZE(button_left), y, size, size, mem, (is_logoff ? 1 : 2) * 24, 0, 24, 24, RGB(128, 128, 0));
                SelectObject(mem, prev);
                DeleteDC(mem);
                DeleteObject(strip);
            }
            else
            {
                HICON icon = shellres_icon(is_logoff ? 45 : 221, size);
                if (icon) { shellres_draw_icon(hdc, rc.left + START_SIZE(button_left), y, icon, size); DestroyIcon(icon); }
            }
            tr = rc; tr.left += panel_scale(g_start_sizes->button_left + 24 + g_start_sizes->button_gap);
            {
                COLORREF btn_text_color = text;
                if (skin)
                {
                    if (skin->shutdown_bitmap.hbmp && skin->shutdown_btn.text_color[0] != 0 && skin->shutdown_btn.text_color[0] != CLR_INVALID)
                        btn_text_color = skin->shutdown_btn.text_color[0];
                    else
                        btn_text_color = RGB(255, 255, 255);
                }
                panel_title(hdc, tr, item, bold, btn_text_color);
            }
            continue;
        }

        if (hot)
        {
            if (skin)
            {
                const struct start_skin_item_settings *item_set =
                    (item->zone == ZONE_PLACES) ? &skin->main2_item : &skin->main_item;
                if (item_set->bmp_selection.hbmp)
                {
                    startskin_draw_selection(hdc, &item_set->bmp_selection, &rc,
                                             item_set->sel_slices_x, item_set->sel_slices_y, TRUE);
                }
                else
                {
                    HBRUSH br = CreateSolidBrush(hot_bg);
                    FillRect(hdc, &rc, br);
                    DeleteObject(br);
                }
                text = sub = item_set->text_color[1];
            }
            else
            {
                HBRUSH br = CreateSolidBrush(hot_bg);
                FillRect(hdc, &rc, br);
                DeleteObject(br);
                text = sub = GetSysColor(COLOR_HIGHLIGHTTEXT);
            }
        }
        else if (skin)
        {
            const struct start_skin_item_settings *item_set =
                (item->zone == ZONE_PLACES) ? &skin->main2_item : &skin->main_item;
            text = item_set->text_color[0];
            sub = item_set->text_color[0];
        }
        if (item->gray) text = GetSysColor(COLOR_GRAYTEXT);

        if (item->zone == ZONE_MORE)
        {
            tr = rc; tr.left += START_SIZE(more_left);
            panel_title(hdc, tr, item, bold, text);
            if (skin || !panel_draw_theme_arrow(hdc, theme, &rc, hot ? SPS_HOT : SPS_NORMAL)) panel_draw_triangle(hdc, &rc, text);
            continue;
        }

        if (item->zone == ZONE_PROG)
        {
            int isz = item->subtitle ? START_SIZE(client_icon) : g_start.large_icons ? START_SIZE(program_icon) : START_SIZE(program_icon_small);
            panel_draw_icon(hdc, item, rc.left + START_SIZE(icon_left), rc.top + (rc.bottom - rc.top - isz) / 2, isz);
            tr = rc; tr.left += START_SIZE(icon_left) + isz + START_SIZE(icon_gap);
            if (g_start_sizes->modern) tr.right -= START_SIZE(icon_left);
            if (item->subtitle)
            {
                RECT t1, t2;
                /* the lines of the modern menu are 16 apart */
                if (g_start_sizes->modern) InflateRect(&tr, 0, -max(rc.bottom - rc.top - 2 * max(panel_scale(16), g_text_height), 0) / 2);
                t1 = t2 = tr;
                t1.bottom = rc.top + (rc.bottom - rc.top) / 2 + 1;
                t2.top = t1.bottom - 1;
                panel_title(hdc, t1, item, bold, text);
                panel_text(hdc, t2, item->subtitle, font, sub);
            }
            else
                panel_title(hdc, tr, item, item->bold ? bold : font, text);
        }
        else
        {
            int isz = START_SIZE(place_icon);
            panel_draw_icon(hdc, item, rc.left + START_SIZE(icon_left), rc.top + (rc.bottom - rc.top - isz) / 2, isz);
            tr = rc; tr.left += panel_scale(g_start_sizes->icon_left + g_start_sizes->place_icon + g_start_sizes->place_icon_gap);
            if (g_start_sizes->modern) tr.right -= START_SIZE(icon_left);
            panel_title(hdc, tr, item, item->bold ? bold : font, text);
            if (has_flyout(item->cmd) && (!g_start_sizes->modern || !panel_draw_theme_arrow(hdc, theme, &rc, SPS_NORMAL)))
                panel_draw_triangle(hdc, &rc, text);
        }
    }
    SelectClipRgn(hdc, NULL);
    if (g_start_sizes->modern)
    {
        RECT line = { START_SIZE(margin), g_zone[ZONE_MORE].top + PANEL_SEP_H / 2, g_zone[ZONE_MORE].right - START_SIZE(margin), 0 };
        SIZE sz = { 0, 1 };

        shell_theme_part_size(theme, hdc, SPP_PROGLISTSEPARATOR, 0, &sz);
        line.bottom = line.top + sz.cy;
        shell_draw_theme_part(theme, hdc, SPP_PROGLISTSEPARATOR, 0, &line);
        panel_draw_modern_user(hdc, font, theme_color(theme, SPP_LOGOFF, TMT_TEXTCOLOR, COLOR_CAPTIONTEXT));
        panel_draw_edge(hdc, theme);
    }
    if (own_font && font) DeleteObject(font);
    if (own_bold && bold) DeleteObject(bold);
    if (theme) CloseThemeData(theme);
}

static BOOL g_panel_menu_open;
static POINT g_panel_mouse_pos;       /* of the screen, where the mouse was last seen over the panel */
static BOOL g_panel_mouse_known;

/* A window also gets WM_MOUSEMOVE when something changes under a mouse at rest.  That must not take the focus from the keyboard. */
static BOOL panel_mouse_moved(POINT screen)
{
    BOOL moved = !g_panel_mouse_known || screen.x != g_panel_mouse_pos.x || screen.y != g_panel_mouse_pos.y;

    g_panel_mouse_pos = screen;
    g_panel_mouse_known = TRUE;
    return moved;
}

static void panel_set_focus(HWND hwnd, int idx)
{
    if (idx == g_panel_focus) return;
    g_panel_focus = idx;
    InvalidateRect(hwnd, NULL, FALSE);
    if (idx >= 0) NotifyWinEvent(EVENT_OBJECT_FOCUS, hwnd, OBJID_CLIENT, idx + 1);
}

static void panel_mouse_on(HWND hwnd, int idx)
{
    if (g_start_sizes->modern && idx != g_panel_mouse) InvalidateRect(hwnd, NULL, FALSE);
    g_panel_mouse = idx;
    if (!g_start_sizes->modern) panel_set_focus(hwnd, idx);
}

/* What the modern menu shows only while the keyboard is used */
static void panel_show_keys(HWND hwnd, BOOL show)
{
    if (g_panel_keys == show) return;
    g_panel_keys = show;
    if (g_start_sizes->modern) InvalidateRect(hwnd, NULL, FALSE);
}

/* What is under a mouse at rest, after the items have moved.  The wheel and the scroll bar are the mouse too and take the focus along. */
static void panel_mouse_here(HWND hwnd, BOOL take_focus)
{
    POINT pt;
    int hit;

    g_panel_mouse = -1;
    if (!GetCursorPos(&pt) || WindowFromPoint(pt) != hwnd) return;
    ScreenToClient(hwnd, &pt);
    hit = panel_hit_test(pt.x, pt.y);
    if (take_focus && hit >= 0) panel_mouse_on(hwnd, hit);
    else g_panel_mouse = hit;
}

static BOOL column_scroll(HWND hwnd, struct panel_column *col, int pos)
{
    int page = col->view.bottom - col->view.top, delta, i;

    pos = max(min(pos, col->height - page), 0);
    if (!(delta = pos - col->pos)) return FALSE;
    col->pos = pos;
    for (i = 0; i < g_panel_n; i++)
        if (zone_column(g_panel[i].zone) == col) OffsetRect(&g_panel[i].rc, 0, -delta);
    if (col->bar) SetScrollPos(col->bar, SB_CTL, pos, TRUE);
    InvalidateRect(hwnd, &col->view, FALSE);
    return TRUE;
}

/* The keyboard brings its item into view */
static void panel_show_item(HWND hwnd, int idx)
{
    struct panel_column *col = zone_column(g_panel[idx].zone);
    const RECT *rc = &g_panel[idx].rc;
    int pos;

    if (!col) return;
    pos = col->pos;
    if (rc->bottom > col->view.bottom) pos += rc->bottom - col->view.bottom;
    if (rc->top < col->view.top) pos += rc->top - col->view.top;
    if (column_scroll(hwnd, col, pos)) panel_mouse_here(hwnd, FALSE);
}

static void panel_wheel(HWND hwnd, int delta, POINT pt)
{
    static int rest;
    struct panel_column *col = NULL;
    UINT lines = 3;
    int step, i;

    ScreenToClient(hwnd, &pt);
    for (i = 0; i < 2; i++)
        if (pt.x >= g_column[i].view.left && pt.x < g_column[i].view.right + GetSystemMetrics(SM_CXVSCROLL) &&
            pt.y >= g_column[i].view.top && pt.y < g_column[i].view.bottom && column_scrolls(&g_column[i])) col = &g_column[i];
    if (!col) { rest = 0; return; }
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    step = lines == WHEEL_PAGESCROLL ? col->view.bottom - col->view.top : min(lines, 100) * PANEL_PLACE_H;
    rest += delta * step;
    if (column_scroll(hwnd, col, col->pos - rest / WHEEL_DELTA)) panel_mouse_here(hwnd, TRUE);
    rest %= WHEEL_DELTA;
}

static void panel_scroll_bar(HWND hwnd, HWND bar, int code)
{
    struct panel_column *col = bar == g_column[0].bar ? &g_column[0] : &g_column[1];
    int page = col->view.bottom - col->view.top, pos = col->pos;
    SCROLLINFO info = { sizeof(info), SIF_TRACKPOS };

    switch (code)
    {
    case SB_LINEUP:     pos -= PANEL_PLACE_H; break;
    case SB_LINEDOWN:   pos += PANEL_PLACE_H; break;
    case SB_PAGEUP:     pos -= page; break;
    case SB_PAGEDOWN:   pos += page; break;
    case SB_TOP:        pos = 0; break;
    case SB_BOTTOM:     pos = col->height; break;
    case SB_THUMBTRACK: if (GetScrollInfo(bar, SB_CTL, &info)) pos = info.nTrackPos; break;
    default:            return;
    }
    column_scroll(hwnd, col, pos);
}

static HWND g_panel_tip;

static POINT panel_origin(void)
{
    POINT pt = { g_panel_corner.x + START_SIZE(gap), g_panel_corner.y - START_SIZE(gap) - g_panel_size.cy };
    return pt;
}

/* The window follows the layout: its place, the corners that the style gives it, the scroll bars, the area of the info tips */
static void panel_place(HWND hwnd, HWND after, UINT flags)
{
    HTHEME theme = theme_open(NULL, L"StartPanel");
    HRGN top = NULL, body;
    POINT origin = panel_origin();
    int i, round = 2 * START_SIZE(corner);

    if (!startskin_get_active(STARTSKIN_TYPE_CLASSIC2) && theme && !g_start_sizes->modern)
        GetThemeBackgroundRegion(theme, NULL, SPP_USERPANE, 0, &g_zone[ZONE_USER], &top);
    if (top)
    {
        body = CreateRectRgn(0, g_zone[ZONE_USER].bottom, g_panel_size.cx, g_panel_size.cy);
        CombineRgn(body, body, top, RGN_OR);
        SetWindowRgn(hwnd, body, TRUE);
        DeleteObject(top);
    }
    else SetWindowRgn(hwnd, round ? CreateRoundRectRgn(0, 0, g_panel_size.cx + 1, g_panel_size.cy + 1, round, round) : NULL, TRUE);
    if (theme) CloseThemeData(theme);

    for (i = 0; i < 2; i++)
    {
        struct panel_column *col = &g_column[i];
        SCROLLINFO info = { sizeof(info), SIF_ALL };

        if (!column_scrolls(col))
        {
            if (col->bar) ShowWindow(col->bar, SW_HIDE);
            continue;
        }
        if (!col->bar) col->bar = CreateWindowExW(0, WC_SCROLLBARW, NULL, WS_CHILD | WS_CLIPSIBLINGS | SBS_VERT, 0, 0, 0, 0, hwnd, NULL,
                                                  explorer_hInstance, NULL);
        info.nMax = col->height - 1;
        info.nPage = col->view.bottom - col->view.top;
        info.nPos = col->pos;
        SetScrollInfo(col->bar, SB_CTL, &info, FALSE);
        SetWindowPos(col->bar, NULL, col->view.right, col->view.top, GetSystemMetrics(SM_CXVSCROLL), info.nPage,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    SetWindowPos(hwnd, after, origin.x, origin.y, g_panel_size.cx, g_panel_size.cy, flags);
    if (g_panel_tip)
    {
        TOOLINFOW ti = { sizeof(ti) };

        ti.hwnd = hwnd;
        ti.uId = 1;
        GetClientRect(hwnd, &ti.rect);
        SendMessageW(g_panel_tip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti);
    }
}

/* The user has taken an entry out of the menu, or put one in */
static void panel_entries_changed(HWND hwnd)
{
    int focus = g_panel_focus, zone = focus >= 0 ? g_panel[focus].zone : 0;

    panel_layout();
    panel_place(hwnd, NULL, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(hwnd, NULL, FALSE);
    NotifyWinEvent(EVENT_OBJECT_REORDER, hwnd, OBJID_CLIENT, CHILDID_SELF);
    /* the keyboard goes on from the same place, and at the end of a list from the one before */
    g_panel_focus = -1;
    for (focus = min(focus, g_panel_n - 1); focus >= 0 && (!panel_selectable(focus) || g_panel[focus].zone != zone); focus--) ;
    if (focus >= 0)
    {
        panel_set_focus(hwnd, focus);
        panel_show_item(hwnd, focus);
    }
    panel_mouse_here(hwnd, FALSE);
}

static void show_programs_popup_menu(HWND parent, int x, int y)
{
    HMENU hPrograms = CreatePopupMenu();
    UINT cmd;

    populate_programs_menu(hPrograms);
    populate_linux_programs(hPrograms);

    cmd = track_start_popup(hPrograms, TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_RETURNCMD, x, y, parent);

    DestroyMenu(hPrograms);
    free_menu_bitmaps();

    if (cmd >= 2000 && (cmd - 2000) < g_program_count)
    {
        WCHAR target[MAX_PATH];

        shortcut_target(g_program_paths[cmd - 2000], target);
        startprograms_count_launch(target[0] ? target : g_program_paths[cmd - 2000]);
        ShellExecuteW(NULL, L"open", g_program_paths[cmd - 2000], NULL, NULL, SW_SHOWNORMAL);
        startmenu_view_hide();
    }
    else if (launch_linux_program(cmd, parent)) startmenu_view_hide();
}


/* The flyouts of "My Recent Documents" (the shortcuts of the Recent folder) and "Connect To" */
static void show_panel_flyout(HWND parent, UINT cmd, const RECT *item_rc)
{
    HMENU menu = CreatePopupMenu();
    RECT wnd;
    WCHAR paths[15][MAX_PATH];
    HMENU menus[ARRAY_SIZE(paths)];
    int count = 0, i;
    UINT id;
    POINT pt;

    GetWindowRect(parent, &wnd);
    pt.x = wnd.left + item_rc->right - 2;
    pt.y = wnd.top + item_rc->top;

    if (cmd == STARTMENU_CMD_RECENT_DOCS)
    {
        const struct file_menu_listing *listing;
        ULONGLONG until = GetTickCount64() + 50;

        start_file_menu(&recent_slot, CSIDL_RECENT, FALSE);
        listing = collect_file_menu(&recent_slot, until);
        count = listing ? min(listing->count, ARRAY_SIZE(paths)) : 0;
        for (i = 0; i < count; i++)
        {
            WCHAR label[MAX_PATH], *dot;
            lstrcpyW(paths[i], listing->entries[i].path);
            menus[i] = menu;
            lstrcpynW(label, PathFindFileNameW(paths[i]), MAX_PATH);
            if ((dot = wcsrchr(label, '.'))) *dot = 0;
            append_menu_item_icon(menu, MF_STRING, 6000 + i, label, NULL);
        }
        fill_file_menu_icons(menu, menus, 6000, paths, count, until);
        if (!count) AppendMenuW(menu, MF_STRING | MF_GRAYED, 5999,
                                recent_slot.job ? L"Loading..." : L"(Empty)");
    }
    else
    {
        append_menu_item_icon(menu, MF_STRING, 5001, L"Wireless Network Connection", get_shell32_icon_bitmap(175, shell_scale(16)));
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, 5002, L"&Show all connections");
    }

    g_panel_menu_open = TRUE;
    id = track_start_popup(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN, pt.x, pt.y, parent);
    g_panel_menu_open = FALSE;
    DestroyMenu(menu);
    free_menu_bitmaps();

    if (id >= 6000 && (int)(id - 6000) < count)
    {
        startmenu_view_hide();
        ShellExecuteW(NULL, L"open", paths[id - 6000], NULL, NULL, SW_SHOWNORMAL);
    }
    else if (id == 5001)
    {
        HWND tray = g_tray_parent;
        startmenu_view_hide();
        wlan_dialog_show(tray);
    }
    else if (id == 5002)
    {
        startmenu_view_hide();
        run_start_command(STARTMENU_CMD_NETWORK, g_tray_parent);
    }
}

static void execute_startmenu_command(UINT cmd)
{
    HWND tray = g_tray_parent;
    if (!g_startmenu_open) return;
    startmenu_view_hide();

    if (cmd >= 4000 && (int)(cmd - 4000) < g_dyn_n)
    {
        WCHAR target[MAX_PATH];
        const WCHAR *path = g_dyn[cmd - 4000].path;

        shortcut_target(path, target);
        startprograms_count_launch(target[0] ? target : path);
        ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL);
        return;
    }

    run_start_command(cmd, tray);
}

#define PCM_OPEN       1
#define PCM_EXPLORE    2
#define PCM_SEARCH     3
#define PCM_SHOWDESK   4
#define PCM_PROPS      5
#define PCM_PIN        6
#define PCM_REMOVE     7

/* The context menu of an item of the Start panel (the verbs the Windows shell offers for the item) */
static void panel_context_menu(HWND hwnd, int hit, POINT screen)
{
    HMENU menu = CreatePopupMenu();
    UINT cmd = g_panel[hit].cmd, id;
    BOOL program = g_panel[hit].zone == ZONE_PROG && cmd != CMD_ALL_PROGRAMS;
    int csidl = command_csidl(cmd);
    BOOL folder = csidl >= 0 && csidl != CSIDL_RECENT && csidl != CSIDL_PRINTERS;
    /* Windows offers "Show on Desktop" for the folders the desktop can show */
    BOOL desktop_item = shellfolder_clsid(csidl) && csidl != CSIDL_PRINTERS;
    /* NoChangeStartMenu: the verbs that change the Start menu are there but grayed */
    BOOL locked = shell_restricted(L"NoChangeStartMenu");

    if (cmd == CMD_ALL_PROGRAMS || g_panel[hit].zone == ZONE_LOGOFF) { DestroyMenu(menu); return; }
    if (program)
    {
        BOOL dyn = cmd >= 4000 && (int)(cmd - 4000) < g_dyn_n;
        BOOL pinned = dyn && g_dyn[cmd - 4000].pinned;
        BOOL fixed = cmd == STARTMENU_CMD_INTERNET || cmd == STARTMENU_CMD_EMAIL;

        BOOL full = !pinned && g_pinned_n >= PANEL_MAX_PINNED;

        AppendMenuW(menu, MF_STRING | (!locked && ((dyn && !full) || fixed) ? 0 : MF_GRAYED), PCM_PIN, pinned || fixed ? L"Unpin from Start menu" : L"Pin to Start menu");
        if (!fixed) AppendMenuW(menu, MF_STRING | (!locked && dyn ? 0 : MF_GRAYED), PCM_REMOVE, L"Remove &from This List");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING | (dyn ? 0 : MF_GRAYED), PCM_PROPS, L"P&roperties");
    }
    else
    {
        AppendMenuW(menu, MF_STRING | MF_DEFAULT, PCM_OPEN, L"&Open");
        if (folder)
        {
            AppendMenuW(menu, MF_STRING, PCM_EXPLORE, L"E&xplore");
            AppendMenuW(menu, MF_STRING, PCM_SEARCH, L"&Search...");
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING | (desktop_item && !locked ? (shellfolder_on_desktop(csidl) ? MF_CHECKED : 0) : MF_GRAYED),
                        PCM_SHOWDESK, L"&Show on Desktop");
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, PCM_PROPS, L"P&roperties");
        }
    }
    g_panel_menu_open = TRUE;
    id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN, screen.x, screen.y, 0, hwnd, NULL);
    g_panel_menu_open = FALSE;
    DestroyMenu(menu);

    switch (id)
    {
    case PCM_PIN:
        if (cmd == STARTMENU_CMD_INTERNET || cmd == STARTMENU_CMD_EMAIL)
        {
            if (cmd == STARTMENU_CMD_INTERNET) g_start.show_internet = FALSE; else g_start.show_email = FALSE;
            startsettings_save(&g_start);
            panel_entries_changed(hwnd);
        }
        else if (cmd >= 4000 && (int)(cmd - 4000) < g_dyn_n)
        {
            START_PROGRAM *p = &g_dyn[cmd - 4000];
            if (p->pinned) startprograms_unpin(p->path);
            else startprograms_pin(p->path, p->title);
            panel_entries_changed(hwnd);
        }
        break;
    case PCM_REMOVE:
        if (cmd >= 4000 && (int)(cmd - 4000) < g_dyn_n)
        {
            START_PROGRAM *p = &g_dyn[cmd - 4000];
            if (p->pinned) startprograms_unpin(p->path);
            startprograms_remove_from_list(p->path);
            panel_entries_changed(hwnd);
        }
        break;
    case PCM_OPEN:
        execute_startmenu_command(cmd);
        break;
    case PCM_EXPLORE:
        startmenu_view_hide();
        shellfolder_open(csidl, TRUE);
        break;
    case PCM_SEARCH:
        startmenu_view_hide();
        run_start_command(STARTMENU_CMD_SEARCH, g_tray_parent);
        break;
    case PCM_SHOWDESK:
        shellfolder_set_on_desktop(csidl, !shellfolder_on_desktop(csidl));
        desktop_view_refresh();
        toolbars_refresh();
        break;
    case PCM_PROPS:
    {
        WCHAR path[MAX_PATH] = {0};

        /* the programs of a new user's list have no folder: notepad.exe */
        if (cmd >= 4000 && (int)(cmd - 4000) < g_dyn_n &&
            !SearchPathW(NULL, g_dyn[cmd - 4000].path, NULL, ARRAY_SIZE(path), path, NULL))
            lstrcpynW(path, g_dyn[cmd - 4000].path, ARRAY_SIZE(path));
        startmenu_view_hide();
        if (path[0])
        {
            SHObjectProperties(NULL, SHOP_FILEPATH, path, NULL);
            break;
        }
        /* the properties of My Computer are the System Properties, those of My Network Places the connections */
        if (csidl == CSIDL_DRIVES) ShellExecuteW(NULL, L"open", L"control.exe", L"sysdm.cpl", NULL, SW_SHOWNORMAL);
        else if (csidl == CSIDL_NETWORK) run_start_command(STARTMENU_CMD_NETWORK, g_tray_parent);
        else if (SUCCEEDED(SHGetFolderPathW(NULL, csidl, NULL, 0, path)))
            SHObjectProperties(NULL, SHOP_FILEPATH, path, NULL);
        break;
    }
    }
}

/* The arrow keys, Tab, Home, End in the Start panel: items of the two columns in reading order, the footer buttons last */
static void panel_key_move(HWND hwnd, WPARAM key)
{
    int i, n = g_panel_n, cur = g_panel_focus, next = cur;
    int zone = cur >= 0 ? g_panel[cur].zone : ZONE_PROG;

    if (zone == ZONE_MORE) zone = ZONE_PROG;   /* All Programs belongs to the programs column */

    if (cur < 0)
    {
        for (i = 0; i < n; i++) if (panel_selectable(i) && g_panel[i].zone == ZONE_PROG) { next = i; break; }
    }
    else if (key == VK_HOME || key == VK_END)
    {
        /* of the column; "All Programs" is the end of the first */
        for (i = 0; i < n; i++)
        {
            int z = g_panel[i].zone == ZONE_MORE ? ZONE_PROG : g_panel[i].zone;

            if (z != zone || !panel_selectable(i)) continue;
            next = i;
            if (key == VK_HOME) break;
        }
    }
    else if (key == VK_DOWN || key == VK_UP || key == VK_TAB)
    {
        int step = (key == VK_UP || (key == VK_TAB && (GetKeyState(VK_SHIFT) & 0x8000))) ? -1 : 1;
        for (i = cur + step; i >= 0 && i < n; i += step)
            if (panel_selectable(i) && (key == VK_TAB || (g_panel[i].zone == zone || (zone == ZONE_PROG && g_panel[i].zone == ZONE_MORE)) || zone == ZONE_LOGOFF)) { next = i; break; }
        if (next == cur && key == VK_TAB)
            for (i = step > 0 ? 0 : n - 1; i >= 0 && i < n; i += step) if (panel_selectable(i)) { next = i; break; }
    }
    else
    {
        /* left and right: to the closest item of the other column (programs, places) or between footer buttons */
        int target_zone = zone == ZONE_PLACES ? ZONE_PROG : zone == ZONE_PROG ? ZONE_PLACES : zone;
        int y = (g_panel[cur].rc.top + g_panel[cur].rc.bottom) / 2, best = -1, dist = 100000;

        if (zone == ZONE_LOGOFF)
        {
            for (i = cur + (key == VK_RIGHT ? 1 : -1); i >= 0 && i < n; i += (key == VK_RIGHT ? 1 : -1))
                if (g_panel[i].zone == ZONE_LOGOFF) { next = i; break; }
        }
        else if ((key == VK_RIGHT && zone == ZONE_PROG) || (key == VK_LEFT && zone == ZONE_PLACES))
        {
            for (i = 0; i < n; i++)
            {
                int d = abs((g_panel[i].rc.top + g_panel[i].rc.bottom) / 2 - y);
                if (panel_selectable(i) && panel_item_seen(i, NULL) && g_panel[i].zone == target_zone && d < dist) { dist = d; best = i; }
            }
            if (best >= 0) next = best;
        }
    }
    if (next < 0) return;
    panel_set_focus(hwnd, next);
    panel_show_item(hwnd, next);
}

/* the info tips of the Start panel items (strings of the Windows shell) */
static const WCHAR *panel_tip_text(UINT cmd)
{
    switch (cmd)
    {
    case STARTMENU_CMD_SEARCH:       return L"Opens a window where you can pick search options and work with search results.";
    case STARTMENU_CMD_HELP:         return L"Opens a central location for Help topics, tutorials, troubleshooting, and other support services.";
    case STARTMENU_CMD_RUN:          return L"Opens a program, folder, document, or Web site.";
    case STARTMENU_CMD_INTERNET:     return L"Opens your Internet browser.";
    case STARTMENU_CMD_EMAIL:        return L"Opens your e-mail program so you can send or read a message.";
    case STARTMENU_CMD_MYDOCS:       return L"Opens the My Documents folder, where you can store letters, reports, notes, and other kinds of documents.";
    case STARTMENU_CMD_RECENT_DOCS:  return L"Displays recently opened documents and folders.";
    case STARTMENU_CMD_MUSIC:        return L"Opens the My Music folder, where you can store music and other audio files.";
    case STARTMENU_CMD_PICTURES:     return L"Opens the My Pictures folder, where you can store digital photos, images, and graphics files.";
    case STARTMENU_CMD_MYNET:        return L"Gives access to, and information about, folders and files on other computers.";
    case STARTMENU_CMD_MYCOMP:       return L"Gives access to, and information about, the disk drives, cameras, scanners, and other hardware connected to your computer.";
    case STARTMENU_CMD_CONNECT_TO:   return L"Connects to other computers, networks, and the Internet.";
    case STARTMENU_CMD_CONTROLPANEL: return L"Provides options for you to customize the appearance and functionality of your computer, add or remove programs, and set up network connections and user accounts.";
    case CMD_ALL_PROGRAMS:           return L"Displays a list of programs on your computer.";
    case STARTMENU_CMD_LOGOFF:       return L"Provides options for closing your programs and logging off, or for leaving your programs running and switching to another user.";
    case STARTMENU_CMD_SHUTDOWN:     return L"Provides options for turning off or restarting your computer, or for activating Stand By or Hibernate modes.";
    }
    return NULL;
}

static void panel_tip_create(HWND hwnd)
{
    TOOLINFOW ti = { sizeof(ti), TTF_SUBCLASS };

    if (g_panel_tip) return;
    g_panel_tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                  0, 0, 0, 0, hwnd, NULL, explorer_hInstance, NULL);
    SendMessageW(g_panel_tip, TTM_SETMAXTIPWIDTH, 0, 300);
    ti.hwnd = hwnd;
    ti.uId = 1;
    ti.lpszText = LPSTR_TEXTCALLBACKW;
    GetClientRect(hwnd, &ti.rect);
    SendMessageW(g_panel_tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}

#define TIMER_HOVER_SUBMENU 201

static BOOL g_panel_sub_left;       /* and the mouse has gone on to another item since */

/* the time the mouse has to rest on an item before its submenu opens, or the open one closes */
static void start_hover_timer(HWND hwnd)
{
    UINT delay = 400;

    SystemParametersInfoW(SPI_GETMENUSHOWDELAY, 0, &delay, 0);
    if (delay < 50) delay = 50;
    if (delay > 2000) delay = 2000;
    SetTimer(hwnd, TIMER_HOVER_SUBMENU, delay, NULL);
}

static BOOL is_panel_submenu_item(const PANEL_ITEM *item)
{
    return item->cmd == CMD_ALL_PROGRAMS || has_flyout(item->cmd);
}

/* An open menu takes the mouse, but the panel beside it goes on following it: resting on another item closes the
 * submenu, which could otherwise only be clicked away. */
static void panel_menu_mouse_move(const MSG *msg)
{
    POINT pt = { (short)LOWORD(msg->lParam), (short)HIWORD(msg->lParam) };   /* of the screen, as the menu takes them */
    int hit = -1;

    if (g_panel_sub < 0 || !g_startmenu_open || !g_start.hover_open) return;
    if (WindowFromPoint(pt) == g_startmenu_wnd)
    {
        if (!panel_mouse_moved(pt)) return;
        ScreenToClient(g_startmenu_wnd, &pt);
        hit = panel_hit_test(pt.x, pt.y);
    }
    else g_panel_mouse_known = FALSE;
    if (hit < 0) hit = g_panel_sub;
    if (hit == g_panel_mouse && (g_start_sizes->modern || hit == g_panel_focus)) return;
    panel_mouse_on(g_startmenu_wnd, hit);
    g_panel_sub_left = hit != g_panel_sub;
    if (!g_panel_sub_left) KillTimer(g_startmenu_wnd, TIMER_HOVER_SUBMENU);
    else start_hover_timer(g_startmenu_wnd);
}

static void open_panel_submenu(HWND hwnd, int idx)
{
    g_panel_sub = idx;
    g_panel_sub_left = FALSE;
    panel_set_focus(hwnd, idx);
    if (g_panel[idx].cmd == CMD_ALL_PROGRAMS)
    {
        RECT wnd_rc;
        GetWindowRect(hwnd, &wnd_rc);
        show_programs_popup_menu(hwnd, wnd_rc.left + g_zone[ZONE_MORE].right, wnd_rc.top + g_zone[ZONE_MORE].bottom);
    }
    else if (has_flyout(g_panel[idx].cmd))
    {
        show_panel_flyout(hwnd, g_panel[idx].cmd, &g_panel[idx].rc);
    }
    g_panel_sub = -1;
    if (g_start_sizes->modern) InvalidateRect(hwnd, NULL, FALSE);
    KillTimer(hwnd, TIMER_HOVER_SUBMENU);
    /* closed because the mouse rests on another one */
    if (g_startmenu_open && g_start.hover_open && g_panel_sub_left && g_panel_mouse >= 0 &&
        is_panel_submenu_item(&g_panel[g_panel_mouse])) SetTimer(hwnd, TIMER_HOVER_SUBMENU, 10, NULL);
}

static void panel_run_item(HWND hwnd, int idx);

static WCHAR panel_letter(const PANEL_ITEM *item)
{
    WCHAR c = panel_underlined(item);

    if (!c && item->title) c = item->title[0];
    CharUpperBuffW(&c, 1);
    return c;
}

/* A letter, as on Windows XP: the only entry that it fits is started at once, of several the next one gets the focus.  The items are in
 * that order already: programs, "All Programs", places, footer. */
static void panel_type(HWND hwnd, WCHAR c)
{
    int i, idx, count = 0, next = -1;

    CharUpperBuffW(&c, 1);
    for (i = 1; i <= g_panel_n; i++)
    {
        idx = (g_panel_focus + i + g_panel_n) % g_panel_n;
        if (!panel_selectable(idx) || panel_letter(&g_panel[idx]) != c) continue;
        if (!count++) next = idx;
    }
    if (!count) return;
    panel_show_keys(hwnd, TRUE);
    panel_set_focus(hwnd, next);
    panel_show_item(hwnd, next);
    if (count == 1) panel_run_item(hwnd, next);
}

/* ---- What programs that read the screen are told (startmenu_acc.c) ---- */

#define WM_PANEL_RUN (WM_APP + 1)   /* the number of an item and its command */

static BOOL g_panel_shown;

int startmenu_entry_count(void)
{
    return g_panel_shown ? g_panel_n : 0;
}

void startmenu_menu_entry(struct start_entry *entry)
{
    static WCHAR name[128];

    memset(entry, 0, sizeof(*entry));
    entry->name = L"Start menu";
    if (!g_panel_shown) return;
    get_display_user_name(name, ARRAY_SIZE(name));
    entry->description = name;
    entry->focus = g_panel_focus < 0;
    GetWindowRect(g_startmenu_wnd, &entry->rc);
}

BOOL startmenu_entry(int idx, struct start_entry *entry)
{
    const PANEL_ITEM *item = &g_panel[idx];

    memset(entry, 0, sizeof(*entry));
    if (idx < 0 || idx >= startmenu_entry_count()) return FALSE;
    entry->rc = item->rc;
    entry->offscreen = !panel_item_seen(idx, NULL);
    /* a half that is scrolled out does not count: programs click at the middle */
    if (zone_column(item->zone) && !entry->offscreen) IntersectRect(&entry->rc, &entry->rc, &zone_column(item->zone)->view);
    MapWindowPoints(g_startmenu_wnd, NULL, (POINT *)&entry->rc, 2);
    if (item->sep) return TRUE;
    entry->name = item->title;
    entry->description = item->subtitle;
    entry->help = panel_tip_text(item->cmd);
    entry->gray = item->gray;
    entry->submenu = is_panel_submenu_item(item);
    entry->submenu_open = idx == g_panel_sub;
    entry->focus = idx == g_panel_focus;
    entry->mouse = idx == g_panel_mouse;
    return TRUE;
}

int startmenu_entry_at(POINT pt)
{
    int i;

    ScreenToClient(g_startmenu_wnd, &pt);
    for (i = 0; i < startmenu_entry_count(); i++) if (panel_item_seen(i, &pt)) return i;
    return -1;
}

BOOL startmenu_entry_set_focus(int idx)
{
    if (idx < 0 || idx >= startmenu_entry_count() || !panel_selectable(idx) || g_panel_menu_open || g_panel_sub >= 0) return FALSE;
    KillTimer(g_startmenu_wnd, TIMER_HOVER_SUBMENU);
    panel_show_keys(g_startmenu_wnd, TRUE);
    panel_set_focus(g_startmenu_wnd, idx);
    panel_show_item(g_startmenu_wnd, idx);
    return TRUE;
}

BOOL startmenu_entry_run(int idx)
{
    if (idx < 0 || idx >= startmenu_entry_count() || !panel_selectable(idx)) return FALSE;
    return PostMessageW(g_startmenu_wnd, WM_PANEL_RUN, idx, g_panel[idx].cmd);
}

/* Enter, or a program that asks for it */
static void panel_run_item(HWND hwnd, int idx)
{
    if (is_panel_submenu_item(&g_panel[idx])) open_panel_submenu(hwnd, idx);
    else execute_startmenu_command(g_panel[idx].cmd);
}

/* Two-column Start panel window procedure */
static LRESULT CALLBACK two_column_startmenu_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (startmenu_view_menu_icon(msg, lparam)) return TRUE;
    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, g_panel_size.cx, g_panel_size.cy), prev = SelectObject(mem, bmp);

        panel_paint(mem);
        BitBlt(hdc, 0, 0, g_panel_size.cx, g_panel_size.cy, mem, 0, 0, SRCCOPY);
        SelectObject(mem, prev);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_VSCROLL:
        KillTimer(hwnd, TIMER_HOVER_SUBMENU);
        if (g_startmenu_open) panel_scroll_bar(hwnd, (HWND)lparam, LOWORD(wparam));
        return 0;

    case WM_MOUSEWHEEL:
    {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };

        KillTimer(hwnd, TIMER_HOVER_SUBMENU);
        if (g_startmenu_open) panel_wheel(hwnd, (short)HIWORD(wparam), pt);
        return 0;
    }

    case WM_GETOBJECT:
        return startmenu_acc_object(hwnd, wparam, lparam);

    case WM_PANEL_RUN:
        /* the menu may have changed or closed since */
        if (g_panel_shown && !g_panel_menu_open && g_panel_sub < 0 && (int)wparam < g_panel_n && panel_selectable(wparam) &&
            g_panel[wparam].cmd == (UINT)lparam) panel_run_item(hwnd, wparam);
        return 0;

    case WM_NOTIFY:
        if (((NMHDR *)lparam)->hwndFrom == g_panel_tip && ((NMHDR *)lparam)->code == TTN_GETDISPINFOW)
        {
            NMTTDISPINFOW *info = (NMTTDISPINFOW *)lparam;
            const WCHAR *text = g_panel_mouse >= 0 ? panel_tip_text(g_panel[g_panel_mouse].cmd) : NULL;
            info->lpszText = (WCHAR *)(text ? text : L"");     /* szText is too short for some */
            return 0;
        }
        break;

    case WM_MOUSEMOVE:
    {
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };
        int hit = panel_hit_test(pt.x, pt.y);
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };

        if (!(wparam & MK_LBUTTON)) g_panel_press = -1;   /* released outside of the menu */
        panel_tip_create(hwnd);
        ClientToScreen(hwnd, &pt);
        if (panel_mouse_moved(pt) && (hit != g_panel_mouse || (!g_start_sizes->modern && hit != g_panel_focus)))
        {
            KillTimer(hwnd, TIMER_HOVER_SUBMENU);
            panel_mouse_on(hwnd, hit);
            SendMessageW(g_panel_tip, TTM_POP, 0, 0);
            if (g_start.hover_open && hit >= 0 && is_panel_submenu_item(&g_panel[hit])) start_hover_timer(hwnd);
        }
        TrackMouseEvent(&tme);
        return 0;
    }

    case WM_TIMER:
        if (wparam == TIMER_HOVER_SUBMENU)
        {
            KillTimer(hwnd, TIMER_HOVER_SUBMENU);
            if (g_panel_sub >= 0)
            {
                if (g_panel_sub_left) EndMenu();
            }
            else if (g_startmenu_open && !g_panel_menu_open && g_panel_mouse >= 0 &&
                is_panel_submenu_item(&g_panel[g_panel_mouse]))
                open_panel_submenu(hwnd, g_panel_mouse);
            return 0;
        }
        break;

    case WM_MENUSELECT:
        startmenu_view_menu_select(wparam, lparam);
        return 0;

    case WM_MOUSELEAVE:
        if (g_panel_sub >= 0) return 0;   /* the submenu has taken the mouse */
        KillTimer(hwnd, TIMER_HOVER_SUBMENU);
        g_panel_mouse_known = FALSE;
        panel_mouse_on(hwnd, -1);
        return 0;

    case WM_LBUTTONDBLCLK:
        return 0;

    case WM_LBUTTONDOWN:
    {
        int hit;

        KillTimer(hwnd, TIMER_HOVER_SUBMENU);
        if (!g_startmenu_open) return 0;
        hit = panel_hit_test((short)LOWORD(lparam), (short)HIWORD(lparam));
        if (hit < 0) return 0;
        panel_show_keys(hwnd, FALSE);
        if (is_panel_submenu_item(&g_panel[hit]))
            open_panel_submenu(hwnd, hit);
        else
        {
            g_panel_press = hit;   /* the item runs when the button is released over it */
            if (g_start_sizes->modern) InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP:
    {
        int hit = panel_hit_test((short)LOWORD(lparam), (short)HIWORD(lparam)), pressed = g_panel_press;

        g_panel_press = -1;
        if (pressed >= 0 && g_start_sizes->modern) InvalidateRect(hwnd, NULL, FALSE);
        if (g_startmenu_open && hit >= 0 && hit == pressed) execute_startmenu_command(g_panel[hit].cmd);
        return 0;
    }

    case WM_RBUTTONUP:
    {
        int hit;
        POINT pt = { (short)LOWORD(lparam), (short)HIWORD(lparam) };

        KillTimer(hwnd, TIMER_HOVER_SUBMENU);
        if (!g_startmenu_open) return 0;
        hit = panel_hit_test(pt.x, pt.y);
        if (hit >= 0)
        {
            ClientToScreen(hwnd, &pt);
            panel_context_menu(hwnd, hit, pt);
        }
        return 0;
    }

    case WM_CONTEXTMENU:
        /* the menu key and Shift+F10; the mouse has WM_RBUTTONUP */
        if (g_startmenu_open && lparam == -1 && g_panel_focus >= 0)
        {
            POINT pt = { g_panel[g_panel_focus].rc.left + panel_scale(20), g_panel[g_panel_focus].rc.bottom - panel_scale(4) };

            panel_show_item(hwnd, g_panel_focus);
            pt.y = g_panel[g_panel_focus].rc.bottom - panel_scale(4);
            ClientToScreen(hwnd, &pt);
            panel_context_menu(hwnd, g_panel_focus, pt);
        }
        return 0;

    case WM_CHAR:
        /* with the search box on the taskbar, typing in the Start menu searches, like on Windows 10 and 11 */
        if (wparam > ' ' && toolbars_search_available())
        {
            startmenu_view_hide();
            toolbars_search_type((WCHAR)wparam);
            return 0;
        }
        if (wparam > ' ' && g_startmenu_open && !g_panel_menu_open) panel_type(hwnd, wparam);
        break;

    case WM_KEYDOWN:
        KillTimer(hwnd, TIMER_HOVER_SUBMENU);   /* the keyboard moves the selection now */
        if (wparam == VK_ESCAPE)
        {
            close_start_menu();
            return 0;
        }
        if (wparam == VK_UP || wparam == VK_DOWN || wparam == VK_LEFT || wparam == VK_RIGHT || wparam == VK_TAB ||
            wparam == VK_HOME || wparam == VK_END)
        {
            panel_show_keys(hwnd, TRUE);
            panel_key_move(hwnd, wparam);
            return 0;
        }
        if (wparam == VK_RETURN || wparam == VK_SPACE)
        {
            if (g_panel_focus >= 0) panel_run_item(hwnd, g_panel_focus);
            return 0;
        }
        break;

    case WM_ACTIVATE:
        if (g_panel_menu_open) return 0;
        if (LOWORD(wparam) == WA_INACTIVE)
        {
            startmenu_view_hide();
            return 0;
        }
        break;

    case WM_ACTIVATEAPP:
        if (!wparam && !g_panel_menu_open)
        {
            startmenu_view_hide();
            return 0;
        }
        break;

    case WM_KILLFOCUS:
        if (g_panel_menu_open) return 0;
        startmenu_view_hide();
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
    return 0;
}

void startmenu_view_show(HWND tray_hwnd, const RECT *btn_rect)
{
    THEME_CONFIG config, *theme = &config;
    TASKBAR_SETTINGS *settings;
    int style = THEME_STARTMENU_CLASSIC;

    theme_get_current(theme);
    taskbar_settings_load();
    settings = taskbar_settings_get();

    g_tray_parent = tray_hwnd;

    if (g_startmenu_open)
    {
        startmenu_view_hide();
        return;
    }

    if (GetTickCount() - g_last_close_tick < 350)
    {
        return;
    }

    start_programs_listing();
    start_file_menu(&recent_slot, CSIDL_RECENT, FALSE);
    check_shown_user(50);

    if (settings)
        style = settings->start_menu_style;
    else if (theme)
        style = theme->start_menu_style;

    if (style == THEME_STARTMENU_CLASSIC)
    {
        show_classic_start_menu(tray_hwnd, btn_rect);
    }
    else
    {
        /* Two-column Windows XP Start Menu Window */
        MONITORINFO mi = { sizeof(mi) };

        GetMonitorInfoW(MonitorFromRect(btn_rect, MONITOR_DEFAULTTONEAREST), &mi);
        g_panel_corner.x = btn_rect->left;
        g_panel_corner.y = btn_rect->top;
        /* down to the taskbar: one that hides itself or is not kept on top takes nothing from the work area */
        g_panel_room = max(btn_rect->top - mi.rcWork.top, 0);
        g_panel_wide = mi.rcWork.right - btn_rect->left;
        g_column[0].pos = g_column[1].pos = 0;
        panel_layout();
        g_panel_focus = g_panel_mouse = g_panel_press = -1;
        g_panel_mouse_known = g_panel_keys = FALSE;

        if (!g_startmenu_wnd)
        {
            WNDCLASSW wc;
            memset(&wc, 0, sizeof(wc));
            wc.style = CS_DBLCLKS | CS_DROPSHADOW;   /* the XP Start menu casts a shadow (SPI_GETDROPSHADOW) */
            wc.lpfnWndProc = two_column_startmenu_proc;
            wc.hInstance = explorer_hInstance;
            wc.lpszClassName = STARTMENU_WND_CLASS;
            wc.hCursor = LoadCursorW(NULL, (const WCHAR *)IDC_ARROW);
            RegisterClassW(&wc);

            g_startmenu_wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                                              STARTMENU_WND_CLASS, NULL,
                                              WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                                              panel_origin().x, panel_origin().y, g_panel_size.cx, g_panel_size.cy,
                                              tray_hwnd, NULL, wc.hInstance, NULL);
        }

        /* before the menu is shown: that alone can bring it to the front (Wine grants a new window one try) */
        g_return_to = NULL;
        remember_foreground();
        g_panel_shown = TRUE;
        panel_place(g_startmenu_wnd, HWND_TOPMOST, SWP_SHOWWINDOW);
        NotifyWinEvent(EVENT_SYSTEM_MENUPOPUPSTART, g_startmenu_wnd, OBJID_CLIENT, CHILDID_SELF);
        take_foreground(g_startmenu_wnd);
        SetFocus(g_startmenu_wnd);

        if (!g_mouse_hook)
            g_mouse_hook = SetWindowsHookExW(WH_MOUSE, mouse_hook_proc, NULL, GetCurrentThreadId());

        g_startmenu_open = TRUE;
        g_button_pressed = TRUE;
        update_startbutton_tip();
        InvalidateRect(g_startbutton_hwnd, NULL, FALSE);
    }
}

void startmenu_view_hide(void)
{
    if (g_mouse_hook)
    {
        UnhookWindowsHookEx(g_mouse_hook);
        g_mouse_hook = NULL;
    }
    if (g_startmenu_wnd && IsWindowVisible(g_startmenu_wnd))
    {
        KillTimer(g_startmenu_wnd, TIMER_HOVER_SUBMENU);
        g_panel_shown = FALSE;
        g_panel_focus = g_panel_mouse = -1;
        ShowWindow(g_startmenu_wnd, SW_HIDE);
        NotifyWinEvent(EVENT_SYSTEM_MENUPOPUPEND, g_startmenu_wnd, OBJID_CLIENT, CHILDID_SELF);
    }
    g_startmenu_open = FALSE;
    g_button_pressed = FALSE;
    update_startbutton_tip();
    g_button_hovered = FALSE;
    g_last_close_tick = GetTickCount();
    if (g_startbutton_hwnd)
        InvalidateRect(g_startbutton_hwnd, NULL, FALSE);
}

BOOL startmenu_view_is_open(void)
{
    return g_startmenu_open;
}

/* Ctrl+Esc and the Windows key (SC_TASKLIST on the shell window): open the Start menu like a click on Start, or close
 * it.  A taskbar that is not kept on top comes in front of the windows first. */
void startmenu_toggle(void)
{
    RECT rc;

    if (!g_startbutton_hwnd) return;
    if (g_startmenu_open)
    {
        close_start_menu();
        return;
    }
    SetWindowPos(GetParent(g_startbutton_hwnd), HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    GetWindowRect(g_startbutton_hwnd, &rc);
    startmenu_view_show(GetParent(g_startbutton_hwnd), &rc);
}

/* Run a Start menu command from elsewhere (the Windows key shortcuts of the taskbar) */
void startmenu_run(UINT cmd, HWND tray)
{
    g_return_to = NULL;
    run_start_command(cmd, tray);
}

/* ========================================================================= */
/*                         START BUTTON IMPLEMENTATION                       */
/* ========================================================================= */

int startbutton_get_desired_width(void)
{
    HTHEME theme = theme_open(NULL, L"Start::Button");
    int width = shell_scale(53);   /* Windows Classic: measured on Windows XP */

    if (theme && theme_taskbar_sizes()->start_width)
    {
        width = TASKBAR_SIZE(start_width);
        CloseThemeData(theme);
    }
    else if (theme)
    {
        SIZE size = {0};
        HDC hdc = GetDC(NULL);
        LOGFONTW tf;
        if (shell_theme_part_size(theme, hdc, 0, 1, &size) && size.cx > 0) width = size.cx;
        if (FAILED(GetThemeFont(theme, hdc, 0, 1, TMT_FONT, &tf)))
        {
            /* a style without Start::Button (see WM_PAINT): flag, gap and "start" in bold Tahoma, 6 pixels each side */
            HFONT font, prev;
            memset(&tf, 0, sizeof(tf));
            tf.lfHeight = -shell_scale(11);
            tf.lfWeight = FW_BOLD;
            lstrcpyW(tf.lfFaceName, L"Tahoma");
            font = CreateFontIndirectW(&tf);
            prev = SelectObject(hdc, font);
            GetTextExtentPoint32W(hdc, L"start", 5, &size);
            SelectObject(hdc, prev);
            DeleteObject(font);
            width = max(width, shell_scale(6 + 25 + 3) + size.cx + shell_scale(6));
        }
        ReleaseDC(NULL, hdc);
        CloseThemeData(theme);
    }
    return width;
}

/* The button of the modern bar: our mark alone on a plate. In front of the plate there is room, which belongs to the button, so
 * that the corner of the screen opens the menu. */
static void paint_modern_startbutton(HWND hwnd, HDC hdc)
{
    HTHEME theme = theme_open(hwnd, L"Start::Button");
    int size = TASKBAR_SIZE(start_icon);
    HICON icon = (HICON)LoadImageW(WexResModule(), MAKEINTRESOURCEW(IDI_START), IMAGE_ICON, size, size, LR_DEFAULTCOLOR);
    RECT rc;

    GetClientRect(hwnd, &rc);
    DrawThemeParentBackground(hwnd, hdc, NULL);
    rc.left += TASKBAR_SIZE(start_lead);
    if (theme)
    {
        RECT plate = rc;

        shell_plate_rect(&plate);
        /* normal, hot, pressed, and while the menu is open */
        DrawThemeBackground(theme, hdc, 0, g_startmenu_open ? 4 : g_button_pressed ? 3 : g_button_hovered ? 2 : 1, &plate, NULL);
        CloseThemeData(theme);
    }
    if (icon)
    {
        shellres_draw_icon(hdc, rc.left + (rc.right - rc.left - size) / 2, rc.top + (rc.bottom - rc.top - size) / 2, icon, size);
        DestroyIcon(icon);
    }
}

/* The tip "Start", for the button that does not show the word, while the menu is closed. The tool goes when there is to be no tip:
 * TTM_ACTIVATE does not stop one that is about to come. */
static void update_startbutton_tip(void)
{
    static HWND tip;
    static BOOL added;
    BOOL wanted = theme_taskbar_sizes()->start_width && !g_startmenu_open;
    TOOLINFOW ti = { sizeof(ti), TTF_SUBCLASS | TTF_IDISHWND, g_startbutton_hwnd, (UINT_PTR)g_startbutton_hwnd };

    if (!IsWindow(tip))
    {
        if (!wanted) return;
        tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                              0, 0, 0, 0, g_startbutton_hwnd, NULL, explorer_hInstance, NULL);
        added = FALSE;
    }
    if (wanted == added) return;
    ti.lpszText = (WCHAR *)L"Start";
    SendMessageW(tip, wanted ? TTM_ADDTOOLW : TTM_DELTOOLW, 0, (LPARAM)&ti);
    added = wanted;
}

static LRESULT CALLBACK startbutton_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        HFONT font, old_font;
        LOGFONTW lf;
        BOOL is_themed = theme_is_visual_styles_active();

        if (theme_taskbar_sizes()->start_width)
        {
            HDC buffered;
            HPAINTBUFFER buffer = BeginBufferedPaint(hdc, &ps.rcPaint, BPBF_COMPATIBLEBITMAP, NULL, &buffered);

            paint_modern_startbutton(hwnd, buffer ? buffered : hdc);
            if (buffer) EndBufferedPaint(buffer, TRUE);
            EndPaint(hwnd, &ps);
            return 0;
        }
        GetClientRect(hwnd, &rc);

        /* 1. Draw Windows Logo Icon */
        if (!g_winlogo_icon)
        {
            g_winlogo_icon = (HICON)LoadImageW(WexResModule(), MAKEINTRESOURCEW(IDI_START),
                                               IMAGE_ICON, shell_scale(16), shell_scale(16), LR_DEFAULTCOLOR);
            if (!g_winlogo_icon)
                g_winlogo_icon = (HICON)LoadImageW(NULL, (const WCHAR *)IDI_WINLOGO,
                                                   IMAGE_ICON, shell_scale(16), shell_scale(16), LR_DEFAULTCOLOR | LR_SHARED);
        }

        if (is_themed)
        {
            /* Start::Button from the visual style: three images (normal, hot, pressed) and the style's font */
            HTHEME theme = OpenThemeData(hwnd, L"Start::Button");
            if (theme)
            {
                int state = g_button_pressed ? 3 : (g_button_hovered ? 2 : 1);
                RECT text_rc;
                LOGFONTW tf;
                COLORREF color = RGB(255, 255, 255), shadow = 0;
                POINT offset = { shell_scale(2), shell_scale(2) };

                /* the button image has transparent corners: the taskbar shows through */
                DrawThemeParentBackground(hwnd, hdc, NULL);
                {
                    /* the picture of the style (33 pixels) is taller than the taskbar: Windows cuts off the lower rows */
                    SIZE natural = {0};
                    RECT pic = rc;

                    if (shell_theme_part_size(theme, hdc, 0, state, &natural) && natural.cy > rc.bottom)
                        pic.bottom = natural.cy;
                    shell_draw_theme_part(theme, hdc, 0, state, &pic);
                }
                GetThemeBackgroundContentRect(theme, hdc, 0, state, &rc, &text_rc);
                SetRect(&text_rc, rc.left + shell_scale(text_rc.left - rc.left), rc.top + shell_scale(text_rc.top - rc.top),
                        rc.right - shell_scale(rc.right - text_rc.right), rc.bottom - shell_scale(rc.bottom - text_rc.bottom));
                {
                    /* the flag is a 32 bit bitmap with alpha, drawn left aligned like a button image list */
                    HBITMAP flag = shellres_bitmap(L"explorer", 143, IDB_STARTFLAG);
                    BITMAP bm;
                    if (flag) shellres_premultiply(flag);
                    if (flag && GetObjectW(flag, sizeof(bm), &bm))
                    {
                        HDC mem = CreateCompatibleDC(hdc);
                        BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
                        int off = g_button_pressed ? 1 : 0, fw = shell_scale(bm.bmWidth), fh = shell_scale(bm.bmHeight);
                        HBITMAP prev = SelectObject(mem, flag);
                        int fy = (rc.bottom - rc.top - fh) / 2 + off;
                        /* an open replacement may come without alpha: black is transparent then */
                        if (bm.bmBitsPixel == 32)
                            AlphaBlend(hdc, text_rc.left + off, fy, fw, fh, mem, 0, 0, bm.bmWidth, bm.bmHeight, blend);
                        else
                            TransparentBlt(hdc, text_rc.left + off, fy, fw, fh, mem, 0, 0, bm.bmWidth, bm.bmHeight, RGB(0, 0, 0));
                        SelectObject(mem, prev);
                        DeleteDC(mem);
                        text_rc.left += fw + shell_scale(3);
                    text_rc.right = max(text_rc.right, rc.right - shell_scale(6));
                    }
                    if (flag) DeleteObject(flag);
                }
                /* a style without a Start::Button class falls back to Button, which has no font or colors:
                 * use the button text color and the bold Tahoma of the classic button */
                if (FAILED(GetThemeColor(theme, 0, state, TMT_TEXTCOLOR, &color)))
                {
                    color = shadow = GetSysColor(COLOR_BTNTEXT);
                    offset.x = offset.y = 0;
                }
                GetThemeColor(theme, 0, state, TMT_TEXTSHADOWCOLOR, &shadow);
                GetThemePosition(theme, 0, state, TMT_TEXTSHADOWOFFSET, &offset);
                if (FAILED(GetThemeFont(theme, hdc, 0, state, TMT_FONT, &tf)))
                {
                    memset(&tf, 0, sizeof(tf));
                    tf.lfHeight = -shell_scale(11);
                    tf.lfWeight = FW_BOLD;
                    lstrcpyW(tf.lfFaceName, L"Tahoma");
                }
                {
                    HFONT tfont = CreateFontIndirectW(&tf), tprev = SelectObject(hdc, tfont);
                    RECT sr = text_rc;
                    SetBkMode(hdc, TRANSPARENT);
                    OffsetRect(&sr, offset.x, offset.y);
                    SetTextColor(hdc, shadow);
                    DrawTextW(hdc, L"start", -1, &sr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    SetTextColor(hdc, color);
                    DrawTextW(hdc, L"start", -1, &text_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    SelectObject(hdc, tprev);
                    DeleteObject(tfont);
                }
                CloseThemeData(theme);
            }
        }
        else
        {
            /* --- Authentic Windows Classic 3D Start Button --- */
            int icon_size = shell_scale(16);
            int icon_x, icon_y;
            RECT text_rc;

            if (g_button_pressed)
            {
                DrawEdge(hdc, &rc, EDGE_SUNKEN, BF_RECT | BF_ADJUST);
                FillRect(hdc, &rc, GetSysColorBrush(COLOR_BTNFACE));
            }
            else
            {
                DrawEdge(hdc, &rc, EDGE_RAISED, BF_RECT | BF_ADJUST);
                FillRect(hdc, &rc, GetSysColorBrush(COLOR_BTNFACE));
            }

            icon_x = rc.left + shell_scale(2) + (g_button_pressed ? 1 : 0);
            icon_y = rc.top + (rc.bottom - rc.top - icon_size) / 2 + shell_scale(1) + (g_button_pressed ? 1 : 0);

            {
                /* the classic button shows the flag picture of the shell (IDB_STARTCLASSIC, black is transparent) */
                HBITMAP flag = shellres_bitmap(L"explorer", 176, 0);

                if (flag)
                {
                    HDC mem = CreateCompatibleDC(hdc);
                    HBITMAP prev = SelectObject(mem, flag);
                    TransparentBlt(hdc, icon_x, icon_y, icon_size, icon_size, mem, 0, 0, 16, 16, RGB(0, 0, 0));
                    SelectObject(mem, prev);
                    DeleteDC(mem);
                    DeleteObject(flag);
                }
                else if (g_winlogo_icon)
                    shellres_draw_icon(hdc, icon_x, icon_y, g_winlogo_icon, icon_size);
            }

            memset(&lf, 0, sizeof(lf));
            lf.lfHeight = -shell_scale(11);
            lf.lfWeight = FW_BOLD;
            lstrcpyW(lf.lfFaceName, L"Tahoma");
            font = CreateFontIndirectW(&lf);

            text_rc = rc;
            text_rc.left = icon_x + icon_size + shell_scale(1);
            text_rc.top = rc.top + (g_button_pressed ? 1 : 0);
            text_rc.bottom = rc.bottom + (g_button_pressed ? 1 : 0);

            old_font = SelectObject(hdc, font);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, GetSysColor(COLOR_BTNTEXT));

            DrawTextW(hdc, L"Start", -1, &text_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(hdc, old_font);
            DeleteObject(font);
        }

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_MOUSEMOVE:
    {
        TRACKMOUSEEVENT tme;
        if (!g_button_hovered)
        {
            g_button_hovered = TRUE;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        memset(&tme, 0, sizeof(tme));
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd;
        TrackMouseEvent(&tme);
        return 0;
    }

    case WM_MOUSELEAVE:
    {
        if (g_button_hovered)
        {
            g_button_hovered = FALSE;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN:
    {
        SetCapture(hwnd);
        g_button_pressed = TRUE;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_LBUTTONUP:
    {
        RECT rc, btn_screen_rc;
        POINT pt;
        BOOL was_captured = (GetCapture() == hwnd);

        if (was_captured)
            ReleaseCapture();

        pt.x = (short)LOWORD(lparam);
        pt.y = (short)HIWORD(lparam);
        GetClientRect(hwnd, &rc);

        if (PtInRect(&rc, pt) && was_captured)
        {
            if (g_startmenu_open)
            {
                close_start_menu();
            }
            else if (GetTickCount() - g_last_close_tick >= 350)
            {
                GetWindowRect(hwnd, &btn_screen_rc);
                startmenu_view_show(GetParent(hwnd), &btn_screen_rc);
            }
            else
            {
                g_button_pressed = FALSE;
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        else
        {
            g_button_pressed = FALSE;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
    {
        if (!g_startmenu_open)
        {
            g_button_pressed = FALSE;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }

    case WM_RBUTTONUP:
    {
        HMENU hMenu = CreatePopupMenu();
        POINT pt;
        POINT screen_pt;
        UINT cmd;

        pt.x = (short)LOWORD(lparam);
        pt.y = (short)HIWORD(lparam);
        screen_pt = pt;

        ClientToScreen(hwnd, &screen_pt);

        AppendMenuW(hMenu, MF_STRING, IDM_STARTBTN_OPEN, L"&Open");
        AppendMenuW(hMenu, MF_STRING, IDM_STARTBTN_EXPLORE, L"&Explore");
        AppendMenuW(hMenu, MF_STRING, IDM_STARTBTN_SEARCH, L"&Search...");
        AppendMenuW(hMenu, MF_STRING, IDM_STARTBTN_PROPERTIES, L"P&roperties");
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(hMenu, MF_STRING, IDM_STARTBTN_OPEN_ALL, L"O&pen All Users");
        AppendMenuW(hMenu, MF_STRING, IDM_STARTBTN_EXPLORE_ALL, L"E&xplore All Users");

        SetForegroundWindow(hwnd);
        cmd = TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_RETURNCMD,
                             screen_pt.x, screen_pt.y, 0, hwnd, NULL);
        DestroyMenu(hMenu);

        switch (cmd)
        {
        case IDM_STARTBTN_OPEN:
        {
            WCHAR prog_dir[MAX_PATH];
            if (SHGetFolderPathW(NULL, CSIDL_STARTMENU, NULL, 0, prog_dir) == S_OK)
                ShellExecuteW(NULL, L"open", prog_dir, NULL, NULL, SW_SHOWNORMAL);
            break;
        }
        case IDM_STARTBTN_EXPLORE:
        {
            WCHAR prog_dir[MAX_PATH];
            if (SHGetFolderPathW(NULL, CSIDL_STARTMENU, NULL, 0, prog_dir) == S_OK)
                ShellExecuteW(NULL, L"explore", prog_dir, NULL, NULL, SW_SHOWNORMAL);
            break;
        }
        case IDM_STARTBTN_OPEN_ALL:
        case IDM_STARTBTN_EXPLORE_ALL:
        {
            WCHAR dir[MAX_PATH];
            if (SHGetFolderPathW(NULL, CSIDL_COMMON_STARTMENU, NULL, 0, dir) == S_OK)
                ShellExecuteW(NULL, cmd == IDM_STARTBTN_OPEN_ALL ? L"open" : L"explore", dir, NULL, NULL, SW_SHOWNORMAL);
            break;
        }
        case IDM_STARTBTN_SEARCH:
            run_start_command(STARTMENU_CMD_SEARCH, hwnd);
            break;
        case IDM_STARTBTN_PROPERTIES:
            taskbar_props_show(hwnd);
            break;
        }
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

HWND startbutton_create(HWND parent_tray, int x, int y, int width, int height)
{
    WNDCLASSW wc;

    if (g_startbutton_hwnd)
    {
        startbutton_resize(x, y, width, height);
        return g_startbutton_hwnd;
    }

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = startbutton_proc;
    wc.hInstance = explorer_hInstance;
    wc.lpszClassName = STARTBUTTON_CLASS;
    wc.hCursor = LoadCursorW(NULL, (const WCHAR *)IDC_ARROW);
    RegisterClassW(&wc);

    g_startbutton_hwnd = CreateWindowExW(0, STARTBUTTON_CLASS, L"Start",
                                         WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                         x, y, width, height,
                                         parent_tray, NULL, wc.hInstance, NULL);

    if (g_startbutton_hwnd)
    {
        start_programs_listing();
        start_file_menu(&recent_slot, CSIDL_RECENT, FALSE);
        startmenu_view_user_changed();
    }
    return g_startbutton_hwnd;
}

void startbutton_resize(int x, int y, int width, int height)
{
    if (g_startbutton_hwnd)
    {
        SetWindowPos(g_startbutton_hwnd, NULL, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
        update_startbutton_tip();
    }
}

void startbutton_destroy(void)
{
    if (g_startmenu_wnd)
    {
        DestroyWindow(g_startmenu_wnd);
        g_startmenu_wnd = NULL;
    }
    if (g_banner_wnd)
    {
        DestroyWindow(g_banner_wnd);
        g_banner_wnd = NULL;
    }
    if (g_startbutton_hwnd)
    {
        DestroyWindow(g_startbutton_hwnd);
        g_startbutton_hwnd = NULL;
    }
}
