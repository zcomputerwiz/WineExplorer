/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#ifndef WEX_SHELL_MODULE_H
#define WEX_SHELL_MODULE_H
#include <windows.h>
extern HINSTANCE explorer_hInstance;
/* A measure of the shell, given for 96 DPI, at the DPI of the taskbar: the text and the icons follow that as well */
int shell_scale(int px);
int shell_dpi(void);
BOOL shell_metrics(NONCLIENTMETRICSW *ncm);   /* with cbSize set: the fonts at that DPI */
#endif
