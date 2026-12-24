/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * For ui-literal-name-test.sh: does one thing with one file of a folder, as the shell does it when the user picked that file.
 *
 * ui-literal-name-probe.exe KIND FOLDER NAME [TARGET]
 *   api       SHFileOperationW deletes FOLDER\NAME: NAME is a pattern, as on Windows
 *   selected  the item's menu: Delete (a question is answered with Yes, a message with OK)
 *   several   the same for two items, "a b" and NAME
 *   paste     the item's menu: Copy, then Paste in the menu of the folder TARGET
 *   move      the same with Cut, for two items, "a b" and NAME
 *   folder-copy, folder-move  the folder NAME alone: Copy or Cut, then Paste in the folder TARGET
 *   module    what our own modules ask before they pass on "a b" and NAME (wexfilenames.h); prints 1 (usable) or 0
 */
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdio.h>
#include <wchar.h>

#include "../src/include/wexfilenames.h"

static BOOL CALLBACK answer_dialog(HWND hwnd, LPARAM unused)
{
    WCHAR name[16], title[128];
    UINT answer;

    (void)unused;
    if (!IsWindowVisible(hwnd) || !GetClassNameW(hwnd, name, ARRAYSIZE(name)) || wcscmp(name, L"#32770")) return TRUE;
    answer = GetDlgItem(hwnd, IDYES) ? IDYES : GetDlgItem(hwnd, IDOK) ? IDOK : 0;
    if (!answer) return TRUE;
    GetWindowTextW(hwnd, title, ARRAYSIZE(title));
    printf("  dialog \"%ls\": %s\n", title, answer == IDYES ? "Yes" : "OK");
    PostMessageW(hwnd, WM_COMMAND, answer, 0);
    return FALSE;
}

static void CALLBACK answer_timer(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    (void)hwnd;
    (void)msg;
    (void)id;
    (void)time;
    EnumThreadWindows(GetCurrentThreadId(), answer_dialog, 0);
}

static HRESULT open_folder(HWND owner, WCHAR *path, IShellFolder **folder)
{
    IShellFolder *desktop;
    ITEMIDLIST *pidl;
    HRESULT hr;

    if (FAILED(hr = SHGetDesktopFolder(&desktop))) return hr;
    if (SUCCEEDED(hr = IShellFolder_ParseDisplayName(desktop, owner, NULL, path, NULL, &pidl, NULL)))
    {
        hr = IShellFolder_BindToObject(desktop, pidl, NULL, &IID_IShellFolder, (void **)folder);
        ILFree(pidl);
    }
    IShellFolder_Release(desktop);
    return hr;
}

static HRESULT invoke(IContextMenu *menu, HWND owner, const char *verb)
{
    CMINVOKECOMMANDINFO cmd = {sizeof(cmd), 0, owner, verb};
    HRESULT hr = IContextMenu_InvokeCommand(menu, &cmd);

    IContextMenu_Release(menu);
    return hr;
}

/* the items are found by listing the folder, as a view finds them: their names are never parsed */
static HRESULT invoke_on_items(HWND owner, WCHAR *directory, const WCHAR *name, const WCHAR *second, const char *verb)
{
    ITEMIDLIST *found[2];
    UINT count = 0, i;
    IShellFolder *folder;
    IEnumIDList *entries;
    IContextMenu *menu;
    ITEMIDLIST *item;
    HRESULT hr;

    if (FAILED(hr = open_folder(owner, directory, &folder))) return hr;
    if (IShellFolder_EnumObjects(folder, owner, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &entries) != S_OK)
    {
        IShellFolder_Release(folder);
        return E_FAIL;
    }
    hr = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    while (IEnumIDList_Next(entries, 1, &item, NULL) == S_OK)
    {
        STRRET display;
        WCHAR buffer[MAX_PATH];
        BOOL match = SUCCEEDED(IShellFolder_GetDisplayNameOf(folder, item, SHGDN_INFOLDER | SHGDN_FORPARSING, &display)) &&
                     SUCCEEDED(StrRetToBufW(&display, item, buffer, ARRAYSIZE(buffer))) &&
                     (!wcscmp(buffer, name) || (second && !wcscmp(buffer, second)));

        if (match && count < ARRAYSIZE(found)) found[count++] = item;
        else ILFree(item);
    }
    IEnumIDList_Release(entries);
    if (count == (second && wcscmp(name, second) ? 2 : 1) &&
        SUCCEEDED(hr = IShellFolder_GetUIObjectOf(folder, owner, count, (const ITEMIDLIST **)found, &IID_IContextMenu, NULL, (void **)&menu)))
        hr = invoke(menu, owner, verb);
    for (i = 0; i < count; i++) ILFree(found[i]);
    IShellFolder_Release(folder);
    return hr;
}

