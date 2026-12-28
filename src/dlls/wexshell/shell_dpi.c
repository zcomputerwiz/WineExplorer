/*
 * The shell's measures at the DPI it is shown at
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The shell is per-monitor DPI aware, so nobody stretches its windows: on X11 it has to draw everything for the DPI of the
 * system itself.  Fonts and GetSystemMetrics() come out right by themselves, sizes of our own do not.
 */
#include "shell_dpi.h"
#include "wexres.h"
#include <vssym32.h>

static UINT monitor_dpi;

UINT shell_dpi(void)
{
    return monitor_dpi ? monitor_dpi : wexres_dpi(NULL);
}

void shell_dpi_set(UINT dpi)
{
    if (dpi) monitor_dpi = dpi;
}

int shell_scale(int pixels)
{
    return wexres_scale(pixels, shell_dpi());
}

int shell_metric(int index)
{
    return wexres_metric(index, monitor_dpi);
}

/* The font for messages as it is set now, by the style or by the user.  Fonts are kept for 96 DPI, or in points. */
static BOOL read_message_font(LOGFONTW *font)
{
    DWORD size = sizeof(*font);

    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop\\WindowMetrics", L"MessageFont", RRF_RT_REG_BINARY, NULL, font, &size) ||
        size != sizeof(*font) || !font->lfHeight || !font->lfFaceName[0]) return FALSE;
    font->lfFaceName[LF_FACESIZE - 1] = 0;
    font->lfCharSet = DEFAULT_CHARSET;
    font->lfHeight = font->lfHeight > 0 ? -MulDiv(font->lfHeight, shell_dpi(), 72) : MulDiv(font->lfHeight, shell_dpi(), USER_DEFAULT_SCREEN_DPI);
    return TRUE;
}

BOOL shell_nonclient_metrics(NONCLIENTMETRICSW *metrics)
{
    BOOL ret;
    LOGFONTW font;

    metrics->cbSize = sizeof(*metrics);
    ret = monitor_dpi ? SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(*metrics), metrics, 0, monitor_dpi)
                      : SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(*metrics), metrics, 0);
    /* these stay those the program was started with (BINT-173); the modern bar has other fonts than most styles and reads the setting */
    if (ret && theme_taskbar_sizes()->tray_icon && read_message_font(&font)) metrics->lfMessageFont = metrics->lfStatusFont = font;
    return ret;
}

void shell_plate_rect(RECT *rect)
{
    InflateRect(rect, -TASKBAR_SIZE(plate_side), -TASKBAR_SIZE(plate_edge));
}

void shell_draw_plate(HDC hdc, const WCHAR *classes, const RECT *place, BOOL hot, BOOL pressed)
{
    RECT plate = *place;
    HTHEME theme;

    if ((!hot && !pressed) || !theme_taskbar_sizes()->tray_icon || !(theme = theme_open(NULL, classes))) return;
    shell_plate_rect(&plate);
    DrawThemeBackground(theme, hdc, TP_BUTTON, pressed ? TS_PRESSED : TS_HOT, &plate, NULL);
    CloseThemeData(theme);
}

/* the style chooses its picture by the DPI: that one has the right size already */
static BOOL picture_for_dpi(HTHEME theme, int part, int state)
{
    int value;

    if (SUCCEEDED(GetThemeEnumValue(theme, part, state, TMT_IMAGESELECTTYPE, &value)) && value == IST_DPI) return TRUE;
    return SUCCEEDED(GetThemeInt(theme, part, state, TMT_MINDPI1, &value));
}

BOOL shell_theme_part_size(HTHEME theme, HDC hdc, int part, int state, SIZE *size)
{
    if (FAILED(GetThemePartSize(theme, hdc, part, state, NULL, TS_TRUE, size))) return FALSE;
    if (!picture_for_dpi(theme, part, state))
    {
        size->cx = shell_scale(size->cx);
        size->cy = shell_scale(size->cy);
    }
    return TRUE;
}

void shell_draw_theme_part(HTHEME theme, HDC hdc, int part, int state, const RECT *rect)
{
    int dpi = shell_dpi(), cx = rect->right - rect->left, cy = rect->bottom - rect->top, sizing = ST_STRETCH, scaling = TSST_NONE;
    RECT natural = { 0, 0, MulDiv(cx, USER_DEFAULT_SCREEN_DPI, dpi), MulDiv(cy, USER_DEFAULT_SCREEN_DPI, dpi) };
    XFORM transform = { 0 };
    int mode;

    GetThemeEnumValue(theme, part, state, TMT_SIZINGTYPE, &sizing);
    GetThemeEnumValue(theme, part, state, TMT_TRUESIZESCALINGTYPE, &scaling);
    if (dpi == USER_DEFAULT_SCREEN_DPI || sizing != ST_TRUESIZE || scaling == TSST_DPI || natural.right <= 0 || natural.bottom <= 0 ||
        picture_for_dpi(theme, part, state))
    {
        DrawThemeBackground(theme, hdc, part, state, rect, NULL);
        return;
    }
    transform.eM11 = (float)cx / natural.right;
    transform.eM22 = (float)cy / natural.bottom;
    transform.eDx = rect->left;
    transform.eDy = rect->top;
    mode = SetGraphicsMode(hdc, GM_ADVANCED);
    if (SetWorldTransform(hdc, &transform)) DrawThemeBackground(theme, hdc, part, state, &natural, NULL);
    ModifyWorldTransform(hdc, NULL, MWT_IDENTITY);
    SetGraphicsMode(hdc, mode);
}
