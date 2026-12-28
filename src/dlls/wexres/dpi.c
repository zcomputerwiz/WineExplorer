/*
 * Measures for the DPI a window is shown at
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Every size in pixels in our modules is meant for 96 DPI and goes through wexres_scale().  The taskbar and what belongs to it
 * ask shell_dpi.h in wexshell, which knows the taskbar's monitor and uses these.
 */
#include <windows.h>
#include "wexres.h"

UINT wexres_dpi(HWND hwnd)
{
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;

    if (!dpi) dpi = GetDpiForSystem();
    return dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
}

int wexres_scale(int pixels, UINT dpi)
{
    return MulDiv(pixels, dpi, USER_DEFAULT_SCREEN_DPI);
}

int wexres_metric(int index, UINT dpi)
{
    return dpi ? GetSystemMetricsForDpi(index, dpi) : GetSystemMetrics(index);
}
