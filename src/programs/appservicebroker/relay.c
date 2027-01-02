/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 *
 * The app-service broker: opens, providers and the relay (docs/uwp/APP_SERVICES.md §2, wine/appservice_broker.h).
 *
 *  - Each end of a connection knows it by an id of its own (a process may open its own service, and be both ends).
 *  - Payloads are opaque: the broker never decodes a ValueSet. It checks the message's announced length against
 *    APPSERVICE_MAX_MESSAGE before it forwards any byte, and relays chunks as they come; nothing is reassembled.
 *  - Flow control per connection and direction: at most APPSERVICE_WINDOW bytes forwarded toward an end and not yet
 *    acknowledged by it. The receiver's ACK goes on to the sender, so a sender's window is the receiver's. Toward one
 *    process the bytes in flight are at most BROKER_CONNECTIONS_PER_PROCESS windows (relay rule a); one connection's
 *    large message never stops another's (rule b). Everything queued counts against BROKER_TOTAL_QUEUED.
 *  - Admission (rule d): a message's whole length is reserved against the receiving process's budget
 *    (BROKER_RECEIVER_BUDGET) before its first chunk goes on, and one sender group (G2: a package family,
 *    or a desktop program's process) holds at most BROKER_SENDER_SHARE of it; one that does not fit waits in arrival order with its chunks held (at most a window).
 *    Its reservation ends when the receiver has acknowledged its last byte. A message is never relayed with a hole or
 *    without its reservation: a held chunk that cannot go on, or a reservation that cannot be recorded, closes the
 *    connection with ResourceLimits (R1, R5), and so does a sender that leaves room for a chunk unused for
 *    BROKER_PROGRESS_MS in all during one message, plus a millisecond per KB of it (R2, C3, D2, G1: update_idle).
 *  - DATA toward a client counts against its queue cap (BROKER_CLIENT_QUEUED) and the broker's (BROKER_TOTAL_QUEUED);
 *    other kinds only against the client's control cap (BROKER_CLIENT_CONTROL), and a client over that is not reading
 *    and is ended (R3, C1). Opens toward a provider whose control queue is over BROKER_OPEN_WATERMARK are refused
 *    (N2). Opens waiting for a provider count as connections (R4). The limits on connections, opens and shares are
 *    per process over all its pipes (struct process, C2); at most BROKER_PIPES_PER_PROCESS pipes per process and
 *    BROKER_MAX_CLIENTS in all (main.c, D1).
 *  - An ACK toward a client is added onto an ACK of the same connection still queued last (N6): a slow writer's queue
 *    grows by data, never by one ACK per chunk.
 *  - record checks (wex_record_check, about 20 KB of stack) run on the client threads, which have the default stack.
 *  - A sender that breaks the protocol or the window loses the connection; the other end gets CLOSED and drops the
 *    message it was receiving (rule c).
 *  - Every lock-holding path only queues messages; the writer threads do the pipe I/O.
 */

#include "broker.h"

#include "wine/debug.h"
#include "wine/wex_pipe.h"

WINE_DEFAULT_DEBUG_CHANNEL(appsvcbroker);

CRITICAL_SECTION broker_cs;
static CRITICAL_SECTION_DEBUG broker_cs_debug =
{
    0, 0, &broker_cs,
    { &broker_cs_debug.ProcessLocksList, &broker_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": broker_cs") }
};
CRITICAL_SECTION broker_cs = { &broker_cs_debug, -1, 0, 0, 0, 0 };

SIZE_T total_queued;
struct list clients = LIST_INIT( clients );

struct out_message
{
    struct list entry;
    UINT32      size;
    BOOL        control;    /* not DATA: counted in the client's queued_control too */
    BYTE        data[1];
};

struct pending_request
{
    UINT32 id;
    DWORD  start;
};

/* an admitted message on its way to the receiver: its bytes are reserved until the receiver acknowledges them */
struct admitted
{
    struct list entry;
    UINT64      total;
    UINT64      unacked;    /* of its bytes, not yet acknowledged (forwarded or still to come) */
};

/* one direction of a connection: what comes from end[i] */
struct direction
{
    BOOL    in_message;     /* a message from this end is under way */
    BOOL    discard;        /* ... and it is dropped (too large, too many requests, unknown response) */
    BOOL    waiting;        /* ... and waits for admission: its chunks are held */
    UINT64  remaining;      /* its bytes still to come */
    UINT64  total;
    UINT32  request_id;
    UINT32  flags;          /* RESPONSE, of the message under way */
    UINT32  status;
    UINT64  unacked;        /* bytes forwarded toward this end, not yet acknowledged by it */
    struct list admitted;   /* struct admitted, oldest first: messages from this end toward the other */
    struct list held;       /* struct out_message: chunks of the waiting message, as received */
    UINT64  held_bytes;
    struct list wait_entry; /* in waiting_list while waiting */
    BOOL    idle;           /* the sender has room for a chunk and does not send it (R2, D2) */
    DWORD   idle_since;     /* ... since then */
    DWORD   idle_ms;        /* idle time of the message under way before that, added up */
    DWORD   allowance;      /* the idle time the message may take in all (BROKER_PROGRESS_MS and its size, G1) */
    struct connection *conn;
    int     side;
    struct pending_request pending[BROKER_PENDING_PER_CONNECTION];  /* this end's requests awaiting the response */
    unsigned int pending_count;
};

struct connection
{
    struct list      entry;
    UINT32           id[2];         /* the id each end knows it by */
    struct client   *end[2];        /* 0: the end that opened, 1: the provider */
    struct direction dir[2];
    BOOL             doomed;        /* to be closed with ResourceLimits once the admission walk is over (R1, R5) */
    /* the opener's OPENED waits until the provider accepts (ACCEPT: its activation reached the application) */
    BOOL             accepted;
    UINT32           open_request;  /* the OPEN's request id */
    DWORD            accept_deadline;
};

struct pending_open
{
    struct list     entry;
    struct client  *client;
    UINT32          request_id;
    DWORD           start;          /* when the OPEN came */
    DWORD           deadline;
    struct service_target target;
    WCHAR           name[APPSERVICE_NAME_MAX + 1];
    size_t          name_len;
};

static struct list processes = LIST_INIT( processes );
static struct list sender_groups = LIST_INIT( sender_groups );     /* G2 */
static struct list connections = LIST_INIT( connections );
static struct list pending_opens = LIST_INIT( pending_opens );
static struct list waiting_list = LIST_INIT( waiting_list );   /* directions waiting for admission, in arrival order */
static UINT32 next_id = 1;

HANDLE timer_wake;
static BOOL timer_idle;     /* the timer thread waits for timer_wake */

void timer_start(void)
{
    if (!timer_idle) return;
    timer_idle = FALSE;
    SetEvent( timer_wake );
}

