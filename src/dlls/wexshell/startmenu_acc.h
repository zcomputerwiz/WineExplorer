/*
 * WineExplorer - what the Start menu with two columns tells programs that read the screen
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef __WEXSHELL_STARTMENU_ACC_H
#define __WEXSHELL_STARTMENU_ACC_H

#include <windows.h>

/* an entry, as the menu gives it (startmenu_view.c) */
struct start_entry
{
    const WCHAR *name;          /* NULL: a separator */
    const WCHAR *description;   /* the second line, or NULL */
    const WCHAR *help;          /* the info tip, or NULL */
    RECT rc;                    /* on the screen */
    BOOL gray;
    BOOL submenu, submenu_open;
    BOOL focus, mouse;
    BOOL offscreen;             /* scrolled out */
};

/* 0 while the menu is closed */
int  startmenu_entry_count(void);
BOOL startmenu_entry(int idx, struct start_entry *entry);
void startmenu_menu_entry(struct start_entry *entry);     /* the menu itself */
int  startmenu_entry_at(POINT pt);                        /* of the screen; -1: none */
BOOL startmenu_entry_set_focus(int idx);                  /* and brings it into view */
/* asks for an entry to be run and comes back at once: what it opens may wait for the user */
BOOL startmenu_entry_run(int idx);

/* the answer to WM_GETOBJECT; 0: not ours */
LRESULT startmenu_acc_object(HWND hwnd, WPARAM wparam, LPARAM lparam);

#endif
