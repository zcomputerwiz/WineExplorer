/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Probe (Windows 11 and Wine): LCMapStringEx with the same buffer as source and destination, for the flag combinations a caller
 * might use. XAML of the Windows App SDK upper-cases access keys in place with LCMAP_UPPERCASE | LCMAP_LINGUISTIC_CASING
 * (microsoft-ui-xaml 8b908ce2, dxaml/xcp/components/AccessKeys/AccessKey/AccessKey.cpp) and fail-fasts when it returns 0; Wine
 * refuses in-place calls with any flag but LCMAP_LOWERCASE/LCMAP_UPPERCASE. Prints result, error and output per combination.
 * Build (mingw): x86_64-w64-mingw32-gcc -O2 -o lcmap-inplace-probe.exe lcmap-inplace-probe.c
 */
#include <windows.h>
#include <stdio.h>

int main(void)
{
    static const struct { const char *name; DWORD flags; } combos[] =
    {
        {"UPPERCASE", LCMAP_UPPERCASE},
        {"LOWERCASE", LCMAP_LOWERCASE},
        {"UPPERCASE|LINGUISTIC_CASING", LCMAP_UPPERCASE | LCMAP_LINGUISTIC_CASING},
        {"LOWERCASE|LINGUISTIC_CASING", LCMAP_LOWERCASE | LCMAP_LINGUISTIC_CASING},
        {"LINGUISTIC_CASING", LCMAP_LINGUISTIC_CASING},
        {"UPPERCASE|HIRAGANA", LCMAP_UPPERCASE | LCMAP_HIRAGANA},
        {"HIRAGANA", LCMAP_HIRAGANA},
        {"FULLWIDTH", LCMAP_FULLWIDTH},
        {"UPPERCASE|FULLWIDTH", LCMAP_UPPERCASE | LCMAP_FULLWIDTH},
        {"UPPERCASE|SIMPLIFIED_CHINESE", LCMAP_UPPERCASE | LCMAP_SIMPLIFIED_CHINESE},
        {"TITLECASE", LCMAP_TITLECASE},
        {"UPPERCASE|LOCALE_USE_CP_ACP", LCMAP_UPPERCASE | LOCALE_USE_CP_ACP},
        {"SORTKEY", LCMAP_SORTKEY},
        {"UPPERCASE|NORM_IGNORECASE", LCMAP_UPPERCASE | NORM_IGNORECASE},
    };
    static const WCHAR *locales[] = {L"en-US", L"tr-TR"};
    unsigned int i, l;

    for (l = 0; l < 2; l++)
        for (i = 0; i < sizeof(combos) / sizeof(combos[0]); i++)
        {
            WCHAR buf[8] = L"aib\x0131x";   /* a i b dotless-i x, then zeros; the access key buffer is fixed size too */
            int ret;

            SetLastError(0xdeadbeef);
            ret = LCMapStringEx(locales[l], combos[i].flags, buf, 8, buf, 8, NULL, NULL, 0);
            printf("%ls %-30s ret %d error %lu out %04x %04x %04x %04x %04x\n", locales[l], combos[i].name, ret,
                   ret ? 0 : GetLastError(), buf[0], buf[1], buf[2], buf[3], buf[4]);
        }
    return 0;
}
