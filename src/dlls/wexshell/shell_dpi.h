/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The one place that gives the shell its measures, for the taskbar's monitor (wexres.h has the plain part, for any window): every constant in pixels in this module is meant for 96 DPI and goes
 * through shell_scale().  At 96 DPI all of them return what they were given, so nothing moves there.
 */
#ifndef WEX_SHELL_DPI_H
#define WEX_SHELL_DPI_H
#include <windows.h>
#include <uxtheme.h>
#include "wextheme.h"

UINT shell_dpi(void);                   /* the system's DPI, or that of the taskbar's monitor after shell_dpi_set() */
void shell_dpi_set(UINT dpi);           /* the taskbar follows its monitor (Wayland with waylanddpi) */
int shell_scale(int pixels);
#define TASKBAR_SIZE(name) shell_scale(theme_taskbar_sizes()->name)   /* a size of the present style, see wextheme.h */
int shell_metric(int index);            /* GetSystemMetrics for shell_dpi() */
BOOL shell_nonclient_metrics(NONCLIENTMETRICSW *metrics);
/* A part of a visual style that is as large as its picture (a button, an arrow, a gripper), for shell_dpi().  Windows styles of
 * the time have pictures for 96 DPI only, which uxtheme does not stretch; a style that brings larger ones keeps them. */
BOOL shell_theme_part_size(HTHEME theme, HDC hdc, int part, int state, SIZE *size);
void shell_draw_theme_part(HTHEME theme, HDC hdc, int part, int state, const RECT *rect);
void shell_plate_rect(RECT *rect);      /* from the place of a button to what is painted of it, by the present style */
/* the plate of a toolbar's button, for a style that has them (tray_icon in wextheme.h); nothing otherwise */
void shell_draw_plate(HDC hdc, const WCHAR *classes, const RECT *place, BOOL hot, BOOL pressed);
#endif
