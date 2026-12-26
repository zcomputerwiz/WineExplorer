/*
 * WineExplorer Desktop Environment - Automatic Updates Tray Applet
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <windows.h>
#include <shellapi.h>
#include <wexhost.h>
#include <wexupdate_text.h>

#include "wine/debug.h"
#include "resource.h"
#include "module.h"
#include "updatetray.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define WM_UPDATETRAY_NOTIFY  (WM_APP + 230)
#define WM_UPDATETRAY_CHANGED (WM_APP + 231)
#define WM_UPDATETRAY_STATUS  (WM_APP + 232)
#define IDT_UPDATETRAY_RETRY  104
#define UPDATETRAY_CLASS_NAME L"Update Tray Window"
#define UPDATETRAY_ICON_ID    1004
#define UPDATETRAY_REG_KEY    L"Software\\WineExplorer\\WindowsUpdate"
#define UPDATETRAY_REG_DAY    L"LastBalloonDay"
#define UPDATETRAY_REG_BACK   L"LastTakenBack"      /* the version whose removal this user was told about */

#define IDM_UPD_OPEN     2401
#define IDM_UPD_SETTINGS 2402

struct updatetray_result
{
    DWORD err;
    WEX_UPDATE_STATUS status;
};

struct updatetray_ctx
{
    LONG refs;
    SRWLOCK lock;
    HWND hwnd;
    BOOL subscribed;
    BOOL refreshing;
    BOOL refresh_again;
    BOOL icon_added;
    BOOL have_last;
    int current_icon;
    UINT taskbar_created;
    NOTIFYICONDATAW nid;
    struct updatetray_result *pending;
    struct updatetray_result last_result;
};

struct updatetray_job
{
    struct updatetray_ctx *ctx;
    HMODULE module;
};

static HWND g_hwnd_updatetray = NULL;
static struct updatetray_ctx *g_ctx = NULL;

static void ut_ctx_release(struct updatetray_ctx *ctx)
{
    if (InterlockedDecrement(&ctx->refs) == 0)
    {
        if (ctx->pending) free(ctx->pending);
        if (ctx->nid.hIcon) DestroyIcon(ctx->nid.hIcon);
        free(ctx);
    }
}

static DWORD today_yyyymmdd(void)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    return (DWORD)st.wYear * 10000u + (DWORD)st.wMonth * 100u + (DWORD)st.wDay;
}

static BOOL balloon_allowed_today(void)
{
    HKEY key;
    DWORD val = 0, size = sizeof(val), type = 0;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, UPDATETRAY_REG_KEY, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(key, UPDATETRAY_REG_DAY, NULL, &type, (BYTE *)&val, &size) != ERROR_SUCCESS ||
            type != REG_DWORD)
            val = 0;
        RegCloseKey(key);
    }
    return val != today_yyyymmdd();
}

static void mark_balloon_shown_today(void)
{
    HKEY key;
    DWORD val = today_yyyymmdd();

    if (RegCreateKeyExW(HKEY_CURRENT_USER, UPDATETRAY_REG_KEY, 0, NULL, 0, KEY_SET_VALUE,
                        NULL, &key, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(key, UPDATETRAY_REG_DAY, 0, REG_DWORD, (const BYTE *)&val, sizeof(val));
        RegCloseKey(key);
    }
}

/* An update that was taken back is said once to each user, whatever else was said today. */
static BOOL taken_back_is_news(const char *version)
{
    char known[96] = "";
    DWORD size = sizeof(known);

    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\WineExplorer\\WindowsUpdate", "LastTakenBack", RRF_RT_REG_SZ, NULL, known, &size))
        return TRUE;
    return strcmp(known, version) != 0;
}

static void mark_taken_back_said(const char *version)
{
    WCHAR text[96];

    wex_update_utf8_to_wide(version, text, ARRAY_SIZE(text));
    RegSetKeyValueW(HKEY_CURRENT_USER, UPDATETRAY_REG_KEY, UPDATETRAY_REG_BACK, REG_SZ, text, (lstrlenW(text) + 1) * sizeof(WCHAR));
}

static DWORD WINAPI ut_fetch_thread(void *arg)
{
    struct updatetray_job *job = arg;
    struct updatetray_ctx *ctx = job->ctx;
    HMODULE module = job->module;
    struct updatetray_result *res = calloc(1, sizeof(*res));
    struct updatetray_result *old = NULL;
    HWND target = NULL;

    if (res)
        res->err = WexUpdateStatus(&res->status);

    AcquireSRWLockExclusive(&ctx->lock);
    target = ctx->hwnd;
    if (target && res)
    {
        old = ctx->pending;
        ctx->pending = res;
        res = NULL;
    }
    ReleaseSRWLockExclusive(&ctx->lock);

    free(old);
    free(res);
    if (target)
        PostMessageW(target, WM_UPDATETRAY_STATUS, 0, 0);
    free(job);
    ut_ctx_release(ctx);
    if (module)
        FreeLibraryAndExitThread(module, 0);
    return 0;
}

static void ut_start_refresh(struct updatetray_ctx *ctx)
{
    struct updatetray_job *job;
    HMODULE module = NULL;
    HANDLE thread;

    if (ctx->refreshing)
    {
        ctx->refresh_again = TRUE;
        return;
    }
    job = calloc(1, sizeof(*job));
    if (!job) return;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            (LPCWSTR)ut_fetch_thread, &module))
    {
        free(job);
        return;
    }
    job->ctx = ctx;
    job->module = module;
    ctx->refreshing = TRUE;
    ctx->refresh_again = FALSE;
    InterlockedIncrement(&ctx->refs);
    thread = CreateThread(NULL, 0, ut_fetch_thread, job, 0, NULL);
    if (!thread)
    {
        ctx->refreshing = FALSE;
        free(job);
        ut_ctx_release(ctx);
        FreeLibrary(module);
        return;
    }
    CloseHandle(thread);
}

