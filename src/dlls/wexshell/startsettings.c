/*
 * WineExplorer Desktop Environment - Start menu settings, pinned programs and most frequently used programs
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdlib.h>
#include <wchar.h>
#include <windows.h>
#include <shlwapi.h>

#include "startsettings.h"

static const WCHAR advanced_key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
static const WCHAR pinned_key[] = L"Software\\WineExplorer\\StartMenu\\Pinned";
static const WCHAR mfu_key[] = L"Software\\WineExplorer\\StartMenu\\Mfu";
static const WCHAR general_key[] = L"Software\\WineExplorer\\StartMenu";
static const WCHAR programs_key[] = L"Software\\WineExplorer\\StartMenu\\Programs";

#define HIDDEN 0xffffffff

/* the programs the Start menu offers before the user's own launches fill the list */
static const WCHAR *const default_mfu[] = { L"wmplayer.exe", L"notepad.exe", L"calc.exe", L"mspaint.exe", L"cmd.exe" };

static struct { const WCHAR *name; size_t offset; int def; } const value_table[] =
{
    { L"Start_ShowMyComputer", offsetof(START_SETTINGS, my_computer), START_LINK },
    { L"Start_ShowMyDocs", offsetof(START_SETTINGS, my_docs), START_LINK },
    { L"Start_ShowMyMusic", offsetof(START_SETTINGS, my_music), START_LINK },
    { L"Start_ShowMyPics", offsetof(START_SETTINGS, my_pics), START_LINK },
    { L"Start_ShowNetPlaces", offsetof(START_SETTINGS, net_places), START_LINK },
    { L"Start_ShowControlPanel", offsetof(START_SETTINGS, control_panel), START_LINK },
    { L"Start_ShowNetConn", offsetof(START_SETTINGS, connect_to), START_MENU },
    { L"Start_ShowPrinters", offsetof(START_SETTINGS, printers), START_LINK },
    { L"Start_ShowHelp", offsetof(START_SETTINGS, help), START_LINK },
    { L"Start_ShowSearch", offsetof(START_SETTINGS, search), START_LINK },
    { L"Start_ShowRun", offsetof(START_SETTINGS, run), START_LINK },
    { L"Start_ShowSetProgramAccessAndDefaults", offsetof(START_SETTINGS, program_access), START_LINK },
    { L"Start_ShowRecentDocs", offsetof(START_SETTINGS, recent_docs), START_MENU },
    { L"Start_MinMFU", offsetof(START_SETTINGS, min_mfu), 6 },
    { L"Start_LargeMFUIcons", offsetof(START_SETTINGS, large_icons), 1 },
    { L"Start_NotifyNewApps", offsetof(START_SETTINGS, notify_new_apps), 1 },
};

void startsettings_load(START_SETTINGS *s)
{
    HKEY key;
    unsigned int i;
    DWORD val, size;

    for (i = 0; i < ARRAY_SIZE(value_table); i++) *(int *)((char *)s + value_table[i].offset) = value_table[i].def;
    s->show_internet = s->show_email = TRUE;
    s->hover_open = TRUE;
    /* "Display as a menu" for the places only exists where there is a folder to open (the rest is a link) */
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, advanced_key, 0, KEY_READ, &key))
    {
        for (i = 0; i < ARRAY_SIZE(value_table); i++)
        {
            size = sizeof(val);
            if (!RegQueryValueExW(key, value_table[i].name, NULL, NULL, (BYTE *)&val, &size))
                *(int *)((char *)s + value_table[i].offset) = val;
        }
        RegCloseKey(key);
    }
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, general_key, 0, KEY_READ, &key))
    {
        size = sizeof(val);
        if (!RegQueryValueExW(key, L"ShowInternet", NULL, NULL, (BYTE *)&val, &size)) s->show_internet = val != 0;
        size = sizeof(val);
        if (!RegQueryValueExW(key, L"ShowEmail", NULL, NULL, (BYTE *)&val, &size)) s->show_email = val != 0;
        size = sizeof(val);
        if (!RegQueryValueExW(key, L"HoverOpen", NULL, NULL, (BYTE *)&val, &size)) s->hover_open = val != 0;
        RegCloseKey(key);
    }
    if (s->min_mfu < 0) s->min_mfu = 0;
    if (s->min_mfu > 30) s->min_mfu = 30;
}

