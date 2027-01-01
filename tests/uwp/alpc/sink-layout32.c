/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2027 WineExplorer contributors
 *
 * Black-box probe (32-bit Windows): the layout of the block of NtCreateCompositionInputSink for 32-bit callers. The block is a size and
 * four entries, each with a kind (0 to 2) and a window of the caller (dlls/win32u/input.c of the Wine branch). Tries every place and
 * distance of the four windows in a block that is zero otherwise, then sets every other dword to 3, which is not a kind.
 * Build: i686-w64-mingw32-gcc -O1 -o sink-layout32.exe sink-layout32.c     (64 bit: x86_64-w64-mingw32-gcc; windows at 16 + 56 n)
 */
#include <windows.h>
#include <stdio.h>

int main(void)
{
    typedef LONG (WINAPI *create_t)(const void *, HANDLE *); typedef LONG (WINAPI *close_t)(HANDLE);
    HWND hwnd = CreateWindowW(L"static", L"sink", WS_POPUP, 0, 0, 10, 10, 0, 0, 0, 0); HMODULE module = LoadLibraryW(L"win32u.dll");
    create_t create = (create_t)GetProcAddress(module, "NtCreateCompositionInputSink"); close_t close = (close_t)GetProcAddress(module, "NtCloseCompositionInputSink");
    union { DWORD d[0x80]; BYTE b[0x200]; } block; HANDLE sink; LONG status; int first, stride, found_first = 0, found_stride = 0, i;

    if (!create || !close) { printf("not exported\n"); return 1; }
    for (first = 0; first <= 0x40; first += 4) for (stride = 4; stride <= 0x48; stride += 4)
    {
        memset(&block, 0, sizeof(block)); for (i = 0; i < 4; i++) *(HWND *)(block.b + first + i * stride) = hwnd;
        sink = 0; status = create(&block, &sink);
        if (!status) { printf("accepted: windows at %#x + %#x n\n", first, stride); close(sink); if (!found_stride) { found_first = first; found_stride = stride; } }
    }
    if (!found_stride) { printf("no layout accepted, last status %08lx\n", status); return 1; }
    for (i = 0; i < 0x40; i++)
    {
        int n, is_window = 0; for (n = 0; n < 4; n++) if (i * 4 >= found_first + n * found_stride && i * 4 < found_first + n * found_stride + (int)sizeof(HWND)) is_window = 1;
        if (is_window) continue;
        memset(&block, 0, sizeof(block)); for (n = 0; n < 4; n++) *(HWND *)(block.b + found_first + n * found_stride) = hwnd;
        block.d[i] = 3; sink = 0; status = create(&block, &sink); if (!status) close(sink); else printf("3 at %#x: %08lx\n", i * 4, status);
    }
    /* the size: the last bytes of a page that is followed by none */
    { BYTE *page = VirtualAlloc(NULL, 0x2000, MEM_RESERVE, PAGE_READWRITE); int size; VirtualAlloc(page, 0x1000, MEM_COMMIT, PAGE_READWRITE);
      memset(&block, 0, sizeof(block)); for (i = 0; i < 4; i++) *(HWND *)(block.b + found_first + i * found_stride) = hwnd;
      for (size = 4; size <= 0x140; size += 4) { memset(page, 0, 0x1000); memcpy(page + 0x1000 - size, &block, size); sink = 0; status = create(page + 0x1000 - size, &sink); if (!status) { close(sink); printf("smallest size %#x\n", size); break; } } }
    return 0;
}
