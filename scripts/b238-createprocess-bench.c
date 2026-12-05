/*
 * WineExplorer Desktop Environment - B238 WO-0c CreateProcess burst benchmark (docs/PROTECTED_PROCESSES_WORK_ORDERS.md)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
/* B238 WO-0c: an installer-like burst of CreateProcess calls, each child waited for; prints the burst's wall time.
 * Usage: b238bench.exe COUNT CHILD.EXE     (CHILD.EXE: any small console program that exits at once)
 *        b238bench.exe child              (the probe as its own child: exits 0 at once)
 * Own test program (MinGW, 64- and 32-bit). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    LARGE_INTEGER f, t0, t1;
    int count, i, failed = 0;
    char cmd[MAX_PATH + 32];

    if (argc > 1 && !strcmp(argv[1], "child")) return 0;
    if (argc < 3) { fprintf(stderr, "usage: b238bench COUNT CHILD.EXE\n"); return 2; }
    count = atoi(argv[1]);
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (i = 0; i < count; i++)
    {
        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        snprintf(cmd, sizeof(cmd), "\"%s\" child", argv[2]);
        if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { failed++; continue; }
        WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    QueryPerformanceCounter(&t1);
    printf("BENCH bits=%d count=%d failed=%d ms=%.1f per_call_ms=%.2f\n", (int)sizeof(void *) * 8, count, failed,
           (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart,
           (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart / (count ? count : 1));
    return failed ? 1 : 0;
}
