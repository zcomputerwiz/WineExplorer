/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2027 WineExplorer contributors
 *
 * Black-box probe: which function is an export of user32.dll without a name? Many of them lead to a system call of win32u.dll, whose
 * exports have names: compares the address that GetProcAddress gives for the ordinal with the named exports of the module it lies in.
 * On 32-bit Windows it also prints the bytes of arguments that the function removes when it is called with zeros (ORDINAL!).
 * Build: i686-w64-mingw32-gcc -O1 -static -o user32-ordinal-name.exe user32-ordinal-name.c       usage: user32-ordinal-name ORDINAL[!]...
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __i386__
static int __attribute__((noinline)) pops(void *fn, DWORD *result)
{
    static const DWORD zero[16]; const DWORD *src = zero; int left;
    asm volatile("movl %%esp, %%ebx\n\tsubl $64, %%esp\n\tmovl %%esp, %%edi\n\tmovl $16, %%ecx\n\tcld\n\trep movsl\n\tcall *%%eax\n\t"
                 "movl %%ebx, %%ecx\n\tsubl %%esp, %%ecx\n\tmovl %%ebx, %%esp"
                 : "=a"(*result), "=c"(left), "+S"(src) : "0"(fn) : "ebx", "edi", "edx", "memory", "cc");
    return 64 - left;
}
#endif

int main(int argc, char **argv)
{
    HMODULE user32 = LoadLibraryW(L"user32.dll"), module; int i; DWORD n;

    GetDesktopWindow();
    for (i = 1; i < argc; i++)
    {
        BYTE *fn = (BYTE *)GetProcAddress(user32, (const char *)(ULONG_PTR)atoi(argv[i])), *base; char path[MAX_PATH] = "?"; const char *name = "no name";
        if (!fn) { printf("%s: not exported\n", argv[i]); continue; }
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const char *)fn, &module); GetModuleFileNameA(module, path, sizeof(path));
        base = (BYTE *)module;
        {
            IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
            IMAGE_EXPORT_DIRECTORY *dir = (IMAGE_EXPORT_DIRECTORY *)(base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress);
            DWORD *functions = (DWORD *)(base + dir->AddressOfFunctions), *names = (DWORD *)(base + dir->AddressOfNames); WORD *ordinals = (WORD *)(base + dir->AddressOfNameOrdinals);
            for (n = 0; n < dir->NumberOfNames; n++) if (base + functions[ordinals[n]] == fn) { name = (char *)base + names[n]; break; }
        }
        printf("%s: %s in %s", argv[i], name, strrchr(path, '\\') ? strrchr(path, '\\') + 1 : path); fflush(stdout);
#ifdef __i386__
        if (strchr(argv[i], '!')) { DWORD result; int bytes; SetLastError(0); bytes = pops(fn, &result); printf(", %d bytes, returned %lx, error %lu", bytes, result, GetLastError()); }
#endif
        printf("\n");
    }
    return 0;
}