void startsettings_save(const START_SETTINGS *s)
{
    HKEY key;
    unsigned int i;
    DWORD val;

    if (!RegCreateKeyExW(HKEY_CURRENT_USER, advanced_key, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL))
    {
        for (i = 0; i < ARRAY_SIZE(value_table); i++)
        {
            val = *(const int *)((const char *)s + value_table[i].offset);
            RegSetValueExW(key, value_table[i].name, 0, REG_DWORD, (BYTE *)&val, sizeof(val));
        }
        RegCloseKey(key);
    }
    if (!RegCreateKeyExW(HKEY_CURRENT_USER, general_key, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL))
    {
        val = s->show_internet; RegSetValueExW(key, L"ShowInternet", 0, REG_DWORD, (BYTE *)&val, sizeof(val));
        val = s->show_email; RegSetValueExW(key, L"ShowEmail", 0, REG_DWORD, (BYTE *)&val, sizeof(val));
        val = s->hover_open; RegSetValueExW(key, L"HoverOpen", 0, REG_DWORD, (BYTE *)&val, sizeof(val));
        RegCloseKey(key);
    }
}

/* the identity of a program: programs of the Windows directory by file name, others by full path, lower case */
static void program_key(const WCHAR *path, WCHAR *key)
{
    WCHAR windir[MAX_PATH];

    lstrcpynW(key, path, MAX_PATH);
    GetWindowsDirectoryW(windir, MAX_PATH);
    if (!StrCmpNIW(path, windir, lstrlenW(windir))) lstrcpynW(key, PathFindFileNameW(path), MAX_PATH);
    CharLowerW(key);
}

void startprograms_title(const WCHAR *path, WCHAR *title, int len)
{
    static const struct { const WCHAR *exe, *name; } known[] =
    {
        { L"notepad.exe", L"Notepad" }, { L"calc.exe", L"Calculator" }, { L"mspaint.exe", L"Paint" },
        { L"cmd.exe", L"Command Prompt" }, { L"wmplayer.exe", L"Windows Media Player" }, { L"wordpad.exe", L"WordPad" },
        { L"explorer.exe", L"Windows Explorer" }, { L"iexplore.exe", L"Internet Explorer" },
    };
    const WCHAR *file = PathFindFileNameW(path);
    unsigned int i;
    WCHAR *dot;

    for (i = 0; i < ARRAY_SIZE(known); i++)
        if (!lstrcmpiW(file, known[i].exe)) { lstrcpynW(title, known[i].name, len); return; }
    lstrcpynW(title, file, len);
    if ((dot = wcsrchr(title, '.'))) *dot = 0;
}

/* ---- pinned programs: values "0000", "0001" ... with "path|title"; numbers may be missing ----
 * Each program is written and deleted by itself: a list that is written anew loses what it could not hold or read. */

#define PINNED_MAX 100

static LSTATUS read_pinned(HKEY key, int number, START_PROGRAM *program)
{
    WCHAR name[8], data[MAX_PATH + 100], *bar;
    DWORD size = sizeof(data);
    LSTATUS ret;

    swprintf(name, ARRAY_SIZE(name), L"%04d", number);
    if ((ret = RegQueryValueExW(key, name, NULL, NULL, (BYTE *)data, &size))) return ret;
    memset(program, 0, sizeof(*program));
    if ((bar = wcschr(data, '|'))) { *bar++ = 0; lstrcpynW(program->title, bar, ARRAY_SIZE(program->title)); }
    lstrcpynW(program->path, data, MAX_PATH);
    if (!program->title[0]) startprograms_title(program->path, program->title, ARRAY_SIZE(program->title));
    program->pinned = TRUE;
    return ERROR_SUCCESS;
}

static LSTATUS write_pinned(HKEY key, int number, const WCHAR *path, const WCHAR *title)
{
    WCHAR name[8], data[MAX_PATH + 100];

    swprintf(name, ARRAY_SIZE(name), L"%04d", number);
    swprintf(data, ARRAY_SIZE(data), L"%s|%s", path, title);
    return RegSetValueExW(key, name, 0, REG_SZ, (BYTE *)data, (lstrlenW(data) + 1) * sizeof(WCHAR));
}

