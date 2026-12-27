/*
 * WineExplorer Desktop Environment - General System Information Page (sysdm.cpl)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(__i386__) || defined(__x86_64__)
#include <intrin.h>
#endif

#include "sysdm.h"
#include "winternl.h"
#include "wexhost.h"

static BOOL query_hardware_cpuid_brand(WCHAR *out_str, size_t max_chars)
{
#if defined(__i386__) || defined(__x86_64__)
    int regs[4];
    char brand[49] = {0};
    char *p;

    __cpuid(regs, 0x80000000);
    if ((unsigned int)regs[0] >= 0x80000004)
    {
        __cpuid((int *)&brand[0], 0x80000002);
        __cpuid((int *)&brand[16], 0x80000003);
        __cpuid((int *)&brand[32], 0x80000004);
        brand[48] = '\0';

        /* Strip leading whitespace */
        p = brand;
        while (*p == ' ') p++;

        if (*p)
        {
            MultiByteToWideChar(CP_ACP, 0, p, -1, out_str, (int)max_chars);
            return TRUE;
        }
    }
#endif
    return FALSE;
}

static void draw_product_picture(HWND hwnd, const DRAWITEMSTRUCT *item)
{
    HBITMAP bitmap = (HBITMAP)GetWindowLongPtrW(hwnd, DWLP_USER);
    RECT rect = item->rcItem;
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC src;
    HGDIOBJ old;
    BITMAP bm;

    if (FAILED(DrawThemeParentBackground(item->hwndItem, item->hDC, &rect)))
    {
        HBRUSH brush = (HBRUSH)SendMessageW(hwnd, WM_CTLCOLORSTATIC, (WPARAM)item->hDC, (LPARAM)item->hwndItem);
        FillRect(item->hDC, &rect, brush ? brush : GetSysColorBrush(COLOR_BTNFACE));
    }
    if (!bitmap || !GetObjectW(bitmap, sizeof(bm), &bm) || !(src = CreateCompatibleDC(item->hDC))) return;
    if ((old = SelectObject(src, bitmap)))
    {
        int x = (rect.left + rect.right - bm.bmWidth) / 2;
        int y = (rect.top + rect.bottom - bm.bmHeight) / 2;

        /* Older replacement bitmaps without an alpha channel are opaque. */
        if (bm.bmBitsPixel != 32) blend.AlphaFormat = 0;
        GdiAlphaBlend(item->hDC, x, y, bm.bmWidth, bm.bmHeight, src, 0, 0, bm.bmWidth, bm.bmHeight, blend);
        SelectObject(src, old);
    }
    DeleteDC(src);
}

/* The lines under "System", as many as there is room for: the product, its version, its service pack as a line of its own as
 * on Windows XP, this WineExplorer, and the Wine it runs on, which gives way to a service pack.  What there is not takes no line. */
static void set_system_lines(HWND hwnd, const WCHAR *product)
{
    static const int ids[] = { IDC_GEN_OS_LABEL, IDC_GEN_SYSTEM2_LABEL, IDC_GEN_SYSTEM3_LABEL, IDC_GEN_SYSTEM4_LABEL };
    const char *(CDECL *pwine_get_version)(void) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version");
    RTL_OSVERSIONINFOEXW info = { sizeof(info) };
    WEX_RELEASE release;
    WCHAR line[160];
    int count = 0;

    if (product[0]) SetDlgItemTextW(hwnd, ids[count++], product);
    if (!RtlGetVersion(&info))
    {
        swprintf(line, ARRAY_SIZE(line), L"Version %lu.%lu (Build %lu)", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber);
        SetDlgItemTextW(hwnd, ids[count++], line);
        if (info.szCSDVersion[0]) SetDlgItemTextW(hwnd, ids[count++], info.szCSDVersion);
    }
    if (!WexReleaseGet(&release))
    {
        swprintf(line, ARRAY_SIZE(line), L"%hs", release.text);
        SetDlgItemTextW(hwnd, ids[count++], line);
    }
    if (pwine_get_version && count < ARRAY_SIZE(ids))
    {
        swprintf(line, ARRAY_SIZE(line), L"Wine %hs", pwine_get_version());
        SetDlgItemTextW(hwnd, ids[count], line);
    }
}