static BOOL forward_chunk( struct connection *conn, int side, UINT32 request_id, UINT32 status, UINT32 flags,
                           UINT64 total, const void *payload, UINT32 len );

/* End a client from inside the lock (R3): its stop event ends the writer's and the reader's pipe I/O (both wait on
 * it), and the client thread then ends it as if it had gone (relay_client_gone). */
static void end_client( struct client *client )
{
    if (client->ending || client->overflowed) return;
    WARN( "pid %lu: its control queue is over the limit (it does not read): ended\n", client->pid );
    client->overflowed = TRUE;
    SetEvent( client->stop );
}

/* Queue a message toward a client; each message costs its bytes plus BROKER_QUEUE_OVERHEAD.
 *  - DATA counts against the client's cap (BROKER_CLIENT_QUEUED) and the broker's (BROKER_TOTAL_QUEUED). Over either it
 *    is refused: the caller closes the connection with ResourceLimits.
 *  - Any other kind (ACK, CLOSED, OPENED, ...) counts against the client's control cap (BROKER_CLIENT_CONTROL) alone,
 *    never the broker's: a full broker (other clients' DATA) never ends a client that reads (C1). A client over its
 *    own control cap is not reading and is ended (R3). The control headroom over BROKER_TOTAL_QUEUED is at most
 *    BROKER_MAX_CLIENTS * BROKER_CLIENT_CONTROL. */
BOOL relay_send( struct client *client, UINT16 kind, UINT32 connection, UINT32 request_id, UINT32 status,
                 UINT32 flags, UINT64 total, const void *payload, UINT32 payload_len )
{
    struct appservice_header *hdr;
    struct out_message *msg;
    struct list *tail;
    UINT32 size = sizeof(*hdr) + payload_len;
    SIZE_T cost = size + BROKER_QUEUE_OVERHEAD;
    BOOL control = kind != APPSERVICE_DATA;

    if (client->ending || client->overflowed) return FALSE;
    if (payload_len > APPSERVICE_PIPE_MESSAGE - sizeof(*hdr)) return FALSE;
    /* N6: an ACK goes onto an ACK of the same connection at the tail of the queue. The writer takes a message off
     * the queue before it writes it, so the tail is never being written. */
    if (kind == APPSERVICE_ACK && (tail = list_tail( &client->queue )))
    {
        msg = LIST_ENTRY( tail, struct out_message, entry );
        hdr = (struct appservice_header *)msg->data;
        if (hdr->kind == APPSERVICE_ACK && hdr->connection == connection)
        {
            hdr->total += total;
            return TRUE;
        }
    }
    if (control ? client->queued_control + cost > BROKER_CLIENT_CONTROL
                : client->queued + cost > BROKER_CLIENT_QUEUED || total_queued + cost > BROKER_TOTAL_QUEUED)
    {
        if (control) end_client( client );
        return FALSE;
    }
    if (!(msg = malloc( offsetof( struct out_message, data[size] ) )))
    {
        if (control) end_client( client );
        return FALSE;
    }
    msg->size = size;
    msg->control = control;
    hdr = (struct appservice_header *)msg->data;
    memset( hdr, 0, sizeof(*hdr) );
    hdr->magic = APPSERVICE_MAGIC;
    hdr->version = APPSERVICE_VERSION;
    hdr->kind = kind;
    hdr->size = size;
    hdr->connection = connection;
    hdr->request_id = request_id;
    hdr->status = status;
    hdr->flags = flags;
    hdr->total = total;
    if (payload_len) memcpy( msg->data + sizeof(*hdr), payload, payload_len );
    list_add_tail( &client->queue, &msg->entry );
    client->queued += cost;
    if (control) client->queued_control += cost;
    total_queued += cost;
    SetEvent( client->wake );
    return TRUE;
}

/* a message leaves a client's queue (written, or dropped with the client) */
static void unqueue( struct client *client, const struct out_message *msg )
{
    SIZE_T cost = msg->size + BROKER_QUEUE_OVERHEAD;

    client->queued -= cost;
    if (msg->control) client->queued_control -= cost;
    total_queued -= cost;
}

/* the client's writer: one pipe message at a time, outside the lock */
DWORD WINAPI writer_thread( void *arg )
{
    struct client *client = arg;
    struct out_message *msg;
    HANDLE event = CreateEventW( NULL, TRUE, FALSE, NULL ), waits[2] = { client->wake, client->stop };
    DWORD done, err, size;

    if (!event) return 1;
    for (;;)
    {
        EnterCriticalSection( &broker_cs );
        msg = client->ending ? NULL : LIST_ENTRY( list_head( &client->queue ), struct out_message, entry );
        if (msg) list_remove( &msg->entry );
        LeaveCriticalSection( &broker_cs );
        if (!msg)
        {
            if (WaitForMultipleObjects( 2, waits, FALSE, INFINITE ) != WAIT_OBJECT_0) break;
            continue;
        }
        size = msg->size;
        err = wex_pipe_io_until( client->pipe, TRUE, msg->data, size, &done, event, INFINITE, client->stop );
        EnterCriticalSection( &broker_cs );
        unqueue( client, msg );
        LeaveCriticalSection( &broker_cs );
        free( msg );
        if (err || done != size)
        {
            /* the reader sees the broken pipe too and ends the client */
            CancelIoEx( client->pipe, NULL );
            break;
        }
    }
    CloseHandle( event );
    return 0;
}

static struct connection *find_connection( struct client *client, UINT32 id, int *side )
{
    struct connection *conn;

    LIST_FOR_EACH_ENTRY( conn, &connections, struct connection, entry )
    {
        if (conn->end[0] == client && conn->id[0] == id) { *side = 0; return conn; }
        if (conn->end[1] == client && conn->id[1] == id) { *side = 1; return conn; }
    }
    return NULL;
}

/* ---- progress (R2) ---- */

/* R2 measures the time the sender leaves room unused, added up over the message (C3, D2): the sender of a message
 * under way is idle while its window (what the broker holds for it and what the receiver has not acknowledged) has
 * room for a whole chunk, or for the rest of the message when that is less, and it does not send. Every change of the
 * window calls this: a chunk from the sender, an ACK toward it, held chunks going on. Its idle time adds up from the
 * message's first chunk to its last; over its allowance (BROKER_PROGRESS_MS, plus a millisecond per
 * BROKER_PROGRESS_BYTES_PER_MS of the message, G1: a sender streaming to a receiver that keeps up is idle between its
 * chunks) the connection ends (relay_timer). A sender that trickles
 * a byte now and then while room is left is idle all along; one that waits for a slow receiver's ACKs is idle only
 * between an ACK and its next chunk, however slow the receiver, and one that never quite fills its window is still
 * busy while there is no room for a chunk. */