static void delete_pinned(HKEY key, int number)
{
    WCHAR name[8];

    swprintf(name, ARRAY_SIZE(name), L"%04d", number);
    RegDeleteValueW(key, name);
}

/* moves the programs down over the missing numbers and returns the first free one; what cannot be read stays where it is */
static int close_pinned_gaps(HKEY key)
{
    START_PROGRAM program, other;
    int i, next = 0;

    for (i = 0; i < PINNED_MAX; i++)
    {
        if (read_pinned(key, i, &program)) continue;
        while (next < i && read_pinned(key, next, &other) != ERROR_FILE_NOT_FOUND) next++;
        if (next == i) continue;
        if (write_pinned(key, next, program.path, program.title)) break;
        delete_pinned(key, i);
    }
    while (next < PINNED_MAX && read_pinned(key, next, &other) != ERROR_FILE_NOT_FOUND) next++;
    return next;
}

int startprograms_pinned(START_PROGRAM *out, int max)
{
    HKEY key;
    int n = 0, i;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, pinned_key, 0, KEY_READ, &key)) return 0;
    for (i = 0; i < PINNED_MAX && n < max; i++)
        if (!read_pinned(key, i, &out[n])) n++;
    RegCloseKey(key);
    return n;
}

BOOL startprograms_is_pinned(const WCHAR *path)
{
    START_PROGRAM program;
    WCHAR a[MAX_PATH], b[MAX_PATH];
    BOOL found = FALSE;
    HKEY key;
    int i;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, pinned_key, 0, KEY_READ, &key)) return FALSE;
    program_key(path, a);
    for (i = 0; i < PINNED_MAX && !found; i++)
    {
        if (read_pinned(key, i, &program)) continue;
        program_key(program.path, b);
        found = !lstrcmpW(a, b);
    }
    RegCloseKey(key);
    return found;
}

/* puts a program at the end of the list; when the list is full, nothing changes */
void startprograms_pin(const WCHAR *path, const WCHAR *title)
{
    START_PROGRAM program;
    HKEY key;
    int i, next = 0;

    if (startprograms_is_pinned(path)) return;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, pinned_key, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL)) return;
    for (i = 0; i < PINNED_MAX; i++)
        if (read_pinned(key, i, &program) != ERROR_FILE_NOT_FOUND) next = i + 1;
    if (next == PINNED_MAX) next = close_pinned_gaps(key);
    if (next < PINNED_MAX)
    {
        /* as long as they are read again */
        lstrcpynW(program.path, path, ARRAY_SIZE(program.path));
        lstrcpynW(program.title, title, ARRAY_SIZE(program.title));
        write_pinned(key, next, program.path, program.title);
    }
    RegCloseKey(key);
}

void startprograms_unpin(const WCHAR *path)
{
    START_PROGRAM program;
    WCHAR a[MAX_PATH], b[MAX_PATH];
    HKEY key;
    int i;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, pinned_key, 0, KEY_READ | KEY_WRITE, &key)) return;
    program_key(path, a);
    for (i = 0; i < PINNED_MAX; i++)
    {
        if (read_pinned(key, i, &program)) continue;
        program_key(program.path, b);
        if (!lstrcmpW(a, b)) delete_pinned(key, i);
    }
    RegCloseKey(key);
}

/* ---- most frequently used ---- */

typedef struct { WCHAR path[MAX_PATH]; DWORD count; } MFU_ENTRY;

static int compare_mfu(const void *a, const void *b)
{
    DWORD x = ((const MFU_ENTRY *)a)->count, y = ((const MFU_ENTRY *)b)->count;
    return x < y ? 1 : x > y ? -1 : 0;
}

static BOOL list_has(const START_PROGRAM *out, int n, const WCHAR *path)
{
    WCHAR a[MAX_PATH], b[MAX_PATH];
    int i;

    program_key(path, a);
    for (i = 0; i < n; i++)
    {
        program_key(out[i].path, b);
        if (!lstrcmpW(a, b)) return TRUE;
    }
    return FALSE;
}

