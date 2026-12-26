/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Test probe for the updates windows, notification area, and wexhost D-Bus API.
 * Modes:
 *   api                  - call WexUpdateStatus directly
 *   inspect TITLE [WAIT] - find top-level window matching TITLE, print control states, texts, columns, combos
 *   resize TITLE W H     - resize window TITLE to WxH
 *   traycheck [WAIT]     - inspect Update Tray Window & notification area buttons
 *   trayclick            - simulate clicking the update tray shield (opens wupdmgr.exe)
 *   trayping             - ping Shell_TrayWnd with WM_NULL (100 ms limit)
 *   trayquit             - post WM_QUIT to Shell_TrayWnd thread and wait for exit (ms)
 *   click TITLE ID       - click button ID inside window TITLE
 *   setcombo TITLE ID I  - select item I in ComboBox ID
 *   apart TITLE TITLE2   - are both windows visible and does neither cover the other
 *   hold HOW             - a program with a window "Unsaved text" that is asked before a restart: HOW refuse says no at once,
 *                          slow asks its user for 8 seconds first and then says no, ready says yes, hung never answers,
 *                          deaf goes on without ever answering, question does so with a message box "Save changes" over its
 *                          window and says no when that is closed, enddeaf says yes and never returns from WM_ENDSESSION;
 *                          prints what it was told
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <commctrl.h>
#include <wexhost.h>
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) ARRAYSIZE(x)
#endif
#include <wexupdate_text.h>

static void print_utf8(const char *label, const WCHAR *ws)
{
    char buf[2048];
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

static void dump_listview_cols(int id, HWND hwnd)
{
    RECT rc;
    int sum = 0, i, count = 0;
    HWND hdr = (HWND)SendMessageW(hwnd, LVM_GETHEADER, 0, 0);
    if (hdr) count = (int)SendMessageW(hdr, HDM_GETITEMCOUNT, 0, 0);
    for (i = 0; i < count; i++)
        sum += (int)SendMessageW(hwnd, LVM_GETCOLUMNWIDTH, i, 0);
    GetClientRect(hwnd, &rc);
    printf("ctrl[%d].col_sum=%d client_w=%ld hscroll=%d\n",
           id, sum, (long)(rc.right - rc.left),
           (GetWindowLongW(hwnd, GWL_STYLE) & WS_HSCROLL) ? 1 : 0);
    /* Print first row subitem 4 (State) if present */
    if ((int)SendMessageW(hwnd, LVM_GETITEMCOUNT, 0, 0) > 0)
    {
        /* Read via cross-process buffer only if same-arch; use VirtualAllocEx */
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        HANDLE proc = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, pid);
        if (proc)
        {
            LVITEMW *remote_lvi = VirtualAllocEx(proc, NULL, sizeof(LVITEMW) + 256, MEM_COMMIT, PAGE_READWRITE);
            if (remote_lvi)
            {
                WCHAR *remote_txt = (WCHAR *)((BYTE *)remote_lvi + sizeof(LVITEMW));
                LVITEMW lvi = {0};
                WCHAR buf[128] = L"";
                lvi.iSubItem = 4;
                lvi.cchTextMax = 120;
                lvi.pszText = remote_txt;
                WriteProcessMemory(proc, remote_lvi, &lvi, sizeof(lvi), NULL);
                SendMessageW(hwnd, LVM_GETITEMTEXTW, 0, (LPARAM)remote_lvi);
                ReadProcessMemory(proc, remote_txt, buf, sizeof(buf), NULL);
                char lbl[64];
                snprintf(lbl, sizeof(lbl), "ctrl[%d].row0.col4", id);
                print_utf8(lbl, buf);
                VirtualFreeEx(proc, remote_lvi, 0, MEM_RELEASE);
            }
            CloseHandle(proc);
        }
    }
}

