/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* Setup and the first start: a call to a system service whose answer comes too late has not failed. On a slow computer the service
 * still works, or is still being started. Only for calls that may be made twice. */
#ifndef __WEX_PATIENCE_H
#define __WEX_PATIENCE_H

#include <windows.h>
#include <stdbool.h>

#define WEX_PATIENCE_MS (60 * 60 * 1000)   /* in all, unless .limit has another number */
#define WEX_PATIENCE_SHORT (10 * 60 * 1000)   /* for a service that has little to do: the computer's name, the time zone */
#define WEX_PATIENCE_QUICK 10              /* so many answers in a row that were lost at once: the service crashes, it is not slow */

typedef struct { bool started; ULONGLONG start, call; int quick; DWORD limit; } WexPatience;

/* after a call that returned err: make it again? Begins with a WexPatience of zeros, but for .limit. */
static inline bool wex_try_again(WexPatience *patience, DWORD err)
{
    ULONGLONG now = GetTickCount64();

    if (err != ERROR_TIMEOUT) return false;
    if (!patience->started) {
        patience->started = true;
        patience->start = now;   /* (the first call's own time does not count) */
    }
    else if (now - patience->call > 5000) patience->quick = 0;
    if (++patience->quick > WEX_PATIENCE_QUICK || now - patience->start > (patience->limit ? patience->limit : WEX_PATIENCE_MS)) return false;
    Sleep(1000);
    patience->call = GetTickCount64();
    return true;
}

#endif /* __WEX_PATIENCE_H */
