/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#define _WIN32_IE 0x0700
#define _WIN32_WINNT 0x0601
#define NTDDI_VERSION 0x06010000
#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static void log_line(FILE *fp, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(fp, fmt, ap);
    fprintf(fp, "\n");
    fflush(fp);
    va_end(ap);
}

static ULONGLONG now_ms(void)
{
    return GetTickCount64();
}

static int cmd_mklink(int argc, wchar_t **argv)
{
    IShellLinkW *link = NULL;
    IPersistFile *pf = NULL;
    HRESULT hr;
    const wchar_t *lnk_path, *target, *icon_path = NULL;
    int icon_idx = 0;

    if (argc < 4) return 2;
    lnk_path = argv[2];
    target = argv[3];
    if (argc >= 5) icon_path = argv[4];
    if (argc >= 6) icon_idx = _wtoi(argv[5]);

    CoInitialize(NULL);
    hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link);
    if (FAILED(hr)) { printf("CoCreateInstance failed 0x%08lx\n", (unsigned long)hr); return 1; }
    hr = IShellLinkW_SetPath(link, target);
    if (FAILED(hr)) { printf("SetPath failed 0x%08lx\n", (unsigned long)hr); return 1; }
    if (icon_path && icon_path[0] && wcscmp(icon_path, L"-") != 0)
        IShellLinkW_SetIconLocation(link, icon_path, icon_idx);
    hr = IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&pf);
    if (SUCCEEDED(hr))
    {
        hr = IPersistFile_Save(pf, lnk_path, TRUE);
        IPersistFile_Release(pf);
    }
    IShellLinkW_Release(link);
    CoUninitialize();
    if (FAILED(hr)) { printf("Save failed 0x%08lx\n", (unsigned long)hr); return 1; }
    return 0;
}

static HWND find_shell_window(const wchar_t *title_substr)
{
    HWND hwnd = NULL;
    while ((hwnd = FindWindowExW(NULL, hwnd, NULL, NULL)) != NULL)
    {
        wchar_t cls[128] = {0}, title[512] = {0};
        if (!IsWindowVisible(hwnd)) continue;
        GetClassNameW(hwnd, cls, 127);
        GetWindowTextW(hwnd, title, 511);
        if (title_substr && title_substr[0] && !wcsstr(title, title_substr)) continue;
        if (!wcscmp(cls, L"CabinetWClass") || !wcscmp(cls, L"ExploreWClass") || !wcscmp(cls, L"#32770"))
            return hwnd;
    }
    return NULL;
}

static HWND find_descendant(HWND parent, const wchar_t *cls_name)
{
    HWND child = NULL;
    while ((child = FindWindowExW(parent, child, NULL, NULL)) != NULL)
    {
        wchar_t cls[128] = {0};
        GetClassNameW(child, cls, 127);
        if (!wcscmp(cls, cls_name)) return child;
        {
            HWND deeper = find_descendant(child, cls_name);
            if (deeper) return deeper;
        }
    }
    return NULL;
}

