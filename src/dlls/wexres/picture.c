/*
 * WineExplorer Desktop Environment - the picture of an account
 *
 * Shown by User Accounts, the Welcome screen and the Start menu. Any user may choose the file for the own account, and the
 * Welcome screen shows it to everybody: it is read once, and its size is known before anything is decoded.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#define COBJMACROS
#include <windows.h>
#include <wincodec.h>
#include <gdiplus.h>
#include "wexres.h"

#define MAX_FILE_SIZE (16 * 1024 * 1024)
#define MAX_SIDE      8192
#define MAX_UNIX_SIDE 4096   /* of a picture that another account chose, read by the logon screen */

/* GUID_WICPixelFormat32bppBGRA; initguid.h is for one file of a module, module.c here */
static const GUID format_bgra = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f } };

HRESULT WINAPI WICCreateImagingFactory_Proxy(UINT version, IWICImagingFactory **factory);

static BYTE *read_file(const WCHAR *path, DWORD *size)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER length;
    BYTE *data = NULL;

    if (file == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileSizeEx(file, &length) && length.QuadPart > 0 && length.QuadPart <= MAX_FILE_SIZE &&
        (data = malloc(length.QuadPart)) && (!ReadFile(file, data, length.QuadPart, size, NULL) || *size != length.QuadPart))
    {
        free(data);
        data = NULL;
    }
    CloseHandle(file);
    return data;
}

#define BE16(p) ((p)[0] << 8 | (p)[1])
#define LE16(p) ((p)[1] << 8 | (p)[0])
#define BE32(p) ((UINT)BE16( p ) << 16 | BE16( (p) + 2 ))
#define LE32(p) ((UINT)LE16( (p) + 2 ) << 16 | LE16( p ))

/* the sub-blocks of a GIF file from offset i: the offset behind them, or size */
static DWORD skip_gif_blocks(const BYTE *p, DWORD size, DWORD i)
{
    while (i < size && p[i]) i += p[i] + 1;
    return i < size ? i + 1 : size;
}

/* A GIF file has a size, and each of its frames has one of its own. The decoder takes memory for all the frames at once, so
 * each has to lie in the picture, and together they may have as many pixels as one of side x side. */
static BOOL gif_frames_allowed(const BYTE *p, DWORD size, UINT side)
{
    UINT width = LE16(p + 6), height = LE16(p + 8);
    ULONGLONG pixels = 0;
    DWORD i = 13;

    if (p[10] & 0x80) i += 3 << ((p[10] & 7) + 1);
    while (i + 2 < size && p[i] != 0x3b)
    {
        if (p[i] == 0x21)   /* an extension: a label, sub-blocks */
        {
            i = skip_gif_blocks(p, size, i + 2);
            continue;
        }
        if (p[i] != 0x2c || i + 11 > size) return FALSE;
        if (LE16(p + i + 1) + LE16(p + i + 5) > width || LE16(p + i + 3) + LE16(p + i + 7) > height) return FALSE;
        pixels += (ULONGLONG)LE16(p + i + 5) * LE16(p + i + 7);
        if (pixels > (ULONGLONG)side * side) return FALSE;
        /* the frame's own colours, the size of a code, sub-blocks */
        i = skip_gif_blocks(p, size, i + 11 + (p[i + 9] & 0x80 ? 3 << ((p[i + 9] & 7) + 1) : 0));
    }
    return pixels != 0;
}

/* Is it a PNG, GIF, BMP or JPEG file that says it is no larger than side x side? The decoders cannot be asked: the one for PNG has
 * decoded the picture before it tells the size (measured: 200 MB for a file of 190 KB). */
static BOOL size_allowed(const BYTE *p, DWORD size, UINT side)
{
    UINT width = 0, height = 0;
    DWORD i;

    if (size < 32) return FALSE;
    if (!memcmp(p, "\x89PNG\r\n\x1a\n", 8) && !memcmp(p + 12, "IHDR", 4))
    {
        width = BE32(p + 16);
        height = BE32(p + 20);
    }
    else if (!memcmp(p, "GIF8", 4))
    {
        if (!gif_frames_allowed(p, size, side)) return FALSE;
        width = LE16(p + 6);
        height = LE16(p + 8);
    }
    else if (p[0] == 'B' && p[1] == 'M')
    {
        width = LE32(p + 14) == sizeof(BITMAPCOREHEADER) ? LE16(p + 18) : LE32(p + 18);
        height = LE32(p + 14) == sizeof(BITMAPCOREHEADER) ? LE16(p + 20) : LE32(p + 22);
        if ((LONG)height < 0) height = -height;   /* the rows from the top */
    }
    else if (p[0] == 0xff && p[1] == 0xd8)
    {
        /* the segments up to the frame header, SOF0 to SOF15 without the tables that share the range */
        for (i = 2; i + 9 <= size && p[i] == 0xff; i += 2 + BE16(p + i + 2))
        {
            if (p[i + 1] < 0xc0 || p[i + 1] > 0xcf || p[i + 1] == 0xc4 || p[i + 1] == 0xc8 || p[i + 1] == 0xcc) continue;
            height = BE16(p + i + 5);
            width = BE16(p + i + 7);
            break;
        }
    }
    return width && height && width <= side && height <= side;
}

