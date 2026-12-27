/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * The page for the Internet connection (oobe_wifi.c) */
#ifndef OOBE_WIFI_H
#define OOBE_WIFI_H

INT_PTR CALLBACK OobeConnectivityProc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam );
void LogOobe( const char *msg );   /* oobe.c */

#endif /* OOBE_WIFI_H */