static int dump_items_remote(HWND list, FILE *fp, const char *tag)
{
    DWORD pid = 0;
    HANDLE proc;
    int count, i, ok = 0;
    LVITEMW *rem_item = NULL;
    wchar_t *rem_text = NULL;
    SIZE_T text_bytes = MAX_PATH * sizeof(wchar_t);

    count = (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0);
    GetWindowThreadProcessId(list, &pid);
    proc = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, pid);
    if (!proc)
    {
        log_line(fp, "%s count=%d open_process_failed=%lu", tag, count, GetLastError());
        return count;
    }
    rem_item = VirtualAllocEx(proc, NULL, sizeof(LVITEMW), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    rem_text = VirtualAllocEx(proc, NULL, text_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!rem_item || !rem_text)
    {
        log_line(fp, "%s count=%d valloc_failed", tag, count);
        if (rem_item) VirtualFreeEx(proc, rem_item, 0, MEM_RELEASE);
        if (rem_text) VirtualFreeEx(proc, rem_text, 0, MEM_RELEASE);
        CloseHandle(proc);
        return count;
    }
    log_line(fp, "%s count=%d", tag, count);
    for (i = 0; i < count && i < 64; i++)
    {
        LVITEMW loc = {0};
        wchar_t name[MAX_PATH] = {0};
        SIZE_T wr = 0;
        DWORD_PTR res = 0;
        loc.mask = LVIF_TEXT | LVIF_IMAGE;
        loc.iItem = i;
        loc.iSubItem = 0;
        loc.pszText = rem_text;
        loc.cchTextMax = MAX_PATH;
        WriteProcessMemory(proc, rem_item, &loc, sizeof(loc), &wr);
        if (SendMessageTimeoutW(list, LVM_GETITEMW, 0, (LPARAM)rem_item, SMTO_ABORTIFHUNG | SMTO_BLOCK, 200, &res) && res)
        {
            ReadProcessMemory(proc, rem_item, &loc, sizeof(loc), &wr);
            ReadProcessMemory(proc, rem_text, name, text_bytes, &wr);
            log_line(fp, "ITEM %s idx=%d img=%d name=%ls", tag, i, loc.iImage, name);
            ok++;
        }
        else
        {
            log_line(fp, "ITEM %s idx=%d TIMEOUT_OR_FAIL err=%lu", tag, i, GetLastError());
            break;
        }
    }
    VirtualFreeEx(proc, rem_item, 0, MEM_RELEASE);
    VirtualFreeEx(proc, rem_text, 0, MEM_RELEASE);
    CloseHandle(proc);
    return ok;
}

static int ping_window(HWND hwnd, UINT timeout_ms, DWORD *elapsed_out)
{
    DWORD_PTR res = 0;
    ULONGLONG t0 = now_ms();
    LRESULT ok = SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, timeout_ms, &res);
    DWORD dt = (DWORD)(now_ms() - t0);
    if (elapsed_out) *elapsed_out = dt;
    return ok != 0;
}