static BOOL CALLBACK enum_child_print(HWND hwnd, LPARAM lparam)
{
    int id = GetDlgCtrlID(hwnd);
    WCHAR cls[64] = L"", text[1024] = L"";
    GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
    if (!SendMessageW(hwnd, WM_GETTEXT, ARRAYSIZE(text), (LPARAM)text))
        GetWindowTextW(hwnd, text, ARRAYSIZE(text));
    for (WCHAR *p = text; *p; p++) if (*p == '\r' || *p == '\n') *p = ' ';
    char label[64];
    snprintf(label, sizeof(label), "ctrl[%d].text", id);
    printf("ctrl[%d].class=%ls enabled=%d visible=%d\n",
           id, cls, IsWindowEnabled(hwnd) ? 1 : 0, IsWindowVisible(hwnd) ? 1 : 0);
    if (text[0] && lstrcmpiW(cls, L"Static") != 0 ? 1 : (GetWindowLongW(hwnd, GWL_STYLE) & SS_ICON) == 0)
    {
        if (text[0]) print_utf8(label, text);
    }
    if (!lstrcmpiW(cls, L"msctls_progress32"))
        printf("ctrl[%d].pos=%ld\n", id, (long)SendMessageW(hwnd, PBM_GETPOS, 0, 0));
    if (!lstrcmpiW(cls, L"SysListView32"))
    {
        printf("ctrl[%d].count=%ld\n", id, (long)SendMessageW(hwnd, LVM_GETITEMCOUNT, 0, 0));
        dump_listview_cols(id, hwnd);
    }
    if (!lstrcmpiW(cls, L"ComboBox"))
    {
        int cnt = (int)SendMessageW(hwnd, CB_GETCOUNT, 0, 0);
        if (cnt > 3)
        {
            WCHAR item[64] = L"";
            SendMessageW(hwnd, CB_GETLBTEXT, 3, (LPARAM)item);
            snprintf(label, sizeof(label), "ctrl[%d].item3", id);
            print_utf8(label, item);
        }
    }
    return TRUE;
}

