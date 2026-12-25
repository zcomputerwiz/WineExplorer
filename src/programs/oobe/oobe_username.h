/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright 2026 WineExplorer contributors */
/* The Linux account's name for a name as somebody types it. The typed one stays the account's full name. */
#ifndef OOBE_USERNAME_H
#define OOBE_USERNAME_H

#include <windows.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define OOBE_ACCOUNT_CHARS 32   /* longer names of accounts are cut in places */

/* The letters a-z, digits, - and _ of a UTF-8 name, in small letters. A letter with an accent counts as the letter without it
 * ("J\xc3\xb6rg M\xc3\xbcller" gives jorgmuller) and a Latin letter that is none of a-z as its usual spelling. Everything else is
 * left out, so out can be empty. */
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

/* a letter or a digit of any script */
static inline bool OobeNameHasLetter(const char *name)
{
    WCHAR text[256];
    WORD types[256];
    int i, len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, text, ARRAYSIZE(text));

    if (len < 2 || !GetStringTypeW(CT_CTYPE1, text, len - 1, types)) return false;
    for (i = 0; i < len - 1; ++i)
        if (types[i] & (C1_ALPHA | C1_DIGIT)) return true;
    return false;
}

/* The same name for the user: the size of the letters does not count. */
static inline bool OobeSameName(const char *a, const char *b)
{
    WCHAR textA[256], textB[256];

    return MultiByteToWideChar(CP_UTF8, 0, a, -1, textA, ARRAYSIZE(textA)) &&
           MultiByteToWideChar(CP_UTF8, 0, b, -1, textB, ARRAYSIZE(textB)) && !lstrcmpiW(textA, textB);
}

/* An account name for the typed one that useradd takes and taken() does not know: the plain letters of the name, "user" for a name
 * without any (Cyrillic, Chinese), before digits alone, and a number from 2 on at the end when the name is taken. out is empty
 * for a name without a letter or digit of any script. */
static inline void MakeAccountName(const char *typed, bool (*taken)(const char *name), char out[OOBE_ACCOUNT_CHARS + 1])
{
    char clean[OOBE_ACCOUNT_CHARS + 1], base[OOBE_ACCOUNT_CHARS + 1], suffix[12];
    const char *start = clean;
    unsigned int n;

    out[0] = 0;
    if (!OobeNameHasLetter(typed)) return;
    SanitizeUsername(typed, clean, sizeof(clean));
    while (*start == '-') ++start;
    if (strpbrk(start, "abcdefghijklmnopqrstuvwxyz")) snprintf(base, sizeof(base), "%s", start);
    else snprintf(base, sizeof(base), "user%.*s", (int)strspn(start, "0123456789"), start);
    snprintf(out, OOBE_ACCOUNT_CHARS + 1, "%s", base);
    for (n = 2; n < 10000 && taken(out); ++n) {
        snprintf(suffix, sizeof(suffix), "%u", n);
        snprintf(out, OOBE_ACCOUNT_CHARS + 1, "%.*s%s", (int)(OOBE_ACCOUNT_CHARS - strlen(suffix)), base, suffix);
    }
}

#endif /* OOBE_USERNAME_H */
