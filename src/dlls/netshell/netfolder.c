/*
 * The Network Connections folder, CLSID {7007ACC7-3202-11D1-AAD2-00805FC1270E}
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * A folder of the shell's namespace: the shell's own view shows it in Explorer's window. An item holds what was known of
 * the connection when it was made; while a view shows the folder, a thread gives it new items for what changes.
 */
#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <commctrl.h>

#include "wine/debug.h"
#include "resource.h"
#include "module.h"
#include "wexwlan.h"
#include "wexres.h"
#include "netcon.h"

WINE_DEFAULT_DEBUG_CHANNEL(netshell);

static const CLSID CLSID_NetworkConnections =
    {0x7007acc7, 0x3202, 0x11d1, {0xaa, 0xd2, 0x00, 0x80, 0x5f, 0xc1, 0x27, 0x0e}};

/* exported by shell32 as ordinal 83 (NONAME in shell32.spec), not declared in headers */
typedef HRESULT (WINAPI *create_data_object_fn)(LPCITEMIDLIST folder, DWORD count, LPCITEMIDLIST *items, IDataObject **out);

static HRESULT create_data_object(LPCITEMIDLIST folder, UINT count, LPCITEMIDLIST *items, IDataObject **out)
{
    static create_data_object_fn create_fn;
    HMODULE shell32;

    if (!create_fn)
    {
        if (!(shell32 = GetModuleHandleW(L"shell32.dll"))) shell32 = LoadLibraryW(L"shell32.dll");
        if (shell32) create_fn = (create_data_object_fn)GetProcAddress(shell32, MAKEINTRESOURCEA(83));
    }
    if (!create_fn) return E_NOTIMPL;
    return create_fn(folder, count, items, out);
}

BOOL WINAPI NcIsValidConnectionName(LPCWSTR pszName);

#define CWM_GETISHELLBROWSER (WM_USER + 7)

/* ------------------------------------------------------------------ items */

/* The name is where a file's name is in an item of type 0x34 (a value with a Unicode name), so that the shell's own
 * functions, which know nothing of us, find it for the text and the order of an item. */
#ifndef SHCIDS_COLUMNMASK
#define SHCIDS_COLUMNMASK 0x0000ffff   /* not in Wine's shobjidl.h */
#endif
#define ITEM_TYPE  0x34
#define ITEM_MAGIC 0x6e6f434e   /* NCon */

#pragma pack(push,1)
struct item_id
{
    WORD   size;
    BYTE   type, zero;
    DWORD  magic;
    BYTE   reserved[6];
    WCHAR  name[128];
    NETCON con;
    WORD   end;
};
#pragma pack(pop)
C_ASSERT(FIELD_OFFSET(struct item_id, name) == 14);

static LPITEMIDLIST make_item(const NETCON *con)
{
    struct item_id *id = CoTaskMemAlloc(sizeof(*id));

    if (!id) return NULL;
    memset(id, 0, sizeof(*id));
    id->size = sizeof(*id) - sizeof(id->end);
    id->type = ITEM_TYPE;
    id->magic = ITEM_MAGIC;
    lstrcpynW(id->name, con->name, ARRAY_SIZE(id->name));
    memcpy(&id->con, con, sizeof(*con));
    return (LPITEMIDLIST)id;
}

static BOOL get_item(LPCITEMIDLIST pidl, NETCON *con)
{
    const struct item_id *id = (const struct item_id *)pidl;

    if (!pidl || id->size != sizeof(*id) - sizeof(id->end) || id->type != ITEM_TYPE || id->magic != ITEM_MAGIC) return FALSE;
    memcpy(con, &id->con, sizeof(*con));
    return TRUE;
}

/* ------------------------------------------------------------------ what can be done with a connection */

enum command { CMD_SWITCH, CMD_WIRELESS, CMD_STATUS, CMD_REPAIR, CMD_BRIDGE, CMD_LINK, CMD_DELETE, CMD_RENAME, CMD_PROPERTIES, CMD_COUNT };

static const WCHAR *command_verb(const NETCON *con, enum command command)
{
    static const WCHAR *const verbs[CMD_COUNT] = { NULL, L"wireless", L"status", L"repair", L"bridge", L"link", L"delete",
                                                   L"rename", L"properties" };

    return command == CMD_SWITCH ? netcon_is_on(con) ? L"disable" : L"enable" : verbs[command];
}

static BOOL command_enabled(const NETCON *con, enum command command)
{
    switch (command)
    {
    case CMD_SWITCH:     return netcon_can_switch(con);
    case CMD_WIRELESS:   return con->managed && con->state != WEX_NET_STATE_DISABLED;
    case CMD_STATUS:     return con->state == WEX_NET_STATE_CONNECTED || con->state == WEX_NET_STATE_ACQUIRING || con->limited;
    case CMD_REPAIR:     return con->managed && con->has_profile && con->state != WEX_NET_STATE_DISABLED;
    case CMD_RENAME:
    case CMD_PROPERTIES: return TRUE;
    /* gray: NetworkManager makes bridges and profiles with the distribution's tools; items have no shortcuts */
    default:             return FALSE;
    }
}