static void update_idle( struct connection *conn, int side )
{
    struct direction *dir = &conn->dir[side];
    UINT64 used = dir->held_bytes + conn->dir[1 - side].unacked, need;
    DWORD now = GetTickCount();
    BOOL idle = FALSE;

    if (dir->in_message && !dir->discard)
    {
        need = APPSERVICE_PIPE_MESSAGE - sizeof(struct appservice_header);
        if (dir->remaining < need) need = dir->remaining;
        idle = used + need <= APPSERVICE_WINDOW;
    }
    if (dir->idle && !idle) dir->idle_ms += now - dir->idle_since;
    else if (!dir->idle && idle) dir->idle_since = now;
    dir->idle = idle;
}

static DWORD idle_time( const struct direction *dir, DWORD now )
{
    return dir->idle_ms + (dir->idle ? now - dir->idle_since : 0);
}

/* ---- admission (§2 d) ---- */

static void free_held( struct direction *dir )
{
    struct out_message *msg, *next;

    LIST_FOR_EACH_ENTRY_SAFE( msg, next, &dir->held, struct out_message, entry )
    {
        list_remove( &msg->entry );
        total_queued -= msg->size;
        free( msg );
    }
    dir->held_bytes = 0;
}

/* reserve a message's bytes toward the receiver of dir (an empty message reserves nothing); FALSE when the
 * reservation cannot be recorded: the caller closes the connection with ResourceLimits, the bytes never flow
 * unreserved (R5) */
static BOOL reserve( struct direction *dir, UINT64 total )
{
    struct admitted *adm;

    if (!total) return TRUE;
    if (!(adm = calloc( 1, sizeof(*adm) ))) return FALSE;
    adm->total = adm->unacked = total;
    dir->conn->end[1 - dir->side]->proc->reserved += total;
    list_add_tail( &dir->admitted, &adm->entry );
    return TRUE;
}

/* what the sender of dir holds admitted toward the receiving process, over all their connections and pipes. The
 * sender is its group (G2: a packaged client's family, all its processes) or, for a desktop program, its process
 * (C2: processes, not pipes); client->sender, a pointer compare. A walk over the connections, which
 * BROKER_MAX_CLIENTS and the per-process connection limit keep short. */
static UINT64 sender_reserved( const struct direction *dir )
{
    const void *sender = dir->conn->end[dir->side]->sender;
    const struct process *receiver = dir->conn->end[1 - dir->side]->proc;
    const struct connection *conn;
    const struct admitted *adm;
    UINT64 sum = 0;
    int side;

    LIST_FOR_EACH_ENTRY( conn, &connections, struct connection, entry )
        for (side = 0; side < 2; side++)
            if (conn->end[side]->sender == sender && conn->end[1 - side]->proc == receiver)
                LIST_FOR_EACH_ENTRY( adm, &conn->dir[side].admitted, struct admitted, entry ) sum += adm->total;
    return sum;
}

enum fit { FITS, OVER_BUDGET, OVER_SHARE };

/* does a message of total bytes from dir's sender fit its receiver's budget, and the sender's share of it? */
static enum fit fits( const struct direction *dir, UINT64 total )
{
    if (dir->conn->end[1 - dir->side]->proc->reserved + total > BROKER_RECEIVER_BUDGET) return OVER_BUDGET;
    if (sender_reserved( dir ) + total > BROKER_SENDER_SHARE) return OVER_SHARE;
    return FITS;
}

/* A waiting direction fits: reserve its message and forward the held chunks. The held chunks may hold the start of
 * the sender's next message too; that one is admitted in turn when it fits, and otherwise keeps the direction
 * waiting, in its place. A chunk that cannot be queued, or a reservation that cannot be recorded, would leave a hole
 * in the message: the connection is doomed instead (R1, R5; closed by close_doomed). Returns how it ends: FITS when
 * everything held went on. */
static enum fit admit( struct direction *dir, UINT64 total )
{
    struct connection *conn = dir->conn;
    struct out_message *msg;
    struct list *head;
    enum fit fit;
    BOOL first = TRUE;

    if (!reserve( dir, total )) goto doomed;
    while ((head = list_head( &dir->held )))
    {
        const struct appservice_header *hdr;
        BOOL ok;

        msg = LIST_ENTRY( head, struct out_message, entry );
        hdr = (const struct appservice_header *)msg->data;
        if (!first && (hdr->flags & APPSERVICE_FLAG_FIRST))
        {
            if ((fit = fits( dir, hdr->total )) != FITS)
            {
                dir->total = hdr->total;
                update_idle( conn, dir->side );
                return fit;
            }
            if (!reserve( dir, hdr->total )) goto doomed;
        }
        first = FALSE;
        list_remove( &msg->entry );
        dir->held_bytes -= msg->size - sizeof(*hdr);
        total_queued -= msg->size;   /* counted again as it is queued toward the receiver */
        ok = forward_chunk( conn, dir->side, hdr->request_id, hdr->status, hdr->flags, hdr->total,
                            msg->data + sizeof(*hdr), msg->size - sizeof(*hdr) );
        free( msg );
        if (!ok) goto doomed;
    }
    dir->waiting = FALSE;
    list_remove( &dir->wait_entry );
    update_idle( conn, dir->side );
    return FITS;

doomed:
    WARN( "connection %u: a held message could not go on: closed\n", conn->id[dir->side] );
    conn->doomed = TRUE;
    return OVER_BUDGET;   /* stays in the list until close_doomed closes it */
}

static void close_connection( struct connection *conn, int closing_side, UINT32 status );

/* close the connections that admission doomed; each close may admit (and doom) others, so start over every time */
static void close_doomed(void)
{
    struct connection *conn, *found;

    for (;;)
    {
        found = NULL;
        LIST_FOR_EACH_ENTRY( conn, &connections, struct connection, entry )
            if (conn->doomed) { found = conn; break; }
        if (!found) return;
        found->doomed = FALSE;
        close_connection( found, -1, APPSERVICE_CLOSED_RESOURCE_LIMITS );
    }
}

/* The messages waiting for this receiving process (any of its pipes: the budget and the shares are counted per
 * process, so bytes freed on one pipe may admit a message toward another, W1), in arrival order, while they fit its
 * budget: the first that does not stops the walk. One that is over only its sender's share waits for that sender's
 * own messages, and the walk goes on past it, so one sender never holds up the others. */
static void admit_waiting( struct process *receiver )
{
    struct direction *dir, *next;
    enum fit fit;

    LIST_FOR_EACH_ENTRY_SAFE( dir, next, &waiting_list, struct direction, wait_entry )
    {
        if (dir->conn->end[1 - dir->side]->proc != receiver || dir->conn->doomed) continue;
        if ((fit = fits( dir, dir->total )) == OVER_SHARE) continue;
        if (fit == OVER_BUDGET) break;
        /* admit removes only dir from the list */
        if ((fit = admit( dir, dir->total )) == OVER_BUDGET) break;
    }
    close_doomed();
}

