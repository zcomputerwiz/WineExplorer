/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 */

#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <shlobj.h>
#include <shldisp.h>
#include <shlwapi.h>
#include "wine/debug.h"
#include "desktop_drag.h"

WINE_DEFAULT_DEBUG_CHANNEL(explorer);

void WINAPI SetProcessReference(IUnknown *obj);

/* Files dragged to the desktop and from it. The desktop gives a drop to the shell's folder that it belongs to: the one with the
 * desktop's files, that of the icon under the mouse, or the Recycle Bin. Copying, moving and the menu of the right button are theirs
 * (dlls/shell32). Only an icon that is dropped on an empty place of the desktop is moved here. */
static struct
{
    IDataObject *own;        /* what the desktop itself drags */
    IDataObject *data;       /* what is over the desktop */
    IDropTarget *target;     /* the folder that would get it */
    BOOL known;              /* target belongs to item */
    WCHAR item[MAX_PATH];    /* the path of the icon under the mouse, or nothing */
    BOOL moving;             /* its own icons over an empty place: they are only moved about */
    BOOL ole;
} drag;

static ULONG WINAPI static_AddRef(IUnknown *iface)
{
    return 2;
}

static ULONG WINAPI static_Release(IUnknown *iface)
{
    return 1;
}

/* The desktop's process stays until the session ends, which the shell's threads want to know (SHCreateThread) */
static HRESULT WINAPI process_QueryInterface(IUnknown *iface, REFIID iid, void **out)
{
    *out = IsEqualGUID(iid, &IID_IUnknown) ? iface : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}

static const IUnknownVtbl process_vtbl = { process_QueryInterface, static_AddRef, static_Release };
static IUnknown process = { &process_vtbl };

static void leave_target(void)
{
    if (drag.target)
    {
        IDropTarget_DragLeave(drag.target);
        IDropTarget_Release(drag.target);
    }
    drag.target = NULL;
    drag.known = FALSE;
}

static IDropTarget *get_target(HWND hwnd, const DESKTOP_ITEM *item)
{
    IDropTarget *target = NULL;
    IShellFolder *parent;
    PIDLIST_ABSOLUTE pidl = NULL;
    LPCITEMIDLIST child;

    if (!item)
    {
        if (FAILED(SHGetDesktopFolder(&parent))) return NULL;
        if (FAILED(IShellFolder_CreateViewObject(parent, hwnd, &IID_IDropTarget, (void **)&target))) target = NULL;
        IShellFolder_Release(parent);
        return target;
    }
    if (item->type == DESKTOP_ITEM_NAMESPACE)
    {
        if (FAILED(SHGetSpecialFolderLocation(NULL, item->csidl, &pidl))) return NULL;
        /* My Documents is a folder of its own path, the others are items of the desktop */
    }
    else if (item->type != DESKTOP_ITEM_FOLDER || !desktop_path_answers(item->target_path, FALSE) ||
             !(pidl = ILCreateFromPathW(item->target_path))) return NULL;
    if (SUCCEEDED(SHBindToParent(pidl, &IID_IShellFolder, (void **)&parent, &child)))
    {
        if (FAILED(IShellFolder_GetUIObjectOf(parent, hwnd, 1, &child, &IID_IDropTarget, NULL, (void **)&target))) target = NULL;
        IShellFolder_Release(parent);
    }
    ILFree(pidl);
    return target;
}

/* As in shell32's folder view: a document is as good as an empty place. On a program, a shortcut or a .zip file XP does something else,
 * which is not built. */
static BOOL drop_passes_item(const DESKTOP_ITEM *item)
{
    return item->type == DESKTOP_ITEM_FILE && !PathMatchSpecW(item->target_path, L"*.exe;*.com;*.bat;*.cmd;*.pif;*.scr;*.lnk;*.zip");
}