/* what a double click does */
static enum command default_command(const NETCON *con)
{
    if (command_enabled(con, CMD_STATUS)) return CMD_STATUS;
    if (con->type == WEX_NET_WIFI && con->state == WEX_NET_STATE_DISCONNECTED && con->managed) return CMD_WIRELESS;
    if (!netcon_is_on(con) && netcon_can_switch(con)) return CMD_SWITCH;
    return CMD_PROPERTIES;
}

static void run_command(HWND hwnd, const NETCON *con, enum command command)
{
    HWND window = hwnd ? GetAncestor(hwnd, GA_ROOT) : NULL;

    if (!command_enabled(con, command)) return;
    switch (command)
    {
    case CMD_SWITCH:     netcon_open(window, netcon_is_on(con) ? L"disable" : L"enable", con->key); break;
    case CMD_WIRELESS:   wlan_dialog_show(window); break;
    case CMD_STATUS:     netcon_open(window, L"status", con->key); break;
    case CMD_REPAIR:     netcon_open(window, L"repair", con->key); break;
    case CMD_PROPERTIES: netcon_open(window, L"properties", con->key); break;
    default: break;
    }
}

/* ------------------------------------------------------------------ the thread that follows the changes for a view */

struct monitor
{
    LONG refs;               /* the folder and the thread */
    HANDLE stop;
    HMODULE module;
    LPITEMIDLIST folder;
    NETCON *items;
    int count;
};

static void monitor_release(struct monitor *monitor)
{
    if (InterlockedDecrement(&monitor->refs)) return;
    CloseHandle(monitor->stop);
    ILFree(monitor->folder);
    free(monitor->items);
    free(monitor);
}

static void notify_view(const struct monitor *monitor, LONG event, const NETCON *con)
{
    LPITEMIDLIST item = make_item(con), full = item ? ILCombine(monitor->folder, item) : NULL;

    if (full) SHChangeNotify(event, SHCNF_IDLIST, full, event == SHCNE_RENAMEITEM ? full : NULL);
    ILFree(full);
    ILFree(item);
}

static void monitor_update(struct monitor *monitor)
{
    NETCON *list = calloc(NETCON_MAX, sizeof(*list));
    int count, i, j;

    if (!list) return;
    count = netcon_list(list, NETCON_MAX);
    /* they change all the time and are not shown in the folder */
    for (i = 0; i < count; i++) list[i].signal = list[i].speed_mbps = 0;
    for (i = 0; i < monitor->count; i++)
    {
        for (j = 0; j < count; j++) if (!wcscmp(monitor->items[i].key, list[j].key)) break;
        if (j == count) notify_view(monitor, SHCNE_DELETE, &monitor->items[i]);
    }
    for (i = 0; i < count; i++)
    {
        for (j = 0; j < monitor->count; j++) if (!wcscmp(monitor->items[j].key, list[i].key)) break;
        /* the view passes over an item it has already */
        if (j == monitor->count) notify_view(monitor, SHCNE_CREATE, &list[i]);
        /* and takes the new item of a "renamed" one, with its state, in the place of the old */
        else if (memcmp(&monitor->items[j], &list[i], sizeof(*list))) notify_view(monitor, SHCNE_RENAMEITEM, &list[i]);
    }
    free(monitor->items);
    monitor->items = list;
    monitor->count = count;
}

static LRESULT CALLBACK monitor_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_NETCON_CHANGED)
    {
        SetTimer(hwnd, 1, 300, NULL);   /* one change makes many signals */
        return 0;
    }
    if (msg == WM_TIMER)
    {
        KillTimer(hwnd, 1);
        monitor_update((struct monitor *)GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static DWORD WINAPI monitor_thread(void *arg)
{
    struct monitor *monitor = arg;
    WNDCLASSW wc = { .lpfnWndProc = monitor_proc, .hInstance = netshell_module(), .lpszClassName = NETMON_CLASS_NAME };
    HMODULE module = monitor->module;
    HWND hwnd;
    MSG msg;

    RegisterClassW(&wc);
    /* a top-level window, for netcon_changed to find */
    if ((hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, NETMON_CLASS_NAME, NULL, WS_POPUP, 0, 0, 0, 0, NULL, NULL, netshell_module(), NULL)))
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)monitor);
        WexHostSubscribe(hwnd, WM_NETCON_CHANGED, WEX_HOST_CHANGE_NETWORK);
        monitor_update(monitor);
        for (;;)
        {
            DWORD wait;

            if (WaitForSingleObject(monitor->stop, 0) == WAIT_OBJECT_0) break;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            {
                if (msg.message == WM_QUIT) goto stop_loop;
                DispatchMessageW(&msg);
            }
            wait = MsgWaitForMultipleObjects(1, &monitor->stop, FALSE, INFINITE, QS_ALLINPUT);
            if (wait == WAIT_OBJECT_0 || wait == WAIT_FAILED) break;
        }
