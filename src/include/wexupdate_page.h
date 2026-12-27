/*
 * WineExplorer Desktop Environment - Shared Automatic Updates Property Page
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#ifndef __WINE_WEXUPDATE_PAGE_H
#define __WINE_WEXUPDATE_PAGE_H

#define IDC_AU_HEADER_ICON    2801
#define IDC_AU_INTRO          2802
#define IDC_AU_RADIO_AUTO     2803
#define IDC_AU_AUTO_DESC      2804
#define IDC_AU_DAY_COMBO      2805
#define IDC_AU_AT_LABEL       2806
#define IDC_AU_HOUR_COMBO     2807
#define IDC_AU_RADIO_DOWNLOAD 2808
#define IDC_AU_RADIO_NOTIFY   2809
#define IDC_AU_RADIO_OFF      2810
#define IDC_AU_OFF_WARN       2811
#define IDC_AU_SHIELD_ICON    2812
#define IDC_AU_STATUS_TEXT    2813
#define IDC_AU_STALE_TEXT     2814
#define IDC_AU_OPEN_BTN       2815
#define IDC_AU_GROUP_SCHEDULE 2816

#if defined(WEXUPDATE_PAGE_IMPL) && !defined(RC_INVOKED)

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <wexhost.h>
#include <wexupdate_text.h>

#define WM_AU_STATUS  (WM_APP + 310)
#define WM_AU_CHANGED (WM_APP + 311)

struct wex_au_result
{
    LONG generation;
    DWORD err;
    WEX_UPDATE_STATUS status;
};

struct wex_au_ctx
{
    LONG refs;
    SRWLOCK lock;
    HWND hwnd;
    HINSTANCE inst;
    UINT icon_main;
    UINT icon_ok;
    UINT icon_warn;
    UINT icon_off;
    HICON hicon_main;
    HICON hicon_ok;
    HICON hicon_warn;
    HICON hicon_off;
    HICON hicon_shield;   /* shared system IDI_SHIELD; do not destroy */
    BOOL have_status;
    BOOL subscribed;
    BOOL dirty;
    BOOL refreshing;
    BOOL refresh_again;
    LONG generation;
    struct wex_au_result *pending;
    WEX_UPDATE_STATUS status;
    DWORD last_err;
};

struct wex_au_job
{
    struct wex_au_ctx *ctx;
    HMODULE module;
    LONG generation;
};

static inline void wex_au_ctx_release(struct wex_au_ctx *ctx)
{
    if (InterlockedDecrement(&ctx->refs) == 0)
    {
        if (ctx->pending) free(ctx->pending);
        if (ctx->hicon_main) DestroyIcon(ctx->hicon_main);
        if (ctx->hicon_ok) DestroyIcon(ctx->hicon_ok);
        if (ctx->hicon_warn) DestroyIcon(ctx->hicon_warn);
        if (ctx->hicon_off) DestroyIcon(ctx->hicon_off);
        free(ctx);
    }
}

static inline DWORD WINAPI wex_au_fetch_thread(void *arg)
{
    struct wex_au_job *job = arg;
    struct wex_au_ctx *ctx = job->ctx;
    HMODULE module = job->module;
    struct wex_au_result *res = calloc(1, sizeof(*res));
    struct wex_au_result *old = NULL;
    HWND target = NULL;

    if (res)
    {
        res->generation = job->generation;
        res->err = WexUpdateStatus(&res->status);
    }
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
        PostMessageW(target, WM_AU_STATUS, 0, 0);
    free(job);
    wex_au_ctx_release(ctx);
    if (module)
        FreeLibraryAndExitThread(module, 0);
    return 0;
}

static inline void wex_au_start_refresh(struct wex_au_ctx *ctx)
{
    struct wex_au_job *job;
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
                            (LPCWSTR)wex_au_fetch_thread, &module))
    {
        free(job);
        return;
    }
    job->ctx = ctx;
    job->module = module;
    job->generation = InterlockedIncrement(&ctx->generation);
    InterlockedIncrement(&ctx->refs);
    ctx->refreshing = TRUE;
    ctx->refresh_again = FALSE;
    thread = CreateThread(NULL, 0, wex_au_fetch_thread, job, 0, NULL);
    if (!thread)
    {
        ctx->refreshing = FALSE;
        free(job);
        wex_au_ctx_release(ctx);
        FreeLibrary(module);
        return;
    }
    CloseHandle(thread);
}

