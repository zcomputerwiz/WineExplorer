/*
 * explorer.exe
 *
 * Copyright 2004 CodeWeavers, Mike Hearn
 * Copyright 2005,2006 CodeWeavers, Aric Stewart
 * Copyright 2011 Jay Yang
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

#define COBJMACROS

/* must precede every other header so the GUIDs used across explorer get defined here */
#include <initguid.h>
#include "wine/debug.h"
#include "module.h"
#include "wextheme.h"
#include "resource.h"
#include "browser.h"
#include "wexbrowse.h"
#include "search_dispatch.h"
#include "wexres.h"
#include "wexshellpolicy.h"

#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <commoncontrols.h>
#include <commctrl.h>
#include <dbt.h>

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

#define EXPLORER_INFO_INDEX 0

#define DEFAULT_WIDTH 640
#define DEFAULT_HEIGHT 480
static int default_width;
static int default_height;



typedef struct parametersTAG {
    BOOL    explorer_mode;
    WCHAR   root[MAX_PATH];
    WCHAR   selection[MAX_PATH];
} parameters_struct;

static void variant_from_pidl(VARIANT *var, const ITEMIDLIST *pidl)
{
    V_VT(var) = VT_ARRAY | VT_UI1;
    V_ARRAY(var) = SafeArrayCreateVector(VT_UI1, 0, ILGetSize(pidl));
    memcpy(V_ARRAY(var)->pvData, pidl, ILGetSize(pidl));
}

typedef struct
{
    IExplorerBrowserEvents IExplorerBrowserEvents_iface;
    explorer_info* info;
    LONG ref;
} IExplorerBrowserEventsImpl;

static IExplorerBrowserEventsImpl *impl_from_IExplorerBrowserEvents(IExplorerBrowserEvents *iface)
{
    return CONTAINING_RECORD(iface, IExplorerBrowserEventsImpl, IExplorerBrowserEvents_iface);
}

/* Network Connections beside its items: the shell's menu for this is one of files (New, Paste, Properties), of which nothing
 * works here. FALSE: the pointer is at an item, which has a menu of its own. */
static BOOL network_background_menu(explorer_info *info, LPARAM pos)
{
    HWND list = FindWindowExW(info->view_window, NULL, L"SysListView32", NULL);
    HMENU menu;
    UINT command;
    POINT pt = { (short)LOWORD(pos), (short)HIWORD(pos) };

    if (!list) return FALSE;
    if (pos == -1)
    {
        if (SendMessageW(list, LVM_GETSELECTEDCOUNT, 0, 0)) return FALSE;
        GetCursorPos(&pt);
    }
    else
    {
        LVHITTESTINFO ht = {0};

        ht.pt = pt;
        ScreenToClient(list, &ht.pt);
        if (SendMessageW(list, LVM_HITTEST, 0, (LPARAM)&ht) >= 0) return FALSE;
    }
    menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_VIEW_REFRESH, L"R&efresh");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"&New Connection...");   /* no wizard: see StartNCW in netshell.dll */
    command = TrackPopupMenu(menu, TPM_RETURNCMD, pt.x, pt.y, 0, info->main_window, NULL);
    DestroyMenu(menu);
    if (command) browser_command(info, command);
    return TRUE;
}

struct connection_order { IShellFolder *folder; int column; BOOL down; };

static int CALLBACK compare_connections(LPARAM a, LPARAM b, LPARAM data)
{
    const struct connection_order *sort = (const struct connection_order *)data;
    HRESULT hr = IShellFolder_CompareIDs(sort->folder, sort->column, (LPCITEMIDLIST)a, (LPCITEMIDLIST)b);
    int order = SUCCEEDED(hr) ? (short)HRESULT_CODE(hr) : 0;

    return sort->down ? -order : order;
}

/* A click on a column's title: the shell view sorts by a file's type, size and date, which connections do not have. */
static void sort_connections(explorer_info *info, HWND list, int column)
{
    struct connection_order sort = { NULL, column };
    IFolderView *view;

    sort.down = info->network_sort == column + 1;
    info->network_sort = sort.down ? 0 : column + 1;
    if (FAILED(IExplorerBrowser_GetCurrentView(info->browser, &IID_IFolderView, (void **)&view))) return;
    if (SUCCEEDED(IFolderView_GetFolder(view, &IID_IShellFolder, (void **)&sort.folder)))
    {
        SendMessageW(list, LVM_SORTITEMS, (WPARAM)&sort, (LPARAM)compare_connections);
        IShellFolder_Release(sort.folder);
    }
    IFolderView_Release(view);
}

/* The shell view owns the list and consumes its notifications. Observe them
 * without changing how the view handles selection, enumeration or refresh. */
static LRESULT CALLBACK view_notify_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                         UINT_PTR id, DWORD_PTR data)
{
    explorer_info *info = (explorer_info *)data;

    /* Group Policy "Remove the shortcut menu of folders": the view shows none, by the mouse or by the keyboard. It
     * is read when the menu is asked for, so that a refresh that applies the policy counts at once. */
    if (msg == WM_CONTEXTMENU && wex_shell_restricted(L"NoViewContextMenu")) return 0;
    if (msg == WM_CONTEXTMENU && is_network_connections(info->pidl) && network_background_menu(info, lparam)) return 0;
    if (msg == WM_COMMAND)
    {
        LRESULT ret = DefSubclassProc(hwnd, msg, wparam, lparam);
        /* the view's own menu can change the view; a command can also have closed the window */
        if (IsWindow(hwnd) && info->view_window == hwnd) browser_view_command_done(info);
        return ret;
    }
    if (msg == WM_NOTIFY)
    {
        NMHDR *nm = (NMHDR *)lparam;
        switch (nm->code)
        {
        case LVN_ITEMCHANGED:
        case LVN_ODSTATECHANGED:
        case LVN_INSERTITEM:
        case LVN_DELETEITEM:
        case LVN_DELETEALLITEMS:
            browser_queue_update(info);
            break;
        case LVN_COLUMNCLICK:
            if (!is_network_connections(info->pidl)) break;
            sort_connections(info, nm->hwndFrom, ((NMLISTVIEW *)nm)->iSubItem);
            return 0;
        }
    }
    else if (msg == WM_NCDESTROY)
    {
        RemoveWindowSubclass(hwnd, view_notify_proc, id);
        if (info->view_window == hwnd) info->view_window = NULL;
    }
    return DefSubclassProc(hwnd, msg, wparam, lparam);
}

/* The files get the keyboard; the Search Results when they are shown in place of the files. The folder is behind them then, a
 * window without room but not hidden, and must not have it: Delete would act on files that nobody sees */
