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
#include <wexpower.h>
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

struct wu_result
{
    enum wu_op op;
    LONG generation;
    DWORD err;
    WEX_UPDATE_STATUS status;
};

struct wu_ctx
{
    LONG refs;
    SRWLOCK lock;
    HWND hwnd;
    HINSTANCE inst;
    HFONT bold_font;
    HICON hicon_main;
    HICON hicon_shield;   /* shared system IDI_SHIELD; do not destroy */
    BOOL subscribed;
    int min_w;
    int min_h;
    int dpi;
    BOOL have_status;
    BOOL refreshing;
    BOOL refresh_again;
    BOOL busy_action;
    LONG generation;
    int tab;
    DWORD last_err;
    struct wu_result *pending_status;
    struct wu_result *pending_action;
    WEX_UPDATE_STATUS status;
};

struct wu_job
{
    struct wu_ctx *ctx;
    enum wu_op op;
    LONG generation;
};

static BOOL g_start_history = FALSE;
static UINT g_activate_msg = 0;

static const WCHAR WU_SINGLE_MUTEX[] = L"Local\\WineExplorer.WindowsUpdate.SingleInstance";
static const WCHAR WU_ACTIVATE_MSG[] = L"WineExplorer.WindowsUpdate.Activate";
static const WCHAR WU_WINDOW_PROP[]  = L"WexWindowsUpdate";

static const char *wu_op_name(enum wu_op op)
{
    switch (op)
    {
    case WU_OP_CHECK:           return "check";
    case WU_OP_DOWNLOAD:        return "download";
    case WU_OP_INSTALL_RESTART:
    case WU_OP_INSTALL_OFF:     return "install";
    case WU_OP_CANCEL:          return "cancel";
    default:                    return "settings";
    }
}

static void wu_ctx_release(struct wu_ctx *ctx)
{
    if (InterlockedDecrement(&ctx->refs) == 0)
    {
        if (ctx->pending_status) free(ctx->pending_status);
        if (ctx->pending_action) free(ctx->pending_action);
        if (ctx->bold_font) DeleteObject(ctx->bold_font);
        if (ctx->hicon_main) DestroyIcon(ctx->hicon_main);
        free(ctx);
    }
}

static DWORD WINAPI wu_worker(void *arg)
{
    struct wu_job *job = arg;
    struct wu_ctx *ctx = job->ctx;
    struct wu_result *res = calloc(1, sizeof(*res));
    struct wu_result *old = NULL;
    HWND target = NULL;
    UINT msg = (job->op == WU_OP_STATUS) ? WM_WU_STATUS : WM_WU_ACTION;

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

    AcquireSRWLockExclusive(&ctx->lock);
    target = ctx->hwnd;
    if (target && res)
    {
        if (job->op == WU_OP_STATUS)
        {
            old = ctx->pending_status;
            ctx->pending_status = res;
        }
        else
        {
            old = ctx->pending_action;
            ctx->pending_action = res;
        }
        res = NULL;
    }
    ReleaseSRWLockExclusive(&ctx->lock);

    free(old);
    free(res);
    if (target)
        PostMessageW(target, msg, 0, 0);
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

static void wu_fit_columns(HWND list, int fixed1, int fixed2, int fixed3, int fixed4, int name_col, int dpi)
{
    RECT rc;
    int avail, w1, w2, w3, w4, wname;

    if (!GetClientRect(list, &rc)) return;
    avail = rc.right - rc.left;
    if (GetWindowLongW(list, GWL_STYLE) & WS_VSCROLL)
        avail -= GetSystemMetrics(SM_CXVSCROLL);
    avail -= 2;
    if (avail < 120) avail = 120;

    w1 = MulDiv(fixed1, dpi, 96);
    w2 = MulDiv(fixed2, dpi, 96);
    w3 = MulDiv(fixed3, dpi, 96);
    w4 = MulDiv(fixed4, dpi, 96);
    wname = avail - (w1 + w2 + w3 + w4);
    if (wname < MulDiv(100, dpi, 96))
    {
        int shrink = MulDiv(100, dpi, 96) - wname;
        wname = MulDiv(100, dpi, 96);
        w1 = max(36, w1 - shrink / 4);
        w2 = max(36, w2 - shrink / 4);
        w3 = max(36, w3 - shrink / 4);
        w4 = max(36, w4 - (shrink - 3 * (shrink / 4)));
    }
    if (name_col == 0)
    {
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 0, wname);
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 1, w1);
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 2, w2);
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 3, w3);
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 4, w4);
    }
    else
    {
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 0, w1);
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 1, wname);
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 2, w2);
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 3, w3);
        SendMessageW(list, LVM_SETCOLUMNWIDTH, 4, w4);
    }
}