static inline DWORD wex_au_selected_mode(HWND hwnd)
{
    if (IsDlgButtonChecked(hwnd, IDC_AU_RADIO_AUTO) == BST_CHECKED) return WEX_UPDATE_MODE_AUTO;
    if (IsDlgButtonChecked(hwnd, IDC_AU_RADIO_DOWNLOAD) == BST_CHECKED) return WEX_UPDATE_MODE_DOWNLOAD;
    if (IsDlgButtonChecked(hwnd, IDC_AU_RADIO_NOTIFY) == BST_CHECKED) return WEX_UPDATE_MODE_NOTIFY;
    return WEX_UPDATE_MODE_OFF;
}

static inline void wex_au_apply_enable(HWND hwnd, const struct wex_au_ctx *ctx)
{
    BOOL service_ok = ctx->have_status && ctx->last_err == ERROR_SUCCESS;
    BOOL can_edit = service_ok && ctx->status.can_configure;
    BOOL is_auto = (wex_au_selected_mode(hwnd) == WEX_UPDATE_MODE_AUTO);
    BOOL show_shield = service_ok && !ctx->status.can_configure;

    EnableWindow(GetDlgItem(hwnd, IDC_AU_RADIO_AUTO), can_edit);
    EnableWindow(GetDlgItem(hwnd, IDC_AU_AUTO_DESC), can_edit);
    EnableWindow(GetDlgItem(hwnd, IDC_AU_DAY_COMBO), can_edit && is_auto);
    EnableWindow(GetDlgItem(hwnd, IDC_AU_AT_LABEL), can_edit && is_auto);
    EnableWindow(GetDlgItem(hwnd, IDC_AU_HOUR_COMBO), can_edit && is_auto);
    EnableWindow(GetDlgItem(hwnd, IDC_AU_RADIO_DOWNLOAD), can_edit);
    EnableWindow(GetDlgItem(hwnd, IDC_AU_RADIO_NOTIFY), can_edit);
    EnableWindow(GetDlgItem(hwnd, IDC_AU_RADIO_OFF), can_edit);
    EnableWindow(GetDlgItem(hwnd, IDC_AU_OFF_WARN), can_edit);
    EnableWindow(GetDlgItem(hwnd, IDC_AU_OPEN_BTN), service_ok);
    ShowWindow(GetDlgItem(hwnd, IDC_AU_SHIELD_ICON), show_shield ? SW_SHOW : SW_HIDE);
}

static inline void wex_au_update_header_icon(HWND hwnd, const struct wex_au_ctx *ctx)
{
    BOOL service_ok = ctx->have_status && ctx->last_err == ERROR_SUCCESS;
    HICON hicon = ctx->hicon_main;

    if (service_ok)
    {
        if (ctx->status.index_stale || ctx->status.error_code[0])
            hicon = ctx->hicon_warn;
        else if (ctx->status.mode == WEX_UPDATE_MODE_AUTO)
            hicon = ctx->hicon_ok;
        else if (ctx->status.mode == WEX_UPDATE_MODE_OFF)
            hicon = ctx->hicon_off;
        else
            hicon = ctx->hicon_main;
    }
    if (hicon)
        SendDlgItemMessageW(hwnd, IDC_AU_HEADER_ICON, STM_SETICON, (WPARAM)hicon, 0);
}

