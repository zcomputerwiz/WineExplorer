/*
 * The Start menu's pinned programs: none gets lost by pinning or unpinning another (BINT-154)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The probe contains the shell's own code (src/dlls/wexshell/startsettings.c) and needs no desktop. It works in a key of its own,
 * which it deletes at the end: the user's list is not touched.
 * Each check is a line PASS or FAIL, the last line is RESULT and the number of failures.
 * Build, in scripts: x86_64-w64-mingw32-gcc -Wall -O2 -o pinned-programs-probe.exe pinned-programs-probe.c -lshlwapi
 * (and with i686-w64-mingw32-gcc); run with wine.
 */

#define __USE_MINGW_ANSI_STDIO 0    /* the shell's %s is a wide string, as with Windows' own runtime */
#include <stddef.h>
#include <stdio.h>
#include <windows.h>
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif
#include "../src/dlls/wexshell/startsettings.c"

#define LIMIT 100   /* what the shell reads */

static const WCHAR test_key[] = L"Software\\WineExplorer\\PinnedProgramsProbe";
static START_PROGRAM list[LIMIT + 20];
static int failures;

static void check(BOOL ok, const char *what, int got, int want)
{
    if (!ok) failures++;
    printf("%s %s: %d, expected %d\n", ok ? "PASS" : "FAIL", what, got, want);
}

static WCHAR *program(int n)
{
    static WCHAR path[MAX_PATH];
    swprintf(path, ARRAY_SIZE(path), L"C:\\Programs\\Tool%d.exe", n);
    return path;
}

static void pin(int n)
{
    WCHAR title[32];
    swprintf(title, ARRAY_SIZE(title), L"Tool %d", n);
    startprograms_pin(program(n), title);
}

static void start_with(int count)
{
    int i;
    RegDeleteTreeW(HKEY_CURRENT_USER, pinned_key);
    for (i = 0; i < count; i++) pin(i);
}

/* the list is exactly these programs, in this order; -1 ends them */
static void check_list(const char *what, const int *want)
{
    int n = startprograms_pinned(list, ARRAY_SIZE(list)), i, same = 0, count;

    for (count = 0; want[count] >= 0; count++) if (count < n && !lstrcmpW(list[count].path, program(want[count]))) same++;
    check(n == count && same == count, what, n, count);
    if (n == count && same != count)
        for (i = 0; i < n; i++)
            if (lstrcmpW(list[i].path, program(want[i]))) { printf("     place %d has %ls, not %d\n", i, list[i].path, want[i]); break; }
}

/* 0 ... count - 1 without one, and then the last ones */
static const int *numbers(int count, int without, int last)
{
    static int want[LIMIT + 20];
    int i, n = 0;

    for (i = 0; i < count; i++) if (i != without) want[n++] = i;
    if (last >= 0) want[n++] = last;
    want[n] = -1;
    return want;
}

static void set_raw(int number, const WCHAR *data)
{
    HKEY key;
    WCHAR name[8];

    swprintf(name, ARRAY_SIZE(name), L"%04d", number);
    RegCreateKeyExW(HKEY_CURRENT_USER, pinned_key, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL);
    RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)data, (lstrlenW(data) + 1) * sizeof(WCHAR));
    RegCloseKey(key);
}

static BOOL has_long_value(void)
{
    HKEY key;
    WCHAR name[8];
    DWORD size;
    int i;
    BOOL found = FALSE;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, pinned_key, 0, KEY_READ, &key)) return FALSE;
    for (i = 0; i < LIMIT; i++)
    {
        swprintf(name, ARRAY_SIZE(name), L"%04d", i);
        size = 0;
        if (!RegQueryValueExW(key, name, NULL, NULL, NULL, &size) && size > 2000) found = TRUE;
    }
    RegCloseKey(key);
    return found;
}

int main(void)
{
    static WCHAR long_data[1500];
    HKEY root;
    int i, n;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, test_key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &root, NULL) ||
        RegOverridePredefKey(HKEY_CURRENT_USER, root))
    {
        printf("FAIL no key of its own\nRESULT 1\n");
        return 1;
    }

    start_with(3);
    check_list("three programs", numbers(3, -1, -1));
    pin(1);
    startprograms_pin(L"C:\\PROGRAMS\\TOOL2.EXE", L"Tool 2");
    check_list("a pinned one is not pinned twice", numbers(3, -1, -1));
    startprograms_unpin(program(1));
    check_list("one unpinned", numbers(3, 1, -1));
    pin(7);
    check_list("a new one comes last, not into the gap", numbers(3, 1, 7));

    start_with(32);
    pin(32);
    check_list("the 33rd", numbers(33, -1, -1));

    RegDeleteTreeW(HKEY_CURRENT_USER, pinned_key);
    for (i = 0; i < 40; i++)
    {
        WCHAR data[100];
        swprintf(data, ARRAY_SIZE(data), L"%ls|Tool %d", program(i), i);
        set_raw(i, data);
    }
    check(startprograms_is_pinned(program(39)), "the 40th is known as pinned", startprograms_is_pinned(program(39)), 1);
    startprograms_count_launch(program(39));
    startprograms_count_launch(program(50));
    n = startprograms_mfu(list, 30);
    check(!list_has(list, n, program(39)), "the 40th is not among the most used too", list_has(list, n, program(39)), 0);
    check(list_has(list, n, program(50)), "one that is not pinned is", list_has(list, n, program(50)), 1);
    startprograms_unpin(program(5));
    check_list("one of 40 unpinned", numbers(40, 5, -1));

    start_with(LIMIT);
    check_list("as many as are read", numbers(LIMIT, -1, -1));
    pin(LIMIT);
    check_list("one more changes nothing", numbers(LIMIT, -1, -1));
    startprograms_unpin(program(10));
    pin(LIMIT + 1);
    check_list("room again: last in the list", numbers(LIMIT, 10, LIMIT + 1));

    /* a value the shell cannot read is not its to delete */
    start_with(LIMIT);
    startprograms_unpin(program(10));
    startprograms_unpin(program(50));
    for (i = 0; i < (int)ARRAY_SIZE(long_data) - 1; i++) long_data[i] = 'x';
    set_raw(50, long_data);
    pin(LIMIT + 1);
    check(has_long_value(), "a value that is too long stays", has_long_value(), 1);
    n = startprograms_pinned(list, ARRAY_SIZE(list));
    check(n == LIMIT - 1, "with the others", n, LIMIT - 1);
    check(n && !lstrcmpW(list[n - 1].path, program(LIMIT + 1)), "and the new one is last", n, LIMIT - 1);
    startprograms_unpin(program(0));
    check(has_long_value(), "it stays when another goes", has_long_value(), 1);

    RegOverridePredefKey(HKEY_CURRENT_USER, NULL);
    RegCloseKey(root);
    RegDeleteTreeW(HKEY_CURRENT_USER, test_key);
    printf("RESULT %d\n", failures);
    return failures != 0;
}
