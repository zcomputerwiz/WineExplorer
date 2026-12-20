/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * Explicit Wayland proxy binding. All HWND operations run on its owning thread.
 */
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <wingdi.h>
#include <commctrl.h>
#include <winternl.h>
#include "wexhost_unix.h"
#include "wexhost.h"
#include "waylandhost.h"
#include "wexwayland.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(wexhost);

/* Optional in-process uxtheme contract. Keep building at the production Wine
 * pin, whose uxtheme simply ignores these properties. Never cross Wayland IPC. */
#ifndef WEX_WAYLAND_FRAME_OUTER_PROP
#define WEX_WAYLAND_FRAME_OUTER_PROP L"__wine_wayland_frame_outer_region"
#define WEX_WAYLAND_FRAME_MASK_UPDATING_PROP L"__wine_wayland_frame_mask_updating"
#endif
#ifndef WEX_WAYLAND_CAPTURE_REQUEST_PROP
#define WEX_WAYLAND_CAPTURE_REQUEST_PROP L"__wine_wayland_native_pointer_capture_request"
#endif
#ifndef WEX_WAYLAND_MAXIMIZE_REQUEST_PROP
#define WEX_WAYLAND_MAXIMIZE_REQUEST_PROP L"__wine_wayland_native_maximize_request"
#endif

#ifdef WEX_WAYLAND_RESIZE_PROTOCOL_PROP
struct deferred_key { struct deferred_key *next; MSG msg; };
#endif
struct host_binding
{
    struct host_binding *next;
    UINT64 window;
    HWND hwnd;
    ATOM native, controller;
    HRGN outer, mask;
    RECT client, bounds;
    unsigned refs, focus_depth;
    BOOL removed, updating, mask_dirty, mask_queued;
#ifdef WEX_WAYLAND_RESIZE_PROTOCOL_PROP
    unsigned resize_serial;
    BOOL resize_pending, resize_cancelled, terminal_pending, restore_pending;
    MSG terminal;
    struct deferred_key *keys, *keys_tail;
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    BOOL controlling, controller_armed, controller_loop, applying, intent_dirty, ready, request_sent, finishing;
    BOOL live_drag, undo, preview_changed, undo_restoring;
    BOOL programmatic, original_zoomed, focus_requested;
    WPARAM pending_command;
    unsigned next_serial, intent_serial, ready_serial, edges;
    DWORD controller_started;
    RECT original, original_client, margins, desired;
    UINT_PTR resize_timer;
#endif
#endif
};
static struct host_binding *bindings;
static DWORD binding_thread;
static UINT mask_message;
#ifdef WEX_WAYLAND_RESIZE_PROTOCOL_PROP
static UINT resize_message;
static HHOOK sizing_hook;
static struct host_binding *sizing_binding;
static void stop_sizing_filter(struct host_binding *binding);
static void clear_deferred_keys(struct host_binding *binding,BOOL replay);
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
static void controller_tick(struct host_binding *binding);
static void controller_stop(struct host_binding *binding);
static void controller_finish(struct host_binding *binding);
static void controller_restore(struct host_binding *binding);
#endif
#endif
static const UINT_PTR subclass_id = 0x57455848;
static LRESULT CALLBACK host_subclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                     UINT_PTR id, DWORD_PTR ref);

static void unref(struct host_binding *binding)
{
    if (--binding->refs) return;
    if (binding->native) GlobalDeleteAtom(binding->native);
    if (binding->controller) GlobalDeleteAtom(binding->controller);
    if (binding->outer) DeleteObject(binding->outer);
    if (binding->mask) DeleteObject(binding->mask);
#ifdef WEX_WAYLAND_RESIZE_PROTOCOL_PROP
    clear_deferred_keys(binding,FALSE);
#endif
    free(binding);
}
static struct host_binding *find_binding(UINT64 window)
{
    struct host_binding *binding;
    for (binding=bindings;binding;binding=binding->next)
        if (binding->window == window) return binding;
    return NULL;
}
/* The installed ring belongs to the bridge; any other region is a new shape
 * supplied by the window. Keep it separately so neither a later resize nor
 * release reinstalls the stale bind-time shape. NULL means no explicit shape. */
