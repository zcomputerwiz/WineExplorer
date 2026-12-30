/*
 * WineExplorer host services - icons of Linux programs: the freedesktop.org Icon Theme Specification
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

/* The windows of Linux programs, the Start menu and the notification area all ask here. An icon has a name; the theme that the user
 * has chosen for GTK, the themes that it inherits from and "hicolor" say in their index.theme in which directory which size is.
 * GdkPixbuf only decodes pictures, SVG by librsvg's loader; it needs no display and no GTK. */

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include "wine/debug.h"
#include "wexhost_unix.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

#define MAX_BASES  16
#define MAX_THEMES 16   /* in a chain */

struct theme_dir
{
    char *name;
    int size, scale, min, max;
    BOOL listed;     /* in Directories or ScaledDirectories */
};

struct theme
{
    struct theme *next;
    char name[64], inherits[256];
    struct theme_dir *dirs;
    unsigned int count;
};

static pthread_mutex_t theme_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct theme *themes;     /* read once: programs that are installed later add files, seldom directories */
static char *bases[MAX_BASES];
static unsigned int base_count;

static void add_base( const char *dir, const char *sub )
{
    char *path;

    if (dir && dir[0] == '/' && base_count < MAX_BASES && asprintf( &path, "%s%s", dir, sub ) != -1) bases[base_count++] = path;
}

static void init_bases(void)
{
    const char *home = getenv( "HOME" ), *data = getenv( "XDG_DATA_HOME" ), *dirs = getenv( "XDG_DATA_DIRS" );
    char *copy, *dir, *save;

    if (base_count) return;
    add_base( home, "/.icons" );
    if (data && data[0] == '/') add_base( data, "/icons" );
    else add_base( home, "/.local/share/icons" );
    if (!(copy = strdup( dirs && *dirs ? dirs : "/usr/local/share:/usr/share" ))) return;
    for (dir = strtok_r( copy, ":", &save ); dir; dir = strtok_r( NULL, ":", &save )) add_base( dir, "/icons" );
    free( copy );
}

/* a line of an ini file without its end and the spaces around it */
static char *trim( char *line )
{
    char *end;

    line += strspn( line, " \t" );
    end = line + strlen( line );
    while (end > line && strchr( " \t\r\n", end[-1] )) *--end = 0;
    return line;
}

static struct theme_dir *add_theme_dir( struct theme *theme, const char *name )
{
    struct theme_dir *dirs = theme->dirs;
    unsigned int i;

    if (!*name || strstr( name, ".." )) return NULL;
    for (i = 0; i < theme->count; i++) if (!strcmp( dirs[i].name, name )) return dirs + i;
    if (!(theme->count % 64))
    {
        if (!(dirs = realloc( dirs, (theme->count + 64) * sizeof(*dirs) ))) return NULL;
        theme->dirs = dirs;
    }
    memset( dirs + theme->count, 0, sizeof(*dirs) );
    if (!(dirs[theme->count].name = strdup( name ))) return NULL;
    dirs[theme->count].scale = 1;
    return dirs + theme->count++;
}

/* a size that calculations can stand */
static int get_size( const char *value )
{
    int size = atoi( value );
    return max( 0, min( size, 4096 ));
}

static void read_theme( struct theme *theme, FILE *file )
{
    struct theme_dir *dir = NULL;
    int threshold = 2, min = 0, max = 0, type = 't';
    size_t size = 0;
    char *buffer = NULL, *line, *value, *name, *save;
    BOOL more, header = FALSE;

    do
    {
        more = getline( &buffer, &size, file ) != -1;
        line = more ? trim( buffer ) : NULL;
        if (!more || *line == '[')
        {
            if (dir)
            {
                dir->min = type == 's' && min ? min : dir->size - (type == 't' ? threshold : 0);
                dir->max = type == 's' && max ? max : dir->size + (type == 't' ? threshold : 0);
            }
            if (!more) break;
            line[strcspn( line, "]" )] = 0;
            header = !strcmp( line + 1, "Icon Theme" );
            dir = header ? NULL : add_theme_dir( theme, line + 1 );
            threshold = 2; min = max = 0; type = 't';
            continue;
        }
        if (*line == '#' || !(value = strchr( line, '=' ))) continue;
        *value++ = 0;
        line = trim( line );
        value = trim( value );
        if (header)
        {
            if (!strcmp( line, "Inherits" )) snprintf( theme->inherits, sizeof(theme->inherits), "%s", value );
            else if (!strcmp( line, "Directories" ) || !strcmp( line, "ScaledDirectories" ))
                for (name = strtok_r( value, ",", &save ); name; name = strtok_r( NULL, ",", &save ))
                {
                    struct theme_dir *listed = add_theme_dir( theme, trim( name ) );
                    if (listed) listed->listed = TRUE;
                }
        }
        else if (!dir) continue;
        else if (!strcmp( line, "Size" )) dir->size = get_size( value );
        else if (!strcmp( line, "Scale" )) dir->scale = max( 1, min( get_size( value ), 16 ));
        else if (!strcmp( line, "MinSize" )) min = get_size( value );
        else if (!strcmp( line, "MaxSize" )) max = get_size( value );
        else if (!strcmp( line, "Threshold" )) threshold = get_size( value );
        else if (!strcmp( line, "Type" )) type = !strcmp( value, "Fixed" ) ? 'f' : !strcmp( value, "Scalable" ) ? 's' : 't';
    } while (TRUE);
    free( buffer );
}