static int cmd_ping(int argc, wchar_t **argv)
{
    const wchar_t *title = argv[2];
    const wchar_t *logpath = argv[3];
    int duration_ms = argc >= 5 ? _wtoi(argv[4]) : 3000;
    int close_after = argc >= 6 ? _wtoi(argv[5]) : 0;
    FILE *fp = _wfopen(logpath, L"a");
    ULONGLONG t0 = now_ms(), deadline;
    HWND top = NULL, view = NULL, list = NULL;
    int pings = 0, timeouts = 0;
    DWORD max_dt = 0;

    if (!fp) return 2;
    while (now_ms() - t0 < 10000)
    {
        top = find_shell_window(title);
        if (top)
        {
            view = find_descendant(top, L"SHELLDLL_DefView");
            list = view ? find_descendant(view, L"SysListView32") : NULL;
            if (list) break;
        }
        Sleep(25);
    }
    if (!top)
    {
        log_line(fp, "FAIL window not found within 10000ms title=%ls", title);
        fclose(fp);
        return 1;
    }
    if (list)
    {
        RECT rcw = { 40, 40, 960, 620 }, rct = {0}, rcl = {0};
        ShowWindowAsync(top, SW_SHOWNORMAL);
        SetWindowPos(top, HWND_TOP, rcw.left, rcw.top, rcw.right - rcw.left, rcw.bottom - rcw.top,
                     SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS);
        GetWindowRect(top, &rct);
        GetWindowRect(list, &rcl);
        log_line(fp, "RECT top=(%ld,%ld)-(%ld,%ld) list=(%ld,%ld)-(%ld,%ld)",
                 rct.left, rct.top, rct.right, rct.bottom, rcl.left, rcl.top, rcl.right, rcl.bottom);
    }
    {
        DWORD pid = 0, tid = GetWindowThreadProcessId(top, &pid);
        log_line(fp, "FOUND top=%p view=%p list=%p pid=%lu tid=%lu after_ms=%llu",
                 top, view, list, pid, tid, now_ms() - t0);
    }

    /* Separate window startup from hang responsiveness: wait for the window to answer
     * once (up to 1.5s while the gate stays armed) before measuring steady-state WM_NULL. */
    {
        ULONGLONG settle_end = now_ms() + 1500;
        DWORD dt = 0;
        while (now_ms() < settle_end)
        {
            if (ping_window(top, 100, &dt))
            {
                Sleep(250);
                if (ping_window(top, 100, &dt)) break;
            }
            Sleep(50);
        }
        log_line(fp, "SETTLED after_ms=%llu dt=%lu", now_ms() - t0, dt);
    }

    deadline = now_ms() + duration_ms;
    while (now_ms() < deadline)
    {
        DWORD dt = 0;
        int ok = ping_window(top, 100, &dt);
        pings++;
        if (dt > max_dt) max_dt = dt;
        if (!ok || dt > 100)
        {
            timeouts++;
            log_line(fp, "PING_TIMEOUT t=%llu dt=%lu ok=%d err=%lu", now_ms() - t0, dt, ok, GetLastError());
        }
        Sleep(50);
    }
    log_line(fp, "PING_SUMMARY pings=%d timeouts=%d max_dt=%lu", pings, timeouts, max_dt);

    if (list && !close_after)
    {
        DWORD dt = 0;
        if (ping_window(list, 100, &dt))
            dump_items_remote(list, fp, "BEFORE");
        else
            log_line(fp, "BEFORE_DUMP_SKIPPED list_hung dt=%lu", dt);
    }

    if (close_after)
    {
        DWORD pid = 0;
        HANDLE proc = NULL;
        ULONGLONG tc = now_ms();
        DWORD_PTR res = 0;
        GetWindowThreadProcessId(top, &pid);
        proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
        SendMessageTimeoutW(top, WM_CLOSE, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &res);
        if (proc)
        {
            DWORD w = WaitForSingleObject(proc, 3000);
            log_line(fp, "CLOSE_RESULT wait=%lu elapsed_ms=%llu pid=%lu", w, now_ms() - tc, pid);
            CloseHandle(proc);
        }
        else
        {
            log_line(fp, "CLOSE_RESULT no_proc elapsed_ms=%llu pid=%lu", now_ms() - tc, pid);
        }
    }
    fclose(fp);
    return timeouts ? 1 : 0;
}

static int cmd_dump(int argc, wchar_t **argv)
{
    const wchar_t *title = argv[2];
    const wchar_t *logpath = argv[3];
    const char *tag = argc >= 5 ? "AFTER" : "NOW";
    FILE *fp = _wfopen(logpath, L"a");
    HWND top = find_shell_window(title);
    HWND view = top ? find_descendant(top, L"SHELLDLL_DefView") : NULL;
    HWND list = view ? find_descendant(view, L"SysListView32") : NULL;
    char tagbuf[64];

    if (!fp) return 2;
    if (argc >= 5) WideCharToMultiByte(CP_ACP, 0, argv[4], -1, tagbuf, sizeof(tagbuf), NULL, NULL);
    else strcpy(tagbuf, tag);
    if (!list)
    {
        log_line(fp, "FAIL dump no list for %ls", title);
        fclose(fp);
        return 1;
    }
    dump_items_remote(list, fp, tagbuf);
    fclose(fp);
    return 0;
}

static int cmd_open_folder(int argc, wchar_t **argv)
{
    const wchar_t *dir = argv[2];
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"open";
    sei.lpFile = dir;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei))
    {
        printf("ShellExecuteExW failed %lu\n", GetLastError());
        return 1;
    }
    return 0;
}

/* Ping thread for in-process dialog and ExplorerBrowser tests */
struct ping_ctx
{
    HWND hwnd;
    FILE *fp;
    volatile LONG stop;
    int pings;
    int timeouts;
    DWORD max_dt;
    int close_after_ms;
    ULONGLONG start_ms;
    const wchar_t *title_hint;
    const wchar_t *cls_hint;
    HWND found_top;
    HWND found_list;
};

