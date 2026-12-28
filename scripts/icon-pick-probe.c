/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* icon-pick-probe.c: which image of an icon is taken for a size that the icon does not have, and how it is scaled (B402), to be compared
 * with Windows. It makes the icons itself: in the first ones each image has one colour that tells its size and depth, in the last ones
 * the picture is made of thin columns. No window is shown and nothing is changed but files in the folder of OUT.txt.
 *   icon-pick-probe.exe OUT.txt
 * Build: x86_64-w64-mingw32-gcc -O2 -municode -o icon-pick-probe.exe icon-pick-probe.c -lgdi32 -luser32 */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <stdio.h>

struct image { int size, bits, said; };   /* said: the depth in the directory if it is another one, -1: 0, as some tools write it */

static int said(const struct image *image) { return image->said < 0 ? 0 : image->said ? image->said : image->bits; }
static int colours(const struct image *image) { return image->bits < 8 ? 1 << image->bits : 0; }
struct kind { const char *name; int count; struct image images[9]; };

static FILE *out;
static WCHAR folder[MAX_PATH];

/* the colour of an image: green is its size, red its depth */
static DWORD colour(const struct image *image) { return 0xff000000 | (image->bits * 4) << 16 | image->size << 8; }

/* an image as in a resource; pattern 0: one colour, 1: columns, every fourth white, the others black, 2: the left half see-through,
 * 3: as 1 without an alpha channel, 4: as 1 with half see-through pixels */
static DWORD make_image(BYTE *data, const struct image *image, int pattern)
{
    BITMAPINFOHEADER *info = (BITMAPINFOHEADER *)data;
    int size = image->size, colours = image->bits <= 8 ? 1 << image->bits : 0, stride = (size * image->bits + 31) / 32 * 4;
    int mask = (size + 31) / 32 * 4, x, y;
    DWORD *table = (DWORD *)(info + 1);
    BYTE *bits = (BYTE *)(table + colours);

    memset(info, 0, sizeof(*info));
    info->biSize = sizeof(*info); info->biWidth = size; info->biHeight = 2 * size; info->biPlanes = 1; info->biBitCount = image->bits;
    for (x = 0; x < colours; x++) table[x] = colour(image) & 0xffffff;
    memset(bits, 0, (stride + mask) * size);
    if (image->bits == 32)
        for (y = 0; y < size; y++)
            for (x = 0; x < size; x++)
                ((DWORD *)(bits + y * stride))[x] = pattern == 1 ? (x % 4 ? 0xff000000 : 0xffffffff) :
                    pattern == 3 ? (x % 4 ? 0 : 0xffffff) : pattern == 4 ? (x % 4 ? 0x80000000 : 0x80ffffff) :
                    pattern == 2 && x < size / 2 ? 0x00000000 : pattern == 2 ? 0xffffffff : colour(image);
    if (image->bits == 8 && pattern) table[1] = 0xffffff, table[0] = 0;
    if (image->bits == 8 && pattern) for (y = 0; y < size; y++) for (x = 0; x < size; x++) bits[y * stride + x] = !(x % 4);
    if (image->bits == 24) for (y = 0; y < size; y++) for (x = 0; x < 3 * size; x++)
        bits[y * stride + x] = pattern ? (x / 3 % 4 ? 0 : 0xff) : colour(image) >> (x % 3 * 8);
    return bits + (stride + mask) * size - data;
}

static void make_file(const WCHAR *path, const struct kind *kind, int pattern)
{
    static BYTE data[70000];
    BYTE entry[16] = { 0 };
    WORD head[3] = { 0, 1, kind->count };
    DWORD offset = sizeof(head) + 16 * kind->count, size;
    FILE *file = _wfopen(path, L"wb");
    int i;

    fwrite(head, sizeof(head), 1, file);
    for (i = 0; i < kind->count; i++)
    {
        size = make_image(data, &kind->images[i], pattern);
        entry[0] = entry[1] = kind->images[i].size;
        entry[2] = colours(&kind->images[i]);
        entry[4] = 1; entry[6] = said(&kind->images[i]);
        memcpy(entry + 8, &size, 4); memcpy(entry + 12, &offset, 4);
        fwrite(entry, sizeof(entry), 1, file);
        offset += size;
    }
    for (i = 0; i < kind->count; i++)
    {
        size = make_image(data, &kind->images[i], pattern);
        fwrite(data, size, 1, file);
    }
    fclose(file);
}

