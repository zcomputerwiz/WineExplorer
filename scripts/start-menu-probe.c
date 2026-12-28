/*
 * The Start menu with two columns, as a program that reads the screen finds it
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * start-menu-probe.exe COMMAND. The menu is open, unless the command says something else.
 *   list            each entry: number, kind, name in quotes, states, "= " and its second line
 *   place NAME      the middle of an entry on the screen, "X Y"
 *   rects           each entry: "LEFT TOP RIGHT BOTTOM NAME", "-" for a line between two
 *   tip             "tip" while an info tip of the menu can be seen
 *   size            the menu on the screen, "X Y WIDTH HEIGHT"
 *   bar             the middle of the scroll bar beside the programs, "X Y"
 *   check           asks the menu about itself in several ways; lines PASS or FAIL
 *   focus NAME      gives an entry the focus; prints ok or refused
 *   run NAME        runs an entry; prints ok or refused, and slow when the call did not come back at once
 *   hold            prints "ready", waits until the menu closes, prints what the object says then
 *   uia             each entry as UI Automation sees it: kind, name, disabled, focus, place
 *   events SECONDS  prints "ready", then the menu's events as they come, MSAA and UI Automation (lines "uia ...")
 * Build: x86_64-w64-mingw32-gcc -municode -O2 -o start-menu-probe.exe start-menu-probe.c -loleacc -lole32 -loleaut32 -luuid -luser32
 * (and with i686-w64-mingw32-gcc).
 */

#define COBJMACROS
#include <initguid.h>
#include <stdio.h>
#include <windows.h>
#include <ole2.h>
#include <oleacc.h>
#include <uiautomation.h>

static HWND menu;
static IAccessible *acc;
static LONG count;

static VARIANT number(LONG n)
{
    VARIANT v;
    memset(&v, 0, sizeof(v));
    V_VT(&v) = VT_I4;
    V_I4(&v) = n;
    return v;
}

static BOOL open_menu(void)
{
    HRESULT hr;

    menu = FindWindowW(L"WineStartMenuWnd", NULL);
    if (!menu || !IsWindowVisible(menu)) { printf("no menu\n"); return FALSE; }
    hr = AccessibleObjectFromWindow(menu, OBJID_CLIENT, &IID_IAccessible, (void **)&acc);
    if (FAILED(hr) || !acc) { printf("no object, %#lx\n", (unsigned long)hr); return FALSE; }
    IAccessible_get_accChildCount(acc, &count);
    return TRUE;
}

static const WCHAR *name_of(LONG n)
{
    static WCHAR text[256];
    BSTR name = NULL;

    text[0] = 0;
    if (IAccessible_get_accName(acc, number(n), &name) == S_OK && name) lstrcpynW(text, name, 256);
    SysFreeString(name);
    return text;
}

static LONG state_of(LONG n)
{
    VARIANT v = number(0);
    if (IAccessible_get_accState(acc, number(n), &v) != S_OK || V_VT(&v) != VT_I4) return -1;
    return V_I4(&v);
}

static LONG role_of(LONG n)
{
    VARIANT v = number(0);
    if (IAccessible_get_accRole(acc, number(n), &v) != S_OK || V_VT(&v) != VT_I4) return -1;
    return V_I4(&v);
}

static LONG find(const WCHAR *name)
{
    LONG i;
    for (i = 1; i <= count; i++) if (!lstrcmpW(name_of(i), name)) return i;
    printf("no entry\n");
    return 0;
}

static void print_entry(LONG n)
{
    LONG role = role_of(n), state = state_of(n);
    BSTR text = NULL;

    printf("%ld %s \"%ls\"", (long)n, role == ROLE_SYSTEM_MENUPOPUP ? "menu" : role == ROLE_SYSTEM_MENUITEM ? "item" :
           role == ROLE_SYSTEM_SEPARATOR ? "separator" : "other", name_of(n));
    if (state & STATE_SYSTEM_UNAVAILABLE) printf(" gray");
    if (state & STATE_SYSTEM_HASPOPUP) printf(" submenu");
    if (state & STATE_SYSTEM_EXPANDED) printf(" open");
    if (state & STATE_SYSTEM_FOCUSED) printf(" focus");
    if (state & STATE_SYSTEM_HOTTRACKED) printf(" mouse");
    if (state & STATE_SYSTEM_OFFSCREEN) printf(" out");
    if (IAccessible_get_accDescription(acc, number(n), &text) == S_OK && text) printf(" = %ls", text);
    SysFreeString(text);
    printf("\n");
}