void browser_focus_files(explorer_info *info)
{
    if (search_ui_results_visible(info->search)) search_ui_focus(info->search);
    else if (categories_take_focus(info)) return;     /* Control Panel's page is over its icons */
    else if (info->view_window && IsWindowVisible(info->view_window)) SetFocus(info->view_window);
}

/* Whether hwnd is a control of this window that the user can see. A window that only holds controls is none: it gets the keyboard
 * when the control in it that had it is destroyed, as in the Search Companion */
static BOOL can_have_focus(explorer_info *info, HWND hwnd)
{
    if (!hwnd || !IsChild(info->main_window, hwnd) || !IsWindowVisible(hwnd)) return FALSE;
    if (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_CONTROLPARENT) return FALSE;
    return (!search_ui_results_visible(info->search) && !categories_visible(info)) ||
           (hwnd != info->view_window && !IsChild(info->view_window, hwnd));
}

/* The window itself has no use for the keyboard: the control that had it last gets it back, or else the files */
static void give_focus(explorer_info *info)
{
    if (can_have_focus(info, info->last_focus) && IsWindowEnabled(info->last_focus)) SetFocus(info->last_focus);
    else browser_focus_files(info);
}

/* To be called when a control may have gone that had the keyboard: the files of the folder before, the search or a part of it.
 * Not when another window is active: SetFocus() would bring this one to the front */
void browser_check_focus(explorer_info *info)
{
    if (GetActiveWindow() == info->main_window && !can_have_focus(info, GetFocus())) browser_focus_files(info);
}

static void watch_view(explorer_info *info, IShellView *view)
{
    HWND hwnd;

    if (FAILED(IShellView_GetWindow(view, &hwnd)) || !hwnd) return;
    if (info->view_window && info->view_window != hwnd)
        RemoveWindowSubclass(info->view_window, view_notify_proc, 1);
    info->view_window = SetWindowSubclass(hwnd, view_notify_proc, 1, (DWORD_PTR)info) ? hwnd : NULL;
    browser_check_focus(info);
    browser_queue_update(info);
}

static void watch_folder(explorer_info *info)
{
    SHChangeNotifyEntry entry = { info->pidl, FALSE };
    IShellView *view;

    if (info->folder_notify) SHChangeNotifyDeregister(info->folder_notify);
    info->folder_notify = SHChangeNotifyRegister(info->main_window,
        SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
        SHCNE_ALLEVENTS, WM_BROWSER_FOLDER_CHANGED, 1, &entry);
    if (!info->folder_notify) WARN("Could not watch folder changes\n");
    if (SUCCEEDED(IExplorerBrowser_GetCurrentView(info->browser, &IID_IShellView, (void **)&view)))
    {
        watch_view(info, view);
        IShellView_Release(view);
    }
}

static HRESULT WINAPI IExplorerBrowserEventsImpl_fnQueryInterface(IExplorerBrowserEvents *iface, REFIID riid, void **ppvObject)
{
    return E_NOINTERFACE;
}

static ULONG WINAPI IExplorerBrowserEventsImpl_fnAddRef(IExplorerBrowserEvents *iface)
{
    IExplorerBrowserEventsImpl *This = impl_from_IExplorerBrowserEvents(iface);
    return InterlockedIncrement(&This->ref);
}

static ULONG WINAPI IExplorerBrowserEventsImpl_fnRelease(IExplorerBrowserEvents *iface)
{
    IExplorerBrowserEventsImpl *This = impl_from_IExplorerBrowserEvents(iface);
    ULONG ref = InterlockedDecrement(&This->ref);
    if(!ref) free(This);
    return ref;
}

static BOOL create_combobox_item(IShellFolder *folder, LPCITEMIDLIST child_pidl, IImageList *icon_list, COMBOBOXEXITEMW *item)
{
    STRRET strret;
    HRESULT hres;
    PIDLIST_ABSOLUTE parent_pidl, pidl;
    SHFILEINFOW info;
    IImageList *list;

    strret.uType=STRRET_WSTR;
    hres = IShellFolder_GetDisplayNameOf( folder, child_pidl, SHGDN_FORADDRESSBAR, &strret );
    if(SUCCEEDED(hres))
        hres = StrRetToStrW(&strret, child_pidl, &item->pszText);
    if(FAILED(hres))
    {
        WARN( "Could not get name for pidl\n" );
        return FALSE;
    }

    item->mask &= ~CBEIF_IMAGE;
    hres = SHGetIDListFromObject( (IUnknown *)folder, &parent_pidl );
    if (FAILED(hres)) return FALSE;

    pidl = ILCombine( parent_pidl, child_pidl );
    if (pidl)
    {
        list = (IImageList *)SHGetFileInfoW( (WCHAR *)pidl, 0, &info, sizeof(info),
                                             SHGFI_PIDL | SHGFI_SMALLICON | SHGFI_SYSICONINDEX );
        if (list)
        {
            IImageList_Release( list );
            item->iImage = info.iIcon;
            item->mask |= CBEIF_IMAGE;
        }
        ILFree( pidl );
    }
    ILFree( parent_pidl );

    return TRUE;
}

