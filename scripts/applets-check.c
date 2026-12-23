/*
 * Console test driver for P2 Control Panel applets (desk.cpl, main.cpl, mmsys.cpl, sysdm.cpl).
 * Opens each page through rundll32 shell32.dll,Control_RunDLL, drives controls from another
 * process, verifies registry and SystemParametersInfo state, reopens to verify read-back,
 * and confirms disabled controls carry WS_DISABLED.
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ID_PSH_APPLY 0x3021

/* Control IDs matching the applet resource headers */
#define IDC_THEME_LIST       2100
#define IDC_THEME_SAVEAS     2101
#define IDC_THEME_DELETE     2102

#define IDC_BG_CUSTDESK      2205
#define IDC_CUST_MYDOCS      2210
#define IDC_CUST_MYCOMP      2211
#define IDC_CUST_MYNET       2212
#define IDC_CUST_IE          2213
#define IDC_CUST_CHANGEICON  2214
#define IDC_CUST_DEFAULTICON 2215
#define IDC_CUST_ICONLIST    2216

#define IDC_APP_EFFECTS      2304
#define IDC_APP_ADVANCED     2305
#define IDC_ADV_PREVIEW      2310
#define IDC_ADV_ELEMENT      2311
#define IDC_ADV_SIZE         2312
#define IDC_ADV_FONT         2315
#define IDC_EFF_TRANSITION       2350
#define IDC_EFF_TRANSITION_COMBO 2351
#define IDC_EFF_FONTSMOOTH       2352
#define IDC_EFF_FONTSMOOTH_COMBO 2353
#define IDC_EFF_LARGEICONS       2354
#define IDC_EFF_MENUSHADOWS      2355
#define IDC_EFF_DRAGFULL         2356
#define IDC_EFF_HIDECUES         2357

#define IDC_SET_BPP_COMBO    2404
#define IDC_SET_ADVANCED     2405

#define ID_SCHEMECOMBO       113
#define ID_SAVESCHEME        111
#define ID_REMOVESCHEME      112
#define ID_SCHEMEFILENAME    300
#define MOUSE_VANISH         114
#define MOUSE_SONAR          115

#define IDC_VOL_SYSTRAY      1004
#define IDC_VOL_SPKR_SETUP   1005
#define IDC_SND_SCHEME       1101
#define IDC_SND_SAVEAS       1102
#define IDC_SND_DELETE       1103
#define IDC_SND_EVENTS       1104
#define IDC_SND_SCHEMENAME   1109
#define IDC_AUD_PLAYBACK     1201
#define IDC_AUD_RECORD       1203
#define IDC_AUD_MIDI         1205

#define IDC_HW_PROFILES_BTN  2202
#define IDC_ADV_PERF_BTN     2301
#define IDC_ADV_PROFILE_BTN  2302
#define IDC_PERF_RADIO_AUTO     2401
#define IDC_PERF_RADIO_BESTAPP  2402
#define IDC_PERF_RADIO_BESTPERF 2403
#define IDC_PERF_RADIO_CUSTOM   2404
#define IDC_PERF_TREE           2405

static int g_failures = 0;

static void report(BOOL ok, const char *msg)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", msg);
    fflush(stdout);
    if (!ok) g_failures++;
}

static HANDLE launch_cpl(const WCHAR *args)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    WCHAR cmd[512];

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    swprintf(cmd, 512, L"rundll32.exe shell32.dll,Control_RunDLL %s", args);
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return NULL;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

static HWND wait_window(const WCHAR *title, DWORD timeout_ms)
{
    DWORD start = GetTickCount();
    HWND hwnd;

    while (GetTickCount() - start < timeout_ms)
    {
        hwnd = FindWindowW(NULL, title);
        if (hwnd && IsWindowVisible(hwnd)) return hwnd;
        Sleep(100);
    }
    return NULL;
}

static void close_sheet(HWND sheet, HANDLE proc)
{
    if (sheet && IsWindow(sheet))
        PostMessageW(sheet, WM_CLOSE, 0, 0);
    if (proc)
    {
        if (WaitForSingleObject(proc, 5000) != WAIT_OBJECT_0)
            TerminateProcess(proc, 1);
        CloseHandle(proc);
    }
}

static HWND get_current_page(HWND sheet)
{
    HWND page = (HWND)SendMessageW(sheet, PSM_GETCURRENTPAGEHWND, 0, 0);
    if (!page)
    {
        Sleep(200);
        page = (HWND)SendMessageW(sheet, PSM_GETCURRENTPAGEHWND, 0, 0);
    }
    return page;
}