/* hold a chunk of a waiting direction (its header kept: request id, status, flags, total) */
static BOOL hold_chunk( struct direction *dir, UINT32 request_id, UINT32 status, UINT32 flags, UINT64 total,
                        const void *payload, UINT32 len )
{
    struct appservice_header *hdr;
    struct out_message *msg;
    UINT32 size = sizeof(*hdr) + len;

    if (dir->held_bytes + len > APPSERVICE_WINDOW) return FALSE;   /* the sender broke its window */
    if (total_queued + size > BROKER_TOTAL_QUEUED) return FALSE;
    if (!(msg = malloc( offsetof( struct out_message, data[size] ) ))) return FALSE;
    msg->size = size;
    msg->control = FALSE;
    hdr = (struct appservice_header *)msg->data;
    memset( hdr, 0, sizeof(*hdr) );
    hdr->request_id = request_id;
    hdr->status = status;
    hdr->flags = flags;
    hdr->total = total;
    if (len) memcpy( msg->data + sizeof(*hdr), payload, len );
    list_add_tail( &dir->held, &msg->entry );
    dir->held_bytes += len;
    total_queued += size;
    return TRUE;
}

/* a chunk from end[side] goes on to the other end, within the receiver's window */
static BOOL forward_chunk( struct connection *conn, int side, UINT32 request_id, UINT32 status, UINT32 flags,
                           UINT64 total, const void *payload, UINT32 len )
{
    int other = 1 - side;

    if (conn->dir[other].unacked + len > APPSERVICE_WINDOW) return FALSE;
    if (!relay_send( conn->end[other], APPSERVICE_DATA, conn->id[other], request_id, status,
                     flags & (APPSERVICE_FLAG_FIRST | APPSERVICE_FLAG_LAST | APPSERVICE_FLAG_RESPONSE),
                     flags & APPSERVICE_FLAG_FIRST ? total : 0, payload, len ))
        return FALSE;
    conn->dir[other].unacked += len;
    return TRUE;
}

/* does anything wait for this receiving process (any of its pipes, W1)? */
static BOOL receiver_has_waiters( const struct process *receiver )
{
    struct direction *dir;

    LIST_FOR_EACH_ENTRY( dir, &waiting_list, struct direction, wait_entry )
        if (dir->conn->end[1 - dir->side]->proc == receiver) return TRUE;
    return FALSE;
}

/* the receiver end[side] acknowledged n bytes: they come off the oldest admitted messages toward it */
static void release_acked( struct connection *conn, int side, UINT64 n )
{
    struct direction *from = &conn->dir[1 - side];
    struct admitted *adm, *next;

    LIST_FOR_EACH_ENTRY_SAFE( adm, next, &from->admitted, struct admitted, entry )
    {
        UINT64 take = n < adm->unacked ? n : adm->unacked;

        adm->unacked -= take;
        n -= take;
        if (adm->unacked) break;
        conn->end[side]->proc->reserved -= adm->total;
        list_remove( &adm->entry );
        free( adm );
        if (!n) break;
    }
    admit_waiting( conn->end[side]->proc );
}

/* the connection ends: CLOSED to every end that did not ask for it (closing_side -1: the broker ends it).
 * Its reservations, held chunks and waits go with it. */
static void close_connection( struct connection *conn, int closing_side, UINT32 status )
{
    struct process *procs[2] = { conn->end[0]->proc, conn->end[1]->proc };
    struct admitted *adm, *next;
    int i;

    for (i = 0; i < 2; i++)
    {
        if (i == closing_side) continue;
        /* an opener whose provider never accepted gets its open's answer: the application was not there for it (as
         * on Windows when the provider's App cannot be made) */
        if (!i && !conn->accepted)
            relay_send( conn->end[0], APPSERVICE_OPENED, 0, conn->open_request, APPSERVICE_STATUS_APP_UNAVAILABLE,
                        0, 0, NULL, 0 );
        else
            relay_send( conn->end[i], APPSERVICE_CLOSED, conn->id[i], 0, status, 0, 0, NULL, 0 );
    }
    for (i = 0; i < 2; i++)
    {
        struct direction *dir = &conn->dir[i];

        LIST_FOR_EACH_ENTRY_SAFE( adm, next, &dir->admitted, struct admitted, entry )
        {
            conn->end[1 - i]->proc->reserved -= adm->total;
            list_remove( &adm->entry );
            free( adm );
        }
        if (dir->waiting) list_remove( &dir->wait_entry );
        free_held( dir );
    }
    conn->end[0]->proc->connections--;
    conn->end[1]->proc->connections--;
    list_remove( &conn->entry );
    timer_start();   /* a provider without connections is ended after a while (background.c) */
    free( conn );
    /* once per receiving process (both ends may be pipes of one process) */
    admit_waiting( procs[0] );
    if (procs[1] != procs[0]) admit_waiting( procs[1] );
}

static void open_connection( struct client *client, UINT32 request_id, DWORD start, struct client *provider,
                             const WCHAR *name, size_t name_len )
{
    BYTE payload[(APPSERVICE_NAME_MAX + WEX_RECORD_FULL_NAME_MAX) * sizeof(WCHAR)];
    size_t family_len = client->packaged ? wcslen( client->family ) : 0;
    struct connection *conn;
    int i;

    /* A provider that does not read its control messages fills up with other apps' opens and closes; above the
     * watermark a new open toward it is refused, so the opener gets the answer and the provider is not ended for it
     * (AppServiceConnectionStatus has no resource-limits value: AppUnavailable, as for a provider that is not there) */
    if (provider->queued_control > BROKER_OPEN_WATERMARK)
    {
        WARN( "pid %lu does not read its control messages: an open toward it refused\n", provider->pid );
        relay_send( client, APPSERVICE_OPENED, 0, request_id, APPSERVICE_STATUS_APP_UNAVAILABLE, 0, 0, NULL, 0 );
        return;
    }
    if (!(conn = calloc( 1, sizeof(*conn) )))
    {
        relay_send( client, APPSERVICE_OPENED, 0, request_id, APPSERVICE_STATUS_UNKNOWN, 0, 0, NULL, 0 );
        return;
    }
    conn->end[0] = client;
    conn->end[1] = provider;
    for (i = 0; i < 2; i++)
    {
        conn->dir[i].conn = conn;
        conn->dir[i].side = i;
        list_init( &conn->dir[i].admitted );
        list_init( &conn->dir[i].held );
    }
    conn->id[0] = next_id++;
    conn->id[1] = next_id++;
    if (!next_id) next_id = 1;
    client->proc->connections++;
    provider->proc->connections++;
    list_add_tail( &connections, &conn->entry );
    timer_start();
    /* the service name as the caller wrote it, then the caller's family */
    memcpy( payload, name, name_len * sizeof(WCHAR) );
    if (family_len) memcpy( payload + name_len * sizeof(WCHAR), client->family, family_len * sizeof(WCHAR) );
    relay_send( provider, APPSERVICE_INCOMING, conn->id[1], 0, 0, 0, name_len * sizeof(WCHAR),
                payload, (name_len + family_len) * sizeof(WCHAR) );
    /* OPENED once the provider accepts (accept_connection), AppUnavailable if it goes or does not in time */
    conn->open_request = request_id;
    conn->accept_deadline = start + BROKER_ACCEPT_WAIT_MS;
    TRACE( "connection %u/%u: pid %lu to pid %lu, waiting for the accept\n", conn->id[0], conn->id[1], client->pid,
           provider->pid );
}