stop_loop:
        WexHostUnsubscribe(hwnd);
        DestroyWindow(hwnd);
    }
    monitor_release(monitor);
    InterlockedDecrement(&module_objects);
    FreeLibraryAndExitThread(module, 0);
}

static struct monitor *monitor_start(LPCITEMIDLIST folder)
{
    struct monitor *monitor = calloc(1, sizeof(*monitor));
    HANDLE thread;

    if (!monitor) return NULL;
    monitor->refs = 2;
    monitor->folder = ILClone(folder);
    monitor->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (monitor->folder && monitor->stop &&
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (const WCHAR *)monitor_start, &monitor->module))
    {
        InterlockedIncrement(&module_objects);
        if ((thread = CreateThread(NULL, 0, monitor_thread, monitor, 0, NULL)))
        {
            CloseHandle(thread);
            return monitor;
        }
        InterlockedDecrement(&module_objects);
        FreeLibrary(monitor->module);
    }
    monitor->refs = 1;
    monitor_release(monitor);
    return NULL;
}

/* The thread is not waited for: it may just be telling the view, in this thread, of a change. */
static void monitor_stop(struct monitor *monitor)
{
    if (!monitor) return;
    SetEvent(monitor->stop);
    monitor_release(monitor);
}

/* ------------------------------------------------------------------ the enumerator */

struct item_enum
{
    IEnumIDList IEnumIDList_iface;
    LONG refs;
    int count, pos;
    NETCON list[NETCON_MAX];
};

static struct item_enum *impl_from_IEnumIDList(IEnumIDList *iface)
{
    return CONTAINING_RECORD(iface, struct item_enum, IEnumIDList_iface);
}

static HRESULT WINAPI enum_QueryInterface(IEnumIDList *iface, REFIID iid, void **out)
{
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IEnumIDList)) return E_NOINTERFACE;
    *out = iface;
    IEnumIDList_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI enum_AddRef(IEnumIDList *iface)
{
    return InterlockedIncrement(&impl_from_IEnumIDList(iface)->refs);
}

static ULONG WINAPI enum_Release(IEnumIDList *iface)
{
    ULONG refs = InterlockedDecrement(&impl_from_IEnumIDList(iface)->refs);

    if (!refs)
    {
        free(impl_from_IEnumIDList(iface));
        InterlockedDecrement(&module_objects);
    }
    return refs;
}

static HRESULT WINAPI enum_Next(IEnumIDList *iface, ULONG count, LPITEMIDLIST *items, ULONG *fetched)
{
    struct item_enum *items_enum = impl_from_IEnumIDList(iface);
    ULONG n = 0;

    while (n < count && items_enum->pos < items_enum->count)
    {
        if (!(items[n] = make_item(&items_enum->list[items_enum->pos++])))
        {
            while (n) ILFree(items[--n]);
            if (fetched) *fetched = 0;
            return E_OUTOFMEMORY;
        }
        n++;
    }
    if (fetched) *fetched = n;
    return n == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI enum_Skip(IEnumIDList *iface, ULONG count)
{
    struct item_enum *items_enum = impl_from_IEnumIDList(iface);

    if (count > (ULONG)(items_enum->count - items_enum->pos))
    {
        items_enum->pos = items_enum->count;
        return S_FALSE;
    }
    items_enum->pos += count;
    return S_OK;
}

static HRESULT WINAPI enum_Reset(IEnumIDList *iface)
{
    impl_from_IEnumIDList(iface)->pos = 0;
    return S_OK;
}

static HRESULT WINAPI enum_Clone(IEnumIDList *iface, IEnumIDList **out)
{
    *out = NULL;
    return E_NOTIMPL;
}

static const IEnumIDListVtbl enum_vtbl =
{
    enum_QueryInterface, enum_AddRef, enum_Release, enum_Next, enum_Skip, enum_Reset, enum_Clone
};

/* ------------------------------------------------------------------ the icon of an item */

struct item_icon
{
    IExtractIconW IExtractIconW_iface;
    LONG refs;
    int icon;
};

static struct item_icon *impl_from_IExtractIconW(IExtractIconW *iface)
{
    return CONTAINING_RECORD(iface, struct item_icon, IExtractIconW_iface);
}

static HRESULT WINAPI icon_QueryInterface(IExtractIconW *iface, REFIID iid, void **out)
{
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IExtractIconW)) return E_NOINTERFACE;
    *out = iface;
    IExtractIconW_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI icon_AddRef(IExtractIconW *iface)
{
    return InterlockedIncrement(&impl_from_IExtractIconW(iface)->refs);
}

static ULONG WINAPI icon_Release(IExtractIconW *iface)
{
    ULONG refs = InterlockedDecrement(&impl_from_IExtractIconW(iface)->refs);

    if (!refs)
    {
        free(impl_from_IExtractIconW(iface));
        InterlockedDecrement(&module_objects);
    }
    return refs;
}

