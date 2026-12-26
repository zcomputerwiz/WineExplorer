/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * shellres-threads-test.exe [SECONDS]: four threads take icons from the theme's pack while the main thread drops the packs again and
 * again, as the shell does when the theme changes. Without the lock in wexres's shellres.c it crashes, or a thread that comes while
 * another loads the pack gets shell32's picture instead of the pack's.
 * It needs a pack: C:\windows\Resources\Icons\xpres_shell32.dll with icon 900 that shell32.dll does not have; in the test
 * a copy of wexres.dll or any DLL with other icons does (PACK_ICON names an id that only the pack has).
 * Build: x86_64-w64-mingw32-gcc -Wall -o shellres-threads-test.exe shellres-threads-test.c -luser32; the last line is PASS or FAIL. */
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

static HICON (__cdecl *module_icon)(const WCHAR *, int, int);
static HICON (__cdecl *icon)(int, int);
static void (__cdecl *reset)(void);
static volatile LONG stop, loaded, missed;
static int pack_icon;

static DWORD WINAPI reader(void *arg)
{
    while (!stop)
    {
        HICON own = module_icon(L"shell32", pack_icon, 16), any = icon(4, 16);

        if (own) DestroyIcon(own);
        if (any) DestroyIcon(any);
        InterlockedIncrement(own ? &loaded : &missed);
    }
    return 0;
}

int main(int argc, char **argv)
{
    DWORD end = GetTickCount() + 1000 * (argc > 1 ? atoi(argv[1]) : 10);
    HMODULE module = LoadLibraryA("wexres.dll");
    HANDLE threads[4];
    unsigned int i, resets = 0;
    char id[16];

    if (!module || !(module_icon = (void *)GetProcAddress(module, "shellres_module_icon")) ||
        !(icon = (void *)GetProcAddress(module, "shellres_icon")) || !(reset = (void *)GetProcAddress(module, "shellres_reset")))
    {
        printf("FAIL no wexres.dll\n");
        return 1;
    }
    pack_icon = GetEnvironmentVariableA("PACK_ICON", id, sizeof(id)) ? atoi(id) : 900;
    if (!module_icon(L"shell32", pack_icon, 16))
    {
        printf("FAIL the pack has no icon %d\n", pack_icon);
        return 1;
    }
    for (i = 0; i < ARRAYSIZE(threads); i++) threads[i] = CreateThread(NULL, 0, reader, NULL, 0, NULL);
    for (; (int)(end - GetTickCount()) > 0; resets++) reset();
    stop = 1;
    WaitForMultipleObjects(ARRAYSIZE(threads), threads, TRUE, INFINITE);
    printf("%s %u resets, %ld icons from the pack, %ld times none\n", missed || !loaded ? "FAIL" : "PASS", resets, loaded, missed);
    return missed || !loaded;
}
