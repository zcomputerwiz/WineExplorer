/*
 * What the files of msgina.dll share
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */
#ifndef __MSGINA_PRIVATE_H
#define __MSGINA_PRIVATE_H

#include <windows.h>

extern HINSTANCE msgina_instance;                               /* power_mgmt.c */
extern void logon_draw_banner( const DRAWITEMSTRUCT *item );    /* logon.c */

#endif /* __MSGINA_PRIVATE_H */
