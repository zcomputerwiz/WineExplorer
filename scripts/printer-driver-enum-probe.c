/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * Build as x86 and x64 with MinGW: gcc printer-driver-enum-probe.c -o printer-driver-enum-probe.exe -lwinspool
 * Run on the affected installation and on Windows, as the same kind of user.
 * The probe makes no changes to printers or drivers.
 */

#include <windows.h>
#include <winspool.h>
#include <stdio.h>
#include <stdlib.h>

static void probe(char *env_a, WCHAR *env_w, DWORD level, BOOL wide)
{
    const DWORD sentinel = 0xdeadbeef;
    DWORD needed = sentinel, returned = sentinel, size, error, i;
    BYTE *buffer;
    BOOL ok;

    SetLastError(sentinel);
    ok = wide ? EnumPrinterDriversW(NULL, env_w, level, NULL, 0, &needed, &returned)
              : EnumPrinterDriversA(NULL, env_a, level, NULL, 0, &needed, &returned);
    error = GetLastError();
    printf("%s level %lu %c: size query result=%d error=%#lx needed=%lu count=%lu\n",
           env_a ? env_a : "(default)", level, wide ? 'W' : 'A', ok, error, needed, returned);
    if (ok || error != ERROR_INSUFFICIENT_BUFFER || !needed || needed == sentinel)
        return;

    size = needed;
    if (!(buffer = calloc(1, size)))
        return;
    needed = returned = sentinel;
    SetLastError(sentinel);
    ok = wide ? EnumPrinterDriversW(NULL, env_w, level, buffer, size, &needed, &returned)
              : EnumPrinterDriversA(NULL, env_a, level, buffer, size, &needed, &returned);
    error = GetLastError();
    printf("  data result=%d error=%#lx needed=%lu count=%lu\n", ok, error, needed, returned);
    if (wide && level == 3 && ok && returned <= size / sizeof(DRIVER_INFO_3W))
    {
        DRIVER_INFO_3W *driver = (DRIVER_INFO_3W *)buffer;

        for (i = 0; i < returned; ++i)
        {
            printf("  driver %lu: name=%ls environment=%ls present(driver,data,config,help,dependent,monitor,datatype)="
                   "%d%d%d%d%d%d%d\n", i, driver[i].pName ? driver[i].pName : L"(none)",
                   driver[i].pEnvironment ? driver[i].pEnvironment : L"(none)",
                   !!driver[i].pDriverPath, !!driver[i].pDataFile, !!driver[i].pConfigFile,
                   !!driver[i].pHelpFile, !!driver[i].pDependentFiles, !!driver[i].pMonitorName,
                   !!driver[i].pDefaultDataType);
        }
    }
    free(buffer);
}

int main(void)
{
    static const DWORD levels[] = {1, 2, 3, 4, 5, 6, 8};
    static struct
    {
        char *a;
        WCHAR *w;
    } envs[] =
    {
        {NULL, NULL}, {"Windows NT x86", L"Windows NT x86"}, {"Windows x64", L"Windows x64"},
        {"all", L"all"}
    };
    unsigned int i, j;

    printf("%u-bit, ACP %u\n", (unsigned int)(sizeof(void *) * 8), GetACP());
    for (i = 0; i < ARRAYSIZE(envs); ++i)
        for (j = 0; j < ARRAYSIZE(levels); ++j)
        {
            probe(envs[i].a, envs[i].w, levels[j], FALSE);
            probe(envs[i].a, envs[i].w, levels[j], TRUE);
        }
    return 0;
}
