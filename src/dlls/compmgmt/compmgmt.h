/*
 * Computer Management - what the console and the snap-in nodes share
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

#ifndef __COMPMGMT_PRIVATE_H
#define __COMPMGMT_PRIVATE_H

#include <windef.h>
#include <winbase.h>
#include <winuser.h>

extern HINSTANCE compmgmt_module;

/* the text of a string resource, in one of a ring of buffers */
const WCHAR *cm_string( UINT id );

/* a change was refused for want of rights: offers to open the console again as an administrator, and does so
 * (the console then closes). Returns TRUE when the new console was started. */
BOOL cm_offer_elevation( HWND owner );

/* the Services node (services.c) */
enum
{
    SVC_CAN_START = 1, SVC_CAN_STOP = 2, SVC_CAN_PAUSE = 4, SVC_CAN_RESUME = 8, SVC_CAN_RESTART = 16, SVC_SELECTED = 32
};

HWND svc_create_view( HWND parent );
void svc_refresh( HWND list );
void svc_free( HWND list );
DWORD svc_commands( HWND list );                          /* the SVC_ flags the selected service allows */
void svc_command( HWND list, HWND owner, UINT command );   /* IDM_SVC_START ... IDM_SVC_PROPERTIES */
void svc_context_menu( HWND list, HWND owner, int x, int y );

/* the Users and Groups nodes (users.c): one list view, filled with the accounts or with the groups */
enum { USR_SELECTED = 1, USR_CAN_NEW = 2, USR_CAN_CHANGE = 4 };

HWND usr_create_view( HWND parent );
DWORD usr_show( HWND list, BOOL groups );                  /* the error of the netapi32 call; 0 when the list is filled */
void usr_free( HWND list );
DWORD usr_commands( HWND list );                           /* the USR_ flags */
BOOL usr_command( HWND list, HWND owner, UINT command );   /* IDM_USR_*; TRUE when the list should be filled again */
void usr_context_menu( HWND list, HWND owner, int x, int y );
const WCHAR *usr_error_text( DWORD err );
DWORD usr_read_error( DWORD err );

/* Event Viewer (events.c): one pane that shows a log, or with index -1 the list of them. The logs are entries of the tree
 * below the snap-in's node; the pane has them add, select and remove theirs through the cm_ functions here. */
#define EVT_MAX_VIEWS 64

HWND evt_create_view( HWND parent );
int evt_view_count( void );
const WCHAR *evt_view_name( int index );
HICON evt_log_icon( void );
void evt_show( int index );
void evt_hide( void );                                     /* stops reading */
void evt_refresh( void );
void evt_command( HWND owner, UINT command );              /* IDM_EVT_*, IDM_PROPERTIES and IDM_EXPORT */
void evt_update_action( HMENU menu, BOOL shown );          /* the snap-in's commands at the top of the Action menu */
void evt_fill_view_menu( HMENU menu );
void evt_tree_menu( HWND owner, int x, int y );
BOOL evt_dialog_message( MSG *msg );                       /* TRUE when the message was for the open Find window */

void cm_add_log( int index );
void cm_select_log( int index );                           /* -1: the snap-in's own node */
void cm_remove_log( int index );

#endif
