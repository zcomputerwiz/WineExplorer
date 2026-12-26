/*
 * WineExplorer package registration command (wexappx.exe): an icon of an application's logo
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*
 * The manifest names one picture (Square44x44Logo="Assets\Logo.png"); the package has it in several forms beside each
 * other, told apart by their names: Logo.targetsize-32_altform-unplated.png, Logo.scale-200.png and so on. An icon takes
 * the best one for each of its sizes. Pictures of the forms for high contrast are not used.
 */

#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <ocidl.h>
#include <propidl.h>
#include <urlmon.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
/* only the identifiers of wincodec.h are defined here; those of the headers above are in the uuid library */
#include <initguid.h>
#include <wincodec.h>

#include "menu.h"

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif

#define PICTURES_MAX      64
#define PICTURE_BYTES_MAX (8 * 1024 * 1024)
#define PICTURE_SIDE_MAX  2048

/* the order is that of preference: for a light background, without a plate, with one, a tile made for a resolution */
enum form { FORM_LIGHT_UNPLATED, FORM_UNPLATED, FORM_PLATED, FORM_SCALE };

struct picture
{
    WCHAR path[MAX_PATH];
    enum form form;
    unsigned int side;      /* as the name says; 44 pixels at scale 100 */
};

static const unsigned int icon_sizes[] = { 16, 24, 32, 48, 256 };

/* the qualifiers of a name: "targetsize-32_altform-unplated"; FALSE for one that is not to be used */
static BOOL parse_qualifiers( WCHAR *text, struct picture *picture )
{
    BOOL target = FALSE, unplated = FALSE, light = FALSE;
    unsigned int scale = 100, side = 44;
    WCHAR *next;

    for (; text && *text; text = next)
    {
        if ((next = wcschr( text, '_' ))) *next++ = 0;
        if (!wcsnicmp( text, L"targetsize-", 11 ))
        {
            target = TRUE;
            side = wcstoul( text + 11, NULL, 10 );
        }
        else if (!wcsnicmp( text, L"scale-", 6 )) scale = wcstoul( text + 6, NULL, 10 );
        else if (!wcsicmp( text, L"altform-unplated" )) unplated = TRUE;
        else if (!wcsicmp( text, L"altform-lightunplated" )) light = TRUE;
        else if (wcsicmp( text, L"contrast-standard" ) && wcsicmp( text, L"theme-light" )) return FALSE;
    }
    if (!target)
    {
        if (scale > 1000) return FALSE;
        side = 44 * scale / 100;
    }
    if (!side || side > PICTURE_SIDE_MAX) return FALSE;
    picture->side = side;
    picture->form = light ? FORM_LIGHT_UNPLATED : unplated ? FORM_UNPLATED : target ? FORM_PLATED : FORM_SCALE;
    return TRUE;
}

/* the forms of the logo that the package has */
static unsigned int find_pictures( const struct menu_app *app, struct picture *pictures )
{
    struct wex_record_field field = { app->logo, wcslen( app->logo ) };
    WCHAR base[MAX_PATH], pattern[MAX_PATH], qualifiers[MAX_PATH], *file, *ext;
    unsigned int count = 0;
    WIN32_FIND_DATAW data;
    size_t stem;
    HANDLE find;

    /* a path in the package, with no way out of it */
    if (!field.len || !wex_record_valid_relative_path( &field )) return 0;
    if (swprintf( base, ARRAY_SIZE(base), L"%s\\%s", app->root, app->logo ) < 0) return 0;
    file = wcsrchr( base, '\\' ) + 1;
    if (!(ext = wcsrchr( file, '.' ))) return 0;
    stem = ext - file;
    if (swprintf( pattern, ARRAY_SIZE(pattern), L"%.*s*%s", (int)(ext - base), base, ext ) < 0) return 0;
    if ((find = FindFirstFileW( pattern, &data )) == INVALID_HANDLE_VALUE) return 0;
    do
    {
        size_t len = wcslen( data.cFileName ), ext_len = wcslen( ext );
        struct picture *picture = &pictures[count];

        if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (data.nFileSizeHigh || !data.nFileSizeLow || data.nFileSizeLow > PICTURE_BYTES_MAX) continue;
        if (len < stem + ext_len || wcsnicmp( data.cFileName, file, stem ) || wcsicmp( data.cFileName + len - ext_len, ext )) continue;
        lstrcpynW( qualifiers, data.cFileName + stem, len - stem - ext_len + 1 );
        /* "Logo.scale-200.png", and not "LogoWide.png" */
        if (qualifiers[0] && qualifiers[0] != '.') continue;
        if (!parse_qualifiers( qualifiers[0] ? qualifiers + 1 : qualifiers, picture )) continue;
        if (swprintf( picture->path, ARRAY_SIZE(picture->path), L"%.*s%s", (int)(file - base), base, data.cFileName ) < 0) continue;
        count++;
    } while (count < PICTURES_MAX && FindNextFileW( find, &data ));
    FindClose( find );
    return count;
}

