/*
 * WineExplorer host services - which WineExplorer is installed (/usr/lib/wineexplorer/release)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

/* installer/package-wine.sh writes the file, in the style of os-release: NAME, VERSION, STAGE, BUILD, PACKAGE_VERSION,
 * each as KEY="value".  This is its only reader in C; whoever shows the version asks WexReleaseGet.
 *  - The file is small: one of more than RELEASE_MAX bytes, or anything but a regular file, is not read.
 *  - A value has printable ASCII characters only, none that means something to a shell, and fits into its field; quotes
 *    stand on both sides, or on none when it is one word. A line with anything else is passed over, as is an unknown key.
 *  - BUILD has digits only.
 *  - Without NAME or VERSION there is no release (ERROR_INVALID_DATA); the other values may be missing. */
#if 0
#pragma makedep unix
#endif

#include "config.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include "winternl.h"
#include "wine/debug.h"
#include "wexhost_unix.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

#define RELEASE_FILE "/usr/lib/wineexplorer/release"
#define RELEASE_MAX  4096

/* the value of a line's text after "KEY=", or nothing */
static void release_value( const char *text, size_t len, BOOL digits, char *out, size_t size )
{
    BOOL quoted = len && text[0] == '"';
    size_t i;

    if (quoted)
    {
        if (len < 2 || text[len - 1] != '"') return;
        text++;
        len -= 2;
    }
    if (len >= size) return;
    for (i = 0; i < len; i++)
    {
        if (text[i] < ' ' || text[i] > '~' || strchr( "\"\\$`", text[i] )) return;
        if (!quoted && (text[i] == ' ' || text[i] == '\'')) return;
        if (digits && (text[i] < '0' || text[i] > '9')) return;
    }
    memcpy( out, text, len );
    out[len] = 0;
}

static void release_parse( const char *text, WEX_RELEASE *info )
{
    const struct { const char *key; char *out; size_t size; BOOL digits; } keys[] =
    {
        { "NAME=", info->name, sizeof(info->name) },
        { "VERSION=", info->version, sizeof(info->version) },
        { "STAGE=", info->stage, sizeof(info->stage) },
        { "BUILD=", info->build, sizeof(info->build), TRUE },
        { "PACKAGE_VERSION=", info->package, sizeof(info->package) },
    };
    unsigned int i;

    while (*text)
    {
        size_t len = strcspn( text, "\n" );

        for (i = 0; i < ARRAY_SIZE(keys); i++)
        {
            size_t key = strlen( keys[i].key );
            if (len < key || memcmp( text, keys[i].key, key )) continue;
            release_value( text + key, len - key, keys[i].digits, keys[i].out, keys[i].size );
        }
        text += len;
        if (*text) text++;
    }
}

/* "WineExplorer 1.0 Preview (Build 1276)"; without a build the commit from the package's version, 1.0+wex<date>.<commit>-1 */
static void release_describe( WEX_RELEASE *info )
{
    char what[32] = "";
    const char *p;

    if (info->build[0]) snprintf( what, sizeof(what), " (Build %s)", info->build );
    else if ((p = strstr( info->package, "+wex" )) && (p = strchr( p, '.' )) && strspn( p + 1, "0123456789abcdef" ) >= 8)
        snprintf( what, sizeof(what), " (%.8s)", p + 1 );
    snprintf( info->text, sizeof(info->text), "%s %s%s%s%s", info->name, info->version, info->stage[0] ? " " : "", info->stage, what );
}

NTSTATUS release_get( void *args )
{
    struct release_get_params *params = args;
    const char *path = getenv( "WEX_RELEASE_FILE" );   /* for tests: another file */
    char text[RELEASE_MAX + 2];
    size_t len = 0;
    ssize_t got = 0;
    struct stat st;
    int fd;

    memset( &params->info, 0, sizeof(params->info) );
    params->err = ERROR_FILE_NOT_FOUND;
    if (!path || !path[0]) path = RELEASE_FILE;
    if ((fd = open( path, O_RDONLY | O_CLOEXEC | O_NONBLOCK )) == -1) return STATUS_SUCCESS;
    params->err = ERROR_INVALID_DATA;
    if (!fstat( fd, &st ) && S_ISREG( st.st_mode ))
    {
        while (len <= RELEASE_MAX && ((got = read( fd, text + len, RELEASE_MAX + 1 - len )) > 0 || (got < 0 && errno == EINTR)))
            if (got > 0) len += got;
        text[len] = 0;
        if (!got && len <= RELEASE_MAX && !memchr( text, 0, len ))
        {
            release_parse( text, &params->info );
            if (params->info.name[0] && params->info.version[0])
            {
                release_describe( &params->info );
                params->err = ERROR_SUCCESS;
            }
        }
    }
    close( fd );
    if (params->err)
    {
        WARN( "%s is no release file\n", debugstr_a( path ) );
        memset( &params->info, 0, sizeof(params->info) );
    }
    return STATUS_SUCCESS;
}
