/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * Programs' notifications in the shell; see toasts.h. toastpipe.c brings the requests, toastqueue.c keeps what waits.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include <windows.h>

#include "wine/debug.h"
#include "startpipe.h"
#include "toastpipe.h"
#include "toasts.h"

WINE_DEFAULT_DEBUG_CHANNEL(wextoast);

#define TOAST_TIMER         0x7457  /* on the taskbar's window, with a function of its own */
#define TOAST_LOOK_MS       1000    /* something waits that cannot be shown now */
#define TOAST_SHOWN_TEXT    400     /* characters of a text that a balloon shows */

/* ToastDismissalReason */
enum { REASON_USER_CANCELED, REASON_APPLICATION_HIDDEN, REASON_TIMED_OUT };

static void toast_ended( struct toast *toast, enum toast_end why );

/* a toast's context is its request, from the moment it is in the queue */
static struct toast_queue queue = { .ended = toast_ended };
static struct toast *shown;
static HWND toast_window;

/* tells the program, once; the caller frees the toast */
static void end_toast( struct toast *toast, UINT32 reason )
{
    struct toast_request *request = toast->context;

    toast->context = NULL;
    if (!request) return;
    toast_request_ended( request, reason );
    toast_request_free( request );
}

static void toast_ended( struct toast *toast, enum toast_end why )
{
    end_toast( toast, why == TOAST_END_EXPIRED || why == TOAST_END_CROWDED_OUT ? REASON_TIMED_OUT : REASON_APPLICATION_HIDDEN );
}

/* the screen shows something else than the user's desktop: the lock screen, a consent prompt, the screen saver */
static BOOL desktop_is_covered(void)
{
    WCHAR name[64] = L"", own[64] = L"";
    BOOL saver = FALSE;
    HDESK desktop;
    DWORD len;

    if (SystemParametersInfoW( SPI_GETSCREENSAVERRUNNING, 0, &saver, 0 ) && saver) return TRUE;
    if (!(desktop = OpenInputDesktop( 0, FALSE, DESKTOP_READOBJECTS ))) return TRUE;
    if (!GetUserObjectInformationW( desktop, UOI_NAME, name, sizeof(name), &len )) name[0] = 0;
    CloseDesktop( desktop );
    /* the taskbar's own, whatever it is called */
    if (!GetUserObjectInformationW( GetThreadDesktop( GetCurrentThreadId() ), UOI_NAME, own, sizeof(own), &len )) return TRUE;
    return wcsicmp( name, own ) != 0;
}

/* the picture as an icon of the usual size, with its proportions; NULL without one */
static HICON picture_icon( const struct toast *toast )
{
    BITMAPINFO info = { { sizeof(info.bmiHeader) } };
    int size = GetSystemMetrics( SM_CXICON ), width, height;
    ICONINFO icon_info = { TRUE };
    HGDIOBJ old_from, old_to;
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    HBITMAP from;
    HICON icon = NULL;
    HDC dc_from, dc_to;
    void *bits;

    if (!toast->picture) return NULL;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biWidth = toast->picture_width;
    info.bmiHeader.biHeight = -(int)toast->picture_height;
    if ((from = CreateDIBSection( NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0 )))
        memcpy( bits, toast->picture, (SIZE_T)toast->picture_width * toast->picture_height * 4 );
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    if ((icon_info.hbmColor = CreateDIBSection( NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0 )))
        memset( bits, 0, (SIZE_T)size * size * 4 );
    icon_info.hbmMask = CreateBitmap( size, size, 1, 1, NULL );
    dc_from = CreateCompatibleDC( NULL );
    dc_to = CreateCompatibleDC( NULL );
    if (from && icon_info.hbmColor && icon_info.hbmMask && dc_from && dc_to)
    {
        width = height = size;
        if (toast->picture_width > toast->picture_height)
            height = max( 1, MulDiv( size, toast->picture_height, toast->picture_width ) );
        else
            width = max( 1, MulDiv( size, toast->picture_width, toast->picture_height ) );
        old_from = SelectObject( dc_from, from );
        old_to = SelectObject( dc_to, icon_info.hbmColor );
        SetStretchBltMode( dc_to, HALFTONE );
        GdiAlphaBlend( dc_to, (size - width) / 2, (size - height) / 2, width, height,
                       dc_from, 0, 0, toast->picture_width, toast->picture_height, blend );
        SelectObject( dc_from, old_from );
        SelectObject( dc_to, old_to );
        icon = CreateIconIndirect( &icon_info );
    }
    DeleteDC( dc_from );
    DeleteDC( dc_to );
    DeleteObject( from );
    DeleteObject( icon_info.hbmColor );
    DeleteObject( icon_info.hbmMask );
    return icon;
}

