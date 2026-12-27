/*
 * WineExplorer host services - Linux programs (.desktop entries) through GIO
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

/* GIO reads the freedesktop menu entries (localized names, OnlyShowIn/NotShowIn for XDG_CURRENT_DESKTOP, Hidden,
 * NoDisplay, TryExec) and launches them (Exec field codes, Terminal=true, D-Bus activation) as GNOME and others do.
 * It is loaded at run time, so there is no build dependency; without it the calls return ERROR_NOT_SUPPORTED. */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <dlfcn.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include "wine/debug.h"
#include "wexhost_unix.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

typedef struct list_node { void *data; struct list_node *next, *prev; } GList;

static GList *(*p_g_app_info_get_all)(void);
static const char *(*p_g_app_info_get_id)(void *);
static const char *(*p_g_app_info_get_display_name)(void *);
static const char *(*p_g_app_info_get_description)(void *);
static int (*p_g_app_info_should_show)(void *);
static const char *(*p_g_desktop_app_info_get_categories)(void *);
static void *(*p_g_app_info_get_icon)(void *);
static char *(*p_g_icon_to_string)(void *);
static void *(*p_g_desktop_app_info_new)(const char *);
static int (*p_g_app_info_launch)(void *, GList *, void *, void **);
static void *(*p_g_app_launch_context_new)(void);
static void (*p_g_app_launch_context_setenv)(void *, const char *, const char *);
static void (*p_g_app_launch_context_unsetenv)(void *, const char *);
static void (*p_g_object_unref)(void *);
static void (*p_g_list_free)(GList *);
static void (*p_g_free)(void *);
static void (*p_g_error_free)(void *);

static pthread_once_t once = PTHREAD_ONCE_INIT;
static BOOL loaded;

static void load_gio(void)
{
    void *gio = dlopen( "libgio-2.0.so.0", RTLD_NOW ), *gobject = dlopen( "libgobject-2.0.so.0", RTLD_NOW );
    void *glib = dlopen( "libglib-2.0.so.0", RTLD_NOW );

    if (!gio || !gobject || !glib) goto failed;
#define LOAD(lib, name) if (!(p_##name = dlsym( lib, #name ))) goto failed;
    LOAD( gio, g_app_info_get_all )
    LOAD( gio, g_app_info_get_id )
    LOAD( gio, g_app_info_get_display_name )
    LOAD( gio, g_app_info_get_description )
    LOAD( gio, g_app_info_should_show )
    LOAD( gio, g_desktop_app_info_get_categories )
    LOAD( gio, g_app_info_get_icon )
    LOAD( gio, g_icon_to_string )
    LOAD( gio, g_desktop_app_info_new )
    LOAD( gio, g_app_info_launch )
    LOAD( gio, g_app_launch_context_new )
    LOAD( gio, g_app_launch_context_setenv )
    LOAD( gio, g_app_launch_context_unsetenv )
    LOAD( gobject, g_object_unref )
    LOAD( glib, g_list_free )
    LOAD( glib, g_free )
    LOAD( glib, g_error_free )
#undef LOAD
    loaded = TRUE;
    return;
failed:
    WARN( "GIO application services unavailable: %s\n", dlerror() );
    if (glib) dlclose( glib );
    if (gobject) dlclose( gobject );
    if (gio) dlclose( gio );
}

static void append_field( char **out, char *end, const char *text, size_t max_bytes, char separator )
{
    char *start = *out;
    size_t written = 0, avail;

    if (text && *out < end - 1)
    {
        avail = (size_t)(end - 1 - *out);
        if (avail > max_bytes) avail = max_bytes;
        while (*text && written < avail)
        {
            *(*out)++ = (*text == '\t' || *text == '\n' || *text == '\r') ? ' ' : *text;
            text++;
            written++;
        }
        /* Cut before a multi-byte UTF-8 character that would be left incomplete. */
        if (*text && ((unsigned char)*text & 0xc0) == 0x80)
        {
            while (*out > start && ((unsigned char)*(*out - 1) & 0xc0) == 0x80)
                (*out)--;
            if (*out > start) (*out)--;
        }
    }
    if (*out < end) *(*out)++ = separator;
}

/* One line per program: id, name, comment, categories, icon name/path (UTF-8, tab separated).
 * Icon lookup and decoding happen off the menu-opening path via apps_icon() (shared tray.c finder). */
