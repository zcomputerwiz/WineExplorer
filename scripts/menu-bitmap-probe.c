/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* menu-bitmap-probe.c: where a popup menu puts the bitmaps, the texts, the check marks and the arrows of its items (B402), to be
 * compared with Windows and between visual styles. Shows menus of its own for a moment and measures them: GetMenuItemRect, the
 * rectangle of WM_DRAWITEM, and the columns of pixels in a picture of the menu's window. It changes no setting.
 *   menu-bitmap-probe.exe OUT.txt [IDLE [PREFIX]]   IDLE: only while the last input is so many seconds old; else it stops and says so.
 *                                                   PREFIX: PREFIX-N.bmp gets a picture of each menu
 * All numbers are in the coordinates of the menu's window; -1: not there. "text" is where the text begins, without the bearing of its
 * first letter. Items: 0 bitmap and text, 1 text, 2 text and short cut, 3 bitmap and text with a submenu, 4 bitmap and text, checked,
 * 5 text, checked, 6 separator.
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -mwindows -o menu-bitmap-probe.exe menu-bitmap-probe.c -lgdi32 -luser32 */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <stdio.h>

#define ITEMS 7
#define TEXT L"HHHH"

static FILE *out;
static const WCHAR *picture_prefix;
static HWND owner;
static HMENU popup;
static SIZE bitmap_size;
static RECT drawn[ITEMS];
static int bearing, case_number;

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_MEASUREITEM)
    {
        MEASUREITEMSTRUCT *measure = (MEASUREITEMSTRUCT *)lp;
        measure->itemWidth = bitmap_size.cx;
        measure->itemHeight = bitmap_size.cy;
        return TRUE;
    }
    if (msg == WM_DRAWITEM)
    {
        DRAWITEMSTRUCT *draw = (DRAWITEMSTRUCT *)lp;
        HBRUSH red = CreateSolidBrush(RGB(255, 0, 0));
        POINT origin;

        FillRect(draw->hDC, &draw->rcItem, red);
        DeleteObject(red);
        GetViewportOrgEx(draw->hDC, &origin);
        if (draw->itemID && draw->itemID <= ITEMS)
        {
            drawn[draw->itemID - 1] = draw->rcItem;
            OffsetRect(&drawn[draw->itemID - 1], origin.x, origin.y);
        }
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int is_red(COLORREF c) { return GetRValue(c) > 180 && GetGValue(c) < 90 && GetBValue(c) < 90; }
static int is_dark(COLORREF c) { return GetRValue(c) < 110 && GetGValue(c) < 110 && GetBValue(c) < 110; }

/* the first and last column between left and right with such a pixel in the rows of the item; the first run of columns only when gap is
 * not 0: it ends where so many columns have none */
static void columns(HDC dc, const RECT *item, int left, int right, int (*match)(COLORREF), int gap, int *first, int *last)
{
    int x, y;

    *first = *last = -1;
    for (x = left; x < right; x++)
    {
        for (y = item->top + 1; y < item->bottom - 1; y++) if (match(GetPixel(dc, x, y))) break;
        if (y == item->bottom - 1)
        {
            if (gap && *last >= 0 && x - *last > gap) return;
            continue;
        }
        if (*first < 0) *first = x;
        *last = x;
    }
}

static void save(HBITMAP bitmap, HDC dc, int width, int height)
{
    BITMAPFILEHEADER file = { 0x4d42 };
    BITMAPINFOHEADER info = { sizeof(info), width, height, 1, 24, BI_RGB };
    DWORD size = ((width * 3 + 3) & ~3) * height;
    void *bits = malloc(size);
    WCHAR name[MAX_PATH];
    FILE *f;

    swprintf(name, MAX_PATH, L"%ls-%02d.bmp", picture_prefix, case_number);
    GetDIBits(dc, bitmap, 0, height, bits, (BITMAPINFO *)&info, DIB_RGB_COLORS);
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + size;
    if ((f = _wfopen(name, L"wb")))
    {
        fwrite(&file, sizeof(file), 1, f); fwrite(&info, sizeof(info), 1, f); fwrite(bits, size, 1, f);
        fclose(f);
    }
    free(bits);
}

/* measures the menu while the main thread is in its message loop */
static DWORD WINAPI watcher(void *arg)
{
    RECT window, item;
    HDC screen, dc;
    HBITMAP bitmap;
    HWND menu;
    int i, width, height, from[5], to[5], end;

    for (i = 0; i < 100 && !(menu = FindWindowW(L"#32768", NULL)); i++) Sleep(20);
    Sleep(700);
    if (!(menu = FindWindowW(L"#32768", NULL)) || (HMENU)SendMessageW(menu, 0x01e1 /* MN_GETHMENU */, 0, 0) != popup)
    {
        fprintf(out, "  no menu window\n");
        PostMessageW(owner, WM_CANCELMODE, 0, 0);
        return 0;
    }
    GetWindowRect(menu, &window);
    width = window.right - window.left; height = window.bottom - window.top;
    screen = GetDC(NULL);
    dc = CreateCompatibleDC(screen);
    bitmap = CreateCompatibleBitmap(screen, width, height);
    SelectObject(dc, bitmap);
    BitBlt(dc, 0, 0, width, height, screen, window.left, window.top, SRCCOPY);
    if (picture_prefix) save(bitmap, screen, width, height);
    fprintf(out, "  window %dx%d dpi %u\n", width, height, GetDpiForWindow(menu));
    for (i = 0; i < ITEMS; i++)
    {
        GetMenuItemRect(NULL, popup, i, &item);
        OffsetRect(&item, -window.left, -window.top);
        columns(dc, &item, item.left, item.right, is_red, 0, &from[0], &to[0]);
        end = item.right - 26 * GetDpiForWindow(menu) / 96;
        /* the text is the first dark run of at least 20 columns, what is before it a check mark */
        columns(dc, &item, item.left + 1, end, is_dark, 6, &from[1], &to[1]);
        from[2] = to[2] = -1;
        if (from[1] >= 0 && to[1] - from[1] < 20)
        {
            from[2] = from[1]; to[2] = to[1];
            columns(dc, &item, to[2] + 1, end, is_dark, 6, &from[1], &to[1]);
        }
        from[3] = to[3] = -1;
        if (to[1] >= 0) columns(dc, &item, to[1] + 7, item.right - 1, is_dark, 6, &from[3], &to[3]);
        fprintf(out, "  %d: item %ld,%ld-%ld,%ld", i, item.left, item.top, item.right, item.bottom);
        if (drawn[i].right) fprintf(out, " drawn %ld,%ld-%ld,%ld", drawn[i].left, drawn[i].top, drawn[i].right, drawn[i].bottom);
        fprintf(out, " bitmap %d-%d text %d-%d check %d-%d after %d-%d\n", from[0], to[0], from[1] < 0 ? -1 : from[1] - bearing, to[1],
                from[2], to[2], from[3], to[3]);
    }
    DeleteDC(dc);
    DeleteObject(bitmap);
    ReleaseDC(NULL, screen);
    PostMessageW(owner, WM_CANCELMODE, 0, 0);
    return 0;
}

static HBITMAP red_bitmap(int width, int height)
{
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height), old = SelectObject(dc, bitmap);
    HBRUSH red = CreateSolidBrush(RGB(255, 0, 0));
    RECT all = { 0, 0, width, height };

    FillRect(dc, &all, red);
    DeleteObject(red);
    SelectObject(dc, old);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    return bitmap;
}