static int do_api(void)
{
    WEX_UPDATE_STATUS *st = calloc(1, sizeof(*st));
    DWORD err;
    if (!st) return 3;
    err = WexUpdateStatus(st);
    printf("api.status_err=%lu\n", (unsigned long)err);
    if (err == ERROR_SUCCESS)
    {
        printf("api.mode=%lu day=%lu hour=%lu can_cfg=%d state=%s has=%d stale=%d restart=%d ready=%d pct=%lu updates=%lu history=%lu err_code=%s\n",
               (unsigned long)st->mode, (unsigned long)st->day, (unsigned long)st->hour,
               st->can_configure ? 1 : 0, st->state, st->has_updates ? 1 : 0,
               st->index_stale ? 1 : 0, st->restart_required ? 1 : 0,
               st->ready_to_install ? 1 : 0, (unsigned long)st->progress_percent,
               (unsigned long)st->update_count, (unsigned long)st->history_count,
               st->error_code);
        for (DWORD i = 0; i < st->update_count; i++)
            printf("api.update[%lu]=%s|%s->%s|%llu|%s|notes_len=%lu\n",
                   (unsigned long)i, st->updates[i].name,
                   st->updates[i].current_version, st->updates[i].new_version,
                   (unsigned long long)st->updates[i].size_bytes,
                   st->updates[i].state, (unsigned long)strlen(st->updates[i].notes));
    }
    free(st);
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

static int do_resize(const WCHAR *title, int w, int h)
{
    HWND hwnd = find_win(title, 5000);
    if (!hwnd) return 1;
    SetWindowPos(hwnd, NULL, 20, 20, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    return 0;
}

struct find_ctrl_ctx
{
    int id;
    HWND found;
};

static BOOL CALLBACK enum_find_ctrl(HWND hwnd, LPARAM lparam)
{
    struct find_ctrl_ctx *c = (struct find_ctrl_ctx *)lparam;
    if (GetDlgCtrlID(hwnd) == c->id)
    {
        c->found = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND find_ctrl_recursive(HWND root, int id)
{
    struct find_ctrl_ctx c = { id, GetDlgItem(root, id) };
    if (c.found) return c.found;
    EnumChildWindows(root, enum_find_ctrl, (LPARAM)&c);
    return c.found;
}

static int do_click(const WCHAR *title, int id)
{
    HWND hwnd = find_win(title, 5000);
    HWND btn;
    if (!hwnd) return 1;
    btn = find_ctrl_recursive(hwnd, id);
    if (!btn) return 2;
    PostMessageW(GetParent(btn), WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), (LPARAM)btn);
    return 0;
}

static int do_bmclick(const WCHAR *title, int id)
{
    HWND hwnd = find_win(title, 5000);
    HWND btn;
    if (!hwnd) return 1;
    btn = find_ctrl_recursive(hwnd, id);
    if (!btn) return 2;
    SendMessageW(btn, BM_CLICK, 0, 0);
    return 0;
}

struct count_win_ctx
{
    const WCHAR *title;
    int count;
};

static BOOL CALLBACK enum_count_win(HWND hwnd, LPARAM lparam)
{
    struct count_win_ctx *c = (struct count_win_ctx *)lparam;
    WCHAR buf[256] = L"";
    if (!IsWindowVisible(hwnd)) return TRUE;
    GetWindowTextW(hwnd, buf, ARRAYSIZE(buf));
    if (!wcscmp(buf, c->title))
        c->count++;
    return TRUE;
}

static int do_apart(const WCHAR *title, const WCHAR *title2)
{
    HWND one = find_win(title, 5000), two = find_win(title2, 5000);
    RECT rc, rc2, both;

    if (!one || !two || !IsWindowVisible(one) || !IsWindowVisible(two)) { printf("apart=missing\n"); return 1; }
    GetWindowRect(one, &rc);
    GetWindowRect(two, &rc2);
    printf("apart=%d (%ld,%ld)-(%ld,%ld) (%ld,%ld)-(%ld,%ld)\n", !IntersectRect(&both, &rc, &rc2), rc.left, rc.top, rc.right,
           rc.bottom, rc2.left, rc2.top, rc2.right, rc2.bottom);
    return 0;
}

static int do_countwin(const WCHAR *title)
{
    struct count_win_ctx c = { title, 0 };
    EnumWindows(enum_count_win, (LPARAM)&c);
    printf("win.count=%d\n", c.count);
    return 0;
}

static int do_sentences(void)
{
    static const char *const actions[] = { "check", "download", "install", "cancel", "settings" };
    int i;
    for (i = 0; i < (int)ARRAYSIZE(actions); i++)
    {
        char lbl[64];
        snprintf(lbl, sizeof(lbl), "sent.denied.%s", actions[i]);
        print_utf8(lbl, wex_update_action_error_sentence(ERROR_ACCESS_DENIED, actions[i]));
        snprintf(lbl, sizeof(lbl), "sent.invalid.%s", actions[i]);
        print_utf8(lbl, wex_update_action_error_sentence(ERROR_INVALID_PARAMETER, actions[i]));
    }
    return 0;
}

static HWND find_tray_toolbar(void)
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);
    HWND notify, syspager;
    if (!tray) return NULL;
    notify = FindWindowExW(tray, NULL, L"TrayNotifyWnd", NULL);
    if (!notify) return NULL;
    syspager = FindWindowExW(notify, NULL, L"SysPager", NULL);
    if (syspager)
    {
        HWND tb = FindWindowExW(syspager, NULL, L"ToolbarWindow32", NULL);
        if (tb) return tb;
    }
    return FindWindowExW(notify, NULL, L"ToolbarWindow32", NULL);
}

static int do_traycheck(int wait_ms)
{
    HWND ut = FindWindowW(L"Update Tray Window", NULL);
    HWND tb;
    DWORD start = GetTickCount();
    int found_btn = 0, total_btns = 0;

    printf("tray.update_wnd=%d\n", ut ? 1 : 0);
    do
    {
        tb = find_tray_toolbar();
        if (tb)
        {
            DWORD pid = 0;
            total_btns = (int)SendMessageW(tb, TB_BUTTONCOUNT, 0, 0);
            GetWindowThreadProcessId(tb, &pid);
            HANDLE proc = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, pid);
            if (proc)
            {
                void *mem = VirtualAllocEx(proc, NULL, 512, MEM_COMMIT, PAGE_READWRITE);
                if (mem)
                {
                    for (int i = 0; i < total_btns; i++)
                    {
                        TBBUTTON btn = {0};
                        SendMessageW(tb, TB_GETBUTTON, i, (LPARAM)mem);
                        ReadProcessMemory(proc, mem, &btn, sizeof(btn), NULL);
                        WCHAR tip[200] = L"";
                        int len = (int)SendMessageW(tb, TB_GETBUTTONTEXTW, btn.idCommand, (LPARAM)mem);
                        if (len > 0 && len < 190)
                            ReadProcessMemory(proc, mem, tip, (len + 1) * sizeof(WCHAR), NULL);
                        if (tip[0])
                        {
                            char lbl[64];
                            snprintf(lbl, sizeof(lbl), "tray.btn[%d].text", i);
                            print_utf8(lbl, tip);
                            if (wcsstr(tip, L"update") || wcsstr(tip, L"Update"))
                                found_btn = 1;
                        }
                    }
                    VirtualFreeEx(proc, mem, 0, MEM_RELEASE);
                }
                CloseHandle(proc);
            }
        }
        if (found_btn || wait_ms <= 0) break;
        Sleep(200);
    } while ((int)(GetTickCount() - start) < wait_ms);

    printf("tray.buttons=%d\n", total_btns);
    printf("tray.update_icon=%d\n", found_btn);
    /* Also dump LastBalloonDay from HKCU */
    {
        HKEY key;
        DWORD day = 0, sz = sizeof(day), type = 0;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\WineExplorer\\WindowsUpdate", 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
        {
            RegQueryValueExW(key, L"LastBalloonDay", NULL, &type, (BYTE *)&day, &sz);
            RegCloseKey(key);
        }
        printf("tray.last_balloon_day=%lu\n", (unsigned long)day);
    }
    return 0;
}