static int pixels(HICON icon, DWORD *bits)
{
    BITMAPINFO info = { { sizeof(info.bmiHeader) } };
    ICONINFO ii;
    BITMAP bm;
    HDC dc;

    if (!icon || !GetIconInfo(icon, &ii)) return 0;
    if (!ii.hbmColor || !GetObjectW(ii.hbmColor, sizeof(bm), &bm)) return 0;
    info.bmiHeader.biWidth = bm.bmWidth; info.bmiHeader.biHeight = -bm.bmHeight; info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
    dc = CreateCompatibleDC(NULL);
    GetDIBits(dc, ii.hbmColor, 0, bm.bmHeight, bits, &info, DIB_RGB_COLORS);
    DeleteDC(dc);
    DeleteObject(ii.hbmColor); DeleteObject(ii.hbmMask);
    return bm.bmWidth;
}

static void say(const char *what, HICON icon, int row)
{
    static DWORD bits[256 * 256];
    int size = pixels(icon, bits), x;
    DWORD c;

    if (!size) { fprintf(out, " %s none", what); return; }
    c = bits[size / 2 * size + size / 2];
    if (!row) fprintf(out, " %s %d:%d/%d", what, size, (int)(c >> 8 & 0xff), (int)(c >> 16 & 0xff) / 4);
    else
    {
        fprintf(out, "  %-15s", what);
        for (x = 0; x < size; x++) fprintf(out, row == 2 ? " %08lx" : " %02lx", row == 2 ? bits[size / 2 * size + x] : bits[size / 2 * size + x] & 0xff);
        fprintf(out, "\n");
    }
    if (icon) DestroyIcon(icon);
}

static int lookup(const struct kind *kind, int size)
{
    #pragma pack(push, 2)
    struct { WORD reserved, type, count; struct { BYTE w, h, colours, reserved; WORD planes, bits; DWORD bytes; WORD id; } entries[9]; } dir = { 0, 1 };
    #pragma pack(pop)
    int i, id;

    dir.count = kind->count;
    for (i = 0; i < kind->count; i++)
    {
        dir.entries[i].w = dir.entries[i].h = kind->images[i].size;
        dir.entries[i].colours = colours(&kind->images[i]);
        dir.entries[i].planes = 1; dir.entries[i].bits = said(&kind->images[i]);
        dir.entries[i].bytes = 1000; dir.entries[i].id = i + 1;
    }
    id = LookupIconIdFromDirectoryEx((BYTE *)&dir, TRUE, size, size, LR_DEFAULTCOLOR);
    return id ? kind->images[id - 1].size * 100 + kind->images[id - 1].bits : 0;
}

