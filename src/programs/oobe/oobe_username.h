/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* The Linux account's name for a name as somebody types it */
#ifndef OOBE_USERNAME_H
#define OOBE_USERNAME_H

#include <windows.h>
#include <string.h>

/* The letters a-z, digits, - and _ of a UTF-8 name, in small letters. A letter with an accent counts as the letter without it
 * ("J\xc3\xb6rg M\xc3\xbcller" gives jorgmuller) and a Latin letter that is none of a-z as its usual spelling. Everything else is
 * left out, so out can be empty. The name as it was typed stays the account's full name. */
static inline void SanitizeUsername(const char *in, char *out, size_t out_len)
{
    static const struct { WCHAR letter; char text[3]; } spelling[] = {
        {0x00df, "ss"}, {0x00e6, "ae"}, {0x00f0, "d"}, {0x00f8, "o"}, {0x00fe, "th"}, {0x0111, "d"}, {0x0127, "h"},
        {0x0131, "i"}, {0x0133, "ij"}, {0x0142, "l"}, {0x014b, "n"}, {0x0153, "oe"}, {0x0167, "t"}, {0x1e9e, "ss"},
    };
    WCHAR text[256], split[1024];
    size_t i, k, n, j = 0;

    out[0] = 0;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in, -1, text, ARRAYSIZE(text))) return;
    CharLowerW(text);
    if (!FoldStringW(MAP_COMPOSITE, text, -1, split, ARRAYSIZE(split))) return;
    for (i = 0; split[i]; ++i) {
        char ascii[3] = "";

        if ((split[i] >= 'a' && split[i] <= 'z') || (split[i] >= '0' && split[i] <= '9') || split[i] == '-' || split[i] == '_')
            ascii[0] = (char)split[i];
        else for (k = 0; k < ARRAYSIZE(spelling); ++k)
            if (spelling[k].letter == split[i]) memcpy(ascii, spelling[k].text, sizeof(ascii));
        n = strlen(ascii);
        if (j + n >= out_len) break;
        memcpy(out + j, ascii, n);
        j += n;
    }
    out[j] = 0;
}

#endif /* OOBE_USERNAME_H */
