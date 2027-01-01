/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2027 WineExplorer contributors
 *
 * Black-box probe (32-bit Windows): bytes of arguments that DelegateInput (user32, ordinal 2503) and UndelegateInput (2504) remove,
 * called with zeros only (the calls fail).
 * Build: i686-w64-mingw32-gcc -O1 -static -o delegateinput-pops32.exe delegateinput-pops32.c
 */
#include <windows.h>
#include <stdio.h>

static int __attribute__((noinline)) pops(void *fn, DWORD *result)
{
    static const DWORD zero[16]; const DWORD *src = zero; int left;
    asm volatile("movl %%esp, %%ebx\n\tsubl $64, %%esp\n\tmovl %%esp, %%edi\n\tmovl $16, %%ecx\n\tcld\n\trep movsl\n\tcall *%%eax\n\t"
                 "movl %%ebx, %%ecx\n\tsubl %%esp, %%ecx\n\tmovl %%ebx, %%esp"
                 : "=a"(*result), "=c"(left), "+S"(src) : "0"(fn) : "ebx", "edi", "edx", "memory", "cc");
    return 64 - left;
}

int main(void)
{
    HMODULE module = LoadLibraryW(L"user32.dll"); static const int ordinals[] = {2503, 2504}; int i; DWORD result;

    for (i = 0; i < 2; i++)
    {
        void *fn = (void *)GetProcAddress(module, (const char *)(ULONG_PTR)ordinals[i]);
        if (!fn) { printf("%d: not exported\n", ordinals[i]); continue; }
        SetLastError(0); printf("%d: ", ordinals[i]); fflush(stdout); i = i; { int n = pops(fn, &result); printf("%d bytes, returned %lx, error %lu\n", n, result, GetLastError()); }
    }
    return 0;
}
