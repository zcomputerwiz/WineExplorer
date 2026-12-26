/*
 * User Accounts (nusrmgr.cpl): what its files share
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef __NUSRMGR_H
#define __NUSRMGR_H

#include <windows.h>

#define PICTURE_SIZE   48     /* as on the Welcome screen and the Start menu */
#define FULL_NAME_MAX  256
#define LOGON_NAME_MAX 32     /* the accounts helper's limit, and WEX_ACCOUNT_CHARS */

struct account
{
    char    id[64];                       /* the logon name in UTF-8, for wexhost */
    WCHAR   name[64];                     /* the logon name */
    WCHAR   display[FULL_NAME_MAX + 1];   /* the full name; the logon name when there is none */
    BOOL    admin, blank, logged_on, own;
    HBITMAP picture;                      /* PICTURE_SIZE square */
};

extern HINSTANCE nusrmgr_instance;
extern const WCHAR *get_string( UINT id );   /* one of a few buffers used in turn */

/* accounts.c */
extern DWORD accounts_load( struct account **accounts, unsigned int *count );   /* sorted by name; the own one is always there */
extern void accounts_free( struct account *accounts, unsigned int count );
extern BOOL accounts_have_rights( void );
extern BOOL account_name_valid( const WCHAR *name );
extern void account_suggest_name( const WCHAR *full, const struct account *accounts, unsigned int count,
                                  WCHAR *name );                                 /* name: LOGON_NAME_MAX + 1 characters */
extern DWORD account_create( const WCHAR *name, const WCHAR *full, const WCHAR *password );   /* a limited account */
extern DWORD account_set_full_name( const struct account *account, const WCHAR *full );
extern DWORD account_set_password( const struct account *account, const WCHAR *password );   /* a reset; empty: none */
extern DWORD account_set_admin( const WCHAR *name, BOOL admin );
extern DWORD account_delete( HWND owner, const struct account *account, BOOL delete_files );
extern const WCHAR *account_error_text( DWORD err );

/* pictures.c (GDI+ must be started); a picture from a file: wexres.h */
extern unsigned int picture_default_count( void );
extern HBITMAP picture_default( unsigned int index, int size );
extern DWORD picture_set( HWND owner, const struct account *account, HBITMAP bitmap );

#endif /* __NUSRMGR_H */