static void wu_fit_all_columns(HWND hwnd, int dpi)
{
    wu_fit_columns(GetDlgItem(hwnd, IDC_WU_UPDATES_LIST), 66, 66, 58, 92, 0, dpi);
    wu_fit_columns(GetDlgItem(hwnd, IDC_WU_HISTORY_LIST), 124, 66, 56, 56, 1, dpi);
}

static void wu_layout(HWND hwnd, int cw, int ch, int dpi)
{
    int pad = MulDiv(12, dpi, 96);
    int inner = MulDiv(10, dpi, 96);
    int hdr_h = MulDiv(48, dpi, 96);
    int notice_h = MulDiv(46, dpi, 96);
    int prog_h = MulDiv(18, dpi, 96);
    int prog_txt_h = MulDiv(18, dpi, 96);
    int btn_h = MulDiv(24, dpi, 96);
    int tab_top = hdr_h + notice_h + pad;
    int bot_y = ch - pad - btn_h;
    int prog_txt_y = bot_y - MulDiv(6, dpi, 96) - prog_txt_h;
    int prog_y = prog_txt_y - MulDiv(3, dpi, 96) - prog_h;
    int tab_h = max(MulDiv(120, dpi, 96), prog_y - pad - tab_top);
    int tab_w = max(MulDiv(200, dpi, 96), cw - pad * 2);
    int tab_hdr = MulDiv(26, dpi, 96);
    int content_x = pad + inner;
    int content_y = tab_top + tab_hdr;
    int content_w = max(MulDiv(160, dpi, 96), tab_w - inner * 2);
    int content_h = max(MulDiv(80, dpi, 96), tab_h - tab_hdr - inner);
    int whatsnew_lbl_h = MulDiv(16, dpi, 96);
    int whatsnew_h = MulDiv(62, dpi, 96);
    int ulist_h = max(MulDiv(50, dpi, 96), content_h - whatsnew_lbl_h - whatsnew_h - MulDiv(12, dpi, 96));
    int sm = GetSystemMetrics(SM_CXSMICON);
    int b1 = MulDiv(82, dpi, 96), b2 = MulDiv(80, dpi, 96), b3 = MulDiv(74, dpi, 96);
    int b4 = MulDiv(66, dpi, 96), b5 = MulDiv(78, dpi, 96), b6 = MulDiv(68, dpi, 96);
    int gap = MulDiv(6, dpi, 96);

    MoveWindow(GetDlgItem(hwnd, IDC_WU_HEADLINE), MulDiv(62, dpi, 96), MulDiv(12, dpi, 96),
               max(100, cw - MulDiv(96, dpi, 96) - sm), MulDiv(22, dpi, 96), TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_SUBTITLE), MulDiv(62, dpi, 96), MulDiv(34, dpi, 96),
               max(100, cw - MulDiv(96, dpi, 96) - sm), MulDiv(18, dpi, 96), TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_ADMIN_ICON), cw - pad - sm, MulDiv(18, dpi, 96), sm, sm, TRUE);

    MoveWindow(GetDlgItem(hwnd, IDC_WU_NOTICE), pad, hdr_h + MulDiv(4, dpi, 96), tab_w, notice_h, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_TABS), pad, tab_top, tab_w, tab_h, TRUE);

    MoveWindow(GetDlgItem(hwnd, IDC_WU_UPDATES_LIST), content_x, content_y, content_w, ulist_h, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_WHATSNEW_LBL), content_x, content_y + ulist_h + MulDiv(8, dpi, 96),
               content_w, whatsnew_lbl_h, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_WHATSNEW), content_x,
               content_y + ulist_h + whatsnew_lbl_h + MulDiv(10, dpi, 96), content_w, whatsnew_h, TRUE);

    MoveWindow(GetDlgItem(hwnd, IDC_WU_HISTORY_LIST), content_x, content_y, content_w, content_h, TRUE);

    MoveWindow(GetDlgItem(hwnd, IDC_WU_PROGRESS), pad, prog_y, tab_w, prog_h, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_PROGRESS_TXT), pad, prog_txt_y, tab_w, prog_txt_h, TRUE);

    MoveWindow(GetDlgItem(hwnd, IDC_WU_CHECK_BTN), pad, bot_y, b1, btn_h, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_DOWNLOAD_BTN), pad + b1 + gap, bot_y, b2, btn_h, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_INSTALL_BTN), pad + b1 + b2 + gap * 2, bot_y, b3, btn_h, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_CANCEL_BTN), pad + b1 + b2 + b3 + gap * 3, bot_y, b4, btn_h, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_CLOSE_BTN), cw - pad - b6, bot_y, b6, btn_h, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_WU_SETTINGS_BTN), cw - pad - b6 - gap - b5, bot_y, b5, btn_h, TRUE);

    wu_fit_all_columns(hwnd, dpi);
    RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

