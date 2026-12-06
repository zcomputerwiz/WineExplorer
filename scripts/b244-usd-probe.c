/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The user shared data a process sees (docs/KNOWN_BUGS.md B244; the suite section s0_service): its static fields were
 * set by the server's designated sender, and the server keeps its time fields running. Prints "ok ..." / "FAIL ..."
 * lines and "usd=PASS" or "usd=FAIL" (to the file OUT with the arguments "report OUT"); exit status 0 only if all passed. Reads the page at 0x7ffe0000 by its documented
 * offsets (KUSER_SHARED_DATA, as in Wine's include/ddk/wdm.h). "spawn SCRIPT" only starts the Unix script SCRIPT and
 * waits for it.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>

static int failures;

static void check(int cond, const char *what, unsigned long got)
{
    if (cond) printf("ok %s (%#lx)\n", what, got);
    else { printf("FAIL %s (got %#lx)\n", what, got); failures++; }
}

int main(int argc, char **argv)
{
    const volatile BYTE *usd = (const volatile BYTE *)0x7ffe0000;
    ULONG mult = *(const volatile ULONG *)(usd + 0x4);
    USHORT arch = *(const volatile USHORT *)(usd + 0x26a);
    ULONG pages = *(const volatile ULONG *)(usd + 0x2e8);
    ULONG cpus = *(const volatile ULONG *)(usd + 0x3c0);
    DWORD t0, t1;

    /* "spawn SCRIPT": start the Unix script SCRIPT (a Windows path) and wait for it; in session 0 the script gets a
     * launch capability of this process (B241), which s0_launchcap's B244 rows need */
    if (argc >= 3 && !strcmp(argv[1], "spawn"))
    {
        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        char cmd[MAX_PATH + 4];

        snprintf(cmd, sizeof(cmd), "\"%s\"", argv[2]);
        if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 3;
        WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return 0;
    }
    /* "report OUT": write the results to the file OUT (a process launched into a session, as s0_userlaunch's) */
    if (argc >= 3 && !strcmp(argv[1], "report") && !freopen(argv[2], "w", stdout)) return 2;
    check(mult == 1u << 24, "TickCountMultiplier is 1<<24", mult);
    check(arch == PROCESSOR_ARCHITECTURE_AMD64 || arch == PROCESSOR_ARCHITECTURE_INTEL ||
          arch == PROCESSOR_ARCHITECTURE_ARM64 || arch == PROCESSOR_ARCHITECTURE_ARM,
          "NativeProcessorArchitecture is set", arch);
    check(pages != 0, "NumberOfPhysicalPages is set", pages);
    check(cpus != 0, "ActiveProcessorCount is set", cpus);
    t0 = GetTickCount();
    Sleep(500);
    t1 = GetTickCount();
    check(t1 - t0 >= 300, "GetTickCount advances over a 500 ms sleep", t1 - t0);
    printf("usd=%s\n", failures ? "FAIL" : "PASS");
    {
        /* the version fields, which the first process's wineboot sets through the server: a line of their own, since a
         * session 0 whose first process died before sending keeps them unset */
        int usd_failures = failures;
        ULONG major = *(const volatile ULONG *)(usd + 0x26c);
        BYTE valid = *(const volatile BYTE *)(usd + 0x268);
        const volatile WCHAR *root = (const volatile WCHAR *)(usd + 0x30);
        static const WCHAR expect[] = L"C:\\windows";
        int i, same = 1;

        for (i = 0; i < (int)(sizeof(expect) / sizeof(expect[0])); i++) if (root[i] != expect[i]) same = 0;
        check(major != 0, "NtMajorVersion is set", major);
        check(valid == 1, "ProductTypeIsValid is set", valid);
        check(same, "NtSystemRoot is C:\\windows", root[0]);
        printf("version=%s\n", failures > usd_failures ? "FAIL" : "PASS");
    }
    return failures != 0;
}