/* the provider took the connection (ACCEPT, or anything it sends on it first): the opener's OPENED */
static void accept_connection( struct connection *conn )
{
    if (conn->accepted) return;
    conn->accepted = TRUE;
    relay_send( conn->end[0], APPSERVICE_OPENED, conn->id[0], conn->open_request, APPSERVICE_STATUS_SUCCESS,
                0, 0, NULL, 0 );
    TRACE( "connection %u/%u accepted\n", conn->id[0], conn->id[1] );
}

static BOOL hosts_target( const struct client *client, const struct service_target *target )
{
    if (!client->hosting || client->ending || client->retired) return FALSE;
    return !wcsicmp( client->full_name, target->full_name ) && !wcsicmp( client->app_id, target->host_app );
}

static struct client *find_provider( const struct service_target *target )
{
    struct client *provider;

    LIST_FOR_EACH_ENTRY( provider, &clients, struct client, entry )
    {
        if (!hosts_target( provider, target )) continue;
        if (provider->proc->connections >= BROKER_CONNECTIONS_PER_PROCESS) continue;
        return provider;
    }
    return NULL;
}

/* a process hosts target, whether or not it has room for one more connection */
BOOL relay_has_host( const struct service_target *target )
{
    struct client *client;

    LIST_FOR_EACH_ENTRY( client, &clients, struct client, entry )
        if (hosts_target( client, target )) return TRUE;
    return FALSE;
}

static BOOL same_target( const struct service_target *a, const struct service_target *b )
{
    return !wcsicmp( a->full_name, b->full_name ) && !wcsicmp( a->host_app, b->host_app );
}

BOOL relay_opens_waiting( const struct service_target *target )
{
    struct pending_open *open;

    LIST_FOR_EACH_ENTRY( open, &pending_opens, struct pending_open, entry )
        if (same_target( &open->target, target )) return TRUE;
    return FALSE;
}

/* the start of target's host failed: its waiting opens get status now */
void relay_answer_opens( const struct service_target *target, UINT32 status )
{
    struct pending_open *open, *next;

    LIST_FOR_EACH_ENTRY_SAFE( open, next, &pending_opens, struct pending_open, entry )
    {
        if (!same_target( &open->target, target )) continue;
        list_remove( &open->entry );
        open->client->proc->pending_opens--;
        relay_send( open->client, APPSERVICE_OPENED, 0, open->request_id, status, 0, 0, NULL, 0 );
        free( open );
    }
}

unsigned int relay_connections_of( ULONG pid )
{
    struct process *proc;

    LIST_FOR_EACH_ENTRY( proc, &processes, struct process, entry )
        if (proc->pid == pid) return proc->connections;
    return 0;
}

/* a started process is ended at idle: none of its pipes is a provider from here on */
void relay_retire( ULONG pid )
{
    struct client *client;

    LIST_FOR_EACH_ENTRY( client, &clients, struct client, entry )
        if (client->pid == pid) client->retired = TRUE;
}

static BOOL valid_family( const WCHAR *str, size_t len )
{
    size_t i;

    if (!len || len > APPSERVICE_FAMILY_MAX) return FALSE;
    for (i = 0; i < len; i++) if (!wex_record_name_char( str[i] ) && str[i] != '_') return FALSE;
    return TRUE;
}

static BOOL valid_name( const WCHAR *str, size_t len )
{
    size_t i;

    if (!len || len > APPSERVICE_NAME_MAX) return FALSE;
    for (i = 0; i < len; i++) if (str[i] < 0x20 || str[i] > 0x7e) return FALSE;
    return TRUE;
}

static void handle_open( struct client *client, const struct appservice_header *hdr, const BYTE *payload, UINT32 len )
{
    const WCHAR *family = (const WCHAR *)payload, *name;
    size_t family_len, name_len;
    struct service_target target;
    struct pending_open *open;
    struct client *provider;
    UINT32 status;

    if (len % sizeof(WCHAR) || hdr->total % sizeof(WCHAR) || hdr->total > len)
    {
        relay_send( client, APPSERVICE_OPENED, 0, hdr->request_id, APPSERVICE_STATUS_UNKNOWN, 0, 0, NULL, 0 );
        return;
    }
    family_len = hdr->total / sizeof(WCHAR);
    name = family + family_len;
    name_len = (len - hdr->total) / sizeof(WCHAR);
    if (!valid_family( family, family_len ) || !valid_name( name, name_len ))
    {
        relay_send( client, APPSERVICE_OPENED, 0, hdr->request_id, APPSERVICE_STATUS_UNKNOWN, 0, 0, NULL, 0 );
        return;
    }
    if (client->proc->connections + client->proc->pending_opens >= BROKER_CONNECTIONS_PER_PROCESS)
    {
        WARN( "pid %lu has too many connections and opens\n", client->pid );
        relay_send( client, APPSERVICE_OPENED, 0, hdr->request_id, APPSERVICE_STATUS_UNKNOWN, 0, 0, NULL, 0 );
        return;
    }
    memset( &target, 0, sizeof(target) );
    if ((status = catalog_find_service( family, family_len, name, name_len, &target )))
    {
        TRACE( "open of %s in %s: status %u\n", debugstr_wn( name, name_len ), debugstr_wn( family, family_len ), status );
        relay_send( client, APPSERVICE_OPENED, 0, hdr->request_id, status, 0, 0, NULL, 0 );
        return;
    }
    if ((provider = find_provider( &target )))
    {
        open_connection( client, hdr->request_id, GetTickCount(), provider, name, name_len );
        return;
    }
    /* no provider with room: wait for one; with no hosting process at all, the host application is started for it
     * (background.c, §4) */
    if (!relay_has_host( &target ) && !background_request( &target ))
    {
        relay_send( client, APPSERVICE_OPENED, 0, hdr->request_id, APPSERVICE_STATUS_APP_UNAVAILABLE, 0, 0, NULL, 0 );
        return;
    }
    if (!(open = calloc( 1, sizeof(*open) )))
    {
        relay_send( client, APPSERVICE_OPENED, 0, hdr->request_id, APPSERVICE_STATUS_UNKNOWN, 0, 0, NULL, 0 );
        return;
    }
    open->client = client;
    open->request_id = hdr->request_id;
    open->start = GetTickCount();
    open->deadline = open->start + BROKER_OPEN_WAIT_MS;
    open->target = target;
    memcpy( open->name, name, name_len * sizeof(WCHAR) );
    open->name_len = name_len;
    list_add_tail( &pending_opens, &open->entry );
    timer_start();
    client->proc->pending_opens++;
}