static void update_path_box(explorer_info *info)
{
    COMBOBOXEXITEMW item = {0};
    COMBOBOXEXITEMW main_item = {0};
    IShellFolder *desktop;
    IPersistFolder2 *persist;
    LPITEMIDLIST desktop_pidl;
    IEnumIDList *ids;

    SendMessageW(info->path_box,CB_RESETCONTENT,0,0);
    SHGetDesktopFolder(&desktop);
    IShellFolder_QueryInterface(desktop,&IID_IPersistFolder2,(void**)&persist);
    IPersistFolder2_GetCurFolder(persist,&desktop_pidl);
    IPersistFolder2_Release(persist);
    persist = NULL;
    /*Add Desktop*/
    item.iItem = -1;
    item.mask = CBEIF_TEXT | CBEIF_INDENT | CBEIF_LPARAM;
    item.iIndent = 0;
    create_combobox_item(desktop,desktop_pidl,info->icon_list,&item);
    item.lParam = (LPARAM)desktop_pidl;
    SendMessageW(info->path_box,CBEM_INSERTITEMW,0,(LPARAM)&item);
    if(ILIsEqual(info->pidl,desktop_pidl))
        main_item = item;
    else
        CoTaskMemFree(item.pszText);
    /*Add all direct subfolders of Desktop*/
    if(SUCCEEDED(IShellFolder_EnumObjects(desktop,NULL,SHCONTF_FOLDERS,&ids))
       && ids!=NULL)
    {
        LPITEMIDLIST curr_pidl=NULL;
        HRESULT hres;

        item.iIndent = 1;
        while(1)
        {
            ILFree(curr_pidl);
            curr_pidl=NULL;
            hres = IEnumIDList_Next(ids,1,&curr_pidl,NULL);
            if(FAILED(hres) || hres == S_FALSE)
                break;
            if (!create_combobox_item( desktop, curr_pidl, info->icon_list, &item ))
                WARN( "Could not create a combobox item\n" );
            else
            {
                LPITEMIDLIST full_pidl = ILCombine(desktop_pidl,curr_pidl);
                item.lParam = (LPARAM)full_pidl;
                SendMessageW(info->path_box,CBEM_INSERTITEMW,0,(LPARAM)&item);
                if(ILIsEqual(full_pidl,info->pidl))
                    main_item = item;
                else if(ILIsParent(full_pidl,info->pidl,FALSE))
                {
                    /*add all parents of the pidl passed in*/
                    LPITEMIDLIST next_pidl = ILFindChild(full_pidl,info->pidl);
                    IShellFolder *curr_folder = NULL, *temp;
                    hres = IShellFolder_BindToObject(desktop,curr_pidl,NULL,
                                                     &IID_IShellFolder,
                                                     (void**)&curr_folder);
                    if (FAILED(hres)) WARN( "Could not get an IShellFolder\n" );
                    while(!ILIsEmpty(next_pidl))
                    {
                        LPITEMIDLIST first = ILCloneFirst(next_pidl);
                        CoTaskMemFree(item.pszText);
                        item.pszText = NULL;
                        if(!create_combobox_item(curr_folder,first,
                                                 info->icon_list,&item))
                        {
                            WARN( "Could not create a combobox item\n" );
                            break;
                        }
                        ++item.iIndent;
                        full_pidl = ILCombine(full_pidl,first);
                        item.lParam = (LPARAM)full_pidl;
                        SendMessageW(info->path_box,CBEM_INSERTITEMW,0,(LPARAM)&item);
                        temp=NULL;
                        hres = IShellFolder_BindToObject(curr_folder,first,NULL,
                                                         &IID_IShellFolder,
                                                         (void**)&temp);
                        if(FAILED(hres))
                        {
                            WARN( "Could not get an IShellFolder\n" );
                            break;
                        }
                        IShellFolder_Release(curr_folder);
                        curr_folder = temp;

                        ILFree(first);
                        next_pidl = ILGetNext(next_pidl);
                    }
                    memcpy(&main_item,&item,sizeof(item));
                    if(curr_folder)
                        IShellFolder_Release(curr_folder);
                    item.iIndent = 1;
                }
                else
                    CoTaskMemFree(item.pszText);
            }
        }
        ILFree(curr_pidl);
        IEnumIDList_Release(ids);
    }
    else WARN( "Could not enumerate the desktop\n" );
    if (!main_item.mask && info->pidl)
    {
        /* a folder that the desktop does not list, such as Printers and Faxes or Network Connections from the command line (B406):
         * the box shows it, without an entry of its own */
        IShellFolder *parent;
        PCUITEMID_CHILD child;

        main_item.iItem = -1;
        if (SUCCEEDED(SHBindToParent(info->pidl, &IID_IShellFolder, (void **)&parent, &child)))
        {
            main_item.mask = CBEIF_TEXT;
            if (!create_combobox_item(parent, child, info->icon_list, &main_item)) main_item.mask = main_item.pszText ? CBEIF_TEXT : 0;
            IShellFolder_Release(parent);
        }
    }
    {
        DWORD full_addr = 1, size = sizeof(full_addr);
        WCHAR full_path[MAX_PATH];

        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\CabinetState",
                     L"FullPathAddress", RRF_RT_REG_DWORD, NULL, &full_addr, &size);
        if (full_addr && info->pidl && SHGetPathFromIDListW(info->pidl, full_path) && full_path[0])
        {
            COMBOBOXEXITEMW addr_item = main_item;
            addr_item.pszText = full_path;
            SendMessageW(info->path_box, CBEM_SETITEMW, 0, (LPARAM)&addr_item);
        }
        else
        {
            SendMessageW(info->path_box, CBEM_SETITEMW, 0, (LPARAM)&main_item);
        }
    }
    CoTaskMemFree(main_item.pszText);
}

int WINAPI Shell_GetCachedImageIndexW(const WCHAR *path, int index, UINT flags);

/* the window's icon: the small one for the caption and the taskbar, the large one for Alt+Tab; the window takes them over */
static void set_window_icon(HWND hwnd, WPARAM kind, HICON icon)
{
    HICON old;

    if (icon && (old = (HICON)SendMessageW(hwnd, WM_SETICON, kind, (LPARAM)icon))) DestroyIcon(old);
}

static void set_folder_icons(HWND hwnd, const ITEMIDLIST *pidl)
{
    SHFILEINFOW sfi = {0};

    if (SHGetFileInfoW((const WCHAR *)pidl, 0, &sfi, sizeof(sfi), SHGFI_PIDL | SHGFI_ICON | SHGFI_SMALLICON))
        set_window_icon(hwnd, ICON_SMALL, sfi.hIcon);
    if (SHGetFileInfoW((const WCHAR *)pidl, 0, &sfi, sizeof(sfi), SHGFI_PIDL | SHGFI_ICON | SHGFI_LARGEICON))
        set_window_icon(hwnd, ICON_BIG, sfi.hIcon);
}

/* The image list keeps a name without a directory as a file of the current one. While an icon pack stands for shell32 that is not
 * noticed, but when the theme with the pack is left the icon is not found there and the pack's stays. */
int shell32_image(int id)
{
    WCHAR path[MAX_PATH];

    if (!GetSystemDirectoryW(path, MAX_PATH - 13)) return -1;
    lstrcatW(path, L"\\shell32.dll");
    return Shell_GetCachedImageIndexW(path, -id, 0);
}

/* "Search Results" in the title, the address box and the window icon, like Windows' search folder */
static void show_search_title(explorer_info *info)
{
    COMBOBOXEXITEMW item = { CBEIF_TEXT | CBEIF_IMAGE | CBEIF_SELECTEDIMAGE };
    WCHAR srchui[MAX_PATH];
    HICON icon = NULL, large = NULL;
    HMODULE module;
    int image = -1;

    GetWindowsDirectoryW(srchui, MAX_PATH);
    lstrcatW(srchui, L"\\srchasst\\srchui.dll");
    if (GetFileAttributesW(srchui) != INVALID_FILE_ATTRIBUTES) image = Shell_GetCachedImageIndexW(srchui, -24000, 0);
    if (image < 0) image = shell32_image(23);
    SetWindowTextW(info->main_window, L"Search Results");
    item.iItem = -1;
    item.pszText = (WCHAR *)L"Search Results";
    item.iImage = item.iSelectedImage = max(image, 0);
    SendMessageW(info->path_box, CBEM_SETITEMW, 0, (LPARAM)&item);
    if ((module = LoadLibraryExW(srchui, NULL, LOAD_LIBRARY_AS_DATAFILE)))
    {
        icon = LoadImageW(module, MAKEINTRESOURCEW(24000), IMAGE_ICON, 16, 16, 0);
        large = LoadImageW(module, MAKEINTRESOURCEW(24000), IMAGE_ICON, 32, 32, 0);
        FreeLibrary(module);
    }
    set_window_icon(info->main_window, ICON_SMALL, icon ? icon : shellres_icon(23, 16));
    set_window_icon(info->main_window, ICON_BIG, large ? large : shellres_icon(23, 32));
}

