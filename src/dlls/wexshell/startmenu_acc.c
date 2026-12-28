/*
 * WineExplorer - what the Start menu with two columns tells programs that read the screen
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * One object for the menu; its entries are simple children, numbered from 1 in the order they are drawn, separators included.  A number
 * stays the same while the menu is open, unless the user removes an entry (EVENT_OBJECT_REORDER).  The object lives as long as the shell.
 * A program can keep it after the menu has closed: there are no entries then, and nothing it asks for is done.
 */

#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <oleacc.h>

#include "startmenu_acc.h"

static HWND menu_window;

static HRESULT WINAPI acc_QueryInterface(IAccessible *iface, REFIID riid, void **out);

/* There is one object, and it is never freed */
static ULONG WINAPI acc_AddRef(IAccessible *iface)
{
    return 2;
}

static ULONG WINAPI acc_Release(IAccessible *iface)
{
    return 1;
}

static HRESULT WINAPI acc_GetTypeInfoCount(IAccessible *iface, UINT *count)
{
    *count = 0;
    return S_OK;
}

static HRESULT WINAPI acc_GetTypeInfo(IAccessible *iface, UINT index, LCID lcid, ITypeInfo **info)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI acc_GetIDsOfNames(IAccessible *iface, REFIID riid, LPOLESTR *names, UINT count, LCID lcid, DISPID *ids)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI acc_Invoke(IAccessible *iface, DISPID id, REFIID riid, LCID lcid, WORD flags, DISPPARAMS *params, VARIANT *result,
                                 EXCEPINFO *info, UINT *arg)
{
    return E_NOTIMPL;
}

/* The entry with a number; 0 is the menu */
static HRESULT get_entry(VARIANT id, struct start_entry *entry)
{
    memset(entry, 0, sizeof(*entry));
    if (V_VT(&id) != VT_I4 || V_I4(&id) < 0) return E_INVALIDARG;
    if (V_I4(&id) == CHILDID_SELF)
    {
        startmenu_menu_entry(entry);
        return S_OK;
    }
    return startmenu_entry(V_I4(&id) - 1, entry) ? S_OK : E_INVALIDARG;
}

