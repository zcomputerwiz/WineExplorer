/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/*
 * start-looks-probe.c: helper of scripts/wexbuild-root/x11-start-looks.sh.
 *   icon NAME           what ExtractIconEx gives: the count, and whether each handle is a real icon, none or junk
 *   target LNK          the file a shortcut leads to, and whether it is there
 *   lnk LNK FILE        makes a shortcut
 *   desk RRGGBB         sets the desktop colour
 *   taskbar wait        waits up to 30 s for the taskbar
 *   window EXE          waits up to 15 s for a visible window of a program of that file name and prints its title
 */
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <wchar.h>

static const char *kind(HICON icon)
{
    ICONINFO info;

    if (!icon) return "none";
    if (!GetIconInfo(icon, &info)) return "junk";
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    return "icon";
}

static BOOL CALLBACK find(HWND hwnd, LPARAM arg)
{
    const WCHAR *exe = (const WCHAR *)arg, *name;
    WCHAR path[MAX_PATH], title[200];
    DWORD pid, size = MAX_PATH;
    HANDLE process;

    if (!IsWindowVisible(hwnd)) return TRUE;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!(process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))) return TRUE;
    if (!QueryFullProcessImageNameW(process, 0, path, &size)) path[0] = 0;
    CloseHandle(process);
    name = wcsrchr(path, '\\') ? wcsrchr(path, '\\') + 1 : path;
    if (_wcsicmp(name, exe)) return TRUE;
    title[0] = 0;
    GetWindowTextW(hwnd, title, ARRAYSIZE(title));
    printf("window %ls\n", title);
    return FALSE;
}

int wmain(int argc, WCHAR **argv)
{
    IShellLinkW *link;
    IPersistFile *file;
    WCHAR path[MAX_PATH];

    if (argc < 3) return 2;
    if (!wcscmp(argv[1], L"icon"))
    {
        HICON large = NULL, small = NULL;
        int count = ExtractIconExW(argv[2], 0, &large, &small, 1);
        printf("count %d large %s small %s\n", count, kind(large), kind(small));
        return 0;
    }
    if (!wcscmp(argv[1], L"desk"))
    {
        unsigned int rgb = wcstoul(argv[2], NULL, 16);
        INT index = COLOR_DESKTOP;
        COLORREF color = RGB(rgb >> 16, (rgb >> 8) & 0xff, rgb & 0xff);
        return !SetSysColors(1, &index, &color);
    }
    if (!wcscmp(argv[1], L"taskbar"))
    {
        int i;
        for (i = 0; i < 120; i++, Sleep(250))
        {
            HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);
            if (tray && IsWindowVisible(tray)) return 0;
        }
        return 1;
    }
    if (!wcscmp(argv[1], L"window"))
    {
        int i;
        for (i = 0; i < 60; i++, Sleep(250)) if (!EnumWindows(find, (LPARAM)argv[2])) return 0;
        printf("no window\n");
        return 1;
    }
    CoInitialize(NULL);
    if (CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link)) return 2;
    if (link->lpVtbl->QueryInterface(link, &IID_IPersistFile, (void **)&file)) return 2;
    if (!wcscmp(argv[1], L"lnk") && argc > 3)
    {
        link->lpVtbl->SetPath(link, argv[3]);
        return file->lpVtbl->Save(file, argv[2], TRUE) != S_OK;
    }
    path[0] = 0;
    if (FAILED(file->lpVtbl->Load(file, argv[2], STGM_READ))) { printf("no shortcut\n"); return 1; }
    link->lpVtbl->GetPath(link, path, MAX_PATH, NULL, 0);
    printf("%s %ls\n", GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES ? "nowhere" : "there", path);
    return 0;
}