static BOOL is_hidden(const WCHAR *path)
{
    HKEY key;
    WCHAR k[MAX_PATH];
    DWORD val = 0, size = sizeof(val);

    program_key(path, k);
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, mfu_key, 0, KEY_READ, &key))
    {
        if (RegQueryValueExW(key, k, NULL, NULL, (BYTE *)&val, &size)) val = 0;
        RegCloseKey(key);
    }
    return val == HIDDEN;
}

int startprograms_mfu(START_PROGRAM *out, int max)
{
    START_PROGRAM *pinned = HeapAlloc(GetProcessHeap(), 0, PINNED_MAX * sizeof(*pinned));
    MFU_ENTRY *entries = HeapAlloc(GetProcessHeap(), 0, 200 * sizeof(*entries));
    int np = pinned ? startprograms_pinned(pinned, PINNED_MAX) : 0, n = 0, count = 0, i;
    HKEY key;

    if (entries && !RegOpenKeyExW(HKEY_CURRENT_USER, mfu_key, 0, KEY_READ, &key))
    {
        for (i = 0; count < 200; i++)
        {
            DWORD nlen = MAX_PATH, size = sizeof(DWORD), type;
            if (RegEnumValueW(key, i, entries[count].path, &nlen, NULL, &type, (BYTE *)&entries[count].count, &size)) break;
            if (type == REG_DWORD && entries[count].count != HIDDEN && entries[count].count > 0) count++;
        }
        RegCloseKey(key);
    }
    if (entries) qsort(entries, count, sizeof(*entries), compare_mfu);
    for (i = 0; i < count && n < max; i++)
    {
        if (list_has(pinned, np, entries[i].path) || list_has(out, n, entries[i].path)) continue;
        memset(&out[n], 0, sizeof(out[n]));
        lstrcpynW(out[n].path, entries[i].path, MAX_PATH);
        startprograms_title(out[n].path, out[n].title, ARRAY_SIZE(out[n].title));
        n++;
    }
    for (i = 0; i < (int)ARRAY_SIZE(default_mfu) && n < max; i++)
    {
        if (list_has(pinned, np, default_mfu[i]) || list_has(out, n, default_mfu[i]) || is_hidden(default_mfu[i])) continue;
        memset(&out[n], 0, sizeof(out[n]));
        lstrcpynW(out[n].path, default_mfu[i], MAX_PATH);
        startprograms_title(out[n].path, out[n].title, ARRAY_SIZE(out[n].title));
        n++;
    }
    HeapFree(GetProcessHeap(), 0, entries);
    HeapFree(GetProcessHeap(), 0, pinned);
    return n;
}

void startprograms_count_launch(const WCHAR *path)
{
    HKEY key;
    WCHAR k[MAX_PATH];
    DWORD val = 0, size = sizeof(val);

    if (!path || !path[0]) return;
    /* only programs count, not documents or folders */
    if (!PathMatchSpecW(path, L"*.exe") && !PathMatchSpecW(path, L"*.lnk")) return;
    program_key(path, k);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, mfu_key, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL)) return;
    if (RegQueryValueExW(key, k, NULL, NULL, (BYTE *)&val, &size)) val = 0;
    if (val != HIDDEN)
    {
        val++;
        RegSetValueExW(key, k, 0, REG_DWORD, (BYTE *)&val, sizeof(val));
    }
    RegCloseKey(key);
}

void startprograms_remove_from_list(const WCHAR *path)
{
    HKEY key;
    WCHAR k[MAX_PATH];
    DWORD val = HIDDEN;

    program_key(path, k);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, mfu_key, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL)) return;
    RegSetValueExW(key, k, 0, REG_DWORD, (BYTE *)&val, sizeof(val));
    RegCloseKey(key);
}

void startprograms_clear_list(void)
{
    RegDeleteTreeW(HKEY_CURRENT_USER, mfu_key);
}

/* ---- newly installed programs ----
 * The shortcuts that All Programs has had, each a value named by its path: 0, or the time when it came while it is new. The value of
 * the folder itself says that the folder has been read once: what is in it then is not new. */

#define MAX_KNOWN_PROGRAMS 2000

static int __cdecl compare_paths(const void *a, const void *b)
{
    return wcscmp(a, b);
}

