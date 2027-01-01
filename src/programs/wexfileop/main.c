/*
 * A file operation that the shell goes on with as administrator (shell32, SHFileOperationW)
 *
 *   wexfileop copy|move|rename FLAGS TO FROM...
 *   wexfileop delete FLAGS FROM...
 *   wexfileop linux ... (the same; in folders of Linux, not elevated)
 *
 * shell32 starts it with the verb runas when an administrator may not change a folder of the machine and chooses to continue.
 * FLAGS are FOF_* in hexadecimal. The names are those that an elevated program has for the files: the user's own folder is
 * another one for it. Nothing else than the command line is read: it is what the consent prompt has shown. The exit code is 0,
 * or what stopped the operation, which has been said then.
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windows.h>
#include <shellapi.h>
#include "wexhost.h"

/* the names with a null behind each and one more at the end */
static WCHAR *make_list(WCHAR **names, int count)
{
    size_t size = 1;
    WCHAR *list, *p;
    int i;

    for (i = 0; i < count; i++) size += lstrlenW(names[i]) + 1;
    if (!(p = list = calloc(size, sizeof(*list)))) return NULL;
    for (i = 0; i < count; i++)
    {
        lstrcpyW(p, names[i]);
        p += lstrlenW(p) + 1;
    }
    return list;
}

static int operation(UINT func, WCHAR **from, int count, WCHAR **to, FILEOP_FLAGS flags)
{
    SHFILEOPSTRUCTW op = {0};
    int ret = ERROR_OUTOFMEMORY;
    WCHAR *sources = make_list(from, count), *target = to ? make_list(to, 1) : NULL;

    op.wFunc = func;
    op.pFrom = sources;
    op.pTo = target;
    op.fFlags = flags;
    if (sources && (target || !to)) ret = SHFileOperationW(&op);
    if (!ret && op.fAnyOperationsAborted) ret = ERROR_CANCELLED;
    free(sources);
    free(target);
    return ret;
}

static BOOL join(WCHAR *path, const WCHAR *dir, const WCHAR *name)
{
    return swprintf(path, MAX_PATH, L"%ls\\%ls", dir, name) > 0;
}

/* The rest of a move: removes what has been copied, and nothing else. A file that was changed or has come since, or was left out of the
 * copy, stays where it is. */
