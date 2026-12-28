/*
 * Colours that have to be readable on what is behind them
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#include <windows.h>
#include "wextheme.h"

BOOL theme_is_high_contrast(void)
{
    HIGHCONTRASTW info = { sizeof(info) };

    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(info), &info, 0) && (info.dwFlags & HCF_HIGHCONTRASTON);
}

static double luminance(COLORREF color)
{
    double red = GetRValue(color) / 255.0, green = GetGValue(color) / 255.0, blue = GetBValue(color) / 255.0;

    /* the curve of sRGB, near enough as a square */
    return 0.2126 * red * red + 0.7152 * green * green + 0.0722 * blue * blue;
}

/* A contrast of 3 to 1, the least for large text; small text should have 4.5. It decides when a colour has to be replaced, and a
 * theme's own colours stay unless they are really bad. */
BOOL theme_readable(COLORREF text, COLORREF back)
{
    double a = luminance(text) + 0.05, b = luminance(back) + 0.05;

    return max(a, b) >= 3 * min(a, b);
}

COLORREF theme_link_color(COLORREF back)
{
    COLORREF link = GetSysColor(COLOR_HOTLIGHT), text = GetSysColor(COLOR_WINDOWTEXT);

    if (theme_readable(link, back)) return link;
    if (theme_readable(text, back)) return text;
    return theme_readable(RGB(255, 255, 255), back) ? RGB(255, 255, 255) : RGB(0, 0, 0);
}