static HRESULT WINAPI icon_GetIconLocation(IExtractIconW *iface, UINT flags, WCHAR *file, UINT count, int *index, UINT *out_flags)
{
    if (!WexResIconPath(file, count)) return E_FAIL;
    *index = -impl_from_IExtractIconW(iface)->icon;
    *out_flags = 0;
    return S_OK;
}

static HRESULT WINAPI icon_Extract(IExtractIconW *iface, const WCHAR *file, UINT index, HICON *big_icon, HICON *small_icon, UINT size)
{
    return S_FALSE;   /* the caller loads it from the file */
}

static const IExtractIconWVtbl icon_vtbl =
{
    icon_QueryInterface, icon_AddRef, icon_Release, icon_GetIconLocation, icon_Extract
};

static int connection_icon(const NETCON *con)
{
    if (con->type == WEX_NET_WIFI) return con->state == WEX_NET_STATE_DISABLED ? IDI_NET_SIG0 : IDI_NET_WIRELESS;
    if (con->state == WEX_NET_STATE_DISABLED) return IDI_NET_BLANK;
    if (con->limited || con->state == WEX_NET_STATE_UNPLUGGED || con->state == WEX_NET_STATE_DISCONNECTED) return IDI_NET_DISCONNECT;
    return IDI_NET_LAN;
}

static HRESULT icon_create(const NETCON *con, REFIID iid, void **out)
{
    struct item_icon *icon = calloc(1, sizeof(*icon));
    HRESULT hr;

    if (!icon) return E_OUTOFMEMORY;
    icon->IExtractIconW_iface.lpVtbl = &icon_vtbl;
    icon->refs = 1;
    icon->icon = connection_icon(con);
    InterlockedIncrement(&module_objects);
    hr = IExtractIconW_QueryInterface(&icon->IExtractIconW_iface, iid, out);
    IExtractIconW_Release(&icon->IExtractIconW_iface);
    return hr;
}

/* ------------------------------------------------------------------ the menu of an item */

struct item_menu
{
    IContextMenu IContextMenu_iface;
    LONG refs;
    UINT count;          /* items selected: with several all is gray */
    NETCON con;
};

static struct item_menu *impl_from_IContextMenu(IContextMenu *iface)
{
    return CONTAINING_RECORD(iface, struct item_menu, IContextMenu_iface);
}

static HRESULT WINAPI menu_QueryInterface(IContextMenu *iface, REFIID iid, void **out)
{
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, &IID_IContextMenu)) return E_NOINTERFACE;
    *out = iface;
    IContextMenu_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI menu_AddRef(IContextMenu *iface)
{
    return InterlockedIncrement(&impl_from_IContextMenu(iface)->refs);
}

static ULONG WINAPI menu_Release(IContextMenu *iface)
{
    ULONG refs = InterlockedDecrement(&impl_from_IContextMenu(iface)->refs);

    if (!refs)
    {
        free(impl_from_IContextMenu(iface));
        InterlockedDecrement(&module_objects);
    }
    return refs;
}

static HRESULT WINAPI menu_QueryContextMenu(IContextMenu *iface, HMENU hmenu, UINT index, UINT first, UINT last, UINT flags)
{
    struct item_menu *menu = impl_from_IContextMenu(iface);
    const NETCON *con = &menu->con;
    enum command wanted = default_command(con);
    const struct { int command; const WCHAR *text; } lines[] =
    {
        { CMD_SWITCH, con->type == WEX_NET_VPN ? (netcon_is_on(con) ? L"Disc&onnect" : L"C&onnect") :
                      (netcon_is_on(con) ? L"Disa&ble" : L"En&able") },
        { CMD_WIRELESS, L"&View Available Wireless Networks" },
        { CMD_STATUS, L"Stat&us" },
        { CMD_REPAIR, L"Re&pair" },
        { -1, NULL },
        { CMD_BRIDGE, L"Brid&ge Connections" },
        { -1, NULL },
        { CMD_LINK, L"Create &Shortcut" },
        { CMD_DELETE, L"&Delete" },
        { CMD_RENAME, L"Rena&me" },
        { -1, NULL },
        { CMD_PROPERTIES, L"P&roperties" }
    };
    unsigned int i;

    if (last < first || last - first + 1 < CMD_COUNT) return E_FAIL;
    for (i = 0; i < ARRAY_SIZE(lines); i++)
    {
        MENUITEMINFOW info = { sizeof(info), MIIM_FTYPE | MIIM_ID | MIIM_STATE };
        enum command command = lines[i].command;

        if (flags & CMF_DEFAULTONLY && lines[i].command != (int)wanted) continue;
        if (!lines[i].text) info.fType = MFT_SEPARATOR;
        else
        {
            if (command == CMD_WIRELESS && con->type != WEX_NET_WIFI) continue;
            if (command == CMD_RENAME && !(flags & CMF_CANRENAME)) continue;
            info.fMask |= MIIM_STRING;
            info.dwTypeData = (WCHAR *)lines[i].text;
            info.wID = first + command;
            info.fState = menu->count == 1 && command_enabled(con, command) ? MFS_ENABLED : MFS_GRAYED;
            if (command == wanted && !(flags & CMF_NODEFAULT)) info.fState |= MFS_DEFAULT;
        }
        InsertMenuItemW(hmenu, index++, TRUE, &info);
    }
    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, CMD_COUNT);
}

