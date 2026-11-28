/*
 * glsl-material-blend-test: the SceneFX tex shader's material blend, run offscreen and compared with the measurements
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

/* glsl-material-blend-test TEX_FRAG COMMON_VERT CORNER_ALPHA_FRAG: renders the colours black, white, gray, red and 3a6ea5 through the real
 * tex.frag (wexcomp's subprojects/scenefx/render/fx_renderer/gles2/shaders; its "#define SOURCE %d" is set to 1, RGBA) with
 * the material uniforms of the six rows of wex_material_default_blend, and prints the pixel and the value measured on
 * Windows 11 where there is one (docs/DWM_MEASUREMENTS.md). Exit 1 if a measured value is off by more than 1 level.
 * No DRM device is needed: EGL's surfaceless platform on Mesa (llvmpipe works).
 * Build: gcc -O2 -o glsl-material-blend-test glsl-material-blend-test.c -lEGL -lGLESv2 */

#define EGL_EGLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *slurp( const char *path )
{
    FILE *f = fopen( path, "rb" );
    char *data;
    long size;

    if (!f) { perror( path ); exit( 2 ); }
    fseek( f, 0, SEEK_END );
    size = ftell( f );
    fseek( f, 0, SEEK_SET );
    data = calloc( 1, size + 1 );
    if (fread( data, 1, size, f ) != (size_t)size) exit( 2 );
    fclose( f );
    return data;
}

static GLuint compile( GLenum type, const char *source )
{
    GLuint shader = glCreateShader( type );
    GLint ok;

    glShaderSource( shader, 1, &source, NULL );
    glCompileShader( shader );
    glGetShaderiv( shader, GL_COMPILE_STATUS, &ok );
    if (!ok)
    {
        char log[2048];
        glGetShaderInfoLog( shader, sizeof(log), NULL, log );
        fprintf( stderr, "shader compile failed: %s\n", log );
        exit( 2 );
    }
    return shader;
}