/* at most max characters, with an ellipsis for what is left out, never half a surrogate pair */
static void copy_shortened( WCHAR *dst, const WCHAR *src, size_t max )
{
    size_t len = wcslen( src );

    if (len <= max)
    {
        wcscpy( dst, src );
        return;
    }
    len = max - 1;
    if (src[len - 1] >= 0xd800 && src[len - 1] < 0xdc00) len--;
    memcpy( dst, src, len * sizeof(WCHAR) );
    dst[len] = 0x2026;
    dst[len + 1] = 0;
}

C_ASSERT( TOAST_BALLOON_TEXT_MAX >= TOAST_SHOWN_TEXT + 2 + 2 * TOAST_NAME_MAX + 5 );

static BOOL show( const struct toast *toast )
{
    WCHAR title[TOAST_BALLOON_TITLE_MAX + 1], source[2 * TOAST_NAME_MAX + 4];
    WCHAR text[TOAST_BALLOON_TEXT_MAX + 1], part[TOAST_SHOWN_TEXT + 1];
    HICON image;
    BOOL ret;

    /* Whose it is, always the last line and always there: a package's name from its manifest, or what a program calls itself
     * with the name of its file. A title can say anything. */
    if (toast->source.proof[0]) swprintf( source, ARRAY_SIZE(source), L"%s (%s)", toast->source.name, toast->source.proof );
    else wcscpy( source, toast->source.name );
    copy_shortened( title, toast->title, TOAST_BALLOON_TITLE_MAX );
    copy_shortened( part, toast->text, TOAST_SHOWN_TEXT );
    swprintf( text, ARRAY_SIZE(text), L"%s%s%s", part, part[0] ? L"\n\n" : L"", source );
    image = picture_icon( toast );
    ret = systray_show_toast( title, text, source, image );
    if (image) DestroyIcon( image );
    return ret;
}

static void CALLBACK timer_proc( HWND hwnd, UINT msg, UINT_PTR id, DWORD time )
{
    toasts_pump();
}

void toasts_pump(void)
{
    struct toast *toast;

    if (!toast_window || shown) return;
    while (queue.first)
    {
        if (!systray_can_show_toast() || desktop_is_covered())
        {
            SetTimer( toast_window, TOAST_TIMER, TOAST_LOOK_MS, timer_proc );
            return;
        }
        if (!(toast = toast_queue_next( &queue, GetTickCount() ))) break;
        shown = toast;
        if (show( toast ))
        {
            TRACE( "showing %u of %s\n", toast->id, debugstr_w( toast->source.key ) );
            break;
        }
        shown = NULL;
        end_toast( toast, REASON_TIMED_OUT );
        toast_free( toast );
    }
    KillTimer( toast_window, TOAST_TIMER );
}

/* the shown one is over; the balloon is gone already or goes now */
static void finish_shown( UINT32 reason )
{
    struct toast *toast = shown;

    if (!toast) return;
    shown = NULL;
    end_toast( toast, reason );
    toast_free( toast );
    systray_hide_toast();       /* comes back to toasts_pump() */
}

void toasts_balloon_ended( BOOL by_user )
{
    finish_shown( by_user ? REASON_USER_CANCELED : REASON_TIMED_OUT );
}

static void take_show( struct toast_request *request )
{
    struct toast *toast = request->toast;
    BOOL replaces;

    request->toast = NULL;
    toast->context = request;
    /* the queue replaces what waits; what is on the screen is replaced here */
    replaces = shown && toast->tag[0] && shown->source.kind == toast->source.kind &&
               !wcscmp( shown->source.key, toast->source.key ) && !wcscmp( shown->tag, toast->tag ) &&
               !wcscmp( shown->group, toast->group );
    if (!toast_queue_add( &queue, toast, GetTickCount() ))
    {
        WARN( "%s sends too many\n", debugstr_w( request->source.key ) );
        toast_request_answer( request, WPN_E_TOAST_NOTIFICATION_DROPPED );
        toast_request_free( request );
        return;
    }
    toast_request_answer( request, S_OK );
    if (replaces) finish_shown( REASON_APPLICATION_HIDDEN );
}

static void take_hide( struct toast_request *request )
{
    struct toast *toast;

    if (shown && shown->context && toast_request_same( request, shown->context )) finish_shown( REASON_APPLICATION_HIDDEN );
    else for (toast = queue.first; toast; toast = toast->next)
    {
        if (!toast->context || !toast_request_same( request, toast->context )) continue;
        toast_queue_cancel( &queue, &toast->source, toast->id );
        break;
    }
    toast_request_answer( request, S_OK );
    toast_request_free( request );
}

void toasts_take_requests(void)
{
    struct toast_request *request;

    if (!toast_window) return;
    while ((request = toast_request_next()))
    {
        if (request->kind == TOAST_REQUEST_SHOW) take_show( request );
        else take_hide( request );
    }
    toasts_pump();
}

void toasts_start( HWND window, UINT message )
{
    if (!toast_pipe_start( window, message )) WARN( "programs cannot show notifications\n" );
    else toast_window = window;
    start_pipe_start();
}
