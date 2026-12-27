/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Programs' notifications in the shell (docs/uwp/TOAST_DESIGN.md): what waits, what is shown and what the program is
 * told. Everything here runs on the taskbar's thread; systray.c draws the balloon tip.
 */

#ifndef WEXSHELL_TOASTS_H
#define WEXSHELL_TOASTS_H

#include <windows.h>

#define TOAST_BALLOON_TITLE_MAX 99      /* what a tooltip's title takes on Windows */
#define TOAST_BALLOON_TEXT_MAX  700     /* a part of the text, and the line that says whose it is */

/* toasts.c, for systray.c */
extern void toasts_start( HWND window, UINT message );
extern void toasts_stop(void);
extern void toasts_take_requests(void);         /* message arrived */
extern void toasts_balloon_ended( BOOL by_user, BOOL clicked );
extern void toasts_pump(void);                  /* no balloon is shown: is there a notification for it? */

/* systray.c, for toasts.c */
extern BOOL systray_can_show_toast(void);
extern BOOL systray_has_waiting_balloon(void);
extern BOOL systray_show_toast( const WCHAR *title, const WCHAR *text, const WCHAR *source, HICON image, UINT timeout_ms );
extern void systray_hide_toast(void);

#endif /* WEXSHELL_TOASTS_H */
