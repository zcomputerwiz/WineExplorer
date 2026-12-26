/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * folder-late-cases.c: focused tests for the pictures of folder windows (B392, rounds 2 and 3).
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
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static void pump_ms(DWORD ms)
{
    ULONGLONG end = GetTickCount64() + ms;
    MSG msg;
    while (GetTickCount64() < end)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(15);
    }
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

static LRESULT CALLBACK host_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_DESTROY) return 0;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int count_threads(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = { sizeof(te) };
    DWORD pid = GetCurrentProcessId();
    int n = 0;

    if (snap == INVALID_HANDLE_VALUE) return -1;
    if (Thread32First(snap, &te))
    {
        do
        {
            if (te.th32OwnerProcessID == pid) n++;
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    return n;
}

/* Sample RGB pixel counts from an image list slot drawn on a white background. */
static void sample_slot_colors(HIMAGELIST himl, int idx, int *red_px, int *green_px, int *blue_px,
                               int *nonwhite_out, DWORD *sample_out)
{
    int cx = 0, cy = 0, x, y, nonwhite = 0;
    BITMAPINFO bi = {0};
    void *bits = NULL;
    HDC hdc;
    HBITMAP bmp, old;
    RECT rc;
    DWORD *px, sample = 0xffffffff;

    *red_px = *green_px = *blue_px = 0;
    if (nonwhite_out) *nonwhite_out = 0;
    if (sample_out) *sample_out = 0xffffffff;
    if (!himl || idx < 0) return;
    if (!ImageList_GetIconSize(himl, &cx, &cy) || cx <= 0 || cy <= 0) return;
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = cx;
    bi.bmiHeader.biHeight = -cy;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    hdc = CreateCompatibleDC(NULL);
    bmp = CreateDIBSection(hdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(hdc); return; }
    old = SelectObject(hdc, bmp);
    rc.left = 0; rc.top = 0; rc.right = cx; rc.bottom = cy;
    FillRect(hdc, &rc, GetStockObject(WHITE_BRUSH));
    ImageList_Draw(himl, idx, hdc, 0, 0, ILD_TRANSPARENT);
    GdiFlush();
    px = bits;
    for (y = 0; y < cy; y++)
    {
        for (x = 0; x < cx; x++)
        {
            DWORD p = px[y * cx + x];
            int r = (p >> 16) & 0xff, g = (p >> 8) & 0xff, b = p & 0xff;
            if ((p & 0xffffff) != 0xffffff) { nonwhite++; if (sample == 0xffffffff) sample = p; }
            if (r > 160 && g < 100 && b < 100) (*red_px)++;
            if (g > 130 && r < 100 && b < 110) (*green_px)++;
            if (b > 160 && r < 100 && g < 100) (*blue_px)++;
        }
    }
    if (nonwhite_out) *nonwhite_out = nonwhite;
    if (sample_out) *sample_out = sample;
    SelectObject(hdc, old);
    DeleteObject(bmp);
    DeleteDC(hdc);
}

static int find_item_by_prefix(HWND list, const wchar_t *prefix, int *img_out)
{
    int count = (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0), i;
    size_t plen = wcslen(prefix);
    for (i = 0; i < count; i++)
    {
        wchar_t text[MAX_PATH] = {0};
        LVITEMW it = { .mask = LVIF_TEXT | LVIF_IMAGE, .iItem = i, .iSubItem = 0, .pszText = text, .cchTextMax = MAX_PATH };
        if (SendMessageW(list, LVM_GETITEMW, 0, (LPARAM)&it) && !wcsnicmp(text, prefix, plen))
        {
            if (img_out) *img_out = it.iImage;
            return i;
        }
    }
    return -1;
}

static HWND open_eb(const wchar_t *dir, UINT view_mode, IExplorerBrowser **eb_out, HWND *hwnd_out, HWND *list_out)
{
    WNDCLASSW wc = {0};
    HWND hwnd, view = NULL, list = NULL;
    IExplorerBrowser *eb = NULL;
    IShellView *sv = NULL;
    FOLDERSETTINGS fs = { view_mode, 0 };
    RECT rc = { 0, 0, 800, 600 };
    LPITEMIDLIST pidl = NULL;

    wc.lpfnWndProc = host_wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"FolderCasesHost";
    RegisterClassW(&wc);

    hwnd = CreateWindowExW(0, wc.lpszClassName, L"FolderCasesHost", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           10, 10, 820, 640, NULL, NULL, wc.hInstance, NULL);
    GetClientRect(hwnd, &rc);
    if (FAILED(CoCreateInstance(&CLSID_ExplorerBrowser, NULL, CLSCTX_INPROC_SERVER, &IID_IExplorerBrowser, (void **)&eb)))
        return NULL;
    IExplorerBrowser_Initialize(eb, hwnd, &rc, &fs);
    if (SUCCEEDED(SHParseDisplayName(dir, NULL, &pidl, 0, NULL)))
    {
        IExplorerBrowser_BrowseToIDList(eb, pidl, SBSP_ABSOLUTE);
        ILFree(pidl);
    }
    if (SUCCEEDED(IExplorerBrowser_GetCurrentView(eb, &IID_IShellView, (void **)&sv)))
    {
        IShellView_GetWindow(sv, &view);
        list = view ? find_descendant(view, L"SysListView32") : NULL;
        IShellView_Release(sv);
    }
    *eb_out = eb;
    *hwnd_out = hwnd;
    *list_out = list;
    return list;
}

static void close_eb(IExplorerBrowser *eb, HWND hwnd)
{
    if (eb) { IExplorerBrowser_Destroy(eb); IExplorerBrowser_Release(eb); }
    if (hwnd) DestroyWindow(hwnd);
}

/* Sample raw icon bitmap RGB pixel counts (used for .lnk icons because stock Wine's
 * SIC_OverlayShortcutImage clears alpha outside the 16x16 arrow on 32-bpp sources). */
static void sample_slot_raw_colors(HIMAGELIST himl, int idx, int *red_px, int *green_px, int *blue_px)
{
    HICON h;
    ICONINFO ii = {0};
    BITMAP bm = {0};
    BITMAPINFO bi = {0};
    DWORD *px = NULL;
    HDC dc;
    int i, n;

    *red_px = *green_px = *blue_px = 0;
    if (!himl || idx < 0) return;
    h = ImageList_GetIcon(himl, idx, ILD_TRANSPARENT);
    if (!h) return;
    if (GetIconInfo(h, &ii) && ii.hbmColor && GetObjectW(ii.hbmColor, sizeof(bm), &bm) &&
        bm.bmWidth > 0 && bm.bmHeight > 0)
    {
        n = bm.bmWidth * bm.bmHeight;
        px = calloc(n, sizeof(DWORD));
        if (px)
        {
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = bm.bmWidth;
            bi.bmiHeader.biHeight = -bm.bmHeight;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            dc = CreateCompatibleDC(NULL);
            if (GetDIBits(dc, ii.hbmColor, 0, bm.bmHeight, px, &bi, DIB_RGB_COLORS))
            {
                for (i = 0; i < n; i++)
                {
                    int r = (px[i] >> 16) & 0xff, g = (px[i] >> 8) & 0xff, b = px[i] & 0xff;
                    if (r > 160 && g < 100 && b < 100) (*red_px)++;
                    if (g > 130 && r < 100 && b < 110) (*green_px)++;
                    if (b > 160 && r < 100 && g < 100) (*blue_px)++;
                }
            }
            DeleteDC(dc);
            free(px);
        }
    }
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    DestroyIcon(h);
}

static int check_item_color_mode(HWND list, int himl_kind, const wchar_t *name, char color, int max_wait_ms, BOOL raw)
{
    HIMAGELIST himl = (HIMAGELIST)SendMessageW(list, LVM_GETIMAGELIST, himl_kind, 0);
    ULONGLONG end = GetTickCount64() + max_wait_ms;
    int r = 0, g = 0, b = 0, img = -1, nw = 0;
    DWORD samp = 0;

    do
    {
        if (find_item_by_prefix(list, name, &img) >= 0)
        {
            if (raw) sample_slot_raw_colors(himl, img, &r, &g, &b);
            else sample_slot_colors(himl, img, &r, &g, &b, &nw, &samp);
            if ((color == 'r' && r >= 20) || (color == 'g' && g >= 20) || (color == 'b' && b >= 20))
            {
                printf("OK item=%ls img=%d rgb=(%d,%d,%d) %s\n", name, img, r, g, b, raw ? "raw" : "draw");
                return 0;
            }
        }
        pump_ms(50);
    } while (GetTickCount64() < end);
    printf("FAIL item=%ls img=%d want=%c rgb=(%d,%d,%d) nw=%d sample=0x%08lx %s\n",
           name, img, color, r, g, b, nw, samp, raw ? "raw" : "draw");
    return 1;
}

static int check_item_color(HWND list, int himl_kind, const wchar_t *name, char color, int max_wait_ms)
{
    return check_item_color_mode(list, himl_kind, name, color, max_wait_ms, FALSE);
}

static int item_image(HWND list, const wchar_t *name)
{
    int img = -1;
    return find_item_by_prefix(list, name, &img) >= 0 ? img : -1;
}

static int check_still_general(HWND list, const wchar_t *name, int general)
{
    int img = item_image(list, name);
    printf("%s item=%ls img=%d general=%d\n", img == general && img >= 0 ? "OK" : "FAIL", name, img, general);
    return img == general && img >= 0 ? 0 : 1;
}

/* Stop (or let go on) every other thread of the process; returns how many. */
static int suspend_other_threads(BOOL suspend)
{
    static DWORD ids[64];
    static int count;
    HANDLE snap, thread;
    THREADENTRY32 te = { sizeof(te) };
    int i, done = 0;

    if (suspend)
    {
        count = 0;
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (Thread32First(snap, &te))
            do
            {
                if (te.th32OwnerProcessID == GetCurrentProcessId() && te.th32ThreadID != GetCurrentThreadId() && count < 64)
                    ids[count++] = te.th32ThreadID;
            } while (Thread32Next(snap, &te));
        CloseHandle(snap);
    }
    for (i = 0; i < count; i++)
    {
        if (!(thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, ids[i]))) continue;
        if ((suspend ? SuspendThread(thread) : ResumeThread(thread)) != ~0u) done++;
        CloseHandle(thread);
    }
    return done;
}

static void write_file(const wchar_t *path, const void *data, DWORD size)
{
    DWORD written;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    if (!WriteFile(file, data, size, &written, NULL)) printf("cannot write %ls\n", path);
    CloseHandle(file);
}

/* a square picture of one color */
static void write_bmp(const wchar_t *path, int side, DWORD color)
{
    DWORD size = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + side * side * 4;
    BYTE *data = calloc(1, size);
    BITMAPFILEHEADER *header = (BITMAPFILEHEADER *)data;
    BITMAPINFOHEADER *info = (BITMAPINFOHEADER *)(header + 1);
    DWORD *pixels = (DWORD *)(info + 1);
    int i;

    header->bfType = 0x4d42;
    header->bfSize = size;
    header->bfOffBits = sizeof(*header) + sizeof(*info);
    info->biSize = sizeof(*info);
    info->biWidth = info->biHeight = side;
    info->biPlanes = 1;
    info->biBitCount = 32;
    for (i = 0; i < side * side; i++) pixels[i] = color;
    write_file(path, data, size);
    free(data);
}

/* Wait until the folder window has taken a file in or out. */
static int wait_for_item(HWND list, const wchar_t *name, BOOL there)
{
    ULONGLONG end = GetTickCount64() + 5000;
    while (GetTickCount64() < end)
    {
        if ((find_item_by_prefix(list, name, NULL) >= 0) == there) return 0;
        pump_ms(30);
    }
    printf("FAIL item=%ls is %s the list\n", name, there ? "not in" : "still in");
    return 1;
}

/* Look at some items after every single message, so that no picture between two is missed. */
struct watched { const wchar_t *name; int general, own; };
static int watch_items(HWND list, const struct watched *items, int count, const wchar_t *wait_name, const char *what)
{
    ULONGLONG start = GetTickCount64(), end = start + 1500, seen = 0;
    int samples = 0, general = 0, i, img;
    MSG msg;

    while (GetTickCount64() < end)
    {
        BOOL got = PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE);
        if (got) DispatchMessageW(&msg);
        else Sleep(5);
        for (i = 0; i < count; i++)
        {
            if (find_item_by_prefix(list, items[i].name, &img) < 0) continue;
            samples++;
            if (img == items[i].general) general++;
        }
        if (wait_name && !seen && find_item_by_prefix(list, wait_name, NULL) >= 0)
        {
            seen = GetTickCount64();
            end = max(end, seen + 1000);
        }
        else if (wait_name && !seen) end = start + 5000;
    }
    i = !general && samples && (!wait_name || seen);
    printf("%s %s: samples=%d general=%d taken=%d\n", i ? "OK" : "FAIL", what, samples, general, !wait_name || seen);
    return !i;
}