/* starts the editing of the item's name in the view that shows it */
static void rename_in_view(HWND hwnd, const NETCON *con)
{
    IShellBrowser *browser = (IShellBrowser *)SendMessageW(hwnd, CWM_GETISHELLBROWSER, 0, 0);
    LPITEMIDLIST item = make_item(con);
    IShellView *view;

    if (browser && item && SUCCEEDED(IShellBrowser_QueryActiveShellView(browser, &view)))
    {
        IShellView_SelectItem(view, item, SVSI_DESELECTOTHERS | SVSI_EDIT | SVSI_ENSUREVISIBLE | SVSI_FOCUSED | SVSI_SELECT);
        IShellView_Release(view);
    }
    ILFree(item);
}

static HRESULT WINAPI menu_InvokeCommand(IContextMenu *iface, CMINVOKECOMMANDINFO *info)
{
    struct item_menu *menu = impl_from_IContextMenu(iface);
    enum command command;
    WCHAR verb[32];

    if (!info || !info->lpVerb) return E_INVALIDARG;
    if (IS_INTRESOURCE(info->lpVerb))
    {
        command = LOWORD(info->lpVerb);
        if (command >= CMD_COUNT) return E_INVALIDARG;
    }
    else
    {
        if (!MultiByteToWideChar(CP_ACP, 0, info->lpVerb, -1, verb, ARRAY_SIZE(verb))) return E_INVALIDARG;
        for (command = 0; command < CMD_COUNT; command++) if (!wcsicmp(verb, command_verb(&menu->con, command))) break;
        if (command == CMD_COUNT) return E_INVALIDARG;
    }
    if (menu->count != 1) return E_FAIL;
    if (command == CMD_RENAME) rename_in_view(info->hwnd, &menu->con);
    else run_command(info->hwnd, &menu->con, command);
    return S_OK;
}

static HRESULT WINAPI menu_GetCommandString(IContextMenu *iface, UINT_PTR id, UINT type, UINT *reserved, char *name, UINT count)
{
    const WCHAR *verb;

    if (!IS_INTRESOURCE(id) || id >= CMD_COUNT || !name || !count) return E_INVALIDARG;
    verb = command_verb(&impl_from_IContextMenu(iface)->con, id);
    if (type == GCS_VERBW) lstrcpynW((WCHAR *)name, verb, count);
    else if (type == GCS_VERBA) WideCharToMultiByte(CP_ACP, 0, verb, -1, name, count, NULL, NULL);
    else return E_NOTIMPL;
    return S_OK;
}

static const IContextMenuVtbl menu_vtbl =
{
    menu_QueryInterface, menu_AddRef, menu_Release, menu_QueryContextMenu, menu_InvokeCommand, menu_GetCommandString
};

static HRESULT menu_create(const NETCON *con, UINT count, REFIID iid, void **out)
{
    struct item_menu *menu = calloc(1, sizeof(*menu));
    HRESULT hr;

    if (!menu) return E_OUTOFMEMORY;
    menu->IContextMenu_iface.lpVtbl = &menu_vtbl;
    menu->refs = 1;
    menu->con = *con;
    menu->count = count;
    InterlockedIncrement(&module_objects);
    hr = IContextMenu_QueryInterface(&menu->IContextMenu_iface, iid, out);
    IContextMenu_Release(&menu->IContextMenu_iface);
    return hr;
}

/* ------------------------------------------------------------------ the folder */

struct folder
{
    IShellFolder2 IShellFolder2_iface;
    IPersistFolder2 IPersistFolder2_iface;
    IShellExecuteHookW IShellExecuteHookW_iface;
    LONG refs;
    LPITEMIDLIST pidl;
    struct monitor *monitor;
};

static struct folder *impl_from_IShellFolder2(IShellFolder2 *iface)
{
    return CONTAINING_RECORD(iface, struct folder, IShellFolder2_iface);
}

static struct folder *impl_from_IPersistFolder2(IPersistFolder2 *iface)
{
    return CONTAINING_RECORD(iface, struct folder, IPersistFolder2_iface);
}

static struct folder *impl_from_IShellExecuteHookW(IShellExecuteHookW *iface)
{
    return CONTAINING_RECORD(iface, struct folder, IShellExecuteHookW_iface);
}

static HRESULT WINAPI folder_QueryInterface(IShellFolder2 *iface, REFIID iid, void **out)
{
    struct folder *folder = impl_from_IShellFolder2(iface);

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IShellFolder) || IsEqualGUID(iid, &IID_IShellFolder2))
        *out = &folder->IShellFolder2_iface;
    else if (IsEqualGUID(iid, &IID_IPersist) || IsEqualGUID(iid, &IID_IPersistFolder) || IsEqualGUID(iid, &IID_IPersistFolder2))
        *out = &folder->IPersistFolder2_iface;
    else if (IsEqualGUID(iid, &IID_IShellExecuteHookW))
        *out = &folder->IShellExecuteHookW_iface;
    else return E_NOINTERFACE;
    IUnknown_AddRef((IUnknown *)*out);
    return S_OK;
}

