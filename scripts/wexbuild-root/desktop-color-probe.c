/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * desktop-color-probe.c: chooses a background colour on the Desktop page of Display Properties, as a user does: Color..., the three
 * numbers, OK, OK. desktop-color-probe.exe R G B; without arguments it writes the background colour that programs get.
 * x86_64-w64-mingw32-gcc -O2 -o desktop-color-probe.exe desktop-color-probe.c -luser32
 */
#include <windows.h>
#include <stdio.h>

#define IDC_BG_COLOR 2204       /* src/dlls/desk.cpl/resource.h */
#define EDIT_RED     706        /* the colour dialog of comdlg32, dlgs.h: COLOR_RED and the two after it */

static HWND found;
static int wanted;

static BOOL CALLBACK look_child(HWND hwnd, LPARAM lparam)
{
    if (GetDlgCtrlID(hwnd) != wanted) return TRUE;
    found = hwnd;
    return FALSE;
}

static BOOL CALLBACK look(HWND hwnd, LPARAM lparam)
{
    if (IsWindowVisible(hwnd)) EnumChildWindows(hwnd, look_child, 0);
    return !found;
}

/* the control with this id in any visible window of the screen, waited for */
static HWND wait_control(int id)
{
    int i;

    for (i = 0, wanted = id, found = NULL; i < 100 && !found; i++)
    {
        EnumWindows(look, 0);
        if (!found) Sleep(200);
    }
    if (!found) printf("no control %d\n", id);
    return found;
}

int main(int argc, char **argv)
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char cmd[] = "rundll32.exe shell32.dll,Control_RunDLL desk.cpl desk,@Desktop";
    HWND button, red, dialog;
    int i;

    if (argc < 4)
    {
        COLORREF color = GetSysColor(COLOR_BACKGROUND);
        printf("%u %u %u\n", GetRValue(color), GetGValue(color), GetBValue(color));
        return 0;
    }
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 1;
    if (!(button = wait_control(IDC_BG_COLOR))) return TerminateProcess(pi.hProcess, 1);
    PostMessageA(GetParent(button), WM_COMMAND, IDC_BG_COLOR, (LPARAM)button);
    if (!(red = wait_control(EDIT_RED))) return TerminateProcess(pi.hProcess, 1);
    dialog = GetParent(red);
    for (i = 0; i < 3; i++) SendDlgItemMessageA(dialog, EDIT_RED + i, WM_SETTEXT, 0, (LPARAM)argv[1 + i]);
    Sleep(300);
    SendMessageA(dialog, WM_COMMAND, IDOK, (LPARAM)GetDlgItem(dialog, IDOK));
    Sleep(500);
    PostMessageA(GetAncestor(button, GA_ROOT), WM_COMMAND, IDOK, 0);
    if (!WaitForSingleObject(pi.hProcess, 20000)) return 0;
    printf("Display Properties did not close\n");
    return TerminateProcess(pi.hProcess, 1);
}
