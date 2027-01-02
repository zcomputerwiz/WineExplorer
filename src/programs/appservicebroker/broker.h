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
#define BROKER_MAX_CLIENTS              64      /* pipe clients at once; more wait to be accepted (C2) */
#define BROKER_PIPES_PER_PROCESS        8       /* of them, one process's (by the pipe's client process id, D1) */
#define BROKER_PIPES_PER_GROUP          (BROKER_MAX_CLIENTS / 2)    /* identified pipes of one package family (G2) */
#define BROKER_FIRST_MESSAGE_MS         10000   /* a pipe that sends nothing this long after it connects is closed (D1) */
#define BROKER_CONNECTIONS_PER_PROCESS  32      /* both ends counted, and the process's opens still waiting (R4) */
#define BROKER_PENDING_PER_CONNECTION   64      /* requests waiting for their response, each direction */
/* Everything queued toward clients and held, all clients. DATA over it is refused (the connection closes with
 * ResourceLimits); control messages are counted in it too, so they take DATA's room, but are never refused by it:
 * they have their own cap per client (BROKER_CLIENT_CONTROL, C1, N7) */
#define BROKER_TOTAL_QUEUED             (256 * 1024 * 1024)
#define BROKER_CLIENT_QUEUED            (48 * 1024 * 1024)    /* toward one client, every kind */
#define BROKER_CLIENT_CONTROL           (1024 * 1024)         /* of it, messages other than DATA (R3, C1) */
#define BROKER_OPEN_WATERMARK           (BROKER_CLIENT_CONTROL / 2)   /* opens toward a provider over it are refused */
#define BROKER_QUEUE_OVERHEAD           64      /* counted per queued message besides its bytes */
#define BROKER_RECEIVER_BUDGET          (256 * 1024 * 1024)   /* admitted message bytes toward one process (§2 d) */
#define BROKER_SENDER_SHARE             (BROKER_RECEIVER_BUDGET / 2)  /* of it, what one sender group may hold (G2) */
#define BROKER_PROGRESS_MS              30000   /* a message whose sender leaves room unused this long in all ends (R2) */
#define BROKER_PROGRESS_BYTES_PER_MS    1024    /* ... plus a millisecond per this many of its bytes (G1: 128 MB, 161 s) */
#define BROKER_OPEN_WAIT_MS             25000   /* an open waits this long for its provider */
/* an open is answered once the provider accepts (ACCEPT), and AppUnavailable if it has not within this long of the
 * OPEN: Windows answers a provider whose App is not constructed AppUnavailable after 60 s (measured) */
#define BROKER_ACCEPT_WAIT_MS           60000
#define BROKER_GRACE_MS                 15000   /* a provider the broker started, idle this long, is ended (§4) */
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
/* the full-trust process of application app of the package full_name for a parameter group: S_OK with the group's
 * parameters (free() them) and the application id as the record has it, else the launcher's HRESULT */
extern HRESULT catalog_find_fulltrust( const WCHAR *full_name, const WCHAR *app, size_t app_len, const WCHAR *group,
                                       size_t group_len, WCHAR record_app[WEX_RECORD_APP_ID_MAX + 1],
                                       WCHAR **parameters );
/* the application that hosts the in-process services of the package full_name, or FALSE */
extern BOOL catalog_host_app( const WCHAR *full_name, WCHAR host_app[WEX_RECORD_APP_ID_MAX + 1] );

/* what the broker counts per process, over all its pipes (C2): a process with two pipes has one set of limits */
struct process
{
    struct list     entry;
    ULONG           pid;
    unsigned int    pipes;          /* its clients, from connect on (at most BROKER_PIPES_PER_PROCESS, D1) */
    unsigned int    connections;
    unsigned int    pending_opens;  /* its opens waiting for a provider */
    UINT64          reserved;       /* bytes of admitted messages toward this process, not yet all acknowledged */
};

/* G2: the packaged clients of one package family, interned when each is identified (identify_caller); its clients
 * hold it, so it lives as long as an identified pipe of the family does. Never on struct process: that is keyed by
 * a process id, which may be reused by another family's process while the old one's pipes are torn down. */
struct sender_group
{
    struct list     entry;
    unsigned int    clients;        /* identified pipes of the family (at most BROKER_PIPES_PER_GROUP) */
    WCHAR           family[WEX_RECORD_FULL_NAME_MAX + 1];
};