static BOOL get_program_time(HKEY key, const WCHAR *name, ULONGLONG *came)
{
    DWORD type, size = sizeof(*came);
    LSTATUS err = RegQueryValueExW(key, name, NULL, &type, (BYTE *)came, &size);

    if (err || type != REG_QWORD || size != sizeof(*came)) *came = 0;   /* a damaged value: known */
    return !err || err == ERROR_MORE_DATA;
}

static void set_program_time(HKEY key, const WCHAR *name, ULONGLONG came)
{
    RegSetValueExW(key, name, 0, REG_QWORD, (BYTE *)&came, sizeof(came));
}

void startprograms_find_new(const WCHAR *folder, const WCHAR *const *paths, unsigned int count, BOOL complete, BOOL *is_new)
{
    WCHAR root[MAX_PATH], name[MAX_PATH], (*names)[MAX_PATH];
    DWORD index = 0, size, len;
    ULONGLONG now, came;
    unsigned int i;
    BOOL first;
    HKEY key;

    memset(is_new, 0, count * sizeof(*is_new));
    if (count > MAX_KNOWN_PROGRAMS || !(names = malloc((count + 1) * sizeof(*names)))) return;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, programs_key, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL))
    {
        free(names);
        return;
    }
    GetSystemTimeAsFileTime((FILETIME *)&now);
    lstrcpynW(root, folder, MAX_PATH);
    CharLowerW(root);
    first = !get_program_time(key, root, &came);
    for (i = 0; i < count; i++)
    {
        lstrcpynW(names[i], paths[i], MAX_PATH);
        CharLowerW(names[i]);
        if (!get_program_time(key, names[i], &came)) set_program_time(key, names[i], came = first ? 0 : now);
        is_new[i] = came && now - came < NEW_PROGRAM_DAYS * 24 * 3600 * (ULONGLONG)10000000;
    }
    /* last: a shell that ends before, or another one that reads at the same time, takes the shortcuts for old ones too */
    if (first && complete) set_program_time(key, root, 0);

    /* One that was removed is new when it comes back. A folder without any may be one that is not there for the moment. */
    qsort(names, count, sizeof(*names), compare_paths);
    while (count && complete && (len = ARRAY_SIZE(name), !RegEnumValueW(key, index, name, &len, NULL, NULL, NULL, NULL)))
    {
        size = wcslen(root);
        if (wcsncmp(name, root, size) || name[size] != '\\' || bsearch(name, names, count, sizeof(*names), compare_paths)) index++;
        else if (RegDeleteValueW(key, name)) break;
    }
    RegCloseKey(key);
    free(names);
}

/* a program that has been started is not new any more */
void startprograms_not_new(const WCHAR *path)
{
    WCHAR name[MAX_PATH];
    HKEY key;

    lstrcpynW(name, path, MAX_PATH);
    CharLowerW(name);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, programs_key, 0, KEY_READ | KEY_WRITE, &key)) return;
    if (!RegQueryValueExW(key, name, NULL, NULL, NULL, NULL)) set_program_time(key, name, 0);
    RegCloseKey(key);
}

/* ---- registered Internet / E-mail clients (Software\Clients\<category>) ---- */

static void enum_clients_root(HKEY root, const WCHAR *clients, const WCHAR *category, START_CLIENT *out, int *count, int max)
{
    WCHAR base[256];
    HKEY key;
    DWORD i;

    swprintf(base, ARRAY_SIZE(base), L"%s\\%s", clients, category);
    if (RegOpenKeyExW(root, base, 0, KEY_READ, &key)) return;

    for (i = 0; *count < max; i++)
    {
        WCHAR sub[128], path[384], cmd_path[420], name[128], cmd[MAX_PATH * 2];
        DWORD sub_len = ARRAY_SIZE(sub), size;
        LSTATUS err;
        int j;

        err = RegEnumKeyExW(key, i, sub, &sub_len, NULL, NULL, NULL, NULL);
        if (err == ERROR_MORE_DATA) continue;   /* a longer name than any program uses */
        if (err) break;
        for (j = 0; j < *count; j++)
            if (!wcsicmp(out[j].key, sub)) break;
        if (j < *count) continue;

        memset(&out[*count], 0, sizeof(out[*count]));
        lstrcpynW(out[*count].key, sub, ARRAY_SIZE(out[*count].key));

        swprintf(path, ARRAY_SIZE(path), L"%s\\%s", base, sub);
        /* RRF_RT_REG_SZ takes an expandable string too, expanded; asking for that type as well is an error */
        name[0] = 0;
        size = sizeof(name);
        if (RegGetValueW(root, path, NULL, RRF_RT_REG_SZ, NULL, name, &size) || !name[0])
            lstrcpynW(name, sub, ARRAY_SIZE(name));
        lstrcpynW(out[*count].name, name, ARRAY_SIZE(out[*count].name));

        swprintf(cmd_path, ARRAY_SIZE(cmd_path), L"%s\\shell\\open\\command", path);
        cmd[0] = 0;
        size = sizeof(cmd);
        if (!RegGetValueW(root, cmd_path, NULL, RRF_RT_REG_SZ, NULL, cmd, &size))
            lstrcpynW(out[*count].cmd, cmd, ARRAY_SIZE(out[*count].cmd));

        (*count)++;
    }
    RegCloseKey(key);
}