static void select_page(HWND sheet, int index)
{
    SendMessageW(sheet, PSM_SETCURSEL, (WPARAM)index, 0);
    Sleep(350);
}

static void click_btn_post(HWND dlg, int id)
{
    HWND ctrl = GetDlgItem(dlg, id);
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), (LPARAM)ctrl);
}

static void click_btn_send(HWND dlg, int id)
{
    HWND ctrl = GetDlgItem(dlg, id);
    SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), (LPARAM)ctrl);
}

static void apply_sheet(HWND sheet)
{
    SendMessageW(sheet, PSM_APPLY, 0, 0);
    Sleep(300);
}

static BOOL check_ctrl_disabled(HWND dlg, int id, const char *label)
{
    HWND ctrl = GetDlgItem(dlg, id);
    BOOL ok = ctrl && !IsWindowEnabled(ctrl);
    report(ok, label);
    return ok;
}

static BOOL reg_read_dword(HKEY root, const WCHAR *subkey, const WCHAR *name, DWORD *out)
{
    DWORD size = sizeof(*out);
    return RegGetValueW(root, subkey, name, RRF_RT_REG_DWORD, NULL, out, &size) == ERROR_SUCCESS;
}

static BOOL reg_read_sz(HKEY root, const WCHAR *subkey, const WCHAR *name, WCHAR *out, DWORD chars)
{
    DWORD size = chars * sizeof(WCHAR);
    out[0] = 0;
    return RegGetValueW(root, subkey, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                        NULL, out, &size) == ERROR_SUCCESS;
}

static void test_desk_themes(void)
{
    WCHAR appdata[MAX_PATH], dir[MAX_PATH], path[MAX_PATH];
    HANDLE proc, f;
    HWND sheet, page, dlg;
    DWORD written = 0;
    int i, count, found = -1;
    WCHAR text[128];

    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, SHGFP_TYPE_CURRENT, appdata)))
    {
        report(FALSE, "desk.cpl themes: SHGetFolderPathW APPDATA");
        return;
    }
    swprintf(dir, MAX_PATH, L"%s\\Microsoft\\Windows\\Themes", appdata);
    SHCreateDirectoryExW(NULL, dir, NULL);
    swprintf(path, MAX_PATH, L"%s\\AppletsCheckUser.theme", dir);
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE)
    {
        static const char content[] = "[Theme]\r\nDisplayName=AppletsCheckUser\r\n";
        WriteFile(f, content, (DWORD)strlen(content), &written, NULL);
        CloseHandle(f);
    }

    proc = launch_cpl(L"desk.cpl desk,@Themes");
    sheet = wait_window(L"Display Properties", 10000);
    if (!sheet) { report(FALSE, "desk.cpl themes: open sheet"); close_sheet(NULL, proc); return; }
    page = get_current_page(sheet);
    Sleep(400);

    report(IsWindowEnabled(GetDlgItem(page, IDC_THEME_SAVEAS)), "desk.cpl themes: Save As enabled");

    count = (int)SendDlgItemMessageW(page, IDC_THEME_LIST, CB_GETCOUNT, 0, 0);
    for (i = 0; i < count; i++)
    {
        SendDlgItemMessageW(page, IDC_THEME_LIST, CB_GETLBTEXT, i, (LPARAM)text);
        if (!wcsicmp(text, L"AppletsCheckUser")) found = i;
    }
    report(found >= 0, "desk.cpl themes: user theme listed");

    if (found >= 0)
    {
        SendDlgItemMessageW(page, IDC_THEME_LIST, CB_SETCURSEL, found, 0);
        SendMessageW(page, WM_COMMAND, MAKEWPARAM(IDC_THEME_LIST, CBN_SELCHANGE),
                     (LPARAM)GetDlgItem(page, IDC_THEME_LIST));
        Sleep(200);
        report(IsWindowEnabled(GetDlgItem(page, IDC_THEME_DELETE)), "desk.cpl themes: Delete enabled for user theme");
        click_btn_send(page, IDC_THEME_DELETE);
        Sleep(300);
        report(GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES, "desk.cpl themes: Delete removed user theme file");
        check_ctrl_disabled(page, IDC_THEME_DELETE, "desk.cpl themes: Delete disabled after removing user theme");
    }

    click_btn_post(page, IDC_THEME_SAVEAS);
    dlg = wait_window(L"Save As", 5000);
    report(dlg != NULL, "desk.cpl themes: Save As opens file dialog");
    if (dlg)
    {
        PostMessageW(dlg, WM_CLOSE, 0, 0);
        Sleep(300);
    }

    close_sheet(sheet, proc);
}