NTSTATUS apps_list( void *args )
{
    struct apps_list_params *params = args;
    char *buffer = (char *)(ULONG_PTR)params->buffer, *out, *end, line[4096];
    GList *apps, *entry;
    size_t needed = 1;

    params->needed = 0;
    pthread_once( &once, load_gio );
    if (!loaded) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }

    apps = p_g_app_info_get_all();
    for (entry = apps; entry; entry = entry->next)
    {
        void *app = entry->data, *icon;
        const char *id = p_g_app_info_get_id( app );
        char *icon_name = NULL;

        if (id && *id && strlen( id ) < WEX_APP_ID_MAX && p_g_app_info_should_show( app ))
        {
            out = line;
            end = line + sizeof(line);
            icon = p_g_app_info_get_icon( app );
            if (icon) icon_name = p_g_icon_to_string( icon );
            /* Reserve the remaining separators and bound untrusted .desktop field lengths. */
            append_field( &out, end - 4, id, WEX_APP_ID_MAX - 1, '\t' );
            append_field( &out, end - 3, p_g_app_info_get_display_name( app ), 256, '\t' );
            append_field( &out, end - 2, p_g_app_info_get_description( app ), 512, '\t' );
            append_field( &out, end - 1, p_g_desktop_app_info_get_categories( app ), 512, '\t' );
            append_field( &out, end, icon_name ? icon_name : "", 511, '\n' );
            if (buffer && needed - 1 + (out - line) < params->size) memcpy( buffer + needed - 1, line, out - line );
            needed += out - line;
            if (icon_name) p_g_free( icon_name );
        }
        p_g_object_unref( app );
    }
    p_g_list_free( apps );

    params->needed = needed;
    if (!buffer || needed > params->size) params->err = ERROR_MORE_DATA;
    else
    {
        buffer[needed - 1] = 0;
        params->err = ERROR_SUCCESS;
    }
    return STATUS_SUCCESS;
}

NTSTATUS apps_icon( void *args )
{
    struct apps_icon_params *params = args;
    DWORD *pixels = (DWORD *)(ULONG_PTR)params->pixels;
    char copy[512], *p, *save = NULL;
    UINT w = 0, h = 0;
    int size = params->size, tries = 0;

    params->w = 0;
    params->h = 0;
    params->err = ERROR_FILE_NOT_FOUND;
    if (!pixels) { params->err = ERROR_INVALID_PARAMETER; return STATUS_SUCCESS; }
    if (size < 8) size = 8;
    if (size > 64) size = 64;
    memcpy( copy, params->icon, sizeof(copy) );
    copy[sizeof(copy) - 1] = 0;

    if (!strncmp( copy, ". GThemedIcon ", 14 ))
    {
        for (p = strtok_r( copy + 14, " ", &save ); p && tries < 8; p = strtok_r( NULL, " ", &save ), tries++)
        {
            if (wex_load_named_icon( p, "", size, pixels, 64, &w, &h ))
            {
                params->w = w;
                params->h = h;
                params->err = ERROR_SUCCESS;
                return STATUS_SUCCESS;
            }
        }
        return STATUS_SUCCESS;
    }

    if (wex_load_named_icon( copy, "", size, pixels, 64, &w, &h ))
    {
        params->w = w;
        params->h = h;
        params->err = ERROR_SUCCESS;
    }
    return STATUS_SUCCESS;
}

NTSTATUS apps_clear_icon_misses( void *args )
{
    wex_icon_clear_misses();
    ((struct init_params *)args)->err = ERROR_SUCCESS;
    return STATUS_SUCCESS;
}

/* Linux programs start without Wine's environment: WINEPREFIX, WINEDLLOVERRIDES and the like would change any
 * Wine or Proton they start in turn. */
NTSTATUS apps_launch( void *args )
{
    struct apps_launch_params *params = args;
    extern char **environ;
    void *app, *context, *error = NULL;
    char *name, wayland[108], xdisplay[128];
    char **env;

    pthread_once( &once, load_gio );
    if (!loaded) { params->err = ERROR_NOT_SUPPORTED; return STATUS_SUCCESS; }
    params->id[sizeof(params->id) - 1] = 0;
    if (!(app = p_g_desktop_app_info_new( params->id ))) { params->err = ERROR_FILE_NOT_FOUND; return STATUS_SUCCESS; }

    context = p_g_app_launch_context_new();
    for (env = environ; *env; env++)
    {
        if (strncmp( *env, "WINE", 4 ) && strncmp( *env, "WEX_", 4 )) continue;
        if (!(name = strndup( *env, strcspn( *env, "=" ) )))
        {
            p_g_object_unref( context );
            p_g_object_unref( app );
            params->err = ERROR_NOT_ENOUGH_MEMORY;
            return STATUS_SUCCESS;
        }
        p_g_app_launch_context_unsetenv( context, name );
        free( name );
    }
    /* The shell connects to the privileged socket. Native applications must use
     * the compositor's ordinary socket, including before any native window exists. */
    if (wayland_wm_native_environment( wayland, xdisplay ))
    {
        p_g_app_launch_context_setenv( context, "WAYLAND_DISPLAY", wayland );
        if (xdisplay[0]) p_g_app_launch_context_setenv( context, "DISPLAY", xdisplay );
        else p_g_app_launch_context_unsetenv( context, "DISPLAY" );
    }
    if (p_g_app_info_launch( app, NULL, context, &error )) params->err = ERROR_SUCCESS;
    else
    {
        WARN( "cannot start %s\n", params->id );
        params->err = ERROR_GEN_FAILURE;
        if (error) p_g_error_free( error );
    }
    p_g_object_unref( context );
    p_g_object_unref( app );
    return STATUS_SUCCESS;
}