/* the title, address and icon of the folder being shown */
static void show_folder_title(explorer_info *info)
{
    IShellFolder *parent;
    PCUITEMID_CHILD child_pidl;
    STRRET strret;
    WCHAR *name;

    if (!info->pidl) return;
    update_path_box(info);
    set_folder_icons(info->main_window, info->pidl);
    {
        DWORD full_title = 0, size = sizeof(full_title);
        WCHAR full_path[MAX_PATH];

        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\CabinetState",
                     L"FullPath", RRF_RT_REG_DWORD, NULL, &full_title, &size);
        if (full_title && SHGetPathFromIDListW(info->pidl, full_path) && full_path[0])
        {
            SetWindowTextW(info->main_window, full_path);
            return;
        }
    }
    if (SUCCEEDED(SHBindToParent(info->pidl, &IID_IShellFolder, (void **)&parent, &child_pidl)))
    {
        if (SUCCEEDED(IShellFolder_GetDisplayNameOf(parent, child_pidl, SHGDN_FORADDRESSBAR, &strret)) &&
            SUCCEEDED(StrRetToStrW(&strret, child_pidl, &name)))
        {
            SetWindowTextW(info->main_window, name);
            CoTaskMemFree(name);
        }
        IShellFolder_Release(parent);
    }
}

/* the title, address and icon of what the window shows */
static void show_title(explorer_info *info)
{
    const WCHAR *page;

    if (info->search && search_ui_results_visible(info->search)) show_search_title(info);
    else show_folder_title(info);
    if (!search_ui_results_visible(info->search) && (page = categories_title(info)))
    {
        /* a category of the Control Panel, with the folder's icon */
        COMBOBOXEXITEMW item = { CBEIF_TEXT };

        item.iItem = -1;
        item.pszText = (WCHAR *)page;
        SendMessageW(info->path_box, CBEM_SETITEMW, 0, (LPARAM)&item);
        SetWindowTextW(info->main_window, page);
    }
}

static void relayout_window(explorer_info *info)
{
    RECT rc;
    GetClientRect(info->main_window, &rc);
    browser_layout(info, rc.right, rc.bottom);
}

void browser_page_changed(explorer_info *info)
{
    show_title(info);
    browser_update_ui(info);
}

void browser_view_choice_changed(explorer_info *info)
{
    categories_update(info, FALSE);
    show_title(info);
    relayout_window(info);
    browser_update_ui(info);
}

/* The Search button: the Search Companion on the left, looking in the folder shown */
void browser_search(explorer_info *info, BOOL show)
{
    WCHAR folder[MAX_PATH];

    if (!info->search)
    {
        if (!show) return;
        if (!info->pidl || !view_folder_path(info, folder)) folder[0] = 0;
        info->search = search_ui_create(info->main_window, folder[0] ? folder : NULL, FALSE);
        if (info->show_folders) browser_command(info, FOLDERS_BUTTON);   /* one Explorer bar at a time */
    }
    else search_ui_show_pane(info->search, show);
    relayout_window(info);
    browser_check_focus(info);
    browser_update_ui(info);
}

/* Leave the search: the folder comes back with its title */
void browser_exit_search(explorer_info *info)
{
    if (!info->search) return;
    search_ui_destroy(info->search);
    info->search = NULL;
    show_title(info);
    relayout_window(info);
    browser_check_focus(info);
    browser_update_ui(info);
}

static HRESULT WINAPI IExplorerBrowserEventsImpl_fnOnNavigationComplete(IExplorerBrowserEvents *iface, PCIDLIST_ABSOLUTE pidl)
{
    IExplorerBrowserEventsImpl *This = impl_from_IExplorerBrowserEvents(iface);

    if (This->info->sw)
    {
        VARIANT var;

        variant_from_pidl(&var, pidl);
        IShellWindows_OnNavigate(This->info->sw, This->info->sw_cookie, &var);
        VariantClear(&var);
    }

    ILFree(This->info->pidl);
    This->info->pidl = ILClone(pidl);
    watch_folder(This->info);
    categories_update(This->info, TRUE);
    if (This->info->search_started)
    {
        /* opened as Search Results: the folder behind it is not shown */
        This->info->search_started = FALSE;
        update_path_box(This->info);
        browser_navigation_state(This->info, FALSE);
        show_search_title(This->info);
        return S_OK;
    }
    /* going to a folder while the results show: the results make way, the Search Companion stays */
    if (search_ui_results_visible(This->info->search))
    {
        if (search_ui_pane_visible(This->info->search))
        {
            SEARCH_UI *ui = This->info->search;
            This->info->search = NULL;
            search_ui_destroy(ui);
            browser_search(This->info, TRUE);
        }
        else browser_exit_search(This->info);
    }
    show_title(This->info);
    relayout_window(This->info);   /* the categories come or go */
    browser_navigation_state(This->info, FALSE);
    browser_apply_folder_view(This->info);
    taskpane_set_watermark(This->info);
    if (This->info->search)
    {
        /* the Search Companion looks in the folder shown */
        WCHAR folder[MAX_PATH];
        search_ui_set_scope(This->info->search, view_folder_path(This->info, folder) ? folder : NULL);
    }
    browser_check_focus(This->info);
    return S_OK;
}

static void redraw_list(explorer_info *info, BOOL redraw)
{
    HWND list = FindWindowExW(info->view_window, NULL, L"SysListView32", NULL);

    if (list) SendMessageW(list, WM_SETREDRAW, redraw, 0);
    if (list && redraw) InvalidateRect(list, NULL, TRUE);
}

static HRESULT WINAPI IExplorerBrowserEventsImpl_fnOnNavigationFailed(IExplorerBrowserEvents *iface, PCIDLIST_ABSOLUTE pidl)
{
    IExplorerBrowserEventsImpl *This = impl_from_IExplorerBrowserEvents(iface);
    browser_navigation_state(This->info, FALSE);
    if (This->info->view_window && This->info->pidl)   /* the old view stays */
    {
        apply_view_mode(This->info, This->info->view_mode);
        redraw_list(This->info, TRUE);
    }
    return S_OK;
}