static void test_desk_effects_and_advanced(void)
{
    HANDLE proc;
    HWND sheet, page, dlg;
    BOOL drag = FALSE, smooth = FALSE, shadow = FALSE, cues = TRUE, menu_anim = FALSE, menu_fade = FALSE;
    UINT smooth_type = 0;
    WCHAR icon_sz[32];

    proc = launch_cpl(L"desk.cpl desk,@Appearance");
    sheet = wait_window(L"Display Properties", 10000);
    if (!sheet) { report(FALSE, "desk.cpl appearance: open sheet"); close_sheet(NULL, proc); return; }
    page = get_current_page(sheet);
    Sleep(400);

    click_btn_post(page, IDC_APP_EFFECTS);
    dlg = wait_window(L"Effects", 5000);
    if (!dlg) { report(FALSE, "desk.cpl effects: open dialog"); close_sheet(sheet, proc); return; }

    CheckDlgButton(dlg, IDC_EFF_TRANSITION, BST_CHECKED);
    SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_EFF_TRANSITION, BN_CLICKED), (LPARAM)GetDlgItem(dlg, IDC_EFF_TRANSITION));
    SendDlgItemMessageW(dlg, IDC_EFF_TRANSITION_COMBO, CB_SETCURSEL, 1, 0); /* Scroll */
    CheckDlgButton(dlg, IDC_EFF_FONTSMOOTH, BST_CHECKED);
    SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_EFF_FONTSMOOTH, BN_CLICKED), (LPARAM)GetDlgItem(dlg, IDC_EFF_FONTSMOOTH));
    SendDlgItemMessageW(dlg, IDC_EFF_FONTSMOOTH_COMBO, CB_SETCURSEL, 1, 0); /* ClearType */
    CheckDlgButton(dlg, IDC_EFF_LARGEICONS, BST_CHECKED);
    CheckDlgButton(dlg, IDC_EFF_MENUSHADOWS, BST_CHECKED);
    CheckDlgButton(dlg, IDC_EFF_DRAGFULL, BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_EFF_HIDECUES, BST_CHECKED);
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), (LPARAM)GetDlgItem(dlg, IDOK));
    Sleep(500);

    SystemParametersInfoW(SPI_GETMENUANIMATION, 0, &menu_anim, 0);
    SystemParametersInfoW(SPI_GETMENUFADE, 0, &menu_fade, 0);
    SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &smooth, 0);
    SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0, &smooth_type, 0);
    SystemParametersInfoW(SPI_GETDROPSHADOW, 0, &shadow, 0);
    SystemParametersInfoW(SPI_GETDRAGFULLWINDOWS, 0, &drag, 0);
    SystemParametersInfoW(SPI_GETKEYBOARDCUES, 0, &cues, 0);
    reg_read_sz(HKEY_CURRENT_USER, L"Control Panel\\Desktop\\WindowMetrics", L"Shell Icon Size", icon_sz, 32);

    report(menu_anim && !menu_fade, "desk.cpl effects: Scroll transition applied");
    report(smooth && smooth_type == FE_FONTSMOOTHINGCLEARTYPE, "desk.cpl effects: ClearType font smoothing applied");
    report(wcscmp(icon_sz, L"48") == 0, "desk.cpl effects: large icons Shell Icon Size=48");
    report(shadow, "desk.cpl effects: menu shadows enabled");
    report(!drag, "desk.cpl effects: drag full windows disabled");
    report(!cues, "desk.cpl effects: hide underlined letters applied");

    /* Reopen and verify read-back */
    click_btn_post(page, IDC_APP_EFFECTS);
    dlg = wait_window(L"Effects", 5000);
    if (dlg)
    {
        report(IsDlgButtonChecked(dlg, IDC_EFF_TRANSITION) == BST_CHECKED &&
               SendDlgItemMessageW(dlg, IDC_EFF_TRANSITION_COMBO, CB_GETCURSEL, 0, 0) == 1,
               "desk.cpl effects: transition read-back");
        report(IsDlgButtonChecked(dlg, IDC_EFF_FONTSMOOTH) == BST_CHECKED &&
               SendDlgItemMessageW(dlg, IDC_EFF_FONTSMOOTH_COMBO, CB_GETCURSEL, 0, 0) == 1,
               "desk.cpl effects: ClearType read-back");
        report(IsDlgButtonChecked(dlg, IDC_EFF_LARGEICONS) == BST_CHECKED, "desk.cpl effects: large icons read-back");
        report(IsDlgButtonChecked(dlg, IDC_EFF_MENUSHADOWS) == BST_CHECKED, "desk.cpl effects: shadows read-back");
        report(IsDlgButtonChecked(dlg, IDC_EFF_DRAGFULL) == BST_UNCHECKED, "desk.cpl effects: drag full read-back");
        report(IsDlgButtonChecked(dlg, IDC_EFF_HIDECUES) == BST_CHECKED, "desk.cpl effects: hide cues read-back");
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
        Sleep(300);
    }
    else
        report(FALSE, "desk.cpl effects: reopen dialog");

    /* Advanced Appearance */
    click_btn_post(page, IDC_APP_ADVANCED);
    dlg = wait_window(L"Advanced Appearance", 5000);
    if (dlg)
    {
        report(SendDlgItemMessageW(dlg, IDC_ADV_ELEMENT, CB_GETCOUNT, 0, 0) >= 15,
               "desk.cpl advanced appearance: item list populated");
        report(SendDlgItemMessageW(dlg, IDC_ADV_FONT, CB_GETCOUNT, 0, 0) > 0,
               "desk.cpl advanced appearance: font list populated");
        report(GetDlgItem(dlg, IDC_ADV_PREVIEW) != NULL,
               "desk.cpl advanced appearance: preview control present");
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
        Sleep(300);
    }
    else
        report(FALSE, "desk.cpl advanced appearance: open dialog");

    close_sheet(sheet, proc);
}