INT_PTR CALLBACK general_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        HKEY hKey;
        WCHAR buf[256], product[128] = L"";
        DWORD size, mhz = 0;
        MEMORYSTATUSEX mem;
        SYSTEM_INFO si;
        BOOL got_reg_owner = FALSE;
        BOOL got_cpu = FALSE;

        /* Keep the product picture's premultiplied alpha; SS_BITMAP v6 would multiply it again. */
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)LoadImageW(g_hInstance, MAKEINTRESOURCEW(IDB_WINLOGO),
                                                             IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));

        /* 1. OS Version and Registered Info from Registry Hive */
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                          0, KEY_READ | KEY_WOW64_64KEY, &hKey) == ERROR_SUCCESS)
        {
            size = sizeof(product);
            if (RegGetValueW(hKey, NULL, L"ProductName", RRF_RT_REG_SZ, NULL, product, &size)) product[0] = 0;

            size = sizeof(buf);
            if (RegQueryValueExW(hKey, L"RegisteredOwner", NULL, NULL, (BYTE*)buf, &size) == ERROR_SUCCESS && size > 2)
            {
                SetDlgItemTextW(hwnd, IDC_GEN_REG_USER, buf);
                got_reg_owner = TRUE;
            }

            size = sizeof(buf);
            if (RegQueryValueExW(hKey, L"RegisteredOrganization", NULL, NULL, (BYTE*)buf, &size) == ERROR_SUCCESS && size > 2)
                SetDlgItemTextW(hwnd, IDC_GEN_REG_ORG, buf);

            size = sizeof(buf);
            if (RegQueryValueExW(hKey, L"ProductId", NULL, NULL, (BYTE*)buf, &size) == ERROR_SUCCESS && size > 2)
                SetDlgItemTextW(hwnd, IDC_GEN_REG_PID, buf);

            RegCloseKey(hKey);
        }
        set_system_lines(hwnd, product);

        /* without a registered owner: the user */
        if (!got_reg_owner)
        {
            size = ARRAY_SIZE(buf);
            if (GetUserNameW(buf, &size) && size > 1)
                SetDlgItemTextW(hwnd, IDC_GEN_REG_USER, buf);
        }

        /* organization and product id are shown blank unless the registry has them */

        /* 2. Hardware CPU Detection (CPUID & Registry & Host) */
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                          0, KEY_READ, &hKey) == ERROR_SUCCESS)
        {
            size = sizeof(buf);
            if (RegQueryValueExW(hKey, L"ProcessorNameString", NULL, NULL, (BYTE*)buf, &size) == ERROR_SUCCESS && size > 2)
            {
                SetDlgItemTextW(hwnd, IDC_GEN_CPU_LABEL, buf);
                got_cpu = TRUE;
            }

            size = sizeof(mhz);
            RegQueryValueExW(hKey, L"~MHz", NULL, NULL, (BYTE*)&mhz, &size);

            RegCloseKey(hKey);
        }

        /* If registry ProcessorNameString was empty, query physical CPU directly via CPUID instruction */
        if (!got_cpu)
        {
            if (query_hardware_cpuid_brand(buf, ARRAY_SIZE(buf)))
            {
                SetDlgItemTextW(hwnd, IDC_GEN_CPU_LABEL, buf);
                got_cpu = TRUE;
            }
        }

        /* If still not resolved, query host environment or system architecture */
        if (!got_cpu)
        {
            GetSystemInfo(&si);
            if (GetEnvironmentVariableW(L"PROCESSOR_IDENTIFIER", buf, ARRAY_SIZE(buf)) > 0)
            {
                SetDlgItemTextW(hwnd, IDC_GEN_CPU_LABEL, buf);
            }
            else
            {
                swprintf(buf, 256, L"x86-64 Family (%u Processors)", si.dwNumberOfProcessors);
                SetDlgItemTextW(hwnd, IDC_GEN_CPU_LABEL, buf);
            }
        }

        /* the speed, on a line of its own below the name as on Windows XP */
        if (mhz >= 1000) swprintf(buf, ARRAY_SIZE(buf), L"%.2f GHz", mhz / 1000.0);
        else if (mhz) swprintf(buf, ARRAY_SIZE(buf), L"%lu MHz", mhz);
        else buf[0] = 0;
        SetDlgItemTextW(hwnd, IDC_GEN_SPEED_LABEL, buf);

        /* 3. Host Physical Memory (RAM) via GlobalMemoryStatusEx */
        memset(&mem, 0, sizeof(mem));
        mem.dwLength = sizeof(mem);
        if (GlobalMemoryStatusEx(&mem))
        {
            double gb = (double)mem.ullTotalPhys / (1024.0 * 1024.0 * 1024.0);
            if (gb >= 1.0)
                swprintf(buf, 256, L"%.2f GB of RAM", gb);
            else
                swprintf(buf, 256, L"%lu MB of RAM", (DWORD)(mem.ullTotalPhys / (1024 * 1024)));
            SetDlgItemTextW(hwnd, IDC_GEN_RAM_LABEL, buf);
        }

        return TRUE;
    }
    case WM_DRAWITEM:
        if (wparam == IDC_GEN_LOGO_STATIC)
        {
            draw_product_picture(hwnd, (const DRAWITEMSTRUCT *)lparam);
            return TRUE;
        }
        break;

    case WM_DESTROY:
    {
        HBITMAP bitmap = (HBITMAP)SetWindowLongPtrW(hwnd, DWLP_USER, 0);
        if (bitmap) DeleteObject(bitmap);
        break;
    }
    }
    return FALSE;
}
