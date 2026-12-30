/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#ifndef WEX_RES_H
#define WEX_RES_H
#include <windows.h>
#include <commctrl.h>

/* Immutable module identity for Win32 resource APIs; the DLL remains loaded. */
HMODULE WINAPI WexResModule(void);
HMODULE WINAPI WexResIconModule(void);
/* one of that module's icons in the size of the notification area: LoadIcon gives the large one, and many have a drawing of their
 * own for the small size. The caller destroys it. */
HICON wexres_small_icon(int id);
BOOL WINAPI WexResIconPath(WCHAR *path, DWORD count);
/* the picture of an account, SIZE x SIZE pixels, NULL when the file is none or too large (picture.c); path: the file,
 * unix path: AccountsService's IconFile */
HBITMAP wexres_account_picture(const WCHAR *path, int size);
HBITMAP wexres_unix_account_picture(const char *path, int size);
HICON wexres_unix_icon(const char *path, int size);   /* a PNG file, for the icons of Linux programs */

/* The shell's pictures by Windows' resource numbers (shellres.c): from the theme's icon pack, else Wine's shell32 and our own. The
 * caller deletes what it gets; NULL when there is none. */
HICON shellres_icon(int id, int size);                                    /* of shell32 */
HICON shellres_module_icon(const WCHAR *module, int id, int size);        /* of another module; from the pack only */
HICON shellres_app_icon(const WCHAR *exe, int size);                      /* of a program, by its file name; from the pack only */
/* An icon in a size that may not be its own: scaled first, because DrawIconEx leaves out or doubles pixels. shellres_scaled_icon()
 * gives NULL when the icon has the size already. */
void shellres_draw_icon(HDC hdc, int x, int y, HICON icon, int size);
HICON shellres_scaled_icon(HICON icon, int size);
HBITMAP shellres_bitmap(const WCHAR *module, int id, int fallback_id);    /* fallback_id: of explorer.exe, 0 for none */
HIMAGELIST shellres_image_strip(const WCHAR *module, int id, int fallback_id, int icon, COLORREF key);   /* a row of pictures, at the DPI */
HBITMAP shellres_style_bitmap(int id);                                    /* of the visual style's shellstyle.dll */
void shellres_premultiply(HBITMAP bitmap);                                /* for AlphaBlend; a bitmap without alpha becomes opaque */
HWND shellres_go_button(HWND parent, UINT id);                            /* an address bar's Go button; sends WM_COMMAND id */
int shellres_go_width(HWND go);
void shellres_reset(void);                                                /* the theme has changed */
BOOL shellres_has_pack(const WCHAR *module);
BOOL shellres_sync_shell_icons(void);                                     /* shell32's own icons to the pack's or back; TRUE if changed */
void shellres_reload_shell_icons(void);                                   /* then: this process's image list anew */

/* The DPI a window is shown at, or the system's for NULL; a size for 96 DPI at another one; a system metric (0: the system's
 * DPI).  See dpi.c. */
UINT wexres_dpi(HWND hwnd);
int wexres_scale(int pixels, UINT dpi);
int wexres_metric(int index, UINT dpi);

void shellfolder_open(int csidl, BOOL explore);
BOOL shellfolder_name(int csidl, WCHAR *name, int len);
HICON shellfolder_icon(int csidl, const WCHAR *state, int size);
const WCHAR *shellfolder_clsid(int csidl);
/* Style is caller state, never a pointer into the shell's settings. */
BOOL shellfolder_on_desktop_style(int csidl, int style);
void shellfolder_set_on_desktop_style(int csidl, BOOL show, int style);
int shellfolder_desktop_items_style(int *csidls, int max, int style);
void shellfolder_link_media_folders(void);
#endif