static void handle_host( struct client *client, const struct appservice_header *hdr )
{
    WCHAR host_app[WEX_RECORD_APP_ID_MAX + 1];
    struct pending_open *open, *next;

    /* the broker is an ordinary program and speaks for ordinary ones: an elevated program is no provider (Windows has none) */
    if (client->elevated)
    {
        WARN( "pid %lu is elevated: its HOST refused\n", client->pid );
        relay_send( client, APPSERVICE_HOSTED, 0, hdr->request_id, E_ACCESSDENIED, 0, 0, NULL, 0 );
        return;
    }
    /* only the application that hosts its package's in-process services; being packaged is not enough */
    if (!client->packaged || !catalog_host_app( client->full_name, host_app ) || wcsicmp( host_app, client->app_id ))
    {
        WARN( "pid %lu may not host (application %s)\n", client->pid, debugstr_w( client->app_id ) );
        relay_send( client, APPSERVICE_HOSTED, 0, hdr->request_id, E_ACCESSDENIED, 0, 0, NULL, 0 );
        return;
    }
    /* a process the broker is ending (background.c): a pipe it opened after its retirement hosts nothing */
    if (background_pid_ending( client->pid ))
    {
        WARN( "pid %lu is being ended: its HOST refused\n", client->pid );
        client->retired = TRUE;
        relay_send( client, APPSERVICE_HOSTED, 0, hdr->request_id, E_ACCESSDENIED, 0, 0, NULL, 0 );
        return;
    }
    client->hosting = TRUE;
    /* the flag tells a process the broker started that it was started for an open (§4) */
    relay_send( client, APPSERVICE_HOSTED, 0, hdr->request_id, 0, background_hosted_flags( client->pid ), 0, NULL, 0 );
    LIST_FOR_EACH_ENTRY_SAFE( open, next, &pending_opens, struct pending_open, entry )
    {
        if (client->proc->connections >= BROKER_CONNECTIONS_PER_PROCESS) break;
        if (wcsicmp( open->target.full_name, client->full_name ) || wcsicmp( open->target.host_app, client->app_id ))
            continue;
        list_remove( &open->entry );
        open->client->proc->pending_opens--;
        open_connection( open->client, open->request_id, open->start, client, open->name, open->name_len );
        free( open );
    }
}

static BOOL add_pending( struct direction *dir, UINT32 id )
{
    if (dir->pending_count >= BROKER_PENDING_PER_CONNECTION) return FALSE;
    dir->pending[dir->pending_count].id = id;
    dir->pending[dir->pending_count].start = GetTickCount();
    dir->pending_count++;
    timer_start();
    return TRUE;
}

static BOOL remove_pending( struct direction *dir, UINT32 id )
{
    unsigned int i;

    for (i = 0; i < dir->pending_count; i++)
    {
        if (dir->pending[i].id != id) continue;
        dir->pending[i] = dir->pending[--dir->pending_count];
        return TRUE;
    }
    return FALSE;
}

/* the requester's answer when the broker drops a message: a RESPONSE with that status, and nothing else */
static void answer_requester( struct connection *conn, int requester, UINT32 request_id, UINT32 status )
{
    relay_send( conn->end[requester], APPSERVICE_DATA, conn->id[requester], request_id, status,
                APPSERVICE_FLAG_FIRST | APPSERVICE_FLAG_LAST | APPSERVICE_FLAG_RESPONSE, 0, NULL, 0 );
}

