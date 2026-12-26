/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Test probe for Item 5: Linux applications Start menu & WexAppsGetIcon.
 * Usage: linux-menu-probe.exe [--icon NAME SIZE] [--menu-open] [--bmp FILE]
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

typedef DWORD (WINAPI *fn_apps_list)(char *, DWORD, DWORD *);
typedef DWORD (WINAPI *fn_apps_get_icon)(const char *, int, DWORD *, UINT *, UINT *);

static BOOL CALLBACK dump_win_cb(HWND hwnd, LPARAM lparam)
{
    WCHAR cls[64] = {0}, title[128] = {0};
    RECT rc = {0};
    if (!IsWindowVisible(hwnd)) return TRUE;
    GetClassNameW(hwnd, cls, 63);
    GetWindowTextW(hwnd, title, 127);
    GetWindowRect(hwnd, &rc);
    printf("WIN %p cls=%ls title=%ls rect=%ld,%ld-%ld,%ld\n",
           hwnd, cls, title, rc.left, rc.top, rc.right, rc.bottom);
    return TRUE;
}

static BOOL CALLBACK find_popup_cb(HWND hwnd, LPARAM lparam)
{
    WCHAR cls[32];
    if (GetClassNameW(hwnd, cls, 32) && !wcscmp(cls, L"#32768") && IsWindowVisible(hwnd))
    {
        HWND *out = (HWND *)lparam;
        *out = hwnd;
        return FALSE;
    }
    return TRUE;
}

static void dump_menu(HMENU menu, int depth, int *total_items, int *total_submenus)
{
    int count = GetMenuItemCount(menu);
    int i;
    for (i = 0; i < count; i++)
    {
        WCHAR text[256] = {0};
        MENUITEMINFOW mii = { sizeof(mii) };
        mii.fMask = MIIM_SUBMENU | MIIM_FTYPE | MIIM_BITMAP | MIIM_ID | MIIM_DATA | MIIM_STRING;
        mii.dwTypeData = text;
        mii.cch = 255;
        if (!GetMenuItemInfoW(menu, i, TRUE, &mii)) continue;
        if (mii.fType & MFT_SEPARATOR) continue;
        if (mii.hSubMenu)
        {
            (*total_submenus)++;
            if (depth <= 1)
                printf("%*sSUBMENU: %ls (items=%d, hbmp=%p, data=%p)\n",
                       depth * 2, "", text, GetMenuItemCount(mii.hSubMenu), mii.hbmpItem, (void *)mii.dwItemData);
            dump_menu(mii.hSubMenu, depth + 1, total_items, total_submenus);
        }
        else
        {
            (*total_items)++;
            if (depth <= 1 && i < 5)
                printf("%*sITEM: %ls (id=%u, hbmp=%p, data=%p)\n",
                       depth * 2, "", text, mii.wID, mii.hbmpItem, (void *)mii.dwItemData);
        }
    }
}

static void test_list(HMODULE wexhost)
{
    fn_apps_list list = (void *)GetProcAddress(wexhost, "WexAppsList");
    DWORD needed = 0, err;
    char *buf, *p;
    int rows = 0;
    ULONGLONG t0, t1;

    if (!list) { printf("ERROR: WexAppsList missing\n"); return; }
    t0 = GetTickCount64();
    err = list(NULL, 0, &needed);
    if (err != ERROR_MORE_DATA || !needed)
    {
        printf("LIST_ERR=%lu NEEDED=%lu\n", err, needed);
        return;
    }
    buf = malloc(needed);
    err = list(buf, needed, &needed);
    t1 = GetTickCount64();
    if (err) { printf("LIST_ERR2=%lu\n", err); free(buf); return; }
    for (p = buf; *p; p++) if (*p == '\n') rows++;
    printf("LIST_MS=%llu ROWS=%d BYTES=%lu\n", (unsigned long long)(t1 - t0), rows, needed);
    /* Print first 5 rows */
    p = buf;
    for (int i = 0; i < 5 && *p; i++)
    {
        char *nl = strchr(p, '\n');
        if (!nl) break;
        printf("ROW%d=%.*s\n", i, (int)(nl - p), p);
        p = nl + 1;
    }
    free(buf);
}

