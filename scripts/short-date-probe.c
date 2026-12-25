/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Build with MinGW: gcc short-date-probe.c -o short-date-probe.exe
 * Run on Windows Vista or later. No regional settings are changed.
 */

#define _WIN32_WINNT 0x0600
#include <windows.h>
#include <stdio.h>

int main(void)
{
    static const WCHAR *const names[] = {
        L"be", L"be-BY", L"da", L"da-DK", L"da-GL", L"de", L"de-AT", L"de-BE",
        L"de-CH", L"de-DE", L"de-IT", L"de-LI", L"de-LU", L"dsb", L"dsb-DE",
        L"et", L"et-EE", L"fi", L"fi-FI", L"he", L"he-IL", L"hsb", L"hsb-DE",
        L"ie", L"ie-EE", L"is", L"is-IS", L"ka", L"ka-GE", L"lb", L"lb-LU",
        L"lld", L"lld-IT", L"nb", L"nb-NO", L"nb-SJ", L"nds", L"nds-DE",
        L"nds-NL", L"nn", L"nn-NO", L"no", L"prg", L"prg-001", L"prg-PL",
        L"smn", L"smn-FI", L"sq", L"sq-AL", L"sq-MK", L"sq-XK", L"sv-FI",
        L"tg", L"tg-Cyrl", L"tg-Cyrl-TJ", L"tr", L"tr-CY", L"tr-TR"
    };
    const SYSTEMTIME date = {.wYear = 2026, .wMonth = 1, .wDay = 2};
    WCHAR pattern[128], formatted[128];
    DWORD i;

    for (i = 0; i < ARRAYSIZE(names); ++i)
    {
        if (!GetLocaleInfoEx(names[i], LOCALE_SSHORTDATE | LOCALE_NOUSEROVERRIDE,
                             pattern, ARRAYSIZE(pattern)))
        {
            printf("%ls: locale query failed (%lu)\n", names[i], GetLastError());
            continue;
        }
        if (GetDateFormatEx(names[i], DATE_SHORTDATE | LOCALE_NOUSEROVERRIDE,
                            &date, NULL, formatted, ARRAYSIZE(formatted), NULL))
            printf("%ls: %ls -> %ls\n", names[i], pattern, formatted);
        else
            printf("%ls: %ls (formatting failed: %lu)\n", names[i], pattern, GetLastError());
    }
    return 0;
}