static HRESULT WINAPI IExplorerBrowserEventsImpl_fnOnNavigationPending(IExplorerBrowserEvents *iface, PCIDLIST_ABSOLUTE pidl)
{
    IExplorerBrowserEventsImpl *This = impl_from_IExplorerBrowserEvents(iface);
    UINT mode = browser_folder_view_mode(This->info, pidl);

    browser_navigation_state(This->info, TRUE);
    /* the new view is made in the folder's own mode: else the headings of the details show for a moment. The browser puts the
     * view that goes away into that mode too, which is not to be seen. */
    if (mode != This->info->next_view_mode)
    {
        FOLDERSETTINGS fs = { mode, FWF_AUTOARRANGE };

        if (This->info->view_window) redraw_list(This->info, FALSE);
        IExplorerBrowser_SetFolderSettings(This->info->browser, &fs);
        This->info->next_view_mode = mode;
    }
    return S_OK;
}

static HRESULT WINAPI IExplorerBrowserEventsImpl_fnOnViewCreated(IExplorerBrowserEvents *iface, IShellView *psv)
{
    IExplorerBrowserEventsImpl *This = impl_from_IExplorerBrowserEvents(iface);
    watch_view(This->info, psv);
    return S_OK;
}

static IExplorerBrowserEventsVtbl vt_IExplorerBrowserEvents =
{
    IExplorerBrowserEventsImpl_fnQueryInterface,
    IExplorerBrowserEventsImpl_fnAddRef,
    IExplorerBrowserEventsImpl_fnRelease,
    IExplorerBrowserEventsImpl_fnOnNavigationPending,
    IExplorerBrowserEventsImpl_fnOnViewCreated,
    IExplorerBrowserEventsImpl_fnOnNavigationComplete,
    IExplorerBrowserEventsImpl_fnOnNavigationFailed
};

static IExplorerBrowserEvents *make_explorer_events(explorer_info *info)
{
    IExplorerBrowserEventsImpl *ret = malloc( sizeof(IExplorerBrowserEventsImpl) );
    ret->IExplorerBrowserEvents_iface.lpVtbl = &vt_IExplorerBrowserEvents;
    ret->info = info;
    ret->ref = 1;
    SHGetImageList(SHIL_SMALL,&IID_IImageList,(void**)&(ret->info->icon_list));
    SendMessageW(info->path_box,CBEM_SETIMAGELIST,0,(LPARAM)ret->info->icon_list);
    return &ret->IExplorerBrowserEvents_iface;
}

/* The folder a path names. Network Connections is in Control Panel, whose folder does not take names apart: given alone or
 * with the way to it, as Windows XP writes it, its item is put behind Control Panel's, so that Up leads there. */
static ITEMIDLIST *folder_from_path(const WCHAR *path)
{
    static const WCHAR name[] = NETWORK_CONNECTIONS_PATH;
    size_t len = wcslen(path), name_len = ARRAY_SIZE(name) - 1;
    ITEMIDLIST *item, *controls, *full = NULL;

    if (path[0] != ':' || len < name_len || wcsicmp(path + len - name_len, name)) return ILCreateFromPathW(path);
    if (!(item = ILCreateFromPathW(name))) return NULL;
    if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_CONTROLS, &controls)))
    {
        full = ILCombine(controls, item);
        ILFree(controls);
    }
    ILFree(item);
    return full;
}

BOOL is_network_connections(const ITEMIDLIST *pidl)
{
    static const GUID clsid = { 0x7007acc7, 0x3202, 0x11d1, { 0xaa, 0xd2, 0x00, 0x80, 0x5f, 0xc1, 0x27, 0x0e } };
    const ITEMIDLIST *last = pidl ? ILFindLastID(pidl) : NULL;

    /* an item of a class: a type, an unused byte and the CLSID */
    return last && last->mkid.cb >= 4 + sizeof(clsid) && last->mkid.abID[0] == 0x1f &&
           !memcmp((const BYTE *)last + 4, &clsid, sizeof(clsid));
}

/* NULL when there is not even a desktop folder */
static IShellFolder *get_starting_shell_folder(WCHAR *path)
{
    IShellFolder* desktop,*folder;
    LPITEMIDLIST root_pidl;
    HRESULT hres;

    if (FAILED(SHGetDesktopFolder(&desktop))) return NULL;

    if (!path)
        return desktop;

    if (!(root_pidl = folder_from_path(path)))
    {
        return desktop;
    }
    hres = IShellFolder_BindToObject(desktop,root_pidl,NULL,
                                     &IID_IShellFolder,
                                     (void**)&folder);
    ILFree(root_pidl);
    if(FAILED(hres))
    {
        return desktop;
    }
    IShellFolder_Release(desktop);
    return folder;
}

/* A copy goes on when its window is closed: the shell's threads hold the process (SHCreateThread, CTF_PROCESS_REF) */
void WINAPI SetProcessReference(IUnknown *obj);

static struct
{
    IUnknown iface;
    LONG refs;
    HANDLE idle;
} process;

