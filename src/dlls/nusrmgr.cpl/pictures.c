/*
 * User Accounts: the accounts' pictures
 *
 * The pictures to choose from are drawn here: an icon of shell32 (so an icon pack's, when there is one) on a coloured
 * ground. AccountsService keeps the chosen one, and the Welcome screen and the Start menu show it.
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

#include <stdarg.h>
#include <string.h>

#include <windows.h>
#include <objbase.h>
#include <gdiplus.h>

#include "wexhost.h"
#include "nusrmgr.h"

static const struct { UINT icon; COLORREF top, bottom; } defaults[] =   /* the icons by their number in shell32 */
{
    { 220, RGB(150, 186, 242), RGB( 74, 110, 206) },   /* people: also shown for an account without a picture */
    {  16, RGB(255, 222, 150), RGB(232, 150,  52) },   /* computer */
    {  44, RGB(196, 226, 255), RGB( 90, 150, 220) },   /* favorites */
    {  14, RGB(190, 236, 190), RGB( 70, 160,  80) },   /* network */
    { 236, RGB(255, 236, 190), RGB(220, 170,  80) },   /* pictures */
    { 237, RGB(232, 206, 250), RGB(150,  96, 200) },   /* music */
    { 238, RGB(250, 200, 200), RGB(200,  84,  84) },   /* videos */
    {  41, RGB(214, 218, 226), RGB(120, 130, 150) },   /* a compact disc */
    { 235, RGB(200, 240, 240), RGB( 70, 160, 170) },   /* documents */
    {  48, RGB(255, 246, 180), RGB(214, 186,  40) },   /* a lock */
    {  24, RGB(204, 214, 255), RGB( 96, 104, 210) },   /* help */
    {  35, RGB(224, 240, 200), RGB(130, 170,  70) },   /* desktop */
};

unsigned int picture_default_count( void )
{
    return ARRAY_SIZE(defaults);
}

HBITMAP picture_default( unsigned int index, int size )
{
    BITMAPINFO info = { { sizeof(info.bmiHeader), size, -size, 1, 32, BI_RGB } };
    COLORREF top = defaults[index].top, bottom = defaults[index].bottom;
    GRADIENT_RECT rect = { 0, 1 };
    TRIVERTEX v[2] = { { 0, 0, GetRValue( top ) << 8, GetGValue( top ) << 8, GetBValue( top ) << 8, 0 },
                       { size, size, GetRValue( bottom ) << 8, GetGValue( bottom ) << 8, GetBValue( bottom ) << 8, 0 } };
    int i, icon_size = size * 2 / 3;
    HBITMAP bitmap;
    HGDIOBJ old;
    HICON icon;
    DWORD *bits;
    HDC hdc;

    if (!(bitmap = CreateDIBSection( NULL, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0 ))) return NULL;
    hdc = CreateCompatibleDC( NULL );
    old = SelectObject( hdc, bitmap );
    GdiGradientFill( hdc, v, 2, &rect, 1, GRADIENT_FILL_RECT_V );
    if ((icon = LoadImageW( GetModuleHandleW( L"shell32.dll" ), MAKEINTRESOURCEW( defaults[index].icon ), IMAGE_ICON,
                            icon_size, icon_size, 0 )))
    {
        DrawIconEx( hdc, (size - icon_size) / 2, (size - icon_size) / 2, icon, icon_size, icon_size, 0, NULL, DI_NORMAL );
        DestroyIcon( icon );
    }
    SelectObject( hdc, old );
    DeleteDC( hdc );
    /* drawing leaves the alpha of some pixels at 0, and an image list would take those for transparent */
    GdiFlush();
    for (i = 0; i < size * size; i++) bits[i] |= 0xff000000;
    return bitmap;
}

