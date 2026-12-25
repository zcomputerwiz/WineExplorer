/*
 * Font quality versus the session smoothing setting (B320).
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Build with: gcc -Wall b320-font-quality-probe.c -o b320.exe -lgdi32 -luser32
 * Run in a disposable interactive Windows session. Does not persist settings.
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>

#define WIDTH 320
#define HEIGHT 48

static BOOL measure(HDC dc, DWORD *pixels, BYTE quality)
{
    HFONT font, old_font;
    unsigned int gray = 0, color = 0, black = 0, i;
    BOOL ok;

    font = CreateFontW(-21, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, quality, DEFAULT_PITCH, L"Arial");
    if (!font) return FALSE;
    old_font = SelectObject(dc, font);
    PatBlt(dc, 0, 0, WIDTH, HEIGHT, WHITENESS);
    ok = TextOutW(dc, 4, 4, L"Font smoothing AaWxyz", 21);
    GdiFlush();
    for (i = 0; i < WIDTH * HEIGHT; ++i)
    {
        DWORD p = pixels[i] & 0xffffff;
        if (!p) ++black;
        else if (p != 0xffffff)
        {
            if ((p & 0xff) * 0x010101 == p) ++gray;
            else ++color;
        }
    }
    printf("  quality=%u draw=%d black=%u gray=%u colored=%u\n", quality, ok, black, gray, color);
    SelectObject(dc, old_font);
    DeleteObject(font);
    return ok && black;
}

int main(int argc, char **argv)
{
    static const BYTE qualities[] = {DEFAULT_QUALITY, NONANTIALIASED_QUALITY, ANTIALIASED_QUALITY,
                                     CLEARTYPE_QUALITY, CLEARTYPE_NATURAL_QUALITY};
    BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), WIDTH, HEIGHT, 1, 32, BI_RGB}};
    HBITMAP bmp, old_bmp;
    HDC dc = CreateCompatibleDC(NULL);
    BOOL saved, enabled, ok = TRUE;
    BOOL current_only = argc == 2 && !strcmp(argv[1], "--current");
    DWORD type, *pixels;
    unsigned int i;

    if (!dc || !SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &saved, 0) ||
        !SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0, &type, 0))
        return 1;
    bmp = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&pixels, NULL, 0);
    if (!bmp) return 1;
    old_bmp = SelectObject(dc, bmp);
    SetTextColor(dc, RGB(0, 0, 0));
    SetBkMode(dc, TRANSPARENT);
    for (i = 0; i < (current_only ? 1 : 2); ++i)
    {
        unsigned int j;

        enabled = saved;
        if (!current_only && (!SystemParametersInfoW(SPI_SETFONTSMOOTHING, i, NULL, 0) ||
            !SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &enabled, 0) || enabled != (BOOL)i))
        {
            ok = FALSE;
            break;
        }
        printf("FontSmoothing=%d FontSmoothingType=%lu\n", enabled, type);
        for (j = 0; j < sizeof(qualities) / sizeof(qualities[0]); ++j)
            if (!measure(dc, pixels, qualities[j])) ok = FALSE;
    }
    if (!current_only && !SystemParametersInfoW(SPI_SETFONTSMOOTHING, saved, NULL, 0)) ok = FALSE;
    SelectObject(dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    return !ok;
}
