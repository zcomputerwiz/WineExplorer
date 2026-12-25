/*
 * WineExplorer Desktop Environment - Windows Update Window (wupdmgr.exe)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <shellapi.h>
#include <wexhost.h>
#include <wexupdate_text.h>

#include "resource.h"

#define WM_WU_STATUS   (WM_APP + 320)
#define WM_WU_ACTION   (WM_APP + 321)
#define WM_WU_CHANGED  (WM_APP + 322)

enum wu_op
{
    WU_OP_STATUS = 0,
    WU_OP_CHECK,
    WU_OP_DOWNLOAD,
    WU_OP_INSTALL_RESTART,
    WU_OP_INSTALL_OFF,
    WU_OP_CANCEL
};

struct wu_ctx
{
    LONG refs;
    SRWLOCK lock;
    HWND hwnd;
    HINSTANCE inst;
    HFONT bold_font;
    HICON hicon_main;
    HICON hicon_shield;
    BOOL subscribed;
    BOOL have_status;
    BOOL refreshing;
    BOOL refresh_again;
    BOOL busy_action;
    LONG generation;
    int tab;
    DWORD last_err;
    WEX_UPDATE_STATUS status;
};

struct wu_job
{
    struct wu_ctx *ctx;
    enum wu_op op;
    LONG generation;
};

struct wu_result
{
    enum wu_op op;
    LONG generation;
    DWORD err;
    WEX_UPDATE_STATUS status;
};

static BOOL g_start_history = FALSE;

static void wu_ctx_release(struct wu_ctx *ctx)
{
    if (InterlockedDecrement(&ctx->refs) == 0)
    {
        if (ctx->bold_font) DeleteObject(ctx->bold_font);
        if (ctx->hicon_main) DestroyIcon(ctx->hicon_main);
        if (ctx->hicon_shield) DestroyIcon(ctx->hicon_shield);
        free(ctx);
    }
}

static DWORD WINAPI wu_worker(void *arg)
{
    struct wu_job *job = arg;
    struct wu_ctx *ctx = job->ctx;
    struct wu_result *res = calloc(1, sizeof(*res));
    HWND target = NULL;

    if (res)
    {
        res->op = job->op;
        res->generation = job->generation;
        switch (job->op)
        {
        case WU_OP_STATUS:
            res->err = WexUpdateStatus(&res->status);
            break;
        case WU_OP_CHECK:
            res->err = WexUpdateCheck();
            break;
        case WU_OP_DOWNLOAD:
            res->err = WexUpdateDownload();
            break;
        case WU_OP_INSTALL_RESTART:
            res->err = WexUpdateInstallAtRestart(WEX_UPDATE_INSTALL_RESTART);
            break;
        case WU_OP_INSTALL_OFF:
            res->err = WexUpdateInstallAtRestart(WEX_UPDATE_INSTALL_OFF);
            break;
        case WU_OP_CANCEL:
            res->err = WexUpdateCancel();
            break;
        }
    }

    AcquireSRWLockShared(&ctx->lock);
    target = ctx->hwnd;
    ReleaseSRWLockShared(&ctx->lock);

    if (target && res)
    {
        UINT msg = (job->op == WU_OP_STATUS) ? WM_WU_STATUS : WM_WU_ACTION;
        if (!PostMessageW(target, msg, 0, (LPARAM)res))
            free(res);
    }
    else
    {
        free(res);
    }
    free(job);
    wu_ctx_release(ctx);
    return 0;
}

static void wu_start_op(struct wu_ctx *ctx, enum wu_op op)
{
    struct wu_job *job;
    HANDLE thread;

    if (op == WU_OP_STATUS)
    {
        if (ctx->refreshing)
        {
            ctx->refresh_again = TRUE;
            return;
        }
        ctx->refreshing = TRUE;
        ctx->refresh_again = FALSE;
    }
    else
    {
        if (ctx->busy_action) return;
        ctx->busy_action = TRUE;
    }

    job = calloc(1, sizeof(*job));
    if (!job)
    {
        if (op == WU_OP_STATUS) ctx->refreshing = FALSE;
        else ctx->busy_action = FALSE;
        return;
    }
    job->ctx = ctx;
    job->op = op;
    job->generation = (op == WU_OP_STATUS) ? InterlockedIncrement(&ctx->generation) : ctx->generation;
    InterlockedIncrement(&ctx->refs);

    thread = CreateThread(NULL, 0, wu_worker, job, 0, NULL);
    if (!thread)
    {
        if (op == WU_OP_STATUS) ctx->refreshing = FALSE;
        else ctx->busy_action = FALSE;
        free(job);
        wu_ctx_release(ctx);
        return;
    }
    CloseHandle(thread);
}

static void wu_switch_tab(HWND hwnd, int tab)
{
    BOOL show_updates = (tab == 0);
    ShowWindow(GetDlgItem(hwnd, IDC_WU_UPDATES_LIST), show_updates ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hwnd, IDC_WU_WHATSNEW_LBL), show_updates ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hwnd, IDC_WU_WHATSNEW), show_updates ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hwnd, IDC_WU_HISTORY_LIST), show_updates ? SW_HIDE : SW_SHOW);
}

static void wu_init_lists(HWND hwnd)
{
    HWND ulist = GetDlgItem(hwnd, IDC_WU_UPDATES_LIST);
    HWND hlist = GetDlgItem(hwnd, IDC_WU_HISTORY_LIST);
    LVCOLUMNW col = {0};
    TCITEMW tc = {0};
    int dpi = 96;
    HDC hdc = GetDC(hwnd);
    if (hdc) { dpi = GetDeviceCaps(hdc, LOGPIXELSX); ReleaseDC(hwnd, hdc); }

    SendMessageW(ulist, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    SendMessageW(hlist, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);

    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = (LPWSTR)L"Name";    col.cx = MulDiv(205, dpi, 96); SendMessageW(ulist, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Current"; col.cx = MulDiv(80, dpi, 96);  SendMessageW(ulist, LVM_INSERTCOLUMNW, 1, (LPARAM)&col);
    col.pszText = (LPWSTR)L"New";     col.cx = MulDiv(80, dpi, 96);  SendMessageW(ulist, LVM_INSERTCOLUMNW, 2, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Size";    col.cx = MulDiv(68, dpi, 96);  SendMessageW(ulist, LVM_INSERTCOLUMNW, 3, (LPARAM)&col);
    col.pszText = (LPWSTR)L"State";   col.cx = MulDiv(74, dpi, 96);  SendMessageW(ulist, LVM_INSERTCOLUMNW, 4, (LPARAM)&col);

    col.pszText = (LPWSTR)L"Date";    col.cx = MulDiv(118, dpi, 96); SendMessageW(hlist, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Name";    col.cx = MulDiv(178, dpi, 96); SendMessageW(hlist, LVM_INSERTCOLUMNW, 1, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Version"; col.cx = MulDiv(78, dpi, 96);  SendMessageW(hlist, LVM_INSERTCOLUMNW, 2, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Action";  col.cx = MulDiv(66, dpi, 96);  SendMessageW(hlist, LVM_INSERTCOLUMNW, 3, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Result";  col.cx = MulDiv(66, dpi, 96);  SendMessageW(hlist, LVM_INSERTCOLUMNW, 4, (LPARAM)&col);

    tc.mask = TCIF_TEXT;
    tc.pszText = (LPWSTR)L"Updates";
    SendMessageW(GetDlgItem(hwnd, IDC_WU_TABS), TCM_INSERTITEMW, 0, (LPARAM)&tc);
    tc.pszText = (LPWSTR)L"History";
    SendMessageW(GetDlgItem(hwnd, IDC_WU_TABS), TCM_INSERTITEMW, 1, (LPARAM)&tc);
}

static void wu_update_whatsnew(HWND hwnd, const struct wu_ctx *ctx)
{
    HWND ulist = GetDlgItem(hwnd, IDC_WU_UPDATES_LIST);
    int sel = (int)SendMessageW(ulist, LVM_GETNEXTITEM, -1, MAKELPARAM(LVNI_SELECTED, 0));
    WCHAR buf[384] = L"";

    if (ctx->have_status && sel >= 0 && (DWORD)sel < ctx->status.update_count)
    {
        wex_update_utf8_to_wide(ctx->status.updates[sel].summary, buf, ARRAY_SIZE(buf));
        if (!buf[0]) lstrcpyW(buf, L"No release notes were supplied for this update.");
    }
    SetDlgItemTextW(hwnd, IDC_WU_WHATSNEW, buf);
}

static void wu_populate(HWND hwnd, const struct wu_ctx *ctx)
{
    HWND ulist = GetDlgItem(hwnd, IDC_WU_UPDATES_LIST);
    HWND hlist = GetDlgItem(hwnd, IDC_WU_HISTORY_LIST);
    HWND prog = GetDlgItem(hwnd, IDC_WU_PROGRESS);
    WCHAR headline[160], subtitle[256], notice[640], timebuf[64], sz1[48], sz2[48], tmp[128];
    BOOL service_ok = ctx->have_status && ctx->last_err == ERROR_SUCCESS;
    BOOL is_checking = FALSE, is_downloading = FALSE, is_waiting = FALSE, is_ready = FALSE, has_due = FALSE;
    DWORD i;

    SendMessageW(ulist, LVM_DELETEALLITEMS, 0, 0);
    SendMessageW(hlist, LVM_DELETEALLITEMS, 0, 0);

    if (!service_ok)
    {
        lstrcpyW(headline, L"Windows Update");
        lstrcpyW(subtitle, ctx->last_err ? L"Update service unavailable" : L"Checking update service...");
        lstrcpynW(notice,
                  ctx->last_err ? wex_update_win32_error_sentence(ctx->last_err)
                                : L"Connecting to the update service...",
                  ARRAY_SIZE(notice));
        SetDlgItemTextW(hwnd, IDC_WU_HEADLINE, headline);
        SetDlgItemTextW(hwnd, IDC_WU_SUBTITLE, subtitle);
        SetDlgItemTextW(hwnd, IDC_WU_NOTICE, notice);
        SetDlgItemTextW(hwnd, IDC_WU_WHATSNEW, L"");
        SetDlgItemTextW(hwnd, IDC_WU_PROGRESS_TXT, L"");
        SendMessageW(prog, PBM_SETPOS, 0, 0);
        ShowWindow(GetDlgItem(hwnd, IDC_WU_ADMIN_ICON), SW_HIDE);

        EnableWindow(GetDlgItem(hwnd, IDC_WU_CHECK_BTN), FALSE);
        EnableWindow(GetDlgItem(hwnd, IDC_WU_DOWNLOAD_BTN), FALSE);
        EnableWindow(GetDlgItem(hwnd, IDC_WU_INSTALL_BTN), FALSE);
        EnableWindow(GetDlgItem(hwnd, IDC_WU_CANCEL_BTN), FALSE);
        EnableWindow(GetDlgItem(hwnd, IDC_WU_SETTINGS_BTN), FALSE);
        EnableWindow(GetDlgItem(hwnd, IDC_WU_TABS), FALSE);
        EnableWindow(ulist, FALSE);
        EnableWindow(hlist, FALSE);
        return;
    }

    EnableWindow(GetDlgItem(hwnd, IDC_WU_TABS), TRUE);
    EnableWindow(ulist, TRUE);
    EnableWindow(hlist, TRUE);

    is_checking = !strcmp(ctx->status.state, "checking");
    is_downloading = !strcmp(ctx->status.state, "downloading");
    is_waiting = ctx->status.restart_required || !strcmp(ctx->status.state, "waiting_restart");
    is_ready = ctx->status.ready_to_install || !strcmp(ctx->status.state, "ready");

    for (i = 0; i < ctx->status.update_count; i++)
    {
        const WEX_UPDATE_ITEM *it = &ctx->status.updates[i];
        LVITEMW lvi = {0};
        WCHAR wname[128], wcur[64], wnew[64], wsize[48], wstate[32];

        wex_update_utf8_to_wide(it->name, wname, ARRAY_SIZE(wname));
        wex_update_utf8_to_wide(it->current_version, wcur, ARRAY_SIZE(wcur));
        wex_update_utf8_to_wide(it->new_version, wnew, ARRAY_SIZE(wnew));
        wex_update_format_size(it->size_bytes, wsize, ARRAY_SIZE(wsize));
        if (!strcmp(it->state, "due")) { lstrcpyW(wstate, L"Available"); has_due = TRUE; }
        else if (!strcmp(it->state, "later")) lstrcpyW(wstate, L"Later");
        else if (!strcmp(it->state, "held-back")) lstrcpyW(wstate, L"Held back");
        else wex_update_utf8_to_wide(it->state, wstate, ARRAY_SIZE(wstate));

        lvi.mask = LVIF_TEXT;
        lvi.iItem = (int)i;
        lvi.pszText = wname;
        SendMessageW(ulist, LVM_INSERTITEMW, 0, (LPARAM)&lvi);
        lvi.iSubItem = 1; lvi.pszText = wcur;   SendMessageW(ulist, LVM_SETITEMTEXTW, (int)i, (LPARAM)&lvi);
        lvi.iSubItem = 2; lvi.pszText = wnew;   SendMessageW(ulist, LVM_SETITEMTEXTW, (int)i, (LPARAM)&lvi);
        lvi.iSubItem = 3; lvi.pszText = wsize;  SendMessageW(ulist, LVM_SETITEMTEXTW, (int)i, (LPARAM)&lvi);
        lvi.iSubItem = 4; lvi.pszText = wstate; SendMessageW(ulist, LVM_SETITEMTEXTW, (int)i, (LPARAM)&lvi);
    }
    if (ctx->status.update_count > 0)
    {
        LVITEMW sel = {0};
        sel.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        sel.state = LVIS_SELECTED | LVIS_FOCUSED;
        SendMessageW(ulist, LVM_SETITEMSTATE, 0, (LPARAM)&sel);
    }
    wu_update_whatsnew(hwnd, ctx);

    for (i = 0; i < ctx->status.history_count; i++)
    {
        const WEX_UPDATE_HISTORY_ITEM *hi = &ctx->status.history[i];
        LVITEMW lvi = {0};
        WCHAR wdate[64], wname[128], wver[64], wact[48], wres[48];

        wex_update_format_time(hi->timestamp, wdate, ARRAY_SIZE(wdate));
        wex_update_utf8_to_wide(hi->name, wname, ARRAY_SIZE(wname));
        wex_update_utf8_to_wide(hi->version, wver, ARRAY_SIZE(wver));
        wex_update_utf8_to_wide(hi->action, wact, ARRAY_SIZE(wact));
        wex_update_utf8_to_wide(hi->result, wres, ARRAY_SIZE(wres));

        lvi.mask = LVIF_TEXT;
        lvi.iItem = (int)i;
        lvi.pszText = wdate;
        SendMessageW(hlist, LVM_INSERTITEMW, 0, (LPARAM)&lvi);
        lvi.iSubItem = 1; lvi.pszText = wname; SendMessageW(hlist, LVM_SETITEMTEXTW, (int)i, (LPARAM)&lvi);
        lvi.iSubItem = 2; lvi.pszText = wver;  SendMessageW(hlist, LVM_SETITEMTEXTW, (int)i, (LPARAM)&lvi);
        lvi.iSubItem = 3; lvi.pszText = wact;  SendMessageW(hlist, LVM_SETITEMTEXTW, (int)i, (LPARAM)&lvi);
        lvi.iSubItem = 4; lvi.pszText = wres;  SendMessageW(hlist, LVM_SETITEMTEXTW, (int)i, (LPARAM)&lvi);
    }

    wex_update_format_time(ctx->status.last_check, timebuf, ARRAY_SIZE(timebuf));
    swprintf(subtitle, ARRAY_SIZE(subtitle), L"Last checked: %ls", timebuf);

    notice[0] = 0;
    if (is_waiting)
    {
        lstrcpyW(headline, L"Restart required to finish installing");
        lstrcpynW(notice,
                  !strcmp(ctx->status.install_mode, "off")
                      ? L"Updates are scheduled to install the next time you shut down your computer."
                      : L"Updates are scheduled to install the next time you restart your computer.",
                  ARRAY_SIZE(notice));
    }
    else if (is_downloading)
    {
        lstrcpyW(headline, L"Downloading updates...");
        lstrcpyW(notice, L"Updates are downloading in the background. You can keep using your computer.");
    }
    else if (is_checking)
    {
        lstrcpyW(headline, L"Checking for updates...");
        lstrcpyW(notice, L"Contacting the signed update repository.");
    }
    else if (is_ready)
    {
        lstrcpyW(headline, L"Updates are ready to install");
        lstrcpyW(notice, L"Choose Install to schedule updates for your next restart or shut down.");
    }
    else if (ctx->status.error_code[0])
    {
        lstrcpyW(headline, L"Could not complete update action");
        wex_update_error_sentence(ctx->status.error_code, ctx->status.error_detail, notice, ARRAY_SIZE(notice));
    }
    else if (ctx->status.has_updates && ctx->status.update_count > 0)
    {
        swprintf(headline, ARRAY_SIZE(headline), L"%lu update%s available",
                 (unsigned long)ctx->status.update_count,
                 ctx->status.update_count == 1 ? L" is" : L"s are");
        lstrcpyW(notice, L"Review the updates below and click Download to fetch them.");
    }
    else
    {
        lstrcpyW(headline, L"Your computer is up to date");
        lstrcpyW(notice, L"No new updates are available right now.");
    }

    if (ctx->status.index_stale)
    {
        if (notice[0]) lstrcatW(notice, L"\r\n");
        lstrcatW(notice, WEX_UPDATE_STALE_TEXT);
    }

    SetDlgItemTextW(hwnd, IDC_WU_HEADLINE, headline);
    SetDlgItemTextW(hwnd, IDC_WU_SUBTITLE, subtitle);
    SetDlgItemTextW(hwnd, IDC_WU_NOTICE, notice);

    ShowWindow(GetDlgItem(hwnd, IDC_WU_ADMIN_ICON), ctx->status.can_configure ? SW_HIDE : SW_SHOW);

    SendMessageW(prog, PBM_SETRANGE32, 0, 100);
    if (is_downloading)
    {
        SendMessageW(prog, PBM_SETPOS, ctx->status.progress_percent, 0);
        wex_update_format_size(ctx->status.downloaded_bytes, sz1, ARRAY_SIZE(sz1));
        wex_update_format_size(ctx->status.total_bytes, sz2, ARRAY_SIZE(sz2));
        wex_update_utf8_to_wide(ctx->status.current_item, tmp, ARRAY_SIZE(tmp));
        swprintf(notice, ARRAY_SIZE(notice), L"%ls%ls%lu%% (%ls of %ls)",
                 tmp, tmp[0] ? L" - " : L"",
                 (unsigned long)ctx->status.progress_percent, sz1, sz2);
        SetDlgItemTextW(hwnd, IDC_WU_PROGRESS_TXT, notice);
    }
    else if (is_ready || is_waiting)
    {
        SendMessageW(prog, PBM_SETPOS, 100, 0);
        SetDlgItemTextW(hwnd, IDC_WU_PROGRESS_TXT, L"Download complete and verified.");
    }
    else
    {
        SendMessageW(prog, PBM_SETPOS, 0, 0);
        SetDlgItemTextW(hwnd, IDC_WU_PROGRESS_TXT, L"");
    }

    EnableWindow(GetDlgItem(hwnd, IDC_WU_CHECK_BTN), !ctx->busy_action && !is_checking && !is_downloading);
    EnableWindow(GetDlgItem(hwnd, IDC_WU_DOWNLOAD_BTN),
                 !ctx->busy_action && !is_checking && !is_downloading && !is_ready && !is_waiting && has_due);
    EnableWindow(GetDlgItem(hwnd, IDC_WU_INSTALL_BTN),
                 !ctx->busy_action && !is_checking && !is_downloading && is_ready && !is_waiting);
    EnableWindow(GetDlgItem(hwnd, IDC_WU_CANCEL_BTN),
                 !ctx->busy_action && (ctx->status.can_cancel || is_checking || is_downloading || is_waiting));
    EnableWindow(GetDlgItem(hwnd, IDC_WU_SETTINGS_BTN), TRUE);
}

static INT_PTR CALLBACK install_choice_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDC_IC_RESTART_BTN:  EndDialog(hwnd, IDC_IC_RESTART_BTN); return TRUE;
        case IDC_IC_SHUTDOWN_BTN: EndDialog(hwnd, IDC_IC_SHUTDOWN_BTN); return TRUE;
        case IDC_IC_LATER_BTN:
        case IDCANCEL:            EndDialog(hwnd, IDC_IC_LATER_BTN); return TRUE;
        }
        break;
    }
    return FALSE;
}

static INT_PTR CALLBACK wupdmgr_dlg_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct wu_ctx *ctx = (struct wu_ctx *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HFONT base_font;
        LOGFONTW lf;
        int sm_cx = GetSystemMetrics(SM_CXSMICON);
        int sm_cy = GetSystemMetrics(SM_CYSMICON);
        int lg_cx = GetSystemMetrics(SM_CXICON);
        int lg_cy = GetSystemMetrics(SM_CYICON);

        ctx = calloc(1, sizeof(*ctx));
        if (!ctx) return FALSE;
        ctx->refs = 1;
        InitializeSRWLock(&ctx->lock);
        ctx->hwnd = hwnd;
        ctx->inst = GetModuleHandleW(NULL);
        ctx->hicon_main = LoadImageW(ctx->inst, MAKEINTRESOURCEW(ICO_MAIN), IMAGE_ICON, lg_cx, lg_cy, 0);
        ctx->hicon_shield = LoadImageW(ctx->inst, MAKEINTRESOURCEW(ICO_SHIELD), IMAGE_ICON, sm_cx, sm_cy, 0);
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)ctx);

        if (ctx->hicon_main)
        {
            SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)ctx->hicon_main);
            SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)ctx->hicon_main);
            SendDlgItemMessageW(hwnd, IDC_WU_ICON, STM_SETICON, (WPARAM)ctx->hicon_main, 0);
        }
        if (ctx->hicon_shield)
            SendDlgItemMessageW(hwnd, IDC_WU_ADMIN_ICON, STM_SETICON, (WPARAM)ctx->hicon_shield, 0);
        ShowWindow(GetDlgItem(hwnd, IDC_WU_ADMIN_ICON), SW_HIDE);

        base_font = (HFONT)SendDlgItemMessageW(hwnd, IDC_WU_HEADLINE, WM_GETFONT, 0, 0);
        if (base_font && GetObjectW(base_font, sizeof(lf), &lf))
        {
            lf.lfWeight = FW_BOLD;
            lf.lfHeight = MulDiv(lf.lfHeight, 12, 10);
            ctx->bold_font = CreateFontIndirectW(&lf);
            if (ctx->bold_font)
                SendDlgItemMessageW(hwnd, IDC_WU_HEADLINE, WM_SETFONT, (WPARAM)ctx->bold_font, TRUE);
        }

        wu_init_lists(hwnd);
        ctx->tab = g_start_history ? 1 : 0;
        SendMessageW(GetDlgItem(hwnd, IDC_WU_TABS), TCM_SETCURSEL, ctx->tab, 0);
        wu_switch_tab(hwnd, ctx->tab);
        wu_populate(hwnd, ctx);

        ctx->subscribed = (WexHostSubscribe(hwnd, WM_WU_CHANGED, WEX_HOST_CHANGE_UPDATE) == ERROR_SUCCESS);
        wu_start_op(ctx, WU_OP_STATUS);
        SetFocus(GetDlgItem(hwnd, IDC_WU_CLOSE_BTN));
        return FALSE;
    }

    case WM_WU_CHANGED:
        if (ctx) wu_start_op(ctx, WU_OP_STATUS);
        return TRUE;

    case WM_WU_STATUS:
    {
        struct wu_result *res = (struct wu_result *)lparam;
        if (ctx && res)
        {
            ctx->refreshing = FALSE;
            if (res->generation == ctx->generation)
            {
                ctx->last_err = res->err;
                ctx->have_status = (res->err == ERROR_SUCCESS);
                if (ctx->have_status)
                    ctx->status = res->status;
                else
                    memset(&ctx->status, 0, sizeof(ctx->status));
                wu_populate(hwnd, ctx);
            }
            if (ctx->refresh_again) wu_start_op(ctx, WU_OP_STATUS);
        }
        free(res);
        return TRUE;
    }

    case WM_WU_ACTION:
    {
        struct wu_result *res = (struct wu_result *)lparam;
        if (ctx && res)
        {
            ctx->busy_action = FALSE;
            if (res->err != ERROR_SUCCESS && res->err != ERROR_CANCELLED)
            {
                MessageBoxW(hwnd, wex_update_win32_error_sentence(res->err),
                            L"Windows Update", MB_OK | MB_ICONERROR);
            }
            wu_start_op(ctx, WU_OP_STATUS);
        }
        free(res);
        return TRUE;
    }

    case WM_NOTIFY:
    {
        NMHDR *nm = (NMHDR *)lparam;
        if (!ctx || !nm) break;
        if (nm->idFrom == IDC_WU_TABS && nm->code == TCN_SELCHANGE)
        {
            ctx->tab = (int)SendMessageW(nm->hwndFrom, TCM_GETCURSEL, 0, 0);
            wu_switch_tab(hwnd, ctx->tab);
            return TRUE;
        }
        if (nm->idFrom == IDC_WU_UPDATES_LIST && nm->code == LVN_ITEMCHANGED)
        {
            wu_update_whatsnew(hwnd, ctx);
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        if (!ctx) break;
        switch (LOWORD(wparam))
        {
        case IDC_WU_CHECK_BTN:
            wu_start_op(ctx, WU_OP_CHECK);
            return TRUE;
        case IDC_WU_DOWNLOAD_BTN:
            wu_start_op(ctx, WU_OP_DOWNLOAD);
            return TRUE;
        case IDC_WU_INSTALL_BTN:
        {
            INT_PTR choice = DialogBoxW(ctx->inst, MAKEINTRESOURCEW(IDD_INSTALL_CHOICE),
                                        hwnd, install_choice_proc);
            if (choice == IDC_IC_RESTART_BTN)
                wu_start_op(ctx, WU_OP_INSTALL_RESTART);
            else if (choice == IDC_IC_SHUTDOWN_BTN)
                wu_start_op(ctx, WU_OP_INSTALL_OFF);
            return TRUE;
        }
        case IDC_WU_CANCEL_BTN:
            wu_start_op(ctx, WU_OP_CANCEL);
            return TRUE;
        case IDC_WU_SETTINGS_BTN:
            ShellExecuteW(hwnd, L"open", L"control.exe", L"wuaucpl.cpl", NULL, SW_SHOWNORMAL);
            return TRUE;
        case IDC_WU_CLOSE_BTN:
        case IDCANCEL:
            DestroyWindow(hwnd);
            return TRUE;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return TRUE;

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
            ReleaseSRWLockExclusive(&ctx->lock);
            SetWindowLongPtrW(hwnd, DWLP_USER, 0);
            wu_ctx_release(ctx);
        }
        PostQuitMessage(0);
        return TRUE;
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show)
{
    INITCOMMONCONTROLSEX init = {
        .dwSize = sizeof(INITCOMMONCONTROLSEX),
        .dwICC = ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES
    };
    ACTCTXW context_desc = {
        .cbSize = sizeof(ACTCTXW),
        .hModule = inst,
        .lpResourceName = MAKEINTRESOURCEW(124),
        .dwFlags = ACTCTX_FLAG_HMODULE_VALID | ACTCTX_FLAG_RESOURCE_NAME_VALID,
    };
    ULONG_PTR cookie = 0;
    HANDLE context;
    BOOL activated;
    HWND hwnd;
    MSG msg;

    if (cmdline && (wcsstr(cmdline, L"--history") || wcsstr(cmdline, L"/history")))
        g_start_history = TRUE;

    OleInitialize(NULL);
    context = CreateActCtxW(&context_desc);
    activated = (context != INVALID_HANDLE_VALUE) && ActivateActCtx(context, &cookie);
    InitCommonControlsEx(&init);

    hwnd = CreateDialogW(inst, MAKEINTRESOURCEW(IDD_WUPDMGR), NULL, wupdmgr_dlg_proc);
    if (hwnd)
    {
        ShowWindow(hwnd, show);
        UpdateWindow(hwnd);
        while (GetMessageW(&msg, NULL, 0, 0) > 0)
        {
            if (!IsDialogMessageW(hwnd, &msg))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

    if (activated) DeactivateActCtx(0, cookie);
    if (context != INVALID_HANDLE_VALUE) ReleaseActCtx(context);
    OleUninitialize();
    return 0;
}