static BOOL refresh_shape(struct host_binding *binding, BOOL *changed)
{
    HRGN current=CreateRectRgn(0,0,0,0);
    HRGN difference;
    int type;
    if (!current) return FALSE;
    if (GetWindowRgn(binding->hwnd,current) == ERROR)
    { DeleteObject(current); current=NULL; }
    *changed=!binding->mask || !current || !EqualRgn(current,binding->mask);
    if (*changed && binding->mask && current)
    {
        /* Server round-tripping can split equivalent rectangles differently. */
        difference=CreateRectRgn(0,0,0,0);
        if (!difference) { DeleteObject(current); return FALSE; }
        type=CombineRgn(difference,current,binding->mask,RGN_XOR);
        DeleteObject(difference);
        if (type == ERROR) { DeleteObject(current); return FALSE; }
        *changed=type != NULLREGION;
    }
    if (*changed)
    {
        if (current && !SetPropW(binding->hwnd,WEX_WAYLAND_FRAME_OUTER_PROP,current))
        { DeleteObject(current); return FALSE; }
        if (!current) RemovePropW(binding->hwnd,WEX_WAYLAND_FRAME_OUTER_PROP);
        if (binding->outer) DeleteObject(binding->outer);
        binding->outer=current;
    }
    else if (current) DeleteObject(current);
    return TRUE;
}
static BOOL set_mask(HWND hwnd, HRGN region)
{
    BOOL result;
    if (!SetPropW(hwnd,WEX_WAYLAND_FRAME_MASK_UPDATING_PROP,(HANDLE)1)) return FALSE;
    /* Repaint asynchronously: synchronous themed painting could replace the
     * region while update_mask is still installing it. */
    result=SetWindowRgn(hwnd,region,FALSE);
    RemovePropW(hwnd,WEX_WAYLAND_FRAME_MASK_UPDATING_PROP);
    if (result) RedrawWindow(hwnd,NULL,NULL,RDW_FRAME|RDW_INVALIDATE);
    return result;
}
static void detach(struct host_binding *binding, BOOL destroying)
{
    struct host_binding **cursor;
    if (binding->removed) return;
    binding->removed = TRUE;
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    controller_stop(binding);
#endif
#ifdef WEX_WAYLAND_RESIZE_PROTOCOL_PROP
    stop_sizing_filter(binding);
#endif
    for (cursor=&bindings;*cursor;cursor=&(*cursor)->next)
        if (*cursor == binding) { *cursor=binding->next; break; }
    RemoveWindowSubclass(binding->hwnd,host_subclass,subclass_id);
    RemovePropW(binding->hwnd,WEX_WAYLAND_HOST_PROP);
    RemovePropW(binding->hwnd,WEX_WAYLAND_NATIVE_PROP);
    RemovePropW(binding->hwnd,WEX_WAYLAND_CONTROLLER_PROP);
    RemovePropW(binding->hwnd,WEX_WAYLAND_FOCUS_REQUEST_PROP);
    if (!destroying)
    {
        BOOL changed;
        SetWindowPos(binding->hwnd,NULL,0,0,0,0,
                     SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
        refresh_shape(binding,&changed);
        if (set_mask(binding->hwnd,binding->outer)) binding->outer=NULL;
    }
    RemovePropW(binding->hwnd,WEX_WAYLAND_FRAME_OUTER_PROP);
    RemovePropW(binding->hwnd,WEX_WAYLAND_FRAME_MASK_UPDATING_PROP);
    unref(binding); /* list reference; callback/caller retains its own */
}
static BOOL update_mask(struct host_binding *binding)
{
    RECT bounds, client;
    POINT origin={0};
    HRGN ring, hole, mask, previous;
    BOOL result, changed;
    if (binding->removed) return FALSE;
    if (binding->updating) { binding->mask_dirty=TRUE; return TRUE; }
    if (!GetWindowRect(binding->hwnd,&bounds) || !GetClientRect(binding->hwnd,&client) ||
        !ClientToScreen(binding->hwnd,&origin)) return FALSE;
    OffsetRect(&client,origin.x-bounds.left,origin.y-bounds.top);
    OffsetRect(&bounds,-bounds.left,-bounds.top);
    if (!refresh_shape(binding,&changed)) return FALSE;
    if (!changed && EqualRect(&client,&binding->client) && EqualRect(&bounds,&binding->bounds)) return TRUE;
    ring=CreateRectRgnIndirect(&bounds);
    hole=CreateRectRgnIndirect(&client);
    if (!ring || !hole) { if (ring) DeleteObject(ring); if (hole) DeleteObject(hole); return FALSE; }
    if (binding->outer) CombineRgn(ring,ring,binding->outer,RGN_AND);
    CombineRgn(ring,ring,hole,RGN_DIFF);
    DeleteObject(hole);
    mask=CreateRectRgn(0,0,0,0);
    if (!mask || CombineRgn(mask,ring,NULL,RGN_COPY) == ERROR)
    { if (mask) DeleteObject(mask); DeleteObject(ring); return FALSE; }
    previous=binding->mask;
    binding->mask=mask;
    binding->updating=TRUE;
    result=set_mask(binding->hwnd,ring);
    if (!result)
    { DeleteObject(ring); DeleteObject(mask); binding->mask=previous; }
    else
    {
        if (previous) DeleteObject(previous);
        binding->client=client; binding->bounds=bounds;
    }
    binding->updating=FALSE;
    /* Themed non-client painting may synchronously install a fresh outer
     * region inside SetWindowRgn. Reconcile after that call stack unwinds,
     * rather than silently losing that update or recursively repainting. */
    if (binding->mask_dirty && !binding->removed && !binding->mask_queued)
    {
        binding->mask_dirty=FALSE;
        binding->mask_queued=PostMessageW(binding->hwnd,mask_message,0,0);
        if (!binding->mask_queued) return FALSE;
    }
    return result && !binding->removed;
}
static void request_focus(struct host_binding *binding, ULONG_PTR target)
{
    if (binding->removed || GetForegroundWindow() != binding->hwnd) return;
    SetPropW(binding->hwnd,WEX_WAYLAND_FOCUS_REQUEST_PROP,(HANDLE)target);
    SetWindowPos(binding->hwnd,NULL,0,0,0,0,
                 SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
}
#ifdef WEX_WAYLAND_RESIZE_PROTOCOL_PROP
static void clear_deferred_keys(struct host_binding *binding,BOOL replay)
{
    struct deferred_key *key;
    while ((key=binding->keys))
    {
        binding->keys=key->next;
        if (replay) PostMessageW(binding->hwnd,key->msg.message,key->msg.wParam,key->msg.lParam);
        free(key);
    }
    binding->keys_tail=NULL;
}
static void replay_terminal(struct host_binding *binding)
{
    if (binding->terminal_pending && !binding->removed)
    {
        MSG terminal=binding->terminal;
        binding->terminal_pending=FALSE;
        PostMessageW(binding->hwnd,terminal.message,terminal.wParam,terminal.lParam);
        clear_deferred_keys(binding,GetForegroundWindow()==binding->hwnd);
    }
}
static void cancel_resize(struct host_binding *binding)
{
    if (binding->removed || binding->resize_cancelled) return;
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    if (binding->controlling && binding->undo_restoring) return;
    if (binding->controlling && binding->undo && !binding->request_sent && binding->preview_changed)
    { controller_restore(binding); return; }
#endif
    if (!binding->resize_pending) return;
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    if (binding->programmatic && !binding->request_sent)
    {
        binding->resize_pending=FALSE;
        controller_finish(binding);
        return;
    }
#endif
    binding->resize_cancelled=TRUE;
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    if (binding->controlling && !binding->request_sent)
    {
        binding->resize_pending=FALSE;
        controller_finish(binding);
        if (binding->controller_loop && !binding->terminal_pending)
        {
            binding->terminal_pending=TRUE;
            binding->terminal.message=WM_KEYDOWN; binding->terminal.wParam=VK_ESCAPE;
            binding->terminal.lParam=0;
        }
        replay_terminal(binding);
        return;
    }
#endif
    SetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_SERIAL_PROP,(HANDLE)(ULONG_PTR)
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
             (binding->controlling ? binding->intent_serial : binding->resize_serial));
#else
             binding->resize_serial);
#endif
    SetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_COMMAND_PROP,(HANDLE)WEX_WAYLAND_RESIZE_CANCEL);
    SetWindowPos(binding->hwnd,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
}
static LRESULT CALLBACK sizing_filter(int code,WPARAM wp,LPARAM lp)
{
    struct host_binding *binding=sizing_binding;
    MSG *msg=(MSG *)lp;
    LRESULT result;
    if (code!=MSGF_SIZE || !binding || binding->removed ||
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
        (binding->controlling && binding->finishing) ||
        (!binding->resize_pending && !(binding->controlling && binding->preview_changed)) ||
#else
        !binding->resize_pending ||
#endif
        GetCapture()!=binding->hwnd) return CallNextHookEx(NULL,code,wp,lp);
    binding->refs++;
    if (msg->message==WM_LBUTTONUP || (msg->message==WM_KEYDOWN &&
        (msg->wParam==VK_RETURN || msg->wParam==VK_ESCAPE)))
    {
        if (!binding->terminal_pending || (msg->message==WM_KEYDOWN && msg->wParam==VK_ESCAPE))
        {
            binding->terminal=*msg;
            binding->terminal_pending=TRUE;
        }
        if (msg->message==WM_KEYDOWN && msg->wParam==VK_ESCAPE)
        {
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
            if (binding->controlling) binding->undo=TRUE;
#endif
            cancel_resize(binding);
        }
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
        else if (binding->controlling && !binding->resize_pending)
        { controller_finish(binding); replay_terminal(binding); }
#endif
        result=1;
    }
    else if (binding->terminal_pending ||
             !((msg->message>=WM_KEYFIRST && msg->message<=WM_KEYLAST) ||
               (msg->message>=WM_MOUSEFIRST && msg->message<=WM_MOUSELAST)))
    {
        /* Retrieving button-up updates Wine's key state even though the hook
         * consumes it. Letting a subsequent timer/event reach defwnd's dispatch
         * branch would therefore exit the loop before publication. Dispatch
         * non-input here and consume the message even if that dispatch completes
         * the transaction or destroys the binding. Freeze motion/keys until the
         * saved terminal input is replayed. */
        if (binding->terminal_pending && msg->message>=WM_KEYFIRST && msg->message<=WM_KEYLAST)
        {
            struct deferred_key *key=calloc(1,sizeof(*key));
            if (key)
            {
                key->msg=*msg;
                if (binding->keys_tail) binding->keys_tail->next=key;
                else binding->keys=key;
                binding->keys_tail=key;
            }
            else cancel_resize(binding);
        }
        else if (!((msg->message>=WM_KEYFIRST && msg->message<=WM_KEYLAST) ||
              (msg->message>=WM_MOUSEFIRST && msg->message<=WM_MOUSELAST)))
        {
            TranslateMessage(msg);
            DispatchMessageW(msg);
        }
        result=1;
    }
    else result=CallNextHookEx(NULL,code,wp,lp);
    unref(binding);
    return result;
}
static void stop_sizing_filter(struct host_binding *binding)
{
    if (sizing_binding!=binding) return;
    UnhookWindowsHookEx(sizing_hook);
    sizing_hook=NULL; sizing_binding=NULL;
    binding->terminal_pending=FALSE;
    clear_deferred_keys(binding,FALSE);
    unref(binding);
}
static void start_sizing_filter(struct host_binding *binding)
{
    if (sizing_binding || (ULONG_PTR)GetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_PROTOCOL_PROP)<10) return;
    sizing_hook=SetWindowsHookExW(WH_MSGFILTER,sizing_filter,NULL,GetCurrentThreadId());
    if (sizing_hook) { sizing_binding=binding; binding->refs++; }
}
static void resize_transition(struct host_binding *binding,WPARAM serial,LPARAM stage)
{
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    if (binding->controlling && serial!=binding->intent_serial) return;
#endif
    if (stage==WEX_WAYLAND_RESIZE_ACCEPTED)
    {
        binding->resize_serial=serial;
        binding->resize_pending=TRUE;
        binding->resize_cancelled=FALSE;
    }
    else if (serial==binding->resize_serial &&
             (stage==WEX_WAYLAND_RESIZE_COMPLETE || stage==WEX_WAYLAND_RESIZE_CANCELLED ||
              stage==WEX_WAYLAND_RESIZE_FAILED))
    {
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
        if (binding->controlling) return; /* loop-level undo owns this completion */
#endif
        binding->resize_pending=FALSE;
        replay_terminal(binding);
        if (binding->restore_pending && !binding->focus_depth && !binding->removed)
        {
            binding->restore_pending=FALSE;
            if (stage!=WEX_WAYLAND_RESIZE_FAILED) request_focus(binding,WEX_WAYLAND_FOCUS_RESTORE_NATIVE);
        }
    }
}
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
static void controller_stop(struct host_binding *binding)
{
    BOOL programmatic=binding->programmatic;
    if (binding->resize_timer) KillTimer(binding->hwnd,binding->resize_timer);
    binding->resize_timer=0;
    binding->controlling=FALSE;
    binding->intent_dirty=FALSE;
    binding->ready=FALSE;
    binding->programmatic=FALSE;
    binding->pending_command=0;
    RemovePropW(binding->hwnd,WEX_WAYLAND_CAPTURE_REQUEST_PROP);
    if (programmatic)
    {
        if (!binding->removed)
        {
            SetPropW(binding->hwnd,WEX_WAYLAND_MAXIMIZE_REQUEST_PROP,(HANDLE)(ULONG_PTR)(IsZoomed(binding->hwnd)?1:2));
            SetWindowPos(binding->hwnd,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
            RemovePropW(binding->hwnd,WEX_WAYLAND_MAXIMIZE_REQUEST_PROP);
        }
        if (GetCapture()==binding->hwnd) ReleaseCapture();
        if (binding->focus_depth && !--binding->focus_depth)
            request_focus(binding,WEX_WAYLAND_FOCUS_RESTORE_NATIVE);
    }
}
static void controller_finish(struct host_binding *binding)
{
    if (!binding->controller_loop) controller_stop(binding);
    else
    {
        /* Protect the final accepted geometry from already-queued motion until
         * replayed terminal input reaches WM_EXITSIZEMOVE. */
        binding->finishing=TRUE;
        binding->intent_dirty=FALSE; binding->ready=FALSE;
        if (binding->resize_timer) KillTimer(binding->hwnd,binding->resize_timer);
        binding->resize_timer=0;
    }
}
static void controller_begin(struct host_binding *binding,BOOL interactive)
{
    RECT client;
    POINT origin={0};
    if ((interactive && (!binding->controller_armed || !sizing_hook)) || binding->controlling ||
        (ULONG_PTR)GetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_PROTOCOL_PROP)<10) return;
    if (!GetWindowRect(binding->hwnd,&binding->original) || !GetClientRect(binding->hwnd,&client) ||
        !ClientToScreen(binding->hwnd,&origin)) return;
    binding->margins.left=origin.x-binding->original.left;
    binding->margins.top=origin.y-binding->original.top;
    binding->margins.right=binding->original.right-origin.x-client.right;
    binding->margins.bottom=binding->original.bottom-origin.y-client.bottom;
    /* With a non-NULL HWND, zero remains the message's timer ID; SetTimer's
     * nonzero success return is not an allocated replacement for that zero. */
    if (!SetTimer(binding->hwnd,0x57455854,20,NULL)) return;
    binding->resize_timer=0x57455854;
    binding->controlling=TRUE; binding->controller_loop=interactive;
    binding->programmatic=!interactive; binding->focus_requested=FALSE;
    binding->original_zoomed=!!IsZoomed(binding->hwnd);
    binding->controller_started=GetTickCount();
    binding->finishing=FALSE;
    binding->undo=FALSE; binding->preview_changed=FALSE; binding->undo_restoring=FALSE;
    binding->original_client=client;
    OffsetRect(&binding->original_client,origin.x,origin.y);
    binding->live_drag=TRUE;
    SystemParametersInfoW(SPI_GETDRAGFULLWINDOWS,0,&binding->live_drag,0);
    binding->request_sent=FALSE; binding->resize_cancelled=FALSE;
    binding->next_serial=binding->resize_serial;
    if (!interactive)
    {
        binding->focus_depth++;
    }
}
static void controller_intent(struct host_binding *binding,WPARAM edge,const RECT *frame)
{
    static const unsigned edges[]={0,4,8,1,5,9,2,6,10};
    RECT rect=*frame, accepted;
    if (!binding->controlling || binding->finishing || binding->applying || binding->terminal_pending ||
        edge<1 || edge>8) return;
    rect.left+=binding->margins.left; rect.top+=binding->margins.top;
    rect.right-=binding->margins.right; rect.bottom-=binding->margins.bottom;
    if (rect.right<=rect.left || rect.bottom<=rect.top ||
        (EqualRect(&rect,&binding->desired) && (binding->intent_dirty || binding->request_sent))) return;
    /* A terminal can round the previous intent to the next pointer position.
     * Its acknowledged content already satisfies that position. Keep that
     * ready transaction: a duplicate configure may produce only an ack, then
     * time out and undo an otherwise successful outline resize (real foot). */
    if (binding->ready && binding->ready_serial==binding->intent_serial &&
        GetWindowRect(binding->hwnd,&accepted))
    {
        accepted.left+=binding->margins.left; accepted.top+=binding->margins.top;
        accepted.right-=binding->margins.right; accepted.bottom-=binding->margins.bottom;
        if (EqualRect(&rect,&accepted))
        {
            binding->desired=rect; binding->intent_dirty=FALSE;
            TRACE("host %p intent already satisfied by ready serial %u\n",binding->hwnd,binding->ready_serial);
            return;
        }
    }
    binding->desired=rect; binding->edges=edges[edge];
    if (!binding->request_sent && !binding->intent_dirty) binding->controller_started=GetTickCount();
    binding->intent_dirty=TRUE;
    /* Pending includes a queued intent, before a compositor acceptance. */
    binding->resize_pending=TRUE;
}
static void controller_command(struct host_binding *binding,unsigned serial,unsigned command)
{
    SetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_SERIAL_PROP,(HANDLE)(ULONG_PTR)serial);
    SetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_COMMAND_PROP,(HANDLE)(ULONG_PTR)command);
    SetWindowPos(binding->hwnd,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
}
static BOOL controller_maximize(struct host_binding *binding,WPARAM command)
{
    WINDOWPLACEMENT placement={sizeof(placement)};
    MONITORINFO monitor={sizeof(monitor)};
    RECT target, border={0};
    if (command==SC_MAXIMIZE)
    {
        if (!GetMonitorInfoW(MonitorFromWindow(binding->hwnd,MONITOR_DEFAULTTONEAREST),&monitor)) return FALSE;
        target=monitor.rcWork;
        AdjustWindowRectEx(&border,WS_BORDER|WS_THICKFRAME,FALSE,0);
        target.left+=border.left; target.top+=border.top;
        target.right+=border.right; target.bottom+=border.bottom;
    }
    else
    {
        if (!GetWindowPlacement(binding->hwnd,&placement)) return FALSE;
        target=placement.rcNormalPosition;
    }
    controller_begin(binding,FALSE);
    if (!binding->controlling) return FALSE;
    binding->pending_command=command;
    controller_intent(binding,WMSZ_BOTTOMRIGHT,&target);
    TRACE("host %p queued command %#Ix target %s\n",binding->hwnd,command,wine_dbgstr_rect(&target));
    return TRUE;
}
static void controller_restore(struct host_binding *binding)
{
    /* Per-request rollback restores the last published preview. Escape undoes
     * the whole Win32 gesture, so negotiate its original client as a fresh
     * transaction while retaining the same focus and capture. */
    binding->desired=binding->original_client;
    binding->undo_restoring=TRUE;
    binding->intent_dirty=TRUE; binding->resize_pending=TRUE;
    binding->request_sent=FALSE; binding->ready=FALSE;
    binding->resize_cancelled=FALSE;
    binding->controller_started=GetTickCount();
}
static void controller_tick(struct host_binding *binding)
{
    if (!binding->controlling || binding->finishing || binding->removed) return;
    if (binding->programmatic && GetForegroundWindow()==binding->hwnd)
    {
        if (GetCapture()!=binding->hwnd) SetCapture(binding->hwnd);
        if (!binding->focus_requested)
        {
            binding->focus_requested=TRUE;
            request_focus(binding,WEX_WAYLAND_FOCUS_FRAME);
        }
        else if ((ULONG_PTR)GetPropW(binding->hwnd,WEX_WAYLAND_FOCUS_PROP)==WEX_WAYLAND_FOCUS_FRAME &&
                 !GetPropW(binding->hwnd,WEX_WAYLAND_CAPTURE_PROP))
        {
            SetPropW(binding->hwnd,WEX_WAYLAND_CAPTURE_REQUEST_PROP,(HANDLE)1);
            SetWindowPos(binding->hwnd,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        }
    }
    if (binding->resize_pending && !binding->request_sent && GetTickCount()-binding->controller_started>2000)
    { cancel_resize(binding); return; }
    if (binding->intent_dirty && !binding->resize_cancelled && GetCapture()==binding->hwnd &&
        (ULONG_PTR)GetPropW(binding->hwnd,WEX_WAYLAND_FOCUS_PROP)==WEX_WAYLAND_FOCUS_FRAME &&
        GetPropW(binding->hwnd,WEX_WAYLAND_CAPTURE_PROP))
    {
        RECT rect=binding->desired;
        binding->intent_dirty=FALSE; binding->ready=FALSE;
        if (!++binding->next_serial) ++binding->next_serial;
        binding->intent_serial=binding->next_serial;
        binding->request_sent=TRUE;
        SetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_X_PROP,(HANDLE)(LONG_PTR)rect.left);
        SetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_Y_PROP,(HANDLE)(LONG_PTR)rect.top);
        SetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_WIDTH_PROP,(HANDLE)(LONG_PTR)(rect.right-rect.left));
        SetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_HEIGHT_PROP,(HANDLE)(LONG_PTR)(rect.bottom-rect.top));
        SetPropW(binding->hwnd,WEX_WAYLAND_RESIZE_EDGES_PROP,(HANDLE)(ULONG_PTR)binding->edges);
        if (binding->programmatic && binding->pending_command)
            SetPropW(binding->hwnd,WEX_WAYLAND_MAXIMIZE_REQUEST_PROP,
                     (HANDLE)(ULONG_PTR)(binding->pending_command==SC_MAXIMIZE?1:2));
        controller_command(binding,binding->intent_serial,WEX_WAYLAND_RESIZE_REQUEST);
    }
    if (binding->ready && binding->ready_serial==binding->intent_serial &&
        (binding->live_drag || binding->terminal_pending || binding->resize_cancelled || !binding->controller_loop))
        controller_command(binding,binding->intent_serial,WEX_WAYLAND_RESIZE_COMMIT);
}
static void controller_event(struct host_binding *binding,WPARAM serial,LPARAM stage)
{
    RECT rect;
    HWND hwnd=binding->hwnd;
    if (!binding->controlling || serial!=binding->intent_serial) return;
    TRACE("host %p resize %Iu stage %Id programmatic %d\n",hwnd,serial,stage,binding->programmatic);
    if (stage==WEX_WAYLAND_RESIZE_UNAVAILABLE && binding->resize_serial!=serial)
    {
        binding->resize_pending=FALSE;
        controller_finish(binding);
        RemovePropW(hwnd,WEX_WAYLAND_RESIZE_ENABLE_PROP);
        if (!binding->terminal_pending)
        {
            binding->terminal_pending=TRUE;
            binding->terminal.message=WM_KEYDOWN; binding->terminal.wParam=VK_ESCAPE;
            binding->terminal.lParam=0;
        }
        replay_terminal(binding);
        return;
    }
    if (stage==WEX_WAYLAND_RESIZE_NATIVE_READY)
    {
        rect.left=(LONG)(ULONG_PTR)GetPropW(hwnd,WEX_WAYLAND_RESIZE_EVENT_X_PROP);
        rect.top=(LONG)(ULONG_PTR)GetPropW(hwnd,WEX_WAYLAND_RESIZE_EVENT_Y_PROP);
        rect.right=(LONG)(ULONG_PTR)GetPropW(hwnd,WEX_WAYLAND_RESIZE_EVENT_WIDTH_PROP);
        rect.bottom=(LONG)(ULONG_PTR)GetPropW(hwnd,WEX_WAYLAND_RESIZE_EVENT_HEIGHT_PROP);
        TRACE("host %p native-ready client %s margins %s\n",hwnd,wine_dbgstr_rect(&rect),wine_dbgstr_rect(&binding->margins));
        binding->applying=TRUE;
        if (binding->programmatic && binding->resize_cancelled && !!IsZoomed(hwnd)!=binding->original_zoomed)
            DefSubclassProc(hwnd,WM_SYSCOMMAND,binding->original_zoomed?SC_MAXIMIZE:SC_RESTORE,0);
        if (binding->pending_command && !binding->resize_cancelled)
        {
            WPARAM command=binding->pending_command;
            binding->pending_command=0;
            /* The native response is held now. Apply Win32's normal state and
             * placement before painting/publishing the matching frame. */
            DefSubclassProc(hwnd,WM_SYSCOMMAND,command,0);
        }
        SetWindowPos(hwnd,NULL,rect.left-binding->margins.left,rect.top-binding->margins.top,
            rect.right+binding->margins.left+binding->margins.right,
            rect.bottom+binding->margins.top+binding->margins.bottom,SWP_NOZORDER|SWP_NOACTIVATE);
        binding->applying=FALSE;
        if (!binding->removed) RedrawWindow(hwnd,NULL,NULL,RDW_FRAME|RDW_INVALIDATE|RDW_UPDATENOW);
        GdiFlush();
        if (binding->programmatic)
        {
            RECT current;
            GetWindowRect(hwnd,&current);
            TRACE("host %p painted frame %s\n",hwnd,wine_dbgstr_rect(&current));
        }
        binding->ready_serial=serial; binding->ready=TRUE;
    }
    else if (stage==WEX_WAYLAND_RESIZE_ROLLING_BACK)
    {
        binding->resize_cancelled=TRUE; binding->intent_dirty=FALSE; binding->ready=FALSE;
        /* A compositor timeout can roll back while the user is still holding
         * the pointer. Exit the loop after restoring the original group rather
         * than falling through to uncoordinated Win32 sizing. */
        if (binding->controller_loop && GetCapture()==hwnd &&
            (ULONG_PTR)GetPropW(hwnd,WEX_WAYLAND_FOCUS_PROP)==WEX_WAYLAND_FOCUS_FRAME && !binding->terminal_pending)
        {
            binding->undo=TRUE;
            binding->terminal_pending=TRUE;
            binding->terminal.message=WM_KEYDOWN; binding->terminal.wParam=VK_ESCAPE;
            binding->terminal.lParam=0;
        }
    }
    else if (stage==WEX_WAYLAND_RESIZE_COMPLETE || stage==WEX_WAYLAND_RESIZE_CANCELLED ||
             stage==WEX_WAYLAND_RESIZE_FAILED)
    {
        RECT current;
        binding->ready=FALSE; binding->request_sent=FALSE;
        binding->resize_pending=binding->intent_dirty;
        GetWindowRect(hwnd,&current);
        binding->preview_changed=!EqualRect(&current,&binding->original);
        if (stage==WEX_WAYLAND_RESIZE_FAILED)
        {
            binding->resize_pending=FALSE;
            binding->terminal_pending=FALSE;
            /* Quarantine the broken hosted path. Normal native rendering/input
             * remains available; a late frame refresh must not readopt it. */
            RemovePropW(hwnd,WEX_WAYLAND_HOST_PROP);
            RemovePropW(hwnd,WEX_WAYLAND_RESIZE_ENABLE_PROP);
            RemovePropW(hwnd,WEX_WAYLAND_FOCUS_REQUEST_PROP);
            SetWindowPos(hwnd,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
            clear_deferred_keys(binding,FALSE);
            controller_finish(binding);
            if (binding->controller_loop) PostMessageW(hwnd,WM_CANCELMODE,0,0);
            return;
        }
        if (binding->undo && binding->preview_changed && binding->controller_loop &&
            GetCapture()==hwnd && GetForegroundWindow()==hwnd)
        {
            if (!binding->undo_restoring) { controller_restore(binding); return; }
            /* A client can refuse a formerly valid original size after its
             * constraints change. Do not endlessly re-request it or publish a
             * mismatched frame: fall back to the ordinary native scene. */
            RemovePropW(hwnd,WEX_WAYLAND_HOST_PROP);
            RemovePropW(hwnd,WEX_WAYLAND_RESIZE_ENABLE_PROP);
            SetWindowPos(hwnd,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
        }
        if (!binding->controller_loop || binding->terminal_pending || binding->undo)
        {
            if (binding->intent_dirty && !binding->resize_cancelled) return;
            binding->resize_pending=FALSE;
            controller_finish(binding);
            if (binding->controller_loop) replay_terminal(binding);
            else { binding->terminal_pending=FALSE; clear_deferred_keys(binding,FALSE); }
            if (binding->restore_pending && !binding->focus_depth)
            {
                binding->restore_pending=FALSE;
                request_focus(binding,WEX_WAYLAND_FOCUS_RESTORE_NATIVE);
            }
        }
    }
}
#endif
#endif
static LRESULT CALLBACK host_subclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                     UINT_PTR id, DWORD_PTR ref)
{
    struct host_binding *binding=(struct host_binding *)ref;
    LRESULT result;
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    BOOL selecting_size=FALSE;
#endif
    binding->refs++;
#ifdef WEX_WAYLAND_RESIZE_PROTOCOL_PROP
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    if (msg==WM_SYSCOMMAND)
    {
        TRACE("host %p command %#Ix style %#lx group %p\n",hwnd,wp,GetWindowLongW(hwnd,GWL_STYLE),
              GetPropW(hwnd,WEX_WAYLAND_GROUP_PROP));
        if (((wp&0xfff0)==SC_MAXIMIZE || ((wp&0xfff0)==SC_RESTORE && IsZoomed(hwnd))) &&
            !IsIconic(hwnd) && !binding->controlling && GetPropW(hwnd,WEX_WAYLAND_RESIZE_ENABLE_PROP) &&
            /* a full-screen host's restore and maximize belong to the shell (it leaves full screen first): the
             * controller would restore it from the maximized state it keeps underneath (BINT-24 sc) */
            !GetPropW(hwnd,WEX_FULLSCREEN_HOST_PROP) &&
            (ULONG_PTR)GetPropW(hwnd,WEX_WAYLAND_GROUP_PROP)==WEX_WAYLAND_GROUP_ACTIVE &&
            controller_maximize(binding,wp&0xfff0))
        {
            unref(binding);
            return 0;
        }
        binding->controller_armed=(wp&0xfff0)==SC_SIZE && GetPropW(hwnd,WEX_WAYLAND_RESIZE_ENABLE_PROP);
        /* Keyboard Size chooses its first edge before WM_ENTERSIZEMOVE. Give
         * that selector physical keyboard focus without stealing foreground. */
        if (binding->controller_armed && !(wp&0x000f))
        {
            selecting_size=TRUE;
            if (!binding->focus_depth++) request_focus(binding,WEX_WAYLAND_FOCUS_FRAME);
        }
    }
    if (msg==WM_TIMER && binding->controlling && wp==binding->resize_timer) controller_tick(binding);
    if (msg==WM_WINDOWPOSCHANGING && binding->controlling &&
        (binding->controller_loop || binding->finishing || binding->programmatic) && !binding->applying)
        ((WINDOWPOS *)lp)->flags|=SWP_NOMOVE|SWP_NOSIZE;
#endif
    if (msg==resize_message) resize_transition(binding,wp,lp);
    if (msg==WM_ENTERSIZEMOVE) start_sizing_filter(binding);
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    if (msg==resize_message) controller_event(binding,wp,lp);
    if (msg==WM_ENTERSIZEMOVE) controller_begin(binding,TRUE);
    if (msg==WM_EXITSIZEMOVE)
    {
        binding->controller_loop=FALSE;
        /* Non-full dragging applies its final desired rectangle after this
         * notification. Keep the accepted geometry latched until the enclosing
         * WM_SYSCOMMAND returns, so constrained native sizes are not overwritten. */
        if (!binding->resize_pending && !binding->controller_armed) controller_stop(binding);
    }
#endif
    if (msg==WM_EXITSIZEMOVE) stop_sizing_filter(binding);
    if (msg==WM_CANCELMODE || (msg==WM_CAPTURECHANGED && (HWND)lp!=hwnd
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
        && !(binding->programmatic && !binding->request_sent)
#endif
        )) cancel_resize(binding);
#endif
    if (msg == mask_message)
    {
        binding->mask_queued=FALSE;
        binding->mask_dirty=FALSE;
        update_mask(binding);
    }
    if (msg == WM_ENTERMENULOOP || msg == WM_ENTERSIZEMOVE)
    {
        if (!binding->focus_depth++) request_focus(binding,WEX_WAYLAND_FOCUS_FRAME);
    }
    else if (msg == WM_EXITMENULOOP || msg == WM_EXITSIZEMOVE)
    {
        if (binding->focus_depth && !--binding->focus_depth)
#ifdef WEX_WAYLAND_RESIZE_PROTOCOL_PROP
        {
            if (binding->resize_pending) binding->restore_pending=TRUE;
            else request_focus(binding,WEX_WAYLAND_FOCUS_RESTORE_NATIVE);
        }
#else
            request_focus(binding,WEX_WAYLAND_FOCUS_RESTORE_NATIVE);
#endif
    }
    else if (msg == WM_NCDESTROY) detach(binding,TRUE);
    result=DefSubclassProc(hwnd,msg,wp,lp);
#ifdef WEX_WAYLAND_RESIZE_ENABLE_PROP
    if (msg==WM_SIZING && !binding->removed) controller_intent(binding,wp,(RECT *)lp);
    if (msg==WM_SYSCOMMAND)
    {
        binding->controller_armed=FALSE;
        if (!binding->controller_loop && !binding->resize_pending) controller_stop(binding);
        if (selecting_size && binding->focus_depth && !--binding->focus_depth)
        {
            if (binding->resize_pending) binding->restore_pending=TRUE;
            else request_focus(binding,WEX_WAYLAND_FOCUS_RESTORE_NATIVE);
        }
    }
#endif
    /* The window procedure may refresh its outer shape during this message. */
    if (msg == WM_WINDOWPOSCHANGED && !binding->removed) update_mask(binding);
    unref(binding);
    return result;
}

DWORD wayland_host_bind(UINT64 window, HWND host)
{
    struct wm_binding_params params={0};
    struct host_binding *binding;
    DWORD result, pid;
    if (GetWindowThreadProcessId(host,&pid) != GetCurrentThreadId() || pid != GetCurrentProcessId() ||
        (bindings && binding_thread != GetCurrentThreadId())) return ERROR_INVALID_THREAD_ID;
    if (!mask_message && !(mask_message=RegisterWindowMessageW(L"__wine_wexhost_refresh_frame_mask")))
        return ERROR_NOT_ENOUGH_MEMORY;
#ifdef WEX_WAYLAND_RESIZE_PROTOCOL_PROP
    if (!resize_message && !(resize_message=RegisterWindowMessageW(WEX_WAYLAND_RESIZE_EVENT_MESSAGE)))
        return ERROR_NOT_ENOUGH_MEMORY;
#endif
    if ((binding=find_binding(window)))
    {
        if (binding->hwnd != host) return ERROR_BUSY;
        return (ULONG_PTR)GetPropW(host,WEX_WAYLAND_GROUP_PROP) == WEX_WAYLAND_GROUP_ACTIVE ?
               ERROR_SUCCESS : ERROR_IO_PENDING;
    }
    for (binding=bindings;binding;binding=binding->next)
        if (binding->hwnd == host) return ERROR_BUSY;
    if (GetPropW(host,WEX_WAYLAND_NATIVE_PROP) || GetPropW(host,WEX_WAYLAND_CONTROLLER_PROP) ||
        GetPropW(host,WEX_WAYLAND_HOST_PROP) || GetPropW(host,WEX_WAYLAND_FRAME_OUTER_PROP) ||
        GetPropW(host,WEX_WAYLAND_FRAME_MASK_UPDATING_PROP)) return ERROR_ALREADY_EXISTS;
    params.window=window;
    WEXHOST_CALL(wm_binding,&params);
    if (params.err) return params.err;
    if (!(binding=calloc(1,sizeof(*binding)))) return ERROR_NOT_ENOUGH_MEMORY;
    binding->refs=2; /* list plus this call */
    binding->window=window; binding->hwnd=host;
    binding->native=GlobalAddAtomA(params.token);
    binding->controller=GlobalAddAtomA(params.controller);
    binding->next=bindings; bindings=binding; binding_thread=GetCurrentThreadId();
    result=ERROR_NOT_ENOUGH_MEMORY;
    if (!binding->native || !binding->controller ||
        !SetWindowSubclass(host,host_subclass,subclass_id,(DWORD_PTR)binding)) goto failed;
    if (!SetPropW(host,WEX_WAYLAND_NATIVE_PROP,(HANDLE)(ULONG_PTR)binding->native) ||
        !SetPropW(host,WEX_WAYLAND_CONTROLLER_PROP,(HANDLE)(ULONG_PTR)binding->controller) ||
        !SetPropW(host,WEX_WAYLAND_HOST_PROP,(HANDLE)1) || !update_mask(binding)) goto failed;
    SetWindowPos(host,NULL,0,0,0,0,
                 SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
    result=binding->removed ? ERROR_INVALID_WINDOW_HANDLE : ERROR_IO_PENDING;
    unref(binding);
    return result;
failed:
    detach(binding,FALSE);
    unref(binding);
    return result;
}
DWORD wayland_host_configure(UINT64 window)
{
    struct host_binding *binding;
    DWORD result;
    if (bindings && binding_thread != GetCurrentThreadId()) return ERROR_INVALID_THREAD_ID;
    if (!(binding=find_binding(window))) return ERROR_INVALID_WINDOW_HANDLE;
    binding->refs++;
    result=update_mask(binding) ? ERROR_SUCCESS : ERROR_INVALID_WINDOW_HANDLE;
    unref(binding);
    return result;
}
DWORD wayland_host_release(UINT64 window)
{
    struct host_binding *binding;
    if (bindings && binding_thread != GetCurrentThreadId()) return ERROR_INVALID_THREAD_ID;
    if (!(binding=find_binding(window))) return ERROR_SUCCESS;
    binding->refs++; detach(binding,FALSE); unref(binding);
    return ERROR_SUCCESS;
}
void wayland_host_stop(void)
{
    if (bindings && binding_thread != GetCurrentThreadId()) return;
    while (bindings) wayland_host_release(bindings->window);
}