static void handle_data( struct client *client, const struct appservice_header *hdr, const BYTE *payload, UINT32 len )
{
    struct connection *conn;
    struct direction *in;
    int side, other;

    if (!(conn = find_connection( client, hdr->connection, &side ))) return;  /* closed meanwhile */
    /* a provider that talks on the connection has taken it (its message must not reach an opener that has no id) */
    if (side == 1) accept_connection( conn );
    other = 1 - side;
    in = &conn->dir[side];
    if (hdr->flags & APPSERVICE_FLAG_FIRST)
    {
        if (in->in_message) goto broken;
        in->in_message = TRUE;
        timer_start();
        in->discard = FALSE;
        in->idle = FALSE;
        in->idle_ms = 0;
        /* G1: a sender that streams to a receiver keeping up is idle between its chunks; the allowance grows with
         * the message, a floor of about BROKER_PROGRESS_BYTES_PER_MS (1 MB/s) for a large one */
        in->allowance = BROKER_PROGRESS_MS + (DWORD)((hdr->total < APPSERVICE_MAX_MESSAGE ? hdr->total :
                                                      APPSERVICE_MAX_MESSAGE) / BROKER_PROGRESS_BYTES_PER_MS);
        in->remaining = hdr->total;
        in->request_id = hdr->request_id;
        in->flags = hdr->flags & APPSERVICE_FLAG_RESPONSE;
        in->status = hdr->flags & APPSERVICE_FLAG_RESPONSE ? hdr->status : 0;
        if (in->flags)
        {
            /* a response must answer a request of the other end that is still waiting */
            if (!remove_pending( &conn->dir[other], hdr->request_id )) in->discard = TRUE;
            else if (hdr->total > APPSERVICE_MAX_MESSAGE)
            {
                in->discard = TRUE;
                answer_requester( conn, other, hdr->request_id, APPSERVICE_RESPONSE_MESSAGE_TOO_LARGE );
            }
        }
        else if (hdr->total > APPSERVICE_MAX_MESSAGE)
        {
            in->discard = TRUE;
            answer_requester( conn, side, hdr->request_id, APPSERVICE_RESPONSE_MESSAGE_TOO_LARGE );
        }
        else if (!add_pending( in, hdr->request_id ))
        {
            in->discard = TRUE;
            answer_requester( conn, side, hdr->request_id, APPSERVICE_RESPONSE_RESOURCE_LIMITS );
        }
        /* admission (§2 d): a message larger than a sender's share of the budget never fits (a message the
         * protocol allows always does: BROKER_SENDER_SHARE >= APPSERVICE_MAX_MESSAGE) */
        if (!in->discard && hdr->total > BROKER_SENDER_SHARE)
        {
            in->discard = TRUE;
            if (!in->flags) remove_pending( in, hdr->request_id );
            answer_requester( conn, in->flags ? other : side, hdr->request_id, APPSERVICE_RESPONSE_RESOURCE_LIMITS );
        }
    }
    else if (!in->in_message || hdr->request_id != in->request_id) goto broken;
    if (len > in->remaining) goto broken;
    in->remaining -= len;
    if (!!(hdr->flags & APPSERVICE_FLAG_LAST) != !in->remaining) goto broken;
    if (!in->remaining) in->in_message = FALSE;

    if (in->discard)
    {
        /* the sender's window counts these bytes too: the broker acknowledges what it dropped */
        if (len) relay_send( client, APPSERVICE_ACK, hdr->connection, 0, 0, 0, len, NULL, 0 );
        update_idle( conn, side );
        return;
    }
    /* the sender's window covers what the broker holds for it and what the receiver has not acknowledged (N3) */
    if (in->held_bytes + conn->dir[other].unacked + len > APPSERVICE_WINDOW) goto broken;
    if ((hdr->flags & APPSERVICE_FLAG_FIRST) && !in->waiting)
    {
        struct process *receiver = conn->end[other]->proc;

        /* admitted at once when it fits and nothing waits ahead of it for that receiving process */
        if (!receiver_has_waiters( receiver ) && fits( in, hdr->total ) == FITS)
        {
            if (!reserve( in, hdr->total )) goto limits;
        }
        else
        {
            in->waiting = TRUE;
            in->total = hdr->total;
            list_add_tail( &waiting_list, &in->wait_entry );
            if (!hold_chunk( in, in->request_id, in->status, hdr->flags, hdr->total, payload, len )) goto limits;
            update_idle( conn, side );
            /* the ones ahead of it may wait only for their own senders' shares (this may close conn) */
            admit_waiting( receiver );
            return;
        }
    }
    if (in->waiting)
    {
        if (!hold_chunk( in, in->request_id, in->status, hdr->flags, hdr->total, payload, len )) goto limits;
        update_idle( conn, side );
        return;
    }
    if (!forward_chunk( conn, side, in->request_id, in->status, hdr->flags, hdr->total, payload, len )) goto limits;
    update_idle( conn, side );
    return;

broken:
    WARN( "pid %lu broke the protocol on connection %u\n", client->pid, hdr->connection );
    close_connection( conn, -1, APPSERVICE_CLOSED_UNKNOWN );
    return;
limits:
    WARN( "connection %u: over the broker's limits\n", hdr->connection );
    close_connection( conn, -1, APPSERVICE_CLOSED_RESOURCE_LIMITS );
}

static void handle_ack( struct client *client, const struct appservice_header *hdr )
{
    struct connection *conn;
    int side;

    if (!(conn = find_connection( client, hdr->connection, &side ))) return;
    if (hdr->total > conn->dir[side].unacked)
    {
        WARN( "pid %lu acknowledged more than it got\n", client->pid );
        close_connection( conn, -1, APPSERVICE_CLOSED_UNKNOWN );
        return;
    }
    conn->dir[side].unacked -= hdr->total;
    /* the other end's sender may have a chunk's room again: R2 counts its idle time from here (D2) */
    update_idle( conn, 1 - side );
    relay_send( conn->end[1 - side], APPSERVICE_ACK, conn->id[1 - side], 0, 0, 0, hdr->total, NULL, 0 );
    /* acknowledged bytes are the receiver's now: a fully acknowledged message frees its reservation */
    release_acked( conn, side, hdr->total );
}

/* A pipe connected (client->pid: its client process, as the server recorded it): it joins its process's accounting,
 * shared by all the process's pipes (C2), before it may send anything. FALSE refuses the pipe: the process has
 * BROKER_PIPES_PER_PROCESS already (D1: its silent pipes hold at most that many of the broker's slots), or no memory.
 * The id is only a counting key; the caller's identity comes from identify_caller, which checks the same id. A
 * process id that was reused while the old process's pipe is still being torn down shares the old counts for that
 * moment: the limits are only stricter. */
BOOL relay_client_attach( struct client *client )
{
    struct process *proc;

    EnterCriticalSection( &broker_cs );
    LIST_FOR_EACH_ENTRY( proc, &processes, struct process, entry )
        if (proc->pid == client->pid) goto found;
    if (!(proc = calloc( 1, sizeof(*proc) )))
    {
        LeaveCriticalSection( &broker_cs );
        return FALSE;
    }
    proc->pid = client->pid;
    list_add_tail( &processes, &proc->entry );
found:
    if (proc->pipes >= BROKER_PIPES_PER_PROCESS)
    {
        LeaveCriticalSection( &broker_cs );
        WARN( "pid %lu has %u pipes already: one more refused\n", client->pid, BROKER_PIPES_PER_PROCESS );
        return FALSE;
    }
    proc->pipes++;
    client->proc = proc;
    LeaveCriticalSection( &broker_cs );
    return TRUE;
}

static BOOL same_family( const WCHAR *a, const WCHAR *b )
{
    for (; *a && *b; a++, b++) if (wex_record_lower( *a ) != wex_record_lower( *b )) return FALSE;
    return !*a && !*b;
}

/* G2: the client was identified (identify_caller, its first message): its sender key for the share, and for a
 * packaged client its family's group, interned here (families compared case-insensitively, as Windows compares
 * them). An identified pipe waits for its next message without a deadline, so a family whose processes (an app's
 * children keep its identity) open pipes and say HELLO would otherwise hold every slot of the broker: a family has at
 * most BROKER_PIPES_PER_GROUP identified pipes, and FALSE refuses one more (or no memory). Desktop programs stay per
 * process (BROKER_PIPES_PER_PROCESS, at connect). */
BOOL relay_client_identified( struct client *client )
{
    struct sender_group *group;

    EnterCriticalSection( &broker_cs );
    if (!client->packaged)
    {
        client->sender = client->proc;
        LeaveCriticalSection( &broker_cs );
        return TRUE;
    }
    LIST_FOR_EACH_ENTRY( group, &sender_groups, struct sender_group, entry )
        if (same_family( group->family, client->family )) goto found;
    if (!(group = calloc( 1, sizeof(*group) )))
    {
        LeaveCriticalSection( &broker_cs );
        return FALSE;
    }
    wcscpy( group->family, client->family );
    list_add_tail( &sender_groups, &group->entry );
found:
    if (group->clients >= BROKER_PIPES_PER_GROUP)
    {
        LeaveCriticalSection( &broker_cs );
        WARN( "family %s has %u identified pipes already: one more refused\n", debugstr_w( client->family ),
              BROKER_PIPES_PER_GROUP );
        return FALSE;
    }
    group->clients++;
    client->group = group;
    client->sender = group;
    LeaveCriticalSection( &broker_cs );
    return TRUE;
}