static DWORD WINAPI ping_thread(void *arg)
{
    struct ping_ctx *ctx = arg;
    ULONGLONG deadline = ctx->start_ms + (ctx->close_after_ms > 0 ? ctx->close_after_ms : 60000);
    HWND top = ctx->hwnd;

    while (!top && !ctx->stop && now_ms() - ctx->start_ms < 10000)
    {
        HWND h = NULL;
        while ((h = FindWindowExW(NULL, h, NULL, NULL)) != NULL)
        {
            wchar_t cls[128] = {0}, title[256] = {0};
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid != GetCurrentProcessId() || !IsWindowVisible(h)) continue;
            GetClassNameW(h, cls, 127);
            GetWindowTextW(h, title, 255);
            if (ctx->cls_hint && wcscmp(cls, ctx->cls_hint) != 0) continue;
            if (ctx->title_hint && ctx->title_hint[0] && !wcsstr(title, ctx->title_hint)) continue;
            if (find_descendant(h, L"SysListView32"))
            {
                top = h;
                ctx->found_top = h;
                ctx->found_list = find_descendant(h, L"SysListView32");
                log_line(ctx->fp, "FOUND_INPROC top=%p list=%p cls=%ls title=%ls after_ms=%llu",
                         h, ctx->found_list, cls, title, now_ms() - ctx->start_ms);
                break;
            }
        }
        if (!top) Sleep(25);
    }

    if (!top)
    {
        log_line(ctx->fp, "FAIL_INPROC window not found");
        return 1;
    }

    /* Wait for window startup to settle before arming steady-state WM_NULL check */
    {
        ULONGLONG settle_end = now_ms() + 1500;
        DWORD dt = 0;
        while (!ctx->stop && now_ms() < settle_end)
        {
            if (ping_window(top, 100, &dt))
            {
                Sleep(250);
                if (ping_window(top, 100, &dt)) break;
            }
            Sleep(50);
        }
        log_line(ctx->fp, "SETTLED_INPROC after_ms=%llu dt=%lu", now_ms() - ctx->start_ms, dt);
    }

    while (!ctx->stop && now_ms() < deadline)
    {
        DWORD dt = 0;
        int ok = ping_window(top, 100, &dt);
        ctx->pings++;
        if (dt > ctx->max_dt) ctx->max_dt = dt;
        if (!ok || dt > 100)
        {
            ctx->timeouts++;
            log_line(ctx->fp, "PING_TIMEOUT t=%llu dt=%lu ok=%d err=%lu", now_ms() - ctx->start_ms, dt, ok, GetLastError());
        }
        Sleep(50);
    }
    log_line(ctx->fp, "PING_SUMMARY pings=%d timeouts=%d max_dt=%lu", ctx->pings, ctx->timeouts, ctx->max_dt);
    if (ctx->close_after_ms > 0)
        PostMessageW(top, WM_CLOSE, 0, 0);
    return 0;
}