static ULONG WINAPI folder_AddRef(IShellFolder2 *iface)
{
    return InterlockedIncrement(&impl_from_IShellFolder2(iface)->refs);
}

static ULONG WINAPI folder_Release(IShellFolder2 *iface)
{
    struct folder *folder = impl_from_IShellFolder2(iface);
    ULONG refs = InterlockedDecrement(&folder->refs);

    if (!refs)
    {
        monitor_stop(folder->monitor);
        ILFree(folder->pidl);
        free(folder);
        InterlockedDecrement(&module_objects);
    }
    return refs;
}

static HRESULT WINAPI folder_ParseDisplayName(IShellFolder2 *iface, HWND hwnd, IBindCtx *ctx, WCHAR *name, ULONG *eaten,
                                              LPITEMIDLIST *out, ULONG *attributes)
{
    /* the view asks here for the full item of a changed one and takes the one it was given then, which is full */
    if (out) *out = NULL;
    return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

static HRESULT WINAPI folder_EnumObjects(IShellFolder2 *iface, HWND hwnd, DWORD flags, IEnumIDList **out)
{
    struct item_enum *items;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(items = calloc(1, sizeof(*items)))) return E_OUTOFMEMORY;
    items->IEnumIDList_iface.lpVtbl = &enum_vtbl;
    items->refs = 1;
    if (flags & SHCONTF_NONFOLDERS) items->count = netcon_list(items->list, ARRAY_SIZE(items->list));
    InterlockedIncrement(&module_objects);
    *out = &items->IEnumIDList_iface;
    return S_OK;
}

static HRESULT WINAPI folder_BindToObject(IShellFolder2 *iface, LPCITEMIDLIST pidl, IBindCtx *ctx, REFIID iid, void **out)
{
    *out = NULL;
    return E_NOTIMPL;   /* there are no folders in it */
}

static HRESULT WINAPI folder_BindToStorage(IShellFolder2 *iface, LPCITEMIDLIST pidl, IBindCtx *ctx, REFIID iid, void **out)
{
    *out = NULL;
    return E_NOTIMPL;
}

enum column { COLUMN_NAME, COLUMN_TYPE, COLUMN_STATUS, COLUMN_DEVICE, COLUMN_COUNT };

static const WCHAR *column_text(const NETCON *con, enum column column)
{
    switch (column)
    {
    case COLUMN_NAME:   return con->name;
    case COLUMN_TYPE:   return netcon_type_text(con);
    case COLUMN_STATUS: return netcon_status_text(con);
    default:            return con->device;
    }
}

static HRESULT WINAPI folder_CompareIDs(IShellFolder2 *iface, LPARAM param, LPCITEMIDLIST pidl1, LPCITEMIDLIST pidl2)
{
    enum column column = param & SHCIDS_COLUMNMASK;
    int order = 0;
    NETCON a, b;

    if (!get_item(pidl1, &a) || !get_item(pidl2, &b)) return E_INVALIDARG;
    if (wcscmp(a.key, b.key))   /* the same connection, whatever its state is now, is the same item */
    {
        if (column == COLUMN_NAME && (a.type >= WEX_NET_VPN) != (b.type >= WEX_NET_VPN)) order = a.type < b.type ? -1 : 1;
        if (!order && column < COLUMN_COUNT) order = wcsicmp(column_text(&a, column), column_text(&b, column));
        if (!order) order = wcsicmp(a.name, b.name);
        if (!order) order = wcscmp(a.key, b.key);
    }
    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, (WORD)(order < 0 ? -1 : order > 0 ? 1 : 0));
}

static HRESULT WINAPI folder_CreateViewObject(IShellFolder2 *iface, HWND hwnd, REFIID iid, void **out)
{
    struct folder *folder = impl_from_IShellFolder2(iface);
    SFV_CREATE create = { sizeof(create), (IShellFolder *)iface };
    IShellView *view;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualGUID(iid, &IID_IShellView)) return E_NOINTERFACE;
    if (FAILED(hr = SHCreateShellFolderView(&create, &view))) return hr;
    hr = IShellView_QueryInterface(view, iid, out);
    IShellView_Release(view);
    if (SUCCEEDED(hr) && folder->pidl && !folder->monitor) folder->monitor = monitor_start(folder->pidl);
    return hr;
}

static HRESULT WINAPI folder_GetAttributesOf(IShellFolder2 *iface, UINT count, LPCITEMIDLIST *items, SFGAOF *attributes)
{
    SFGAOF allowed = SFGAO_CANRENAME | SFGAO_HASPROPSHEET;
    NETCON con;
    UINT i;

    if (!attributes || (count && !items)) return E_INVALIDARG;
    if (!count) allowed = SFGAO_FOLDER | SFGAO_CANLINK;
    for (i = 0; i < count; i++) if (!get_item(items[i], &con)) allowed = 0;
    *attributes &= allowed;
    return S_OK;
}