void relay_client_message( struct client *client, const struct appservice_header *hdr, const BYTE *payload,
                           UINT32 payload_len )
{
    struct connection *conn;
    int side;

    EnterCriticalSection( &broker_cs );
    switch (hdr->kind)
    {
    case APPSERVICE_HELLO:
        relay_send( client, APPSERVICE_HELLO, 0, hdr->request_id, 0, 0, 0, NULL, 0 );
        break;
    case APPSERVICE_OPEN:
        handle_open( client, hdr, payload, payload_len );
        break;
    case APPSERVICE_HOST:
        handle_host( client, hdr );
        break;
    case APPSERVICE_DATA:
        handle_data( client, hdr, payload, payload_len );
        break;
    case APPSERVICE_ACK:
        handle_ack( client, hdr );
        break;
    case APPSERVICE_CLOSE:
        if ((conn = find_connection( client, hdr->connection, &side )))
            close_connection( conn, side, APPSERVICE_CLOSED_COMPLETED );
        break;
    case APPSERVICE_LAUNCH:
        launch_request( client, hdr, payload, payload_len );
        break;
    case APPSERVICE_ACCEPT:
        /* only the provider's end accepts */
        if ((conn = find_connection( client, hdr->connection, &side )) && side == 1) accept_connection( conn );
        break;
    case APPSERVICE_ACTIVATE:
        activation_request( client, hdr, payload, payload_len );
        break;
    case APPSERVICE_LISTEN:
        activation_listen( client, hdr );
        break;
    case APPSERVICE_ACTIVATION_DONE:
        activation_done( client, hdr );
        break;
    default:
        WARN( "pid %lu sent the unknown kind %u\n", client->pid, hdr->kind );
        break;
    }
    LeaveCriticalSection( &broker_cs );
}

void relay_client_gone( struct client *client )
{
    struct connection *conn, *found;
    struct pending_open *open, *next_open;
    struct out_message *msg, *next_msg;
    int i, side;

    EnterCriticalSection( &broker_cs );
    launch_client_gone( client );
    activation_client_gone( client );
    /* a close may admit and close others (close_doomed), so the walk starts over after each one */
    for (;;)
    {
        found = NULL;
        LIST_FOR_EACH_ENTRY( conn, &connections, struct connection, entry )
        {
            for (i = 0; i < 2; i++) if (conn->end[i] == client) break;
            if (i < 2) { found = conn; side = i; break; }
        }
        if (!found) break;
        close_connection( found, side, APPSERVICE_CLOSED_UNKNOWN );
    }
    LIST_FOR_EACH_ENTRY_SAFE( open, next_open, &pending_opens, struct pending_open, entry )
    {
        if (open->client != client) continue;
        list_remove( &open->entry );
        client->proc->pending_opens--;
        free( open );
    }
    client->ending = TRUE;
    client->hosting = FALSE;
    LIST_FOR_EACH_ENTRY_SAFE( msg, next_msg, &client->queue, struct out_message, entry )
    {
        list_remove( &msg->entry );
        unqueue( client, msg );
        free( msg );
    }
    if (client->proc && !--client->proc->pipes)
    {
        list_remove( &client->proc->entry );
        free( client->proc );
    }
    client->proc = NULL;
    /* its connections are closed above, so nothing compares this group any more once its last client is gone */
    if (client->group && !--client->group->clients)
    {
        list_remove( &client->group->entry );
        free( client->group );
    }
    client->group = NULL;
    client->sender = NULL;
    LeaveCriticalSection( &broker_cs );
    SetEvent( client->stop );
}

/* is there anything relay_timer has to look at again? */
static BOOL timer_needed(void)
{
    struct connection *conn;
    int side;

    if (!list_empty( &pending_opens ) || background_needs_timer() || activation_needs_timer()) return TRUE;
    LIST_FOR_EACH_ENTRY( conn, &connections, struct connection, entry )
    {
        if (!conn->accepted) return TRUE;
        for (side = 0; side < 2; side++)
            if ((conn->dir[side].in_message && !conn->dir[side].discard) || conn->dir[side].pending_count) return TRUE;
    }
    return FALSE;
}

/* deadlines: opens that found no provider, requests that got no response, messages that stopped moving. FALSE when
 * there is none: the next one begins with timer_start */
BOOL relay_timer(void)
{
    struct pending_open *open, *next_open;
    struct connection *conn;
    DWORD now = GetTickCount();
    unsigned int i;
    BOOL needed;
    int side;

    EnterCriticalSection( &broker_cs );
    LIST_FOR_EACH_ENTRY_SAFE( open, next_open, &pending_opens, struct pending_open, entry )
    {
        if ((LONG)(now - open->deadline) < 0) continue;
        list_remove( &open->entry );
        open->client->proc->pending_opens--;
        relay_send( open->client, APPSERVICE_OPENED, 0, open->request_id, APPSERVICE_STATUS_APP_UNAVAILABLE,
                    0, 0, NULL, 0 );
        free( open );
    }
    background_timer( now );
    activation_timer( now );
    LIST_FOR_EACH_ENTRY( conn, &connections, struct connection, entry )
    {
        /* a provider that did not accept in time: the opener gets AppUnavailable, the provider CLOSED */
        if (!conn->accepted && (LONG)(now - conn->accept_deadline) >= 0)
        {
            WARN( "connection %u: pid %lu did not accept it in time\n", conn->id[1], conn->end[1]->pid );
            conn->doomed = TRUE;
            continue;
        }
        for (side = 0; side < 2; side++)
        {
            struct direction *dir = &conn->dir[side];

            /* R2: a sender that started a message and leaves its window's room unused would hold the receiver's
             * reservation (or its place in line) for ever; its idle time is added up over the message (D2) */
            if (dir->in_message && !dir->discard && idle_time( dir, now ) > dir->allowance)
            {
                WARN( "connection %u: pid %lu stopped in the middle of a message\n", conn->id[side],
                      conn->end[side]->pid );
                conn->doomed = TRUE;
            }

            for (i = 0; i < dir->pending_count; )
            {
                if (now - dir->pending[i].start < BROKER_REQUEST_DEADLINE_MS) { i++; continue; }
                answer_requester( conn, side, dir->pending[i].id, APPSERVICE_RESPONSE_UNKNOWN );
                dir->pending[i] = dir->pending[--dir->pending_count];
            }
        }
    }
    close_doomed();
    needed = timer_needed();
    timer_idle = !needed;
    LeaveCriticalSection( &broker_cs );
    return needed;
}