static inline void wex_au_populate_ui(HWND hwnd, const struct wex_au_ctx *ctx, BOOL keep_choices)
{
    WCHAR text[512], timebuf[64], errbuf[384];
    int radio = IDC_AU_RADIO_OFF;
    int day, hour;

    if (!ctx->have_status || ctx->last_err != ERROR_SUCCESS)
    {
        if (!keep_choices)
        {
            CheckRadioButton(hwnd, IDC_AU_RADIO_AUTO, IDC_AU_RADIO_OFF, IDC_AU_RADIO_OFF);
            SendDlgItemMessageW(hwnd, IDC_AU_DAY_COMBO, CB_SETCURSEL, 0, 0);
            SendDlgItemMessageW(hwnd, IDC_AU_HOUR_COMBO, CB_SETCURSEL, 3, 0);
        }
        SetDlgItemTextW(hwnd, IDC_AU_STATUS_TEXT,
                        ctx->last_err ? wex_update_win32_error_sentence(ctx->last_err)
                                      : L"Checking update service...");
        SetDlgItemTextW(hwnd, IDC_AU_STALE_TEXT, L"");
        ShowWindow(GetDlgItem(hwnd, IDC_AU_STALE_TEXT), SW_HIDE);
        wex_au_update_header_icon(hwnd, ctx);
        wex_au_apply_enable(hwnd, ctx);
        return;
    }

    if (!keep_choices)
    {
        switch (ctx->status.mode)
        {
        case WEX_UPDATE_MODE_AUTO:     radio = IDC_AU_RADIO_AUTO; break;
        case WEX_UPDATE_MODE_DOWNLOAD: radio = IDC_AU_RADIO_DOWNLOAD; break;
        case WEX_UPDATE_MODE_NOTIFY:   radio = IDC_AU_RADIO_NOTIFY; break;
        default:                       radio = IDC_AU_RADIO_OFF; break;
        }
        CheckRadioButton(hwnd, IDC_AU_RADIO_AUTO, IDC_AU_RADIO_OFF, radio);

        day = (ctx->status.day <= 7) ? (int)ctx->status.day : 0;
        hour = (ctx->status.hour <= 23) ? (int)ctx->status.hour : 3;
        SendDlgItemMessageW(hwnd, IDC_AU_DAY_COMBO, CB_SETCURSEL, day, 0);
        SendDlgItemMessageW(hwnd, IDC_AU_HOUR_COMBO, CB_SETCURSEL, hour, 0);
    }

    if (!ctx->status.can_configure)
    {
        SetDlgItemTextW(hwnd, IDC_AU_STATUS_TEXT, WEX_UPDATE_ADMIN_REQUIRED_TEXT);
    }
    else if (ctx->status.error_code[0])
    {
        wex_update_error_sentence(ctx->status.error_code, ctx->status.error_detail,
                                  errbuf, ARRAY_SIZE(errbuf));
        SetDlgItemTextW(hwnd, IDC_AU_STATUS_TEXT, errbuf);
    }
    else
    {
        wex_update_format_time(ctx->status.last_check, timebuf, ARRAY_SIZE(timebuf));
        swprintf(text, ARRAY_SIZE(text), L"Last checked for updates: %ls", timebuf);
        SetDlgItemTextW(hwnd, IDC_AU_STATUS_TEXT, text);
    }

    if (ctx->status.index_stale)
    {
        SetDlgItemTextW(hwnd, IDC_AU_STALE_TEXT, WEX_UPDATE_STALE_TEXT);
        ShowWindow(GetDlgItem(hwnd, IDC_AU_STALE_TEXT), SW_SHOW);
    }
    else
    {
        SetDlgItemTextW(hwnd, IDC_AU_STALE_TEXT, L"");
        ShowWindow(GetDlgItem(hwnd, IDC_AU_STALE_TEXT), SW_HIDE);
    }

    wex_au_update_header_icon(hwnd, ctx);
    wex_au_apply_enable(hwnd, ctx);
}