static int cmd_itemdlg(int argc, wchar_t **argv)
{
    const wchar_t *dir = argv[2];
    const wchar_t *logpath = argv[3];
    int duration_ms = argc >= 5 ? _wtoi(argv[4]) : 2500;
    IFileOpenDialog *dlg = NULL;
    IShellItem *folder = NULL;
    struct ping_ctx ctx = {0};
    HANDLE th = NULL;
    HRESULT hr;

    ctx.fp = _wfopen(logpath, L"a");
    if (!ctx.fp) return 2;
    ctx.start_ms = now_ms();
    ctx.close_after_ms = duration_ms;
    ctx.cls_hint = L"#32770";

    CoInitialize(NULL);
    hr = CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&dlg);
    if (FAILED(hr)) { log_line(ctx.fp, "FAIL CoCreate FileOpenDialog 0x%08lx", hr); fclose(ctx.fp); return 1; }
    hr = SHCreateItemFromParsingName(dir, NULL, &IID_IShellItem, (void **)&folder);
    if (SUCCEEDED(hr))
    {
        IFileOpenDialog_SetFolder(dlg, folder);
        IShellItem_Release(folder);
    }
    th = CreateThread(NULL, 0, ping_thread, &ctx, 0, NULL);
    hr = IFileOpenDialog_Show(dlg, NULL);
    InterlockedExchange(&ctx.stop, 1);
    if (th) { WaitForSingleObject(th, 2000); CloseHandle(th); }
    log_line(ctx.fp, "ITEMDLG_DONE hr=0x%08lx total_ms=%llu timeouts=%d max_dt=%lu",
             hr, now_ms() - ctx.start_ms, ctx.timeouts, ctx.max_dt);
    IFileOpenDialog_Release(dlg);
    CoUninitialize();
    fclose(ctx.fp);
    return ctx.timeouts ? 1 : 0;
}

static LRESULT CALLBACK host_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int cmd_ebrowser(int argc, wchar_t **argv)
{
    const wchar_t *dir = argv[2];
    const wchar_t *logpath = argv[3];
    const wchar_t *nav_dir = argc >= 5 ? argv[4] : NULL;
    int duration_ms = argc >= 6 ? _wtoi(argv[5]) : 2500;
    int nav_at_ms = argc >= 7 ? _wtoi(argv[6]) : 0;
    WNDCLASSW wc = {0};
    HWND hwnd;
    IExplorerBrowser *eb = NULL;
    FOLDERSETTINGS fs = { FVM_DETAILS, 0 };
    RECT rc = { 0, 0, 960, 640 };
    LPITEMIDLIST pidl = NULL, pidl2 = NULL;
    struct ping_ctx ctx = {0};
    HANDLE th = NULL;
    MSG msg;
    HRESULT hr;
    int navigated = 0;

    ctx.fp = _wfopen(logpath, L"a");
    if (!ctx.fp) return 2;
    ctx.start_ms = now_ms();
    ctx.close_after_ms = duration_ms;

    CoInitialize(NULL);
    wc.lpfnWndProc = host_wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"FolderLateHost";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"FolderLateHost", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           40, 40, 980, 680, NULL, NULL, wc.hInstance, NULL);
    GetClientRect(hwnd, &rc);
    hr = CoCreateInstance(&CLSID_ExplorerBrowser, NULL, CLSCTX_INPROC_SERVER, &IID_IExplorerBrowser, (void **)&eb);
    if (FAILED(hr)) { log_line(ctx.fp, "FAIL CoCreate ExplorerBrowser 0x%08lx", hr); return 1; }
    IExplorerBrowser_Initialize(eb, hwnd, &rc, &fs);
    if (argc >= 8 && _wtoi(argv[7]))
        IExplorerBrowser_SetOptions(eb, EBO_SHOWFRAMES);
    ctx.hwnd = hwnd;
    th = CreateThread(NULL, 0, ping_thread, &ctx, 0, NULL);

    log_line(ctx.fp, "EBROWSER_START tid=%lu pid=%lu", GetCurrentThreadId(), GetCurrentProcessId());
    if (SUCCEEDED(SHParseDisplayName(dir, NULL, &pidl, 0, NULL)))
    {
        ULONGLONG tb = now_ms();
        hr = IExplorerBrowser_BrowseToIDList(eb, pidl, SBSP_ABSOLUTE);
        log_line(ctx.fp, "BROWSE1_DONE hr=0x%08lx browse_ms=%llu total_ms=%llu",
                 hr, now_ms() - tb, now_ms() - ctx.start_ms);
        ILFree(pidl);
    }

    if (nav_dir && wcscmp(nav_dir, L"-") != 0)
        SHParseDisplayName(nav_dir, NULL, &pidl2, 0, NULL);

    if (nav_at_ms > 0) SetTimer(hwnd, 1, 100, NULL);

    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (!IsWindow(hwnd)) continue;
        if (pidl2 && navigated == 0 && nav_at_ms > 0 && now_ms() - ctx.start_ms >= (ULONGLONG)nav_at_ms)
        {
            ULONGLONG tb = now_ms();
            navigated = 1;
            hr = IExplorerBrowser_BrowseToIDList(eb, pidl2, SBSP_ABSOLUTE);
            log_line(ctx.fp, "BROWSE2_DONE hr=0x%08lx browse_ms=%llu total_ms=%llu",
                     hr, now_ms() - tb, now_ms() - ctx.start_ms);
        }
        else if (navigated == 1 && nav_at_ms > 0 && now_ms() - ctx.start_ms >= (ULONGLONG)(nav_at_ms + 700))
        {
            LPITEMIDLIST pidl_back = NULL;
            ULONGLONG tb = now_ms();
            navigated = 2;
            if (SUCCEEDED(SHParseDisplayName(dir, NULL, &pidl_back, 0, NULL)))
            {
                hr = IExplorerBrowser_BrowseToIDList(eb, pidl_back, SBSP_ABSOLUTE);
                ILFree(pidl_back);
                log_line(ctx.fp, "BROWSE3_BACK_DONE hr=0x%08lx browse_ms=%llu total_ms=%llu",
                         hr, now_ms() - tb, now_ms() - ctx.start_ms);
            }
        }
    }
    if (pidl2) ILFree(pidl2);
    InterlockedExchange(&ctx.stop, 1);
    if (th) { WaitForSingleObject(th, 2000); CloseHandle(th); }
    IExplorerBrowser_Destroy(eb);
    IExplorerBrowser_Release(eb);
    log_line(ctx.fp, "EBROWSER_EXIT total_ms=%llu timeouts=%d max_dt=%lu",
             now_ms() - ctx.start_ms, ctx.timeouts, ctx.max_dt);
    CoUninitialize();
    fclose(ctx.fp);
    return ctx.timeouts ? 1 : 0;
}

