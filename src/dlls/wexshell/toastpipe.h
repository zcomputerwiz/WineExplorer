/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The shell's end of the pipe on which Windows programs hand it their notifications (docs/uwp/TOAST_DESIGN.md, sections
 * 1, 2 and 4). It has threads of its own: they find out who a caller is, check and clean what it sends, and pass finished
 * records to the thread of the taskbar. That thread never waits for a program.
 */

#ifndef WEXSHELL_TOASTPIPE_H
#define WEXSHELL_TOASTPIPE_H

#include <windows.h>
#include "toastqueue.h"

struct toast_client;                    /* a connection, counted references */

enum toast_request_kind { TOAST_REQUEST_SHOW, TOAST_REQUEST_HIDE };

/* What a program wants, for the taskbar's thread. The number is the program's own, for this connection. A shown toast
 * keeps its request as its context until it has ended. */
struct toast_request
{
    struct toast_request *next;         /* toastpipe.c's */
    enum toast_request_kind kind;
    struct toast_client *client;        /* a reference */
    UINT32 number;
    struct toast_source source;
    struct toast *toast;                /* TOAST_REQUEST_SHOW: the receiver takes it over and sets this to NULL */
};

/* Starts to listen. The window gets message when requests wait; it carries nothing, since any program can post one. While
 * somebody else has the pipe's name there are no notifications, and the thread keeps trying. */
extern BOOL toast_pipe_start( HWND window, UINT message );
/* the oldest waiting request, owned by the caller, or NULL */
extern struct toast_request *toast_request_next(void);

/* the answer to a request */
extern void toast_request_answer( struct toast_request *request, HRESULT hr );
/* a toast that was accepted has ended, for a ToastDismissalReason; once for each */
extern void toast_request_ended( struct toast_request *request, UINT32 reason );
extern void toast_request_free( struct toast_request *request );
/* does hide name the toast of show? */
extern BOOL toast_request_same( const struct toast_request *hide, const struct toast_request *show );

#endif /* WEXSHELL_TOASTPIPE_H */