int main( int argc, char **argv )
{
    static const struct { const char *name; float y, l, a, tint; int want[3]; } rows[] =
    {
        /* name, lightness, luminosity opacity, tint alpha (0..1), the gray of the tint; measured over red or 0 */
        { "Mica light", 243, 255, 128, 0xf3, { 249, 240, 240 } },
        { "Mica dark", 32, 255, 204, 0x20, { 47, 26, 26 } },
        { "Mica Alt light", 218, 255, 128, 0xf3, { 236, 210, 210 } },
        { "Mica Alt dark", 10, 255, 0, 0x20, { 33, 0, 0 } },
        { "Acrylic light", 211, 163, 0, 0xf3, { 255, 123, 123 } },
        { "Acrylic dark", 84, 163, 0, 0x20, { 255, 7, 7 } },
    };
    static const unsigned char backs[5][3] = { { 0, 0, 0 }, { 255, 255, 255 }, { 128, 128, 128 }, { 255, 0, 0 },
                                                { 0x3a, 0x6e, 0xa5 } };
    static const char *back_names[5] = { "black", "white", "gray", "red", "3a6ea5" };
    EGLDisplay dpy;
    EGLConfig config;
    EGLint n, major, minor;
    static const EGLint cfg_attr[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
    static const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLContext ctx;
    char *frag_src, *vert_src, *frag_fixed;
    GLuint prog, tex, fbo, out_tex, vbo;
    GLint pos;
    int bad = 0, r, b;
    unsigned char input[5 * 4], out[5 * 4];
    static const float quad[] = { 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 0, 1 };

    if (argc < 4) return 2;
    dpy = eglGetPlatformDisplay( EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL );
    if (dpy == EGL_NO_DISPLAY || !eglInitialize( dpy, &major, &minor )) { fprintf( stderr, "no EGL display\n" ); return 2; }
    eglBindAPI( EGL_OPENGL_ES_API );
    if (!eglChooseConfig( dpy, cfg_attr, &config, 1, &n ) || !n) { fprintf( stderr, "no EGL config\n" ); return 2; }
    ctx = eglCreateContext( dpy, config, EGL_NO_CONTEXT, ctx_attr );
    if (!eglMakeCurrent( dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx )) { fprintf( stderr, "no surfaceless context\n" ); return 2; }
    printf( "renderer: %s\n", glGetString( GL_RENDERER ) );

    frag_src = slurp( argv[1] );
    vert_src = slurp( argv[2] );
    frag_fixed = malloc( strlen( frag_src ) + 64 );
    {
        /* the file is a printf template: its only conversion is the SOURCE define (1 is RGBA) */
        char *p = strstr( frag_src, "%d" );
        if (!p) { fprintf( stderr, "no SOURCE template in the fragment shader\n" ); return 2; }
        *p = 0;
        sprintf( frag_fixed, "%s1%s", frag_src, p + 2 );
    }
    {
        /* SceneFX compiles the shader with corner_alpha.frag appended to it (shaders.c: "%s\n%s\n") */
        char *corner = slurp( argv[3] ), *both = malloc( strlen( frag_fixed ) + strlen( corner ) + 4 );
        sprintf( both, "%s\n%s\n", frag_fixed, corner );
        frag_fixed = both;
    }
    prog = glCreateProgram();
    glAttachShader( prog, compile( GL_VERTEX_SHADER, vert_src ) );
    glAttachShader( prog, compile( GL_FRAGMENT_SHADER, frag_fixed ) );
    glBindAttribLocation( prog, 0, "pos" );
    glLinkProgram( prog );
    {
        GLint ok;
        glGetProgramiv( prog, GL_LINK_STATUS, &ok );
        if (!ok) { char log[2048]; glGetProgramInfoLog( prog, sizeof(log), NULL, log ); fprintf( stderr, "link: %s\n", log ); return 2; }
    }
    glUseProgram( prog );
    pos = glGetAttribLocation( prog, "pos" );

    glGenBuffers( 1, &vbo );
    glBindBuffer( GL_ARRAY_BUFFER, vbo );
    glBufferData( GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW );
    glEnableVertexAttribArray( pos );
    glVertexAttribPointer( pos, 2, GL_FLOAT, GL_FALSE, 0, 0 );

    {
        /* pos (0..1) to clip space; pos * proj takes the columns: x' = 2x - 1, y' = 2y - 1 */
        static const float proj[9] = { 2, 0, -1, 0, 2, -1, 0, 0, 0 };
        static const float ident[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        glUniformMatrix3fv( glGetUniformLocation( prog, "proj" ), 1, GL_FALSE, proj );
        glUniformMatrix3fv( glGetUniformLocation( prog, "tex_proj" ), 1, GL_FALSE, ident );
        glUniform1i( glGetUniformLocation( prog, "tex" ), 0 );
        glUniform1f( glGetUniformLocation( prog, "alpha" ), 1.0f );
        glUniform2f( glGetUniformLocation( prog, "size" ), 1000, 1000 );
        glUniform2f( glGetUniformLocation( prog, "position" ), -400, -400 );
        glUniform1f( glGetUniformLocation( prog, "radius_top_left" ), 0 );
        glUniform1f( glGetUniformLocation( prog, "radius_top_right" ), 0 );
        glUniform1f( glGetUniformLocation( prog, "radius_bottom_left" ), 0 );
        glUniform1f( glGetUniformLocation( prog, "radius_bottom_right" ), 0 );
        glUniform1i( glGetUniformLocation( prog, "discard_transparent" ), 0 );
    }

    for (b = 0; b < 5; b++) { input[b * 4] = backs[b][0]; input[b * 4 + 1] = backs[b][1]; input[b * 4 + 2] = backs[b][2]; input[b * 4 + 3] = 255; }
    glGenTextures( 1, &tex );
    glBindTexture( GL_TEXTURE_2D, tex );
    glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, 5, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, input );
    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
    glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
    glGenTextures( 1, &out_tex );
    glBindTexture( GL_TEXTURE_2D, out_tex );
    glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, 5, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL );
    glGenFramebuffers( 1, &fbo );
    glBindFramebuffer( GL_FRAMEBUFFER, fbo );
    glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, out_tex, 0 );
    glViewport( 0, 0, 5, 1 );
    glActiveTexture( GL_TEXTURE0 );
    glBindTexture( GL_TEXTURE_2D, tex );

    for (r = 0; r < 6; r++)
    {
        glUniform1i( glGetUniformLocation( prog, "material_blend" ), 1 );
        glUniform3f( glGetUniformLocation( prog, "material" ), rows[r].y / 255.0f, rows[r].l / 255.0f, rows[r].a / 255.0f );
        glUniform3f( glGetUniformLocation( prog, "material_tint" ), rows[r].tint / 255.0f, rows[r].tint / 255.0f, rows[r].tint / 255.0f );
        glClearColor( 0, 0, 0, 0 );
        glClear( GL_COLOR_BUFFER_BIT );
        glDrawArrays( GL_TRIANGLES, 0, 6 );
        glReadPixels( 0, 0, 5, 1, GL_RGBA, GL_UNSIGNED_BYTE, out );
        printf( "%-15s", rows[r].name );
        for (b = 0; b < 5; b++) printf( " %s %3d,%3d,%3d", back_names[b], out[b * 4], out[b * 4 + 1], out[b * 4 + 2] );
        printf( "\n" );
        {
            int i, off = 0;
            for (i = 0; i < 3; i++) { int d = abs( out[3 * 4 + i] - rows[r].want[i] ); if (d > off) off = d; }
            if (off > 1)
            {
                printf( "  OFF over red: want %d,%d,%d\n", rows[r].want[0], rows[r].want[1], rows[r].want[2] );
                bad++;
            }
        }
    }
    printf( bad ? "FAIL\n" : "PASS: the shader gives the measured values over red\n" );
    return bad ? 1 : 0;
}