/* Ping thread helper for rel-lnk */
struct ping_arg { HWND hwnd; volatile LONG stop; int pings, timeouts; DWORD max_dt; };
static DWORD WINAPI ping_worker(void *p)
{
    struct ping_arg *a = p;
    ULONGLONG start = GetTickCount64();
    while (!a->stop)
    {
        DWORD_PTR res = 0;
        ULONGLONG t0 = GetTickCount64();
        LRESULT ok = SendMessageTimeoutW(a->hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 100, &res);
        DWORD dt = (DWORD)(GetTickCount64() - t0);
        if (dt > a->max_dt) a->max_dt = dt;
        a->pings++;
        if (!ok || dt > 100)
        {
            a->timeouts++;
            printf("PING_TIMEOUT t=%llu dt=%lu\n", GetTickCount64() - start, dt);
        }
        Sleep(40);
    }
    return 0;
}

/* the C declaration of IExtractIconW in the MinGW headers has no IUnknown methods: take the method by its place */
typedef HRESULT (WINAPI *get_icon_location)(void *, UINT, WCHAR *, UINT, int *, UINT *);
struct drive_icon { void *extract; HRESULT async, general; };
static DWORD WINAPI ask_drive_icon(void *arg)
{
    struct drive_icon *icon = arg;
    get_icon_location get = (*(get_icon_location **)icon->extract)[3];
    WCHAR file[MAX_PATH];
    UINT flags;
    int index;

    icon->async = get(icon->extract, GIL_ASYNC, file, MAX_PATH, &index, &flags);
    icon->general = get(icon->extract, GIL_DEFAULTICON, file, MAX_PATH, &index, &flags);
    return 0;
}

