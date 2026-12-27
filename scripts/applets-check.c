/*
 * Console test driver for P2 Control Panel applets (desk.cpl, main.cpl, mmsys.cpl, sysdm.cpl).
 * Opens each page through rundll32 shell32.dll,Control_RunDLL, drives controls from another
 * process, verifies the registry, reopens to verify read-back, and confirms disabled controls
 * carry WS_DISABLED.  SystemParametersInfo is not asked: win32u keeps the values it has read once
 * in this process, so a second question would not see what the applet set in between.
 * It changes the user's settings: only for a prefix of its own (applets-check.sh).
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
#define ADV_ITEM_SCROLLBAR   14     /* its place in the Item list */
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
    swprintf(cmd, 512, L"rundll32.exe shell32.dll,Control_RunDLL %ls", args);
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

static BOOL reg_is(const WCHAR *subkey, const WCHAR *name, const WCHAR *expect)
{
    WCHAR val[MAX_PATH];

    return reg_read_sz(HKEY_CURRENT_USER, subkey, name, val, MAX_PATH) && !wcsicmp(val, expect);
}

/* one flag of UserPreferencesMask, where Windows and Wine keep most of the effects */
static BOOL user_pref(int byte, BYTE mask)
{
    BYTE data[8] = { 0 };
    DWORD size = sizeof(data);

    RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"UserPreferencesMask", RRF_RT_REG_BINARY, NULL, data, &size);
    return (data[byte] & mask) != 0;
}

static BOOL wait_gone(HWND hwnd)
{
    int i;

    for (i = 0; i < 100 && IsWindow(hwnd); i++) Sleep(100);
    return !IsWindow(hwnd);
}

static void test_theme_save(HWND sheet, HWND page, const WCHAR *dir)
{
    WCHAR path[MAX_PATH], text[64];
    WORD bom = 0;
    DWORD got = 0;
    HANDLE f;
    HWND dlg, name;

    swprintf(path, MAX_PATH, L"%ls\\AppletsCheckSaved.theme", dir);
    click_btn_post(page, IDC_THEME_SAVEAS);
    dlg = wait_window(L"Save As", 5000);
    report(dlg != NULL, "desk.cpl themes: Save As opens file dialog");
    if (!dlg) return;
    if (!(name = GetDlgItem(dlg, 0x480))) name = GetDlgItem(dlg, 0x47c);   /* edt1 or cmb13 */
    SendMessageW(name, WM_SETTEXT, 0, (LPARAM)path);
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), (LPARAM)GetDlgItem(dlg, IDOK));
    if (!wait_gone(dlg)) { report(FALSE, "desk.cpl themes: Save As dialog closes"); return; }
    Sleep(500);

    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE)
    {
        ReadFile(f, &bom, sizeof(bom), &got, NULL);
        CloseHandle(f);
    }
    report(got == 2 && bom == 0xfeff, "desk.cpl themes: saved theme is a Unicode file");
    GetPrivateProfileStringW(L"Theme", L"DisplayName", L"", text, 64, path);
    report(!wcscmp(text, L"AppletsCheckSaved"), "desk.cpl themes: saved theme has its name");
    GetPrivateProfileStringW(L"Metrics", L"NonclientMetrics", L"", text, 12, path);
    report(!wcsncmp(text, L"84 1 0 0 ", 9), "desk.cpl themes: saved theme has the window metrics");
    GetPrivateProfileStringW(L"Control Panel\\Colors", L"ButtonFace", L"", text, 64, path);
    report(text[0] != 0, "desk.cpl themes: saved theme has the colors");

    apply_sheet(sheet);
    report(reg_is(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes", L"CurrentTheme", path),
           "desk.cpl themes: the saved theme can be applied");
    check_ctrl_disabled(page, IDC_THEME_DELETE, "desk.cpl themes: Delete disabled for the theme in use");
}

