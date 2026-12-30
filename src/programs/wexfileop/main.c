/*
 * A file operation that the shell goes on with as administrator (shell32, SHFileOperationW)
 *
 *   wexfileop copy|move|rename FLAGS TO FROM...
 *   wexfileop delete FLAGS FROM...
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

#include <stdlib.h>
#include <windows.h>
#include <shellapi.h>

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

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, WCHAR *cmdline, int show)
{
    static const FILEOP_FLAGS allowed = FOF_FILESONLY | FOF_NOCONFIRMATION | FOF_NOCONFIRMMKDIR | FOF_NORECURSION | FOF_RENAMEONCOLLISION;
    FILEOP_FLAGS flags;
    WCHAR **argv;
    int argc, ret;

    if (!(argv = CommandLineToArgvW(GetCommandLineW(), &argc)) || argc < 4) return ERROR_INVALID_PARAMETER;
    flags = wcstoul(argv[2], NULL, 16) & allowed;

    /* the question whether to delete has been answered */
    if (!wcscmp(argv[1], L"delete")) return operation(FO_DELETE, argv + 3, argc - 3, NULL, flags | FOF_NOCONFIRMATION);
    if (argc < 5) return ERROR_INVALID_PARAMETER;
    if (!wcscmp(argv[1], L"copy")) return operation(FO_COPY, argv + 4, argc - 4, argv + 3, flags);
    if (!wcscmp(argv[1], L"rename")) return operation(FO_RENAME, argv + 4, argc - 4, argv + 3, flags);
    if (wcscmp(argv[1], L"move")) return ERROR_INVALID_PARAMETER;

    /* A file that is moved keeps its owner. What goes into the machine's folders must not stay the user's, whose programs could go on
     * changing it: it is copied, and the original removed when all of it is there. */
    if ((ret = operation(FO_COPY, argv + 4, argc - 4, argv + 3, flags))) return ret;
    return operation(FO_DELETE, argv + 4, argc - 4, NULL, FOF_NOCONFIRMATION);
}