static void check(BOOL ok, const char *what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
}

static void check_menu(void)
{
    BOOL hit = TRUE, inside = TRUE, apart = TRUE, action = TRUE, childs = TRUE;
    LONG i, x, y, w, h, last_bottom = 0;
    VARIANT v = number(0);
    HWND hwnd = NULL;
    IDispatch *disp = NULL;
    IAccessible *other = NULL;
    BSTR text;
    RECT rc;
    POINT pt;

    GetWindowRect(menu, &rc);
    check(role_of(0) == ROLE_SYSTEM_MENUPOPUP && !lstrcmpW(name_of(0), L"Start menu"), "a menu with the name Start menu");
    IAccessible_accLocation(acc, &x, &y, &w, &h, number(0));
    check(x == rc.left && y == rc.top && x + w == rc.right && y + h == rc.bottom, "the menu's place is the window's");
    for (i = 1; i <= count; i++)
    {
        HRESULT hr = IAccessible_accLocation(acc, &x, &y, &w, &h, number(i));
        BOOL item = role_of(i) == ROLE_SYSTEM_MENUITEM, gray = !!(state_of(i) & STATE_SYSTEM_UNAVAILABLE);

        if (state_of(i) & STATE_SYSTEM_OFFSCREEN) continue;     /* scrolled out */

        if (hr != S_OK || w <= 0 || h <= 0 || x < rc.left || y < rc.top || x + w > rc.right || y + h > rc.bottom) inside = FALSE;
        if (i > 1 && y < last_bottom && y + h > last_bottom && x < rc.left + 10) apart = FALSE;
        last_bottom = y + h;
        if (IAccessible_accHitTest(acc, x + w / 2, y + h / 2, &v) != S_OK || V_VT(&v) != VT_I4 || V_I4(&v) != i) hit = FALSE;
        text = NULL;
        IAccessible_get_accDefaultAction(acc, number(i), &text);
        if (!!text != (item && !gray)) action = FALSE;
        SysFreeString(text);
        disp = NULL;
        if (IAccessible_get_accChild(acc, number(i), &disp) != S_FALSE || disp) childs = FALSE;
    }
    check(inside, "every entry has a place inside the menu");
    check(apart, "no entry lies over the one before");
    check(hit, "the entry at the middle of each is that entry");
    check(action, "an action for each entry that can be used, none for the others");
    check(childs, "the entries are simple children");
    check(IAccessible_accHitTest(acc, rc.left - 5, rc.top - 5, &v) == S_FALSE && V_VT(&v) == VT_EMPTY, "nothing beside the menu");
    check(FAILED(IAccessible_get_accState(acc, number(count + 1), &v)) && FAILED(IAccessible_get_accState(acc, number(-1), &v)),
          "no entry behind the last one or before the first");
    check(WindowFromAccessibleObject(acc, &hwnd) == S_OK && hwnd == menu, "the window of the object");
    check(IAccessible_get_accParent(acc, &disp) == S_OK && disp, "the menu's parent");
    if (disp) IDispatch_Release(disp);
    pt.x = x + w / 2; pt.y = y + h / 2;
    check(AccessibleObjectFromPoint(pt, &other, &v) == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == count, "found from a point on the screen");
    if (other) IAccessible_Release(other);
}

static void hold(void)
{
    LONG first = role_of(1), after = -1, i;
    HRESULT run, name;
    BSTR text = NULL;

    printf("ready\n");
    fflush(stdout);
    for (i = 0; i < 300 && IsWindowVisible(menu); i++) Sleep(100);
    IAccessible_get_accChildCount(acc, &after);
    name = IAccessible_get_accName(acc, number(1), &text);
    run = IAccessible_accDoDefaultAction(acc, number(1));
    printf("before %ld entries, first %s; closed: %ld entries, name %s, action %s, %s\n", (long)count, first > 0 ? "there" : "missing",
           (long)after, FAILED(name) ? "refused" : "given", FAILED(run) ? "refused" : "done",
           state_of(0) & STATE_SYSTEM_INVISIBLE ? "invisible" : "visible");
}

/* ---- UI Automation ---- */

