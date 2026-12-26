/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Clipboard helper for x11-shell-menus.sh:
 *   clip-files.exe copy <path> [readyfile]   put CF_HDROP + DROPEFFECT_COPY and wait
 *   clip-files.exe cut  <path> [readyfile]   put CF_HDROP + DROPEFFECT_MOVE and wait
 *   clip-files.exe clear                     empty the clipboard
 *   clip-files.exe has                       exit 0 if CF_HDROP is on the clipboard
 */

#include <stdio.h>
#include <windows.h>
#include <shlobj.h>

static int put_file(const WCHAR *path, DWORD effect, const WCHAR *readyfile)
{
    WNDCLASSW wc;
    HWND hwnd;
    SIZE_T plen, dsize;
    HGLOBAL hdrop, heff;
    DROPFILES *df;
    DWORD *peff;
    UINT cf_effect;
    MSG msg;

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"WexClipFilesHelper";
    RegisterClassW(&wc);

    hwnd = CreateWindowW(wc.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    if (!hwnd) return 2;
    if (!OpenClipboard(hwnd)) return 2;
    EmptyClipboard();

    plen = lstrlenW(path);
    dsize = sizeof(DROPFILES) + (plen + 2) * sizeof(WCHAR);
    hdrop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, dsize);
    if (!hdrop) { CloseClipboard(); return 2; }
    df = (DROPFILES *)GlobalLock(hdrop);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    memcpy((BYTE *)df + sizeof(DROPFILES), path, (plen + 1) * sizeof(WCHAR));
    GlobalUnlock(hdrop);
    SetClipboardData(CF_HDROP, hdrop);

    cf_effect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    heff = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD));
    if (cf_effect && heff)
    {
        peff = (DWORD *)GlobalLock(heff);
        *peff = effect;
        GlobalUnlock(heff);
        SetClipboardData(cf_effect, heff);
    }
    CloseClipboard();

    if (readyfile && readyfile[0])
    {
        HANDLE f = CreateFileW(readyfile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    }

    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    if (argc >= 2 && !wcscmp(argv[1], L"clear"))
    {
        if (!OpenClipboard(NULL)) return 2;
        EmptyClipboard();
        CloseClipboard();
        return 0;
    }
    if (argc >= 2 && !wcscmp(argv[1], L"has"))
    {
        return IsClipboardFormatAvailable(CF_HDROP) ? 0 : 1;
    }
    if (argc >= 3 && (!wcscmp(argv[1], L"copy") || !wcscmp(argv[1], L"cut")))
    {
        DWORD effect = !wcscmp(argv[1], L"cut") ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        return put_file(argv[2], effect, argc >= 4 ? argv[3] : NULL);
    }
    return 2;
}
