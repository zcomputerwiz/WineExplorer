/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Test probe for Item 1: folder (and multi-selection) General properties page.
 * Usage: folder-size-probe.exe [--wait MS] [--close-ms MS] [--out FILE] PATH [PATH...]
 * Opens the Shell context menu "properties" dialog for PATH(s), measures time
 * until the dialog opens, reads the General page controls (size, size on disk,
 * contains, type, location), and closes it.
 */
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) ARRAYSIZE(x)
#endif

#define IDC_FPROP_PATH       13001
#define IDC_FPROP_TYPE       13003
#define IDC_FPROP_LOCATION   13009
#define IDC_FPROP_SIZE       13011
#define IDC_FPROP_SIZEONDISK 13023
#define IDC_FPROP_CONTAINS   13025

struct watcher_ctx
{
    DWORD wait_ms;
    DWORD close_ms;
    ULONGLONG start_tick;
    ULONGLONG open_tick;
    ULONGLONG close_start_tick;
    ULONGLONG close_end_tick;
    BOOL saw_dialog;
    BOOL saw_page;
    WCHAR title[256];
    WCHAR name[512];
    WCHAR type[256];
    WCHAR location[512];
    WCHAR size[256];
    WCHAR size_on_disk[256];
    WCHAR contains[256];
    int samples;
    int changes;
    HWND sheet_hwnd;
    HWND page_hwnd;
    volatile LONG done;
    FILE *log;
};