static IUIAutomation *automation;

static const char *uia_kind(CONTROLTYPEID type)
{
    return type == UIA_MenuControlTypeId ? "menu" : type == UIA_MenuItemControlTypeId ? "item" :
           type == UIA_SeparatorControlTypeId ? "separator" : "other";
}

/* the only way to ask that Wine has for all of them */
static BOOL uia_flag(IUIAutomationElement *elem, PROPERTYID id)
{
    VARIANT v;

    memset(&v, 0, sizeof(v));
    return SUCCEEDED(IUIAutomationElement_GetCurrentPropertyValueEx(elem, id, TRUE, &v)) && V_VT(&v) == VT_BOOL && V_BOOL(&v);
}

static void list_uia(void)
{
    IUIAutomationElement *root = NULL, *elem;
    IUIAutomationElementArray *all = NULL;
    IUIAutomationCondition *any = NULL;
    int i, n = 0;

    if (FAILED(IUIAutomation_ElementFromHandle(automation, menu, &root)) || !root) { printf("no element\n"); return; }
    IUIAutomation_CreateTrueCondition(automation, &any);
    if (FAILED(IUIAutomationElement_FindAll(root, TreeScope_Children, any, &all)) || !all) { printf("no children\n"); return; }
    IUIAutomationElementArray_get_Length(all, &n);
    for (i = 0; i < n; i++)
    {
        CONTROLTYPEID type = 0;
        BOOL enabled, focus;
        BSTR name = NULL;
        RECT rc = {0};

        if (FAILED(IUIAutomationElementArray_GetElement(all, i, &elem))) continue;
        IUIAutomationElement_get_CurrentControlType(elem, &type);
        IUIAutomationElement_get_CurrentName(elem, &name);
        enabled = uia_flag(elem, UIA_IsEnabledPropertyId);
        focus = uia_flag(elem, UIA_HasKeyboardFocusPropertyId);
        IUIAutomationElement_get_CurrentBoundingRectangle(elem, &rc);
        printf("%s \"%ls\"%s%s%s\n", uia_kind(type), name ? name : L"", enabled ? "" : " gray", focus ? " focus" : "",
               rc.right > rc.left && rc.bottom > rc.top ? "" : " no place");
        SysFreeString(name);
        IUIAutomationElement_Release(elem);
    }
}

static HRESULT WINAPI handler_QueryInterface(IUIAutomationFocusChangedEventHandler *iface, REFIID riid, void **out)
{
    *out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IUIAutomationFocusChangedEventHandler) ? iface : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI handler_AddRef(IUIAutomationFocusChangedEventHandler *iface) { return 2; }
static ULONG WINAPI handler_Release(IUIAutomationFocusChangedEventHandler *iface) { return 1; }

static HRESULT WINAPI handler_focus(IUIAutomationFocusChangedEventHandler *iface, IUIAutomationElement *sender)
{
    BSTR name = NULL;

    IUIAutomationElement_get_CurrentName(sender, &name);
    printf("uia focus \"%ls\"\n", name ? name : L"");
    fflush(stdout);
    SysFreeString(name);
    return S_OK;
}

static IUIAutomationFocusChangedEventHandlerVtbl handler_vtbl = { handler_QueryInterface, handler_AddRef, handler_Release, handler_focus };
static IUIAutomationFocusChangedEventHandler handler = { &handler_vtbl };

static void CALLBACK event_proc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD thread, DWORD time)
{
    WCHAR class[64] = L"";

    GetClassNameW(hwnd, class, 64);
    if (lstrcmpW(class, L"WineStartMenuWnd") || object != OBJID_CLIENT) return;
    if (event == EVENT_SYSTEM_MENUPOPUPSTART) printf("open\n");
    else if (event == EVENT_SYSTEM_MENUPOPUPEND) printf("closed\n");
    else if (event == EVENT_OBJECT_REORDER) printf("changed\n");
    else if (event == EVENT_OBJECT_FOCUS)
    {
        VARIANT v;

        acc = NULL;
        if (FAILED(AccessibleObjectFromEvent(hwnd, object, child, &acc, &v)) || !acc) printf("focus, no object\n");
        else
        {
            printf("focus \"%ls\"\n", name_of(V_I4(&v)));
            IAccessible_Release(acc);
        }
    }
    fflush(stdout);
}