static void test_desk_themes(void)
{
    WCHAR appdata[MAX_PATH], dir[MAX_PATH], path[MAX_PATH];
    HANDLE proc, f;
    HWND sheet, page;
    DWORD written = 0;
    int i, count, found = -1;
    WCHAR text[128];

    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, SHGFP_TYPE_CURRENT, appdata)))
    {
        report(FALSE, "desk.cpl themes: SHGetFolderPathW APPDATA");
        return;
    }
    swprintf(dir, MAX_PATH, L"%ls\\Microsoft\\Windows\\Themes", appdata);
    SHCreateDirectoryExW(NULL, dir, NULL);
    swprintf(path, MAX_PATH, L"%ls\\AppletsCheckUser.theme", dir);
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

    test_theme_save(sheet, page, dir);
    close_sheet(sheet, proc);
}

static void test_desk_effects_and_advanced(void)
{
    static const WCHAR *desktop = L"Control Panel\\Desktop", *metrics = L"Control Panel\\Desktop\\WindowMetrics";
    HANDLE proc;
    HWND sheet, page, dlg;
    DWORD type = 0, want_type;
    WCHAR before[32];
    int round;

    reg_read_dword(HKEY_CURRENT_USER, desktop, L"FontSmoothingType", &type);
    want_type = type == FE_FONTSMOOTHINGCLEARTYPE ? FE_FONTSMOOTHINGSTANDARD : FE_FONTSMOOTHINGCLEARTYPE;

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
    SendDlgItemMessageW(dlg, IDC_EFF_FONTSMOOTH_COMBO, CB_SETCURSEL, want_type == FE_FONTSMOOTHINGCLEARTYPE ? 1 : 0, 0);
    /* all of these are the other way round in a new prefix */
    CheckDlgButton(dlg, IDC_EFF_LARGEICONS, BST_CHECKED);
    CheckDlgButton(dlg, IDC_EFF_MENUSHADOWS, BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_EFF_DRAGFULL, BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_EFF_HIDECUES, BST_UNCHECKED);
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), (LPARAM)GetDlgItem(dlg, IDOK));
    wait_gone(dlg);
    Sleep(200);
    report(user_pref(2, 0x04) && !reg_is(desktop, L"DragFullWindows", L"0"), "desk.cpl effects: nothing is set before Apply");
    apply_sheet(sheet);

    report(user_pref(0, 0x02) && !user_pref(1, 0x02), "desk.cpl effects: Scroll transition applied");
    type = 0;
    reg_read_dword(HKEY_CURRENT_USER, desktop, L"FontSmoothingType", &type);
    report(reg_is(desktop, L"FontSmoothing", L"2") && type == want_type, "desk.cpl effects: font smoothing method applied");
    report(reg_is(metrics, L"Shell Icon Size", L"48"), "desk.cpl effects: large icons Shell Icon Size=48");
    report(!user_pref(2, 0x04), "desk.cpl effects: menu shadows disabled");
    report(reg_is(desktop, L"DragFullWindows", L"0"), "desk.cpl effects: drag full windows disabled");
    report(user_pref(0, 0x20), "desk.cpl effects: underlined letters always shown");

    /* Reopen and verify read-back */
    click_btn_post(page, IDC_APP_EFFECTS);
    dlg = wait_window(L"Effects", 5000);
    if (dlg)
    {
        report(IsDlgButtonChecked(dlg, IDC_EFF_TRANSITION) == BST_CHECKED &&
               SendDlgItemMessageW(dlg, IDC_EFF_TRANSITION_COMBO, CB_GETCURSEL, 0, 0) == 1,
               "desk.cpl effects: transition read-back");
        report(IsDlgButtonChecked(dlg, IDC_EFF_FONTSMOOTH) == BST_CHECKED &&
               SendDlgItemMessageW(dlg, IDC_EFF_FONTSMOOTH_COMBO, CB_GETCURSEL, 0, 0) == (want_type == FE_FONTSMOOTHINGCLEARTYPE ? 1 : 0),
               "desk.cpl effects: font smoothing read-back");
        report(IsDlgButtonChecked(dlg, IDC_EFF_LARGEICONS) == BST_CHECKED, "desk.cpl effects: large icons read-back");
        report(IsDlgButtonChecked(dlg, IDC_EFF_MENUSHADOWS) == BST_UNCHECKED, "desk.cpl effects: shadows read-back");
        report(IsDlgButtonChecked(dlg, IDC_EFF_DRAGFULL) == BST_UNCHECKED, "desk.cpl effects: drag full read-back");
        report(IsDlgButtonChecked(dlg, IDC_EFF_HIDECUES) == BST_UNCHECKED, "desk.cpl effects: hide cues read-back");
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
        wait_gone(dlg);
    }
    else
        report(FALSE, "desk.cpl effects: reopen dialog");

    /* Advanced Appearance: the scroll bar's size, first with Cancel, then with OK and Apply */
    reg_read_sz(HKEY_CURRENT_USER, metrics, L"ScrollWidth", before, 32);
    for (round = 0; round < 2; round++)
    {
        click_btn_post(page, IDC_APP_ADVANCED);
        dlg = wait_window(L"Advanced Appearance", 5000);
        if (!dlg) { report(FALSE, "desk.cpl advanced appearance: open dialog"); break; }
        if (!round)
        {
            report(SendDlgItemMessageW(dlg, IDC_ADV_ELEMENT, CB_GETCOUNT, 0, 0) == 18,
                   "desk.cpl advanced appearance: item list populated");
            report(SendDlgItemMessageW(dlg, IDC_ADV_FONT, CB_GETCOUNT, 0, 0) > 0,
                   "desk.cpl advanced appearance: font list populated");
            report(GetDlgItem(dlg, IDC_ADV_PREVIEW) != NULL,
                   "desk.cpl advanced appearance: preview control present");
        }
        SendDlgItemMessageW(dlg, IDC_ADV_ELEMENT, CB_SETCURSEL, ADV_ITEM_SCROLLBAR, 0);
        SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_ADV_ELEMENT, CBN_SELCHANGE), (LPARAM)GetDlgItem(dlg, IDC_ADV_ELEMENT));
        SetDlgItemTextW(dlg, IDC_ADV_SIZE, L"27");
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(round ? IDOK : IDCANCEL, BN_CLICKED), 0);
        wait_gone(dlg);
        apply_sheet(sheet);
        if (!round) report(reg_is(metrics, L"ScrollWidth", before), "desk.cpl advanced appearance: Cancel leaves the size");
        else report(reg_is(metrics, L"ScrollWidth", L"27") && reg_is(metrics, L"ScrollHeight", L"27"),
                    "desk.cpl advanced appearance: Apply sets the size");
    }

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
    wait_gone(dlg);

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
        wait_gone(dlg);
    }
    else
        report(FALSE, "desk.cpl desktop items: reopen dialog");

    select_page(sheet, 3);
    page = get_current_page(sheet);
    check_ctrl_disabled(page, IDC_SET_ADVANCED, "desk.cpl settings: Advanced button disabled");
    check_ctrl_disabled(page, IDC_SET_BPP_COMBO, "desk.cpl settings: Color quality combo disabled");
    close_sheet(sheet, proc);
}