static BOOL CALLBACK find_page_cb(HWND hwnd, LPARAM lparam)
{
    HWND *out = (HWND *)lparam;
    if (GetDlgItem(hwnd, IDC_FPROP_SIZE))
    {
        *out = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND find_properties_sheet(DWORD pid)
{
    HWND hwnd = NULL;
    while ((hwnd = FindWindowExW(NULL, hwnd, L"#32770", NULL)) != NULL)
    {
        DWORD wpid = 0;
        GetWindowThreadProcessId(hwnd, &wpid);
        if (wpid == pid)
        {
            HWND page = NULL;
            EnumChildWindows(hwnd, find_page_cb, (LPARAM)&page);
            if (page) return hwnd;
        }
    }
    return NULL;
}

static void read_text(HWND page, int id, WCHAR *buf, DWORD len)
{
    buf[0] = 0;
    if (GetDlgItem(page, id))
        GetDlgItemTextW(page, id, buf, len);
}

static void emit(FILE *fp, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fflush(stdout);
    if (fp)
    {
        va_start(ap, fmt);
        vfprintf(fp, fmt, ap);
        va_end(ap);
        fflush(fp);
    }
}

static DWORD WINAPI watcher_thread(LPVOID param)
{
    struct watcher_ctx *ctx = param;
    DWORD pid = GetCurrentProcessId();
    ULONGLONG deadline = ctx->start_tick + ctx->wait_ms + 30000;
    WCHAR prev_size[256] = {0};
    ULONGLONG stable_since = 0;

    while (GetTickCount64() < deadline)
    {
        HWND sheet = find_properties_sheet(pid);
        if (sheet)
        {
            HWND page = NULL;
            EnumChildWindows(sheet, find_page_cb, (LPARAM)&page);
            if (page)
            {
                ctx->open_tick = GetTickCount64();
                ctx->sheet_hwnd = sheet;
                ctx->page_hwnd = page;
                ctx->saw_dialog = TRUE;
                ctx->saw_page = TRUE;
                GetWindowTextW(sheet, ctx->title, ARRAY_SIZE(ctx->title));
                break;
            }
        }
        Sleep(1);
    }

    if (!ctx->saw_page)
    {
        emit(ctx->log, "ERROR: properties dialog not found\n");
        ctx->done = 1;
        return 1;
    }

    emit(ctx->log, "OPEN_MS=%I64u\n", ctx->open_tick - ctx->start_tick);
    emit(ctx->log, "TITLE=%ls\n", ctx->title);

    if (ctx->close_ms > 0)
    {
        Sleep(ctx->close_ms);
        read_text(ctx->page_hwnd, IDC_FPROP_SIZE, ctx->size, ARRAY_SIZE(ctx->size));
        read_text(ctx->page_hwnd, IDC_FPROP_CONTAINS, ctx->contains, ARRAY_SIZE(ctx->contains));
        emit(ctx->log, "EARLY_SIZE=%ls\n", ctx->size);
        emit(ctx->log, "EARLY_CONTAINS=%ls\n", ctx->contains);
        ctx->close_start_tick = GetTickCount64();
        PostMessageW(ctx->sheet_hwnd, WM_COMMAND, IDCANCEL, 0);
        ctx->done = 1;
        return 0;
    }

    stable_since = GetTickCount64();
    while (GetTickCount64() - ctx->open_tick < ctx->wait_ms)
    {
        if (!IsWindow(ctx->page_hwnd)) break;
        read_text(ctx->page_hwnd, IDC_FPROP_SIZE, ctx->size, ARRAY_SIZE(ctx->size));
        ctx->samples++;
        if (wcscmp(ctx->size, prev_size) != 0)
        {
            if (prev_size[0] != 0) ctx->changes++;
            lstrcpyW(prev_size, ctx->size);
            stable_since = GetTickCount64();
        }
        /* Wait at least 500ms, and stop early if unchanged for 2000ms after we have non-empty value */
        if (GetTickCount64() - ctx->open_tick >= 500 &&
            ctx->size[0] != 0 &&
            GetTickCount64() - stable_since >= 2000)
            break;
        Sleep(25);
    }

    if (IsWindow(ctx->page_hwnd))
    {
        read_text(ctx->page_hwnd, IDC_FPROP_PATH, ctx->name, ARRAY_SIZE(ctx->name));
        read_text(ctx->page_hwnd, IDC_FPROP_TYPE, ctx->type, ARRAY_SIZE(ctx->type));
        read_text(ctx->page_hwnd, IDC_FPROP_LOCATION, ctx->location, ARRAY_SIZE(ctx->location));
        read_text(ctx->page_hwnd, IDC_FPROP_SIZE, ctx->size, ARRAY_SIZE(ctx->size));
        read_text(ctx->page_hwnd, IDC_FPROP_SIZEONDISK, ctx->size_on_disk, ARRAY_SIZE(ctx->size_on_disk));
        read_text(ctx->page_hwnd, IDC_FPROP_CONTAINS, ctx->contains, ARRAY_SIZE(ctx->contains));
        emit(ctx->log, "NAME=%ls\n", ctx->name);
        emit(ctx->log, "TYPE=%ls\n", ctx->type);
        emit(ctx->log, "LOCATION=%ls\n", ctx->location);
        emit(ctx->log, "SIZE=%ls\n", ctx->size);
        emit(ctx->log, "SIZEONDISK=%ls\n", ctx->size_on_disk);
        emit(ctx->log, "CONTAINS=%ls\n", ctx->contains);
        emit(ctx->log, "SAMPLES=%d CHANGES=%d\n", ctx->samples, ctx->changes);
        emit(ctx->log, "HAS_SIZEONDISK=%d HAS_CONTAINS=%d\n",
             GetDlgItem(ctx->page_hwnd, IDC_FPROP_SIZEONDISK) != NULL,
             GetDlgItem(ctx->page_hwnd, IDC_FPROP_CONTAINS) != NULL);
    }

    ctx->close_start_tick = GetTickCount64();
    PostMessageW(ctx->sheet_hwnd, WM_COMMAND, IDCANCEL, 0);
    ctx->done = 1;
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    DWORD wait_ms = 10000, close_ms = 0;
    const WCHAR *out_path = NULL;
    int first_path = -1;
    int count = 0;
    WCHAR parent_dir[MAX_PATH];
    IShellFolder *desktop = NULL, *parent = NULL;
    LPITEMIDLIST parent_pidl = NULL;
    LPCITEMIDLIST *child_pidls = NULL;
    LPITEMIDLIST *full_pidls = NULL;
    IContextMenu *cm = NULL;
    CMINVOKECOMMANDINFO ici = {0};
    struct watcher_ctx ctx = {0};
    HANDLE thread;
    HRESULT hr;
    int i;

    for (i = 1; i < argc; i++)
    {
        if (!wcscmp(argv[i], L"--wait") && i + 1 < argc)
            wait_ms = wcstoul(argv[++i], NULL, 10);
        else if (!wcscmp(argv[i], L"--close-ms") && i + 1 < argc)
            close_ms = wcstoul(argv[++i], NULL, 10);
        else if (!wcscmp(argv[i], L"--out") && i + 1 < argc)
            out_path = argv[++i];
        else
        {
            first_path = i;
            break;
        }
    }

    if (first_path < 0)
    {
        fprintf(stderr, "Usage: folder-size-probe.exe [--wait MS] [--close-ms MS] [--out FILE] PATH [PATH...]\n");
        return 2;
    }

    count = argc - first_path;
    if (out_path)
        ctx.log = _wfopen(out_path, L"w");

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    hr = SHGetDesktopFolder(&desktop);
    if (FAILED(hr))
    {
        emit(ctx.log, "ERROR: SHGetDesktopFolder failed 0x%08lx\n", hr);
        return 1;
    }

    lstrcpynW(parent_dir, argv[first_path], ARRAY_SIZE(parent_dir));
    PathRemoveBackslashW(parent_dir);
    PathRemoveFileSpecW(parent_dir);
    PathAddBackslashW(parent_dir);

    hr = IShellFolder_ParseDisplayName(desktop, NULL, NULL, parent_dir, NULL, &parent_pidl, NULL);
    if (FAILED(hr))
    {
        emit(ctx.log, "ERROR: ParseDisplayName(parent=%ls) failed 0x%08lx\n", parent_dir, hr);
        return 1;
    }

    hr = IShellFolder_BindToObject(desktop, parent_pidl, NULL, &IID_IShellFolder, (void **)&parent);
    if (FAILED(hr))
    {
        emit(ctx.log, "ERROR: BindToObject failed 0x%08lx\n", hr);
        return 1;
    }

    full_pidls = calloc(count, sizeof(*full_pidls));
    child_pidls = calloc(count, sizeof(*child_pidls));
    for (i = 0; i < count; i++)
    {
        WCHAR full[MAX_PATH];
        GetFullPathNameW(argv[first_path + i], ARRAY_SIZE(full), full, NULL);
        PathRemoveBackslashW(full);
        hr = IShellFolder_ParseDisplayName(desktop, NULL, NULL, full, NULL, &full_pidls[i], NULL);
        if (FAILED(hr))
        {
            emit(ctx.log, "ERROR: ParseDisplayName(%ls) failed 0x%08lx\n", full, hr);
            return 1;
        }
        child_pidls[i] = ILFindLastID(full_pidls[i]);
    }

    hr = IShellFolder_GetUIObjectOf(parent, NULL, count, child_pidls, &IID_IContextMenu, NULL, (void **)&cm);
    if (FAILED(hr))
    {
        emit(ctx.log, "ERROR: GetUIObjectOf(IContextMenu) failed 0x%08lx\n", hr);
        return 1;
    }

    ctx.wait_ms = wait_ms;
    ctx.close_ms = close_ms;
    ctx.start_tick = GetTickCount64();
    thread = CreateThread(NULL, 0, watcher_thread, &ctx, 0, NULL);

    ici.cbSize = sizeof(ici);
    ici.lpVerb = "properties";
    ici.nShow = SW_SHOW;
    hr = IContextMenu_InvokeCommand(cm, &ici);
    ctx.close_end_tick = GetTickCount64();

    WaitForSingleObject(thread, 15000);
    CloseHandle(thread);

    emit(ctx.log, "INVOKE_HR=0x%08lx\n", hr);
    if (ctx.close_start_tick)
        emit(ctx.log, "CLOSE_MS=%I64u\n", ctx.close_end_tick - ctx.close_start_tick);
    emit(ctx.log, "ARCH=%u\n", (unsigned)(sizeof(void *) * 8));

    IContextMenu_Release(cm);
    for (i = 0; i < count; i++) ILFree(full_pidls[i]);
    free(full_pidls);
    free(child_pidls);
    ILFree(parent_pidl);
    IShellFolder_Release(parent);
    IShellFolder_Release(desktop);
    CoUninitialize();
    if (ctx.log) fclose(ctx.log);
    return ctx.saw_page ? 0 : 1;
}