static int remove_copied(WCHAR *from, const WCHAR *to)
{
    WCHAR path[MAX_PATH], copy[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA src, dst;
    WIN32_FIND_DATAW data;
    HANDLE find;
    int ret = 0;

    if (!GetFileAttributesExW(from, GetFileExInfoStandard, &src) || !GetFileAttributesExW(to, GetFileExInfoStandard, &dst) ||
        ((src.dwFileAttributes ^ dst.dwFileAttributes) & FILE_ATTRIBUTE_DIRECTORY)) return ERROR_CANCELLED;

    if (!(src.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    {
        if (src.nFileSizeLow != dst.nFileSizeLow || src.nFileSizeHigh != dst.nFileSizeHigh ||
            CompareFileTime(&src.ftLastWriteTime, &dst.ftLastWriteTime)) return ERROR_CANCELLED;
        return operation(FO_DELETE, &from, 1, NULL, FOF_NOCONFIRMATION);
    }

    /* of a link to a folder the shell removes only the link */
    if (src.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return operation(FO_DELETE, &from, 1, NULL, FOF_NOCONFIRMATION);
    if (join(path, from, L"*") && (find = FindFirstFileW(path, &data)) != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L"..")) continue;
            ret = join(path, from, data.cFileName) && join(copy, to, data.cFileName) ? remove_copied(path, copy) : ERROR_CANCELLED;
        } while (!ret && FindNextFileW(find, &data));
        FindClose(find);
    }
    if (ret || RemoveDirectoryW(from)) return ret;
    if (GetLastError() == ERROR_DIR_NOT_EMPTY) return ERROR_CANCELLED;
    return operation(FO_DELETE, &from, 1, NULL, FOF_NOCONFIRMATION);   /* says what is wrong */
}

/* In folders that belong to Linux's root no elevated program of Windows may write, either: Linux's own administrator is asked for there,
 * and a service does it. This program is not elevated then; it hands over the Unix names and asks about what would be replaced, but not
 * about the first item: that question was answered before the operation failed. */
static int linux_operation(const WCHAR *verb, FILEOP_FLAGS flags, const WCHAR *to, WCHAR **from, int count)
{
    char verbA[16], *sources = NULL, *p, *name, *target = NULL, messageA[512];
    WCHAR path[MAX_PATH], format[512], text[1024];
    BOOL replace = FALSE, into = FALSE, is_dir;
    size_t size = 1;
    DWORD_PTR args[1];
    DWORD attributes;
    int i, ret;

    if (to && !(target = wine_get_unix_file_name(to))) return ERROR_INVALID_NAME;
    into = to && (attributes = GetFileAttributesW(to)) != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
    for (i = 0; i < count; i++)
    {
        WCHAR *base = wcsrchr(from[i], '\\');

        attributes = into && base && join(path, to, base + 1) ? GetFileAttributesW(path) : INVALID_FILE_ATTRIBUTES;
        if (attributes != INVALID_FILE_ATTRIBUTES) replace = TRUE;
        if (i && attributes != INVALID_FILE_ATTRIBUTES && !(flags & FOF_NOCONFIRMATION))
        {
            /* the shell's own question: IDS_OVERWRITEFOLDER_TEXT, IDS_OVERWRITEFILE_TEXT */
            is_dir = !!(attributes & FILE_ATTRIBUTE_DIRECTORY);
            args[0] = (DWORD_PTR)(base + 1);
            LoadStringW(GetModuleHandleW(L"shell32.dll"), is_dir ? 141 : 135, format, ARRAYSIZE(format));
            FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, format, 0, 0, text, ARRAYSIZE(text), (va_list *)args);
            ret = MessageBoxW(NULL, text, L"Windows Explorer", MB_YESNOCANCEL | MB_ICONQUESTION | MB_SETFOREGROUND);
            if (ret == IDNO) continue;
            if (ret != IDYES) return ERROR_CANCELLED;
        }
        if (!(name = wine_get_unix_file_name(from[i])) || !(p = realloc(sources, size + strlen(name) + 1))) return ERROR_INVALID_NAME;
        sources = p;
        strcpy(sources + size - 1, name);
        size += strlen(name) + 1;
        sources[size - 1] = 0;
        HeapFree(GetProcessHeap(), 0, name);
    }
    if (!sources) return ERROR_CANCELLED;
    WideCharToMultiByte(CP_ACP, 0, verb, -1, verbA, sizeof(verbA), NULL, NULL);
    ret = WexFilesRun(NULL, verbA, sources, target ? target : "", replace, messageA, sizeof(messageA));
    if (!ret || ret == ERROR_CANCELLED) return ret;
    if (ret != ERROR_GEN_FAILURE || !messageA[0]) return ret;   /* the caller has words for it */
    MultiByteToWideChar(CP_UTF8, 0, messageA, -1, text, ARRAYSIZE(text));
    MessageBoxW(NULL, text, L"Windows Explorer", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return ERROR_CANCELLED;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, WCHAR *cmdline, int show)
{
    static const FILEOP_FLAGS allowed = FOF_FILESONLY | FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR | FOF_NORECURSION | FOF_RENAMEONCOLLISION |
                                        FOF_SILENT;
    WCHAR **argv, *name, copy[MAX_PATH];
    FILEOP_FLAGS flags;
    int argc, ret, i, to_linux;
    DWORD attributes;
    BOOL into;

    if (!(argv = CommandLineToArgvW(GetCommandLineW(), &argc)) || argc < 4) return ERROR_INVALID_PARAMETER;
    if (!wcscmp(argv[1], L"linux"))
    {
        if (argc < 5 + (to_linux = !!wcscmp(argv[2], L"delete"))) return ERROR_INVALID_PARAMETER;
        return linux_operation(argv[2], wcstoul(argv[3], NULL, 16), to_linux ? argv[4] : NULL, argv + 4 + to_linux, argc - 4 - to_linux);
    }
    flags = wcstoul(argv[2], NULL, 16) & allowed;

    if (!wcscmp(argv[1], L"delete")) return operation(FO_DELETE, argv + 3, argc - 3, NULL, flags);
    if (argc < 5) return ERROR_INVALID_PARAMETER;
    if (!wcscmp(argv[1], L"copy")) return operation(FO_COPY, argv + 4, argc - 4, argv + 3, flags);
    if (!wcscmp(argv[1], L"rename")) return operation(FO_RENAME, argv + 4, argc - 4, argv + 3, flags);
    if (wcscmp(argv[1], L"move")) return ERROR_INVALID_PARAMETER;

    /* A file that is moved keeps its owner. What goes into the machine's folders must not stay the user's, whose programs could go on
     * changing it: it is copied, and the original removed when all of it is there. */
    attributes = GetFileAttributesW(argv[3]);
    into = argc > 5 || (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY));
    ret = operation(FO_COPY, argv + 4, argc - 4, argv + 3, flags);
    for (i = 4; !ret && i < argc; i++)
    {
        name = wcsrchr(argv[i], '\\');
        if (into && !join(copy, argv[3], name ? name + 1 : argv[i])) return ERROR_CANCELLED;
        ret = remove_copied(argv[i], into ? copy : argv[3]);
    }
    return ret;
}
