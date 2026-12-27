/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* exefile-probe.c: what the shell makes of program files, for scripts/wexbuild-root/x11-exefile.sh (B391).
 * A copy whose name begins with "target" only writes one line to <its own path>.log: who started it, in which directory, with which
 * command line. Under any other name:
 *   launch HOW FILE [PARAMETERS [DIRECTORY]]   starts FILE. HOW: plain, open, runas, .exe or exefile (as the class), .exe:runas,
 *                                              idlist (as a double click in a folder window), menu:VERB (the item's context menu; no parameters)
 *   info FILE...         type, and whether the picture is the general one of a document
 *   menu FILE            the verbs of the context menu, the default one with a star
 *   assoc                what AssocQueryString and FindExecutable say
 *   link LNK TARGET ARGS a shortcut that names no icon
 *   time DIRECTORY       how long the pictures of its files take
 * Build: x86_64-w64-mingw32-gcc -municode -o exefile-probe.exe exefile-probe.c -lshell32 -lshlwapi -lole32 -luuid -lntdll */
#define COBJMACROS
#include <windows.h>
#include <winternl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdio.h>

static void parent_name(WCHAR *name, DWORD size)
{
    ULONG_PTR info[6];   /* PROCESS_BASIC_INFORMATION; the last is InheritedFromUniqueProcessId */
    WCHAR path[MAX_PATH];
    DWORD len = MAX_PATH;
    HANDLE process;

    lstrcpynW(name, L"?", size);
    if (NtQueryInformationProcess(GetCurrentProcess(), ProcessBasicInformation, info, sizeof(info), NULL)) return;
    if (!(process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)info[5]))) return;
    if (QueryFullProcessImageNameW(process, 0, path, &len)) lstrcpynW(name, PathFindFileNameW(path), size);
    CloseHandle(process);
}

static int target(const WCHAR *self)
{
    WCHAR log[MAX_PATH + 4], line[4096], cwd[MAX_PATH], parent[MAX_PATH];
    char utf8[8192];
    DWORD written;
    HANDLE file;
    int len;

    parent_name(parent, MAX_PATH);
    GetCurrentDirectoryW(MAX_PATH, cwd);
    swprintf(line, 4096, L"parent=%ls|cwd=%ls|cmd=%ls\n", parent, cwd, GetCommandLineW());
    len = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), NULL, NULL) - 1;
    swprintf(log, ARRAYSIZE(log), L"%ls.log", self);
    file = CreateFileW(log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    WriteFile(file, utf8, len, &written, NULL);
    CloseHandle(file);
    return 0;
}

static HRESULT item_menu(const WCHAR *path, IContextMenu **menu)
{
    PIDLIST_ABSOLUTE pidl;
    PCUITEMID_CHILD child;
    IShellFolder *folder;
    HRESULT hr;

    if (FAILED(hr = SHParseDisplayName(path, NULL, &pidl, 0, NULL))) return hr;
    if (SUCCEEDED(hr = SHBindToParent(pidl, &IID_IShellFolder, (void **)&folder, &child)))
    {
        hr = IShellFolder_GetUIObjectOf(folder, NULL, 1, &child, &IID_IContextMenu, NULL, (void **)menu);
        IShellFolder_Release(folder);
    }
    ILFree(pidl);
    return hr;
}

/* prints the menu, or invokes the item of the verb */
static int use_menu(const WCHAR *path, const WCHAR *invoke, const WCHAR *dir)
{
    CMINVOKECOMMANDINFOEX info = { sizeof(info), CMIC_MASK_UNICODE };
    WCHAR verb[64];
    IContextMenu *menu;
    HMENU popup = CreatePopupMenu();
    UINT id, dflt;
    int i, ret = 1;

    if (FAILED(item_menu(path, &menu)) || FAILED(IContextMenu_QueryContextMenu(menu, popup, 0, 1, 0x7fff, CMF_NORMAL))) return 1;
    dflt = GetMenuDefaultItem(popup, FALSE, 0);
    for (i = 0; i < GetMenuItemCount(popup); i++)
    {
        id = GetMenuItemID(popup, i);
        verb[0] = 0;
        if (!id || id == ~0u || FAILED(IContextMenu_GetCommandString(menu, id - 1, GCS_VERBW, NULL, (char *)verb, 64)) || !verb[0]) continue;
        if (!invoke) printf("%ls%ls ", verb, id == dflt ? L"*" : L"");
        else if (!lstrcmpiW(verb, invoke))
        {
            info.lpVerb = MAKEINTRESOURCEA(id - 1);
            info.lpVerbW = MAKEINTRESOURCEW(id - 1);
            info.lpDirectoryW = dir;
            info.nShow = SW_SHOWNORMAL;
            ret = FAILED(IContextMenu_InvokeCommand(menu, (CMINVOKECOMMANDINFO *)&info));
            Sleep(3000);   /* the program is to find its parent */
            break;
        }
    }
    if (!invoke) { printf("\n"); ret = 0; }
    IContextMenu_Release(menu);
    DestroyMenu(popup);
    return ret;
}