static void test_desk_desktop_items_and_settings(void)
{
    static const WCHAR *hide_new = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\NewStartPanel";
    static const WCHAR *hide_classic = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\ClassicStartMenu";
    HANDLE proc;
    HWND sheet, page, dlg;
    DWORD v_new = 0, v_cls = 0;

    proc = launch_cpl(L"desk.cpl desk,@Desktop");
    sheet = wait_window(L"Display Properties", 10000);
    if (!sheet) { report(FALSE, "desk.cpl desktop: open sheet"); close_sheet(NULL, proc); return; }
    page = get_current_page(sheet);
    Sleep(400);

    click_btn_post(page, IDC_BG_CUSTDESK);
    dlg = wait_window(L"Desktop Items", 5000);
    if (!dlg) { report(FALSE, "desk.cpl desktop items: open dialog"); close_sheet(sheet, proc); return; }

    report(GetDlgItem(dlg, IDC_CUST_IE) != NULL, "desk.cpl desktop items: IE checkbox present");
    report((int)SendDlgItemMessageW(dlg, IDC_CUST_ICONLIST, LVM_GETITEMCOUNT, 0, 0) == 5,
           "desk.cpl desktop items: icon list has 5 entries");
    CheckDlgButton(dlg, IDC_CUST_MYDOCS, BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_CUST_IE, BST_UNCHECKED);
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
    Sleep(400);

    reg_read_dword(HKEY_CURRENT_USER, hide_new, L"{450D8FBA-AD25-11D0-98A8-0800361B1103}", &v_new);
    reg_read_dword(HKEY_CURRENT_USER, hide_classic, L"{450D8FBA-AD25-11D0-98A8-0800361B1103}", &v_cls);
    report(v_new == 1 && v_cls == 1, "desk.cpl desktop items: My Documents hidden in both keys");

    v_new = v_cls = 0;
    reg_read_dword(HKEY_CURRENT_USER, hide_new, L"{871C5380-42A0-1069-A2EA-08002B30309D}", &v_new);
    reg_read_dword(HKEY_CURRENT_USER, hide_classic, L"{871C5380-42A0-1069-A2EA-08002B30309D}", &v_cls);
    report(v_new == 1 && v_cls == 1, "desk.cpl desktop items: IE hidden in both keys");

    click_btn_post(page, IDC_BG_CUSTDESK);
    dlg = wait_window(L"Desktop Items", 5000);
    if (dlg)
    {
        report(IsDlgButtonChecked(dlg, IDC_CUST_MYDOCS) == BST_UNCHECKED &&
               IsDlgButtonChecked(dlg, IDC_CUST_IE) == BST_UNCHECKED,
               "desk.cpl desktop items: read-back matches saved state");
        CheckDlgButton(dlg, IDC_CUST_MYDOCS, BST_CHECKED);
        CheckDlgButton(dlg, IDC_CUST_IE, BST_CHECKED);
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
        Sleep(300);
    }

    select_page(sheet, 3);
    page = get_current_page(sheet);
    check_ctrl_disabled(page, IDC_SET_ADVANCED, "desk.cpl settings: Advanced button disabled");
    check_ctrl_disabled(page, IDC_SET_BPP_COMBO, "desk.cpl settings: Color quality combo disabled");
    close_sheet(sheet, proc);
}