/* one pipe client of a process (counted at connect, identified by its first message) */
struct client
{
    struct list     entry;          /* in the clients list (main.c owns the client's life) */
    HANDLE          pipe;
    HANDLE          writer;         /* the writer thread */
    HANDLE          wake;           /* auto-reset: something to write */
    HANDLE          stop;           /* manual-reset: the client is ending, a pending write is abandoned */
    struct list     queue;          /* struct out_message to write, in order */
    SIZE_T          queued;         /* their bytes, plus BROKER_QUEUE_OVERHEAD each */
    SIZE_T          queued_control; /* of it, what is not DATA */
    BOOL            ending;
    BOOL            overflowed;     /* its control queue went over BROKER_CLIENT_CONTROL: the client is ended */
    ULONG           pid;            /* the pipe's client process, as the server recorded it at connect */
    struct process *proc;           /* set at connect (relay_client_attach) */
    BOOL            ordinary;       /* neither its token nor the pipe's is a container's, restricted or low */
    BOOL            elevated;       /* the token bound to its pipe: it may open services, not host or launch */
    unsigned int    kind;           /* enum wex_token_kind: what narrows it */
    BOOL            packaged;
    WCHAR           full_name[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR           family[WEX_RECORD_FULL_NAME_MAX + 1];
    WCHAR           app_id[WEX_RECORD_APP_ID_MAX + 1];
    struct sender_group *group;     /* a packaged client's family, from identification on (relay_client_identified) */
    const void     *sender;         /* the sender share's key, set once when identified: group, or proc for a desktop
                                     * program; an unidentified client owns no connection, so it needs none */
    BOOL            hosting;        /* accepted HOST */
    BOOL            listening;      /* accepted LISTEN: its view takes activations (activate.c) */
    UINT32          listen_request; /* a LISTEN that waits for its answer */
    BOOL            retired;        /* a started process being ended at idle: no open reaches it (background.c) */
};

/* the broker's lock: clients, connections, queues */
extern CRITICAL_SECTION broker_cs;
extern SIZE_T total_queued;
extern struct list clients;

/* relay.c */
extern BOOL relay_client_attach( struct client *client );
extern BOOL relay_client_identified( struct client *client );
extern void relay_client_message( struct client *client, const struct appservice_header *hdr, const BYTE *payload,
                                  UINT32 payload_len );
extern void relay_client_gone( struct client *client );
/* the timer runs while something has a deadline: relay_timer returns FALSE when nothing has, and timer_start (broker_cs
 * held, where a deadline begins) then sets timer_wake */
extern HANDLE timer_wake;
extern BOOL relay_timer(void);
extern void timer_start(void);
extern BOOL relay_send( struct client *client, UINT16 kind, UINT32 connection, UINT32 request_id, UINT32 status,
                        UINT32 flags, UINT64 total, const void *payload, UINT32 payload_len );
extern DWORD WINAPI writer_thread( void *arg );
/* for background.c, broker_cs held */
extern void relay_answer_opens( const struct service_target *target, UINT32 status );
extern BOOL relay_opens_waiting( const struct service_target *target );
extern BOOL relay_has_host( const struct service_target *target );
extern unsigned int relay_connections_of( ULONG pid );
extern void relay_retire( ULONG pid );

/* background.c: providers started for an open (§4), broker_cs held */
extern BOOL background_request( const struct service_target *target );
extern UINT32 background_hosted_flags( ULONG pid );
extern BOOL background_pid_ending( ULONG pid );
extern void background_timer( DWORD now );
extern BOOL background_needs_timer(void);

/* launch.c: full-trust processes (§5), broker_cs held */
extern void launch_request( struct client *client, const struct appservice_header *hdr, const BYTE *payload,
                            UINT32 len );
extern void launch_client_gone( struct client *client );

/* activate.c: activations of view applications, broker_cs held */
extern void activation_request( struct client *client, const struct appservice_header *hdr, const BYTE *payload, UINT32 len );
extern void activation_listen( struct client *client, const struct appservice_header *hdr );
extern void activation_done( struct client *client, const struct appservice_header *hdr );
extern void activation_client_gone( struct client *client );
extern void activation_timer( DWORD now );
extern BOOL activation_needs_timer(void);

#endif /* APPSERVICEBROKER_BROKER_H */
