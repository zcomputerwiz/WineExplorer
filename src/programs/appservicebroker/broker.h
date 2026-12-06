/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The app-service broker (docs/uwp/APP_SERVICES.md §2): shared declarations.
 */

#ifndef APPSERVICEBROKER_BROKER_H
#define APPSERVICEBROKER_BROKER_H

#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winternl.h"

#include "wine/list.h"
#include "wine/appservice_broker.h"
#include "wine/wex_appx_record.h"

/* our limits (§2): what the broker holds, never message sizes */
#define BROKER_CONNECTIONS_PER_PROCESS  32      /* both ends counted, and the process's opens still waiting (R4) */
#define BROKER_PENDING_PER_CONNECTION   64      /* requests waiting for their response, each direction */
#define BROKER_TOTAL_QUEUED             (256 * 1024 * 1024)
#define BROKER_CLIENT_QUEUED            (48 * 1024 * 1024)    /* toward one client, every kind (R3) */
#define BROKER_QUEUE_OVERHEAD           64      /* counted per queued message besides its bytes */
#define BROKER_RECEIVER_BUDGET          (256 * 1024 * 1024)   /* admitted message bytes toward one process (§2 d) */
#define BROKER_SENDER_SHARE             (BROKER_RECEIVER_BUDGET / 2)  /* of it, what one sending process may hold */
#define BROKER_PROGRESS_MS              30000   /* a message under way gets a chunk this often, or it ends (R2) */
#define BROKER_OPEN_WAIT_MS             25000   /* an open waits this long for its provider */
#define BROKER_REQUEST_DEADLINE_MS      (5 * 60 * 1000)
#define BROKER_IDLE_MS                  (60 * 1000)

/* the largest message the protocol allows always fits one sender's share */
C_ASSERT( BROKER_SENDER_SHARE >= APPSERVICE_MAX_MESSAGE );

/* what the catalog says about a service (catalog.c) */
struct service_target
{
    WCHAR full_name[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR host_app[WEX_RECORD_APP_ID_MAX + 1];      /* the application that hosts the in-process services */
};

/* AppServiceConnectionStatus for the open of name in family; on success *target is filled */
extern UINT32 catalog_find_service( const WCHAR *family, size_t family_len, const WCHAR *name, size_t name_len,
                                    struct service_target *target );
/* the application that hosts the in-process services of the package full_name, or FALSE */
extern BOOL catalog_host_app( const WCHAR *full_name, WCHAR host_app[WEX_RECORD_APP_ID_MAX + 1] );

/* one pipe client: a process (its identity fixed at connect) */
struct client
{
    struct list     entry;          /* in the clients list (main.c owns the client's life) */
    HANDLE          pipe;
    HANDLE          writer;         /* the writer thread */
    HANDLE          wake;           /* auto-reset: something to write */
    HANDLE          stop;           /* manual-reset: the client is ending, a pending write is abandoned */
    struct list     queue;          /* struct out_message to write, in order */
    SIZE_T          queued;         /* their bytes, plus BROKER_QUEUE_OVERHEAD each */
    BOOL            ending;
    BOOL            overflowed;     /* its queue went over BROKER_CLIENT_QUEUED: the client is ended */
    ULONG           pid;
    BOOL            packaged;
    WCHAR           full_name[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR           family[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR           app_id[WEX_RECORD_APP_ID_MAX + 1];
    BOOL            hosting;        /* accepted HOST */
    unsigned int    connections;
    unsigned int    pending_opens;  /* its opens waiting for a provider */
    UINT64          reserved;       /* bytes of admitted messages toward this process, not yet all acknowledged */
};

/* the broker's lock: clients, connections, queues */
extern CRITICAL_SECTION broker_cs;
extern SIZE_T total_queued;
extern struct list clients;

/* relay.c */
extern void relay_client_message( struct client *client, const struct appservice_header *hdr, const BYTE *payload,
                                  UINT32 payload_len );
extern void relay_client_gone( struct client *client );
extern void relay_timer(void);
extern BOOL relay_send( struct client *client, UINT16 kind, UINT32 connection, UINT32 request_id, UINT32 status,
                        UINT32 flags, UINT64 total, const void *payload, UINT32 payload_len );
extern DWORD WINAPI writer_thread( void *arg );

#endif /* APPSERVICEBROKER_BROKER_H */
