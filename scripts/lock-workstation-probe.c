/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Test probe for Item 3: LockWorkStation().
 * Usage: lock-workstation-probe.exe [--burst N] [--non-interactive]
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

struct burst_ctx
{
    HANDLE go;
    volatile LONG ok_count;
    volatile LONG fail_count;
};

static DWORD WINAPI burst_thread(LPVOID param)
{
    struct burst_ctx *ctx = param;
    WaitForSingleObject(ctx->go, INFINITE);
    if (LockWorkStation())
        InterlockedIncrement(&ctx->ok_count);
    else
        InterlockedIncrement(&ctx->fail_count);
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    int burst = 0;
    BOOL non_interactive = FALSE;
    int i;

    for (i = 1; i < argc; i++)
    {
        if (!wcscmp(argv[i], L"--burst") && i + 1 < argc)
            burst = _wtoi(argv[++i]);
        else if (!wcscmp(argv[i], L"--non-interactive"))
            non_interactive = TRUE;
    }

    if (non_interactive)
    {
        HWINSTA ws = CreateWindowStationW(L"WexLockTestNonInt", 0, MAXIMUM_ALLOWED, NULL);
        BOOL ret;
        DWORD err;
        if (!ws)
        {
            printf("ERROR=CreateWindowStationW failed err=%lu\n", GetLastError());
            return 2;
        }
        if (!SetProcessWindowStation(ws))
        {
            printf("ERROR=SetProcessWindowStation failed err=%lu\n", GetLastError());
            CloseWindowStation(ws);
            return 2;
        }
        SetLastError(0);
        ret = LockWorkStation();
        err = GetLastError();
        printf("NONINT_RET=%d ERR=%lu ARCH=%u\n", ret, err, (unsigned)(sizeof(void *) * 8));
        CloseWindowStation(ws);
        return ret ? 1 : 0;
    }

    if (burst > 0)
    {
        struct burst_ctx ctx = {0};
        HANDLE *threads = calloc(burst, sizeof(*threads));
        ULONGLONG t0;
        ctx.go = CreateEventW(NULL, TRUE, FALSE, NULL);
        for (i = 0; i < burst; i++)
            threads[i] = CreateThread(NULL, 0, burst_thread, &ctx, 0, NULL);
        Sleep(50);
        t0 = GetTickCount64();
        SetEvent(ctx.go);
        for (i = 0; i < burst; i++)
        {
            WaitForSingleObject(threads[i], 10000);
            CloseHandle(threads[i]);
        }
        printf("BURST=%d OK=%ld FAIL=%ld ELAPSED_MS=%llu ARCH=%u\n",
               burst, ctx.ok_count, ctx.fail_count,
               (unsigned long long)(GetTickCount64() - t0),
               (unsigned)(sizeof(void *) * 8));
        free(threads);
        CloseHandle(ctx.go);
        return ctx.ok_count > 0 ? 0 : 1;
    }

    {
        ULONGLONG t0 = GetTickCount64();
        BOOL ret;
        DWORD err;
        SetLastError(0);
        ret = LockWorkStation();
        err = GetLastError();
        printf("LOCK_RET=%d ERR=%lu ELAPSED_MS=%llu ARCH=%u\n",
               ret, err, (unsigned long long)(GetTickCount64() - t0),
               (unsigned)(sizeof(void *) * 8));
        return ret ? 0 : 1;
    }
}
