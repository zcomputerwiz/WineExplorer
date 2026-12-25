/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#ifndef WEX_FILENAMES_H
#define WEX_FILENAMES_H

#include <stdio.h>
#include <wchar.h>
#include <windows.h>
#include <shlwapi.h>

/* Before SHFileOperationW gets names out of a listing or a selection (a list that ends with two zeros): Linux allows * and ? in a
 * file's name, SHFileOperationW takes them for a pattern, and "a*" would be everything that begins with a. Says so and returns
 * FALSE, then nothing may be done. shell32 has the same for folder windows (file_operation_on_items). */
static inline BOOL file_names_usable(HWND owner, const WCHAR *paths)
{
    WCHAR text[256 + MAX_PATH];

    for (; *paths; paths += wcslen(paths) + 1)
    {
        const WCHAR *path = wcsncmp(paths, L"\\\\?\\", 4) ? paths : paths + 4;

        if (!wcspbrk(path, L"*?")) continue;
        swprintf(text, ARRAYSIZE(text), L"The name '%.259s' has a character that Windows programs cannot use in a file name (* or ?). "
                 L"Nothing was changed. Give the file another name with a Linux program first.",
                 wcspbrk(PathFindFileNameW(path), L"*?") ? PathFindFileNameW(path) : path);
        MessageBoxW(owner, text, L"File name", MB_OK | MB_ICONEXCLAMATION);
        return FALSE;
    }
    return TRUE;
}

#endif