static HRESULT return_string(const WCHAR *text, BSTR *out)
{
    *out = NULL;
    if (!text || !text[0]) return S_FALSE;
    return (*out = SysAllocString(text)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI acc_get_accParent(IAccessible *iface, IDispatch **parent)
{
    return AccessibleObjectFromWindow(menu_window, OBJID_WINDOW, &IID_IDispatch, (void **)parent);
}

static HRESULT WINAPI acc_get_accChildCount(IAccessible *iface, LONG *count)
{
    *count = startmenu_entry_count();
    return S_OK;
}

static HRESULT WINAPI acc_get_accChild(IAccessible *iface, VARIANT id, IDispatch **child)
{
    struct start_entry entry;
    HRESULT hr = get_entry(id, &entry);

    *child = NULL;
    if (FAILED(hr)) return hr;
    if (V_I4(&id) == CHILDID_SELF)
    {
        *child = (IDispatch *)iface;
        return S_OK;
    }
    return S_FALSE;   /* no object of its own */
}

static HRESULT WINAPI acc_get_accName(IAccessible *iface, VARIANT id, BSTR *name)
{
    struct start_entry entry;
    HRESULT hr = get_entry(id, &entry);

    *name = NULL;
    return FAILED(hr) ? hr : return_string(entry.name, name);
}

static HRESULT WINAPI acc_get_accValue(IAccessible *iface, VARIANT id, BSTR *value)
{
    *value = NULL;
    return S_FALSE;
}

static HRESULT WINAPI acc_get_accDescription(IAccessible *iface, VARIANT id, BSTR *description)
{
    struct start_entry entry;
    HRESULT hr = get_entry(id, &entry);

    *description = NULL;
    return FAILED(hr) ? hr : return_string(entry.description, description);
}

static HRESULT WINAPI acc_get_accRole(IAccessible *iface, VARIANT id, VARIANT *role)
{
    struct start_entry entry;
    HRESULT hr = get_entry(id, &entry);

    V_VT(role) = VT_EMPTY;
    if (FAILED(hr)) return hr;
    V_VT(role) = VT_I4;
    V_I4(role) = V_I4(&id) == CHILDID_SELF ? ROLE_SYSTEM_MENUPOPUP : entry.name ? ROLE_SYSTEM_MENUITEM : ROLE_SYSTEM_SEPARATOR;
    return S_OK;
}

static HRESULT WINAPI acc_get_accState(IAccessible *iface, VARIANT id, VARIANT *state)
{
    struct start_entry entry;
    HRESULT hr = get_entry(id, &entry);
    LONG flags = 0;

    V_VT(state) = VT_EMPTY;
    if (FAILED(hr)) return hr;
    if (V_I4(&id) == CHILDID_SELF)
    {
        if (!startmenu_entry_count()) flags = STATE_SYSTEM_INVISIBLE;
        else flags = STATE_SYSTEM_FOCUSABLE | (entry.focus ? STATE_SYSTEM_FOCUSED : 0);
    }
    else if (entry.name)
    {
        if (entry.gray) flags |= STATE_SYSTEM_UNAVAILABLE;
        else flags |= STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_SELECTABLE;
        if (entry.focus) flags |= STATE_SYSTEM_FOCUSED | STATE_SYSTEM_SELECTED;
        if (entry.mouse) flags |= STATE_SYSTEM_HOTTRACKED;
        if (entry.submenu) flags |= STATE_SYSTEM_HASPOPUP | (entry.submenu_open ? STATE_SYSTEM_EXPANDED : STATE_SYSTEM_COLLAPSED);
    }
    V_VT(state) = VT_I4;
    V_I4(state) = flags;
    return S_OK;
}

static HRESULT WINAPI acc_get_accHelp(IAccessible *iface, VARIANT id, BSTR *help)
{
    struct start_entry entry;
    HRESULT hr = get_entry(id, &entry);

    *help = NULL;
    return FAILED(hr) ? hr : return_string(entry.help, help);
}

static HRESULT WINAPI acc_get_accHelpTopic(IAccessible *iface, BSTR *file, VARIANT id, LONG *topic)
{
    *file = NULL;
    *topic = 0;
    return S_FALSE;
}

static HRESULT WINAPI acc_get_accKeyboardShortcut(IAccessible *iface, VARIANT id, BSTR *shortcut)
{
    *shortcut = NULL;
    return S_FALSE;
}

static HRESULT WINAPI acc_get_accFocus(IAccessible *iface, VARIANT *focus)
{
    struct start_entry entry;
    int i, count = startmenu_entry_count();

    V_VT(focus) = VT_EMPTY;
    if (!count) return S_FALSE;
    V_VT(focus) = VT_I4;
    V_I4(focus) = CHILDID_SELF;
    for (i = 0; i < count; i++)
        if (startmenu_entry(i, &entry) && entry.focus) V_I4(focus) = i + 1;
    return S_OK;
}

static HRESULT WINAPI acc_get_accSelection(IAccessible *iface, VARIANT *selection)
{
    HRESULT hr = acc_get_accFocus(iface, selection);

    if (hr == S_OK && V_I4(selection) != CHILDID_SELF) return S_OK;
    V_VT(selection) = VT_EMPTY;
    return S_FALSE;
}

static HRESULT WINAPI acc_get_accDefaultAction(IAccessible *iface, VARIANT id, BSTR *action)
{
    struct start_entry entry;
    HRESULT hr = get_entry(id, &entry);

    *action = NULL;
    if (FAILED(hr)) return hr;
    if (V_I4(&id) == CHILDID_SELF || !entry.name || entry.gray) return S_FALSE;
    return return_string(entry.submenu ? L"Open" : L"Execute", action);
}

static HRESULT WINAPI acc_accSelect(IAccessible *iface, LONG flags, VARIANT id)
{
    struct start_entry entry;
    HRESULT hr = get_entry(id, &entry);

    if (FAILED(hr)) return hr;
    if (!(flags & (SELFLAG_TAKEFOCUS | SELFLAG_TAKESELECTION)) || V_I4(&id) == CHILDID_SELF) return E_INVALIDARG;
    return startmenu_entry_set_focus(V_I4(&id) - 1) ? S_OK : S_FALSE;
}

static HRESULT WINAPI acc_accLocation(IAccessible *iface, LONG *left, LONG *top, LONG *width, LONG *height, VARIANT id)
{
    struct start_entry entry;
    HRESULT hr = get_entry(id, &entry);

    *left = entry.rc.left;
    *top = entry.rc.top;
    *width = entry.rc.right - entry.rc.left;
    *height = entry.rc.bottom - entry.rc.top;
    return hr;
}

static HRESULT WINAPI acc_accNavigate(IAccessible *iface, LONG direction, VARIANT start, VARIANT *end)
{
    V_VT(end) = VT_EMPTY;
    return DISP_E_MEMBERNOTFOUND;   /* the numbers are enough */
}

static HRESULT WINAPI acc_accHitTest(IAccessible *iface, LONG x, LONG y, VARIANT *child)
{
    struct start_entry entry;
    POINT pt = { x, y };
    int i, count = startmenu_entry_count();

    V_VT(child) = VT_EMPTY;
    startmenu_menu_entry(&entry);
    if (!count || !PtInRect(&entry.rc, pt)) return S_FALSE;
    V_VT(child) = VT_I4;
    V_I4(child) = CHILDID_SELF;
    for (i = 0; i < count; i++)
        if (startmenu_entry(i, &entry) && PtInRect(&entry.rc, pt)) V_I4(child) = i + 1;
    return S_OK;
}

static HRESULT WINAPI acc_accDoDefaultAction(IAccessible *iface, VARIANT id)
{
    struct start_entry entry;
    HRESULT hr = get_entry(id, &entry);

    if (FAILED(hr)) return hr;
    if (V_I4(&id) == CHILDID_SELF || !startmenu_entry_run(V_I4(&id) - 1)) return DISP_E_MEMBERNOTFOUND;
    return S_OK;
}

static HRESULT WINAPI acc_put_accName(IAccessible *iface, VARIANT id, BSTR name)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI acc_put_accValue(IAccessible *iface, VARIANT id, BSTR value)
{
    return E_NOTIMPL;
}

static const IAccessibleVtbl acc_vtbl =
{
    acc_QueryInterface,
    acc_AddRef,
    acc_Release,
    acc_GetTypeInfoCount,
    acc_GetTypeInfo,
    acc_GetIDsOfNames,
    acc_Invoke,
    acc_get_accParent,
    acc_get_accChildCount,
    acc_get_accChild,
    acc_get_accName,
    acc_get_accValue,
    acc_get_accDescription,
    acc_get_accRole,
    acc_get_accState,
    acc_get_accHelp,
    acc_get_accHelpTopic,
    acc_get_accKeyboardShortcut,
    acc_get_accFocus,
    acc_get_accSelection,
    acc_get_accDefaultAction,
    acc_accSelect,
    acc_accLocation,
    acc_accNavigate,
    acc_accHitTest,
    acc_accDoDefaultAction,
    acc_put_accName,
    acc_put_accValue
};

static IAccessible menu_acc = { &acc_vtbl };

/* WindowFromAccessibleObject() asks for this one first */
static HRESULT WINAPI ole_window_QueryInterface(IOleWindow *iface, REFIID riid, void **out)
{
    return acc_QueryInterface(&menu_acc, riid, out);
}

static ULONG WINAPI ole_window_AddRef(IOleWindow *iface)
{
    return 2;
}

static ULONG WINAPI ole_window_Release(IOleWindow *iface)
{
    return 1;
}

static HRESULT WINAPI ole_window_GetWindow(IOleWindow *iface, HWND *hwnd)
{
    *hwnd = menu_window;
    return S_OK;
}

static HRESULT WINAPI ole_window_ContextSensitiveHelp(IOleWindow *iface, BOOL enter)
{
    return E_NOTIMPL;
}

static const IOleWindowVtbl ole_window_vtbl =
{
    ole_window_QueryInterface,
    ole_window_AddRef,
    ole_window_Release,
    ole_window_GetWindow,
    ole_window_ContextSensitiveHelp
};

static IOleWindow menu_ole_window = { &ole_window_vtbl };

static HRESULT WINAPI acc_QueryInterface(IAccessible *iface, REFIID riid, void **out)
{
    *out = NULL;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_IAccessible)) *out = &menu_acc;
    else if (IsEqualIID(riid, &IID_IOleWindow)) *out = &menu_ole_window;
    return *out ? S_OK : E_NOINTERFACE;
}

LRESULT startmenu_acc_object(HWND hwnd, WPARAM wparam, LPARAM lparam)
{
    /* the number comes with or without its sign */
    if ((LONG)lparam != OBJID_CLIENT) return 0;
    menu_window = hwnd;
    return LresultFromObject(&IID_IAccessible, wparam, (IUnknown *)&menu_acc);
}
