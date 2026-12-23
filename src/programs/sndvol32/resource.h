/*
 * Wine sndvol32 resource definitions
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#ifndef __WINE_SNDVOL32_RESOURCE_H
#define __WINE_SNDVOL32_RESOURCE_H

#define IDI_MIXER                 1
#define IDI_MUTE                  2
#define IDI_TRAY                  3
#define IDI_LSPEAKER              4
#define IDI_RSPEAKER              5

#define IDR_MIXERMENU             10
#define IDM_PROPERTIES            101
#define IDM_ADVANCED              102
#define IDM_EXIT                  103
#define IDM_HELPTOPICS            201
#define IDM_ABOUT                 202

#define IDD_MIXER_MAIN            500
#define IDD_TRAYMASTER            501
#define IDD_STRIP                 502
#define IDD_PROPERTIES            503

/* Controls: a strip of the mixer */
#define IDC_STRIP_NAME            1001
#define IDC_STRIP_BALANCE         1002
#define IDC_STRIP_VOLUME          1003
#define IDC_STRIP_MUTE            1004
#define IDC_STRIP_SELECT          1005
#define IDC_STRIP_LINE            1006

/* Properties */
#define IDC_PROP_DEVICE           1011
#define IDC_PROP_PLAYBACK         1012
#define IDC_PROP_RECORDING        1013
#define IDC_PROP_OTHER            1014
#define IDC_PROP_CONTROLS         1015

#define IDC_TRAY_VOLUME_LABEL     1101
#define IDC_TRAY_VOLUME_SLIDER    1102
#define IDC_TRAY_VOLUME_MUTE      1103

#endif /* __WINE_SNDVOL32_RESOURCE_H */