static struct theme *get_theme( const char *name )
{
    struct theme *theme;
    char path[1024];
    unsigned int i;
    FILE *file;

    for (theme = themes; theme; theme = theme->next) if (!strcmp( theme->name, name )) return theme;
    if (!*name || *name == '.' || strchr( name, '/' ) || strlen( name ) >= sizeof(theme->name) || !(theme = calloc( 1, sizeof(*theme) ))) return NULL;
    strcpy( theme->name, name );
    for (i = 0; i < base_count; i++)
    {
        snprintf( path, sizeof(path), "%s/%s/index.theme", bases[i], name );
        if (!(file = fopen( path, "re" ))) continue;
        read_theme( theme, file );
        fclose( file );
        break;
    }
    theme->next = themes;
    themes = theme;
    return theme;
}

/* how far a directory is from the wanted size; a larger picture made smaller looks better than the reverse */
static int distance( const struct theme_dir *dir, int size )
{
    if (dir->max * dir->scale < size) return 2 * (size - dir->max * dir->scale);
    if (dir->min * dir->scale > size) return dir->min * dir->scale - size;
    return 0;
}

struct candidate { int distance; unsigned int index; };

static int compare_candidates( const void *a, const void *b )
{
    const struct candidate *x = a, *y = b;
    return x->distance != y->distance ? x->distance - y->distance : (int)x->index - (int)y->index;
}

static BOOL find_file( const char *dir, const char *name, char *path, size_t size )
{
    static const char *const types[] = { "png", "svg", "xpm" };
    unsigned int i;

    for (i = 0; i < ARRAYSIZE(types); i++)
        if (snprintf( path, size, "%s/%s.%s", dir, name, types[i] ) < size && !access( path, R_OK )) return TRUE;
    return FALSE;
}

static BOOL find_in_theme( const struct theme *theme, const char *name, int icon_size, char *path, size_t size )
{
    struct candidate *order;
    unsigned int i, j, count = 0, used = 0, there[MAX_BASES];
    char dir[1024];
    BOOL found = FALSE;

    for (i = 0; i < base_count; i++)
    {
        snprintf( dir, sizeof(dir), "%s/%s", bases[i], theme->name );
        if (!access( dir, X_OK )) there[used++] = i;
    }
    if (!used || !theme->count || !(order = malloc( theme->count * sizeof(*order) ))) return FALSE;
    for (i = 0; i < theme->count; i++)
    {
        if (!theme->dirs[i].listed || !theme->dirs[i].size) continue;
        order[count].index = i;
        order[count++].distance = distance( theme->dirs + i, icon_size );
    }
    qsort( order, count, sizeof(*order), compare_candidates );
    for (i = 0; i < count && !found; i++)
        for (j = 0; j < used && !found; j++)
        {
            snprintf( dir, sizeof(dir), "%s/%s/%s", bases[there[j]], theme->name, theme->dirs[order[i].index].name );
            found = find_file( dir, name, path, size );
        }
    free( order );
    return found;
}

/* the theme that the user has chosen for GTK programs */
static void get_theme_name( char name[64] )
{
    const char *home = getenv( "HOME" ), *config = getenv( "XDG_CONFIG_HOME" );
    char path[1024], line[256], *value;
    unsigned int i;
    FILE *file;

    strcpy( name, "Adwaita" );
    for (i = 0; i < 2; i++)
    {
        if (i) strcpy( path, "/etc/gtk-3.0/settings.ini" );
        else if (config && config[0] == '/') snprintf( path, sizeof(path), "%s/gtk-3.0/settings.ini", config );
        else snprintf( path, sizeof(path), "%s/.config/gtk-3.0/settings.ini", home ? home : "" );
        if (!(file = fopen( path, "re" ))) continue;
        while (fgets( line, sizeof(line), file ))
        {
            if (!(value = strchr( line, '=' ))) continue;
            *value++ = 0;
            if (strcmp( trim( line ), "gtk-icon-theme-name" )) continue;
            snprintf( name, 64, "%s", trim( value ) );
            fclose( file );
            return;
        }
        fclose( file );
    }
}