static int cmd_bench(int argc, wchar_t **argv)
{
    const wchar_t *dir = argv[2];
    const wchar_t *logpath = argv[3];
    int view_mode = argc >= 5 ? _wtoi(argv[4]) : FVM_ICON;
    int wait_ms = argc >= 6 ? _wtoi(argv[5]) : 4000;
    WNDCLASSW wc = {0};
    HWND hwnd, view = NULL, list = NULL;
    IExplorerBrowser *eb = NULL;
    IShellView *sv = NULL;
    FOLDERSETTINGS fs = { (UINT)view_mode, 0 };
    RECT rc = { 0, 0, 1000, 700 };
    LPITEMIDLIST pidl = NULL;
    MSG msg;
    FILE *fp = _wfopen(logpath, L"a");
    ULONGLONG t0 = now_ms(), t_browse = 0, t_paint = 0, t_last_change = 0;
    int count = 0, i;
    int *prev_img = NULL;
    HIMAGELIST himl = NULL;

    if (!fp) return 2;
    CoInitialize(NULL);
    wc.lpfnWndProc = host_wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"FolderBenchHost";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"FolderBenchHost", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           20, 20, 1020, 740, NULL, NULL, wc.hInstance, NULL);
    GetClientRect(hwnd, &rc);
    CoCreateInstance(&CLSID_ExplorerBrowser, NULL, CLSCTX_INPROC_SERVER, &IID_IExplorerBrowser, (void **)&eb);
    IExplorerBrowser_Initialize(eb, hwnd, &rc, &fs);
    if (SUCCEEDED(SHParseDisplayName(dir, NULL, &pidl, 0, NULL)))
    {
        IExplorerBrowser_BrowseToIDList(eb, pidl, SBSP_ABSOLUTE);
        ILFree(pidl);
    }
    t_browse = now_ms() - t0;
    if (SUCCEEDED(IExplorerBrowser_GetCurrentView(eb, &IID_IShellView, (void **)&sv)))
    {
        IShellView_GetWindow(sv, &view);
        list = view ? find_descendant(view, L"SysListView32") : NULL;
        IShellView_Release(sv);
    }
    /* Pump until first paint */
    if (list) UpdateWindow(list);
    t_paint = now_ms() - t0;
    count = list ? (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) : 0;
    himl = list ? (HIMAGELIST)SendMessageW(list, LVM_GETIMAGELIST,
            view_mode == FVM_DETAILS || view_mode == FVM_LIST || view_mode == FVM_SMALLICON ? LVSIL_SMALL : LVSIL_NORMAL, 0) : NULL;
    if (count > 0) prev_img = calloc(count, sizeof(int));
    for (i = 0; i < count; i++) prev_img[i] = -1;

    log_line(fp, "BENCH_START view=%d count=%d himl=%p browse_ms=%llu first_paint_ms=%llu",
             view_mode, count, himl, t_browse, t_paint);

    /* Sample like a real folder window:
     * 1) Record first paint (already done via UpdateWindow above).
     * 2) Touch visible items first (at most 60 in Icon view if ListView reports 2000).
     * 3) Pump messages and touch remaining items once in small scroll batches (~40 items).
     * 4) Track only pending app_*.exe items until all 200 custom icons resolve. */
    {
        int *pending = NULL, n_pending = 0, vis_count, next_touch = 0, k;
        ULONGLONG t_first_own = 0, t_last_pic = 0;
        int init_count = himl ? ImageList_GetImageCount(himl) : 0;
        int own_threshold = init_count + 2; /* skip the 1 generic window icon added on first miss */

        vis_count = list ? (int)SendMessageW(list, LVM_GETCOUNTPERPAGE, 0, 0) : 0;
        if (vis_count <= 0 || vis_count > 60) vis_count = 60;
        if (vis_count > count) vis_count = count;
        pending = count > 0 ? calloc(count, sizeof(int)) : NULL;

        /* First ask for visible items only */
        while (next_touch < vis_count)
        {
            wchar_t text[64] = {0};
            LVITEMW it = { .mask = LVIF_IMAGE | LVIF_TEXT, .iItem = next_touch, .iSubItem = 0,
                           .pszText = text, .cchTextMax = 64 };
            if (SendMessageW(list, LVM_GETITEMW, 0, (LPARAM)&it))
            {
                prev_img[next_touch] = it.iImage;
                if (!wcsncmp(text, L"app_", 4))
                    pending[n_pending++] = next_touch;
            }
            next_touch++;
        }
        log_line(fp, "BENCH_VIS t=%llu vis=%d exe_pending=%d init_himl=%d after_vis_himl=%d",
                 now_ms() - t0, vis_count, n_pending, init_count, himl ? ImageList_GetImageCount(himl) : 0);

        while (now_ms() - t0 < (ULONGLONG)wait_ms && (next_touch < count || n_pending > 0))
        {
            int cur_himl, batch_end;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            /* Touch next batch of unseen items once while pumping messages */
            batch_end = next_touch + 40;
            if (batch_end > count) batch_end = count;
            while (next_touch < batch_end)
            {
                wchar_t text[64] = {0};
                LVITEMW it = { .mask = LVIF_IMAGE | LVIF_TEXT, .iItem = next_touch, .iSubItem = 0,
                               .pszText = text, .cchTextMax = 64 };
                if (SendMessageW(list, LVM_GETITEMW, 0, (LPARAM)&it))
                {
                    prev_img[next_touch] = it.iImage;
                    if (!wcsncmp(text, L"app_", 4))
                        pending[n_pending++] = next_touch;
                }
                next_touch++;
            }
            cur_himl = himl ? ImageList_GetImageCount(himl) : 0;
            if (!t_first_own && cur_himl >= own_threshold)
                t_first_own = now_ms() - t0;

            if (next_touch == count && cur_himl >= init_count + 200)
            {
                /* Catch synchronous builds where all 200 custom icons were added during touch */
                if (!t_last_pic) t_last_pic = now_ms() - t0;
                n_pending = 0;
                break;
            }

            /* Poll only the remaining pending .exe items (at most 200, shrinking toward 0). */
            for (k = n_pending - 1; k >= 0; k--)
            {
                int idx = pending[k];
                LVITEMW it = { .mask = LVIF_IMAGE, .iItem = idx, .iSubItem = 0 };
                if (SendMessageW(list, LVM_GETITEMW, 0, (LPARAM)&it) && it.iImage != prev_img[idx])
                {
                    prev_img[idx] = it.iImage;
                    pending[k] = pending[--n_pending];
                    t_last_pic = now_ms() - t0;
                    if (!t_first_own) t_first_own = t_last_pic;
                }
            }
            if (next_touch >= count && n_pending > 0) Sleep(20);
        }
        free(pending);
        t_last_change = t_last_pic;
        log_line(fp, "BENCH_RESULT first_paint_ms=%llu first_own_ms=%llu last_change_ms=%llu remaining=%d himl_count=%d",
                 t_paint, t_first_own, t_last_change, n_pending, himl ? ImageList_GetImageCount(himl) : -1);
    }
    log_line(fp, "BENCH_END count=%d last_change_ms=%llu himl_count=%d",
             count, t_last_change, himl ? ImageList_GetImageCount(himl) : -1);
    free(prev_img);
    IExplorerBrowser_Destroy(eb);
    IExplorerBrowser_Release(eb);
    DestroyWindow(hwnd);
    CoUninitialize();
    fclose(fp);
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 2) return 2;
    if (!wcscmp(argv[1], L"mklink")) return cmd_mklink(argc, argv);
    if (!wcscmp(argv[1], L"ping")) return cmd_ping(argc, argv);
    if (!wcscmp(argv[1], L"dump")) return cmd_dump(argc, argv);
    if (!wcscmp(argv[1], L"open")) return cmd_open_folder(argc, argv);
    if (!wcscmp(argv[1], L"itemdlg")) return cmd_itemdlg(argc, argv);
    if (!wcscmp(argv[1], L"ebrowser")) return cmd_ebrowser(argc, argv);
    if (argc >= 2 && !wcscmp(argv[1], L"bench")) return cmd_bench(argc, argv);
    if (argc >= 2 && !wcscmp(argv[1], L"close"))
    {
        const wchar_t *title = argv[2];
        HWND top = find_shell_window(title);
        DWORD pid = 0;
        HANDLE proc;
        DWORD_PTR res = 0;
        ULONGLONG tc = now_ms();
        FILE *fp = _wfopen(argv[3], L"a");
        if (!fp) return 2;
        if (!top) { log_line(fp, "CLOSE_RESULT no_window"); fclose(fp); return 1; }
        GetWindowThreadProcessId(top, &pid);
        proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
        SendMessageTimeoutW(top, WM_CLOSE, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1000, &res);
        if (proc)
        {
            DWORD w = WaitForSingleObject(proc, 3000);
            log_line(fp, "CLOSE_RESULT wait=%lu elapsed_ms=%llu pid=%lu", w, now_ms() - tc, pid);
            CloseHandle(proc);
            fclose(fp);
            return w == WAIT_OBJECT_0 ? 0 : 1;
        }
        log_line(fp, "CLOSE_RESULT no_proc pid=%lu", pid);
        fclose(fp);
        return 1;
    }
    if (argc >= 2 && !wcscmp(argv[1], L"resize"))
    {
        HWND top = find_shell_window(argv[2]);
        if (top)
        {
            ShowWindowAsync(top, SW_SHOWNORMAL);
            SetWindowPos(top, HWND_TOP, 40, 40, 960, 620, SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS);
        }
        return top ? 0 : 1;
    }
    return 2;
}