static HRESULT WINAPI folder_GetUIObjectOf(IShellFolder2 *iface, HWND hwnd, UINT count, LPCITEMIDLIST *items, REFIID iid,
                                           UINT *reserved, void **out)
{
    struct folder *folder = impl_from_IShellFolder2(iface);
    NETCON con;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!count || !items || !get_item(items[0], &con)) return E_INVALIDARG;
    if (IsEqualGUID(iid, &IID_IContextMenu)) return menu_create(&con, count, iid, out);
    if (IsEqualGUID(iid, &IID_IExtractIconW) && count == 1) return icon_create(&con, iid, out);
    if (IsEqualGUID(iid, &IID_IDataObject) && folder->pidl)
        return create_data_object(folder->pidl, count, items, (IDataObject **)out);
    return E_NOINTERFACE;
}

static HRESULT set_strret(STRRET *str, const WCHAR *text)
{
    str->uType = STRRET_WSTR;
    return SHStrDupW(text, &str->pOleStr);
}

static HRESULT WINAPI folder_GetDisplayNameOf(IShellFolder2 *iface, LPCITEMIDLIST pidl, DWORD flags, STRRET *str)
{
    WCHAR text[128];
    NETCON con;

    if (!str) return E_INVALIDARG;
    if (!pidl || !pidl->mkid.cb)
        return set_strret(str, flags & SHGDN_FORPARSING ? L"::{7007ACC7-3202-11D1-AAD2-00805FC1270E}" : L"Network Connections");
    if (!get_item(pidl, &con)) return E_INVALIDARG;
    if (!(flags & SHGDN_FORPARSING)) return set_strret(str, con.name);
    if (flags & SHGDN_INFOLDER) return set_strret(str, con.key);
    swprintf(text, ARRAY_SIZE(text), L"::{7007ACC7-3202-11D1-AAD2-00805FC1270E}\\%ls", con.key);
    return set_strret(str, text);
}

static HRESULT WINAPI folder_SetNameOf(IShellFolder2 *iface, HWND hwnd, LPCITEMIDLIST pidl, const WCHAR *name, DWORD flags,
                                       LPITEMIDLIST *out)
{
    HWND owner = hwnd ? hwnd : GetActiveWindow();
    WCHAR text[128];
    NETCON con;
    size_t len;

    if (out) *out = NULL;
    if (!name || !get_item(pidl, &con)) return E_INVALIDARG;
    while (*name == ' ') name++;
    lstrcpynW(text, name, ARRAY_SIZE(text));
    for (len = wcslen(text); len && text[len - 1] == ' '; ) text[--len] = 0;
    if (!NcIsValidConnectionName(text))
    {
        MessageBoxW(owner, L"A connection needs a name, and these characters cannot be used in it:\n\\ / : * ? \" < > |",
                    L"Network Connections", MB_OK | MB_ICONERROR);
        return E_INVALIDARG;
    }
    if (wcscmp(text, con.name) && !netcon_rename(owner, &con, text)) return E_FAIL;
    lstrcpyW(con.name, text);
    if (out && !(*out = make_item(&con))) return E_OUTOFMEMORY;
    return S_OK;
}

static HRESULT WINAPI folder_GetDefaultSearchGUID(IShellFolder2 *iface, GUID *guid)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI folder_EnumSearches(IShellFolder2 *iface, IEnumExtraSearch **out)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI folder_GetDefaultColumn(IShellFolder2 *iface, DWORD reserved, ULONG *sort, ULONG *display)
{
    if (sort) *sort = COLUMN_NAME;
    if (display) *display = COLUMN_NAME;
    return S_OK;
}

static HRESULT WINAPI folder_GetDefaultColumnState(IShellFolder2 *iface, UINT column, SHCOLSTATEF *state)
{
    if (column >= COLUMN_COUNT) return E_INVALIDARG;
    *state = SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT;
    return S_OK;
}

static HRESULT WINAPI folder_GetDetailsEx(IShellFolder2 *iface, LPCITEMIDLIST pidl, const SHCOLUMNID *id, VARIANT *value)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI folder_GetDetailsOf(IShellFolder2 *iface, LPCITEMIDLIST pidl, UINT column, SHELLDETAILS *details)
{
    static const struct { const WCHAR *title; int width; } columns[COLUMN_COUNT] =
        { { L"Name", 28 }, { L"Type", 24 }, { L"Status", 22 }, { L"Device Name", 36 } };
    NETCON con;

    if (!details || column >= COLUMN_COUNT) return E_INVALIDARG;
    details->fmt = LVCFMT_LEFT;
    details->cxChar = columns[column].width;
    if (!pidl) return set_strret(&details->str, columns[column].title);
    if (!get_item(pidl, &con)) return E_INVALIDARG;
    return set_strret(&details->str, column_text(&con, column));
}