static inline INT_PTR wex_au_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                       HINSTANCE inst, UINT icon_main, UINT icon_ok, UINT icon_warn, UINT icon_off)
{
    struct wex_au_ctx *ctx = (struct wex_au_ctx *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        DWORD i;
        int sm_cx = GetSystemMetrics(SM_CXSMICON);
        int sm_cy = GetSystemMetrics(SM_CYSMICON);
        int lg_cx = GetSystemMetrics(SM_CXICON);
        int lg_cy = GetSystemMetrics(SM_CYICON);

        ctx = calloc(1, sizeof(*ctx));
        if (!ctx) return FALSE;
        ctx->refs = 1;
        InitializeSRWLock(&ctx->lock);
        ctx->hwnd = hwnd;
        ctx->inst = inst;
        ctx->icon_main = icon_main;
        ctx->icon_ok = icon_ok;
        ctx->icon_warn = icon_warn;
        ctx->icon_off = icon_off;
        ctx->hicon_main = LoadImageW(inst, MAKEINTRESOURCEW(icon_main), IMAGE_ICON, lg_cx, lg_cy, 0);
        ctx->hicon_ok = LoadImageW(inst, MAKEINTRESOURCEW(icon_ok), IMAGE_ICON, lg_cx, lg_cy, 0);
        ctx->hicon_warn = LoadImageW(inst, MAKEINTRESOURCEW(icon_warn), IMAGE_ICON, lg_cx, lg_cy, 0);
        ctx->hicon_off = LoadImageW(inst, MAKEINTRESOURCEW(icon_off), IMAGE_ICON, lg_cx, lg_cy, 0);
        /* Wine's built-in open LGPL elevation shield (wine/dlls/user32/resources/oic_shield.ico) */
        ctx->hicon_shield = LoadImageW(NULL, MAKEINTRESOURCEW(32518) /* IDI_SHIELD */, IMAGE_ICON, sm_cx, sm_cy, LR_SHARED);
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)ctx);

        if (ctx->hicon_main)
            SendDlgItemMessageW(hwnd, IDC_AU_HEADER_ICON, STM_SETICON, (WPARAM)ctx->hicon_main, 0);
        if (ctx->hicon_shield)
            SendDlgItemMessageW(hwnd, IDC_AU_SHIELD_ICON, STM_SETICON, (WPARAM)ctx->hicon_shield, 0);
        ShowWindow(GetDlgItem(hwnd, IDC_AU_SHIELD_ICON), SW_HIDE);

        for (i = 0; i < 8; i++)
            SendDlgItemMessageW(hwnd, IDC_AU_DAY_COMBO, CB_ADDSTRING, 0, (LPARAM)wex_update_day_name(i));
        for (i = 0; i < 24; i++)
        {
            WCHAR hbuf[16];
            wex_update_format_hour(i, hbuf, ARRAY_SIZE(hbuf));
            SendDlgItemMessageW(hwnd, IDC_AU_HOUR_COMBO, CB_ADDSTRING, 0, (LPARAM)hbuf);
        }
        wex_au_populate_ui(hwnd, ctx, FALSE);
        ctx->subscribed = (WexHostSubscribe(hwnd, WM_AU_CHANGED, WEX_HOST_CHANGE_UPDATE) == ERROR_SUCCESS);
        wex_au_start_refresh(ctx);
        return TRUE;
    }

    case WM_AU_CHANGED:
        if (ctx) wex_au_start_refresh(ctx);
        return TRUE;

    case WM_AU_STATUS:
    {
        struct wex_au_result *res = NULL;
        if (ctx)
        {
            AcquireSRWLockExclusive(&ctx->lock);
            res = ctx->pending;
            ctx->pending = NULL;
            ReleaseSRWLockExclusive(&ctx->lock);
            ctx->refreshing = FALSE;
            if (res && res->generation == ctx->generation)
            {
                ctx->last_err = res->err;
                ctx->have_status = (res->err == ERROR_SUCCESS);
                if (ctx->have_status)
                    ctx->status = res->status;
                else
                    memset(&ctx->status, 0, sizeof(ctx->status));
                /* Never overwrite user choices or clear dirty while an edit is pending */
                if (!ctx->dirty)
                    SendMessageW(GetParent(hwnd), PSM_UNCHANGED, (WPARAM)hwnd, 0);
                wex_au_populate_ui(hwnd, ctx, ctx->dirty);
            }
            if (ctx->refresh_again) wex_au_start_refresh(ctx);
        }
        free(res);
        return TRUE;
    }

    case WM_COMMAND:
        if (!ctx) return FALSE;
        switch (LOWORD(wparam))
        {
        case IDC_AU_RADIO_AUTO:
        case IDC_AU_RADIO_DOWNLOAD:
        case IDC_AU_RADIO_NOTIFY:
        case IDC_AU_RADIO_OFF:
            if (HIWORD(wparam) == BN_CLICKED && (!ctx->have_status || ctx->status.can_configure))
            {
                CheckRadioButton(hwnd, IDC_AU_RADIO_AUTO, IDC_AU_RADIO_OFF, LOWORD(wparam));
                ctx->dirty = TRUE;
                wex_au_apply_enable(hwnd, ctx);
                SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            }
            return TRUE;

        case IDC_AU_DAY_COMBO:
        case IDC_AU_HOUR_COMBO:
            if (HIWORD(wparam) == CBN_SELCHANGE && (!ctx->have_status || ctx->status.can_configure))
            {
                ctx->dirty = TRUE;
                SendMessageW(GetParent(hwnd), PSM_CHANGED, (WPARAM)hwnd, 0);
            }
            return TRUE;

        case IDC_AU_OPEN_BTN:
            if (HIWORD(wparam) == BN_CLICKED && ctx->have_status)
                ShellExecuteW(hwnd, L"open", L"wupdmgr.exe", NULL, NULL, SW_SHOWNORMAL);
            return TRUE;
        }
        break;

    case WM_NOTIFY:
    {
        NMHDR *nm = (NMHDR *)lparam;
        if (!ctx || !nm) break;
        if (nm->code == PSN_APPLY)
        {
            DWORD mode, day, hour, err;
            char detail[512] = "";

            if (!ctx->have_status || !ctx->status.can_configure || !ctx->dirty)
            {
                SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            mode = wex_au_selected_mode(hwnd);
            day = (DWORD)SendDlgItemMessageW(hwnd, IDC_AU_DAY_COMBO, CB_GETCURSEL, 0, 0);
            hour = (DWORD)SendDlgItemMessageW(hwnd, IDC_AU_HOUR_COMBO, CB_GETCURSEL, 0, 0);
            if (day > 7) day = 0;
            if (hour > 23) hour = 3;

            err = WexUpdateSetSettings(GetParent(hwnd), mode, day, hour, detail, sizeof(detail));
            if (err == ERROR_CANCELLED)
            {
                SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_INVALID);
                return TRUE;
            }
            if (err != ERROR_SUCCESS)
            {
                WCHAR msgbuf[768], wdetail[384] = L"";
                if (detail[0]) wex_update_utf8_to_wide(detail, wdetail, ARRAY_SIZE(wdetail));
                if (wdetail[0])
                    swprintf(msgbuf, ARRAY_SIZE(msgbuf), L"%s\n\n%s",
                             wex_update_win32_error_sentence(err), wdetail);
                else
                    lstrcpynW(msgbuf, wex_update_win32_error_sentence(err), ARRAY_SIZE(msgbuf));
                MessageBoxW(hwnd, msgbuf, L"Automatic Updates", MB_OK | MB_ICONERROR);
                SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_INVALID);
                return TRUE;
            }
            ctx->status.mode = mode;
            ctx->status.day = day;
            ctx->status.hour = hour;
            ctx->dirty = FALSE;
            SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, PSNRET_NOERROR);
            return TRUE;
        }
        break;
    }

    case WM_DESTROY:
        if (ctx)
        {
            if (ctx->subscribed)
            {
                WexHostUnsubscribe(hwnd);
                ctx->subscribed = FALSE;
            }
            AcquireSRWLockExclusive(&ctx->lock);
            ctx->hwnd = NULL;
            if (ctx->pending) { free(ctx->pending); ctx->pending = NULL; }
            ReleaseSRWLockExclusive(&ctx->lock);
            SetWindowLongPtrW(hwnd, DWLP_USER, 0);
            wex_au_ctx_release(ctx);
        }
        return TRUE;
    }
    return FALSE;
}

#endif /* WEXUPDATE_PAGE_IMPL && !RC_INVOKED */

#endif /* __WINE_WEXUPDATE_PAGE_H */