/* Usage: cases.exe <case> [args...] */
int wmain(int argc, wchar_t **argv)
{
    const wchar_t *mode;
    int rc = 0;

    if (argc < 2) return 2;
    mode = argv[1];
    CoInitialize(NULL);

    /* Case: healthy-during-hang DIR */
    if (!wcscmp(mode, L"healthy-during-hang") && argc >= 3)
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        int r = 0, g = 0, b = 0, dimg = -1;
        HIMAGELIST himl;
        if (!open_eb(argv[2], FVM_ICON, &eb, &hwnd, &list)) return 2;
        rc |= check_item_color(list, LVSIL_NORMAL, L"healthy_exe", 'g', 4000);
        rc |= check_item_color_mode(list, LVSIL_NORMAL, L"healthy_lnk", 'g', 4000, TRUE);
        himl = (HIMAGELIST)SendMessageW(list, LVM_GETIMAGELIST, LVSIL_NORMAL, 0);
        if (find_item_by_prefix(list, L"dead", &dimg) >= 0)
        {
            sample_slot_raw_colors(himl, dimg, &r, &g, &b);
            if (r >= 20) { printf("FAIL dead item already red during hang\n"); rc = 1; }
            else printf("OK dead item still generic img=%d rgb=(%d,%d,%d)\n", dimg, r, g, b);
        }
        close_eb(eb, hwnd);
    }
    /* Case: same-drive-dead DIR (C:\HealthyDir\sub with dead link to C:\DeadDir\hang) */
    else if (!wcscmp(mode, L"same-drive-dead") && argc >= 3)
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        if (!open_eb(argv[2], FVM_ICON, &eb, &hwnd, &list)) return 2;
        rc |= check_item_color(list, LVSIL_NORMAL, L"good_exe", 'g', 4000);
        close_eb(eb, hwnd);
    }
    /* Case: four-dead DIR GATE2_UNIX_OR_WIN (waits, deletes gate2, expects d2 red while others hung) */
    else if (!wcscmp(mode, L"four-dead") && argc >= 4)
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        HIMAGELIST himl;
        int img = -1, r = 0, g = 0, b = 0;
        if (!open_eb(argv[2], FVM_ICON, &eb, &hwnd, &list)) return 2;
        /* Touch all items so all 4 jobs queue and engage the 4 workers */
        find_item_by_prefix(list, L"d1", &img);
        find_item_by_prefix(list, L"d2", &img);
        find_item_by_prefix(list, L"d3", &img);
        find_item_by_prefix(list, L"d4", &img);
        pump_ms(1200);
        DeleteFileW(argv[3]); /* release only gate 2 (V:\hang) */
        rc |= check_item_color_mode(list, LVSIL_NORMAL, L"d2", 'r', 5000, TRUE);
        himl = (HIMAGELIST)SendMessageW(list, LVM_GETIMAGELIST, LVSIL_NORMAL, 0);
        if (find_item_by_prefix(list, L"d1", &img) >= 0)
        {
            sample_slot_raw_colors(himl, img, &r, &g, &b);
            if (r >= 20) { printf("FAIL d1 unexpectedly resolved while hung\n"); rc = 1; }
            else printf("OK d1 still generic\n");
        }
        close_eb(eb, hwnd);
    }
    /* Case: close-while-results DIR */
    else if (!wcscmp(mode, L"close-race") && argc >= 3)
    {
        int i;
        for (i = 0; i < 10; i++)
        {
            IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
            int img = -1;
            if (!open_eb(argv[2], FVM_ICON, &eb, &hwnd, &list)) return 2;
            find_item_by_prefix(list, L"app_", &img);
            Sleep(5);
            close_eb(eb, hwnd);
        }
        pump_ms(500);
        printf("OK close-race 10 iterations without a crash (nothing else is checked)\n");
    }
    /* Case: special-and-drive (Desktop My Computer = green, Drive C: = red outside system32) */
    else if (!wcscmp(mode, L"special-and-drive"))
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        LPITEMIDLIST pidl = NULL;
        if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_DESKTOP, &pidl)))
        {
            WNDCLASSW wc = {0};
            IExplorerBrowser *eb1 = NULL;
            IShellView *sv = NULL;
            HWND hwnd1, view = NULL, list1 = NULL;
            FOLDERSETTINGS fs = { FVM_ICON, 0 };
            RECT rr = { 0, 0, 800, 600 };
            wc.lpfnWndProc = host_wndproc;
            wc.hInstance = GetModuleHandleW(NULL);
            wc.lpszClassName = L"FolderCasesHost";
            RegisterClassW(&wc);
            hwnd1 = CreateWindowExW(0, wc.lpszClassName, L"DesktopHost", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                    10, 10, 820, 640, NULL, NULL, wc.hInstance, NULL);
            CoCreateInstance(&CLSID_ExplorerBrowser, NULL, CLSCTX_INPROC_SERVER, &IID_IExplorerBrowser, (void **)&eb1);
            IExplorerBrowser_Initialize(eb1, hwnd1, &rr, &fs);
            IExplorerBrowser_BrowseToIDList(eb1, pidl, SBSP_ABSOLUTE);
            if (SUCCEEDED(IExplorerBrowser_GetCurrentView(eb1, &IID_IShellView, (void **)&sv)))
            {
                IShellView_GetWindow(sv, &view);
                list1 = view ? find_descendant(view, L"SysListView32") : NULL;
                IShellView_Release(sv);
            }
            if (list1) rc |= check_item_color(list1, LVSIL_NORMAL, L"My Computer", 'g', 4000);
            else { printf("FAIL no list in Desktop\n"); rc = 1; }
            close_eb(eb1, hwnd1);
            ILFree(pidl);
        }
        if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_DRIVES, &pidl)))
        {
            WNDCLASSW wc = {0};
            IExplorerBrowser *eb2 = NULL;
            IShellView *sv = NULL;
            HWND hwnd2, view = NULL, list2 = NULL;
            FOLDERSETTINGS fs = { FVM_ICON, 0 };
            RECT rr = { 0, 0, 800, 600 };
            wc.lpfnWndProc = host_wndproc;
            wc.hInstance = GetModuleHandleW(NULL);
            wc.lpszClassName = L"FolderCasesHost";
            RegisterClassW(&wc);
            hwnd2 = CreateWindowExW(0, wc.lpszClassName, L"MyComputer", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                    10, 10, 820, 640, NULL, NULL, wc.hInstance, NULL);
            CoCreateInstance(&CLSID_ExplorerBrowser, NULL, CLSCTX_INPROC_SERVER, &IID_IExplorerBrowser, (void **)&eb2);
            IExplorerBrowser_Initialize(eb2, hwnd2, &rr, &fs);
            IExplorerBrowser_BrowseToIDList(eb2, pidl, SBSP_ABSOLUTE);
            if (SUCCEEDED(IExplorerBrowser_GetCurrentView(eb2, &IID_IShellView, (void **)&sv)))
            {
                IShellView_GetWindow(sv, &view);
                list2 = view ? find_descendant(view, L"SysListView32") : NULL;
                IShellView_Release(sv);
            }
            if (list2) rc |= check_item_color(list2, LVSIL_NORMAL, L"Local Disk", 'r', 4000);
            else { printf("FAIL no list in My Computer\n"); rc = 1; }
            close_eb(eb2, hwnd2);
            ILFree(pidl);
        }
    }
    /* Case: thumbnails DIR (C5) */
    else if (!wcscmp(mode, L"thumbnails") && argc >= 3)
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        HIMAGELIST himl;
        int init_lnk_img = -1, cur_lnk_img = -1, r0 = 0, g0 = 0, b0 = 0, r1 = 0, g1 = 0, b1 = 0;
        ULONGLONG end;
        if (!open_eb(argv[2], FVM_THUMBNAIL, &eb, &hwnd, &list)) return 2;
        himl = (HIMAGELIST)SendMessageW(list, LVM_GETIMAGELIST, LVSIL_NORMAL, 0);
        if (find_item_by_prefix(list, L"healthy_lnk", &init_lnk_img) >= 0)
            sample_slot_raw_colors(himl, init_lnk_img, &r0, &g0, &b0);
        rc |= check_item_color(list, LVSIL_NORMAL, L"healthy_exe", 'g', 4000);
        /* Note: DrawIconEx in make_thumbnail writes 0-alpha source pixels if SIC_OverlayShortcutImage
         * cleared alpha on 32-bpp sources; check healthy_exe (non-shortcut) is green and check
         * healthy_lnk thumbnail in case DrawIconEx preserved RGB (informational). */
        end = GetTickCount64() + 1000;
        do
        {
            if (find_item_by_prefix(list, L"healthy_lnk", &cur_lnk_img) >= 0)
            {
                sample_slot_raw_colors(himl, cur_lnk_img, &r1, &g1, &b1);
                if (g1 >= 20) break;
            }
            pump_ms(50);
        } while (GetTickCount64() < end);
        printf("INFO_THUMB_LNK img=%d->%d g=%d->%d\n", init_lnk_img, cur_lnk_img, g0, g1);
        close_eb(eb, hwnd);
    }
    /* Case: idle-exit DIR1 DIR2 (C4) */
    else if (!wcscmp(mode, L"idle-exit") && argc >= 4)
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        int t_before, t_busy, t_after;
        t_before = count_threads();
        if (!open_eb(argv[2], FVM_ICON, &eb, &hwnd, &list)) return 2;
        rc |= check_item_color(list, LVSIL_NORMAL, L"healthy_exe", 'g', 4000);
        t_busy = count_threads();
        close_eb(eb, hwnd);
        pump_ms(32000); /* wait past 30s idle timeout */
        t_after = count_threads();
        printf("THREADS before=%d busy=%d after_idle=%d\n", t_before, t_busy, t_after);
        if (t_busy > t_before && t_after < t_busy)
            printf("OK idle workers exited\n");
        else if (t_after <= t_before)
            printf("OK thread count returned to baseline\n");
        else
        {
            printf("FAIL idle workers did not exit\n");
            rc = 1;
        }
        /* Verify a new job after idle exit still works! */
        if (!open_eb(argv[3], FVM_ICON, &eb, &hwnd, &list)) return 2;
        rc |= check_item_color(list, LVSIL_NORMAL, L"after_idle", 'b', 4000);
        close_eb(eb, hwnd);
    }
    /* Case: rel-lnk DIR GATE (the window answers while the target hangs; then the target's picture comes) */
    else if (!wcscmp(mode, L"rel-lnk") && argc >= 4)
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        struct ping_arg pa = {0};
        HANDLE th;
        WNDCLASSW wc = {0};
        FOLDERSETTINGS fs = { FVM_ICON, 0 };
        RECT rr = { 0, 0, 800, 600 };
        LPITEMIDLIST pidl = NULL;
        wc.lpfnWndProc = host_wndproc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"FolderCasesHost";
        RegisterClassW(&wc);
        hwnd = CreateWindowExW(0, wc.lpszClassName, L"RelLnkHost", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                               10, 10, 820, 640, NULL, NULL, wc.hInstance, NULL);
        CoCreateInstance(&CLSID_ExplorerBrowser, NULL, CLSCTX_INPROC_SERVER, &IID_IExplorerBrowser, (void **)&eb);
        IExplorerBrowser_Initialize(eb, hwnd, &rr, &fs);
        if (SUCCEEDED(SHParseDisplayName(argv[2], NULL, &pidl, 0, NULL)))
        {
            IExplorerBrowser_BrowseToIDList(eb, pidl, SBSP_ABSOLUTE);
            ILFree(pidl);
        }
        pump_ms(300);
        pa.hwnd = hwnd;
        th = CreateThread(NULL, 0, ping_worker, &pa, 0, NULL);
        pump_ms(2000);
        InterlockedExchange(&pa.stop, 1);
        /* go on answering: the last question may be under way */
        while (WaitForSingleObject(th, 0) == WAIT_TIMEOUT) pump_ms(20);
        CloseHandle(th);
        printf("REL_LNK pings=%d timeouts=%d max_dt=%lu\n", pa.pings, pa.timeouts, pa.max_dt);
        if (pa.timeouts) { printf("FAIL rel-lnk UI timed out\n"); rc = 1; }
        else printf("OK rel-lnk UI stayed responsive\n");
        list = find_descendant(hwnd, L"SysListView32");
        DeleteFileW(argv[3]);
        rc |= check_item_color_mode(list, LVSIL_NORMAL, L"rel", 'r', 5000, TRUE);
        close_eb(eb, hwnd);
    }
    /* Case: one-idle ONE_PICTURE_DIR DIR (one idle worker that is slow to wake, a dead link first in the queue:
     * the list is painted from its last item to its first) */
    else if (!wcscmp(mode, L"one-idle") && argc >= 4)
    {
        IExplorerBrowser *eb1 = NULL, *eb2 = NULL; HWND hwnd1 = NULL, hwnd2 = NULL, list1 = NULL, list2 = NULL;
        int general, resumed, count;
        if (!open_eb(argv[2], FVM_ICON, &eb1, &hwnd1, &list1)) return 2;
        /* one picture in the folder starts one worker, which is idle afterwards */
        rc |= check_item_color(list1, LVSIL_NORMAL, L"after_idle", 'b', 4000);
        pump_ms(500);
        /* its wake-up comes only after the window has queued everything */
        count = suspend_other_threads(TRUE);
        if (!open_eb(argv[3], FVM_ICON, &eb2, &hwnd2, &list2)) return 2;
        general = item_image(list2, L"z_dead");
        item_image(list2, L"b_good");
        resumed = suspend_other_threads(FALSE);
        printf("ONE_IDLE suspended=%d resumed=%d\n", count, resumed);
        rc |= check_item_color(list2, LVSIL_NORMAL, L"b_good", 'g', 4000);
        rc |= check_still_general(list2, L"z_dead", general);
        close_eb(eb2, hwnd2);
        close_eb(eb1, hwnd1);
    }
    /* Case: one-server DIR (four links to four shares of one dead server) */
    else if (!wcscmp(mode, L"one-server") && argc >= 3)
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        int general;
        if (!open_eb(argv[2], FVM_ICON, &eb, &hwnd, &list)) return 2;
        general = item_image(list, L"s4");
        rc |= check_item_color(list, LVSIL_NORMAL, L"a_good", 'g', 4000);
        rc |= check_still_general(list, L"s4", general);
        close_eb(eb, hwnd);
    }
    /* Case: no-flash DIR (the folder changes while the pictures of a program and a link are watched) */
    else if (!wcscmp(mode, L"no-flash") && argc >= 3)
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        struct watched w[2] = { { L"healthy_exe" }, { L"healthy_lnk" } };
        wchar_t path[MAX_PATH], path2[MAX_PATH], name[32];
        HANDLE file;
        DWORD written;
        int i;
        if (!open_eb(argv[2], FVM_ICON, &eb, &hwnd, &list)) return 2;
        for (i = 0; i < 2; i++) w[i].general = item_image(list, w[i].name);
        rc |= check_item_color(list, LVSIL_NORMAL, w[0].name, 'g', 4000);
        rc |= check_item_color_mode(list, LVSIL_NORMAL, w[1].name, 'g', 4000, TRUE);
        for (i = 0; i < 2; i++)
        {
            w[i].own = item_image(list, w[i].name);
            printf("WATCH item=%ls general=%d own=%d\n", w[i].name, w[i].general, w[i].own);
            if (w[i].own == w[i].general) { printf("FAIL nothing to tell the pictures apart\n"); rc = 1; }
        }
        for (i = 0; i < 3; i++)
        {
            swprintf(name, ARRAYSIZE(name), L"new_%d", i);   /* the list hides the extension */
            swprintf(path, ARRAYSIZE(path), L"%ls\\%ls.txt", argv[2], name);
            write_file(path, "new", 3);
            rc |= watch_items(list, w, 2, name, "created");
        }
        /* the program grows, as in a download: its data in the list change, its picture stays meanwhile */
        swprintf(path, ARRAYSIZE(path), L"%ls\\healthy_exe.exe", argv[2]);
        file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (!WriteFile(file, "grown", 5, &written, NULL)) { printf("FAIL cannot append\n"); rc = 1; }
        CloseHandle(file);
        rc |= watch_items(list, w, 2, NULL, "grown");
        /* renamed as the shell does it */
        swprintf(path2, ARRAYSIZE(path2), L"%ls\\renamed_exe.exe", argv[2]);
        if (!MoveFileW(path, path2)) { printf("FAIL cannot rename\n"); rc = 1; }
        SHChangeNotify(SHCNE_RENAMEITEM, SHCNF_PATHW | SHCNF_FLUSH, path, path2);
        w[0].name = L"renamed_exe";
        rc |= watch_items(list, w, 2, L"renamed_exe", "renamed");
        rc |= check_item_color(list, LVSIL_NORMAL, L"renamed_exe", 'g', 4000);
        close_eb(eb, hwnd);
    }
    /* Case: thumb-reuse DIR SOURCE_DIR (every item keeps its own thumbnail while others come and go) */
    else if (!wcscmp(mode, L"thumb-reuse") && argc >= 4)
    {
        static const wchar_t *sources[] = { L"blue", L"red", L"green", L"blue" };
        static const char colors[] = "brgb";
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        wchar_t path[MAX_PATH], src[MAX_PATH], name[32], old_name[32] = L"bb_exe";
        HIMAGELIST himl;
        int i, count, pictures;
        swprintf(path, ARRAYSIZE(path), L"%ls\\picture.bmp", argv[2]);
        write_bmp(path, 40, 0xff0000);
        if (!open_eb(argv[2], FVM_THUMBNAIL, &eb, &hwnd, &list)) return 2;
        rc |= check_item_color(list, LVSIL_NORMAL, L"aa_exe", 'g', 4000);
        rc |= check_item_color(list, LVSIL_NORMAL, L"bb_exe", 'r', 4000);
        rc |= check_item_color(list, LVSIL_NORMAL, L"cc_exe", 'b', 4000);
        rc |= check_item_color(list, LVSIL_NORMAL, L"picture", 'r', 4000);
        for (i = 0; i < 4; i++)
        {
            swprintf(path, ARRAYSIZE(path), L"%ls\\%ls.exe", argv[2], old_name);
            if (!DeleteFileW(path)) { printf("FAIL cannot delete %ls\n", path); rc = 1; }
            rc |= wait_for_item(list, old_name, FALSE);
            swprintf(name, ARRAYSIZE(name), L"d%d_exe", i);
            swprintf(path, ARRAYSIZE(path), L"%ls\\%ls.exe", argv[2], name);
            swprintf(src, ARRAYSIZE(src), L"%ls\\%ls.exe", argv[3], sources[i]);
            if (!CopyFileW(src, path, FALSE)) { printf("FAIL cannot copy %ls\n", src); rc = 1; }
            rc |= wait_for_item(list, name, TRUE);
            wcscpy(old_name, name);
            pump_ms(700);
            rc |= check_item_color(list, LVSIL_NORMAL, name, colors[i], 2000);
            rc |= check_item_color(list, LVSIL_NORMAL, L"aa_exe", 'g', 1000);
            rc |= check_item_color(list, LVSIL_NORMAL, L"cc_exe", 'b', 1000);
            rc |= check_item_color(list, LVSIL_NORMAL, L"picture", 'r', 1000);
        }
        /* another picture in the same file */
        swprintf(path, ARRAYSIZE(path), L"%ls\\picture.bmp", argv[2]);
        write_bmp(path, 48, 0x0000ff);
        rc |= check_item_color(list, LVSIL_NORMAL, L"picture", 'b', 4000);
        himl = (HIMAGELIST)SendMessageW(list, LVM_GETIMAGELIST, LVSIL_NORMAL, 0);
        count = (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0);
        pictures = ImageList_GetImageCount(himl);
        printf("%s thumbnails=%d items=%d\n", pictures > count + 1 ? "FAIL" : "OK", pictures, count);
        if (pictures > count + 1) rc = 1;
        close_eb(eb, hwnd);
    }
    /* Case: reopen DIR (a program whose picture is in the cache has it at once) */
    else if (!wcscmp(mode, L"reopen") && argc >= 3)
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        if (!open_eb(argv[2], FVM_ICON, &eb, &hwnd, &list)) return 2;
        rc |= check_item_color(list, LVSIL_NORMAL, L"healthy_exe", 'g', 4000);
        close_eb(eb, hwnd);
        if (!open_eb(argv[2], FVM_ICON, &eb, &hwnd, &list)) return 2;
        rc |= check_item_color(list, LVSIL_NORMAL, L"healthy_exe", 'g', 0);
        close_eb(eb, hwnd);
    }
    /* Case: link-to-link DIR (a link to a link is not followed) */
    else if (!wcscmp(mode, L"link-to-link") && argc >= 3)
    {
        IExplorerBrowser *eb = NULL; HWND hwnd = NULL, list = NULL;
        int general;
        if (!open_eb(argv[2], FVM_ICON, &eb, &hwnd, &list)) return 2;
        general = item_image(list, L"a_link");
        rc |= check_item_color(list, LVSIL_NORMAL, L"b_good", 'g', 4000);
        pump_ms(1000);
        rc |= check_still_general(list, L"a_link", general);
        close_eb(eb, hwnd);
    }
    /* Case: dead-drive GATE (the icon of a drive that does not answer: not asked on the caller's thread).  My
     * Computer as a whole does not pass yet: the drive's group, name and size are asked on the window's thread. */
    else if (!wcscmp(mode, L"dead-drive") && argc >= 3)
    {
        LPITEMIDLIST pidl = ILCreateFromPathW(L"T:\\");
        LPCITEMIDLIST child;
        IShellFolder *folder;
        struct drive_icon icon = {0};
        HANDLE th;
        if (!pidl || FAILED(SHBindToParent(pidl, &IID_IShellFolder, (void **)&folder, &child)) ||
            FAILED(IShellFolder_GetUIObjectOf(folder, NULL, 1, &child, &IID_IExtractIconW, NULL, (void **)&icon.extract)))
            return 2;
        write_file(argv[2], "", 0);   /* from now on the drive does not answer */
        th = CreateThread(NULL, 0, ask_drive_icon, &icon, 0, NULL);
        if (WaitForSingleObject(th, 3000) == WAIT_OBJECT_0 && icon.async == E_PENDING && icon.general == S_OK)
            printf("OK dead-drive async=%#lx general=%#lx\n", icon.async, icon.general);
        else
        {
            printf("FAIL dead-drive the icon waits for the drive (async=%#lx general=%#lx)\n", icon.async, icon.general);
            rc = 1;
        }
        DeleteFileW(argv[2]);
        WaitForSingleObject(th, 5000);
    }
    else
    {
        printf("unknown case %ls\n", mode);
        rc = 2;
    }

    CoUninitialize();
    return rc;
}