/* the best picture for an icon of this size: large enough, of the best form, and of those the smallest */
static const struct picture *choose_picture( const struct picture *pictures, unsigned int count, unsigned int size )
{
    const struct picture *best = NULL;
    unsigned int i;

    for (i = 0; i < count; i++)
    {
        const struct picture *picture = &pictures[i];

        if (picture->side < size) continue;
        if (!best || picture->form < best->form || (picture->form == best->form && picture->side < best->side)) best = picture;
    }
    return best;
}

/* BackgroundColor: "#rrggbb", "transparent" or one of the names the manifest's schema has; the alpha is 0 without a color */
static DWORD parse_color( const WCHAR *text )
{
    static const struct { const WCHAR *name; DWORD color; } names[] =
    {
        { L"black", 0x000000 }, { L"silver", 0xc0c0c0 }, { L"gray", 0x808080 }, { L"white", 0xffffff },
        { L"maroon", 0x800000 }, { L"red", 0xff0000 }, { L"purple", 0x800080 }, { L"fuchsia", 0xff00ff },
        { L"green", 0x008000 }, { L"lime", 0x00ff00 }, { L"olive", 0x808000 }, { L"yellow", 0xffff00 },
        { L"navy", 0x000080 }, { L"blue", 0x0000ff }, { L"teal", 0x008080 }, { L"aqua", 0x00ffff },
    };
    unsigned int i;
    WCHAR *end;
    DWORD color;

    if (text[0] == '#' && wcslen( text ) == 7)
    {
        color = wcstoul( text + 1, &end, 16 );
        return *end ? 0 : 0xff000000 | color;
    }
    for (i = 0; i < ARRAY_SIZE(names); i++) if (!wcsicmp( text, names[i].name )) return 0xff000000 | names[i].color;
    return 0;
}

/* the picture in size x size pixels, blue green red alpha, the colors not multiplied by the alpha; to be freed */
static BYTE *load_picture( IWICImagingFactory *factory, const struct picture *picture, unsigned int size, DWORD plate )
{
    IWICFormatConverter *premultiplied = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapScaler *scaler = NULL;
    UINT width = 0, height = 0, w, h, x, y;
    BYTE *pixels = NULL, *source = NULL, *ret = NULL;
    HRESULT hr;

    hr = IWICImagingFactory_CreateDecoderFromFilename( factory, picture->path, NULL, GENERIC_READ,
                                                       WICDecodeMetadataCacheOnDemand, &decoder );
    if (SUCCEEDED(hr)) hr = IWICBitmapDecoder_GetFrame( decoder, 0, &frame );
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameDecode_GetSize( frame, &width, &height );
    if (FAILED(hr) || !width || !height || width > PICTURE_SIDE_MAX || height > PICTURE_SIDE_MAX) goto done;

    /* scaled with the colors multiplied, else the invisible color of transparent places gets into the edges */
    hr = IWICImagingFactory_CreateFormatConverter( factory, &premultiplied );
    if (SUCCEEDED(hr)) hr = IWICFormatConverter_Initialize( premultiplied, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppPBGRA,
                                                            WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom );
    if (FAILED(hr)) goto done;
    w = width >= height ? size : max( 1, size * width / height );
    h = height >= width ? size : max( 1, size * height / width );
    hr = IWICImagingFactory_CreateBitmapScaler( factory, &scaler );
    if (SUCCEEDED(hr)) hr = IWICBitmapScaler_Initialize( scaler, (IWICBitmapSource *)premultiplied, w, h, WICBitmapInterpolationModeFant );
    if (FAILED(hr)) goto done;
    if (!(source = malloc( w * h * 4 )) || !(pixels = calloc( size * size, 4 ))) goto done;
    if (FAILED(IWICBitmapScaler_CopyPixels( scaler, NULL, w * 4, w * h * 4, source ))) goto done;

    for (y = 0; y < size; y++) for (x = 0; x < size; x++)
    {
        unsigned int left = (size - w) / 2, top = (size - h) / 2, i, alpha, back = plate >> 24;
        BYTE *out = pixels + (y * size + x) * 4, in[4] = { 0 };

        if (x >= left && x < left + w && y >= top && y < top + h) memcpy( in, source + ((y - top) * w + x - left) * 4, 4 );
        alpha = in[3] + back * (255 - in[3]) / 255;
        for (i = 0; i < 3 && alpha; i++)
        {
            unsigned int color = in[i] + ((plate >> (8 * i)) & 0xff) * back / 255 * (255 - in[3]) / 255;

            out[i] = min( 255, color * 255 / alpha );
        }
        out[3] = alpha;
    }
    ret = pixels;
    pixels = NULL;

done:
    free( source );
    free( pixels );
    if (scaler) IWICBitmapScaler_Release( scaler );
    if (premultiplied) IWICFormatConverter_Release( premultiplied );
    if (frame) IWICBitmapFrameDecode_Release( frame );
    if (decoder) IWICBitmapDecoder_Release( decoder );
    return ret;
}