static void test_main_cpl(void)
{
    HANDLE proc;
    HWND sheet, page, dlg;
    WCHAR val[2048];
    int i, commas = 0;

    proc = launch_cpl(L"main.cpl");
    sheet = wait_window(L"Mouse Properties", 10000);
    if (!sheet) { report(FALSE, "main.cpl: open sheet"); close_sheet(NULL, proc); return; }

    select_page(sheet, 1); /* Pointers */
    page = get_current_page(sheet);
    click_btn_post(page, ID_SAVESCHEME);
    dlg = wait_window(L"Save Scheme", 5000);
    if (!dlg) { report(FALSE, "main.cpl pointers: open Save Scheme dialog"); close_sheet(sheet, proc); return; }

    SetDlgItemTextW(dlg, ID_SCHEMEFILENAME, L"AppletsTestScheme");
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
    Sleep(400);

    reg_read_sz(HKEY_CURRENT_USER, L"Control Panel\\Cursors\\Schemes", L"AppletsTestScheme", val, 2048);
    for (i = 0; val[i]; i++) if (val[i] == L',') commas++;
    report(commas == 16, "main.cpl pointers: saved scheme has 17 comma-separated entries");

    apply_sheet(sheet);
    reg_read_sz(HKEY_CURRENT_USER, L"Control Panel\\Cursors", NULL, val, 2048);
    report(wcscmp(val, L"AppletsTestScheme") == 0, "main.cpl pointers: Apply wrote active scheme name");
    close_sheet(sheet, proc);

    /* Reopen and delete */
    proc = launch_cpl(L"main.cpl");
    sheet = wait_window(L"Mouse Properties", 10000);
    if (!sheet) { report(FALSE, "main.cpl: reopen sheet"); close_sheet(NULL, proc); return; }
    select_page(sheet, 1);
    page = get_current_page(sheet);
    SendDlgItemMessageW(page, ID_SCHEMECOMBO, CB_GETLBTEXT,
                        SendDlgItemMessageW(page, ID_SCHEMECOMBO, CB_GETCURSEL, 0, 0), (LPARAM)val);
    report(wcscmp(val, L"AppletsTestScheme") == 0, "main.cpl pointers: read-back selects saved scheme");
    report(IsWindowEnabled(GetDlgItem(page, ID_REMOVESCHEME)), "main.cpl pointers: Delete enabled for user scheme");
    click_btn_send(page, ID_REMOVESCHEME);
    Sleep(300);
    report(!reg_read_sz(HKEY_CURRENT_USER, L"Control Panel\\Cursors\\Schemes", L"AppletsTestScheme", val, 2048),
           "main.cpl pointers: Delete removed user scheme");

    select_page(sheet, 2); /* Pointer Options */
    page = get_current_page(sheet);
    check_ctrl_disabled(page, MOUSE_VANISH, "main.cpl motion: Hide pointer while typing disabled");
    check_ctrl_disabled(page, MOUSE_SONAR, "main.cpl motion: Show location with CTRL disabled");
    close_sheet(sheet, proc);
}

static BOOL CALLBACK check_audio_buttons(HWND hwnd, LPARAM lp)
{
    WCHAR text[64];
    int *found = (int *)lp;

    GetWindowTextW(hwnd, text, 64);
    if (!wcscmp(text, L"A&dvanced...") || !wcscmp(text, L"Ad&vanced...") ||
        !wcscmp(text, L"Volu&me...") || !wcscmp(text, L"Abou&t..."))
    {
        if (!IsWindowEnabled(hwnd)) (*found)++;
    }
    return TRUE;
}

