/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Test probe for Item 2: drive General properties page.
 * Usage: drive-props-probe.exe [--wait MS] [--bmp FILE] DRIVE_ROOT
 * Opens My Computer's context menu "properties" dialog for DRIVE_ROOT (e.g. C:\),
 * measures open time, reads every control on the General page, optionally saves
 * a BMP screenshot of the dialog sheet, and closes it.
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

#define IDC_DPROP_ICON          13100
#define IDC_DPROP_LABEL         13101
#define IDC_DPROP_TYPE          13102
#define IDC_DPROP_FS            13103
#define IDC_DPROP_USED_BYTES    13104
#define IDC_DPROP_USED_SHORT    13105
#define IDC_DPROP_FREE_BYTES    13106
#define IDC_DPROP_FREE_SHORT    13107
#define IDC_DPROP_TOTAL_BYTES   13108
#define IDC_DPROP_TOTAL_SHORT   13109
#define IDC_DPROP_PIE           13110
#define IDC_DPROP_LETTER        13111
#define IDC_DPROP_CLEANUP       13112
#define IDC_DPROP_COMPRESS      13113
#define IDC_DPROP_INDEX         13114

struct ctx
{
    DWORD wait_ms;
    const WCHAR *bmp_path;
    ULONGLONG start_tick;
    BOOL saw_page;
    volatile LONG invoke_done;
};

static BOOL CALLBACK find_page_cb(HWND hwnd, LPARAM lparam)
{
    HWND *out = (HWND *)lparam;
    if (GetDlgItem(hwnd, IDC_DPROP_PIE) || GetDlgItem(hwnd, IDC_DPROP_LABEL) || GetDlgItem(hwnd, 13011))
    {
        *out = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND find_sheet(DWORD pid, HWND *out_page)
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
            if (page)
            {
                *out_page = page;
                return hwnd;
            }
        }
    }
    return NULL;
}

static BOOL save_window_bmp(HWND hwnd, const WCHAR *path)
{
    RECT rc;
    int w, h;
    HDC wdc, mdc;
    HBITMAP bmp, old;
    BITMAPINFO bi = {0};
    DWORD img_size;
    BYTE *bits;
    HANDLE hf;
    BITMAPFILEHEADER bfh = {0};
    DWORD written;

    UpdateWindow(hwnd);
    GetWindowRect(hwnd, &rc);
    w = rc.right - rc.left;
    h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return FALSE;

    wdc = GetWindowDC(hwnd);
    mdc = CreateCompatibleDC(wdc);
    bmp = CreateCompatibleBitmap(wdc, w, h);
    old = SelectObject(mdc, bmp);
    if (!PrintWindow(hwnd, mdc, 0))
        BitBlt(mdc, 0, 0, w, h, wdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old);

    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 24;
    bi.bmiHeader.biCompression = BI_RGB;
    img_size = ((w * 3 + 3) & ~3) * h;
    bits = calloc(1, img_size);
    GetDIBits(mdc, bmp, 0, h, bits, &bi, DIB_RGB_COLORS);

    hf = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf != INVALID_HANDLE_VALUE)
    {
        bfh.bfType = 0x4D42;
        bfh.bfOffBits = sizeof(bfh) + sizeof(bi.bmiHeader);
        bfh.bfSize = bfh.bfOffBits + img_size;
        WriteFile(hf, &bfh, sizeof(bfh), &written, NULL);
        WriteFile(hf, &bi.bmiHeader, sizeof(bi.bmiHeader), &written, NULL);
        WriteFile(hf, bits, img_size, &written, NULL);
        CloseHandle(hf);
    }

    free(bits);
    DeleteObject(bmp);
    DeleteDC(mdc);
    ReleaseDC(hwnd, wdc);
    return hf != INVALID_HANDLE_VALUE;
}

static void dump_ctrl(HWND page, int id, const char *name)
{
    WCHAR buf[256] = {0};
    HWND h = GetDlgItem(page, id);
    if (!h)
    {
        printf("%s=<MISSING>\n", name);
        return;
    }
    GetWindowTextW(h, buf, ARRAY_SIZE(buf));
    printf("%s=%ls (enabled=%d)\n", name, buf, IsWindowEnabled(h));
}

