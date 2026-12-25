/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Test probe for the updates windows and wexhost D-Bus API.
 * Modes:
 *   api                  - call WexUpdateStatus/Check/Download/InstallAtRestart/Cancel/SetSettings directly
 *   inspect TITLE [WAIT] - find top-level window matching TITLE, print control states & texts
 *   switchtab TITLE IDX  - select tab IDX on SysTabControl32 inside window TITLE
 *   click TITLE ID       - click button ID inside window TITLE
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <commctrl.h>
#include <wexhost.h>

static void print_utf8(const char *label, const WCHAR *ws)
{
    char buf[1024];
    WideCharToMultiByte(CP_UTF8, 0, ws ? ws : L"", -1, buf, sizeof(buf), NULL, NULL);
    printf("%s=%s\n", label, buf);
}

static HWND find_win(const WCHAR *title, int wait_ms)
{
    DWORD start = GetTickCount();
    do
    {
        HWND hwnd = FindWindowW(NULL, title);
        if (hwnd && IsWindowVisible(hwnd)) return hwnd;
        Sleep(100);
    } while ((int)(GetTickCount() - start) < wait_ms);
    return NULL;
}

static BOOL CALLBACK enum_child_print(HWND hwnd, LPARAM lparam)
{
    int id = GetDlgCtrlID(hwnd);
    WCHAR cls[64] = L"", text[512] = L"";
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    if (!SendMessageW(hwnd, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text))
        GetWindowTextW(hwnd, text, ARRAYSIZE(text));
    /* replace newlines for single-line output */
    for (WCHAR *p = text; *p; p++) if (*p == '\r' || *p == '\n') *p = ' ';
    char label[64];
    snprintf(label, sizeof(label), "ctrl[%d].text", id);
    printf("ctrl[%d].class=%ls enabled=%d visible=%d\n",
           id, cls, IsWindowEnabled(hwnd) ? 1 : 0, IsWindowVisible(hwnd) ? 1 : 0);
    if (text[0]) print_utf8(label, text);
    if (!lstrcmpiW(cls, L"msctls_progress32"))
        printf("ctrl[%d].pos=%ld\n", id, (long)SendMessageW(hwnd, PBM_GETPOS, 0, 0));
    if (!lstrcmpiW(cls, L"SysListView32"))
        printf("ctrl[%d].count=%ld\n", id, (long)SendMessageW(hwnd, LVM_GETITEMCOUNT, 0, 0));
    return TRUE;
}

static int do_api(void)
{
    WEX_UPDATE_STATUS st;
    DWORD err = WexUpdateStatus(&st);
    printf("api.status_err=%lu\n", (unsigned long)err);
    if (err == ERROR_SUCCESS)
    {
        printf("api.mode=%lu day=%lu hour=%lu can_cfg=%d state=%s has=%d stale=%d restart=%d ready=%d pct=%lu updates=%lu history=%lu err_code=%s\n",
               (unsigned long)st.mode, (unsigned long)st.day, (unsigned long)st.hour,
               st.can_configure ? 1 : 0, st.state, st.has_updates ? 1 : 0,
               st.index_stale ? 1 : 0, st.restart_required ? 1 : 0,
               st.ready_to_install ? 1 : 0, (unsigned long)st.progress_percent,
               (unsigned long)st.update_count, (unsigned long)st.history_count,
               st.error_code);
        for (DWORD i = 0; i < st.update_count; i++)
            printf("api.update[%lu]=%s|%s->%s|%llu|%s\n",
                   (unsigned long)i, st.updates[i].name,
                   st.updates[i].current_version, st.updates[i].new_version,
                   (unsigned long long)st.updates[i].size_bytes,
                   st.updates[i].state);
    }
    return 0;
}

static int do_inspect(const WCHAR *title, int wait_ms)
{
    HWND hwnd = find_win(title, wait_ms);
    if (!hwnd)
    {
        printf("ERROR: window not found\n");
        return 1;
    }
    printf("win.found=1\n");
    EnumChildWindows(hwnd, enum_child_print, 0);
    return 0;
}

static int do_switchtab(const WCHAR *title, int idx)
{
    HWND hwnd = find_win(title, 5000);
    HWND tab;
    NMHDR nm;
    if (!hwnd) return 1;
    tab = FindWindowExW(hwnd, NULL, L"SysTabControl32", NULL);
    if (!tab) return 2;
    SendMessageW(tab, TCM_SETCURSEL, idx, 0);
    nm.hwndFrom = tab;
    nm.idFrom = GetDlgCtrlID(tab);
    nm.code = TCN_SELCHANGE;
    SendMessageW(hwnd, WM_NOTIFY, nm.idFrom, (LPARAM)&nm);
    return 0;
}

static int do_click(const WCHAR *title, int id)
{
    HWND hwnd = find_win(title, 5000);
    HWND btn;
    if (!hwnd) return 1;
    btn = GetDlgItem(hwnd, id);
    if (!btn) return 2;
    PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), (LPARAM)btn);
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    if (argc < 2) return 2;
    if (!wcscmp(argv[1], L"api"))
        return do_api();
    if (!wcscmp(argv[1], L"inspect") && argc >= 3)
        return do_inspect(argv[2], argc >= 4 ? _wtoi(argv[3]) : 5000);
    if (!wcscmp(argv[1], L"switchtab") && argc >= 4)
        return do_switchtab(argv[2], _wtoi(argv[3]));
    if (!wcscmp(argv[1], L"click") && argc >= 4)
        return do_click(argv[2], _wtoi(argv[3]));
    return 2;
}