static HRESULT paste_into(HWND owner, WCHAR *directory)
{
    IShellFolder *folder;
    IContextMenu *menu;
    HRESULT hr;

    if (FAILED(hr = open_folder(owner, directory, &folder))) return hr;
    if (SUCCEEDED(hr = IShellFolder_CreateViewObject(folder, owner, &IID_IContextMenu, (void **)&menu)))
        hr = invoke(menu, owner, "paste");
    IShellFolder_Release(folder);
    return hr;
}

int wmain(int argc, WCHAR **argv)
{
    WCHAR path[MAX_PATH + 1] = {0}, list[2 * MAX_PATH + 2] = {0};
    HRESULT hr = E_INVALIDARG;
    UINT_PTR timer;
    HWND owner;

    if (argc < 4 || FAILED(OleInitialize(NULL))) return 2;
    if (swprintf(path, MAX_PATH, L"%ls\\%ls", argv[2], argv[3]) < 0) return 2;
    if (!wcscmp(argv[1], L"api"))
    {
        SHFILEOPSTRUCTW op = {NULL, FO_DELETE, path, NULL, FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT};
        int ret = SHFileOperationW(&op);

        return ret || op.fAnyOperationsAborted;
    }
    if (!(owner = CreateWindowW(L"STATIC", L"Literal name fixture", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                0, 0, 320, 100, NULL, NULL, NULL, NULL))) return 2;
    SetActiveWindow(owner);
    if (!(timer = SetTimer(NULL, 0, 50, answer_timer))) return 2;
    if (!wcscmp(argv[1], L"module"))
    {
        swprintf(list, MAX_PATH, L"%ls\\a b", argv[2]);
        wcscpy(list + wcslen(list) + 1, path);
        printf("usable: %d\n", file_names_usable(owner, list));
        hr = S_OK;
    }
    else if (!wcscmp(argv[1], L"selected")) hr = invoke_on_items(owner, argv[2], argv[3], NULL, "delete");
    else if (!wcscmp(argv[1], L"several")) hr = invoke_on_items(owner, argv[2], argv[3], L"a b", "delete");
    else if (!wcscmp(argv[1], L"paste") && argc == 5 && SUCCEEDED(hr = invoke_on_items(owner, argv[2], argv[3], NULL, "copy")))
        hr = paste_into(owner, argv[4]);
    else if (!wcscmp(argv[1], L"move") && argc == 5 && SUCCEEDED(hr = invoke_on_items(owner, argv[2], argv[3], L"a b", "cut")))
        hr = paste_into(owner, argv[4]);
    else if (!wcsncmp(argv[1], L"folder-", 7) && argc == 5 &&
             SUCCEEDED(hr = invoke_on_items(owner, argv[2], argv[3], NULL, wcscmp(argv[1], L"folder-move") ? "copy" : "cut")))
        hr = paste_into(owner, argv[4]);
    KillTimer(NULL, timer);
    DestroyWindow(owner);
    OleUninitialize();
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == E_INVALIDARG)
    {
        printf("not done: %#lx\n", hr);
        return 2;
    }
    return 0;
}