static void wu_init_lists(HWND hwnd, int dpi)
{
    HWND ulist = GetDlgItem(hwnd, IDC_WU_UPDATES_LIST);
    HWND hlist = GetDlgItem(hwnd, IDC_WU_HISTORY_LIST);
    LVCOLUMNW col = {0};
    TCITEMW tc = {0};

    SendMessageW(ulist, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    SendMessageW(hlist, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);

    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = (LPWSTR)L"Name";    col.cx = MulDiv(160, dpi, 96); SendMessageW(ulist, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Current"; col.cx = MulDiv(66, dpi, 96);  SendMessageW(ulist, LVM_INSERTCOLUMNW, 1, (LPARAM)&col);
    col.pszText = (LPWSTR)L"New";     col.cx = MulDiv(66, dpi, 96);  SendMessageW(ulist, LVM_INSERTCOLUMNW, 2, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Size";    col.cx = MulDiv(58, dpi, 96);  SendMessageW(ulist, LVM_INSERTCOLUMNW, 3, (LPARAM)&col);
    col.pszText = (LPWSTR)L"State";   col.cx = MulDiv(92, dpi, 96);  SendMessageW(ulist, LVM_INSERTCOLUMNW, 4, (LPARAM)&col);

    col.pszText = (LPWSTR)L"Date";    col.cx = MulDiv(124, dpi, 96); SendMessageW(hlist, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Name";    col.cx = MulDiv(160, dpi, 96); SendMessageW(hlist, LVM_INSERTCOLUMNW, 1, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Version"; col.cx = MulDiv(66, dpi, 96);  SendMessageW(hlist, LVM_INSERTCOLUMNW, 2, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Action";  col.cx = MulDiv(56, dpi, 96);  SendMessageW(hlist, LVM_INSERTCOLUMNW, 3, (LPARAM)&col);
    col.pszText = (LPWSTR)L"Result";  col.cx = MulDiv(56, dpi, 96);  SendMessageW(hlist, LVM_INSERTCOLUMNW, 4, (LPARAM)&col);

    tc.mask = TCIF_TEXT;
    tc.pszText = (LPWSTR)L"Updates";
    SendMessageW(GetDlgItem(hwnd, IDC_WU_TABS), TCM_INSERTITEMW, 0, (LPARAM)&tc);
    tc.pszText = (LPWSTR)L"History";
    SendMessageW(GetDlgItem(hwnd, IDC_WU_TABS), TCM_INSERTITEMW, 1, (LPARAM)&tc);
    wu_fit_all_columns(hwnd, dpi);
}

static void wu_update_whatsnew(HWND hwnd, const struct wu_ctx *ctx)
{
    HWND ulist = GetDlgItem(hwnd, IDC_WU_UPDATES_LIST);
    int sel = (int)SendMessageW(ulist, LVM_GETNEXTITEM, -1, MAKELPARAM(LVNI_SELECTED, 0));
    static WCHAR buf[8600];
    WCHAR wsum[256] = L"", wnotes[8192] = L"";

    buf[0] = 0;
    if (ctx->have_status && sel >= 0 && (DWORD)sel < ctx->status.update_count)
    {
        wex_update_utf8_to_wide(ctx->status.updates[sel].summary, wsum, ARRAY_SIZE(wsum));
        wex_update_utf8_to_wide(ctx->status.updates[sel].notes, wnotes, ARRAY_SIZE(wnotes));
        if (wsum[0] && wnotes[0])
            swprintf(buf, ARRAY_SIZE(buf), L"%ls\r\n\r\n%ls", wsum, wnotes);
        else if (wsum[0])
            lstrcpynW(buf, wsum, ARRAY_SIZE(buf));
        else if (wnotes[0])
            lstrcpynW(buf, wnotes, ARRAY_SIZE(buf));
        else
            lstrcpyW(buf, L"No release notes were supplied for this update.");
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
        if (!strcmp(it->state, "downloading")) lstrcpyW(wstate, L"Downloading");
        else if (!strcmp(it->state, "ready")) lstrcpyW(wstate, L"Ready to install");
        else if (!strcmp(it->state, "failed")) lstrcpyW(wstate, L"Failed");
        else if (!strcmp(it->state, "later")) lstrcpyW(wstate, L"Later");
        else if (!strcmp(it->state, "held-back")) lstrcpyW(wstate, L"Held back");
        else if (!strcmp(it->state, "due"))
        {
            if (is_downloading) lstrcpyW(wstate, L"Downloading");
            else if (is_ready || is_waiting) lstrcpyW(wstate, L"Ready to install");
            else if (ctx->status.error_code[0] && !strcmp(ctx->status.state, "error"))
                lstrcpyW(wstate, L"Failed");
            else
            {
                lstrcpyW(wstate, L"Available");
                has_due = TRUE;
            }
        }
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
        lstrcpyW(headline, !strcmp(ctx->status.install_mode, "off")
                               ? L"Shut down required to finish installing"
                               : L"Restart required to finish installing");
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
    wu_fit_all_columns(hwnd, ctx->dpi ? ctx->dpi : 96);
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

    if (g_activate_msg && msg == g_activate_msg && ctx)
    {
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        if (wparam == 1)
        {
            ctx->tab = 1;
            SendMessageW(GetDlgItem(hwnd, IDC_WU_TABS), TCM_SETCURSEL, 1, 0);
            wu_switch_tab(hwnd, 1);
        }
        SetForegroundWindow(hwnd);
        return TRUE;
    }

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
        ctx->dpi = 96;
        {
            HDC hdc = GetDC(hwnd);
            if (hdc) { ctx->dpi = GetDeviceCaps(hdc, LOGPIXELSX); ReleaseDC(hwnd, hdc); }
        }
        {
            RECT wr;
            GetWindowRect(hwnd, &wr);
            ctx->min_w = wr.right - wr.left;
            ctx->min_h = wr.bottom - wr.top;
        }
        ctx->hicon_main = LoadImageW(ctx->inst, MAKEINTRESOURCEW(ICO_MAIN), IMAGE_ICON, lg_cx, lg_cy, 0);
        /* Wine's built-in open LGPL elevation shield (wine/dlls/user32/resources/oic_shield.ico) */
        ctx->hicon_shield = LoadImageW(NULL, MAKEINTRESOURCEW(32518) /* IDI_SHIELD */, IMAGE_ICON, sm_cx, sm_cy, LR_SHARED);
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)ctx);
        SetPropW(hwnd, WU_WINDOW_PROP, (HANDLE)1);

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

        wu_init_lists(hwnd, ctx->dpi);
        {
            RECT cr;
            GetClientRect(hwnd, &cr);
            wu_layout(hwnd, cr.right - cr.left, cr.bottom - cr.top, ctx->dpi);
        }
        ctx->tab = g_start_history ? 1 : 0;
        SendMessageW(GetDlgItem(hwnd, IDC_WU_TABS), TCM_SETCURSEL, ctx->tab, 0);
        wu_switch_tab(hwnd, ctx->tab);
        wu_populate(hwnd, ctx);

        ctx->subscribed = (WexHostSubscribe(hwnd, WM_WU_CHANGED, WEX_HOST_CHANGE_UPDATE) == ERROR_SUCCESS);
        wu_start_op(ctx, WU_OP_STATUS);
        SetFocus(GetDlgItem(hwnd, IDC_WU_CLOSE_BTN));
        return FALSE;
    }

    case WM_GETMINMAXINFO:
        if (ctx && ctx->min_w > 0 && ctx->min_h > 0)
        {
            MINMAXINFO *mmi = (MINMAXINFO *)lparam;
            mmi->ptMinTrackSize.x = ctx->min_w;
            mmi->ptMinTrackSize.y = ctx->min_h;
            return 0;
        }
        break;

    case WM_SIZE:
        if (ctx && wparam != SIZE_MINIMIZED)
        {
            wu_layout(hwnd, LOWORD(lparam), HIWORD(lparam), ctx->dpi ? ctx->dpi : 96);
            return 0;
        }
        break;

    case WM_WU_CHANGED:
        if (ctx) wu_start_op(ctx, WU_OP_STATUS);
        return TRUE;

    case WM_WU_STATUS:
    {
        struct wu_result *res = NULL;
        if (ctx)
        {
            AcquireSRWLockExclusive(&ctx->lock);
            res = ctx->pending_status;
            ctx->pending_status = NULL;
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
                wu_populate(hwnd, ctx);
            }
            if (ctx->refresh_again) wu_start_op(ctx, WU_OP_STATUS);
        }
        free(res);
        return TRUE;
    }

    case WM_WU_ACTION:
    {
        struct wu_result *res = NULL;
        if (ctx)
        {
            AcquireSRWLockExclusive(&ctx->lock);
            res = ctx->pending_action;
            ctx->pending_action = NULL;
            ReleaseSRWLockExclusive(&ctx->lock);
            ctx->busy_action = FALSE;
            if (res && res->err != ERROR_SUCCESS && res->err != ERROR_CANCELLED)
            {
                MessageBoxW(hwnd, wex_update_action_error_sentence(res->err, wu_op_name(res->op)),
                            L"Windows Update", MB_OK | MB_ICONERROR);
            }
            else if (res && res->err == ERROR_SUCCESS &&
                     (res->op == WU_OP_INSTALL_RESTART || res->op == WU_OP_INSTALL_OFF))
            {
                BOOL started;

                /* A restart in both cases: the update is installed in a start of its own, and that one turns the computer off at its
                 * end when that was chosen. Turned off here, it would install at the next power-on and go off then.
                 * The programs are asked first, and one with unsaved work may refuse, as when the computer is turned
                 * off from the Start menu; this window is not one of them and must stay until the answer. */
                EnableWindow(hwnd, FALSE);
                started = power_mgmt_execute_action(POWER_ACTION_RESTART);
                EnableWindow(hwnd, TRUE);
                if (!started)
                {
                    MessageBoxW(hwnd,
                                (res->op == WU_OP_INSTALL_OFF)
                                    ? L"The computer did not start to shut down, or it was cancelled. Updates remain staged and will be installed the next time you restart; the computer turns off afterwards. Click Cancel in Windows Update to undo staging."
                                    : L"The restart did not start or was cancelled. Updates remain staged and will be installed the next time you restart. Click Cancel in Windows Update to undo staging.",
                                L"Windows Update", MB_OK | MB_ICONINFORMATION);
                }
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
            if (ctx->pending_status) { free(ctx->pending_status); ctx->pending_status = NULL; }
            if (ctx->pending_action) { free(ctx->pending_action); ctx->pending_action = NULL; }
            ReleaseSRWLockExclusive(&ctx->lock);
            RemovePropW(hwnd, WU_WINDOW_PROP);
            SetWindowLongPtrW(hwnd, DWLP_USER, 0);
            wu_ctx_release(ctx);
        }
        PostQuitMessage(0);
        return TRUE;
    }
    return FALSE;
}

static BOOL CALLBACK find_existing_wu(HWND hwnd, LPARAM lparam)
{
    if (GetPropW(hwnd, WU_WINDOW_PROP))
    {
        *(HWND *)lparam = hwnd;
        return FALSE;
    }
    return TRUE;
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
    HANDLE context, mutex;
    BOOL activated;
    HWND hwnd, existing = NULL;
    MSG msg;

    if (cmdline && (wcsstr(cmdline, L"--history") || wcsstr(cmdline, L"/history")))
        g_start_history = TRUE;

    g_activate_msg = RegisterWindowMessageW(WU_ACTIVATE_MSG);
    mutex = CreateMutexW(NULL, FALSE, WU_SINGLE_MUTEX);
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        EnumWindows(find_existing_wu, (LPARAM)&existing);
        if (existing)
        {
            if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
            if (g_activate_msg)
                PostMessageW(existing, g_activate_msg, g_start_history ? 1 : 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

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
    if (mutex) CloseHandle(mutex);
    return 0;
}