static void events(int seconds)
{
    static const DWORD wanted[] = { EVENT_SYSTEM_MENUPOPUPSTART, EVENT_SYSTEM_MENUPOPUPEND, EVENT_OBJECT_REORDER, EVENT_OBJECT_FOCUS };
    ULONGLONG end = GetTickCount64() + seconds * 1000;
    unsigned int i;
    MSG msg;

    for (i = 0; i < ARRAYSIZE(wanted); i++) SetWinEventHook(wanted[i], wanted[i], NULL, event_proc, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (automation && FAILED(IUIAutomation_AddFocusChangedEventHandler(automation, NULL, &handler))) printf("no uia events\n");
    printf("ready\n");
    fflush(stdout);
    while (GetTickCount64() < end)
    {
        MsgWaitForMultipleObjects(0, NULL, FALSE, 100, QS_ALLINPUT);
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
}

int wmain(int argc, WCHAR **argv)
{
    const WCHAR *cmd = argc > 1 ? argv[1] : L"", *arg = argc > 2 ? argv[2] : L"";
    LONG i, x, y, w, h;
    ULONGLONG start;
    HRESULT hr;

    SetProcessDPIAware();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (!lstrcmpW(cmd, L"uia") || !lstrcmpW(cmd, L"events"))
    {
        CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&automation);
        if (!automation) printf("no UI Automation\n");
    }
    if (!lstrcmpW(cmd, L"events")) { events(_wtoi(arg)); return 0; }
    if (!open_menu()) return 1;
    if (!lstrcmpW(cmd, L"list")) for (i = 0; i <= count; i++) print_entry(i);
    else if (!lstrcmpW(cmd, L"rects"))
    {
        for (i = 1; i <= count; i++)
            if (IAccessible_accLocation(acc, &x, &y, &w, &h, number(i)) == S_OK)
                printf("%ld %ld %ld %ld %ls\n", (long)x, (long)y, (long)(x + w), (long)(y + h), *name_of(i) ? name_of(i) : L"-");
    }
    else if (!lstrcmpW(cmd, L"check")) check_menu();
    else if (!lstrcmpW(cmd, L"bar"))
    {
        HWND bar = NULL;
        RECT rc = { 0 }, found = { 0x7fff };

        while ((bar = FindWindowExW(menu, bar, L"ScrollBar", NULL)))
            if (IsWindowVisible(bar) && GetWindowRect(bar, &rc) && rc.left < found.left) found = rc;
        if (found.left == 0x7fff) return 1;
        printf("%ld %ld\n", (long)(found.left + found.right) / 2, (long)(found.top + found.bottom) / 2);
    }
    else if (!lstrcmpW(cmd, L"tip"))
    {
        HWND tip = NULL;

        while ((tip = FindWindowExW(NULL, tip, L"tooltips_class32", NULL)))
            if (IsWindowVisible(tip) && GetWindow(tip, GW_OWNER) == menu) printf("tip\n");
    }
    else if (!lstrcmpW(cmd, L"size"))
    {
        if (IAccessible_accLocation(acc, &x, &y, &w, &h, number(0)) != S_OK) return 1;
        printf("%ld %ld %ld %ld\n", (long)x, (long)y, (long)w, (long)h);
    }
    else if (!lstrcmpW(cmd, L"hold")) hold();
    else if (!lstrcmpW(cmd, L"uia") && automation) list_uia();
    else if (!(i = find(arg))) return 1;
    else if (!lstrcmpW(cmd, L"place"))
    {
        if (IAccessible_accLocation(acc, &x, &y, &w, &h, number(i)) != S_OK) return 1;
        printf("%ld %ld\n", (long)(x + w / 2), (long)(y + h / 2));
    }
    else if (!lstrcmpW(cmd, L"focus"))
        printf("%s\n", IAccessible_accSelect(acc, SELFLAG_TAKEFOCUS | SELFLAG_TAKESELECTION, number(i)) == S_OK ? "ok" : "refused");
    else if (!lstrcmpW(cmd, L"run"))
    {
        start = GetTickCount64();
        hr = IAccessible_accDoDefaultAction(acc, number(i));
        printf("%s%s\n", hr == S_OK ? "ok" : "refused", GetTickCount64() - start > 1000 ? " slow" : "");
    }
    else return 1;
    fflush(stdout);
    return 0;
}