static int do_trayclick(void)
{
    HWND ut = FindWindowW(L"Update Tray Window", NULL);
    if (!ut) { printf("trayclick.error=no_window\n"); return 1; }
    PostMessageW(ut, WM_APP + 230, 1004, WM_LBUTTONUP);
    return 0;
}

static int do_traydblclick(void)
{
    HWND ut = FindWindowW(L"Update Tray Window", NULL);
    if (!ut) { printf("traydblclick.error=no_window\n"); return 1; }
    PostMessageW(ut, WM_APP + 230, 1004, WM_LBUTTONDBLCLK);
    PostMessageW(ut, WM_APP + 230, 1004, WM_LBUTTONUP);
    return 0;
}

static int do_trayping(void)
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);
    DWORD_PTR res = 0;
    DWORD t0, dt;
    if (!tray) { printf("trayping.error=no_taskbar\n"); return 1; }
    t0 = GetTickCount();
    BOOL ok = SendMessageTimeoutW(tray, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 100, &res);
    dt = GetTickCount() - t0;
    printf("trayping.ok=%d ms=%lu\n", ok ? 1 : 0, (unsigned long)dt);
    return (ok && dt <= 100) ? 0 : 1;
}

static int do_trayquit(void)
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);
    DWORD pid = 0, tid = 0, t0, dt;
    HANDLE proc;
    if (!tray) { printf("trayquit.error=no_taskbar\n"); return 1; }
    tid = GetWindowThreadProcessId(tray, &pid);
    proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
    t0 = GetTickCount();
    PostThreadMessageW(tid, WM_QUIT, 0, 0);
    if (proc)
    {
        DWORD w = WaitForSingleObject(proc, 3000);
        dt = GetTickCount() - t0;
        CloseHandle(proc);
        printf("trayquit.wait=%lu ms=%lu\n", (unsigned long)w, (unsigned long)dt);
        return (w == WAIT_OBJECT_0 && dt <= 3000) ? 0 : 1;
    }
    printf("trayquit.error=no_proc\n");
    return 1;
}