static int idle_seconds(void)
{
    LASTINPUTINFO info = { sizeof(info) };
    GetLastInputInfo(&info);
    return (GetTickCount() - info.dwTime) / 1000;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev, WCHAR *cmdline, int show)
{
    static const struct { DWORD style; const char *name; } styles[] =
        { { 0, "0" }, { MNS_NOCHECK, "NOCHECK" }, { MNS_CHECKORBMP, "CHECKORBMP" }, { MNS_NOCHECK | MNS_CHECKORBMP, "NOCHECK|CHECKORBMP" } };
    /* kind 1: HBMMENU_CALLBACK, 2: a bitmap, 3: HBMMENU_POPUP_CLOSE, 4: a bitmap and no texts, 5: item 0 is owner-drawn, 6: no short cut,
     * 7: a bitmap and no short cut, 8: the menu has a brush of its own, 9: a bitmap, and item 0 has one of 10x10,
     * 10: HBMMENU_POPUP_CLOSE, and item 0 has HBMMENU_CALLBACK: without the visual style, 11: only item 0 has a bitmap, and item 1, which
     * has none, a long text, 12: the same with HBMMENU_CALLBACK, 13, 14: the same two, and no short cut */
    static const struct { int kind; SIZE size; const char *name; } bitmaps[] =
    {
        { 0, { 0, 0 }, "none" }, { 1, { 10, 10 }, "callback 10x10" }, { 1, { 22, 18 }, "callback 22x18" }, { 1, { 42, 32 }, "callback 42x32" },
        { 2, { 16, 16 }, "bitmap 16x16" }, { 2, { 22, 18 }, "bitmap 22x18" }, { 2, { 42, 32 }, "bitmap 42x32" }, { 3, { 0, 0 }, "POPUP_CLOSE" },
        { 4, { 22, 18 }, "bitmap 22x18 without texts" }, { 5, { 40, 20 }, "owner-drawn item" }, { 6, { 0, 0 }, "none, no short cut" },
        { 7, { 22, 18 }, "bitmap 22x18, no short cut" }, { 8, { 0, 0 }, "none, a brush" },
        { 2, { 10, 10 }, "bitmap 10x10" }, { 9, { 42, 32 }, "bitmaps 10x10 and 42x32" },
        { 10, { 10, 10 }, "POPUP_CLOSE and callback 10x10" },
        { 11, { 32, 32 }, "bitmap 32x32, a long text without one" }, { 12, { 32, 32 }, "callback 32x32, a long text without one" },
        { 13, { 32, 32 }, "bitmap 32x32, a long text without one, no short cut" },
        { 14, { 32, 32 }, "callback 32x32, a long text without one, no short cut" },
    };
    WNDCLASSW class = { 0, proc, 0, 0, instance, NULL, NULL, NULL, NULL, L"menu-bitmap-probe" };
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    int argc, idle, i, s, b, x;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    RECT rect = { 0 };
    HFONT font;
    HDC dc;

    if (argc < 2 || !(out = _wfopen(argv[1], L"w"))) return 2;
    idle = argc > 2 ? _wtoi(argv[2]) : 0;
    if (argc > 3) picture_prefix = argv[3];
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RegisterClassW(&class);
    owner = CreateWindowW(class.lpszClassName, L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, instance, NULL);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, GetDpiForWindow(owner));
    /* what the letter leaves free on its left */
    dc = CreateCompatibleDC(NULL);
    SelectObject(dc, CreateCompatibleBitmap(dc, 40, 60));
    font = CreateFontIndirectW(&ncm.lfMenuFont);
    SelectObject(dc, font);
    PatBlt(dc, 0, 0, 40, 60, WHITENESS);
    TextOutW(dc, 10, 5, L"H", 1);
    { RECT all = { 0, 0, 40, 60 }; int last; columns(dc, &all, 0, 40, is_dark, 0, &bearing, &last); bearing -= 10; }
    DrawTextW(dc, TEXT, -1, &rect, DT_CALCRECT | DT_SINGLELINE);
    fprintf(out, "dpi %u, %ls is %ld wide and %ld high in %ls %ld, bearing %d, SM_CXMENUCHECK %d\n", GetDpiForWindow(owner), TEXT, rect.right,
            rect.bottom, ncm.lfMenuFont.lfFaceName, ncm.lfMenuFont.lfHeight, bearing, GetSystemMetricsForDpi(SM_CXMENUCHECK, GetDpiForWindow(owner)));

    for (b = 0; b < ARRAYSIZE(bitmaps); b++)
        for (s = 0; s < ARRAYSIZE(styles); s++)
        {
            MENUINFO info = { sizeof(info), MIM_STYLE, styles[s].style };
            BOOL text = bitmaps[b].kind != 4, longer = bitmaps[b].kind >= 11;
            BOOL tab = bitmaps[b].kind != 6 && bitmaps[b].kind != 7 && bitmaps[b].kind < 13;
            HBITMAP bitmap = NULL, small = NULL;
            HANDLE thread;
            POINT cursor;
            HMENU sub;

            if (idle && idle_seconds() < idle)
            {
                fprintf(out, "STOPPED: somebody uses the computer\n");
                fclose(out);
                return 1;
            }
            case_number++;
            fprintf(out, "%d. %s, %s\n", case_number, styles[s].name, bitmaps[b].name);
            fflush(out);
            bitmap_size = bitmaps[b].size;
            if (bitmaps[b].kind == 1 || bitmaps[b].kind == 12 || bitmaps[b].kind == 14) bitmap = HBMMENU_CALLBACK;
            if (bitmaps[b].kind == 3 || bitmaps[b].kind == 10) bitmap = HBMMENU_POPUP_CLOSE;
            if (bitmaps[b].kind == 10) small = HBMMENU_CALLBACK;
            if (bitmaps[b].kind == 2 || bitmaps[b].kind == 4 || bitmaps[b].kind == 7 || bitmaps[b].kind == 9 ||
                bitmaps[b].kind == 11 || bitmaps[b].kind == 13)
                bitmap = red_bitmap(bitmap_size.cx, bitmap_size.cy);
            if (bitmaps[b].kind == 9) small = red_bitmap(10, 10);
            sub = CreatePopupMenu();
            AppendMenuW(sub, MF_STRING, 100, L"Inside");
            popup = CreatePopupMenu();
            if (bitmaps[b].kind == 8) { info.fMask |= MIM_BACKGROUND; info.hbrBack = GetSysColorBrush(COLOR_INFOBK); }
            SetMenuInfo(popup, &info);
            for (i = 0; i < ITEMS; i++)
            {
                MENUITEMINFOW item = { sizeof(item), MIIM_ID };

                item.wID = i + 1;
                if (i == 6) { item.fMask |= MIIM_FTYPE; item.fType = MFT_SEPARATOR; }
                else if (!i && bitmaps[b].kind == 5) { item.fMask |= MIIM_FTYPE; item.fType = MFT_OWNERDRAW; }
                else if (text) { item.fMask |= MIIM_STRING; item.dwTypeData = i == 2 && tab ? (WCHAR *)TEXT L"\tHH" : i == 1 && longer ? (WCHAR *)TEXT TEXT TEXT : (WCHAR *)TEXT; }
                if (bitmap && (i == 0 || (i == 3 && !longer) || (i == 4 && !longer) || (!text && i < 6))) { item.fMask |= MIIM_BITMAP; item.hbmpItem = !i && small ? small : bitmap; }
                if (i == 3) { item.fMask |= MIIM_SUBMENU; item.hSubMenu = sub; }
                if (i == 4 || i == 5) { item.fMask |= MIIM_STATE; item.fState = MFS_CHECKED; }
                InsertMenuItemW(popup, i, TRUE, &item);
            }
            memset(drawn, 0, sizeof(drawn));
            GetCursorPos(&cursor);
            x = cursor.x < 500 ? 700 : 100;
            thread = CreateThread(NULL, 0, watcher, NULL, 0, NULL);
            TrackPopupMenu(popup, TPM_RETURNCMD | TPM_NONOTIFY | TPM_NOANIMATION, x, 150, 0, owner, NULL);
            WaitForSingleObject(thread, 10000);
            CloseHandle(thread);
            DestroyMenu(popup);
            if (bitmap && bitmap != HBMMENU_CALLBACK && bitmap != HBMMENU_POPUP_CLOSE) DeleteObject(bitmap);
            if (bitmaps[b].kind == 9) DeleteObject(small);
        }
    fprintf(out, "done\n");
    fclose(out);
    return 0;
}
