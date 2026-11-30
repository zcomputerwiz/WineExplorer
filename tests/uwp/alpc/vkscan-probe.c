/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): VkKeyScanExW for the characters 0 to 0x2ff with the calling thread's keyboard layout and
 * with the US layout 0x04090409, as Notepad's Windows App SDK input code asks them when the Edit menu opens (B169), plus
 * GetKeyboardLayoutList. Prints one line per character whose results differ from "no key" (-1), so the output of
 * Windows and Wine can be compared with diff.
 * Build (mingw): x86_64-w64-mingw32-gcc -O2 -o vkscan-probe.exe vkscan-probe.c
 */
#include <windows.h>
#include <stdio.h>

int main(void)
{
    HKL layouts[32], current = GetKeyboardLayout(0), us = (HKL)(ULONG_PTR)0x04090409;
    int count = GetKeyboardLayoutList(32, layouts), i;
    unsigned int ch;

    printf("layout %p, %d in the list:", current, count);
    for (i = 0; i < count; i++) printf(" %p", layouts[i]);
    printf("\n");
    for (ch = 0; ch < 0x300; ch++)
    {
        SHORT a = VkKeyScanExW((WCHAR)ch, current), b = VkKeyScanExW((WCHAR)ch, us);

        if (a != -1 || b != -1) printf("%04x current %04x us %04x\n", ch, (unsigned short)a, (unsigned short)b);
    }
    return 0;
}
