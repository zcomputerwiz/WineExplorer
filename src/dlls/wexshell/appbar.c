/*
 * SHAppBarMessage implementation
 *
 * Copyright 2008 Vincent Povirk for CodeWeavers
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
 *
 * TODO: freedesktop _NET_WM_STRUT integration
 *
 * TODO: find when a fullscreen app is in the foreground and send FULLSCREENAPP
 *  notifications
 *
 * TODO: ABM_GETAUTOHIDEBAREX, ABM_SETAUTOHIDEBAREX (hidden bars by monitor)
 *
 * The work areas follow the bars as on Windows 11 (BINT-113, measured with scripts/appbar-room-probe.c,
 * docs/WINDOWS_APPBARS.md).
 */

#include "windows.h"
#include "shellapi.h"
#include "wexwayland.h"
#include "wine/debug.h"
#include "explorer_private.h"

#include "wine/list.h"

WINE_DEFAULT_DEBUG_CHANNEL(appbar);

/* Shared with the built-in taskbar. Scalar properties are inert on X11. */
void appbar_publish_reservation(HWND hwnd, UINT edge, UINT size)
{
    static const UINT edges[] = {WEX_WAYLAND_EDGE_LEFT, WEX_WAYLAND_EDGE_TOP,
                                WEX_WAYLAND_EDGE_RIGHT, WEX_WAYLAND_EDGE_BOTTOM};
    SetPropW(hwnd, WEX_WAYLAND_ROLE_PROP, (HANDLE)WEX_WAYLAND_SHELL);
    SetPropW(hwnd, WEX_WAYLAND_EDGE_PROP, (HANDLE)(ULONG_PTR)(size && edge < 4 ? edges[edge] : 0));
    SetPropW(hwnd, WEX_WAYLAND_SIZE_PROP, (HANDLE)(ULONG_PTR)size);
}

struct appbar_data_msg  /* platform-independent data */
{
    LONG      hWnd;
    UINT      uCallbackMessage;
    UINT      uEdge;
    RECT      rc;
    ULONGLONG lParam;
};

struct appbar_cmd
{
    ULONG  return_map;
    DWORD  return_process;
    struct appbar_data_msg abd;
};

struct appbar_response
{
    ULONGLONG result;
    struct appbar_data_msg abd;
};

static HWND appbarmsg_window = NULL;

struct appbar_data
{
    struct list entry;
    HWND hwnd;
    UINT callback_msg;
    UINT edge;
    RECT rc;
    BOOL space_reserved;
    UINT published;             /* what the Wayland compositor is told */
};

static struct list appbars = LIST_INIT(appbars);
static HWND autohide_bars[4];   /* by edge; a bar need not be on the list for this */
static RECT taskbar_rect;       /* where the taskbar is, or comes when it is hidden */
static BOOL taskbar_reserves;
static BOOL taskbar_known;      /* it has been placed once: this shell draws one, and the work areas are its business */

#define WM_APPBAR_UPDATE (WM_APP + 1)   /* the work areas, when the program that moved a bar has its answer */
#define WM_APPBAR_CHANGED (WM_APP + 2)  /* from the thread that sets them: they are set, and everybody has been told */
#define IDT_APPBAR_GONE 1

#ifndef ABM_SETSTATE
#define ABM_SETSTATE 10
#endif

static struct appbar_data* get_appbar(HWND hwnd)
{
    struct appbar_data* data;

    LIST_FOR_EACH_ENTRY(data, &appbars, struct appbar_data, entry)
    {
        if (data->hwnd == hwnd)
            return data;
    }

    return NULL;
}

/* let the driver of the bar's window look at its reservation again. The program is waiting for the answer to its
 * SHAppBarMessage and takes no messages until then, so this must not wait for it in turn. */