/* the pixels as a picture of an icon file: a bitmap from the bottom up, and a mask for those who do not know alpha */
static DWORD put_bitmap( BYTE *out, const BYTE *pixels, unsigned int size )
{
    BITMAPINFOHEADER header = { sizeof(header) };
    unsigned int x, y, stride = (size + 31) / 32 * 4;
    DWORD length = sizeof(header) + size * size * 4 + stride * size;
    BYTE *mask;

    if (!out) return length;
    header.biWidth = size;
    header.biHeight = size * 2;
    header.biPlanes = 1;
    header.biBitCount = 32;
    header.biSizeImage = size * size * 4 + stride * size;
    memcpy( out, &header, sizeof(header) );
    out += sizeof(header);
    mask = out + size * size * 4;
    memset( mask, 0, stride * size );
    for (y = 0; y < size; y++)
    {
        const BYTE *line = pixels + (size - 1 - y) * size * 4;

        memcpy( out + y * size * 4, line, size * 4 );
        for (x = 0; x < size; x++) if (!line[x * 4 + 3]) mask[y * stride + x / 8] |= 0x80 >> (x % 8);
    }
    return length;
}

BOOL write_logo_icon( const struct menu_app *app, const WCHAR *path )
{
#include <pshpack2.h>
    struct { WORD reserved, type, count; } header = { 0, 1, 0 };
    struct { BYTE width, height, colors, reserved; WORD planes, bits; DWORD bytes, offset; } directory[ARRAY_SIZE(icon_sizes)];
#include <poppack.h>
    BYTE *pixels[ARRAY_SIZE(icon_sizes)] = { 0 }, *data = NULL;
    unsigned int sizes[ARRAY_SIZE(icon_sizes)], count, i, used = 0;
    IWICImagingFactory *factory = NULL;
    struct picture *pictures;
    DWORD offset, written, plate = parse_color( app->color );
    WCHAR temp[MAX_PATH];
    HANDLE file;
    BOOL ret = FALSE;

    if (!(pictures = calloc( PICTURES_MAX, sizeof(*pictures) ))) return FALSE;
    if (!(count = find_pictures( app, pictures ))) goto done;
    if (FAILED(CoCreateInstance( &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&factory )))
        goto done;
    for (i = 0; i < ARRAY_SIZE(icon_sizes); i++)
    {
        const struct picture *picture = choose_picture( pictures, count, icon_sizes[i] );

        if (!picture) continue;
        if (!(pixels[used] = load_picture( factory, picture, icon_sizes[i], picture->form >= FORM_PLATED ? plate : 0 ))) continue;
        sizes[used++] = icon_sizes[i];
    }
    if (!used) goto done;

    header.count = used;
    offset = sizeof(header) + used * sizeof(directory[0]);
    memset( directory, 0, sizeof(directory) );
    for (i = 0; i < used; i++)
    {
        directory[i].width = directory[i].height = sizes[i];    /* 0 for 256 */
        directory[i].planes = 1;
        directory[i].bits = 32;
        directory[i].bytes = put_bitmap( NULL, NULL, sizes[i] );
        directory[i].offset = offset;
        offset += directory[i].bytes;
    }
    if (!(data = malloc( offset ))) goto done;
    memcpy( data, &header, sizeof(header) );
    memcpy( data + sizeof(header), directory, used * sizeof(directory[0]) );
    for (i = 0; i < used; i++) put_bitmap( data + directory[i].offset, pixels[i], sizes[i] );

    if (swprintf( temp, ARRAY_SIZE(temp), L"%s.new", path ) < 0) goto done;
    file = CreateFileW( temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) goto done;
    ret = WriteFile( file, data, offset, &written, NULL ) && written == offset;
    CloseHandle( file );
    if (ret) ret = MoveFileExW( temp, path, MOVEFILE_REPLACE_EXISTING );
    if (!ret) DeleteFileW( temp );

done:
    for (i = 0; i < used; i++) free( pixels[i] );
    free( data );
    free( pictures );
    if (factory) IWICImagingFactory_Release( factory );
    return ret;
}
