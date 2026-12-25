/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Build with MinGW: gcc oobe-components-layout-probe.c -o layout.exe -lcomctl32 -lgdi32 -luser32
 * Run with the path to the built OOBE executable. Loads its dialog resource,
 * not its code or component backend.
 */

#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include "../src/programs/oobe/resource.h"

int main(int argc, char **argv)
{
    const INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_LISTVIEW_CLASSES};
    const WCHAR sample[] = L"Size: ~38 MiB (x86 and x64)";
    HWND parent, page, list, label;
    HMODULE module;
    LVCOLUMNW column = {.mask = LVCF_WIDTH};
    LVITEMW item = {.mask = LVIF_TEXT, .pszText = L"Component"};
    RECT rc, text;
    HFONT previous;
    HDC dc;
    int actual, no_scroll, scroll, dpi, i, fails = 0;

    if (argc != 2) return 2;
    SetProcessDPIAware();
    InitCommonControlsEx(&controls);
    module = LoadLibraryExA(argv[1], NULL, LOAD_LIBRARY_AS_DATAFILE);
    parent = CreateWindowExW(0, L"Static", NULL, WS_POPUP, 0, 0, 900, 500, NULL, NULL, NULL, NULL);
    page = module ? CreateDialogParamW(module, MAKEINTRESOURCEW(IDD_OOBE_COMPONENTS), parent, NULL, 0) : NULL;
    if (!page)
    {
        printf("Could not load the OOBE dialog resource: %lu\n", GetLastError());
        return 2;
    }
    list = GetDlgItem(page, IDC_COMP_LIST);
    label = GetDlgItem(page, IDC_COMP_SIZE);
    SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM)&column);
    GetClientRect(list, &rc);
    no_scroll = rc.right;
    SendMessageW(list, LVM_SETCOLUMNWIDTH, 0, MAKELPARAM(no_scroll, 0));
    fails += SendMessageW(list, LVM_GETCOLUMNWIDTH, 0, 0) != no_scroll;
    SendMessageW(list, LVM_SETCOLUMNWIDTH, 0, 0);
    for (i = 0; i < 30; ++i)
    {
        item.iItem = i;
        SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item);
    }
    GetClientRect(list, &rc);
    scroll = rc.right;
    SendMessageW(list, LVM_SETCOLUMNWIDTH, 0, MAKELPARAM(scroll, 0));
    actual = SendMessageW(list, LVM_GETCOLUMNWIDTH, 0, 0);
    fails += actual != scroll || scroll >= no_scroll;

    GetClientRect(label, &rc);
    text = rc;
    dc = GetDC(label);
    dpi = GetDeviceCaps(dc, LOGPIXELSY);
    previous = SelectObject(dc, (HFONT)SendMessageW(label, WM_GETFONT, 0, 0));
    DrawTextW(dc, sample, -1, &text, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, previous);
    ReleaseDC(label, dc);
    fails += text.bottom > rc.bottom || text.right > rc.right;
    printf("%d DPI: list %d px without scroll bar, %d px with it, column %d px; "
           "size text %ldx%ld in %ldx%ld: %s\n", dpi, no_scroll, scroll, actual,
           text.right, text.bottom, rc.right, rc.bottom, fails ? "FAIL" : "PASS");
    DestroyWindow(parent);
    FreeLibrary(module);
    return !!fails;
}