static void refresh_appbar_window(HWND hwnd)
{
    SetWindowPos(hwnd, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

/* send_poschanged: send ABN_POSCHANGED to every appbar except one */
static void send_poschanged(HWND hwnd)
{
    struct appbar_data* data;
    LIST_FOR_EACH_ENTRY(data, &appbars, struct appbar_data, entry)
    {
        if (data->hwnd != hwnd)
        {
            PostMessageW(data->hwnd, data->callback_msg, ABN_POSCHANGED, 0);
        }
    }
}

/* ABN_FULLSCREENAPP to every appbar: the foreground window is (or no longer is) a full-screen window on the taskbar's monitor */
void appbar_notify_fullscreen(BOOL on)
{
    struct appbar_data* data;
    LIST_FOR_EACH_ENTRY(data, &appbars, struct appbar_data, entry)
        PostMessageW(data->hwnd, data->callback_msg, ABN_FULLSCREENAPP, on);
}

/* a bar's rectangle may be empty or inside out (the space left for it): its middle says which monitor it is on */
static HMONITOR monitor_from_bar( const RECT *rect )
{
    POINT pt = { rect->left + (rect->right - rect->left) / 2, rect->top + (rect->bottom - rect->top) / 2 };
    return MonitorFromPoint( pt, MONITOR_DEFAULTTONEAREST );
}

/* move in the side that corresponds to the bar's edge */
static void cut_bar( RECT *rect, UINT edge, const RECT *bar )
{
    switch (edge)
    {
    case ABE_BOTTOM:
        rect->bottom = min(rect->bottom, bar->top);
        break;
    case ABE_LEFT:
        rect->left = max(rect->left, bar->right);
        break;
    case ABE_RIGHT:
        rect->right = min(rect->right, bar->left);
        break;
    case ABE_TOP:
        rect->top = max(rect->top, bar->bottom);
        break;
    }
}

/* whether a bar gives way to another one: at the same edge the one that asks to be farther in, or as far out; at different
 * ones those at the sides, which stand between the bars at the top and the bottom */
static BOOL gives_way( UINT edge, const RECT *rect, UINT other_edge, const RECT *other )
{
    if (edge != other_edge)
        return (edge == ABE_LEFT || edge == ABE_RIGHT) && (other_edge == ABE_TOP || other_edge == ABE_BOTTOM);
    switch (edge)
    {
    case ABE_LEFT: return rect->left >= other->left;
    case ABE_TOP: return rect->top >= other->top;
    case ABE_RIGHT: return rect->right <= other->right;
    default: return rect->bottom <= other->bottom;
    }
}

/* appbar_cliprect: cut out parts of the rectangle that interfere with existing appbars and the taskbar */
static void appbar_cliprect( HWND hwnd, UINT edge, RECT *rect )
{
    HMONITOR monitor = monitor_from_bar( rect );
    const RECT asked = *rect;
    struct appbar_data* data;

    if (edge > ABE_BOTTOM) return;
    /* the taskbar is always outermost */
    if (taskbar_reserves && edge != ABE_TOP && monitor_from_bar( &taskbar_rect ) == monitor)
        cut_bar( rect, ABE_BOTTOM, &taskbar_rect );
    LIST_FOR_EACH_ENTRY(data, &appbars, struct appbar_data, entry)
    {
        if (data->hwnd == hwnd || !data->space_reserved || monitor_from_bar( &data->rc ) != monitor) continue;
        if (gives_way( edge, &asked, data->edge, &data->rc )) cut_bar( rect, data->edge, &data->rc );
    }
}

struct monitor_work
{
    HMONITOR monitor;
    MONITORINFO info;
};

struct monitor_works
{
    UINT count;
    struct monitor_work works[16];
};

static BOOL CALLBACK collect_monitor( HMONITOR monitor, HDC hdc, RECT *rect, LPARAM lparam )
{
    struct monitor_works *all = (struct monitor_works *)lparam;
    struct monitor_work *work = &all->works[all->count];

    work->monitor = monitor;
    work->info.cbSize = sizeof(work->info);
    if (GetMonitorInfoW( monitor, &work->info )) all->count++;
    return all->count < ARRAY_SIZE(all->works);
}

/* how far a bar reaches into its monitor from its edge */
static int bar_depth( UINT edge, const RECT *rect )
{
    MONITORINFO info = { sizeof(info) };

    if (!GetMonitorInfoW( monitor_from_bar( rect ), &info )) return 0;
    switch (edge)
    {
    case ABE_LEFT: return max( 0, rect->right - info.rcMonitor.left );
    case ABE_TOP: return max( 0, rect->bottom - info.rcMonitor.top );
    case ABE_RIGHT: return max( 0, info.rcMonitor.right - rect->left );
    case ABE_BOTTOM: return max( 0, info.rcMonitor.bottom - rect->top );
    default: return 0;
    }
}

/* The Wayland compositor adds up what the windows at an edge reserve: each bar gives what it reaches beyond those before it */
static void publish_reservations(void)
{
    struct appbar_data *data, *other;

    LIST_FOR_EACH_ENTRY(data, &appbars, struct appbar_data, entry)
    {
        int depth, before = 0;
        UINT size;

        if (!data->space_reserved) continue;
        if (data->edge == ABE_BOTTOM && taskbar_reserves && monitor_from_bar( &taskbar_rect ) == monitor_from_bar( &data->rc ))
            before = bar_depth( ABE_BOTTOM, &taskbar_rect );
        LIST_FOR_EACH_ENTRY(other, &appbars, struct appbar_data, entry)
        {
            if (other == data) break;
            if (other->space_reserved && other->edge == data->edge && monitor_from_bar( &other->rc ) == monitor_from_bar( &data->rc ))
                before = max( before, bar_depth( other->edge, &other->rc ));
        }
        depth = bar_depth( data->edge, &data->rc );
        size = depth > before ? depth - before : 0;
        /* the edge in the upper half: another edge is another reservation */
        if (data->published == MAKELONG( size, data->edge + 1 )) continue;
        data->published = MAKELONG( size, data->edge + 1 );
        appbar_publish_reservation( data->hwnd, data->edge, size );
        refresh_appbar_window( data->hwnd );
    }
}

/* The work areas are set on a thread of their own: Wine asks every maximized window for its size and waits for the answer
 * without a limit, and then up to two seconds for each window that is told, and the taskbar must not stand still for that.
 * One set at a time; the newest one replaces one that waits. */
static CRITICAL_SECTION work_cs;
static HANDLE work_event;
static struct monitor_works next_works;
static BOOL works_waiting, works_busy;
static DPI_AWARENESS_CONTEXT shell_context;
static HDESK shell_desk;

static BOOL take_works( struct monitor_works *works )
{
    BOOL ret;

    EnterCriticalSection( &work_cs );
    if ((ret = works_waiting)) *works = next_works;
    works_waiting = FALSE;
    works_busy = ret;
    LeaveCriticalSection( &work_cs );
    return ret;
}

static BOOL newer_works_wait(void)
{
    BOOL ret;

    EnterCriticalSection( &work_cs );
    ret = works_waiting;
    LeaveCriticalSection( &work_cs );
    return ret;
}

static DWORD CALLBACK work_area_thread( void *arg )
{
    struct monitor_works works;
    BOOL changed = FALSE;
    UINT i;

    SetThreadDesktop( shell_desk );
    SetThreadDpiAwarenessContext( shell_context );   /* the rectangles are the shell's */
    for (;;)
    {
        if (!take_works( &works ))
        {
            /* after WM_SETTINGCHANGE, as on Windows */
            if (changed) PostMessageW( appbarmsg_window, WM_APPBAR_CHANGED, 0, 0 );
            changed = FALSE;
            WaitForSingleObject( work_event, INFINITE );
            continue;
        }
        for (i = 0; i < works.count && !newer_works_wait(); i++)
        {
            MONITORINFO now = { sizeof(now) };
            RECT *work = &works.works[i].info.rcWork;

            /* another mode since then: the taskbar is placed again for it */
            if (!GetMonitorInfoW( works.works[i].monitor, &now ) ||
                !EqualRect( &now.rcMonitor, &works.works[i].info.rcMonitor )) continue;
            /* Equal after it was set, because this thread is per-monitor aware as the shell is. A rounded rectangle never
             * would be, and a bar that answers ABN_POSCHANGED with ABM_SETPOS would keep this going for ever. */
            if (EqualRect( &now.rcWork, work )) continue;
            TRACE( "work area %s\n", wine_dbgstr_rect( work ));
            /* TRUE: maximized windows follow. Without SPIF_UPDATEINIFILE Wine tells nobody. */
            if (SystemParametersInfoW( SPI_SETWORKAREA, TRUE, work, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE )) changed = TRUE;
        }
    }
    return 0;
}

static BOOL start_work_area_thread(void)
{
    HANDLE thread;

    if (work_event) return TRUE;
    shell_context = GetThreadDpiAwarenessContext();
    shell_desk = GetThreadDesktop( GetCurrentThreadId() );
    if (!(work_event = CreateEventW( NULL, FALSE, FALSE, NULL ))) return FALSE;
    InitializeCriticalSection( &work_cs );
    if ((thread = CreateThread( NULL, 0, work_area_thread, NULL, 0, NULL )))
    {
        CloseHandle( thread );
        return TRUE;
    }
    ERR( "no thread for the work areas\n" );
    DeleteCriticalSection( &work_cs );
    CloseHandle( work_event );
    work_event = NULL;
    return FALSE;
}

/* each monitor's work area is what the taskbar and the bars leave of it */
static void update_work_areas(void)
{
    struct monitor_works all = { 0 };
    struct appbar_data *data;
    BOOL differs = FALSE;
    UINT i;

    publish_reservations();
    if (!taskbar_known || !start_work_area_thread()) return;
    EnumDisplayMonitors( 0, NULL, collect_monitor, (LPARAM)&all );
    for (i = 0; i < all.count; i++)
    {
        RECT work = all.works[i].info.rcMonitor;

        if (taskbar_reserves && monitor_from_bar( &taskbar_rect ) == all.works[i].monitor)
            cut_bar( &work, ABE_BOTTOM, &taskbar_rect );
        LIST_FOR_EACH_ENTRY(data, &appbars, struct appbar_data, entry)
            if (data->space_reserved && monitor_from_bar( &data->rc ) == all.works[i].monitor)
                cut_bar( &work, data->edge, &data->rc );
        /* bars that leave nothing get nothing */
        if (IsRectEmpty( &work ) || EqualRect( &work, &all.works[i].info.rcWork )) continue;
        all.works[i].info.rcWork = work;
        differs = TRUE;
    }
    EnterCriticalSection( &work_cs );
    /* an older set that is not done yet may still change what is right now */
    if (differs || works_waiting || works_busy)
    {
        next_works = all;
        works_waiting = TRUE;
        SetEvent( work_event );
    }
    LeaveCriticalSection( &work_cs );
}

/* the taskbar's place (that of the hidden one is where it comes), and whether it takes it out of the work area */
void appbar_taskbar_placed( const RECT *rect, BOOL reserves )
{
    taskbar_rect = *rect;
    taskbar_reserves = reserves;
    taskbar_known = TRUE;
    update_work_areas();
}

/* a bar whose window is gone without ABM_REMOVE leaves its place */
static void remove_gone_bars(void)
{
    struct appbar_data *data, *next;
    BOOL gone = FALSE;

    LIST_FOR_EACH_ENTRY_SAFE(data, next, &appbars, struct appbar_data, entry)
    {
        if (IsWindow( data->hwnd )) continue;
        TRACE( "bar %p is gone\n", data->hwnd );
        list_remove( &data->entry );
        free( data );
        gone = TRUE;
    }
    if (list_empty( &appbars )) KillTimer( appbarmsg_window, IDT_APPBAR_GONE );
    if (!gone) return;
    send_poschanged( NULL );
    update_work_areas();
}

static HWND get_autohide_bar( UINT edge )
{
    if (edge > ABE_BOTTOM) return 0;
    if (edge == ABE_BOTTOM && taskbar_settings_get()->autohide) return FindWindowW( L"Shell_TrayWnd", NULL );
    if (autohide_bars[edge] && !IsWindow( autohide_bars[edge] )) autohide_bars[edge] = 0;
    return autohide_bars[edge];
}

static BOOL set_autohide_bar( HWND hwnd, UINT edge, BOOL hides )
{
    HWND bar = get_autohide_bar( edge );

    if (edge > ABE_BOTTOM) return FALSE;
    if (!hides)
    {
        if (bar == hwnd) autohide_bars[edge] = 0;
        return TRUE;
    }
    if (bar && bar != hwnd) return FALSE;
    autohide_bars[edge] = hwnd;
    return TRUE;
}

static void set_taskbar_state( LPARAM state )
{
    TASKBAR_SETTINGS *settings = taskbar_settings_get();
    BOOL autohide = (state & ABS_AUTOHIDE) != 0;

    /* not where another bar hides already */
    if (!autohide || !get_autohide_bar( ABE_BOTTOM )) settings->autohide = autohide;
    settings->always_on_top = (state & ABS_ALWAYSONTOP) != 0;
    taskbar_settings_save();
    PostMessageW( appbarmsg_window, WM_APPBAR_UPDATE, TRUE, 0 );
}

struct process_window
{
    DWORD process;
    HWND hwnd;
};

static BOOL CALLBACK find_process_window( HWND hwnd, LPARAM lparam )
{
    struct process_window *find = (struct process_window *)lparam;
    DWORD process;

    if (!GetWindowThreadProcessId( hwnd, &process ) || process != find->process) return TRUE;
    find->hwnd = hwnd;
    return FALSE;
}

/* The DPI awareness a program's rectangle is meant in: that of its bar, or of any window it has when it names none (Wine does
 * not tell another process' awareness). NULL when it has none: its rectangles are taken as they are. */
static DPI_AWARENESS_CONTEXT get_caller_context( HWND hwnd, DWORD process )
{
    struct process_window find = { process, IsWindow( hwnd ) ? hwnd : 0 };

    if (!find.hwnd) EnumWindows( find_process_window, (LPARAM)&find );
    return find.hwnd ? GetWindowDpiAwarenessContext( find.hwnd ) : NULL;
}

/* a rectangle from one awareness' coordinates to the other's, on the monitor it is on */
static void map_bar_rect( RECT *rect, DPI_AWARENESS_CONTEXT from, DPI_AWARENESS_CONTEXT to )
{
    MONITORINFO in = { sizeof(in) }, out = { sizeof(out) };
    DPI_AWARENESS_CONTEXT old;
    HMONITOR monitor;

    if (!from || !to) return;
    old = SetThreadDpiAwarenessContext( from );
    monitor = monitor_from_bar( rect );
    GetMonitorInfoW( monitor, &in );
    SetThreadDpiAwarenessContext( to );
    GetMonitorInfoW( monitor, &out );
    SetThreadDpiAwarenessContext( old );
    if (IsRectEmpty( &in.rcMonitor ) || EqualRect( &in.rcMonitor, &out.rcMonitor )) return;
#define MAP(v, lo, hi) (out.rcMonitor.lo + MulDiv( (v) - in.rcMonitor.lo, out.rcMonitor.hi - out.rcMonitor.lo, in.rcMonitor.hi - in.rcMonitor.lo ))
    SetRect( rect, MAP( rect->left, left, right ), MAP( rect->top, top, bottom ),
             MAP( rect->right, left, right ), MAP( rect->bottom, top, bottom ));
#undef MAP
}

/* the space a bar can have, in the program's coordinates (rect) and in the shell's (returned) */
static RECT clip_bar( HWND hwnd, UINT edge, RECT *rect, DPI_AWARENESS_CONTEXT caller )
{
    DPI_AWARENESS_CONTEXT shell = GetThreadDpiAwarenessContext();
    RECT asked = *rect, clipped, mapped;

    map_bar_rect( &asked, caller, shell );
    clipped = asked;
    appbar_cliprect( hwnd, edge, &clipped );
    mapped = clipped;
    map_bar_rect( &mapped, shell, caller );
    /* a side that stays comes back as it was given */
    if (clipped.left != asked.left) rect->left = mapped.left;
    if (clipped.top != asked.top) rect->top = mapped.top;
    if (clipped.right != asked.right) rect->right = mapped.right;
    if (clipped.bottom != asked.bottom) rect->bottom = mapped.bottom;
    return clipped;
}

static UINT_PTR handle_appbarmessage(DWORD msg, struct appbar_data_msg *abd, DWORD process)
{
    struct appbar_data* data;
    HWND hwnd = LongToHandle( abd->hWnd );
    RECT rect;

    switch (msg)
    {
    case ABM_NEW:
        if (get_appbar(hwnd))
        {
            /* fail when adding an hwnd the second time */
            return FALSE;
        }

        data = calloc( 1, sizeof(struct appbar_data) );
        if (!data)
        {
            ERR( "out of memory\n" );
            return FALSE;
        }
        data->hwnd = hwnd;
        data->callback_msg = abd->uCallbackMessage;

        list_add_tail(&appbars, &data->entry);
        SetTimer( appbarmsg_window, IDT_APPBAR_GONE, 1000, NULL );

        return TRUE;
    case ABM_REMOVE:
        if ((data = get_appbar(hwnd)))
        {
            list_remove(&data->entry);

            RemovePropW(hwnd, WEX_WAYLAND_ROLE_PROP);
            RemovePropW(hwnd, WEX_WAYLAND_EDGE_PROP);
            RemovePropW(hwnd, WEX_WAYLAND_SIZE_PROP);
            refresh_appbar_window(hwnd);

            send_poschanged(hwnd);

            free( data );
            PostMessageW( appbarmsg_window, WM_APPBAR_UPDATE, 0, 0 );
        }
        else WARN( "removing hwnd %p not on the list\n", hwnd );
        return TRUE;
    case ABM_QUERYPOS:
        if (abd->uEdge > ABE_BOTTOM) WARN( "invalid edge %i for %p\n", abd->uEdge, hwnd );
        clip_bar( hwnd, abd->uEdge, &abd->rc, get_caller_context( hwnd, process ));
        return TRUE;
    case ABM_SETPOS:
        /* at an invalid edge a bar takes nothing away */
        if (abd->uEdge > ABE_BOTTOM) WARN( "invalid edge %i for %p\n", abd->uEdge, hwnd );
        if ((data = get_appbar(hwnd)))
        {
            /* calculate acceptable space */
            rect = clip_bar( hwnd, abd->uEdge, &abd->rc, get_caller_context( hwnd, process ));

            if (!EqualRect(&rect, &data->rc) || data->edge != abd->uEdge)
                send_poschanged(hwnd);

            /* reserve that space for this appbar */
            data->edge = abd->uEdge;
            data->rc = rect;
            data->space_reserved = TRUE;
            PostMessageW( appbarmsg_window, WM_APPBAR_UPDATE, 0, 0 );
        }
        else
        {
            WARN( "app sent ABM_SETPOS message for %p without ABM_ADD\n", hwnd );
        }
        return TRUE;
    case ABM_GETSTATE:
        /* like Windows XP; since Windows 7 the taskbar is always on top and does not say so */
        return (taskbar_settings_get()->autohide ? ABS_AUTOHIDE : 0) | (taskbar_settings_get()->always_on_top ? ABS_ALWAYSONTOP : 0);
    case ABM_SETSTATE:
        set_taskbar_state( abd->lParam );
        return TRUE;
    case ABM_GETTASKBARPOS:
        abd->rc = taskbar_rect;
        map_bar_rect( &abd->rc, GetThreadDpiAwarenessContext(), get_caller_context( hwnd, process ));
        abd->uEdge = ABE_BOTTOM;
        return TRUE;
    case ABM_ACTIVATE:
        return TRUE;
    case ABM_GETAUTOHIDEBAR:
        return (UINT_PTR)get_autohide_bar( abd->uEdge );
    case ABM_SETAUTOHIDEBAR:
        return set_autohide_bar( hwnd, abd->uEdge, abd->lParam != 0 );
    case ABM_WINDOWPOSCHANGED:
        return TRUE;
    default:
        FIXME( "SHAppBarMessage(%lx) unimplemented\n", msg );
        return FALSE;
    }
}

static LRESULT CALLBACK appbar_wndproc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_COPYDATA:
        {
            COPYDATASTRUCT* cds;
            struct appbar_cmd cmd;
            UINT_PTR result;
            HANDLE return_hproc;
            HANDLE return_map;
            LPVOID return_view;
            struct appbar_response* response;

            cds = (COPYDATASTRUCT*)lparam;
            if (cds->cbData != sizeof(struct appbar_cmd))
                return TRUE;
            CopyMemory(&cmd, cds->lpData, cds->cbData);

            result = handle_appbarmessage(cds->dwData, &cmd.abd, cmd.return_process);

            return_hproc = OpenProcess(PROCESS_DUP_HANDLE, FALSE, cmd.return_process);
            if (return_hproc == NULL)
            {
                ERR( "couldn't open calling process\n" );
                return TRUE;
            }

            if (!DuplicateHandle(return_hproc, UlongToHandle(cmd.return_map),
                                 GetCurrentProcess(), &return_map, 0, FALSE, DUPLICATE_SAME_ACCESS))
            {
                ERR( "couldn't duplicate handle\n" );
                CloseHandle(return_hproc);
                return TRUE;
            }
            CloseHandle(return_hproc);

            return_view = MapViewOfFile(return_map, FILE_MAP_WRITE, 0, 0, sizeof(struct appbar_response));

            if (return_view)
            {
                response = (struct appbar_response*)return_view;
                response->result = result;
                response->abd = cmd.abd;

                UnmapViewOfFile(return_view);
            }
            else ERR( "couldn't map view of file\n" );

            CloseHandle(return_map);
            return TRUE;
        }
    case WM_APPBAR_UPDATE:
        /* the taskbar's settings: it takes its place again, and the work areas with it. Such a message cannot be posted. */
        if (wparam) SendMessageW( FindWindowW( L"Shell_TrayWnd", NULL ), WM_SETTINGCHANGE, 0, 0 );
        update_work_areas();
        return 0;
    case WM_APPBAR_CHANGED:
        send_poschanged( NULL );
        return 0;
    case WM_TIMER:
        if (wparam == IDT_APPBAR_GONE) remove_gone_bars();
        return 0;
    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void initialize_appbar(void)
{
    WNDCLASSEXW class;

    /* register the appbar window class */
    ZeroMemory(&class, sizeof(class));
    class.cbSize = sizeof(class);
    class.lpfnWndProc = appbar_wndproc;
    class.hInstance = NULL;
    class.lpszClassName = L"WineAppBar";

    if (!RegisterClassExW(&class))
    {
        ERR( "Could not register appbar message window class\n" );
        return;
    }

    appbarmsg_window = CreateWindowW(class.lpszClassName, class.lpszClassName, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    if (!appbarmsg_window)
    {
        ERR( "Could not create appbar message window\n" );
        return;
    }
}