/* "Move Here" for files that are here already: their folder leaves it to the view that shows them */
static BOOL moved_in_place(IDataObject *data)
{
    FORMATETC format = { RegisterClipboardFormatW(CFSTR_LOGICALPERFORMEDDROPEFFECTW), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM medium;
    const DWORD *effect;
    BOOL ret;

    if (IDataObject_QueryGetData(data, &format) != S_OK || FAILED(IDataObject_GetData(data, &format, &medium))) return FALSE;
    effect = GlobalLock(medium.hGlobal);
    ret = effect && *effect == DROPEFFECT_MOVE;
    if (effect) GlobalUnlock(medium.hGlobal);
    ReleaseStgMedium(&medium);
    return ret;
}

/* the effect of a drop at this point; finds the folder that would get it */
static void drag_at(DWORD keys, POINTL ptl, DWORD *effect)
{
    HWND hwnd = desktop_view_get_hwnd();
    POINT pt = { ptl.x, ptl.y };
    const DESKTOP_ITEM *item = desktop_view_drop_item(pt);
    BOOL own = drag.own && drag.data == drag.own;
    const WCHAR *path;
    BOOL entered = FALSE, over_item;

    /* any icon that is no folder is an empty place for the desktop's own */
    if (item && (own ? item->type != DESKTOP_ITEM_FOLDER && item->type != DESKTOP_ITEM_NAMESPACE : drop_passes_item(item))) item = NULL;
    path = item ? item->target_path : L"";
    over_item = item != NULL;
    if (!drag.known || wcscmp(path, drag.item))
    {
        leave_target();
        lstrcpynW(drag.item, path, ARRAY_SIZE(drag.item));
        drag.target = get_target(hwnd, item);
        drag.known = entered = TRUE;
    }
    /* the program that drags is asked for its files now, and the icons can be made anew meanwhile: "item" is not used below */

    if (drag.target)
    {
        HRESULT hr;

        if (entered) hr = IDropTarget_DragEnter(drag.target, drag.data, keys, ptl, effect);
        else hr = IDropTarget_DragOver(drag.target, keys, ptl, effect);
        if (hr != S_OK) *effect = DROPEFFECT_NONE;
    }
    else *effect = DROPEFFECT_NONE;
    desktop_view_mark_drop_item(over_item && *effect ? drag.item : NULL);

    if (!own) return;
    /* without a target there, such as over My Computer, it is a move about, too */
    drag.moving = (!over_item || !drag.target) && !(keys & (MK_CONTROL | MK_ALT)) && !(!over_item && (keys & MK_RBUTTON));
    if (drag.moving) *effect = DROPEFFECT_MOVE;
    if (drag.moving || (!over_item && (keys & MK_RBUTTON))) desktop_view_move_dragged(pt);
    else desktop_view_return_dragged();
}

static void end_drag(void)
{
    desktop_view_mark_drop_item(NULL);
    if (drag.target) IDropTarget_Release(drag.target);
    drag.target = NULL;
    drag.known = FALSE;
    if (drag.data) IDataObject_Release(drag.data);
    drag.data = NULL;
}

static HRESULT WINAPI target_QueryInterface(IDropTarget *iface, REFIID iid, void **out)
{
    *out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDropTarget) ? iface : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI target_AddRef(IDropTarget *iface)
{
    return 2;
}

static ULONG WINAPI target_Release(IDropTarget *iface)
{
    return 1;
}

static HRESULT WINAPI target_DragEnter(IDropTarget *iface, IDataObject *data, DWORD keys, POINTL pt, DWORD *effect)
{
    if (!data || !effect) return E_INVALIDARG;
    leave_target();
    end_drag();
    drag.data = data;
    IDataObject_AddRef(data);
    drag_at(keys, pt, effect);
    return S_OK;
}

static HRESULT WINAPI target_DragOver(IDropTarget *iface, DWORD keys, POINTL pt, DWORD *effect)
{
    if (!effect) return E_INVALIDARG;
    if (drag.data) drag_at(keys, pt, effect);
    else *effect = DROPEFFECT_NONE;
    return S_OK;
}

static HRESULT WINAPI target_DragLeave(IDropTarget *iface)
{
    if (drag.own && drag.data == drag.own) desktop_view_return_dragged();
    drag.moving = FALSE;
    leave_target();
    end_drag();
    return S_OK;
}

static HRESULT WINAPI target_Drop(IDropTarget *iface, IDataObject *data, DWORD keys, POINTL ptl, DWORD *effect)
{
    BOOL own = drag.own && drag.data == drag.own, moving = drag.moving, over_item = drag.item[0] != 0;
    IDropTarget *target = drag.target;
    POINT pt = { ptl.x, ptl.y };
    HRESULT hr = S_OK;

    if (!effect) return E_INVALIDARG;
    /* the menu and the copy of the folder take their time: another drag can come meanwhile, and all in "drag" is that one's then */
    drag.target = NULL;
    drag.moving = FALSE;
    end_drag();
    if (moving)
    {
        desktop_view_put_dragged();
        if (target) IDropTarget_DragLeave(target);
        *effect = DROPEFFECT_MOVE;
    }
    else if (target)
    {
        if (own) desktop_view_return_dragged();
        if (!over_item) desktop_view_expect_files(data, pt);
        hr = IDropTarget_Drop(target, data, keys, ptl, effect);
        if (own && !over_item && moved_in_place(data))
        {
            desktop_view_move_dragged(pt);
            desktop_view_put_dragged();
        }
    }
    else *effect = DROPEFFECT_NONE;
    if (target) IDropTarget_Release(target);
    return hr;
}

static const IDropTargetVtbl target_vtbl =
{
    target_QueryInterface, target_AddRef, target_Release, target_DragEnter, target_DragOver, target_DragLeave, target_Drop
};
static IDropTarget desktop_target = { &target_vtbl };

static HRESULT WINAPI source_QueryInterface(IDropSource *iface, REFIID iid, void **out)
{
    *out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDropSource) ? iface : NULL;
    return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI source_AddRef(IDropSource *iface)
{
    return 2;
}

static ULONG WINAPI source_Release(IDropSource *iface)
{
    return 1;
}

static HRESULT WINAPI source_QueryContinueDrag(IDropSource *iface, BOOL escape, DWORD keys)
{
    if (escape || !desktop_view_get_hwnd()) return DRAGDROP_S_CANCEL;
    return keys & (MK_LBUTTON | MK_RBUTTON) ? S_OK : DRAGDROP_S_DROP;
}

static HRESULT WINAPI source_GiveFeedback(IDropSource *iface, DWORD effect)
{
    if (!(effect & DROPEFFECT_MOVE)) return DRAGDROP_S_USEDEFAULTCURSORS;
    SetCursor(LoadCursorW(NULL, (const WCHAR *)IDC_ARROW));
    return S_OK;
}

static const IDropSourceVtbl source_vtbl =
{
    source_QueryInterface, source_AddRef, source_Release, source_QueryContinueDrag, source_GiveFeedback
};
static IDropSource desktop_source = { &source_vtbl };

static void set_offsets(IDataObject *data, const POINT *offsets, int count)
{
    FORMATETC format = { RegisterClipboardFormatW(CFSTR_SHELLIDLISTOFFSETW), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM medium = { TYMED_HGLOBAL };

    if (!(medium.hGlobal = GlobalAlloc(GHND, (count + 1) * sizeof(*offsets)))) return;
    memcpy(GlobalLock(medium.hGlobal), offsets, (count + 1) * sizeof(*offsets));
    GlobalUnlock(medium.hGlobal);
    if (FAILED(IDataObject_SetData(data, &format, &medium, TRUE))) GlobalFree(medium.hGlobal);
}

BOOL desktop_drag_files(HWND hwnd, WCHAR (*paths)[MAX_PATH], const POINT *offsets, int count)
{
    LPITEMIDLIST *pidls;
    LPCITEMIDLIST *children;
    IDataObject *data = NULL;
    IAsyncOperation *async;
    IShellFolder *folder = NULL;
    DWORD effect;
    int i, known = 0;

    if (!drag.ole || drag.own) return FALSE;
    pidls = calloc(count, sizeof(*pidls));
    children = calloc(count, sizeof(*children));
    for (i = 0; pidls && children && i < count; i++)
    {
        if (!desktop_path_answers(paths[i], FALSE) || !(pidls[known] = ILCreateFromPathW(paths[i]))) continue;
        children[known] = ILFindLastID(pidls[known]);
        known++;
    }
    if (known && SUCCEEDED(SHBindToParent(pidls[0], &IID_IShellFolder, (void **)&folder, NULL)))
    {
        if (FAILED(IShellFolder_GetUIObjectOf(folder, hwnd, known, children, &IID_IDataObject, NULL, (void **)&data))) data = NULL;
        IShellFolder_Release(folder);
    }
    for (i = 0; i < known; i++) ILFree(pidls[i]);
    free(pidls);
    free(children);
    if (!data) return FALSE;
    if (known == count) set_offsets(data, offsets, count);

    /* nobody waits here for a large copy into a folder window */
    if (SUCCEEDED(IDataObject_QueryInterface(data, &IID_IAsyncOperation, (void **)&async)))
    {
        IAsyncOperation_SetAsyncMode(async, TRUE);
        IAsyncOperation_Release(async);
    }
    drag.own = data;
    DoDragDrop(data, &desktop_source, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
    drag.own = NULL;
    IDataObject_Release(data);
    return TRUE;
}

void desktop_drag_register(HWND hwnd)
{
    HRESULT hr = OleInitialize(NULL);

    drag.ole = SUCCEEDED(hr);
    if (!drag.ole)
    {
        WARN("no OLE on the desktop's thread, %#lx\n", hr);
        return;
    }
    SetProcessReference(&process);
    if (FAILED(hr = RegisterDragDrop(hwnd, &desktop_target))) WARN("the desktop takes no drops, %#lx\n", hr);
}

void desktop_drag_revoke(HWND hwnd)
{
    if (!drag.ole) return;
    RevokeDragDrop(hwnd);
    leave_target();
    end_drag();
    OleUninitialize();
    drag.ole = FALSE;
}