int wmain(int argc, WCHAR **argv)
{
    static const struct kind kinds[] =
    {
        { "16 32 48 of 32 bit", 3, { { 16, 32 }, { 32, 32 }, { 48, 32 } } },
        { "48 32 16 of 32 bit", 3, { { 48, 32 }, { 32, 32 }, { 16, 32 } } },
        { "each of 4, 8, 32 bit", 9, { { 16, 4 }, { 16, 8 }, { 16, 32 }, { 32, 4 }, { 32, 8 }, { 32, 32 }, { 48, 4 }, { 48, 8 }, { 48, 32 } } },
        { "the other way round", 9, { { 48, 32 }, { 48, 8 }, { 48, 4 }, { 32, 32 }, { 32, 8 }, { 32, 4 }, { 16, 32 }, { 16, 8 }, { 16, 4 } } },
        { "24 of 4 bit beside 16 32 48 of 32 bit", 4, { { 24, 4 }, { 16, 32 }, { 32, 32 }, { 48, 32 } } },
        { "16 and 48 of 32 bit, 32 of 8 bit", 3, { { 16, 32 }, { 32, 8 }, { 48, 32 } } },
        { "16 of 32 bit, 32 of 8 bit", 2, { { 16, 32 }, { 32, 8 } } },
        { "32 of 8 bit, 16 of 32 bit", 2, { { 32, 8 }, { 16, 32 } } },
        { "20 and 28 of 32 bit", 2, { { 20, 32 }, { 28, 32 } } },
        { "23 and 26 of 32 bit", 2, { { 23, 32 }, { 26, 32 } } },
        { "26 and 23 of 32 bit", 2, { { 26, 32 }, { 23, 32 } } },
        { "24 of 24 bit, 32 of 32 bit", 2, { { 24, 24 }, { 32, 32 } } },
        { "32 of 32 bit, 24 of 24 bit", 2, { { 32, 32 }, { 24, 24 } } },
        { "24 of 24 bit, 33 of 32 bit", 2, { { 24, 24 }, { 33, 32 } } },
        { "24 of 24 bit, 31 of 32 bit", 2, { { 24, 24 }, { 31, 32 } } },
        { "24 of 8 bit, 47 of 32 bit", 2, { { 24, 8 }, { 47, 32 } } },
        { "24 of 8 bit, 49 of 32 bit", 2, { { 24, 8 }, { 49, 32 } } },
        { "24 of 4 bit, 51 of 32 bit", 2, { { 24, 4 }, { 51, 32 } } },
        { "24 of 4 bit, 53 of 32 bit", 2, { { 24, 4 }, { 53, 32 } } },
        { "no depths: 16 32 48 of 32 bit", 3, { { 16, 32, -1 }, { 32, 32, -1 }, { 48, 32, -1 } } },
        { "no depths: each of 4, 8, 32 bit", 9, { { 16, 4, -1 }, { 16, 8, -1 }, { 16, 32, -1 }, { 32, 4, -1 }, { 32, 8, -1 }, { 32, 32, -1 }, { 48, 4, -1 }, { 48, 8, -1 }, { 48, 32, -1 } } },
        { "no depths: the other way round", 9, { { 48, 32, -1 }, { 48, 8, -1 }, { 48, 4, -1 }, { 32, 32, -1 }, { 32, 8, -1 }, { 32, 4, -1 }, { 16, 32, -1 }, { 16, 8, -1 }, { 16, 4, -1 } } },
        { "24 of 32 bit without a depth, 32 of 32 bit", 2, { { 24, 32, -1 }, { 32, 32 } } },
        { "24 of 32 bit without a depth, 55 of 32 bit", 2, { { 24, 32, -1 }, { 55, 32 } } },
        { "24 of 32 bit without a depth, 57 of 32 bit", 2, { { 24, 32, -1 }, { 57, 32 } } },
        { "24 of 4 bit without a depth, 51 of 32 bit", 2, { { 24, 4, -1 }, { 51, 32 } } },
        { "24 of 4 bit without a depth, 53 of 32 bit", 2, { { 24, 4, -1 }, { 53, 32 } } },
        { "24 of 4 bit without a depth, 55 of 32 bit", 2, { { 24, 4, -1 }, { 55, 32 } } },
        { "24 of 4 bit without a depth, 57 of 32 bit", 2, { { 24, 4, -1 }, { 57, 32 } } },
        { "24 of 32 bit without a depth, 24 of 4 bit", 2, { { 24, 32, -1 }, { 24, 4 } } },
        { "24 of 1 bit without a depth, 54 of 32 bit", 2, { { 24, 1, -1 }, { 54, 32 } } },
        { "24 of 1 bit without a depth, 56 of 32 bit", 2, { { 24, 1, -1 }, { 56, 32 } } },
        { "24 of 4 bit called 32, 32 of 32 bit", 2, { { 24, 4, 32 }, { 32, 32 } } },
        { "24 of 32 bit called 4, 32 of 32 bit", 2, { { 24, 32, 4 }, { 32, 32 } } },
    };
    static const int sizes[] = { 16, 18, 20, 22, 24, 26, 28, 32, 36, 40, 44, 48, 64 };
    static const struct kind one[] = { { "32", 1, { { 32, 32 } } }, { "16", 1, { { 16, 32 } } },
                                       { "32 of 8 bit", 1, { { 32, 8 } } }, { "32 of 24 bit", 1, { { 32, 24 } } } };
    static const char *names[] = { "", "columns", "half see-through", "columns without alpha", "columns, alpha 80" };
    int k, s, p, value;
    WCHAR path[MAX_PATH];
    HICON icon;

    if (argc < 2 || !(out = _wfopen(argv[1], L"w"))) return 2;
    lstrcpynW(folder, argv[1], MAX_PATH);
    if (wcsrchr(folder, '\\')) wcsrchr(folder, '\\')[1] = 0; else folder[0] = 0;
    fprintf(out, "size:SIZE/DEPTH of the image that is taken\n");
    for (k = 0; k < ARRAYSIZE(kinds); k++)
    {
        swprintf(path, MAX_PATH, L"%lsicon-pick-%d.ico", folder, k);
        make_file(path, &kinds[k], 0);
        fprintf(out, "%s\n", kinds[k].name);
        for (s = 0; s < ARRAYSIZE(sizes); s++)
        {
            fprintf(out, "  %d:", sizes[s]);
            value = lookup(&kinds[k], sizes[s]);
            fprintf(out, " Lookup %d/%d", value / 100, value % 100);
            say("LoadImage", LoadImageW(NULL, path, IMAGE_ICON, sizes[s], sizes[s], LR_LOADFROMFILE), 0);
            icon = NULL;
            PrivateExtractIconsW(path, 0, sizes[s], sizes[s], &icon, NULL, 1, 0);
            say("PrivateExtractIcons", icon, 0);
            fprintf(out, "\n");
        }
        DeleteFileW(path);
    }
    /* the scaling: pattern 1 as the blue values of a row, pattern 2 as whole pixels */
    for (p = 1; p <= 4; p++)
        for (k = 0; k < ARRAYSIZE(one); k++)
            for (s = 0; s < ARRAYSIZE(sizes); s++)
            {
                static BYTE data[70000];
                DWORD bytes;
                if (sizes[s] != 20 && sizes[s] != 24 && sizes[s] != 40 && sizes[s] != 48) continue;
                if (p > 1 && (sizes[s] != 24 || k > 1)) continue;
                swprintf(path, MAX_PATH, L"%lsicon-pick-p.ico", folder);
                make_file(path, &one[k], p);
                fprintf(out, "%s to %d, %s\n", one[k].name, sizes[s], names[p]);
                say("LoadImage", LoadImageW(NULL, path, IMAGE_ICON, sizes[s], sizes[s], LR_LOADFROMFILE), p == 1 ? 1 : 2);
                icon = NULL;
                PrivateExtractIconsW(path, 0, sizes[s], sizes[s], &icon, NULL, 1, 0);
                say("PrivateExtract", icon, p == 1 ? 1 : 2);
                bytes = make_image(data, &one[k].images[0], p);
                say("FromResource", CreateIconFromResourceEx(data, bytes, TRUE, 0x30000, sizes[s], sizes[s], 0), p == 1 ? 1 : 2);
                say("CopyImage", CopyImage(LoadImageW(NULL, path, IMAGE_ICON, 0, 0, LR_LOADFROMFILE), IMAGE_ICON, sizes[s], sizes[s], 0), p == 1 ? 1 : 2);
                DeleteFileW(path);
                {
                    /* DrawIconEx of the image as it is, scaled while it is drawn, on gray */
                    BITMAPINFO info = { { sizeof(info.bmiHeader), sizes[s], -sizes[s], 1, 32 } };
                    HDC dc = CreateCompatibleDC(NULL);
                    RECT rect = { 0, 0, sizes[s], sizes[s] };
                    HBITMAP dib;
                    DWORD *bits;
                    int x;

                    dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
                    SelectObject(dc, dib);
                    FillRect(dc, &rect, GetStockObject(GRAY_BRUSH));
                    icon = CreateIconFromResourceEx(data, bytes, TRUE, 0x30000, 0, 0, 0);
                    DrawIconEx(dc, 0, 0, icon, sizes[s], sizes[s], 0, NULL, DI_NORMAL);
                    GdiFlush();
                    fprintf(out, "  %-15s", "DrawIconEx");
                    for (x = 0; x < sizes[s]; x++) fprintf(out, " %02lx", bits[sizes[s] / 2 * sizes[s] + x] & 0xff);
                    fprintf(out, "\n");
                    DestroyIcon(icon); DeleteDC(dc); DeleteObject(dib);
                }
            }
    fprintf(out, "done\n");
    fclose(out);
    return 0;
}