static HRESULT WINAPI folder_MapColumnToSCID(IShellFolder2 *iface, UINT column, SHCOLUMNID *id)
{
    return E_NOTIMPL;
}

static const IShellFolder2Vtbl folder_vtbl =
{
    folder_QueryInterface, folder_AddRef, folder_Release,
    folder_ParseDisplayName, folder_EnumObjects, folder_BindToObject, folder_BindToStorage, folder_CompareIDs,
    folder_CreateViewObject, folder_GetAttributesOf, folder_GetUIObjectOf, folder_GetDisplayNameOf, folder_SetNameOf,
    folder_GetDefaultSearchGUID, folder_EnumSearches, folder_GetDefaultColumn, folder_GetDefaultColumnState,
    folder_GetDetailsEx, folder_GetDetailsOf, folder_MapColumnToSCID
};

static HRESULT WINAPI persist_QueryInterface(IPersistFolder2 *iface, REFIID iid, void **out)
{
    return IShellFolder2_QueryInterface(&impl_from_IPersistFolder2(iface)->IShellFolder2_iface, iid, out);
}

static ULONG WINAPI persist_AddRef(IPersistFolder2 *iface)
{
    return IShellFolder2_AddRef(&impl_from_IPersistFolder2(iface)->IShellFolder2_iface);
}

static ULONG WINAPI persist_Release(IPersistFolder2 *iface)
{
    return IShellFolder2_Release(&impl_from_IPersistFolder2(iface)->IShellFolder2_iface);
}

static HRESULT WINAPI persist_GetClassID(IPersistFolder2 *iface, CLSID *clsid)
{
    if (!clsid) return E_POINTER;
    *clsid = CLSID_NetworkConnections;
    return S_OK;
}

static HRESULT WINAPI persist_Initialize(IPersistFolder2 *iface, LPCITEMIDLIST pidl)
{
    struct folder *folder = impl_from_IPersistFolder2(iface);

    ILFree(folder->pidl);
    folder->pidl = ILClone(pidl);
    return folder->pidl ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI persist_GetCurFolder(IPersistFolder2 *iface, LPITEMIDLIST *out)
{
    struct folder *folder = impl_from_IPersistFolder2(iface);

    if (!out) return E_POINTER;
    *out = folder->pidl ? ILClone(folder->pidl) : NULL;
    return *out ? S_OK : S_FALSE;
}

static const IPersistFolder2Vtbl persist_vtbl =
{
    persist_QueryInterface, persist_AddRef, persist_Release, persist_GetClassID, persist_Initialize, persist_GetCurFolder
};

static HRESULT WINAPI execute_QueryInterface(IShellExecuteHookW *iface, REFIID iid, void **out)
{
    return IShellFolder2_QueryInterface(&impl_from_IShellExecuteHookW(iface)->IShellFolder2_iface, iid, out);
}

static ULONG WINAPI execute_AddRef(IShellExecuteHookW *iface)
{
    return IShellFolder2_AddRef(&impl_from_IShellExecuteHookW(iface)->IShellFolder2_iface);
}

static ULONG WINAPI execute_Release(IShellExecuteHookW *iface)
{
    return IShellFolder2_Release(&impl_from_IShellExecuteHookW(iface)->IShellFolder2_iface);
}

/* a double click or Enter: the view has ShellExecuteEx open the item, which asks the folder */
static HRESULT WINAPI execute_Execute(IShellExecuteHookW *iface, SHELLEXECUTEINFOW *info)
{
    enum command command;
    NETCON con;

    if (!info || !info->lpIDList || !get_item(ILFindLastID(info->lpIDList), &con)) return S_FALSE;
    command = default_command(&con);
    if (info->lpVerb && !IS_INTRESOURCE(info->lpVerb) && info->lpVerb[0] && wcsicmp(info->lpVerb, L"open"))
    {
        for (command = 0; command < CMD_COUNT; command++) if (!wcsicmp(info->lpVerb, command_verb(&con, command))) break;
        if (command == CMD_COUNT || command == CMD_RENAME) return S_FALSE;
    }
    run_command(info->hwnd ? info->hwnd : GetActiveWindow(), &con, command);
    return S_OK;
}

static const IShellExecuteHookWVtbl execute_vtbl =
{
    execute_QueryInterface, execute_AddRef, execute_Release, execute_Execute
};

HRESULT netfolder_create(REFIID iid, void **out)
{
    struct folder *folder = calloc(1, sizeof(*folder));
    HRESULT hr;

    if (!folder) return E_OUTOFMEMORY;
    folder->IShellFolder2_iface.lpVtbl = &folder_vtbl;
    folder->IPersistFolder2_iface.lpVtbl = &persist_vtbl;
    folder->IShellExecuteHookW_iface.lpVtbl = &execute_vtbl;
    folder->refs = 1;
    InterlockedIncrement(&module_objects);
    hr = IShellFolder2_QueryInterface(&folder->IShellFolder2_iface, iid, out);
    IShellFolder2_Release(&folder->IShellFolder2_iface);
    return hr;
}
