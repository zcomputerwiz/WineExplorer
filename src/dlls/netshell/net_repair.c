/*
 * Network Connections: Repair, with a line for each step that says how it ended
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Of Windows XP's steps two exist here: a new address (the connection is made again, which asks the DHCP server anew) and
 * the DNS cache. The ARP cache goes with the old connection, NetBT and WINS there are none.
 */
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <wexhost.h>

#include "wine/debug.h"
#include "resource.h"
#include "module.h"
#include "wexres.h"
#include "netcon.h"

WINE_DEFAULT_DEBUG_CHANNEL(netshell);

#define WM_REPAIR_STEP (WM_APP + 1)   /* wparam: the step, lparam: enum step_result */
#define WM_REPAIR_DONE (WM_APP + 2)

enum step_result { STEP_RUNS, STEP_DONE, STEP_SKIPPED, STEP_FAILED };

struct repair
{
    NETCON con;
    HWND dialog;
    HANDLE thread;
    BOOL dhcp, failed;
    WCHAR why[700];
};

static DWORD WINAPI repair_thread(void *arg)
{
    struct repair *repair = arg;
    char key[64], message[512];
    DWORD err, reason;

    PostMessageW(repair->dialog, WM_REPAIR_STEP, 0, STEP_RUNS);
    netcon_key(&repair->con, key);
    err = WexNetAction(NULL, key, WEX_NET_ACTION_RENEW, &reason, message, sizeof(message));
    if (err)
    {
        repair->failed = TRUE;
        netcon_error_text(err, reason, message, repair->why, ARRAY_SIZE(repair->why));
    }
    PostMessageW(repair->dialog, WM_REPAIR_STEP, 0, err ? STEP_FAILED : STEP_DONE);

    PostMessageW(repair->dialog, WM_REPAIR_STEP, 1, STEP_RUNS);
    err = WexDnsFlush();
    /* without systemd-resolved nothing keeps names, so there is nothing to clear */
    if (err && err != ERROR_NOT_SUPPORTED)
    {
        if (!repair->failed)
            lstrcpynW(repair->why,
                      err == ERROR_ACCESS_DENIED || err == ERROR_CANCELLED ?
                      L"Clearing the DNS cache needs administrator permission, and it was not given." :
                      L"The DNS cache could not be cleared.",
                      ARRAY_SIZE(repair->why));
        repair->failed = TRUE;
    }
    PostMessageW(repair->dialog, WM_REPAIR_STEP, 1, !err ? STEP_DONE : err == ERROR_NOT_SUPPORTED ? STEP_SKIPPED : STEP_FAILED);
    PostMessageW(repair->dialog, WM_REPAIR_DONE, 0, 0);
    return 0;
}

static INT_PTR CALLBACK repair_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    static const WCHAR *const results[] = { L"In progress...", L"Finished", L"Not needed: there is no DNS cache", L"Failed" };
    struct repair *repair = (struct repair *)GetWindowLongPtrW(hwnd, DWLP_USER);
    WCHAR text[900];

    switch (msg)
    {
    case WM_INITDIALOG:
        repair = (struct repair *)lparam;
        repair->dialog = hwnd;
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        swprintf(text, ARRAY_SIZE(text), L"Repair %ls", repair->con.name);
        SetWindowTextW(hwnd, text);
        SendDlgItemMessageW(hwnd, IDC_REPAIR_ICON, STM_SETICON,
                            (WPARAM)LoadIconW(WexResIconModule(), MAKEINTRESOURCEW(repair->con.type == WEX_NET_WIFI ?
                                                                                    IDI_NET_WIRELESS : IDI_NET_LAN)), 0);
        SetDlgItemTextW(hwnd, IDC_REPAIR_STEP1, repair->dhcp ? L"Renewing your IP address" : L"Connecting again");
        EnableWindow(GetDlgItem(hwnd, IDCANCEL), FALSE);
        if (!(repair->thread = CreateThread(NULL, 0, repair_thread, repair, 0, NULL))) EndDialog(hwnd, 0);
        return TRUE;

    case WM_REPAIR_STEP:
        SetDlgItemTextW(hwnd, wparam ? IDC_REPAIR_RESULT2 : IDC_REPAIR_RESULT1, results[lparam]);
        return TRUE;

    case WM_REPAIR_DONE:
        if (repair->failed)
            swprintf(text, ARRAY_SIZE(text), L"The repair of the connection could not be finished.\n%ls\n\nFor assistance, "
                     L"contact the person who manages your network.", repair->why);
        else lstrcpyW(text, L"The repair of the connection is finished. If problems persist, contact the person who manages your network.");
        SetDlgItemTextW(hwnd, IDC_REPAIR_TEXT, text);
        EnableWindow(GetDlgItem(hwnd, IDCANCEL), TRUE);
        SetFocus(GetDlgItem(hwnd, IDCANCEL));
        return TRUE;

    case WM_COMMAND:
        /* not while the thread runs: the steps cannot be taken back */
        if (LOWORD(wparam) == IDCANCEL && IsWindowEnabled(GetDlgItem(hwnd, IDCANCEL))) EndDialog(hwnd, 0);
        return TRUE;
    }
    return FALSE;
}

void netcon_repair_dialog(HWND parent, const WCHAR *key)
{
    struct repair *repair = calloc(1, sizeof(*repair));
    WEX_NET_DETAILS details;

    if (!repair) return;
    if (netcon_find(key, &repair->con))
    {
        repair->dhcp = (netcon_details(&repair->con, &details) && details.dhcp) || repair->con.limited;
        DialogBoxParamW(netshell_module(), MAKEINTRESOURCEW(IDD_REPAIR), parent, repair_proc, (LPARAM)repair);
        if (repair->thread)
        {
            WaitForSingleObject(repair->thread, INFINITE);
            CloseHandle(repair->thread);
        }
    }
    free(repair);
}