/* a theme, then each that it inherits from with all of its own */
static void add_to_chain( const char *name, const struct theme **chain, unsigned int *count )
{
    const struct theme *theme = get_theme( name );
    char list[256], *part, *save;
    unsigned int i;

    for (i = 0; i < *count; i++) if (chain[i] == theme) return;
    if (!theme || *count == MAX_THEMES) return;
    chain[(*count)++] = theme;
    strcpy( list, theme->inherits );
    for (part = strtok_r( list, ",", &save ); part; part = strtok_r( NULL, ",", &save )) add_to_chain( trim( part ), chain, count );
}

static BOOL find_in_themes( const char *name, int icon_size, char *path, size_t size )
{
    const struct theme *chain[MAX_THEMES];
    unsigned int count = 0, i;
    struct dirent *entry;
    BOOL found = FALSE;
    char chosen[64];
    DIR *dir;

    get_theme_name( chosen );
    add_to_chain( chosen, chain, &count );
    for (i = 0; i < count; i++) if (find_in_theme( chain[i], name, icon_size, path, size )) return TRUE;
    if ((chain[0] = get_theme( "hicolor" )) && find_in_theme( chain[0], name, icon_size, path, size )) return TRUE;

    /* of a desktop whose theme is installed, but not chosen: better than no icon at all */
    for (i = 0; i < base_count && !found; i++)
    {
        if (!(dir = opendir( bases[i] ))) continue;
        while (!found && (entry = readdir( dir )))
            if ((chain[0] = get_theme( entry->d_name ))) found = find_in_theme( chain[0], name, icon_size, path, size );
        closedir( dir );
    }
    return found;
}

/* The file of an icon by its name, or by its path */
BOOL wex_find_icon( const char *icon, int icon_size, char *path, size_t size )
{
    char name[256], *ext;
    struct stat st;
    unsigned int i;
    BOOL found;

    if (!icon || !*icon || snprintf( name, sizeof(name), "%s", icon ) >= sizeof(name)) return FALSE;
    if (name[0] == '/')
    {
        /* a file, not a device or a pipe that never ends */
        return snprintf( path, size, "%s", name ) < size && !stat( path, &st ) && S_ISREG( st.st_mode ) && !access( path, R_OK );
    }
    if (strchr( name, '/' )) return FALSE;
    if ((ext = strrchr( name, '.' )) && (!strcmp( ext, ".png" ) || !strcmp( ext, ".svg" ) || !strcmp( ext, ".xpm" ))) *ext = 0;

    pthread_mutex_lock( &theme_mutex );
    init_bases();
    /* a file that is in no theme lies in the directory itself */
    found = find_in_themes( name, icon_size, path, size );
    for (i = 0; i < base_count && !found; i++) found = find_file( bases[i], name, path, size );
    pthread_mutex_unlock( &theme_mutex );
    return found || find_file( "/usr/share/pixmaps", name, path, size );
}

/* ---- pictures */

static struct
{
    void *(*new_from_file_at_scale)( const char *, int, int, int, void ** );
    int (*save)( void *, const char *, const char *, void **, ... );
    int (*get_width)( void * ), (*get_height)( void * ), (*get_rowstride)( void * ), (*get_n_channels)( void * );
    unsigned char *(*get_pixels)( void * );
    void (*unref)( void * ), (*error_free)( void * );
} pixbuf;

static void load_pixbuf(void)
{
    void *lib = dlopen( "libgdk_pixbuf-2.0.so.0", RTLD_NOW );

    if (!lib) return;
#define LOAD(name) if (!(pixbuf.name = dlsym( lib, "gdk_pixbuf_" #name ))) return;
    LOAD( save )
    LOAD( get_width )
    LOAD( get_height )
    LOAD( get_rowstride )
    LOAD( get_n_channels )
    LOAD( get_pixels )
#undef LOAD
    if (!(pixbuf.unref = dlsym( lib, "g_object_unref" )) || !(pixbuf.error_free = dlsym( lib, "g_error_free" ))) return;
    pixbuf.new_from_file_at_scale = dlsym( lib, "gdk_pixbuf_new_from_file_at_scale" );
}

