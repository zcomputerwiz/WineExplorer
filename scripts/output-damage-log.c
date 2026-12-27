/*
 * output-damage-log: says how much of an output each frame of a wlroots compositor redraws, and what is uploaded
 *
 * Copyright 2026 WineExplorer contributors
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/* For LD_PRELOAD. Lines on the file that OUTPUT_DAMAGE_LOG names: "MS frame PIXELS X1 Y1 X2 Y2" for the damage of a commit, and
 * "MS upload PIXELS" and "MS texture PIXELS" for a part of a client's buffer and a whole one that goes to the renderer.
 * Build: gcc -shared -fPIC -o output-damage-log.so output-damage-log.c $(pkg-config --cflags wlroots-0.18) -DWLR_USE_UNSTABLE -ldl */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <pixman.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>

static void say( const char *what, long pixels, const pixman_box32_t *box )
{
    static FILE *file;
    struct timespec now;

    if (!file && !(file = fopen( getenv( "OUTPUT_DAMAGE_LOG" ) ? getenv( "OUTPUT_DAMAGE_LOG" ) : "/dev/stderr", "a" ))) return;
    clock_gettime( CLOCK_MONOTONIC, &now );
    fprintf( file, "%ld %s %ld", now.tv_sec * 1000 + now.tv_nsec / 1000000, what, pixels );
    if (box) fprintf( file, " %d %d %d %d", box->x1, box->y1, box->x2, box->y2 );
    fprintf( file, "\n" );
    fflush( file );
}

static long area( const pixman_region32_t *region )
{
    long total = 0;
    int count;
    const pixman_box32_t *boxes = pixman_region32_rectangles( (pixman_region32_t *)region, &count );

    for (int i = 0; i < count; i++) total += (long)(boxes[i].x2 - boxes[i].x1) * (boxes[i].y2 - boxes[i].y1);
    return total;
}

bool wlr_output_commit_state( struct wlr_output *output, const struct wlr_output_state *state )
{
    static bool (*next)( struct wlr_output *, const struct wlr_output_state * );

    if (!next) next = dlsym( RTLD_NEXT, "wlr_output_commit_state" );
    if (state->committed & WLR_OUTPUT_STATE_DAMAGE)
        say( "frame", area( &state->damage ), pixman_region32_extents( (pixman_region32_t *)&state->damage ));
    else if (state->committed & WLR_OUTPUT_STATE_BUFFER) say( "frame", (long)output->width * output->height, NULL );
    return next( output, state );
}

bool wlr_texture_update_from_buffer( struct wlr_texture *texture, struct wlr_buffer *buffer, const pixman_region32_t *damage )
{
    static bool (*next)( struct wlr_texture *, struct wlr_buffer *, const pixman_region32_t * );
    bool ret;

    if (!next) next = dlsym( RTLD_NEXT, "wlr_texture_update_from_buffer" );
    if ((ret = next( texture, buffer, damage ))) say( "upload", area( damage ), NULL );
    return ret;
}

struct wlr_texture *wlr_texture_from_buffer( struct wlr_renderer *renderer, struct wlr_buffer *buffer )
{
    static struct wlr_texture *(*next)( struct wlr_renderer *, struct wlr_buffer * );

    if (!next) next = dlsym( RTLD_NEXT, "wlr_texture_from_buffer" );
    say( "texture", (long)buffer->width * buffer->height, NULL );
    return next( renderer, buffer );
}