static DWORD WINAPI watcher_thread(LPVOID param)
{
    struct ctx *ctx = param;
    DWORD pid = GetCurrentProcessId();
    ULONGLONG deadline = ctx->start_tick + 10000;
    HWND sheet = NULL, page = NULL;

    while (GetTickCount64() < deadline)
    {
        sheet = find_sheet(pid, &page);
        if (sheet)
        {
            printf("OPEN_MS=%llu\n", (unsigned long long)(GetTickCount64() - ctx->start_tick));
            break;
        }
        if (InterlockedCompareExchange(&ctx->invoke_done, 0, 0))
            break;
        Sleep(1);
    }
    if (!sheet)
    {
        printf("ERROR=no_dialog\n");
        return 1;
    }
    ctx->saw_page = TRUE;

    Sleep(ctx->wait_ms);
    if (IsWindow(sheet))
    {
        WCHAR title[256] = {0};
        HDC dc = GetDC(NULL);
        printf("DPI=%d\n", GetDeviceCaps(dc, LOGPIXELSX));
        ReleaseDC(NULL, dc);
        GetWindowTextW(sheet, title, ARRAY_SIZE(title));
        printf("TITLE=%ls\n", title);
        dump_ctrl(page, IDC_DPROP_LABEL, "LABEL");
        dump_ctrl(page, IDC_DPROP_TYPE, "TYPE");
        dump_ctrl(page, IDC_DPROP_FS, "FS");
        dump_ctrl(page, IDC_DPROP_USED_BYTES, "USED_BYTES");
        dump_ctrl(page, IDC_DPROP_USED_SHORT, "USED_SHORT");
        dump_ctrl(page, IDC_DPROP_FREE_BYTES, "FREE_BYTES");
        dump_ctrl(page, IDC_DPROP_FREE_SHORT, "FREE_SHORT");
        dump_ctrl(page, IDC_DPROP_TOTAL_BYTES, "TOTAL_BYTES");
        dump_ctrl(page, IDC_DPROP_TOTAL_SHORT, "TOTAL_SHORT");
        dump_ctrl(page, IDC_DPROP_LETTER, "LETTER");
        dump_ctrl(page, IDC_DPROP_CLEANUP, "CLEANUP");
        dump_ctrl(page, IDC_DPROP_COMPRESS, "COMPRESS");
        dump_ctrl(page, IDC_DPROP_INDEX, "INDEX");
        printf("HAS_PIE=%d\n", GetDlgItem(page, IDC_DPROP_PIE) != NULL);

        if (ctx->bmp_path)
            printf("BMP_SAVED=%d\n", save_window_bmp(sheet, ctx->bmp_path));

        PostMessageW(sheet, WM_COMMAND, IDCANCEL, 0);
    }
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    struct ctx ctx = { 800, NULL, 0, FALSE };
    const WCHAR *drive = NULL;
    IShellFolder *desktop = NULL, *mycomp = NULL;
    LPITEMIDLIST mc_pidl = NULL, drive_pidl = NULL;
    LPCITEMIDLIST child;
    IContextMenu *cm = NULL;
    CMINVOKECOMMANDINFO ici = {0};
    HANDLE th;
    HRESULT hr;
    int i;

    for (i = 1; i < argc; i++)
    {
        if (!wcscmp(argv[i], L"--wait") && i + 1 < argc)
            ctx.wait_ms = wcstoul(argv[++i], NULL, 10);
        else if (!wcscmp(argv[i], L"--bmp") && i + 1 < argc)
            ctx.bmp_path = argv[++i];
        else if (!wcscmp(argv[i], L"--dpi-aware"))
            SetProcessDPIAware();
        else
            drive = argv[i];
    }
    if (!drive)
    {
        fprintf(stderr, "Usage: drive-props-probe.exe [--wait MS] [--bmp FILE] DRIVE_ROOT\n");
        return 2;
    }

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    SHGetDesktopFolder(&desktop);
    SHGetSpecialFolderLocation(NULL, CSIDL_DRIVES, &mc_pidl);
    IShellFolder_BindToObject(desktop, mc_pidl, NULL, &IID_IShellFolder, (void **)&mycomp);

    hr = IShellFolder_ParseDisplayName(mycomp, NULL, NULL, (LPOLESTR)drive, NULL, &drive_pidl, NULL);
    if (FAILED(hr))
    {
        printf("ERROR=ParseDisplayName 0x%08lx\n", hr);
        return 1;
    }
    child = drive_pidl;
    hr = IShellFolder_GetUIObjectOf(mycomp, NULL, 1, &child, &IID_IContextMenu, NULL, (void **)&cm);
    if (FAILED(hr))
    {
        printf("ERROR=GetUIObjectOf 0x%08lx\n", hr);
        return 1;
    }

    ctx.start_tick = GetTickCount64();
    th = CreateThread(NULL, 0, watcher_thread, &ctx, 0, NULL);

    ici.cbSize = sizeof(ici);
    ici.lpVerb = "properties";
    ici.nShow = SW_SHOW;
    hr = IContextMenu_InvokeCommand(cm, &ici);
    InterlockedExchange(&ctx.invoke_done, 1);
    WaitForSingleObject(th, 15000);
    CloseHandle(th);
    printf("INVOKE_HR=0x%08lx\n", hr);
    printf("ARCH=%u\n", (unsigned)(sizeof(void *) * 8));

    IContextMenu_Release(cm);
    ILFree(drive_pidl);
    ILFree(mc_pidl);
    IShellFolder_Release(mycomp);
    IShellFolder_Release(desktop);
    CoUninitialize();
    return ctx.saw_page ? 0 : 1;
}