static void write_sz(const WCHAR *subkey, const WCHAR *name, const WCHAR *val)
{
    RegSetKeyValueW(HKEY_CURRENT_USER, subkey, name, REG_SZ, val, (lstrlenW(val) + 1) * sizeof(WCHAR));
}

static void test_main_cpl(void)
{
    static const WCHAR arrow[] = L"C:\\windows\\cursors\\applets-check.cur";
    HANDLE proc;
    HWND sheet, page, dlg;
    WCHAR val[2048];
    int i, commas = 0;
    BOOL on;

    write_sz(L"Control Panel\\Cursors", L"Arrow", arrow);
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
    wait_gone(dlg);
    Sleep(300);

    reg_read_sz(HKEY_CURRENT_USER, L"Control Panel\\Cursors\\Schemes", L"AppletsTestScheme", val, 2048);
    for (i = 0; val[i]; i++) if (val[i] == L',') commas++;
    report(commas == 16 && !wcsncmp(val, arrow, wcslen(arrow)) && val[wcslen(arrow)] == ',',
           "main.cpl pointers: saved scheme has 17 comma-separated entries, the first the arrow");

    apply_sheet(sheet);
    reg_read_sz(HKEY_CURRENT_USER, L"Control Panel\\Cursors", NULL, val, 2048);
    report(wcscmp(val, L"AppletsTestScheme") == 0, "main.cpl pointers: Apply wrote active scheme name");
    report(reg_is(L"Control Panel\\Cursors", L"Arrow", arrow), "main.cpl pointers: Apply kept the arrow");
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
    apply_sheet(sheet);
    report(reg_is(L"Control Panel\\Cursors", L"Arrow", L""), "main.cpl pointers: Apply went back to the built-in arrow");

    select_page(sheet, 2); /* Pointer Options */
    page = get_current_page(sheet);
    SystemParametersInfoW(SPI_GETMOUSEVANISH, 0, &on, 0);   /* (nothing is stored before the first change: the default counts) */
    report((IsDlgButtonChecked(page, MOUSE_VANISH) == BST_CHECKED) == on, "main.cpl motion: Hide pointer while typing shows the setting");
    CheckDlgButton(page, MOUSE_VANISH, on ? BST_UNCHECKED : BST_CHECKED);
    click_btn_send(page, MOUSE_VANISH);
    apply_sheet(sheet);
    report(user_pref(2, 0x01) == !on, "main.cpl motion: Apply writes Hide pointer while typing");
    report(IsWindowEnabled(GetDlgItem(page, MOUSE_VANISH)), "main.cpl motion: Hide pointer while typing can be clicked");
    SystemParametersInfoW(SPI_GETMOUSESONAR, 0, &on, 0);
    report((IsDlgButtonChecked(page, MOUSE_SONAR) == BST_CHECKED) == on, "main.cpl motion: Show location with CTRL shows the setting");
    CheckDlgButton(page, MOUSE_SONAR, on ? BST_UNCHECKED : BST_CHECKED);
    click_btn_send(page, MOUSE_SONAR);
    apply_sheet(sheet);
    report(user_pref(1, 0x40) == !on, "main.cpl motion: Apply writes Show location with CTRL");
    report(IsWindowEnabled(GetDlgItem(page, MOUSE_SONAR)), "main.cpl motion: Show location with CTRL can be clicked");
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

static void select_sound_scheme(HWND sheet, HWND page, int index)
{
    SendDlgItemMessageW(page, IDC_SND_SCHEME, CB_SETCURSEL, index, 0);
    SendMessageW(page, WM_COMMAND, MAKEWPARAM(IDC_SND_SCHEME, CBN_SELCHANGE), (LPARAM)GetDlgItem(page, IDC_SND_SCHEME));
    apply_sheet(sheet);
}

static void test_mmsys_cpl(void)
{
    static const WCHAR *asterisk = L"AppEvents\\Schemes\\Apps\\.Default\\SystemAsterisk\\.Current";
    static const WCHAR wave[] = L"C:\\windows\\media\\applets-check.wav";
    HANDLE proc;
    HWND sheet, page, dlg;
    DWORD services = 99;
    WCHAR val[256];
    int disabled_audio_btns = 0;

    write_sz(asterisk, NULL, wave);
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
    report(services == 3, "mmsys.cpl volume: tray icon bit cleared, the others kept");
    CheckDlgButton(page, IDC_VOL_SYSTRAY, BST_CHECKED);
    click_btn_send(page, IDC_VOL_SYSTRAY);
    Sleep(200);
    reg_read_dword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Applets\\SysTray", L"Services", &services);
    report(services == 7, "mmsys.cpl volume: tray icon bit set");

    /* Sounds page */
    select_page(sheet, 1);
    page = get_current_page(sheet);
    report((int)SendDlgItemMessageW(page, IDC_SND_EVENTS, LVM_GETITEMCOUNT, 0, 0) >= 21, "mmsys.cpl sounds: event list populated");
    select_sound_scheme(sheet, page, 1); /* No Sounds */
    report(reg_is(L"AppEvents\\Schemes", NULL, L".None") && reg_is(asterisk, NULL, L""), "mmsys.cpl sounds: No Sounds applied");
    select_sound_scheme(sheet, page, 0); /* Windows Default */
    report(reg_is(L"AppEvents\\Schemes", NULL, L".Default") && reg_is(asterisk, NULL, wave), "mmsys.cpl sounds: default sounds are back");

    click_btn_post(page, IDC_SND_SAVEAS);
    dlg = wait_window(L"Save Scheme As", 5000);
    if (dlg)
    {
        /* a backslash is no part of a key's name */
        SetDlgItemTextW(dlg, IDC_SND_SCHEMENAME, L"Applets\\SoundScheme");
        PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
        wait_gone(dlg);
        Sleep(300);
        apply_sheet(sheet);
        report(reg_is(L"AppEvents\\Schemes\\Names\\Applets_SoundScheme", NULL, L"Applets\\SoundScheme"),
               "mmsys.cpl sounds: Save As wrote scheme name");
        report(reg_is(L"AppEvents\\Schemes\\Apps\\.Default\\SystemAsterisk\\Applets_SoundScheme", NULL, wave),
               "mmsys.cpl sounds: Save As wrote the sounds");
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
        report(!wcsicmp(val, L"Applets\\SoundScheme"), "mmsys.cpl sounds: read-back selects saved scheme");
        report(IsWindowEnabled(GetDlgItem(page, IDC_SND_DELETE)), "mmsys.cpl sounds: Delete enabled for user scheme");
        click_btn_send(page, IDC_SND_DELETE);
        apply_sheet(sheet);
        report(!reg_read_sz(HKEY_CURRENT_USER, L"AppEvents\\Schemes\\Names\\Applets_SoundScheme", NULL, val, 256),
               "mmsys.cpl sounds: Delete removed user scheme");
        close_sheet(sheet, proc);
    }
    else
    {
        report(FALSE, "mmsys.cpl: reopen sheet");
        close_sheet(NULL, proc);
    }
}

static void test_sysdm_cpl(void)
{
    HANDLE proc;
    static const WCHAR *desktop = L"Control Panel\\Desktop";
    HWND sheet, page, dlg;
    DWORD fx = 99;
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

    /* Best appearance, then best performance */
    click_btn_post(page, IDC_ADV_PERF_BTN);
    dlg = wait_window(L"Performance Options", 5000);
    if (!dlg) { report(FALSE, "sysdm.cpl perf: open dialog"); close_sheet(sheet, proc); return; }

    CheckRadioButton(dlg, IDC_PERF_RADIO_AUTO, IDC_PERF_RADIO_CUSTOM, IDC_PERF_RADIO_BESTAPP);
    click_btn_send(dlg, IDC_PERF_RADIO_BESTAPP);
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
    wait_gone(dlg);
    reg_read_dword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects",
                   L"VisualFXSetting", &fx);
    report(fx == 1 && reg_is(desktop, L"DragFullWindows", L"1") && reg_is(desktop, L"FontSmoothing", L"2") &&
           user_pref(0, 0x02) && user_pref(2, 0x04), "sysdm.cpl perf: Best appearance applied");

    click_btn_post(page, IDC_ADV_PERF_BTN);
    dlg = wait_window(L"Performance Options", 5000);
    if (!dlg) { report(FALSE, "sysdm.cpl perf: reopen dialog"); close_sheet(sheet, proc); return; }
    CheckRadioButton(dlg, IDC_PERF_RADIO_AUTO, IDC_PERF_RADIO_CUSTOM, IDC_PERF_RADIO_BESTPERF);
    click_btn_send(dlg, IDC_PERF_RADIO_BESTPERF);
    PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
    wait_gone(dlg);

    reg_read_dword(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects",
                   L"VisualFXSetting", &fx);
    report(fx == 2 && reg_is(desktop, L"DragFullWindows", L"0") && reg_is(desktop, L"FontSmoothing", L"0") &&
           !user_pref(0, 0x02) && !user_pref(2, 0x04), "sysdm.cpl perf: Best performance applied");
    report(!reg_is(L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager", L"ThemeActive", L"1"),
           "sysdm.cpl perf: Best performance switched the visual style off");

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
        wait_gone(dlg);
        report(user_pref(0, 0x02) && reg_is(desktop, L"DragFullWindows", L"0"), "sysdm.cpl perf: only the toggled item changed");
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