/* the middle square of a picture in any format GDI+ reads; NULL when it is none */
HBITMAP picture_from_file( const WCHAR *path, int size )
{
    GpBitmap *src = NULL, *dst = NULL;
    GpGraphics *graphics = NULL;
    HBITMAP result = NULL;
    LARGE_INTEGER file_size;
    HANDLE handle;
    UINT width = 0, height = 0, side;

    handle = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL );
    if (handle == INVALID_HANDLE_VALUE) return NULL;
    if (!GetFileSizeEx( handle, &file_size ) || file_size.QuadPart <= 0 || file_size.QuadPart > 16 * 1024 * 1024)
    {
        CloseHandle( handle );
        return NULL;
    }
    CloseHandle( handle );
    if (GdipCreateBitmapFromFile( path, &src ) != Ok) return NULL;
    GdipGetImageWidth( (GpImage *)src, &width );
    GdipGetImageHeight( (GpImage *)src, &height );
    side = min( width, height );
    if (side && width <= 8192 && height <= 8192 &&
        GdipCreateBitmapFromScan0( size, size, 0, PixelFormat32bppARGB, NULL, &dst ) == Ok &&
        GdipGetImageGraphicsContext( (GpImage *)dst, &graphics ) == Ok)
    {
        GdipGraphicsClear( graphics, 0xffffffff );   /* under the transparent parts of a picture */
        GdipSetInterpolationMode( graphics, InterpolationModeHighQualityBicubic );
        GdipDrawImageRectRectI( graphics, (GpImage *)src, 0, 0, size, size, (width - side) / 2, (height - side) / 2,
                                side, side, UnitPixel, NULL, NULL, NULL );
        GdipDeleteGraphics( graphics );
        GdipCreateHBITMAPFromBitmap( dst, &result, 0xffffffff );
    }
    if (dst) GdipDisposeImage( (GpImage *)dst );
    GdipDisposeImage( (GpImage *)src );
    return result;
}

HBITMAP picture_from_unix_file( const char *path, int size )
{
    WCHAR name[MAX_PATH + 16] = L"\\\\?\\unix", *p;
    int len = lstrlenW( name );

    if (!path || path[0] != '/' || !MultiByteToWideChar( CP_UTF8, 0, path, -1, name + len, ARRAY_SIZE(name) - len )) return NULL;
    for (p = name + len; *p; p++) if (*p == '/') *p = '\\';
    return picture_from_file( name, size );
}

static BOOL save_png( HBITMAP bitmap, const WCHAR *path )
{
    static const CLSID png = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    GpBitmap *image = NULL;
    BOOL ret;

    if (GdipCreateBitmapFromHBITMAP( bitmap, NULL, &image ) != Ok) return FALSE;
    ret = GdipSaveImageToFile( (GpImage *)image, path, &png, NULL ) == Ok;
    GdipDisposeImage( (GpImage *)image );
    return ret;
}

/* AccountsService takes the picture as a file, which it reads as the caller and copies */
DWORD picture_set( HWND owner, const struct account *account, HBITMAP bitmap )
{
    char *(CDECL *get_unix_name)( const WCHAR * ) =
        (void *)GetProcAddress( GetModuleHandleW( L"kernel32.dll" ), "wine_get_unix_file_name" );
    WCHAR dir[MAX_PATH], file[MAX_PATH];
    char *unix_name;
    DWORD err = ERROR_NOT_SUPPORTED;

    if (!get_unix_name) return ERROR_NOT_SUPPORTED;
    if (!GetTempPathW( ARRAY_SIZE(dir), dir ) || !GetTempFileNameW( dir, L"usr", 0, file )) return GetLastError();
    if (!save_png( bitmap, file )) err = ERROR_WRITE_FAULT;
    else if ((unix_name = get_unix_name( file )))
    {
        err = WexAccountSetPicture( owner, account->own ? NULL : account->id, unix_name );
        HeapFree( GetProcessHeap(), 0, unix_name );
    }
    DeleteFileW( file );
    return err;
}