static void test_icon(HMODULE wexhost, const char *name, int size)
{
    fn_apps_get_icon get_icon = (void *)GetProcAddress(wexhost, "WexAppsGetIcon");
    DWORD pixels[4096];
    UINT w = 0, h = 0;
    DWORD err;
    ULONGLONG t0, t1;

    if (!get_icon) { printf("ICON_EXPORT=MISSING\n"); return; }
    t0 = GetTickCount64();
    err = get_icon(name, size, pixels, &w, &h);
    t1 = GetTickCount64();
    printf("ICON name=%s size=%d err=%lu w=%u h=%u ms=%llu\n",
           name, size, err, w, h, (unsigned long long)(t1 - t0));
}

static BOOL save_screen_bmp(const char *path, int x, int y, int w, int h)
{
    HDC sdc = GetDC(NULL);
    HDC mdc = CreateCompatibleDC(sdc);
    HBITMAP bmp = CreateCompatibleBitmap(sdc, w, h);
    HGDIOBJ old = SelectObject(mdc, bmp);
    BITMAPINFO bi = {0};
    BITMAPFILEHEADER bfh = {0};
    DWORD img_size, written;
    BYTE *bits;
    HANDLE hf;

    BitBlt(mdc, 0, 0, w, h, sdc, x, y, SRCCOPY);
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

    hf = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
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
    ReleaseDC(NULL, sdc);
    return hf != INVALID_HANDLE_VALUE;
}

int main(int argc, char **argv)
{
    HMODULE wexhost = LoadLibraryW(L"wexhost.dll");
    int i;
    if (!wexhost) { printf("ERROR: LoadLibrary(wexhost.dll) %lu\n", GetLastError()); return 1; }

    printf("ARCH=%u\n", (unsigned)(sizeof(void *) * 8));
    if (argc == 1)
    {
        test_list(wexhost);
        return 0;
    }
    for (i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--list"))
            test_list(wexhost);
        else if (!strcmp(argv[i], "--icon") && i + 2 < argc)
        {
            const char *name = argv[++i];
            int size = atoi(argv[++i]);
            test_icon(wexhost, name, size);
        }
        else if (!strcmp(argv[i], "--open-start"))
        {
            HWND shell = GetShellWindow();
            HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);
            HWND start = tray ? FindWindowExW(tray, NULL, L"Start", NULL) : NULL;
            printf("SHELL=%p TRAY=%p START=%p\n", shell, tray, start);
            if (start)
            {
                PostMessageW(start, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
                PostMessageW(start, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
            }
            else if (shell) PostMessageW(shell, WM_SYSCOMMAND, SC_TASKLIST, 0);
        }
        else if (!strcmp(argv[i], "--bmp") && i + 1 < argc)
        {
            const char *path = argv[++i];
            int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
            printf("BMP_SAVED=%d SCREEN=%dx%d\n", save_screen_bmp(path, 0, 0, sw, sh), sw, sh);
        }
        else if (!strcmp(argv[i], "--dump-popup"))
        {
            HWND popup = NULL;
            EnumWindows(find_popup_cb, (LPARAM)&popup);
            if (!popup)
            {
                printf("POPUP=NONE\n");
                EnumWindows(dump_win_cb, 0);
            }
            else
            {
                HMENU hmenu = (HMENU)SendMessageW(popup, 0x01E1 /* MN_GETHMENU */, 0, 0);
                int items = 0, subs = 0;
                printf("POPUP=%p HMENU=%p\n", popup, hmenu);
                if (hmenu) dump_menu(hmenu, 0, &items, &subs);
                printf("TOTAL_ITEMS=%d TOTAL_SUBMENUS=%d\n", items, subs);
            }
        }
    }
    return 0;
}