/* the first frame as 32-bit pixels with alpha */
static void *decode(BYTE *data, DWORD size, UINT side, UINT *width, UINT *height)
{
    IWICImagingFactory *factory = NULL;
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    void *bits = NULL;

    if (!size_allowed(data, size, side) || FAILED(WICCreateImagingFactory_Proxy(WINCODEC_SDK_VERSION, &factory))) return NULL;
    if (SUCCEEDED(IWICImagingFactory_CreateStream(factory, &stream)) &&
        SUCCEEDED(IWICStream_InitializeFromMemory(stream, data, size)) &&
        SUCCEEDED(IWICImagingFactory_CreateDecoderFromStream(factory, (IStream *)stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame)) &&
        SUCCEEDED(IWICBitmapFrameDecode_GetSize(frame, width, height)) &&
        *width && *height && *width <= side && *height <= side &&
        SUCCEEDED(IWICImagingFactory_CreateFormatConverter(factory, &converter)) &&
        SUCCEEDED(IWICFormatConverter_Initialize(converter, (IWICBitmapSource *)frame, &format_bgra,
                                                 WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom)) &&
        (bits = malloc((SIZE_T)*width * *height * 4)) &&
        FAILED(IWICFormatConverter_CopyPixels(converter, NULL, *width * 4, *width * *height * 4, bits)))
    {
        free(bits);
        bits = NULL;
    }
    if (converter) IWICFormatConverter_Release(converter);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (stream) IWICStream_Release(stream);
    IWICImagingFactory_Release(factory);
    return bits;
}

/* as a bitmap on white or, when icon is not NULL, as an icon with its alpha */
static HBITMAP load_picture(const WCHAR *path, int size, UINT max_side, BOOL gif, HICON *icon)
{
    struct GdiplusStartupInput input = { 1 };
    GpBitmap *src = NULL, *dst = NULL;
    GpGraphics *graphics = NULL;
    HBITMAP result = NULL;
    UINT width, height, side;
    ULONG_PTR token;
    DWORD length;
    BYTE *data;
    void *bits;

    if (!(data = read_file(path, &length))) return NULL;
    bits = gif || memcmp(data, "GIF", min(length, 3)) ? decode(data, length, max_side, &width, &height) : NULL;
    free(data);
    if (!bits) return NULL;
    if (GdiplusStartup(&token, &input, NULL) == Ok)
    {
        side = min(width, height);
        if (GdipCreateBitmapFromScan0(width, height, width * 4, PixelFormat32bppARGB, bits, &src) == Ok &&
            GdipCreateBitmapFromScan0(size, size, 0, PixelFormat32bppARGB, NULL, &dst) == Ok &&
            GdipGetImageGraphicsContext((GpImage *)dst, &graphics) == Ok)
        {
            GdipGraphicsClear(graphics, icon ? 0 : 0xffffffff);
            GdipSetInterpolationMode(graphics, InterpolationModeHighQualityBicubic);
            GdipDrawImageRectRectI(graphics, (GpImage *)src, 0, 0, size, size, (width - side) / 2, (height - side) / 2,
                                   side, side, UnitPixel, NULL, NULL, NULL);
            GdipDeleteGraphics(graphics);
            if (icon) GdipCreateHICONFromBitmap(dst, icon);
            else GdipCreateHBITMAPFromBitmap(dst, &result, 0xffffffff);
        }
        if (dst) GdipDisposeImage((GpImage *)dst);
        if (src) GdipDisposeImage((GpImage *)src);
        GdiplusShutdown(token);
    }
    free(bits);
    return result;
}

/* The middle square of a picture (PNG, JPEG, GIF or BMP) as a bitmap of SIZE x SIZE pixels, white under the transparent
 * parts; NULL for a file that is none, over 16 MB or over 8192 pixels wide or high. */
HBITMAP wexres_account_picture(const WCHAR *path, int size)
{
    return load_picture(path, size, MAX_SIDE, TRUE, NULL);
}

static BOOL unix_file_name(const char *path, WCHAR *name, int count)
{
    WCHAR *p;
    int len;

    lstrcpyW(name, L"\\\\?\\unix");
    len = lstrlenW(name);
    if (!path || path[0] != '/' || !MultiByteToWideChar(CP_UTF8, 0, path, -1, name + len, count - len)) return FALSE;
    for (p = name + len; *p; p++) if (*p == '/') *p = '\\';
    return TRUE;
}

/* The same for a Unix path, as AccountsService's IconFile has it: the picture that an account has chosen, which the logon screen
 * reads too. At most 4096 pixels wide or high, and no GIF (User Accounts saves PNG). */
HBITMAP wexres_unix_account_picture(const char *path, int size)
{
    WCHAR name[MAX_PATH + 16];

    return unix_file_name(path, name, ARRAY_SIZE(name)) ? load_picture(name, size, MAX_UNIX_SIDE, FALSE, NULL) : NULL;
}

/* A PNG file as an icon, for the icons of Linux programs; the caller destroys it */
HICON wexres_unix_icon(const char *path, int size)
{
    WCHAR name[MAX_PATH + 16];
    HICON icon = NULL;

    if (unix_file_name(path, name, ARRAY_SIZE(name))) load_picture(name, size, MAX_UNIX_SIDE, FALSE, &icon);
    return icon;
}