static void test_mmsys_cpl(void)
{
    HANDLE proc;
    HWND sheet, page, dlg;
    DWORD services = 99;
    WCHAR val[256];
    int disabled_audio_btns = 0;

    proc = launch_cpl(L"mmsys.cpl");
    sheet = wait_window(L"Sounds and Audio Devices Properties", 10000);
    if (!sheet) { report(FALSE, "mmsys.cpl: open sheet"); close_sheet(NULL, proc); return; }

    /* Volume page */
    page = get_current_page(sheet);
    check_ctrl_disabled(page, IDC_VOL_SPKR_SETUP, "mmsys.cpl volume: Speaker setup disabled");
    CheckDlgButton(page, IDC_VOL_SYSTRAY, BST_UNCHECKED);
    click_btn_send(page, IDC_VOL_SYSTRAY);
    Sleep(200);
    reg_read_dword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Applets\\SysTray", L"Services", &services);
    report((services & 1) == 0, "mmsys.cpl volume: tray icon bit cleared");
    CheckDlgButton(page, IDC_VOL_SYSTRAY, BST_CHECKED);
    click_btn_send(page, IDC_VOL_SYSTRAY);
    Sleep(200);
    reg_read_dword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Applets\\SysTray", L"Services", &services);
    report((services & 1) == 1, "mmsys.cpl volume: tray icon bit set");

    /* Sounds page */
    select_page(sheet, 1);
    page = get_current_page(sheet);
    report((int)SendDlgItemMessageW(page, IDC_SND_EVENTS, LVM_GETITEMCOUNT, 0, 0) > 0, "mmsys.cpl sounds: event list populated");
    SendDlgItemMessageW(page, IDC_SND_SCHEME, CB_SETCURSEL, 1, 0); /* No Sounds */
    SendMessageW(page, WM_COMMAND, MAKEWPARAM(IDC_SND_SCHEME, CBN_SELCHANGE), (LPARAM)GetDlgItem(page, IDC_SND_SCHEME));
    apply_sheet(sheet);
    reg_read_sz(HKEY_CURRENT_USER, L"AppEvents\\Schemes", NULL, val, 256);
    report(!wcsicmp(val, L".None"), "mmsys.cpl sounds: No Sounds applied");

    click_btn_post(page, IDC_SND_SAVEAS);
    dlg = wait_window(L"Save Scheme As", 5000);
    if (dlg)
    {
        SetDlgItemTextW(dlg, IDC_SND_SCHEMENAME, L"AppletsSoundScheme");
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
        Sleep(300);
        apply_sheet(sheet);
        reg_read_sz(HKEY_CURRENT_USER, L"AppEvents\\Schemes\\Names\\AppletsSoundScheme", NULL, val, 256);
        report(!wcsicmp(val, L"AppletsSoundScheme"), "mmsys.cpl sounds: Save As wrote scheme name");
    }
    else
        report(FALSE, "mmsys.cpl sounds: open Save Scheme As dialog");

    /* Audio page */
    select_page(sheet, 2);
    page = get_current_page(sheet);
    check_ctrl_disabled(page, IDC_AUD_PLAYBACK, "mmsys.cpl audio: Playback combo disabled");
    check_ctrl_disabled(page, IDC_AUD_RECORD, "mmsys.cpl audio: Recording combo disabled");
    check_ctrl_disabled(page, IDC_AUD_MIDI, "mmsys.cpl audio: MIDI combo disabled");
    EnumChildWindows(page, check_audio_buttons, (LPARAM)&disabled_audio_btns);
    report(disabled_audio_btns == 4, "mmsys.cpl audio: 4 unimplemented buttons disabled");
    close_sheet(sheet, proc);

    /* Reopen Sounds page to verify read-back and delete */
    proc = launch_cpl(L"mmsys.cpl");
    sheet = wait_window(L"Sounds and Audio Devices Properties", 10000);
    if (sheet)
    {
        select_page(sheet, 1);
        page = get_current_page(sheet);
        SendDlgItemMessageW(page, IDC_SND_SCHEME, CB_GETLBTEXT,
                            SendDlgItemMessageW(page, IDC_SND_SCHEME, CB_GETCURSEL, 0, 0), (LPARAM)val);
        report(!wcsicmp(val, L"AppletsSoundScheme"), "mmsys.cpl sounds: read-back selects saved scheme");
        report(IsWindowEnabled(GetDlgItem(page, IDC_SND_DELETE)), "mmsys.cpl sounds: Delete enabled for user scheme");
        click_btn_send(page, IDC_SND_DELETE);
        apply_sheet(sheet);
        report(!reg_read_sz(HKEY_CURRENT_USER, L"AppEvents\\Schemes\\Names\\AppletsSoundScheme", NULL, val, 256),
               "mmsys.cpl sounds: Delete removed user scheme");
        close_sheet(sheet, proc);
    }
}