static int launch(const WCHAR *how, const WCHAR *file, const WCHAR *params, const WCHAR *dir)
{
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    WCHAR class[32];

    if (!wcsncmp(how, L"menu:", 5)) return use_menu(file, how + 5, dir);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = file;
    sei.lpParameters = params;
    sei.lpDirectory = dir;
    sei.nShow = SW_SHOWNORMAL;
    if (!wcscmp(how, L"idlist"))
    {
        sei.fMask |= SEE_MASK_INVOKEIDLIST;
        sei.lpFile = NULL;
        if (FAILED(SHParseDisplayName(file, NULL, (PIDLIST_ABSOLUTE *)&sei.lpIDList, 0, NULL))) return 1;
    }
    else if (how[0] == '.' || !wcsncmp(how, L"exefile", 7))
    {
        lstrcpynW(class, how, ARRAYSIZE(class));
        if (wcschr(class, ':')) { *wcschr(class, ':') = 0; sei.lpVerb = wcschr(how, ':') + 1; }
        sei.fMask |= SEE_MASK_CLASSNAME;
        sei.lpClass = class;
    }
    else if (wcscmp(how, L"plain")) sei.lpVerb = how;
    if (!ShellExecuteExW(&sei)) { printf("ShellExecuteEx failed: %lu\n", GetLastError()); return 1; }
    if (!sei.hProcess) { Sleep(3000); return 0; }   /* a shortcut's: as above */
    WaitForSingleObject(sei.hProcess, 20000);
    return 0;
}

static void info(const WCHAR *file)
{
    SHFILEINFOW general, own, byname;

    SHGetFileInfoW(L"file.nothing-knows-this", FILE_ATTRIBUTE_NORMAL, &general, sizeof(general), SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX);
    memset(&own, 0, sizeof(own)); memset(&byname, 0, sizeof(byname));
    SHGetFileInfoW(file, 0, &own, sizeof(own), SHGFI_SYSICONINDEX | SHGFI_TYPENAME);
    SHGetFileInfoW(file, FILE_ATTRIBUTE_NORMAL, &byname, sizeof(byname), SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_TYPENAME);
    printf("%ls: %ls, %s picture; by name: %ls, %s picture\n", PathFindFileNameW(file), own.szTypeName,
           own.iIcon == general.iIcon ? "general" : "own", byname.szTypeName, byname.iIcon == general.iIcon ? "general" : "own");
}

static int assoc(void)
{
    static const struct { ASSOCSTR str; const char *name; } queries[] =
    {
        { ASSOCSTR_COMMAND, "command" }, { ASSOCSTR_EXECUTABLE, "executable" }, { ASSOCSTR_FRIENDLYDOCNAME, "type" },
        { ASSOCSTR_FRIENDLYAPPNAME, "program" }, { ASSOCSTR_DEFAULTICON, "icon" },
    };
    WCHAR text[MAX_PATH], class[64];
    LONG size = sizeof(class);
    DWORD len;
    HRESULT hr;
    int i;

    if (RegQueryValueW(HKEY_CLASSES_ROOT, L".exe", class, &size)) wcscpy(class, L"(no key)");
    printf("class: %ls\n", class);
    for (i = 0; i < ARRAYSIZE(queries); i++)
    {
        len = MAX_PATH; text[0] = 0;
        hr = AssocQueryStringW(0, queries[i].str, L".exe", NULL, text, &len);
        printf("%s: %08lx %ls\n", queries[i].name, hr, FAILED(hr) ? L"" : text);
    }
    text[0] = 0;
    hr = (HRESULT)(INT_PTR)FindExecutableW(L"notepad.exe", NULL, text);
    printf("FindExecutable: %s %ls\n", hr > 32 ? "found" : "failed", text);
    return 0;
}

static int make_link(const WCHAR *path, const WCHAR *to, const WCHAR *args)
{
    IShellLinkW *link;
    IPersistFile *file;
    HRESULT hr;

    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link))) return 1;
    IShellLinkW_SetPath(link, to);
    IShellLinkW_SetArguments(link, args);
    IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file);
    hr = IPersistFile_Save(file, path, TRUE);
    IPersistFile_Release(file);
    IShellLinkW_Release(link);
    return FAILED(hr);
}

static int time_pictures(const WCHAR *dir)
{
    WCHAR path[MAX_PATH];
    WIN32_FIND_DATAW data;
    LARGE_INTEGER start, end, freq;
    SHFILEINFOW sfi;
    HANDLE find;
    int count = 0;

    QueryPerformanceFrequency(&freq);
    SHGetFileInfoW(L"x.txt", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi), SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX);
    QueryPerformanceCounter(&start);
    swprintf(path, MAX_PATH, L"%ls\\*.exe", dir);
    if ((find = FindFirstFileW(path, &data)) == INVALID_HANDLE_VALUE) return 1;
    do
    {
        swprintf(path, MAX_PATH, L"%ls\\%ls", dir, data.cFileName);
        SHGetFileInfoW(path, 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX);
        count++;
    } while (FindNextFileW(find, &data));
    FindClose(find);
    QueryPerformanceCounter(&end);
    printf("%d programs: %d ms\n", count, (int)((end.QuadPart - start.QuadPart) * 1000 / freq.QuadPart));
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    WCHAR self[MAX_PATH];
    int i;

    GetModuleFileNameW(NULL, self, MAX_PATH);
    if (!wcsnicmp(PathFindFileNameW(self), L"target", 6)) return target(self);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (argc > 3 && !wcscmp(argv[1], L"launch"))
        return launch(argv[2], argv[3], argc > 4 ? argv[4] : NULL, argc > 5 ? argv[5] : NULL);
    if (argc > 2 && !wcscmp(argv[1], L"info")) { for (i = 2; i < argc; i++) info(argv[i]); return 0; }
    if (argc > 2 && !wcscmp(argv[1], L"menu")) return use_menu(argv[2], NULL, NULL);
    if (argc > 1 && !wcscmp(argv[1], L"assoc")) return assoc();
    if (argc > 4 && !wcscmp(argv[1], L"link")) return make_link(argv[2], argv[3], argv[4]);
    if (argc > 2 && !wcscmp(argv[1], L"time")) return time_pictures(argv[2]);
    fprintf(stderr, "usage: see the head of exefile-probe.c\n");
    return 2;
}