int startclients_enum(const WCHAR *category, START_CLIENT *out, int max)
{
    int count = 0;

    enum_clients_root(HKEY_CURRENT_USER, L"Software\\Clients", category, out, &count, max);
    enum_clients_root(HKEY_LOCAL_MACHINE, L"Software\\Clients", category, out, &count, max);
    /* where a 32-bit program's setup registers it */
    enum_clients_root(HKEY_LOCAL_MACHINE, L"Software\\Wow6432Node\\Clients", category, out, &count, max);
    return count;
}

BOOL startclients_get_default(const WCHAR *category, WCHAR *key, int len)
{
    WCHAR path[256];
    DWORD size;

    key[0] = 0;
    swprintf(path, ARRAY_SIZE(path), L"Software\\Clients\\%s", category);
    size = len * sizeof(WCHAR);
    if (!RegGetValueW(HKEY_CURRENT_USER, path, NULL, RRF_RT_REG_SZ, NULL, key, &size) && key[0])
        return TRUE;
    size = len * sizeof(WCHAR);
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, path, NULL, RRF_RT_REG_SZ, NULL, key, &size) && key[0])
        return TRUE;
    key[0] = 0;
    return FALSE;
}

void startclients_set_default(const WCHAR *category, const WCHAR *key)
{
    WCHAR path[256];

    swprintf(path, ARRAY_SIZE(path), L"Software\\Clients\\%s", category);
    RegSetKeyValueW(HKEY_CURRENT_USER, path, NULL, REG_SZ, key, (lstrlenW(key) + 1) * sizeof(WCHAR));
}

BOOL startclients_resolve(const WCHAR *category, START_CLIENT *out)
{
    START_CLIENT list[32];
    WCHAR def[128];
    int n, i;

    n = startclients_enum(category, list, ARRAY_SIZE(list));
    if (n <= 0) return FALSE;
    if (startclients_get_default(category, def, ARRAY_SIZE(def)))
    {
        for (i = 0; i < n; i++)
        {
            if (!wcsicmp(list[i].key, def))
            {
                *out = list[i];
                return TRUE;
            }
        }
    }
    *out = list[0];
    return TRUE;
}

void startclients_split_cmd(const WCHAR *cmd, WCHAR *exe, int exe_len, WCHAR *args, int args_len)
{
    const WCHAR *p = cmd;
    int i = 0;

    exe[0] = 0;
    args[0] = 0;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '"')
    {
        p++;
        while (*p && *p != '"' && i < exe_len - 1) exe[i++] = *p++;
        if (*p == '"') p++;
    }
    else
    {
        int first = 0;   /* the end of the first word */
        const WCHAR *rest = NULL;

        /* a path with spaces and no quotes: the first part that is a file, as CreateProcess looks for it */
        for (; *p && i < exe_len - 1; exe[i++] = *p++)
        {
            if (*p != ' ' && *p != '\t') continue;
            exe[i] = 0;
            if (!rest) { rest = p; first = i; }
            if (PathFileExistsW(exe) && !PathIsDirectoryW(exe)) break;
        }
        exe[i] = 0;
        if (rest && !PathFileExistsW(exe)) { p = rest; i = first; }
    }
    exe[i] = 0;
    while (*p == ' ' || *p == '\t') p++;
    lstrcpynW(args, p, args_len);
}
