/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#ifndef WEX_DESKTOP_PICTURES_H
#define WEX_DESKTOP_PICTURES_H

#include <windows.h>

/* The pictures of the desktop's files, read apart from their names: a shortcut's picture is in its target, which may not answer. */
struct desktop_picture;

/* For the window's thread. A picture that was asked for is released by the caller, whether it has come or not. */
struct desktop_picture *desktop_picture_ask(const WCHAR *path, BOOL shortcut, int size);
int desktop_picture_size(const struct desktop_picture *picture);
/* FALSE while it has not been read; the icon is the caller's, NULL when there is none */
BOOL desktop_picture_take(struct desktop_picture *picture, HICON *icon);
void desktop_picture_release(struct desktop_picture *picture);
/* gives the readers their work: after asking, and as long as something is waited for */
void desktop_pictures_start(void);
void desktop_pictures_stop(void);

/* For any job, before it asks shell32 for the picture of a file that can be a shortcut: waits until its target answers. */
void desktop_picture_wait_for_target(const WCHAR *path);

/* What is shown until then: the picture of a folder, a shortcut or the type of a file. For a job: it reads the registry and icon files. */
HICON desktop_kind_picture(const WCHAR *name, DWORD attributes, int size);

#endif