static void test_sysdm_cpl(void)
{
    HANDLE proc;
    HWND sheet, page, dlg;
    DWORD fx = 99;
    BOOL drag = TRUE, smooth = TRUE;
    LVITEMW lvi;

    proc = launch_cpl(L"sysdm.cpl");
    sheet = wait_window(L"System Properties", 10000);
    if (!sheet) { report(FALSE, "sysdm.cpl: open sheet"); close_sheet(NULL, proc); return; }

    select_page(sheet, 2); /* Hardware */
    page = get_current_page(sheet);
    check_ctrl_disabled(page, IDC_HW_PROFILES_BTN, "sysdm.cpl hardware: Hardware Profiles disabled");

    select_page(sheet, 3); /* Advanced */
    page = get_current_page(sheet);
    check_ctrl_disabled(page, IDC_ADV_PROFILE_BTN, "sysdm.cpl advanced: User Profiles Settings disabled");

    /* Best performance */
    click_btn_post(page, IDC_ADV_PERF_BTN);
    dlg = wait_window(L"Performance Options", 5000);
    if (!dlg) { report(FALSE, "sysdm.cpl perf: open dialog"); close_sheet(sheet, proc); return; }

    CheckRadioButton(dlg, IDC_PERF_RADIO_AUTO, IDC_PERF_RADIO_CUSTOM, IDC_PERF_RADIO_BESTPERF);
    click_btn_send(dlg, IDC_PERF_RADIO_BESTPERF);
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
    Sleep(400);

    reg_read_dword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects",
                   L"VisualFXSetting", &fx);
    SystemParametersInfoW(SPI_GETDRAGFULLWINDOWS, 0, &drag, 0);
    SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &smooth, 0);
    report(fx == 2 && !drag && !smooth, "sysdm.cpl perf: Best performance applied");

    /* Reopen & switch to Custom */
    click_btn_post(page, IDC_ADV_PERF_BTN);
    dlg = wait_window(L"Performance Options", 5000);
    if (dlg)
    {
        HWND tree = GetDlgItem(dlg, IDC_PERF_TREE);
        DWORD pid = 0;
        HANDLE hproc;
        LPVOID remote;

        report(IsDlgButtonChecked(dlg, IDC_PERF_RADIO_BESTPERF) == BST_CHECKED,
               "sysdm.cpl perf: Best performance read-back");
        memset(&lvi, 0, sizeof(lvi));
        lvi.state = INDEXTOSTATEIMAGEMASK(2);
        lvi.stateMask = LVIS_STATEIMAGEMASK;
        GetWindowThreadProcessId(tree, &pid);
        hproc = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_WRITE, FALSE, pid);
        if (hproc)
        {
            remote = VirtualAllocEx(hproc, NULL, sizeof(lvi), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (remote)
            {
                if (WriteProcessMemory(hproc, remote, &lvi, sizeof(lvi), NULL))
                    SendMessageW(tree, LVM_SETITEMSTATE, 0, (LPARAM)remote);
                VirtualFreeEx(hproc, remote, 0, MEM_RELEASE);
            }
            CloseHandle(hproc);
        }
        Sleep(200);
        report(IsDlgButtonChecked(dlg, IDC_PERF_RADIO_CUSTOM) == BST_CHECKED,
               "sysdm.cpl perf: toggling item selects Custom");
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
        Sleep(300);
        reg_read_dword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects",
                       L"VisualFXSetting", &fx);
        report(fx == 3, "sysdm.cpl perf: VisualFXSetting=3 saved for Custom");
    }
    else
        report(FALSE, "sysdm.cpl perf: reopen dialog");

    close_sheet(sheet, proc);
}

int main(void)
{
    InitCommonControls();
    test_desk_themes();
    test_desk_effects_and_advanced();
    test_desk_desktop_items_and_settings();
    test_main_cpl();
    test_mmsys_cpl();
    test_sysdm_cpl();
    printf("%s applets-check (%d failure(s))\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