static HRESULT WINAPI process_QueryInterface(IUnknown *iface, REFIID iid, void **out)
{
    *out = IsEqualGUID(iid, &IID_IUnknown) ? iface : NULL;
    if (*out) IUnknown_AddRef(iface);
    return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI process_AddRef(IUnknown *iface)
{
    return InterlockedIncrement(&process.refs);
}

static ULONG WINAPI process_Release(IUnknown *iface)
{
    LONG refs = InterlockedDecrement(&process.refs);

    if (!refs) SetEvent(process.idle);
    return refs;
}

static const IUnknownVtbl process_vtbl = { process_QueryInterface, process_AddRef, process_Release };

static void hold_process(void)
{
    if (!(process.idle = CreateEventW(NULL, TRUE, FALSE, NULL))) return;
    process.iface.lpVtbl = &process_vtbl;
    process.refs = 1;
    SetProcessReference(&process.iface);
}

static void wait_for_shell_threads(void)
{
    MSG msg;

    if (!process.idle) return;
    SetProcessReference(NULL);
    process_Release(&process.iface);
    while (MsgWaitForMultipleObjects(1, &process.idle, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
}

static void make_explorer_window(parameters_struct *params)
{
    RECT rect;
    FOLDERSETTINGS fs;
    IExplorerBrowserEvents *events;
    explorer_info *info;
    HRESULT hres;
    WCHAR explorer_title[100];
    WCHAR pathbox_label[50];
    VARIANT var, empty_var;
    IShellFolder *folder;
    IDispatch *dispatch;
    WCHAR *path = NULL;
    BOOL search_window = FALSE;
    IShellWindows *sw;
    ITEMIDLIST *pidl;
    DWORD size;
    LONG hwnd;
    MSG msg;

    CoCreateInstance(&CLSID_ShellWindows, NULL, CLSCTX_LOCAL_SERVER,
            &IID_IShellWindows, (void **)&sw);

    if (!wcsicmp(params->root, FIND_FOLDER_PATH))
    {
        if (!wexsearch_available())
        {
            if (sw) IShellWindows_Release(sw);
            return;
        }
        /* "Search Results" (SHFindFiles, Start > Search): the Search Companion over the desktop. The selection is the
         * folder to look in, as when Search is opened in its window; without one it looks in Local Hard Drives. */
        params->root[0] = 0;
        search_window = TRUE;
    }
    if (params->root[0])
    {
        if (params->root[0] == ':' && params->root[1] == ':')
        {
            path = wcsdup(params->root);
        }
        else
        {
            size = GetFullPathNameW(params->root, 0, NULL, NULL);
            path = malloc( size * sizeof(WCHAR) );
            GetFullPathNameW(params->root, size, path, NULL);
        }
    }

    if (sw && path)
    {
        if (!(pidl = folder_from_path(path)))
        {
            ERR("Failed to create PIDL for %s.\n", debugstr_w(path));
            IShellWindows_Release(sw);
            free(path);
            return;
        }

        variant_from_pidl(&var, pidl);
        V_VT(&empty_var) = VT_EMPTY;
        hres = IShellWindows_FindWindowSW(sw, &var, &empty_var, SWC_EXPLORER, &hwnd, 0, &dispatch);
        VariantClear(&var);
        ILFree(pidl);
        if (hres == S_OK)
        {
            TRACE("Found window %#lx already browsing path %s.\n", hwnd, debugstr_w(path));
            SetForegroundWindow((HWND)(LONG_PTR)hwnd);
            IShellWindows_Release(sw);
            free(path);
            return;
        }
    }

    if (!(folder = get_starting_shell_folder(path)))
    {
        ERR( "Could not open the desktop folder\n" );
        if (sw) IShellWindows_Release(sw);
        free(path);
        return;
    }

    LoadStringW(WexResModule(),IDS_EXPLORER_TITLE,explorer_title, ARRAY_SIZE( explorer_title ));
    LoadStringW(WexResModule(),IDS_PATHBOX_LABEL,pathbox_label, ARRAY_SIZE( pathbox_label ));

    default_width = wexres_scale(DEFAULT_WIDTH, wexres_dpi(NULL));
    default_height = wexres_scale(DEFAULT_HEIGHT, wexres_dpi(NULL));

    info = calloc( 1, sizeof(explorer_info) );
    if(!info)
    {
        ERR( "Could not allocate an explorer_info struct\n" );
        IShellFolder_Release(folder);
        if (sw) IShellWindows_Release(sw);
        free(path);
        return;
    }
    hres = CoCreateInstance(&CLSID_ExplorerBrowser,NULL,CLSCTX_INPROC_SERVER,
                            &IID_IExplorerBrowser,(LPVOID*)&info->browser);
    if(FAILED(hres))
    {
        ERR( "Could not obtain an instance of IExplorerBrowser\n" );
        free(info);
        IShellFolder_Release(folder);
        if (sw) IShellWindows_Release(sw);
        free(path);
        return;
    }
    info->rebar_height=0;
    info->main_window
        = CreateWindowW(L"CabinetWClass",explorer_title,WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT,CW_USEDEFAULT,default_width,
                        default_height,NULL,browser_create_menu(),wexbrowse_module(),NULL);

    if (sw)
    {
        IShellWindows_Register(sw, NULL, (LONG_PTR)info->main_window, SWC_EXPLORER, &info->sw_cookie);
        info->sw = sw;
    }

    fs.ViewMode = FVM_DETAILS;
    fs.fFlags = FWF_AUTOARRANGE;

    SetRect(&rect, 0, 0, default_width, default_height);
    info->next_view_mode = fs.ViewMode;
    IExplorerBrowser_Initialize(info->browser,info->main_window,&rect,&fs);
    IExplorerBrowser_SetOptions(info->browser,EBO_NONE);
    SetWindowLongPtrW(info->main_window,EXPLORER_INFO_INDEX,(LONG_PTR)info);

    browser_create_bars(info, pathbox_label);
    events = make_explorer_events(info);
    IExplorerBrowser_Advise(info->browser,events,&info->advise_cookie);

    if (search_window)
    {
        info->search_started = TRUE;
        info->search = search_ui_create(info->main_window, PathIsDirectoryW(params->selection) ? params->selection : NULL, TRUE);
    }
    IExplorerBrowser_BrowseToObject(info->browser, (IUnknown *)folder, SBSP_ABSOLUTE);
    IShellFolder_Release(folder);
    free(path);
    if (search_window)
    {
        show_search_title(info);
        relayout_window(info);
    }

    ShowWindow(info->main_window,SW_SHOWDEFAULT);
    UpdateWindow(info->main_window);
    IExplorerBrowserEvents_Release(events);

    hold_process();
    while (GetMessageW(&msg, NULL, 0, 0))
    {
        /* F3 and Ctrl+F open the Search Companion, like in Windows Explorer */
        if (msg.message == WM_KEYDOWN && GetAncestor(msg.hwnd, GA_ROOT) == info->main_window &&
            (msg.wParam == VK_F3 || (msg.wParam == 'F' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0)))
        {
            browser_search(info, TRUE);
            continue;
        }
        if (search_ui_translate(info->search, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    wait_for_shell_threads();
}

static void update_window_size(explorer_info *info, int height, int width)
{
    browser_layout(info, width, height);
}

static void do_exit(int code)
{
    OleUninitialize();
    ExitProcess(code);
}

static LRESULT explorer_on_end_edit(explorer_info *info,NMCBEENDEDITW *edit_info)
{
    LPITEMIDLIST pidl = NULL;

    TRACE( "iWhy=%x\n", edit_info->iWhy );
    switch(edit_info->iWhy)
    {
    case CBENF_DROPDOWN:
        if(edit_info->iNewSelection!=CB_ERR)
            pidl = (LPITEMIDLIST)SendMessageW(edit_info->hdr.hwndFrom,
                                              CB_GETITEMDATA,
                                              edit_info->iNewSelection,0);
        break;
    case CBENF_RETURN:
        {
            WCHAR path[MAX_PATH];
            HWND edit_ctrl = (HWND)SendMessageW(edit_info->hdr.hwndFrom,
                                                CBEM_GETEDITCONTROL,0,0);
            *((WORD*)path)=MAX_PATH;
            SendMessageW(edit_ctrl,EM_GETLINE,0,(LPARAM)path);
            pidl = ILCreateFromPathW(path);
            break;
        }
    case CBENF_ESCAPE:
        /*make sure the that the path box resets*/
        update_path_box(info);
        return 0;
    default:
        return 0;
    }
    if(pidl)
        IExplorerBrowser_BrowseToIDList(info->browser,pidl,SBSP_ABSOLUTE);
    if(edit_info->iWhy==CBENF_RETURN)
        ILFree(pidl);
    return 0;
}

static LRESULT update_rebar_size(explorer_info* info,NMRBAUTOSIZE *size_info)
{
    RECT client;
    info->rebar_height = size_info->rcTarget.bottom-size_info->rcTarget.top;
    GetClientRect(info->main_window,&client);
    browser_layout(info, client.right, client.bottom);
    return 0;
}

static LRESULT explorer_on_notify(explorer_info* info,NMHDR* notification)
{
    TRACE( "code=%i\n", notification->code );
    switch(notification->code)
    {
    case CBEN_BEGINEDIT:
        {
            WCHAR path[MAX_PATH];
            HWND edit_ctrl = (HWND)SendMessageW(notification->hwndFrom,
                                                CBEM_GETEDITCONTROL,0,0);
            SHGetPathFromIDListW(info->pidl,path);
            SetWindowTextW(edit_ctrl,path);
            break;
        }
    case CBEN_ENDEDITA:
        {
            NMCBEENDEDITA *edit_info_a = (NMCBEENDEDITA*)notification;
            NMCBEENDEDITW edit_info_w;
            edit_info_w.hdr = edit_info_a->hdr;
            edit_info_w.fChanged = edit_info_a->fChanged;
            edit_info_w.iNewSelection = edit_info_a->iNewSelection;
            MultiByteToWideChar(CP_ACP,0,edit_info_a->szText,-1,
                                edit_info_w.szText,CBEMAXSTRLEN);
            edit_info_w.iWhy = edit_info_a->iWhy;
            return explorer_on_end_edit(info,&edit_info_w);
        }
    case CBEN_ENDEDITW:
        return explorer_on_end_edit(info,(NMCBEENDEDITW*)notification);
    case CBEN_DELETEITEM:
        {
            NMCOMBOBOXEXW *entry = (NMCOMBOBOXEXW*)notification;
            if(entry->ceItem.lParam)
                ILFree((LPITEMIDLIST)entry->ceItem.lParam);
            break;
        }
    case RBN_AUTOSIZE:
        return update_rebar_size(info,(NMRBAUTOSIZE*)notification);
    case TBN_DROPDOWN:
    case TTN_GETDISPINFOW:
        return browser_toolbar_notify(info, notification);
    default:
        break;
    }
    return 0;
}

static BOOL handle_copydata(const explorer_info *info, const COPYDATASTRUCT *cds)
{
    static const unsigned int magic = 0xe32ee32e;
    unsigned int i, flags, count;
    const ITEMIDLIST *child;
    unsigned char *ptr;
    IShellView *sv;
    SVSIF sv_flags;

    TRACE("\n");

    /* For SHOpenFolderAndSelectItems() */
    if (cds->dwData != magic)
        return FALSE;

    ptr = cds->lpData;
    memcpy(&count, ptr, sizeof(count));
    ptr += sizeof(count);
    memcpy(&flags, ptr, sizeof(flags));
    ptr += sizeof(flags);

    sv_flags = flags & OFASI_EDIT ? SVSI_EDIT : SVSI_SELECT;

    IExplorerBrowser_GetCurrentView(info->browser, &IID_IShellView, (void **)&sv);
    for (i = 0; i < count; ++i)
    {
        child = (const ITEMIDLIST *)ptr;
        if (i == 0)
            IShellView_SelectItem(sv, child, sv_flags | SVSI_ENSUREVISIBLE | SVSI_FOCUSED | SVSI_DESELECTOTHERS);
        else
            IShellView_SelectItem(sv, child, sv_flags);
        ptr += ILGetSize(child);
    }
    IShellView_Release(sv);
    return TRUE;
}

static BOOL CALLBACK tell_new_colors(HWND child, LPARAM lparam)
{
    DWORD_PTR result;

    SendMessageTimeoutW(child, WM_SYSCOLORCHANGE, 0, 0, SMTO_ABORTIFHUNG, 2000, &result);   /* a namespace's window can hang */
    return TRUE;
}

/* A window that shows a drive which is to be ejected, or has gone, goes to My Computer, or it would keep the drive busy. The rest of the
 * shell hears of the drives from here: the mount manager tells only top-level windows. */
static void drive_changed(explorer_info *info, UINT code, const DEV_BROADCAST_HDR *header)
{
    const DEV_BROADCAST_VOLUME *volume = (const DEV_BROADCAST_VOLUME *)header;
    WCHAR path[MAX_PATH], root[] = L"A:\\";
    LPITEMIDLIST drives;
    int i;

    if (header->dbch_size < sizeof(*volume) || header->dbch_devicetype != DBT_DEVTYP_VOLUME) return;
    if (code == DBT_DEVICEQUERYREMOVE || code == DBT_DEVICEREMOVECOMPLETE)
    {
        if (info->pidl && SHGetPathFromIDListW(info->pidl, path) && (i = PathGetDriveNumberW(path)) != -1 && (volume->dbcv_unitmask & (1 << i)) &&
            SUCCEEDED(SHGetSpecialFolderLocation(NULL, CSIDL_DRIVES, &drives)))
        {
            IExplorerBrowser_BrowseToIDList(info->browser, drives, SBSP_ABSOLUTE);
            ILFree(drives);
        }
    }
    if (code != DBT_DEVICEARRIVAL && code != DBT_DEVICEREMOVECOMPLETE) return;
    for (i = 0; i < 26; i++)
    {
        if (!(volume->dbcv_unitmask & (1 << i))) continue;
        root[0] = 'A' + i;
        SHChangeNotify(code == DBT_DEVICEARRIVAL ? SHCNE_DRIVEADD : SHCNE_DRIVEREMOVED, SHCNF_PATHW, root, NULL);
    }
}

static LRESULT CALLBACK explorer_wnd_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    explorer_info *info
        = (explorer_info*)GetWindowLongPtrW(hwnd,EXPLORER_INFO_INDEX);
    IExplorerBrowser *browser = NULL;

    TRACE( "(hwnd=%p,uMsg=%u,wParam=%Ix,lParam=%Ix)\n", hwnd, uMsg, wParam, lParam );
    if(info)
        browser = info->browser;
    switch(uMsg)
    {
    case WM_DEVICECHANGE:
        if (info && lParam && (wParam & 0x8000)) drive_changed(info, wParam, (const DEV_BROADCAST_HDR *)lParam);
        return TRUE;
    case WM_BROWSER_FOLDER_CHANGED:
        if (info)
        {
            PIDLIST_ABSOLUTE *pidls;
            LONG event;
            HANDLE lock = SHChangeNotification_Lock((HANDLE)wParam, (DWORD)lParam, &pidls, &event);
            if (lock) SHChangeNotification_Unlock(lock);
            browser_queue_update(info);
        }
        break;
    case WM_SEARCHUI_CHANGED:
        if (!info) break;
        if (wParam == SEARCHUI_COUNTS_CHANGED)
        {
            browser_queue_update(info);
            break;
        }
        if (wParam == SEARCHUI_RESULTS_SHOWN && search_ui_results_visible(info->search)) show_search_title(info);
        if (wParam == SEARCHUI_PANE_CLOSED && !search_ui_results_visible(info->search))
        {
            browser_exit_search(info);
            break;
        }
        relayout_window(info);
        browser_check_focus(info);
        browser_queue_update(info);
        break;
    case WM_DESTROY:
        KillTimer(hwnd, IDT_BROWSER_STATUS);
        KillTimer(hwnd, IDT_BROWSER_BRAND);
        if (info->folder_notify) SHChangeNotifyDeregister(info->folder_notify);
        if (info->view_window) RemoveWindowSubclass(info->view_window, view_notify_proc, 1);
        info->view_window = NULL;
        search_ui_destroy(info->search);
        info->search = NULL;
        categories_destroy(info);
        if(info->sw)
        {
            IShellWindows_Revoke(info->sw, info->sw_cookie);
            IShellWindows_Release(info->sw);
        }

        IExplorerBrowser_Unadvise(browser,info->advise_cookie);
        IExplorerBrowser_Destroy(browser);
        IExplorerBrowser_Release(browser);
        ILFree(info->pidl);
        IImageList_Release(info->icon_list);
        free(info);
        SetWindowLongPtrW(hwnd,EXPLORER_INFO_INDEX,0);
        PostQuitMessage(0);
        break;
    case WM_QUIT:
        do_exit(wParam);
    case WM_NOTIFY:
        return explorer_on_notify(info,(NMHDR*)lParam);
    case WM_COMMAND:
        if (LOWORD(wParam) >= BACK_BUTTON && HIWORD(wParam) == BN_CLICKED)   /* also menus: both are 0 */
            browser_command(info, LOWORD(wParam));
        break;
    case WM_INITMENUPOPUP:
        browser_init_menu_popup(info, (HMENU)wParam);
        break;
    case WM_TIMER:
        if (wParam == IDT_BROWSER_STATUS && info)
        {
            KillTimer(hwnd, IDT_BROWSER_STATUS);
            info->status_pending = FALSE;
            browser_update_ui(info);
        }
        else if (wParam == IDT_BROWSER_BRAND && info && info->navigating)
        {
            info->brand_frame++;
            InvalidateRect(info->brand, NULL, FALSE);
        }
        break;
    case WM_APPCOMMAND:
        switch(GET_APPCOMMAND_LPARAM(lParam))
        {
            case APPCOMMAND_BROWSER_BACKWARD:
                browser_command(info, BACK_BUTTON);
                break;
            case APPCOMMAND_BROWSER_FORWARD:
                browser_command(info, FORWARD_BUTTON);
                break;
        }
        break;
    case WM_SIZE:
        if (info) update_window_size(info,HIWORD(lParam),LOWORD(lParam));
        break;
    case WM_SETTINGCHANGE:
        /* a folder option or a policy; the view tells them from the many other settings the same way */
        if (info && !wParam && (!lParam || !wcsicmp((const WCHAR *)lParam, L"ShellState") || !wcsicmp((const WCHAR *)lParam, L"Policy") ||
            !wcsicmp((const WCHAR *)lParam, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\IconUnderline")))
        {
            categories_update(info, FALSE);   /* the policy, or "Use Windows classic folders" */
            show_title(info);
            browser_apply_folder_view(info);
            relayout_window(info);
            if (info->view_window)
                SendMessageW(info->view_window, WM_SETTINGCHANGE, wParam, lParam);
            browser_queue_update(info);
        }
        break;
    case WM_SYSCOLORCHANGE:
        /* only top-level windows get it; the bars and the list keep copies of the colors and wait to be told */
        EnumChildWindows(hwnd, tell_new_colors, 0);
        if (info) taskpane_set_watermark(info);   /* the color behind the names in the list */
        RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
        return DefWindowProcW(hwnd, uMsg, wParam, lParam);
    case WM_THEMECHANGED:
        /* a new theme can bring other shell icons (Shell Icons key): reload them in place and show them */
        shellres_reset();
        shellres_reload_shell_icons();
        if (info) show_title(info);
        RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
        return DefWindowProcW(hwnd, uMsg, wParam, lParam);
    case WM_ACTIVATE:
        if (!info) return DefWindowProcW(hwnd, uMsg, wParam, lParam);
        if (LOWORD(wParam) == WA_INACTIVE)
        {
            HWND focus = GetFocus();
            info->last_focus = focus && IsChild(hwnd, focus) ? focus : NULL;
        }
        else if (!HIWORD(wParam)) give_focus(info);     /* not minimized */
        break;
    case WM_SETFOCUS:
        if (info) give_focus(info);
        break;
    case WM_COPYDATA:
        return handle_copydata(info, (const COPYDATASTRUCT *)lParam);
    default:
        return DefWindowProcW(hwnd,uMsg,wParam,lParam);
    }
    return 0;
}

static void register_explorer_window_class(void)
{
    WNDCLASSEXW window_class;
    window_class.cbSize = sizeof(WNDCLASSEXW);
    window_class.style = 0;
    window_class.cbClsExtra = 0;
    window_class.cbWndExtra = sizeof(LONG_PTR);
    window_class.lpfnWndProc = explorer_wnd_proc;
    window_class.hInstance = wexbrowse_module();
    window_class.hIcon = NULL;
    window_class.hCursor = NULL;
    window_class.hbrBackground = (HBRUSH)COLOR_BACKGROUND;
    window_class.lpszMenuName = NULL;
    window_class.lpszClassName = L"CabinetWClass";
    window_class.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    window_class.hIconSm = NULL;
    RegisterClassExW(&window_class);
}

BOOL WINAPI WexBrowseOpen(const WCHAR *root, const WCHAR *selection, BOOL explorer_mode, int show)
{
    parameters_struct parameters = {0};
    INITCOMMONCONTROLSEX init = { sizeof(init), ICC_USEREX_CLASSES | ICC_BAR_CLASSES |
        ICC_COOL_CLASSES | ICC_DATE_CLASSES | ICC_UPDOWN_CLASS | ICC_LISTVIEW_CLASSES };
    HRESULT result;
    lstrcpynW(parameters.root, root ? root : L"", MAX_PATH);
    lstrcpynW(parameters.selection, selection ? selection : L"", MAX_PATH);
    parameters.explorer_mode = explorer_mode;
    result = OleInitialize(NULL);
    if (FAILED(result)) return FALSE;
    if (!InitCommonControlsEx(&init))
    {
        OleUninitialize();
        return FALSE;
    }
    register_explorer_window_class();
    make_explorer_window(&parameters);
    OleUninitialize();
    return TRUE;
}
