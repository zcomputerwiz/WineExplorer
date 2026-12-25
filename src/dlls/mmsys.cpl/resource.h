/*
 * Wine mmsys.cpl resource definitions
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

#ifndef __WINE_MMSYS_RESOURCE_H
#define __WINE_MMSYS_RESOURCE_H

#define IDS_CPL_NAME             1
#define IDS_CPL_INFO             2
#define IDS_SND_NONE             10
#define IDS_SND_DEFAULT_SCHEME   11
#define IDS_SND_NO_SOUNDS        12
#define IDS_SND_SCHEME_EMPTY     13
#define IDS_SND_SCHEME_BUILTIN   14
#define IDS_SND_SAVE_FAIL        15
#define IDS_SND_APPLY_FAIL       16

#define IDS_EVENT_ASTERISK       30
#define IDS_EVENT_CLOSE          31
#define IDS_EVENT_HAND           32
#define IDS_EVENT_DEFAULT        33
#define IDS_EVENT_CONNECT        34
#define IDS_EVENT_DISCONNECT     35
#define IDS_EVENT_EXCLAMATION    36
#define IDS_EVENT_EXIT           37
#define IDS_EVENT_MAXIMIZE       38
#define IDS_EVENT_MENUCOMMAND    39
#define IDS_EVENT_MENUPOPUP      40
#define IDS_EVENT_MINIMIZE       41
#define IDS_EVENT_MAIL           42
#define IDS_EVENT_OPEN           43
#define IDS_EVENT_GPFAULT        44
#define IDS_EVENT_QUESTION       45
#define IDS_EVENT_RESTOREDOWN    46
#define IDS_EVENT_RESTOREUP      47
#define IDS_EVENT_START          48
#define IDS_EVENT_LOGOFF         49
#define IDS_EVENT_LOGON          50

#define IDI_CPL_MMSYS            100
#define IDI_SYSSOUND             101
#define IDI_PLAYBACK             102

#define IDB_VOLSPKR              201
#define IDB_PLAY                 202
#define IDB_STOP                 203

#define IDD_PAGE_VOLUME          301
#define IDD_PAGE_SOUNDS          302
#define IDD_PAGE_AUDIO           303
#define IDD_SND_SAVESCHEME       304

/* Volume Page Controls */
#define IDC_VOL_DEVICENAME       1001
#define IDC_VOL_SLIDER           1002
#define IDC_VOL_MUTE             1003
#define IDC_VOL_SYSTRAY          1004
#define IDC_VOL_SPKR_SETUP       1005
#define IDC_VOL_SPKR_VOL         1006
#define IDC_VOL_SPKR_ADV         1007
#define IDC_VOL_SPKR_ICON        1008

/* Sounds Page Controls */
#define IDC_SND_SCHEME           1101
#define IDC_SND_SAVEAS           1102
#define IDC_SND_DELETE           1103
#define IDC_SND_EVENTS           1104
#define IDC_SND_FILE             1105
#define IDC_SND_BROWSE           1106
#define IDC_SND_PLAY             1107
#define IDC_SND_STOP             1108
#define IDC_SND_SCHEMENAME       1109

/* Audio Page Controls */
#define IDC_AUD_PLAYBACK         1201
#define IDC_AUD_VOL_PLAY         1202
#define IDC_AUD_RECORD           1203
#define IDC_AUD_VOL_REC          1204
#define IDC_AUD_MIDI             1205

#endif /* __WINE_MMSYS_RESOURCE_H */