static void *load_image( const char *path, int size )
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    void *image, *error = NULL;

    pthread_once( &once, load_pixbuf );
    if (!pixbuf.new_from_file_at_scale) return NULL;
    if (!(image = pixbuf.new_from_file_at_scale( path, size, size, TRUE, &error ))) WARN( "cannot read %s\n", debugstr_a(path) );
    if (error) pixbuf.error_free( error );
    return image;
}

/* straight-alpha ARGB, size x size at the most */
BOOL wex_decode_icon( const char *path, int size, DWORD *pixels, DWORD *width, DWORD *height )
{
    unsigned char *bytes, *p;
    int x, y, w, h, row, channels;
    void *image;

    if (!(image = load_image( path, size ))) return FALSE;
    w = pixbuf.get_width( image );
    h = pixbuf.get_height( image );
    row = pixbuf.get_rowstride( image );
    channels = pixbuf.get_n_channels( image );
    bytes = pixbuf.get_pixels( image );
    if (w > 0 && h > 0 && w <= size && h <= size && (channels == 3 || channels == 4))
    {
        for (y = 0; y < h; y++) for (x = 0; x < w; x++)
        {
            p = bytes + y * row + x * channels;
            pixels[y * w + x] = ((DWORD)(channels == 4 ? p[3] : 255) << 24) | (p[0] << 16) | (p[1] << 8) | p[2];
        }
        *width = w;
        *height = h;
    }
    else w = 0;
    pixbuf.unref( image );
    return w > 0;
}

/* The Windows side reads PNG files. Of any other picture one is made, once, in ~/.cache/wineexplorer/icons. */
static BOOL get_png( char *path, size_t size, int icon_size )
{
    const char *home = getenv( "HOME" ), *cache = getenv( "XDG_CACHE_HOME" ), *p;
    char file[1024], temp[1100];
    uint64_t hash = 0xcbf29ce484222325ull;
    struct stat st;
    void *image;
    BOOL ret;

    if (strlen( path ) > 4 && !strcmp( path + strlen( path ) - 4, ".png" )) return TRUE;
    if (stat( path, &st )) return FALSE;
    for (p = path; *p; p++) hash = (hash ^ (unsigned char)*p) * 0x100000001b3ull;
    hash = (hash ^ (uint64_t)st.st_mtime) * 0x100000001b3ull;

    if (cache && cache[0] == '/') snprintf( file, sizeof(file), "%s", cache );
    else if (home && home[0] == '/') snprintf( file, sizeof(file), "%s/.cache", home );
    else return FALSE;
    mkdir( file, 0700 );
    strncat( file, "/wineexplorer", sizeof(file) - strlen( file ) - 1 );
    mkdir( file, 0700 );
    strncat( file, "/icons", sizeof(file) - strlen( file ) - 1 );
    mkdir( file, 0700 );
    snprintf( file + strlen( file ), sizeof(file) - strlen( file ), "/%016llx-%d.png", (unsigned long long)hash, icon_size );
    if (strlen( file ) >= size) return FALSE;
    if (access( file, R_OK ))
    {
        if (!(image = load_image( path, icon_size ))) return FALSE;
        snprintf( temp, sizeof(temp), "%s.%d.%lx", file, getpid(), (unsigned long)pthread_self() );
        ret = pixbuf.save( image, temp, "png", NULL, NULL ) && !rename( temp, file );
        pixbuf.unref( image );
        if (!ret)
        {
            unlink( temp );
            return FALSE;
        }
    }
    strcpy( path, file );
    return TRUE;
}

/* the same as a PNG file; several names as GIO gives them: the first that there is */
BOOL wex_find_png_icon( const char *icon, int icon_size, char *path, size_t size )
{
    char list[512], *name, *save;

    if (!icon || icon_size <= 0 || icon_size > 512) return FALSE;
    if (strncmp( icon, ". GThemedIcon ", 14 )) return wex_find_icon( icon, icon_size, path, size ) && get_png( path, size, icon_size );
    snprintf( list, sizeof(list), "%s", icon + 14 );
    for (name = strtok_r( list, " ", &save ); name; name = strtok_r( NULL, " ", &save ))
        if (wex_find_icon( name, icon_size, path, size ) && get_png( path, size, icon_size )) return TRUE;
    return FALSE;
}

NTSTATUS icon_file( void *args )
{
    struct icon_file_params *params = args;

    params->icon[sizeof(params->icon) - 1] = 0;
    params->err = wex_find_png_icon( params->icon, params->size, params->file, sizeof(params->file) )
                  ? ERROR_SUCCESS : ERROR_NOT_FOUND;
    return STATUS_SUCCESS;
}