static WCHAR hold_how;

static void hold_forever(void)
{
    MSG m;

    while (GetMessageW(&m, NULL, 0, 0) > 0) DispatchMessageW(&m);
}

static LRESULT CALLBACK hold_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_QUERYENDSESSION)
    {
        DWORD start = GetTickCount();
        MSG m;

        printf("hold.asked\n");
        fflush(stdout);
        if (hold_how == L'h') Sleep(INFINITE);
        if (hold_how == L'd') hold_forever();
        if (hold_how == L'q') MessageBoxW(hwnd, L"Do you want to save the changes?", L"Save changes", MB_YESNOCANCEL);
        while (hold_how == L's' && GetTickCount() - start < 8000)
        {
            /* as a program does that shows "Do you want to save the changes?" */
            MsgWaitForMultipleObjects(0, NULL, FALSE, 100, QS_ALLINPUT);
            while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        }
        printf("hold.answer=%d\n", hold_how == L'r' || hold_how == L'e');
        fflush(stdout);
        return hold_how == L'r' || hold_how == L'e';
    }
    if (msg == WM_ENDSESSION)
    {
        printf("hold.end=%d\n", (int)wparam);
        fflush(stdout);
        if (hold_how == L'e') hold_forever();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static int do_hold(const WCHAR *how)
{
    WNDCLASSW wc = { 0 };
    MSG m;

    hold_how = !wcscmp(how, L"ready") ? L'r' : !wcscmp(how, L"slow") ? L's' : !wcscmp(how, L"hung") ? L'h' :
               !wcscmp(how, L"deaf") ? L'd' : !wcscmp(how, L"question") ? L'q' : !wcscmp(how, L"enddeaf") ? L'e' : L'n';
    wc.lpfnWndProc = hold_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"WexUnsavedText";
    RegisterClassW(&wc);
    CreateWindowW(wc.lpszClassName, L"Unsaved text", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 600, 500, 300, 150, NULL, NULL,
                  wc.hInstance, NULL);
    while (GetMessageW(&m, NULL, 0, 0) > 0) DispatchMessageW(&m);
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    if (argc < 2) return 2;
    if (!wcscmp(argv[1], L"api"))
        return do_api();
    if (!wcscmp(argv[1], L"inspect") && argc >= 3)
        return do_inspect(argv[2], argc >= 4 ? _wtoi(argv[3]) : 5000);
    if (!wcscmp(argv[1], L"resize") && argc >= 5)
        return do_resize(argv[2], _wtoi(argv[3]), _wtoi(argv[4]));
    if (!wcscmp(argv[1], L"click") && argc >= 4)
        return do_click(argv[2], _wtoi(argv[3]));
    if (!wcscmp(argv[1], L"bmclick") && argc >= 4)
        return do_bmclick(argv[2], _wtoi(argv[3]));
    if (!wcscmp(argv[1], L"countwin") && argc >= 3)
        return do_countwin(argv[2]);
    if (!wcscmp(argv[1], L"apart") && argc >= 4)
        return do_apart(argv[2], argv[3]);
    if (!wcscmp(argv[1], L"hold") && argc >= 3)
        return do_hold(argv[2]);
    if (!wcscmp(argv[1], L"sentences"))
        return do_sentences();
    if (!wcscmp(argv[1], L"traycheck"))
        return do_traycheck(argc >= 3 ? _wtoi(argv[2]) : 0);
    if (!wcscmp(argv[1], L"trayclick"))
        return do_trayclick();
    if (!wcscmp(argv[1], L"traydblclick"))
        return do_traydblclick();
    if (!wcscmp(argv[1], L"trayping"))
        return do_trayping();
    if (!wcscmp(argv[1], L"trayquit"))
        return do_trayquit();
    return 2;
}