static void ut_remove_icon(HWND hwnd, struct updatetray_ctx *ctx)
{
    KillTimer(hwnd, IDT_UPDATETRAY_RETRY);
    if (ctx->icon_added)
    {
        Shell_NotifyIconW(NIM_DELETE, &ctx->nid);
        ctx->icon_added = FALSE;
    }
    if (ctx->nid.hIcon)
    {
        DestroyIcon(ctx->nid.hIcon);
        ctx->nid.hIcon = NULL;
    }
    ctx->current_icon = 0;
}

static void ut_apply_status(HWND hwnd, struct updatetray_ctx *ctx, const struct updatetray_result *res)
{
    int icon_id = 0;
    WCHAR tip[128] = L"";
    WCHAR balloon_title[64] = L"";
    WCHAR balloon_text[256] = L"";
    DWORD balloon_flags = NIIF_INFO;
    BOOL want_balloon = FALSE;
    BOOL show_balloon = FALSE;
    BOOL taken_back = FALSE;
    BOOL ok;
    const WEX_UPDATE_STATUS *st;

    if (!res || res->err != ERROR_SUCCESS)
    {
        ut_remove_icon(hwnd, ctx);
        return;
    }
    st = &res->status;

    if (st->restart_required || !strcmp(st->state, "waiting_restart"))
    {
        icon_id = IDI_UPDATE_READY;
        if (!strcmp(st->install_mode, "off"))
        {
            lstrcpynW(tip, L"Updates are ready to install at shut down", ARRAY_SIZE(tip));
            lstrcpynW(balloon_title, L"Shut down to install updates", ARRAY_SIZE(balloon_title));
            lstrcpynW(balloon_text, L"Updates will be installed the next time you shut down. Click here for details.", ARRAY_SIZE(balloon_text));
        }
        else
        {
            lstrcpynW(tip, L"Updates are ready to install at restart", ARRAY_SIZE(tip));
            lstrcpynW(balloon_title, L"Restart to install updates", ARRAY_SIZE(balloon_title));
            lstrcpynW(balloon_text, L"Updates will be installed the next time you restart. Click here for details.", ARRAY_SIZE(balloon_text));
        }
        want_balloon = TRUE;
    }
    else if (st->ready_to_install || !strcmp(st->state, "ready"))
    {
        icon_id = IDI_UPDATE_READY;
        lstrcpynW(tip, L"Updates are ready to install", ARRAY_SIZE(tip));
        lstrcpynW(balloon_title, L"Updates are ready to install", ARRAY_SIZE(balloon_title));
        lstrcpynW(balloon_text, L"Click here to review and schedule installation.", ARRAY_SIZE(balloon_text));
        want_balloon = TRUE;
    }
    else if (!strcmp(st->state, "error") && !strcmp(st->error_code, "taken_back"))
    {
        icon_id = IDI_UPDATE_WARN;
        lstrcpynW(tip, L"The last update was removed", ARRAY_SIZE(tip));
        lstrcpynW(balloon_title, L"The last update was removed", ARRAY_SIZE(balloon_title));
        lstrcpynW(balloon_text, WEX_UPDATE_TAKEN_BACK_TEXT, ARRAY_SIZE(balloon_text));
        balloon_flags = NIIF_WARNING;
        taken_back = taken_back_is_news(st->error_detail);
    }
    else if (!strcmp(st->state, "downloading"))
    {
        icon_id = IDI_UPDATE_READY;
        swprintf(tip, ARRAY_SIZE(tip), L"Downloading updates (%lu%%)", (unsigned long)st->progress_percent);
    }
    else if (st->has_updates && st->update_count > 0)
    {
        icon_id = IDI_UPDATE_READY;
        swprintf(tip, ARRAY_SIZE(tip), L"%lu update%s available",
                 (unsigned long)st->update_count, st->update_count == 1 ? L" is" : L"s are");
        lstrcpynW(balloon_title, L"New updates are available", ARRAY_SIZE(balloon_title));
        lstrcpynW(balloon_text, tip, ARRAY_SIZE(balloon_text));
        want_balloon = TRUE;
    }
    else if (st->index_stale)
    {
        icon_id = IDI_UPDATE_WARN;
        lstrcpynW(tip, L"No new update information for 14 days", ARRAY_SIZE(tip));
        lstrcpynW(balloon_title, L"Update check overdue", ARRAY_SIZE(balloon_title));
        lstrcpynW(balloon_text, WEX_UPDATE_STALE_TEXT, ARRAY_SIZE(balloon_text));
        balloon_flags = NIIF_WARNING;
        want_balloon = TRUE;
    }
    else if (!strcmp(st->state, "error"))
    {
        icon_id = IDI_UPDATE_WARN;
        lstrcpynW(tip, L"Could not check for updates", ARRAY_SIZE(tip));
    }
    else if (st->mode == WEX_UPDATE_MODE_OFF)
    {
        icon_id = IDI_UPDATE_OFF;
        lstrcpynW(tip, L"Automatic Updates are turned off", ARRAY_SIZE(tip));
    }

    if (!icon_id)
    {
        ut_remove_icon(hwnd, ctx);
        return;
    }

    if (icon_id != ctx->current_icon)
    {
        if (ctx->nid.hIcon) DestroyIcon(ctx->nid.hIcon);
        ctx->nid.hIcon = LoadImageW(stobject_module(), MAKEINTRESOURCEW(icon_id), IMAGE_ICON,
                                    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
        ctx->current_icon = icon_id;
    }
    ctx->nid.cbSize = sizeof(NOTIFYICONDATAW);
    ctx->nid.hWnd = hwnd;
    ctx->nid.uID = UPDATETRAY_ICON_ID;
    ctx->nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    ctx->nid.uCallbackMessage = WM_UPDATETRAY_NOTIFY;
    lstrcpynW(ctx->nid.szTip, tip, ARRAY_SIZE(ctx->nid.szTip));

    show_balloon = taken_back || (want_balloon && balloon_allowed_today());
    if (show_balloon)
    {
        ctx->nid.uFlags |= NIF_INFO;
        lstrcpynW(ctx->nid.szInfoTitle, balloon_title, ARRAY_SIZE(ctx->nid.szInfoTitle));
        lstrcpynW(ctx->nid.szInfo, balloon_text, ARRAY_SIZE(ctx->nid.szInfo));
        ctx->nid.dwInfoFlags = balloon_flags;
        ctx->nid.uTimeout = 10000;
    }
    else
    {
        ctx->nid.szInfoTitle[0] = 0;
        ctx->nid.szInfo[0] = 0;
    }

    if (!ctx->icon_added)
    {
        ok = Shell_NotifyIconW(NIM_ADD, &ctx->nid);
        if (ok)
        {
            ctx->icon_added = TRUE;
            KillTimer(hwnd, IDT_UPDATETRAY_RETRY);
            if (taken_back) mark_taken_back_said(st->error_detail);
            else if (show_balloon) mark_balloon_shown_today();
        }
        else
        {
            SetTimer(hwnd, IDT_UPDATETRAY_RETRY, 2000, NULL);
        }
    }
    else
    {
        ok = Shell_NotifyIconW(NIM_MODIFY, &ctx->nid);
        if (ok)
        {
            KillTimer(hwnd, IDT_UPDATETRAY_RETRY);
            if (taken_back) mark_taken_back_said(st->error_detail);
            else if (show_balloon) mark_balloon_shown_today();
        }
        else
        {
            ctx->icon_added = FALSE;
            SetTimer(hwnd, IDT_UPDATETRAY_RETRY, 2000, NULL);
        }
    }
}

static void ut_show_menu(HWND hwnd, POINT pt)
{
    HMENU menu = CreatePopupMenu();
    UINT cmd;

    if (!menu) return;
    AppendMenuW(menu, MF_STRING, IDM_UPD_OPEN, L"&Open Windows Update");
    AppendMenuW(menu, MF_STRING, IDM_UPD_SETTINGS, L"&Automatic Updates Settings...");
    SetMenuDefaultItem(menu, IDM_UPD_OPEN, FALSE);
    SetForegroundWindow(hwnd);
    cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                         pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(menu);
    if (cmd == IDM_UPD_OPEN)
        ShellExecuteW(NULL, L"open", L"wupdmgr.exe", NULL, NULL, SW_SHOWNORMAL);
    else if (cmd == IDM_UPD_SETTINGS)
        ShellExecuteW(NULL, L"open", L"control.exe", L"wuaucpl.cpl", NULL, SW_SHOWNORMAL);
}

static LRESULT CALLBACK UpdateTrayWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (g_ctx && g_ctx->taskbar_created && msg == g_ctx->taskbar_created)
    {
        g_ctx->icon_added = FALSE;
        if (g_ctx->have_last)
            ut_apply_status(hwnd, g_ctx, &g_ctx->last_result);
        else
            ut_start_refresh(g_ctx);
        return 0;
    }

    switch (msg)
    {
    case WM_CREATE:
        g_ctx = calloc(1, sizeof(*g_ctx));
        if (!g_ctx) return -1;
        g_ctx->refs = 1;
        InitializeSRWLock(&g_ctx->lock);
        g_ctx->hwnd = hwnd;
        g_ctx->taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
        g_ctx->subscribed = (WexHostSubscribe(hwnd, WM_UPDATETRAY_CHANGED, WEX_HOST_CHANGE_UPDATE) == ERROR_SUCCESS);
        ut_start_refresh(g_ctx);
        return 0;

    case WM_UPDATETRAY_CHANGED:
        if (g_ctx) ut_start_refresh(g_ctx);
        return 0;

    case WM_TIMER:
        if (wparam == IDT_UPDATETRAY_RETRY && g_ctx && g_ctx->have_last)
            ut_apply_status(hwnd, g_ctx, &g_ctx->last_result);
        return 0;

    case WM_UPDATETRAY_STATUS:
    {
        struct updatetray_result *res = NULL;
        if (g_ctx)
        {
            AcquireSRWLockExclusive(&g_ctx->lock);
            res = g_ctx->pending;
            g_ctx->pending = NULL;
            ReleaseSRWLockExclusive(&g_ctx->lock);
            g_ctx->refreshing = FALSE;
            if (res)
            {
                g_ctx->last_result = *res;
                g_ctx->have_last = TRUE;
                ut_apply_status(hwnd, g_ctx, res);
            }
            if (g_ctx->refresh_again) ut_start_refresh(g_ctx);
        }
        free(res);
        return 0;
    }

    case WM_UPDATETRAY_NOTIFY:
        switch (LOWORD(lparam))
        {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case NIN_BALLOONUSERCLICK:
            ShellExecuteW(NULL, L"open", L"wupdmgr.exe", NULL, NULL, SW_SHOWNORMAL);
            break;
        case WM_RBUTTONUP:
        {
            POINT pt;
            GetCursorPos(&pt);
            ut_show_menu(hwnd, pt);
            break;
        }
        }
        return 0;

    case WM_DESTROY:
        if (g_ctx)
        {
            if (g_ctx->subscribed)
            {
                WexHostUnsubscribe(hwnd);
                g_ctx->subscribed = FALSE;
            }
            ut_remove_icon(hwnd, g_ctx);
            AcquireSRWLockExclusive(&g_ctx->lock);
            g_ctx->hwnd = NULL;
            if (g_ctx->pending) { free(g_ctx->pending); g_ctx->pending = NULL; }
            ReleaseSRWLockExclusive(&g_ctx->lock);
            ut_ctx_release(g_ctx);
            g_ctx = NULL;
        }
        g_hwnd_updatetray = NULL;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

BOOL updatetray_init(HWND hwnd_tray)
{
    WNDCLASSEXW wc = {0};
    HINSTANCE inst = stobject_module();

    if (g_hwnd_updatetray) return TRUE;
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = UpdateTrayWndProc;
    wc.hInstance = inst;
    wc.lpszClassName = UPDATETRAY_CLASS_NAME;
    RegisterClassExW(&wc);

    g_hwnd_updatetray = CreateWindowExW(0, UPDATETRAY_CLASS_NAME, L"Update Tray Window",
                                        WS_OVERLAPPED, 0, 0, 0, 0,
                                        NULL, NULL, inst, NULL);
    TRACE("UpdateTray initialized with hwnd %p\n", g_hwnd_updatetray);
    return (g_hwnd_updatetray != NULL);
}

void updatetray_shutdown(void)
{
    if (g_hwnd_updatetray)
    {
        DestroyWindow(g_hwnd_updatetray);
        g_hwnd_updatetray = NULL;
    }
}

void updatetray_update(void)
{
    if (g_ctx) ut_start_refresh(g_ctx);
}
