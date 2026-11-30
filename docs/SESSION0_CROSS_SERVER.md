<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# Objects across Wine servers (R6 step 3 design note)

Status: design draft 3, 2026-11-24, by session 0 (the orchestrator). Draft 1 was reviewed by Codex, draft 2 by the
Session 0 reviewer (both static, read-only, against development's Wine); their findings are folded in and listed at
the end. **X0 has a go** under the reviewer's five conditions, which this draft writes in (M0, M2, M3, tests). It
continues [SESSION0_PROCESS_IDS.md](SESSION0_PROCESS_IDS.md) (R6 steps 1 and 2: ids leased by session 0, real ids
across the pipe bridge) and takes up option (b) of [SESSION0_SPLIT_REVIEW.md](SESSION0_SPLIT_REVIEW.md), kept in
reserve until now.

**The owner's rule for this design (2026-11-24):** choose the best pattern for each problem; several mechanisms side by
side are fine. The only limit is licence terms: ideas and patterns may be taken from anywhere, code only under a
licence compatible with ours (see "Prior art").

## The problems

With session 0, every user's logon has its own Wine server, and session 0 has one. Objects live in exactly one
server. Today a program can reach another server's objects in only three ways: the machine registry (held by session
0), named pipes (bridged by session 0), and process and thread ids (unique since R6 step 1, but only as numbers).

| # | Problem | Who needs it | Today |
|---|---|---|---|
| P1 | **`Global\` named events, mutexes and semaphores.** A program in a session and a service in session 0 open the same `Global\Name` and expect one object. | Installers and their update services (Edge's updater is the current suspect: Edge fails to install when WebView2 is absent, i.e. when the updater service is set up in the same run), any service that coordinates with a per-user helper | Each server has its own `\BaseNamedObjects`, so the two sides get two different objects and wait forever or race |
| P2 | **`Global\` named sections** (shared memory between a service and a session program) | Same kind of software; agents with a mapped status block | Two unrelated sections |
| P3 | **Waiting on another server's process** and reading its exit code | B76: Click-to-Run waits on Word; any service that tracks its clients | `OpenProcess` on a foreign id fails cleanly (R6 step 1), so the service must run in the caller's server |
| P4 | **Querying and reading another server's process**: basic information, image name, PEB and command line (`VM_READ`), its primary token | B76 (24 opens for query, 6 PEB and command-line reads, the token for query and duplicate, per Word start) | Same as P3; Click-to-Run runs one service per session |
| P5 | **Which server owns an id** | Routing of P3/P4 | Session 0 knows the block table |
| P6 | **A server or session 0 goes away** while another holds references into it | All of the above | Not needed yet |

Out of scope: window messages across sessions (Windows does not allow them either), the registry (already in session
0), named pipes (bridged since T5.2), ALPC and COM's `OLE_<oxid>` pipes (R6 step 4, case by case).

## Trust and constraints

- **Who is trusted** (unchanged since T1, `server/session0.c`'s header and `peer_trusted`): session 0 believes a user's
  server only when the launcher started it: its uids are the user's, its saved group is the system group and its real
  group is not (`wex_sysrun_peer_ok`, with a pidfd pin), and it is not dumpable (`server/sysrun.c`), so the user
  cannot attach to it or change its memory. Its token descriptions (user, groups, privileges, elevation) are believed
  for its own user and its session's system role; another user's account is refused (`described_token_bound`).
  **Programs are not trusted**, in any server. A bug in a user's server that lets a program steer it is therefore a
  machine-wide problem, as it has been since T1; this design adds requests to that surface and keeps each one narrow.
- **Defence in depth where it is cheap.** Draft 1's review pointed out that `described_token_bound` accepts a
  description of SYSTEM, LocalService or NetworkService from any trusted server (its session's system role). That is
  by design, but new paths in this document must not widen it. Three places where draft 2 would have:
  - **The session id.** A description carries its own session id (`wex_token_desc.session_id`), which
    `create_bound_token` does not check. Every request of this design turns a description into a token only through
    one new function, `link_bound_token()`: the account binding of `described_token_bound`, plus a session id that
    must be the link's (a description naming another session is refused). M1's "the session is the link's" rests on
    it.
  - **The impersonation level.** `token_create_described` always builds a primary token, so a thread impersonating at
    identification or anonymous level would be described as if it could act. The caller's server refuses those levels
    with `STATUS_BAD_IMPERSONATION_LEVEL` before it describes the effective token, as Windows does for opens with such
    a token.
  - **A user's server acting for another user's server.** Not in this design: M3 serves only callers in session 0
    (below).
- **Wine's own named objects.** Making `\BaseNamedObjects` machine-wide also makes machine-wide the per-user objects
  Wine creates there directly: `WineWaylandZones` (`dlls/winewayland.drv/wayland_zones.c`) and
  `WineAppContainerRegistrationLock` (`dlls/kernelbase/security.c`), both mutexes. One user could then deny or hold
  another user's. Before X1, every name Wine creates in `\BaseNamedObjects` is audited, and the per-user ones move to
  `\Sessions\N\BaseNamedObjects` (small stock changes, listed in `STOCK_CHANGES.md`). userenv's `Global\` machine
  policy events (`dlls/userenv/gpolicy.c`) are rightly global, and are X1's in-tree test with the GPO lab.
- **Access is decided where the object lives**, against the caller's token, as on Windows. A check in the caller's
  server is at most a shortcut. Access masks sent back with an answer are information, never authority: the owner
  keeps the granted rights in its own table (M0).
- **Plain prefixes, the setup account and development mode keep stock Wine behaviour**: they have no session 0.
- **Session 0 restarts** (updates, crashes) must not hang a session: every reference into another server carries
  that server's epoch and fails cleanly when the server is gone.

## Prior art

| Source | What it does | What we take | Licence and use |
|---|---|---|---|
| Windows' object manager | Per-session `\Sessions\N\BaseNamedObjects`; `Global\` resolves to `\BaseNamedObjects`; server silos give containers their own namespace | The namespace layout (M1) | Behaviour only (documented API, black box) |
| Android Binder | Proxies keyed by a per-process handle the kernel translates; counted references across the boundary; `linkToDeath` tells holders when the owner died | Owner-side reference table, counted references, death notices (M0, M3, M6) | Apache-2.0: pattern only, no code (Apache-2.0 code would make the module GPL-3.0) |
| Chromium's Windows sandbox broker | Targets forward calls to a broker that checks policy and performs them; client-side checks are only a speed-up; brokers serve each other's targets | Forwarding with the decision at the owner (M1-M4) | BSD-3-Clause: pattern; no code planned |
| Wine's own server | Waits are evaluated whole in one place before any object is consumed (`server/thread.c`) | All of a wait's objects in one coordinator (M2) | LGPL, the code we change |
| Linux `ntsync` (6.14) and `server/inproc_sync.c` | NT sync objects as kernel objects behind descriptors | Not used in this draft (see "Deferred"): objects in one wait must share one device instance, and a descriptor lets its holder pass any mutex owner id | Kernel uapi (GPL-2.0 WITH syscall note), Wine (LGPL) |
| Wine's session shared memory (`win32u`) | Server-written section, read-only to clients, seqlock | Not needed now: session 0 routes by its own table (M5 deferred) | LGPL |
| DCOM's object exporter | Proxies kept alive by pings | Not needed while links report closure; kept in mind | Behaviour only |

## M0. The foundation: one capability and lifetime protocol

Everything below uses one protocol on the session link, built first.

- **Server epochs.** Each server has an identity that survives link resets and changes on restart: its Unix pid,
  its start time (as `id_block_owner_alive` already uses) and a random 64-bit boot nonce. The link serial is not an
  epoch (it numbers orders on one connection). Each link also gets a connection number.
- **References are owner-side table entries.** When an owner grants access to one of its objects for a remote
  caller, it stores an entry: the object (pinned with a reference), the rights granted, the caller's account and
  token (for auditing and re-checks), and the link it was issued to. It returns an opaque 64-bit reference id. Every
  later operation names that id and is checked against the entry: right link, right epoch, right granted rights. A
  reference cannot be used on another link or after the owner's restart.
- **Counted, released, cancelled.** The holder releases when its handle closes; release and cancel are idempotent.
  When a link closes for good (the peer's epoch has ended), the owner drops all entries issued to it.
- **Asynchronous dispatch.** Requests that depend on the peer (waits, forwarded queries) are asynchronous on both
  sides: the caller's thread waits as for any server wait, and nothing blocks the server's main loop. The existing
  synchronous `link_request` (2 s) stays for session 0's own short requests only.
- **Tokens.** Every request that carries the caller's identity carries a description, which the receiver turns into
  a token only with `link_bound_token()` (see "Trust and constraints": account, session and impersonation level).
- **Caps on what is in flight, not rate limits** (rate limits fail at random; caps give back-pressure). Per account,
  starting values: 16384 references, 4096 registered waits and subscriptions, 256 requests in flight per link, 4 MiB
  queued. Over a cap: `STATUS_INSUFFICIENT_RESOURCES`. Session 0 logs an account at half of any cap. Frames stay
  within the link's 64 KiB message limit, headers included (`include/wine/wex_session0.h`).
- **Subscriptions are level-triggered.** A subscription to an object's readiness (M2's mixed waits) fires whenever the
  object is ready, not once per change, so no wake-up is lost between a notice and the next request.
- **Try-acquire is not cancellable by the holder.** Once a try is sent, the holder waits for its answer; a success
  wins over a timeout or an APC that arrived meanwhile (the object was taken, so the wait reports it). A failed try
  re-arms the subscription in the same message.

## M1. One global namespace, held by session 0 (P1, P2)

- In a server linked to session 0, `\BaseNamedObjects` (what `Global\` names and the
  `\Sessions\N\BaseNamedObjects\Global` link resolve to, `server/directory.c`) becomes a **remote directory**: opens
  and creations in it go to session 0 over the link. Session 0's own `\BaseNamedObjects` is the one real directory.
  Every alias that resolves into it is rebound, not only `Global`. `\Sessions\N\BaseNamedObjects` stays in the
  session's server, so `Local\` and unprefixed names (`BaseGetNamedObjectDirectory`, the PEB's session) stay local, as
  on Windows.
- Types: event, mutex, semaphore (M2) and anonymous sections (M4). Other types named in the global directory
  (waitable timers, jobs, symbolic links, anything else) **stay local to the caller's server, as today**, with a
  FIXME: refusing them would break what works within one session now.
- Results pass through faithfully: `CreateMutex(Global\X)` on an existing object succeeds with
  `ERROR_ALREADY_EXISTS` (single-instance checks rely on it), a name of another type gives
  `STATUS_OBJECT_TYPE_MISMATCH`, a denied open `STATUS_ACCESS_DENIED`.
- Not covered, documented: `Session\N\` names (`\Sessions\BNOLINKS`), with which a service in session 0 opens a
  session's object. They fail as path-not-found today and keep doing so.
- **Rights after the open.** The owner's reference records the rights granted. `DuplicateHandle` of a remote object
  asking for **more** than that is refused at the holder (`STATUS_ACCESS_DENIED`; a new open is the way to more
  rights); asking for less is enforced by the holder's server, as for any handle. So "masks are information" holds at
  the owner, and the holder's server enforces narrower handles itself.
- AppContainer callers: the description carries the package SID and capabilities, so session 0's check sees them
  (tested).
- Session 0 decides with the caller's token as its server describes it: the object's security descriptor for opens,
  the directory's descriptor for creations, and `SeCreateGlobalPrivilege` for **creating sections and symbolic
  links** from a session other than 0, which is what Windows documents; opens and event/mutex/semaphore creation do
  not need it. The session is the link's, not a claim in the request.
- The answer is a reference (M0). The caller's server makes a local handle to a **remote object** holding it.

## M2. Synchronization objects: one coordinator per wait (P1)

Global events, mutexes and semaphores live only in session 0. A program's handle to one is a remote object in its own
server; every operation goes to session 0, which checks the granted rights in its table and performs it there:
set, reset, pulse, release (with the caller's thread id, which session 0 checks against the lease of the link's
server: a thread can only release a mutex it owns), query.

Waits follow one rule from Wine's own server: **all of a wait's objects are evaluated in one place before any is
consumed** (`server/thread.c`). So:

- **A wait on global objects only** (one object, or several with wait-any or wait-all) is sent whole to session 0 and
  performed there, exactly as a local wait: atomic wait-all, one winner for wait-any, auto-reset events consumed once,
  `PulseEvent` releasing only the waits present at that moment, abandoned mutexes reported as `WAIT_ABANDONED`.
  Session 0 records the waiting thread under the caller's server's lease, so mutex ownership and abandonment (the
  thread or its server ends) are kept at the owner. Timeouts and alerts (APCs) cancel the remote wait; a cancel that
  crosses a grant gives the grant back by the owner's own rules (it is still one coordinator).
- **Wait-any mixing local and global objects: a loop in ntdll, with hints.** (X1 replaced this for sessions with
  server syncs by step 5, a wait call in the holder's server: "X1 design", "Mixed waits". It stays the design for
  sessions with `/dev/ntsync`, B210.) The caller's server cannot always look
  at its local objects itself: with `/dev/ntsync`, Wine's events, mutexes and semaphores are in-process objects that
  ntdll waits on in the kernel and the server never sees (`server/inproc_sync.c`, `event.c`, `mutex.c`). So:
  - Each remote object in the caller's server has a **hint**: an internal sync object (`create_internal_sync`), set
    by the caller's server when session 0's level-triggered subscription (M0) reports the remote object ready.
  - ntdll waits on the local objects plus the hints, by whatever means it uses for locals (the kernel, or the
    server's select). Local objects are therefore only ever consumed by an ordinary, atomic wait.
  - When a hint's index wins, ntdll sends one **try-acquire** for that remote object (a zero-timeout wait at session
    0, atomic there). Success returns that index. Failure resets the hint and re-arms the subscription in the same
    message, and ntdll waits again with the remaining timeout. At most one try is in flight per wait, and it is not
    cancelled (M0).
  - Index order comes with it: the wait returns the lowest ready index, as `WaitForMultipleObjects({stop, work})`
    patterns expect.
  - The remote object's sync must never hand the hint out as the object itself (`get_inproc_sync` would): for a
    remote object it answers "not in-process", so a wait on global objects only goes to the server's select and,
    whole, to session 0.
  - Documented limits: a `PulseEvent` on a global event can be missed by a mixed wait (Microsoft itself calls
    `PulseEvent` unreliable); under contention for a global mutex, mixed waiters can be overtaken by waits made
    entirely at session 0, since they only see hints; `SignalObjectAndWait` with a remote side is not atomic (it
    signals, then waits).
- **Session 0's own server does not use `ntsync`** (`get_inproc_device_fd()` gives -1 there), so it stays a classic
  coordinator: its main loop can hold and satisfy waits on global objects, which it could not do on `ntsync`
  descriptors (they cannot be polled). User servers may use `ntsync` or not; the hint loop works either way. Debian
  13's kernel (6.12) has no `ntsync`, so nothing changes today, but a 6.14 kernel must not change behaviour silently:
  the tests run in both modes where `/dev/ntsync` exists.
- **Wait-all mixing local and global objects:** refused with `STATUS_NOT_SUPPORTED` in this design. It cannot be made
  atomic without moving the local objects to session 0 too. If real software needs it, the answer is to make those
  local objects global for that process, not a rollback scheme.
- The registry relay (`registry_relay`) is notification plumbing; M2 uses its idea (a cookie on the link turns into a
  local wake-up) only for the notify-only half of mixed waits.

## M3. Process objects across servers (P3, P4)

- **Callers in session 0 only.** B76 needs a service in session 0 to reach a session's process; nothing needs one
  user's server to act on another's. A user's server acting on a token from another user's server, including that
  server's system role, is a new trust edge and gets its own review if it is ever wanted. Until then `OpenProcess`
  from a session on another session's or session 0's process keeps failing cleanly, as since R6 step 1.
- `OpenProcess` in session 0 on an id in a session's block (the lease table says whose) is sent to that session's
  server. The owner checks the requested rights against the caller's token and the target's descriptor and issues a
  reference (M0) to the pinned process.
- **Open versus use.** The open is granted with the rights the descriptor allows, `PROCESS_VM_WRITE` and
  `PROCESS_VM_OPERATION` included (B76 asks for them at open but never uses them). The operations implemented in this
  design are the ones listed below; any other operation on a remote process fails with `STATUS_NOT_SUPPORTED`.
- **Waits and exit code:** the owner sends a death notice with the exit code to every holder when the process ends.
  The remote process object sets an internal sync, as a local process does, so waits work with or without `ntsync`.
  Once signaled, it answers `ProcessBasicInformation` itself (exit status from the notice, id and parent cached at
  open), so `GetExitCodeProcess` after the wait works without the owner.
- **Queries, class by class**, each with Windows' access rule, answered by the owner from the owner's own data:
  `ProcessBasicInformation` (with `PROCESS_QUERY_LIMITED_INFORMATION` for the limited fields as Windows does),
  `ProcessImageFileName` and `ProcessImageFileNameWin32`, `ProcessSessionInformation`, `ProcessTimes` (from the owner:
  Wine's ntdll today computes times from the querying Unix process, which is wrong for a remote one), `ProcessWow64Information`,
  `ProcessPriorityClass`. Other classes: `STATUS_NOT_SUPPORTED`, with a FIXME once per class at the owner, so one
  c2r-split lab run shows which further classes Click-to-Run uses.
- **Memory reads** (`NtReadVirtualMemory`, `PROCESS_VM_READ` in the reference): the owner reads through its own pinned
  process object, the same path a local read with a `VM_READ` handle takes (`server/process.c`). At most 64 KiB of
  data per request minus the frame header; larger reads are split. Never a Unix pid from the caller, never a
  process-memory descriptor handed out. The caller treats the bytes as data.
- **The process's token** (`OpenProcessToken`) only towards session 0: a service in session 0 opening a session
  process's token. The owner checks the token's descriptor (R7) and sends a description; session 0 builds the token
  with `create_bound_token`, so it is bound to the link's account under the existing trust rule. A user's server never
  gets a token of session 0 or of another user (`STATUS_ACCESS_DENIED`). Restrictions, integrity and elevation are kept
  as described.
- Threads of another server, handles inside a remote process (`DuplicateHandle`), and memory writes: not in this
  design.

**X3 as built (2026-11-27, Wine `claude/x3-process-waits`, `server/session0_xproc.c`):**
- Routing: session 0's `open_process` asks `session0_id_owner` whose live block the id is in (not session 0's own) and
  `x_peer_of_server` for that server's epoch. No link: `STATUS_INVALID_CID`, as before X3.
- The open is asynchronous, in the `accounts_forward` pattern: `open_process` answers `STATUS_PENDING` with a call
  object in its handle; `NtOpenProcess` waits on it and takes the handle with the new request `x_process_result`. The
  call runs `OPEN` (kind `WEX_X_KIND_PROCESS`, the name is the id), then `INFO` (new frame `WEX_X_INFO`, class in the
  body) when the limited query right was granted, then `SUBSCRIBE` when `SYNCHRONIZE` was. A wait-only open asks the
  owner nothing more.
- Queries: the owner answers `INFO` from its own process (`struct wex_x_process_info`: `get_process_info`'s fields and
  the image's NT name), with the limited query right in the entry, for the listed classes only (others: a FIXME per
  class at the owner, `STATUS_NOT_SUPPORTED`). Session 0 takes it at the open and again at the death notice, and
  `get_process_info` / `get_process_image_name` on the remote handle answer from it, so `ProcessBasicInformation`,
  `ProcessTimes`' creation and exit times, `ProcessSessionInformation`, `ProcessWow64Information`,
  `ProcessImageFileName(Win32)` and `GetPriorityClass` work without a round trip per query. Limit: a priority class
  changed after the open is not seen (taken again at the death notice only). User and kernel times are 0, as Wine
  gives them for any process but the caller's own.
- **The owner is a user's server, of that user's account.** Session 0 does not take from it what it already knows:
  a reply whose pid is not the one asked for is refused, and the session is the link's. The image name, exit code,
  parent id and times stay the owner's claims: session 0 code must not base a security decision on them beyond what
  that user could claim anyway.
- **A deadline (the review):** the open ends after 5 s without an answer (a stopped or busy user's server) with
  `STATUS_INVALID_CID`, as before X3; a late answer releases the owner's entry and frees the held one at once.
- Every other request on the remote handle (`get_process_from_handle`) is `STATUS_NOT_SUPPORTED`, with a FIXME once
  per request in session 0's log (so a lab run shows what a program asks for).
- The remote object has its own type (named "Process", the process type's mapping), so SeDebugPrivilege's rule for
  processes does not apply to it, and a descriptor that allows exactly the granted rights: `DuplicateHandle` asking
  for more is `STATUS_ACCESS_DENIED`, for less is narrowed by session 0 as for any handle.
- Death: the owner's process end calls `x_object_changed` (a stock change); the notice makes session 0 ask `INFO`
  again (exit code, end time) and signal the object. The owner's epoch ending (M6) signals it with exit status
  `STATUS_CONNECTION_DISCONNECTED`; so does a refresh the owner cannot answer.
- The owner refuses the kind in session 0 itself (`STATUS_ACCESS_DENIED`): a user's server never opens session 0's
  processes or another user's (M3's first rule).
- `WEX_SESSION0_VERSION` 9 (the new frame and kind). Tests: suite section `s0_xproc` (`scripts/x3-process-probe.c`).

**X4 as built (2026-11-27, Wine `claude/x4-process-read-token`, on X3):**
- Two frames, `WEX_X_READ` (an address and at most `WEX_X_MAX_READ`, 60 KiB, so the reply is one frame) and
  `WEX_X_TOKEN` (the access asked for on the token), served through the kind's new `read` and `token` operations.
- Session 0's side: `read_process_memory` and `open_token` on the remote handle give `STATUS_NOT_SUPPORTED` (as every
  unserved request, X3); ntdll then calls the new request `x_process_call` (`WEX_PCALL_READ` or `WEX_PCALL_TOKEN`),
  waits on the call and takes the result with `x_process_result` (the bytes, or the token's handle). A read is split
  into pieces in ntdll; a later piece's failure gives `STATUS_PARTIAL_COPY`. The same 5 s deadline as the open
  (`STATUS_IO_TIMEOUT`, an error status), late answers dropped.
- The owner reads through its own process object (`read_process_memory`, the path a local `VM_READ` read takes),
  with `PROCESS_VM_READ` in the reference; never a Unix pid from the caller, never a descriptor handed out.
- The token: the owner checks the requested access against the token's own descriptor for the caller's token (the
  reference's, from `link_bound_token`), with the limited query right in the reference, and sends the description and
  the rights given; session 0 builds the token only through `link_bound_token`, bound to the link's account and
  session, and makes the handle with those rights. The kind is refused in session 0 itself, so a user's server never
  gets a token this way.
- **The review's fixes:** the token's descriptor is checked for the caller of `OpenProcessToken` (its thread's token
  if impersonating, else its process's), described and sent with the request as `OPEN` sends its own, not for the
  identity that opened the process; and the handle's rights are the owner's mask clamped to the mapped request (all
  it gives only for `MAXIMUM_ALLOWED`).
- **The token is a copy made at the open.** Adjusting it (privileges, its default DACL) does not reach the real
  process; on Windows it is the same object.
- **Its groups, privileges and elevation are the user's server's claims**; only the user SID is bound to the link's
  account (T1). X4 is batched only together with the hardening that verifies Administrators and the other privileged
  groups of link-bound tokens against session 0's accounts record (the reviewer's condition).
- Not in this change: `NtQueryVirtualMemory` (`VirtualQueryEx`) on a remote process is `STATUS_NOT_SUPPORTED`, with
  X3's FIXME, so a lab run shows who asks.
- **A session's system role's memory is not readable over X4** (access denied): the system role is not dumpable, so
  its owner, the user's server, cannot read it for anyone. This is deliberate: a read past that would need Linux
  privileges for session 0 (`CAP_SYS_PTRACE` or root), which session 0 does not have (it is not root-equivalent).
  Windows differs: there SYSTEM with `SeDebugPrivilege` can read it.
- Tests (`s0_xproc`): session 0's 64-bit opener reads a 200 KiB buffer of a standard user's process (four pieces)
  byte for byte, an unmapped address gives an error, a handle without `PROCESS_VM_READ` is refused (5); 64-bit and
  32-bit openers get the process's token, whose user is the standard user's SID and whose session is the user's,
  with no SYSTEM group. With B132: a process of the session's system role opens, its token is the user's mapped
  token (the user's SID, SYSTEM deny-only, never session 0's SYSTEM), and its memory read is refused (5)
  (`st_session0_opens_a_system_roles_token_as_the_users_mapped_token`).

## M4. Global sections: anonymous, exact-sized, sealed (P2)

Only **anonymous (pagefile-backed) sections** are shared across servers. Session 0 creates the backing itself for a
global section: a `memfd` of exactly the section's size, with mode 0600 for session 0's account (so another account
cannot reopen it through `/proc/self/fd`), sealed against growing and shrinking and with its seals locked
(`F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL`). For a caller granted only `SECTION_MAP_READ`, session 0 sends a
read-only descriptor opened from it; the permissions keep the receiver from reopening it writable. Execute rights:
not granted across servers (a global section mapped executable is refused). Wine's own anonymous backing today
(`memfd_create(..., MFD_EXEC)` without seals, `server/mapping.c`) is not exported as it is.

File-backed global sections (a named section over a file) are refused: a descriptor would give the whole file, beyond
the section's bounds. Image sections are never shared.

## M5. A directory of id owners: deferred

Session 0 already routes every M3 request with its own block table; nothing else needs the table now. If listings
need it later, the plan stays: session 0 writes a fixed-size read-only section with the seqlock layout of Wine's
`win32u` session memory, sized for all 4096 blocks so it never grows.

## M6. Lifetime and restarts (P6)

- A reference whose owner's epoch has ended fails every operation with `STATUS_CONNECTION_DISCONNECTED`, and a wait on
  it ends with that failure (`WAIT_FAILED`). Never `WAIT_ABANDONED`: that means the caller now owns a surviving mutex.
  Never "signaled": a lost link is not a process exit.
- **Link loss is not server death.** When a link drops and the peer's epoch is still alive (same pid, start time and
  nonce), references wait for the link to come back (the existing relink) for a bounded time, then fail as above.
- **A server's death does end its processes** (a Wine server takes its clients with it). For remote process objects
  whose owner died, the death notice cannot come; once the owner's epoch is confirmed ended (not on link loss alone),
  the holder marks them signaled, since a Wine client really dies with its server (ntdll aborts on a lost server
  socket). Their exit status is `STATUS_CONNECTION_DISCONNECTED` (a fixed non-zero code), and
  `ProcessBasicInformation` keeps working from the cached values.
- **Session 0 restart:** global objects lived in session 0, so they are gone. Holders' references fail as above, and
  a new open of the name creates a new object. Programs that keep a global handle across a session 0 restart see
  their operations fail instead of silently splitting one name into two objects. A "keeper" process that holds
  global objects across session 0 restarts was considered and is not planned: session 0 restarts are rare, and
  services restart with it.
- When a user's server ends, session 0 drops its references, ends its registered waits, and releases (as abandoned)
  global mutexes held by its threads.

## Order of work

Each step is its own branch, with tests in the system tier suites and the reviewer's review; prefixes without
session 0 keep stock behaviour.

1. **X0: M0**, the protocol: epochs, the owner-side reference table, `link_bound_token()`, asynchronous dispatch,
   caps, release and cancel, level-triggered subscriptions and the uncancellable try; session 0's server without
   `ntsync`. Tests:
   - forged and stale references are refused, and a reference cannot be used over another link;
   - a description naming another session, and an identification-level impersonation, are refused;
   - a holder server killed with live references: the owner drops them all, nothing leaks;
   - link loss while the peer's epoch lives: references survive the relink;
   - a release sent twice; a frame at the 64 KiB limit; each cap;
   - a session 0 restart.
   Before X1: the audit of Wine's own names in `\BaseNamedObjects` (see "Trust and constraints").
2. **X1: M1 and M2 for events**, global-only waits. The likely fix for the Edge installer, if its trace shows a
   `Global\` wait (to be confirmed from the other session's updater log before building). Tests: a service in session
   0 and a program in a session share `Global\` events both ways; `Local\` stays per session; access checks with a
   standard user and a denied descriptor; `PulseEvent` and auto-reset across servers.
3. **X2: mutexes and semaphores**, ownership and abandonment across servers; then mixed wait-any; mixed wait-all
   refused.
4. **X3: M3 waits and queries.** B76's lab then checks Click-to-Run in session 0 (it also needs X4).
5. **X4: M3 memory reads and the process token towards session 0.**
6. **X5: M4 sections** (design below, "X5 design").

Status (2026-11-29): X0 shipped (batch 11.34), X3 and X4 shipped (batch 1157). **X1 and X2 were never built.** X5 is
next and builds M1's namespace routing for sections only (the orchestrator's decision (a), below); X1 later adds
events to that routing, X2 mutexes and semaphores.

## X5 design: M4 sections (draft 2, 2026-11-29; signed off for code by the reviewer)

Written by X0's session after X3 and X4 shipped (batch 1157) and before any X5 code. Draft 1 got the reviewer's design
GO with option (a) under five conditions (C1-C5) and the orchestrator's answers; draft 2 folds them in, with the
Windows measurements ("Measured on Windows" below). Names follow
`include/wine/wex_session0.h`, `server/session0_x.c`, `server/session0_xproc.c` and `server/mapping.c` on development
(Wine 1df75250).

### What X5 delivers

`CreateFileMapping(INVALID_HANDLE_VALUE, ..., "Global\\Name")` and `OpenFileMapping(..., "Global\\Name")` from a
session and from session 0 reach **one** pagefile-backed section, owned by session 0, mapped by both sides onto the
same memory. A service's status block, an agent's shared ring, an installer's handshake section (P2). Everything else
about sections stays as it is.

### It needs M1's namespace, which X1 has not built

X1 (M1 and M2 for events) was not built: its open question (does Edge's updater wait on a `Global\` object?) was
never answered, and X3/X4 came first for B76. M4 cannot work without M1's routing: a `Global\` creation in a session
must go to session 0. Two ways, for the reviewer and the orchestrator to choose:

- **(a, proposed) X5 builds M1's routing, for sections only.** The remote-directory machinery (an open or creation
  in a session's `\BaseNamedObjects` goes to session 0 over the link, every alias that resolves there rebound, the
  results passed through faithfully, `SeCreateGlobalPrivilege` for creations from a session other than 0) is built as
  M1 describes it, with kind `WEX_X_KIND_GLOBAL` (1, already reserved for X1) and an object type in its `OPEN` body.
  X5 enables one type, the section; every other type keeps resolving locally, as today (M1's rule, with its FIXME).
  X1 later adds the event type to the same routing instead of building it.
  **Generic from the first line (C1):** the routing (name resolution and alias rebinding under `\BaseNamedObjects`,
  the `SeCreateGlobalPrivilege` check, results and statuses passed through, the pending call) knows no type. Each type
  is one entry of a table: `WEX_X_TYPE_SECTION` with its create and open body, its reply decoder and its holder
  constructor. X1 adds events as one more entry. The result request is one type-keyed request for M1's types,
  `x_object_result`, which sections use now and events later (X3's `x_process_result` stays as it is).
  **Transitional deviation until X1:** with only sections routed, a session can hold a local event `Global\Foo` while
  session 0 holds a section `Global\Foo`: one name, two objects. Wine's own names were already moved out
  of `\BaseNamedObjects` (batch 1151, the audit M1 asked for); there are no Wine sections there.
- (b) X1 first, as the order of work says, then X5 on it. Costs X1's whole M2 (waits, hints, the coordinator) before
  any section works.

**Decided: (a)** (the orchestrator, 2026-11-29). The rest of this note assumes it.

### Who owns a global section

Only session 0. M1 makes session 0's `\BaseNamedObjects` the one real directory, so every global section lives
there, whoever created it. A user's server is only ever a **holder** of a section. Consequently descriptors only ever
travel from session 0 to a user's server, never the other way (below).

### The backing (M4 as reviewed)

Session 0 makes every anonymous section created in its `\BaseNamedObjects` (by its own processes or for a session)
with a backing of its own, not `create_temp_file`'s (`memfd_create(..., MFD_EXEC)`, mode 0777, unsealed):

- `memfd_create("wine-global-section", MFD_CLOEXEC | MFD_ALLOW_SEALING | MFD_NOEXEC_SEAL)` (Linux 6.3; Debian 13's
  6.12 has it; without it, `MFD_ALLOW_SEALING` and the mode below). `MFD_NOEXEC_SEAL` only stops `execve` of the file
  and `chmod +x`; it does not stop an `mmap(PROT_EXEC)` of the descriptor (C5, see "Execute" below for the guarantee
  that holds);
- `ftruncate` to the section's size rounded to the page (as `mapping_init` rounds an anonymous one), then
  `fchmod(0600)` (session 0's account only, so another account cannot reopen it through `/proc/<pid>/fd`);
- `F_ADD_SEALS` `F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL` (writes stay possible for writers; nothing can resize it
  or add or remove seals).

Session 0's own processes map it as today (the fd object wraps that memfd). Unnamed sections and sections in other
directories keep `create_temp_file`.

### The protocol (`WEX_SESSION0_VERSION` 10)

- `OPEN`, kind `WEX_X_KIND_GLOBAL`, body `struct wex_x_global_open`: the object type (`WEX_X_TYPE_SECTION`), the
  disposition (open, or create-or-open), for a creation the size, the page protection and the `SEC_*` flags, and the
  object attributes' flags (`OBJ_OPENIF`, case); then the description, then the name relative to
  `\BaseNamedObjects`, then for a creation the security descriptor the caller passed (its own size field; at most what
  fits the 64 KiB frame).
- The reply to a section `OPEN`: `ref`, `struct wex_x_section_info` (granted access, the size, the `SEC_*` flags, and
  whether it was created or already existed, so `ERROR_ALREADY_EXISTS` passes through), and **one descriptor** in
  `SCM_RIGHTS`: the memfd, or for a caller granted `SECTION_MAP_READ` without `SECTION_MAP_WRITE` a read-only one
  session 0 opened from it (`/proc/self/fd/N`, `O_RDONLY`; session 0 owns the inode, so it may).
- **The one place that refuses descriptors** (`x_conn_frame`'s `bad`, `session0.c`'s receive) is relaxed in exactly
  one case (C4): a user's server receiving, on its session link, a reply whose call number matches a section `OPEN`
  that this server has pending, with exactly one `SCM_RIGHTS` descriptor. Everything else with a descriptor (any frame
  to session 0, any other type, a second descriptor, a reply to a call that is not a pending section open) closes
  every received descriptor and is malformed, as today. The existing receive (`session0.c`'s, with
  `MSG_CMSG_CLOEXEC`, `MSG_TRUNC` and `MSG_CTRUNC` treated as malformed) is the only receive path; X5 adds no second
  one, only hands the one matched descriptor on.
- The holder checks what it got before using it, although session 0 is trusted (cheap, and it catches our own bugs):
  a regular file, size equal to the reply's, the seals present (`F_GET_SEALS`), the access mode matching the granted
  rights (`O_RDONLY` without `SECTION_MAP_WRITE`). A mismatch closes it and fails the open (`STATUS_INVALID_PARAMETER`,
  logged).
- Nothing else on the link changes: `QUERY`, `RELEASE` and the reference table are M0's. A section has no
  subscription (it is never waited on).

### The holder's object: a local mapping with a remote reference

The user's server turns the reply into an ordinary `struct mapping` (a new constructor beside `create_fd_mapping`): its
fd is an anonymous fd object over the received descriptor, its size and flags are the owner's, and it keeps the
reference id and the peer for `RELEASE` when its last handle closes. So `NtMapViewOfSection` (`get_mapping_info`,
the fd through `get_handle_fd`, `map_view`), `NtQuerySection`'s basic information, `NtUnmapViewOfSection` and
`NtAreMappedFilesTheSame` need no change: the views are the holder server's own, recorded where every view is. The
handle gets exactly the granted rights, with the object's descriptor allowing only those (X3's rule): a
`DuplicateHandle` asking for more is `STATUS_ACCESS_DENIED`. Named, in the session, it is not: the name lives at
session 0 only, and a second open goes to session 0 again (a new reference, the same memory). The holder object keeps
the full name (`\BaseNamedObjects\Name`) for queries only, so `NtQueryObject(ObjectNameInformation)` answers it as
Windows does (measured: a section handle's name is its full path). Two holder references of one section are two fd
objects on one inode: `NtAreMappedFilesTheSame` compares the inode, so it says "the same" (tested).

Rights become Unix limits where they can: a read-only descriptor cannot be mapped writable (`MAP_SHARED` with
`PROT_WRITE` on an `O_RDONLY` file fails), cannot be reopened writable (mode 0600, another account), cannot be grown
or shrunk (seals). The holder server enforces the rest as it does for any handle.

### Access decisions, at session 0

- An open: the section's descriptor against the caller's token from `link_bound_token()` (so a session's system role
  is its account, B132), for the rights asked; the reply grants what the descriptor allows of them.
- A creation from a session: the directory's descriptor and **`SeCreateGlobalPrivilege`**, held and enabled, in the
  caller's token (Windows' rule; measured: an unelevated administrator's filtered token does not hold it, at Medium or
  Low, and its `Global\` creations are refused with 5, anonymous and file-backed alike; it is enabled by default where
  it is held). An existing name is opened instead (create-or-open), as Windows does.
- **The creator's descriptor (C3)** goes through the server's existing descriptor validation for a new object, with
  the token from `link_bound_token()`, not a new check: the owner must be the caller or a group it may own by, and a
  label above the caller's integrity is refused unless the token may relabel. So a session cannot create a section
  owned by SYSTEM or labelled System.
- **Execute (C5):** `SECTION_MAP_EXECUTE` is never granted to a holder, and a creation from a session with a
  `PAGE_EXECUTE*` protection is refused (`STATUS_ACCESS_DENIED`). The guarantee is at the Windows level: session 0's
  processes never map memory created from a session as executable, and no holder gets an executable mapping right.
  It is not a Unix-level no-exec: a holder's own process could `mmap(PROT_EXEC)` its own descriptor, which gains it
  nothing it could not already do with its own memory.
- Types and kinds that are not served cross-server:
  - a **file-backed** section created in a session with a `Global\` name (C2): without `SeCreateGlobalPrivilege` in
    the caller's token, `STATUS_ACCESS_DENIED`, checked by the session's own server (local knowledge), as Windows
    refuses any global creation without it. With it: local to that session's server, as today, with a FIXME once per
    name (its descriptor would expose the whole file, M4; the file handle is the session's anyway). So no process
    without the privilege can squat a `Global\` name locally that a service, or an elevated program of the same
    session, would later trust;
  - opening, from a session, a file-backed or image section that session 0 holds in `\BaseNamedObjects`:
    `STATUS_NOT_SUPPORTED` with a FIXME at session 0;
  - an open **of a section** from a session that session 0 answers with `STATUS_OBJECT_NAME_NOT_FOUND` then looks in
    the session's own directory too, with the type check kept, so a local file-backed section of the line above
    (made by a holder of the privilege) is still found within its session. Other types do not fall back.
- **`SEC_RESERVE`** (reserve now, commit later): the committed ranges are the owner's state today
  (`mapping->committed`, `add_mapping_committed_range`), and splitting them across servers is not worth it. A
  cross-server `SEC_RESERVE` section is backed and treated as committed whole (a holder's view sees it committed; a
  `VirtualAlloc(MEM_COMMIT)` on it succeeds), and the creation cap counts its full size, so a reservation cannot
  evade it. A memfd is sparse, so "committed" costs nothing until a page is touched. **Deviation** (a KNOWN_BUGS row
  and `STOCK_CHANGES.md` with X5): on Windows commit state belongs to the section (measured: a page committed in one
  process is committed, with its data, in another; an uncommitted page stays reserved there), so an uncommitted page
  faults on Windows and reads zeros here. Agreed by the orchestrator and the reviewer. **On the owner's side too:**
  every anonymous `SEC_RESERVE` section in session 0's `\BaseNamedObjects` is committed whole from its creation, for
  every mapper (session 0's own processes keep no `mapping->committed` for it), since any of them may be opened across
  servers later; otherwise a holder could write a page that a session 0 process still treats as reserved.
- `NtExtendSection`: refused (`STATUS_SECTION_NOT_EXTENDED`); the backing is sealed against growing, and Windows
  extends only file-backed sections.

### Caps

Memory of a global section is charged to session 0's account, whoever created it, so creations from sessions get a
cap of their own beside M0's: per account of the creator, at most **1 GiB** of live global sections created from its
sessions (each counted at its full size, `SEC_RESERVE` included), and **256** of them. Over it:
`STATUS_INSUFFICIENT_RESOURCES`. Logged at half, as M0's caps. Sections created by session 0's own processes are not
counted (they are the machine's). The size is checked against the cap before the backing is made (before
`ftruncate`), and the charge is released when session 0 destroys the object, not when the creator's session ends.
Starting values agreed by the orchestrator and the reviewer; only creators holding `SeCreateGlobalPrivilege` can reach
the cap at all.

### ntdll and the server protocol

As X3's `OpenProcess`: `create_mapping` and `open_mapping` in a session's server, for a name in the remote directory,
answer `STATUS_PENDING` with a call object; `NtCreateSection` and `NtOpenSection` wait on it and take the handle with
the type-keyed `x_object_result` (C1; one new request; a server protocol bump, 1004 unless something else lands
first: the orchestrator assigns it at batch time). A 5 s deadline as X3's open
(`STATUS_IO_TIMEOUT`), the late answer released.

### Lifetime (M6)

- The holder's views keep their memory: an `mmap` of the memfd lives on after its descriptor and every handle are
  closed, as a view outlives its section handle on Windows.
- **Session 0 restart:** the name is gone and the reference dead (`QUERY`, a new `DuplicateHandle` of it: fail with
  `STATUS_CONNECTION_DISCONNECTED`), but views mapped before keep working on the old memory, and a handle already
  held can still map new views of it (the holder has the descriptor). A program that reopens the name after the
  restart gets a new section, as for every global object (M6). Session 0's own processes restarted with it.
- A holder server ends: session 0 drops its references (M0); the memory goes when the last holder or session 0
  unmaps and closes it.

### Tests (suite section `s0_xsection`, normal suite, needs `s0_base`; a probe `scripts/x5-section-probe.c`)

- A program in session 0 creates `Global\WexX5A` (64 KiB, a descriptor granting Authenticated Users read and write)
  and writes a pattern; the standard user's program opens it, sees the pattern, writes its own, and session 0 sees
  that: both ways, 64-bit and 32-bit.
- A section whose descriptor grants Users read only: the user maps it read-only and reads; mapping it writable,
  `VirtualProtect` to write and `DuplicateHandle` for `SECTION_MAP_WRITE` are refused (5).
- A denied descriptor: the open is refused (5).
- Creation from a session: the standard user's `CreateFileMapping(Global\...)` is refused (5, no
  `SeCreateGlobalPrivilege`), anonymous and file-backed alike (C2: no local squatter); the elevated administrator's
  creates one that a program in session 0 opens; the elevated administrator's file-backed one stays local and is
  found by a second process of that session only.
- The creator's descriptor (C3): a session's creation naming SYSTEM as owner, or with a System integrity label, is
  refused.
- `SEC_RESERVE` on both sides: a holder writes page 1 of a `SEC_RESERVE` section nobody committed, and a session 0
  process maps it and reads the data without a fault.
- Holder queries: `NtQueryObject(ObjectNameInformation)` gives `\BaseNamedObjects\WexX5A`; two opens of one section
  in one process give views for which `NtAreMappedFilesTheSame` says the same.
- `Local\WexX5B` stays per session (two sessions, two sections).
- Create-or-open of an existing name gives `ERROR_ALREADY_EXISTS` and the same memory; a type mismatch (an event's
  name, made in session 0) gives `ERROR_INVALID_HANDLE` as on Windows.
- Execute: a creation from a session with each `PAGE_EXECUTE*` protection is refused (5); a holder's map with
  execute is refused; a holder's `DuplicateHandle` asking for `SECTION_MAP_EXECUTE` is refused (5).
- **The descriptor relaxation, negatively** (the riskiest line of the design): a lab hook makes session 0 (and, the
  other way, a user's server) attach one descriptor to every other frame kind in turn: `HELLO`, an `OPEN` request, a
  reply to a process `OPEN`, `QUERY`, `RELEASE`, `SUBSCRIBE`, `CANCEL`, `TRY` and their replies, `NOTICE`, `PING`,
  `INFO`, `READ`, `TOKEN`, a section reply to a call that is not pending, a section reply with two descriptors, and
  any frame towards session 0. For each: the frame is refused or ignored as malformed (the lab view's `bad` count
  rises), and the receiver holds no new descriptor afterwards (its `/proc/<pid>/fd` count is unchanged).
- The backing, checked by root from outside: the user's process maps a file whose mode is 0600, owned by session 0's
  account, exactly the section's size, with the three seals (a small native helper reads them through
  `/proc/<pid>/map_files`).
- The cap: creations past 256 or 1 GiB give `STATUS_INSUFFICIENT_RESOURCES`.
- A session 0 restart: the user's mapped view still reads, a new `OpenFileMapping` of the name fails until session 0
  creates it again.

### Measured on Windows (2026-11-29, Windows 11 host, unelevated administrator; probe `x5probe`)

| Case | Result |
|---|---|
| `SeCreateGlobalPrivilege` in the filtered (unelevated) token, Medium and Low | absent |
| `CreateFileMapping(Global\...)`, anonymous, Medium and Low | refused, 5 |
| `CreateFileMapping(Global\...)` over a file, Medium | refused, 5 |
| `CreateFileMapping(Local\...)`, Medium and Low | created |
| `OpenFileMapping` and `CreateFileMapping` of an event's name | refused, 6 (`ERROR_INVALID_HANDLE`) |
| `SEC_RESERVE`: page 0 committed and written in process A, process B maps the section | page 0 committed in B with A's data; page 1 reserved |
| `NtQueryObject(ObjectNameInformation)` of a section handle | its full path (`\Sessions\1\BaseNamedObjects\Name` for `Local\`) |

Not measurable unelevated: whether the privilege held but disabled suffices (the elevated token holds it enabled by
default). X5 requires it enabled, as `SeSinglePrivilegeCheck` does. **Follow-up:** confirm held-but-disabled on the
lab VM (elevated, privilege disabled with `AdjustTokenPrivileges`).

**Signed off for code** by the reviewer (draft 2, 2026-11-29, with the owner's-side `SEC_RESERVE` clarification above);
the orchestrator signs off after, and assigns the protocol number at batch time.

### Open questions for the review

1. (a) or (b) above: **(a), decided by the orchestrator.**
2. `SEC_RESERVE` across servers: committed whole, counted at full size (agreed by the orchestrator).
3. The creation cap: 1 GiB and 256 sections per account of the creator (agreed by the orchestrator).
4. A file-backed `Global\` section created in a session: refused without `SeCreateGlobalPrivilege`, local with a
   FIXME with it (the reviewer's C2).

## X1 design: M1 and M2 for events, mutexes and semaphores (draft 2, 2026-11-30)

The orchestrator's assignment: `Global\` events, mutexes and semaphores across servers, on X5's routing and B183's
descriptor helper, with the waits across servers worked out, before any code. This merges the order of work's X1
(events), the ownership half of X2 (mutexes, semaphores) and, after the review, X2's mixed wait-any. Draft 2 folds in
the reviewer's answers to draft 1 (go in direction, conditions C1 and C2, open question 2 reversed; "Review of
draft 1" below).

### Before X1: Wine's own names (done)

The audit "Trust and constraints" asks for is already satisfied on batch 1165's Wine (eb9080f9): Wine's internal
locks (`WineAppContainerRegistrationLock`, `WineWaylandZones`, win32u's font and display mutexes) live in
`\Sessions\N\WineObjects` (`include/wine/internal_lock.h`), not in `\BaseNamedObjects`. The only `Global\` names Wine
makes are userenv's machine policy objects (`dlls/userenv/gpolicy.c`: two events, one mutex, all machine-wide on
Windows too), X1's in-tree users with the GPO lab. WineExplorer's own sources make no `Global\` name.

### Routing: X5's, three more types

- The same kind `WEX_X_KIND_GLOBAL` and `struct wex_x_global_open`, with types `WEX_X_TYPE_EVENT` (2),
  `WEX_X_TYPE_MUTEX` (3), `WEX_X_TYPE_SEMAPHORE` (4). The type's creation parameters follow the name and descriptor:
  an event's manual reset and initial state, a mutex's initial ownership (the creating thread's id, below), a
  semaphore's initial and maximum count. `global_bno_name` (with its R1 fix) decides what is global; `create_event`,
  `create_mutex`, `create_semaphore` and their opens in a session's server send the call, as `create_mapping` does,
  and answer `STATUS_PENDING` with the call in the handle; ntdll takes the handle with `x_object_result` (C1, already
  keyed by type).
- At session 0, as for sections: `x_open_global_*` or creation with the caller's link-bound token; the creator's
  descriptor through `sd_check_new_object` (C3); no `SeCreateGlobalPrivilege` for these types (M1: Windows requires
  it for sections and symbolic links only; confirmed on the host, below); a name of another type gives
  `STATUS_OBJECT_TYPE_MISMATCH`, an existing name `STATUS_OBJECT_NAME_EXISTS`; a cap per creating uid (count only, 4096,
  logged at half, as X5's).
- The holder's object: one new type, `x_rsync` (a remote event, mutex or semaphore), holding the reference (M0), its
  type and the granted rights, with **B183's `make_proxy_sd`** (the grant for Everyone and OWNER RIGHTS) and
  `proxy_set_sd` (set_sd refused). Its name answers `\BaseNamedObjects\NAME`, as X5's sections do. It is not an
  in-process sync: `get_inproc_sync` answers none for it, so with or without `ntsync` a wait on it goes to the
  server's select (M2).
- **The object at session 0 is a server object (C1).** One coordinator needs every waiter on the object, session 0's
  own included, in the server's wait queue, and every signal to run the server's `wake_up`. An `ntsync` object at
  session 0 would break both: session 0's processes would signal it through `/dev/ntsync` and wait on it in the
  kernel, so a remote waiter in the server's queue would never be woken, and session 0's own waiters would compete
  outside the coordinator. That is already excluded since X0 (condition 3, appendix "Session 0 without `ntsync`"):
  `get_inproc_device_fd()` answers -1 in session 0's server at every call (`server/inproc_sync.c`), so every event,
  mutex and semaphore made there, by session 0's own processes as well as through X calls, is a server object and
  every wait on it, local or remote, goes through the server's select. X1 adds a guard so that a later change cannot
  silently undo this: binding a remote waiter or a remote owner to an object whose `get_inproc_sync` is not none fails
  the call with `STATUS_NOT_SUPPORTED` and logs once (`x1: in-process sync at session 0`). The cost, stated: session
  0's own waits on all its sync objects, `Global\` or not, take the server path; that is X0's cost, X1 adds none.

### Operations: one frame

`WEX_X_SYNC` (13): `{ op, arg, tid }` on a reference. Ops: `SET`, `RESET`, `PULSE` (events), `RELEASE_MUTEX`,
`RELEASE_SEMAPHORE` (`arg`: the count), `QUERY` (`NtQueryEvent`/`Mutant`/`Semaphore`), `ABANDON` (below). The holder
checks the handle's rights first (as any handle), the owner again in its reference table (masks are information,
M0). The reply carries the previous state or count, so `SetEvent`'s and `ReleaseSemaphore`'s out values are
Windows'. A mutex's owner is a **remote owner identity** `(peer, tid)`; the `tid` is checked against the leases of
the link's server (`id_of_peer`, R6), so a server can name only its own threads. The recursion count lives at the
owner with the identity: the same `(peer, tid)` acquiring again increments it, each `RELEASE_MUTEX` decrements it, and
a release by another identity gives `STATUS_MUTANT_NOT_OWNED`, as locally. `QUERY` and the mutating operations on a
dead reference (session 0 restarted) fail with `STATUS_INVALID_HANDLE`, as X5's dead references do (Restarts, below).

### Waits at session 0: one coordinator

M2's rule stands: all of a wait's objects are evaluated in one place before any is consumed. In X1:

- **A wait whose objects are all global** (one, or several with any or all) goes whole to session 0 in one
  `WEX_X_WAIT` (14) call: `{ flags (any/all), count, refs[], tid }`. Session 0 performs it with Wine's own wait code,
  so atomic wait-all, one winner per wait-any, auto-reset consumed once, `PulseEvent` releasing the waits present at
  that moment, abandonment and the lowest ready index are Windows' by construction.
- **Wine's wait code is per thread**: `wake_up` calls `wake_thread` on each entry's thread, and a mutex's owner is a
  `struct thread *` (`server/mutex.c`). The proposal, the smallest change that keeps one coordinator:
  - a `struct thread_wait` may have no thread and a **remote waiter** instead (a small object of the X layer: the
    peer, the call, the tid); `wake_up` and `wake_thread_queue_entry` hand such an entry to the X layer, which runs
    the same check-and-satisfy (`check_wait`'s logic, factored out so both use one copy) and answers the call;
  - a mutex owner becomes either a local thread or a remote owner identity (`struct mutex` gets the identity beside
    `owner`; `mutex_signaled` compares the waiter's identity, `do_grab` records it); abandonment of a remote owner is
    the X layer's (below);
  - keyed events and ALPC (the other `get_wait_queue_thread` users) are not routed, so a remote waiter never reaches
    them.
  Accepted by the review on two conditions, which bind the code: `check_wait`'s logic is factored into one function
  that the local and the remote path both call (no second copy of the wait semantics), and the local path pays one
  branch (`entry->thread` or the remote waiter), no more. The thread.c and mutex.c diff goes to the reviewer on its own
  before the rest, and `docs/STOCK_CHANGES.md` lists it with why upstream Wine does not need it (one server per
  prefix, so every waiter and every mutex owner is a thread of that server).
  The alternative, a waiter loop at the holder with `TRY` and a new all-at-once `TRY_ALL` (X0's tries, no change to
  thread.c), was weighed and set aside: it cannot release a `PulseEvent` to the waits present at that moment, and it
  lets waits made at session 0 overtake every remote one under contention, which M2 accepted only for mixed waits.
- **The holder's side**: the waiting thread's select in its own server sees a wait on remote objects only, sends the
  call, and sleeps on the call's completion (an internal sync), so its own timeout and its APCs still work.
- **Timeouts and APCs: cancel, then the owner decides.** When the holder's timeout or an APC comes first, it sends
  `WEX_X_CANCEL` for the call and keeps the thread waiting until the owner answers: either "cancelled" (the wait
  returns `STATUS_TIMEOUT` or `STATUS_USER_APC`) or the grant that raced the cancel (the wait returns the grant, as
  if it had come a moment earlier). So no grant is ever lost or doubled, and a timed-out wait costs one round trip
  more. Unlike X0's `TRY`, a wait is cancellable, because the owner can withdraw a waiter it has not satisfied.
- **Long calls and the low-water mark** (the second review's 1a, required before X1): waits are left out of the
  mark, and the holder acknowledges the cached replies it received, batched after the next request's body or in an
  `WEX_X_ACK` (15) frame when it has none. The 1024 per peer cache bound stays as the backstop.
- **Pending waits have their own caps (C2).** A `WEX_X_WAIT` may stay pending for ever, so it must not hold a slot of
  the ordinary in-flight budget (256 per link): N `INFINITE` waits would otherwise block every other X call on the
  link (X3's process opens, X5's section opens, `WEX_X_SYNC`). Waits are counted apart, at both ends:
  - pending waits: 1024 per peer (one per waiting thread, so per server) and 4096 per account of the holder (over
    all its servers), logged once at half and again under a quarter, as M0's caps;
  - their objects: a wait's references (up to 64 for a wait-all) count toward a per-account cap of 16384 object
    entries over all pending waits, the bound on what waits cost session 0's memory;
  - over either cap the wait fails at once with `STATUS_INSUFFICIENT_RESOURCES` (`WAIT_FAILED`,
    `ERROR_NO_SYSTEM_RESOURCES`), refused by the holder before sending and by the owner if it gets one anyway;
  - `WEX_X_CANCEL` and `WEX_X_ACK` are counted in neither budget and are sent even when the link is at its in-flight
    cap, so a timeout or an APC can always withdraw a wait;
  - the appendix's caps table gets the rows ("Pending waits", "Objects in pending waits") and "Subscriptions and
    waits" becomes "Subscriptions".
- **Abandonment**: a holder whose thread ends sends `ABANDON` with that thread's id for every remote mutex it owns
  (the holder knows from the wait and create replies); the owner abandons them by Windows' rules (the next waiter gets
  `WAIT_ABANDONED`). When the holder's server itself dies or its epoch ends otherwise (M6), the owner abandons every
  mutex owned by an identity of that peer and drops its waits; no `ABANDON` frame is needed for that case.

### The holder's side of a wait (addendum to draft 2, 2026-11-30, for review before the code)

Writing step 3 showed that ntdll cannot drive cancel-then-decide on its own. After a user or kernel APC, ntdll's
`server_select` calls `select` again with the same handles, so a hook keyed to one `select` call would start a second
remote wait. A timeout reaches ntdll as a bare wake-up (`{cookie, signaled}`), with no reply in which to say that a
remote wait is still pending. The holder's own server can do it, with three small hooks in `server/thread.c` beside
the stock part already passed:

- **Routing** (`wait_on_handles`, one branch, only when `session0_client`): when the objects are stand-ins
  (`x_rsync`), they are replaced by one **wait call** object (`x_wcall`) that sends `WEX_X_WAIT`. The thread's wait is
  then a wait on that one object, with the thread's own flags and timeout. The wait call is kept on the thread
  (`current->x_wcall`) while pending, and a `select` again with the same handles reuses it instead of sending another
  `WEX_X_WAIT`: the kernel-APC loop and the loop after a user APC. A `select` that finds a user APC already queued
  (alertable) starts no remote wait: `check_wait` returns the APC first anyway.
- **Hold, then decide** (`check_wait`, before it returns `STATUS_USER_APC` or `STATUS_TIMEOUT`; `thread_timeout`,
  before `end_wait`): when the wait is a pending wait call, `x_wait_decided()` sends `WEX_X_CANCEL` once and answers
  "not yet", and the thread keeps waiting. The owner answers either `STATUS_CANCELLED` or the grant that raced the
  cancel. The wait call becomes signaled, and its `satisfied` callback sets the wait's status (`set_wait_status`):
  the grant (index or abandoned), or for "cancelled" the status that was held back (`STATUS_TIMEOUT`,
  `STATUS_USER_APC`). A user APC is not dequeued while it is held, so after a grant it stays queued for the next
  alertable wait, as on Windows. Cost on the local path: one test of a flag in `struct thread_wait` at those two
  places.
- **Thread end (G1, the review's condition)**: `end_wait( STATUS_THREAD_IS_TERMINATING )` removes the wait call
  from the wait, and its `remove_queue` sends a cancel flagged `WEX_X_CANCEL_THREAD_GONE` without waiting. Session 0
  gives a grant already decided back itself, whether its reply is still queued or already sent (cached until
  acknowledged): a mutex is released once as that thread's identity, a semaphore released, an auto-reset event set.
  The reply then says `STATUS_CANCELLED`. A thread that ends inside a wait consumes nothing, as with TerminateThread on
  Windows; no extra round trip is needed.
- **Reuse matching**: a pending wait call is reused only by a `select` with the same whole wait (the handle list in
  order, the count, wait-all or not), so a different wait on the same handles never inherits another's call. A
  re-select's own timeout applies to the reused call.
- **Kernel APCs**: `STATUS_KERNEL_APC` ends the thread's wait but not its pending wait call. A grant arriving while
  the kernel APC runs is delivered on the re-select.
- Rows: a thread terminated while its remote semaphore wait races a grant leaves the semaphore's count as it was (a
  lab hook forces the race); a kernel APC during a pending remote wait sends no second `WEX_X_WAIT` (counted in the
  lab view); a user APC racing a grant returns the grant, with the APC still queued.

Session 0's side: `WEX_X_WAIT` starts `remote_wait_start()`. Its `done()` only records the status and queues the
reply on a zero-delay timeout (R2). `WEX_X_CANCEL` with the wait's call number in `ref` withdraws the wait, or, if
the reply is already queued or sent, answers nothing new: the holder gets the grant. A wait's reply is cached like a
`TRY` until the holder's low-water mark passes it. A cached grant whose peer's epoch ends is given back (mutex:
abandoned with the peer's identities; semaphore: released; auto-reset event: set). Waits are left out of the mark,
which advances with `WEX_X_ACK`, and the caps are C2's.

### Mixed waits

- **Wait-any mixing local and global objects is in X1** (review: yes): by the mechanism below (step 5, in the
  holder's server), which replaced M2's hint loop for sessions with server syncs; the hint loop stays the design for
  sessions with `/dev/ntsync` (B210).
  Before X1 a `Global\` event was local, so a program waiting on `{local event, Global\ event}` works today (wrongly
  scoped, but it works); X1 must not turn that into `STATUS_NOT_SUPPORTED`. Subscriptions keep their own cap (4096
  per account) and are not pending waits.
- **The mechanism (step 5, for review before the code, 2026-11-30)**: the holder's server, not ntdll, as for pure
  remote waits, and without a new hook. `x_wait_route` rewrites the wait in place:
  - the remote objects become one wait call (a `WEX_X_WAIT` wait-any over them), placed at the first remote object's
    position;
  - the other remote positions get a never-signaled placeholder, so every local object keeps its index;
  - the wait call's grant maps back to the remote object's own index (abandoned too).

  So it is one ordinary wait in the holder's server. A local object that wins ends it: the wait call's `remove_queue`
  sends a cancel flagged give-back (the same flag as G1's `THREAD_GONE`), and session 0 gives a grant decided
  meanwhile back. A remote grant that wins ends it with the remote object's index. One winner per wait either way, and
  nothing lost or taken twice.

  Index order: a local object ready when the wait starts wins at once (the wait call is never decided synchronously).
  A local object that becomes ready while a remote grant is in flight can lose to it even with a lower index; on
  Windows that is the same as the remote object becoming ready first, a race, not an observable order.

  Timeouts and APCs end a mixed wait at once, with no hold: the give-back cancel covers a grant that raced them. A
  kernel APC also ends the wait call, so the re-select sends a new `WEX_X_WAIT`; the "no second WAIT" property is
  for pure remote waits only. This replaces M2's ntdll hint loop while the sessions use server syncs, which is every
  configuration shipped and tested today (B210), and needs no subscriptions or `TRY` for these types. Its limit: with
  `/dev/ntsync` in a session, local events, mutexes and semaphores are in-process objects. The server cannot wait on
  those (`inproc_sync_ops` has no `add_queue`), so `mixed_wait` refuses a mixed wait there up front with `STATUS_NOT_SUPPORTED` (a FIXME naming B210). For
  that kernel, M2's hint loop (ntdll waits in the kernel on the locals plus in-process hints) stays the design, to
  build when such a kernel comes (B210).
- **Wait-all mixing local and global objects**: refused with `STATUS_NOT_SUPPORTED`, as M2 says, with KNOWN_BUGS
  row B204 that names the regression: such a wait worked, scoped per session,
  before X1.

### Protocol

- Session link version 12 (11 is B164's), reserved for X1 by the orchestrator, for the types, `WEX_X_SYNC`,
  `WEX_X_WAIT`, `WEX_X_ACK` and the remote owner identity; the server protocol number the orchestrator assigns when
  the code goes into a batch (1006 expected, after B200/B201's 1005), for the holder's new handle type and the wait's
  completion. Both are provisional until then.

### Restarts (M6)

Session 0 going away (review: the opposite of draft 1's recommendation). The holder's references die. A dead
`x_rsync` is an **orphan object that nobody signals**:

- a pending remote wait on it keeps blocking until its own timeout or an APC of an alertable wait, as a wait on an
  object that is never signaled would on Windows; closing the handle does not end it, as on Windows;
- later waits on the dead handle behave the same way (a finite wait times out, `INFINITE` blocks);
- only `QUERY` and the operations that change state (`SetEvent`, `ResetEvent`, `PulseEvent`, `ReleaseMutex`,
  `ReleaseSemaphore`) fail, with `STATUS_INVALID_HANDLE`, as X5's dead references do;
- a mixed wait-any's subscription on a dead reference stays unsignaled; its local objects still wake it.

The reason: a program waiting `INFINITE` in a loop on a service's global event would get `WAIT_FAILED` at once on
every iteration and spin a CPU after every session 0 restart. "Nobody will ever signal it" is a state a Windows
program can meet; "the wait fails at once" practically never is. A new open of the name after the restart reaches
the new session 0's object. A mutex the session owned there is gone with session 0's object, so nothing is left to
abandon.

### Windows measurements (host, black-box, 2026-11-30)

A probe of our own, run as the unelevated interactive user in session 1 of the Windows 11 host; its token has no
`SeCreateGlobalPrivilege` at all, and a restricted token with it deleted, impersonated, gave the same results:

| Case | Windows |
|---|---|
| `CreateEvent`, `CreateMutex`, `CreateSemaphore` with a `Global\` name, no `SeCreateGlobalPrivilege` | All succeed (M1 confirmed: the privilege is not needed for these types) |
| `CreateFileMapping` with a `Global\` name, same token (control) | Fails, `ERROR_ACCESS_DENIED` (5) |
| `CreateEvent` on an existing event's name | A handle, `ERROR_ALREADY_EXISTS` (183) |
| `CreateMutex`, `CreateSemaphore`, `OpenMutex`, `CreateFileMapping` on an event's name | No handle, `ERROR_INVALID_HANDLE` (6), i.e. `STATUS_OBJECT_TYPE_MISMATCH` |
| A child process takes a `Global\` mutex and exits | The parent's wait returns `WAIT_ABANDONED` (0x80); the parent then owns it (a second wait succeeds at once) |
| Recursion | Two acquisitions, two releases succeed; a third release fails, `ERROR_NOT_OWNER` (288) |
| `PulseEvent`, manual reset, one waiter in each of two processes | Both released; the event is unsignaled after |
| `PulseEvent`, auto reset, same | Exactly one released, the other times out; unsignaled after |
| `SetEvent` on a handle with `SYNCHRONIZE` only | Fails, `ERROR_ACCESS_DENIED` (5) |
| `ReleaseSemaphore` over the maximum | Fails, `ERROR_TOO_MANY_POSTS` (298); the previous-count out value is not written |
| `CloseHandle` on the handle a thread is waiting on | The close succeeds; the wait goes on to its timeout (`WAIT_TIMEOUT` after 2 s), as Restarts assumes for an orphan |

### Tests (suite section `s0_xsync`, normal suite, after `s0_base`; a probe `scripts/x1-sync-probe.c`)

Both ways (a program in session 0 and the standard user's) at 64 and 32 bits: a manual and an auto-reset event set
on one side, waited on the other; `PulseEvent` releasing a waiter on each side; a mutex owned in a session, waited on
in session 0, released, and abandoned when the owner's thread ends; a semaphore's count across sides; wait-all over
two global objects; a timed-out remote wait and a cancel that races a grant (a lab hook delays the cancel); an
APC interrupting an alertable remote wait; access refused by the descriptor and by a read-only grant (`SetEvent` with
`SYNCHRONIZE` only gives 5); `ERROR_ALREADY_EXISTS`, the type mismatch, the cap; `Local\` stays per session; userenv's
machine policy event set by session 0 and seen by a session (the GPO lab's case); a mixed wait-any of a local and a
global event in both orders, and a mixed wait-all refused. Rows from the review:

- `x1_session0_ntsync_signal_wakes_session_waiter` (C1): on a machine with `/dev/ntsync`, where the users' sessions
  use it (session 0 never does), a session 0 program's `SetEvent` on a `Global\` event wakes the session's waiter, and a session 0 program waiting on
  it is woken by the session's `SetEvent`;
- `x1_max_infinite_waits_leave_the_link_usable` (C2): a session with the per-peer maximum of `INFINITE` global waits
  still sets an event and opens a `Global\` section; the next wait fails with `ERROR_NO_SYSTEM_RESOURCES`; a timeout
  of one of the pending waits still returns `WAIT_TIMEOUT` (the cancel passes the cap);
- `x1_restart_under_infinite_wait_uses_no_cpu` (Q2): session 0 restarts under an `INFINITE` wait; the waiting thread
  stays blocked and its CPU time grows by less than 50 ms over 10 s; a finite wait on the dead handle returns
  `WAIT_TIMEOUT`; `SetEvent` on it fails with `ERROR_INVALID_HANDLE`; a new open of the name works;
- `x1_mutex_recursion_from_a_session`: a session thread acquires a session 0 mutex twice, releases twice, and a third
  release gives `ERROR_NOT_OWNER`; a session 0 waiter gets the mutex only after the second release;
- `x1_holder_server_death_abandons`: the session's server is killed while one of its threads owns a `Global\` mutex;
  the session 0 waiter gets `WAIT_ABANDONED`.

### Review of draft 1 (Session 0 reviewer, 2026-11-30)

Go in direction, with C1 and C2 required before code; all written in above.

| Point | Draft 2 |
|---|---|
| Q3: the owner-side coordinator with remote waiters in thread.c and mutex.c is right; a holder-side `TRY_ALL` loop would be a second, weaker copy of the wait semantics | Kept, with the review's two conditions (one check function, one branch on the local path); the stock diff reviewed on its own |
| Q1: mixed wait-any in X1 | In X1; mixed wait-all refused with a KNOWN_BUGS row |
| Q2: a pending wait should keep blocking when session 0 goes away; only mutating operations fail | Restarts rewritten (orphan object); `QUERY` fails too, since it has no state to report |
| C1: what backs the object at session 0; `ntsync` there would bypass the coordinator | Already excluded by X0 condition 3; X1 adds a guard and the row |
| C2: pending waits must not use the ordinary in-flight budget; count a wait's references toward memory | Own caps per peer and per account, object-entry cap, cancel and ack outside the budgets; the row |
| Abandon when the holder server dies | Stated (epoch end) |
| Recursive acquisition by one remote identity | Count at the owner; the row |
| `SeCreateGlobalPrivilege` depends on the host measurement | The design follows Windows |
| Link version and protocol number provisional | Stated |

### Review of the stock diff, the addendum and the hooks (Session 0 reviewer, 2026-11-30)

| Point | Code |
|---|---|
| Stock diff: R1, a remote wait takes events, mutexes and semaphores only | `remote_wait_start` checks each object's type first |
| Stock diff: R2, `done()` runs inside `wake_up` | It only records the status; session 0 queues the reply on a zero-delay timer; `remote_wait_cancel` asserts outside `done()` |
| Addendum: G1, a late grant must not be lost when the thread ends | The thread-end cancel says `THREAD_GONE`; session 0 gives a decided grant back itself |
| Reuse matching, kernel APCs | The whole wait is compared; a kernel APC leaves the wait call pending |
| Session 0's side: a WAIT reply is acknowledged on its own (`WEX_X_ACK`, `ref` = its call), and the low-water mark skips waits | Needed: otherwise a later mark could free a decided grant that a link drop lost |
| Hooks: `x_wait_route` runs on every wait in a session's server | Its fast path (a look at each object's ops, no lock, allocation or lookup) comes first |
| Hooks: two cancels from a thread's end | `x_thread_end` sends the only one; a second cancel of a call is a no-op at session 0 |

## X6 design: Global\ waitable timers (draft 2, 2026-11-30)

The orchestrator's assignment: the next object family after X1. X1 took in the order of work's X2 (mutexes,
semaphores, mixed wait-any), and X3 to X5 shipped. That leaves the "Deferred" list: file-backed global sections,
waitable timers, jobs. **Timers come first**: they are a sync type, so X1's whole machinery (routing, stand-ins,
`WEX_X_SYNC`, remote waits, cancel-then-decide, give-back) carries them. The one new thing is the completion routine.
Jobs and file-backed sections stay deferred, with the reasons below.

**No known consumer (the review's Q1).** By the bar that keeps jobs and file-backed sections deferred, X6 needs a
target that shares a `Global\` waitable timer across sessions: a service and a user's program, an installer or an
updater. None is known. The targets traced so far (Edge's updater, Office's Click-to-Run, the Store's Calculator,
Notepad) showed `Global\` events, mutexes and sections, which X1 and X5 serve. So whether X6 waits behind product
work is the orchestrator's decision. The design stays ready; a trace that shows such a timer brings it forward.

### What a timer adds over an event

- **Set and cancel with a due time and a period** (`NtSetTimer`: absolute or relative due time, period in ms, an
  optional APC routine and context, the resume flag; `NtCancelTimer`; `NtQueryTimer`: remaining time, signaled).
  The state lives at session 0 (`server/timer.c`'s `when`, `period`, `signaled`, its own timeout user). The holder
  sends `WEX_X_SYNC` with two new ops:
  - `SET_TIMER`, with the due time in Wine's own form (T2): an absolute due time is system time (positive, and moved
    when the system time is set), a relative one is a negative monotonic abstime (`-(monotonic_time + delay)`, not
    moved by a change of the system time). Both servers share the host's `CLOCK_MONOTONIC`, so the value means the
    same at session 0. Also the period and a flag "with APC";
  - `CANCEL_TIMER`.
  `QUERY` answers the remaining time and the state. The reply carries the previous signaled state, as the stock
  request does.
- **The completion routine runs in the thread that set the timer**, in that thread's own server. Session 0 cannot
  queue an APC to a thread of another server. So:
  - the owner records, with the timer, the setter's identity `(peer, tid)` and nothing of the routine;
  - the routine's address and context stay at the holder, in the stand-in, beside the setter's tid;
  - when the timer fires at session 0 and the setter is remote, the owner sends `WEX_X_TIMER_FIRED` (16) with the
    reference and the expiration time (never a code address: the owner neither stores nor relays another process's
    routine or context, the review's Q2);
  - the holder queues the APC to that thread, if it still exists and the stand-in still names it (the stock
    `timer_callback`'s `APC_USER`, with the same three arguments).

  A new `SET_TIMER` or a `CANCEL_TIMER` from anyone replaces or drops the setter at the owner. The owner then sends
  `WEX_X_TIMER_FIRED` with "dropped" to the old setter's peer, whose holder cancels its queued, not yet run APC
  (`thread_cancel_apc`), as the stock `cancel_timer` does for a local setter.
- **Periodic timers** re-arm at session 0, as `timer_callback` does. Waiters at session 0 see every expiration (that
  path is local).
- **Bounded at the owner (T1).** A session could make thousands of timers under X1's count cap and set each periodic
  at 1 ms. So the owner keeps at most one `WEX_X_TIMER_FIRED` in flight per (timer, setter):
  - after it sends one, later expirations only set a "fired again" flag;
  - the holder answers with `WEX_X_ACK` (its `ref` the timer reference, a flag `queued` or `dropped`) when its APC
    has been delivered or cancelled;
  - the owner then sends the next `FIRED` if the flag is set, with the latest expiration time.

  A periodic timer with a remote setter thus costs one message per APC actually delivered, not one per period. The
  holder keeps at most one pending APC per stand-in, which is what a local timer does if the host measurement shows
  coalescing (one KAPC per timer: an expiration while it is queued queues no other). If the measurement shows one APC
  per expiration, the holder follows it: the "fired again" count travels in the next `FIRED`, and the holder queues
  that many.
- **Waits** are X1's: the stand-in becomes a remote waiter on the timer at session 0. R1's type check in
  `remote_wait_start` gains `timer_type`. The timer's sync is an internal event sync, whose callbacks do not use the
  waiter thread, so a remote waiter is safe there. One more line in the stock part, for the reviewer.
- **Give-back**: a decided grant of a synchronization (auto-reset) timer that was never delivered sets it signaled
  again, as for an auto-reset event (`x_sync_give_back` gains the timer).

### Routing, rights, names

As X1: `create_timer` and `open_timer` in a session route a `Global\` name with `x_sync_create_routed` and
`x_sync_open_routed`. Type `WEX_X_TYPE_TIMER` (5); its creation flag is manual or synchronization. Rights
`TIMER_MODIFY_STATE`, `TIMER_QUERY_STATE` and `SYNCHRONIZE` are checked at the holder and again at the owner. No
`SeCreateGlobalPrivilege`, if the host measurement says so. Names, `ERROR_ALREADY_EXISTS` and type mismatches pass
through as for events.

### Restarts, thread end

- Session 0 restarting: the stand-in is an orphan, as X1's (waits block, operations give `STATUS_INVALID_HANDLE`). A
  pending APC already queued at the holder still runs, as Windows would have run it.
- The setter thread ending: the holder drops the stand-in's setter, and the next `WEX_X_TIMER_FIRED` for it queues
  nothing. The timer keeps signaling, as on Windows, where a timer whose setting thread exited still signals but
  queues no APC.
- The holder's peer ending: the owner drops it as setter.

### Windows measurements before the code (host, black-box)

- `Global\` timer creation without `SeCreateGlobalPrivilege`;
- the completion routine when another process opened the same timer and set it last (only the last setter's runs);
- `CancelWaitableTimer` from another process: the first setter's queued APC does not run;
- the setting thread exiting before the expiration: the timer still signals, no APC;
- a periodic timer's APCs while the setting thread is not alertable (how many queue up: one, or one per period; the
  review's Q3: the holder follows this measurement);
- `NtQueryTimer`'s remaining time after the expiration.

### Tests (suite section `s0_xtimer`; probe modes in `scripts/x1-sync-probe.c`)

Both ways, at 64 and 32 bits:
- a manual and a synchronization timer set on one side, waited on the other;
- a relative and an absolute due time;
- a periodic timer's expirations counted by a waiter on the other side;
- the completion routine runs in the setting thread of a session (session 0 holds the timer), with its argument and
  the expiration time;
- the last setter wins; a cancel from the other side drops the first setter's pending APC;
- the setter thread ending before the expiration;
- query, access refusals, names, `ERROR_ALREADY_EXISTS`;
- session 0 restarting under a set timer;
- T1: a 1 ms periodic timer set from a session for 5 s leaves session 0's CPU time and the link's message count
  bounded (the lab counts `WEX_X_TIMER_FIRED` sent, about one per delivered APC);
- T2: a relative timer set from a session fires on time across a change of the system time. This row runs **only in a
  QEMU guest with its own kernel** (vmtest). Never in a WSL distribution: they all share one kernel, so setting the time
  in one sets it for every other (wexbuild, wexgpo, wexgpo2, the U1 guest, other sessions' runs), and a clock change
  cannot be scoped or undone. In WSL the row checks only the wire form (a negative, monotonic due time) through the lab
  view and skips the time change, printing why: the due time travels as a monotonic abstime, which `settimeofday`
  does not move.

### Protocol

Session link version 13, provisional; the server protocol number is assigned at batch time. `WEX_X_TYPE_TIMER`,
the `SET_TIMER` and `CANCEL_TIMER` ops, `WEX_X_TIMER_FIRED` (16) and its `WEX_X_ACK` answer.

### Why jobs and file-backed sections stay deferred

- **Jobs**: a `Global\` job joins processes of several servers. Its limits, its accounting and kill-on-close act on
  processes that only their own server can touch, so session 0 would have to drive other servers' processes, a new
  trust edge beyond M3. No known program in the targets needs a cross-session job; the FIXME stays.
- **File-backed global sections**: the backing file is opened by a session's process, with that session's rights.
  Mapping it at session 0 means handing a file descriptor of a session's file to session 0 (or the reverse), plus
  coherent views of one file across two servers' mappings. X5's sealed memfd does not apply. No known target needs
  it; the FIXME (a file-backed `Global\` creation stays local and needs `SeCreateGlobalPrivilege`) stays.

### Review of draft 1 (Session 0 reviewer, 2026-11-30)

Go in direction; T1 and T2 are written in above.

| Point | Draft 2 |
|---|---|
| Q1: name a consumer, as for jobs and file-backed sections | None known; the orchestrator decides whether X6 waits behind product work |
| Q2: the routine and context stay at the holder; no code address through session 0, even opaque | As drafted, now stated |
| Q3: follow the measurement (expected: one KAPC per timer, coalescing) | The holder follows it; the count travels in `FIRED` if Windows queues one per expiration |
| T1: bound `WEX_X_TIMER_FIRED` at the owner | One in flight per (timer, setter), "fired again" flag, the holder's `WEX_X_ACK`; the row |
| T2: a relative due time stays monotonic | Sent as Wine's negative monotonic abstime; the clock-change row only in a QEMU guest, the wire form checked in WSL |

Draft 2 was signed off as a design by the reviewer (2026-11-30), with the T2 row moved out of WSL (shared kernel clock).
**Status: parked** (the orchestrator, 2026-11-30: product first). No known consumer; the design is ready to build the moment a trace shows a `Global\` waitable timer shared across sessions.

## Deferred, with the reason

- **Sharing `ntsync` objects between servers.** Objects in one wait must belong to the same `/dev/ntsync` instance,
  and each server opens its own (`server/inproc_sync.c`), so an imported object cannot join a wait. A shared device
  instance for all servers would fix that, but every holder of an `ntsync` mutex descriptor can pass any owner id to
  the kernel, which does not check it: a program could release or abandon another session's mutex. Revisit only if
  coordinator waits (M2) prove too slow, and then for events and semaphores only.
- **The id-owner directory (M5)**, until a listing needs it.
- **File-backed global sections**, waitable timers and jobs in the global namespace, mixed wait-all.

## Questions answered in review (draft 2)

1. Lowest index among ready objects matters (`{stop, work}` patterns): kept by M2's hint loop (X1's step 5: kept when the wait starts; a local object becoming ready during a remote grant's flight may lose to it, a race).
2. A remote process whose owner server died reports signaled, once the epoch is confirmed ended (M6).
3. B76's query classes cannot be derived statically: a FIXME per unsupported class and one lab run (M3).
4. Quotas: in-flight caps with the starting values in M0.
5. Windows rules: refused types stay local (M1); `Session\N\` names documented as not covered; `ERROR_ALREADY_EXISTS`
   and type mismatches pass through; `DuplicateHandle` above the reference's rights refused; AppContainer tested.

## Open questions

1. X1's Edge check: does Edge's updater wait on a `Global\` object when the update service is new? From the other
   session's updater log, before X1 is built.
2. X6 (`Global\` waitable timers) is parked until a trace shows a cross-session waitable timer; its design is signed
   off ("X6 design").

## Appendix: X0 wire protocol and how its tests reach it

Written by the X0 session (2026-11-24) before the code, for the reviewer. Names are those of
`include/wine/wex_session0.h` and `server/session0.c`.

### Frames on the session link

The session link (a SEQPACKET connection, T6.2) carries two kinds of message from version 8 on (`WEX_SESSION0_VERSION`
8; a server of another version is refused at `SESSION_ID`, as today):

- session 0's orders and their answers (`struct wex_session0_order`, `_order_reply`, 16 bytes, magic `WXS0`),
  unchanged;
- **X frames**, in both directions: a 32-byte header (`struct wex_x_header`: magic `WX0X`, `size` of the whole frame
  with the header, `type`, `call`, `status`, `desc_size`, a 64-bit `ref`), then a body by type, then for `OPEN` the
  caller's token description and the name. `size` is at most `WEX_SESSION0_MAX_MSG` (65536) and equals the number of
  bytes received; a frame that is cut (`MSG_TRUNC`), carries a descriptor, or whose sizes do not add up is answered
  `STATUS_INVALID_PARAMETER` when its header could be read (the link stays: the peer is a trusted server; it is
  logged), and ignored otherwise.

A request carries a `call` number chosen by its sender; the reply has the same `call` and `type | WEX_X_REPLY`.
Replies come in any order (asynchronous dispatch): the sender keeps a table of calls in flight, each with a
completion. Nothing on the link uses the synchronous `link_request` (2 s), which stays for session 0's short requests
on their own connections. All sends are non-blocking; what the socket does not take is queued per link and sent on
`POLLOUT`.

| Type | Direction | Body | Reply |
|---|---|---|---|
| `HELLO` | each side once, session 0 first | epoch, connection number, session | none |
| `OPEN` | holder to owner | kind, desired access, name size; description; name | `ref`, granted access |
| `QUERY` | holder to owner | (`ref`) | granted access, ready |
| `RELEASE` | holder to owner | (`ref`) | always `STATUS_SUCCESS` (idempotent) |
| `SUBSCRIBE` | holder to owner | (`ref`) | success; arms the subscription |
| `CANCEL` | holder to owner | (`ref`) | always success (idempotent): ends the subscription |
| `TRY` | holder to owner | (`ref`) | success (acquired) or `STATUS_TIMEOUT`; re-arms the subscription in the same message |
| `NOTICE` | owner to holder | (`ref`) | none |
| `PING` | either | up to the frame limit | the same bytes |

`OPEN` names a **kind**; X0 defines none for production (every kind is `STATUS_NOT_SUPPORTED`), X1 adds global
names, X3 process ids. The lab build has one kind, a lab object (below). `QUERY`, `RELEASE`, `SUBSCRIBE`, `CANCEL`,
`TRY` and `NOTICE` are generic over a small interface an object kind implements (`ready`, `try_acquire`, and a call
to `x_object_changed` when it may have become ready).

### Epochs and links

- A server's **epoch** is its Unix pid, its start time (`/proc/<pid>/stat`, as `id_block_owner_alive`) and a 64-bit
  nonce from `getrandom` at start. Each side sends its epoch in `HELLO`; session 0 also numbers each connection.
- The owner keeps a **peer** per epoch: account (uid), session, the current connection (or none while lost), its
  references, subscriptions, calls in flight and queued bytes. A reference is bound to the peer (the epoch), not to the
  connection: the same epoch linking again (the existing relink, `SESSION_ID` with its own id) gets its peer back
  with every reference. Another server is another peer, even of the same account and session.
- **Identity comes from the kernel.** A `HELLO` is accepted only when its pid is the connected process's
  (`SO_PEERCRED`) and its start time is that process's (`/proc`); the nonce only tells a restarted server from its
  predecessor. A `HELLO` that names another pid is refused, logged, and its connection gets no peer. (Liveness while a
  link is lost is a `/proc` check each second; a pidfd from `SO_PEERPIDFD` would avoid the timer and the reuse window,
  and is left for later.)
- **Link loss** (end of file, error) while the peer's process is alive (pid, start time, not a zombie): the peer is
  kept for at most 120 s; the owner checks the process each second.
- **Recovery on the relink** (review of this appendix, MUST FIX 1): a SEQPACKET socket drops what its closing end had
  not read, so replies, notices and requests can vanish with a link. Calls therefore belong to the peer, not to the
  connection: while the epoch lives they stay pending (a new call during the loss fails at once with
  `STATUS_CONNECTION_DISCONNECTED`), and on the relink each is sent again with its call number. `RELEASE`, `CANCEL`,
  `QUERY`, `SUBSCRIBE` and `PING` are idempotent. For `TRY` and `OPEN` the owner keeps each success in a cache per peer
  and replays it to a request that comes again, so nothing is acquired or opened twice. Each request carries the
  holder's low-water mark (its lowest pending call, in the header's `status`), and the owner drops cached replies
  below it (at most 1024 per peer; the oldest counts as delivered). A `TRY` success still cached when the peer's
  epoch ends is given back by the object's rules. On the relink the owner also arms every subscription of the peer
  again, so a notice lost in the socket comes again.
- **A relink after the other side dropped the peer** (its 120 s ran out while the epoch lived; second review, 1b):
  each `HELLO` carries the nonce of the epoch the sender still keeps for the connecting server (`peer_nonce`, 0 for
  none). When it is not the receiver's own nonce, the sender started fresh, and the receiver ends its side of that
  peer as well: what it holds there is dead, its pending calls fail with `STATUS_CONNECTION_DISCONNECTED`, the
  references it issued are dropped, and a new peer starts. So no waiter keeps believing in a subscription the owner has
  forgotten. Test: the link held down past a shortened bound (lab `lostbound`, `droplink hold`, `relink`).
- Call numbers are compared with serial arithmetic (`(int)(a - b) < 0`), so they work when 32 bits wrap.
- **Before X1 (second review, 1a):** a low-water mark is pinned by the oldest pending call. In X0 every call is
  answered at once, but X1's global waits can stay pending for hours, and the owner would keep every later cached
  success meanwhile. X1 therefore acknowledges explicitly: long calls (waits) are left out of the mark, and the holder
  acknowledges the cached replies it received, batched in the next request (a list after the body) or in an `ACK`
  frame when it has none to send. The cache's bound (1024 per peer) stays as the backstop.
- **Epoch ended** (the process is gone, a zombie, or another start time; a `HELLO` with another epoch; or the 120 s
  ran out): the owner drops every reference and subscription of that peer (releasing the pinned objects); the holder
  marks every reference into that epoch dead: each later operation fails at once with
  `STATUS_CONNECTION_DISCONNECTED`, and a raw use of the old id at the new epoch finds nothing.
- **A user's server has one peer, session 0.** It accepts X frames only on its session link, which it opened itself
  to the configured socket after checking session 0's account (`connect_session0`). Session 0 never forwards a frame
  from one link to another: no user server to user server relay (condition 4). A user's server as owner believes
  session 0 for any account, but only for session 0 callers: a description whose session is not 0 is refused there.

### References

- An owner-side entry: a random 64-bit id (never 0, unique among live entries, never reused within an epoch), the
  peer, the pinned object, the granted rights, the caller's token built by `link_bound_token()` (kept for re-checks
  and the audit), the account. Every operation looks the id up **in the peer's own table**: an id of another peer,
  a released id, a forged id and an id of an earlier epoch all answer `STATUS_INVALID_HANDLE` (one status, so the
  answer says nothing about other peers' ids).
- Rights: an operation needs its right in the entry (`QUERY`: none beyond the reference; `SUBSCRIBE`, `TRY`:
  `SYNCHRONIZE`). The granted mask in the reply is information only.
- **Counting is the holder's**: every `OPEN` gives a new entry; the holder counts its own handles to it (duplicates
  share the id) and sends one `RELEASE` when its last handle closes. `RELEASE` and `CANCEL` of an id the peer does not
  hold are no-ops that answer success, so a release sent twice (or crossing a link loss) never drops another entry.
  A subscription ends with its reference.
- Released entries are freed at once; a `TRY` in flight on an entry being released still gets its answer.

### `link_bound_token()` (condition 1)

The only function that turns a description received in an X frame into a token: `token_create_described`, then the
binding of `described_token_bound` for the peer's uid (session 0 as owner; a user's server as owner binds session 0's
descriptions to session 0's account rule: any account), then the description's `session_id` must be the peer's
session (session 0 as owner: the session of the peer's link; a user's server as owner: 0). Refused:
`STATUS_ACCESS_DENIED`; malformed: `STATUS_INVALID_PARAMETER`. On the caller's side, `x_describe_caller()` takes the
thread's effective token (its impersonation token, else the process's) and refuses an impersonation token below
`SecurityImpersonation` with `STATUS_BAD_IMPERSONATION_LEVEL` before describing anything.

### Link-bound tokens: what session 0 believes (B132, 2026-11-27)

Before this, only the user SID of a user's server's description was bound to the link's account (T1); groups,
privileges, integrity and elevation were believed, and a service-account user (SYSTEM, LocalService,
NetworkService) passed as it was. So a session's system role (SYSTEM inside the user's own server, under the user's
uid) was SYSTEM in session 0, with Administrators enabled and System integrity, and passed every SYSTEM-only access
check of a session 0 service (reproduced on master: suite section `s0_hardening`, eventlog-probe's `tokenview`).
Now, in session 0 (`session0.c`, `link_policy`, called by `link_bound_token`; not in development mode):

- **The system role is the account.** A described service-account user is replaced by the uid's own account SID
  (`accounts_own_sid`); the service SID stays only as a deny-only group (a deny ACE still matches, an allow ACE no
  longer does), and the token gets INTERACTIVE, as the user's own limited token has. Without an account record the
  token is refused. This holds for administrators' servers too: SYSTEM in someone's session is never session 0's
  SYSTEM; the consented paths (the broker, the MSI host) are the way there.
- **Truth per group: session 0's accounts record**, looked up at every build (`lookup_account`, `accounts_own_domain`;
  no cache, so a demoted account loses it at its next link or open; tokens already built are copies and are not
  revisited). An administrator's own description (not a mapped system role) is believed as described, its limited
  token and the broker's elevated one alike (T1). Every other description is cut as UAC's filtered token is:
  - every BUILTIN alias but Users (545) and Guests (546) deny-only: the record models only Administrators (the admin
    group, Domain Admins), so Backup Operators and the others cannot be verified yet (a documented limitation);
  - domain groups kept only when verified (a domain record's recorded groups, or 513 of the account's own domain, its
    primary group), never Domain, Schema or Enterprise Admins;
  - every other NT-authority SID kept only when it is a computed logon group (2 NETWORK, 3 BATCH, 4 INTERACTIVE,
    7 ANONYMOUS, 11 Authenticated Users, 13 and 14, 15 This Organization, 5-x-y the logon SID, 64-x the
    authentication package, 113 and 114 the local account groups), else deny-only: SYSTEM, LocalService and
    NetworkService claimed as groups, SERVICE, NT SERVICE\x, Enterprise Domain Controllers and anything not listed
    (the review: a role SID claimed as a group would pass its ACEs as the user SID did);
  - privileges: a standard user's (SeChangeNotify, SeShutdown, SeUndock, SeIncreaseWorkingSet, SeTimeZone; a TODO
    reads LSA's rights assignment for verified groups);
  - integrity at most Medium; elevation Limited for an administrator's mapped token, else Default;
  - the owner reset to the user when it is no longer an enabled group (BA, or SY after the mapping), and a primary
    group of SYSTEM or Administrators reset to the account's 513 (the user's own domain or machine); the default DACL
    as described.
- Tests: `s0_hardening` (normal suite: the system role through the bridged event log pipe, before and after) and,
  in the lab suite's `s0_x0`, a description that claims SYSTEM as an enabled group (the lab's `open claim=sy`, a
  user's server gone wrong) comes to session 0 deny-only (`reftoken`).
- Session 0 logs each uid once per kind (its system role mapped; its description limited).
- **Not in this change:** the registry channel (`start_registry_client`, `create_bound_token`) still gives a session's
  system role session 0's HKLM as described. The same hole, worse; tracked as its own bug (a decision of the owner's,
  since T1 made it so).
- The EventLog service's test operation `WEX_EVTLOG_TOKENVIEW` answers only while session 0's EventLog key has
  `WexTestOps` = 1 (the suite sets and removes it); it reports only the caller's own token and a fixed check.

### Subscriptions and tries (condition 2)

- **Level-triggered with one notice outstanding.** A subscription is armed by `SUBSCRIBE` and by every `TRY`. An
  armed subscription whose object is ready gets one `NOTICE` and is disarmed: at once if the object is ready when it
  is armed, else at the next `x_object_changed` that finds it ready. The holder keeps the notice as a set hint until
  it tries; so a readiness that comes between a notice and the next request is never lost, and the number of queued
  notices is bounded by the subscriptions.
- **A failed try re-arms in the same message**: the owner answers `STATUS_TIMEOUT` and arms the subscription in one
  step of its loop, so an object that becomes ready right after the failed try gets a new notice.
- **A try is not cancellable by the holder.** There is no frame to cancel a `TRY`; the holder keeps its call until
  the answer comes, across a relink of the same epoch, and a success is reported as acquired even when the holder's
  wait timed out or an APC came meanwhile (X2 makes the wait report it). The owner keeps the success until the holder
  acknowledges it (low-water mark) and replays it to the repeated request after a relink; when the peer's epoch ends
  first, it gives the acquisition back by the object's own rules (for the lab object: the count is restored).
- **Never answered:** a reply, a `NOTICE`, a `HELLO`, malformed or not, and any frame before the `HELLO` (two servers
  would otherwise bounce invalid frames for ever). They are counted (`stray` in the lab's view) and dropped. An
  unknown request type gets `STATUS_NOT_SUPPORTED`. A frame with a descriptor is refused in one place (`bad` in
  `x_conn_frame`), which X5 will relax for sections.

### Caps (in flight, per account)

| What | Cap | Counted at | Over the cap |
|---|---|---|---|
| References | 16384 | the owner, per account of the holder (session 0: the peer's uid over all its servers) | `OPEN` answers `STATUS_INSUFFICIENT_RESOURCES` |
| Subscriptions | 4096 | the owner, per account | `SUBSCRIBE` answers `STATUS_INSUFFICIENT_RESOURCES` |
| Pending waits (X1) | 1024 per peer, 4096 per account | both: the holder before sending, the owner; not in the in-flight budget | the wait fails with `STATUS_INSUFFICIENT_RESOURCES` |
| Objects in pending waits (X1) | 16384 per account | the owner, a wait's reference count | same |
| Requests in flight | 256 per link | both: the holder before sending, the owner for requests it has not answered yet | the holder fails the call locally, the owner answers `STATUS_INSUFFICIENT_RESOURCES` |
| Queued bytes | 4 MiB per account | both, bytes waiting for the socket | the holder fails new calls locally; the owner keeps reading the link but serves none of that peer's requests: they wait, counted in flight (so at most 256), until its queue is under half. Nothing is dropped. A peer whose queue at the owner passes 8 MiB anyway loses its link (a link loss: its references wait for the relink) |

Each owner logs an account once when a count reaches half of its cap (`x0: uid U at half of the C cap`), and again
after it fell under a quarter. (Draft of this appendix: the owner stopped reading the link over the queued cap. The
code keeps reading instead, because session 0 and a user's server can each own objects of the other: two owners that
both stopped reading would wait on each other forever.)

### Session 0 without `ntsync` (condition 3)

`get_inproc_device_fd()` returns -1 when `session0_server`, checked at each call (not only cached), so session 0's
events, mutexes, semaphores and internal syncs are always the server's own objects.

### How the tests reach the protocol: lab hooks

A user's server links only when the launcher started it (`peer_trusted`), so a harness cannot pose as one, and no
production kind exists in X0. The smallest real consumer (M3's death notice for a service in session 0) needs X3's
routing of `OpenProcess`, and could only show the paths a well-behaved server takes, not forged frames. So X0's tests
use **lab hooks** in the existing pattern:

- `server/wex_x0lab.c`, compiled only with `-DWEX_X0_LAB_TEST` (added to `SERVER_FLAGS` and `SERVER_OBJECTS` in
  `scripts/lab/r8-lab-build.sh`); `wex_e1lab.h` declares its hooks, each listed in `STOCK_CHANGES.md`. A normal build
  contains none of it.
- Every lab server (session 0 and each user's server) listens on `wex-x0-lab` in its server directory (its working
  directory, reached by root as `/proc/<pid>/cwd/wex-x0-lab`), mode 0600, and serves only a peer of uid 0
  (`SO_PEERCRED`). One text command per message, one text answer.
- The lab object kind (`OPEN` kind `WEX_X_KIND_LAB`, only in lab builds): a named counter in the owner; `ready` when
  the count is above 0, `try_acquire` takes one.
- Commands: `epoch`, `peers` (owner's view: per peer, epoch, account, link state, references, subscriptions, calls
  in flight, queued bytes), `set NAME COUNT` (owner), `open NAME [ACCESS] [desc=self|session=N|level=ident|anon]`
  (holder; a lab token: the first interactive token of the server's session, SYSTEM in session 0, duplicated at the
  level asked, the description's session id patched for `session=N`), `query|release|sub|cancel|try ID|all [raw]`
  (`raw`: sent as given, past the holder's own table), `ping [n=N] [size=BYTES] [raw]`, `nowait` on any of these
  (answers once sent; `batch N` reports later), `defer on|off` (owner: holds `PING` answers, to fill the owner's
  in-flight count), `pause|resume` (stops reading the link to a peer, to fill the other side's queue), `droplink` (a
  user's server shuts its session link down; the existing relink brings it back), `notices ID` (holder). On session 0
  the holder commands take `peer=S` to choose the peer of session S.
- `scripts/test_sysrun_server.sh` gets a lab section `s0_x0` (suite `l`, group `lab`, needs `s0_base`) with one
  check per test of X0 (condition 5) and a small Python client for the control sockets (`scripts/x0lab.py`). The
  targeted run already sends `wine:server/*` to the normal, T1 and lab suites (`scripts/lab/test-map.txt`).

## Review record

Draft 1 (2026-11-24) was reviewed by Codex, static and read-only, against development's Wine. Its findings and what
this draft does with them:

| Finding | Severity | Draft 2 |
|---|---|---|
| `create_bound_token` believes described groups, privileges and elevation, and accepts the system role | Critical as stated | By design under T1's trust rule (launcher-started, non-dumpable server with the system group); draft 1 wrongly said the user can attach to their server. Stated in "Trust and constraints"; new paths do not widen it |
| M3's returned pid, start time and access mask are forgeable | High | M0: owner-side reference table, bound to the link and epoch; returned masks are information only |
| M2a: an `ntsync` mutex descriptor lets its holder pass any owner id; modify rights do not cover what a descriptor allows | High | `ntsync` sharing deferred |
| M2a: objects from separate `/dev/ntsync` opens cannot be waited on together | High (blocker) | Same |
| M4: Wine's memfd backing is mode 0777, unsealed, and file-backed descriptors expose the whole file | High | M4: own exact-sized memfd, 0600, sealed; file-backed refused |
| M2b's rollback is wrong for events and semaphores too; wait-any needs one winner | High | M2: one coordinator per wait; mixed wait-any with try-acquire; mixed wait-all refused |
| M6 conflated disconnection, death and abandonment; the link serial is not an epoch | High | M6 rewritten; M0's epochs |
| No bounds on references, waits and queued work; synchronous `link_request` must not carry peer-controlled work | High (availability) | M0: quotas, asynchronous dispatch |
| Query classes need explicit support; `ProcessTimes` is computed from the caller; open versus use of VM_WRITE | Medium | M3: class list, open versus use |
| `SeCreateGlobalPrivilege` covers creating sections and symbolic links only; rebind every alias | Medium | M1 |

Draft 2 (2026-11-24) was reviewed by the Session 0 reviewer, static and read-only: **go on X0** with five conditions,
all written in.

| Finding | Draft 3 |
|---|---|
| T1 trust reading confirmed; Codex's "critical" restates T1 | Unchanged |
| The description's session id is not checked; the session must be the link's | `link_bound_token()` (Trust, M0); X0 condition 1 |
| A described token is always primary: identification-level impersonation would pass | Refused before describing (Trust, M0); X0 condition 1 |
| M3's relay between user servers is a new trust edge | M3 limited to session 0 callers; X0 condition 4 |
| Wine's own per-user names in `\BaseNamedObjects` become machine-wide | Audit before X1, per-user names move to the session directory |
| Under `ntsync` the server cannot see local sync objects; session 0 cannot coordinate on `ntsync` descriptors | Session 0 without `ntsync`; mixed waits as an ntdll hint loop (M2); X0 condition 3 |
| Mixed wait-any needs one try in flight, success winning over timeouts, level-triggered re-armed subscriptions, index order | M0 and M2; X0 condition 2 |
| `GetExitCodeProcess` after the owner's death goes through `ProcessBasicInformation` | Answered locally once signaled (M3, M6) |
| Refusing other types would regress today's per-session behaviour | They stay local, with a FIXME (M1) |
| X0 tests: killed holder, relink, double release, 64 KiB frame | X0's test list; X0 condition 5 |
| M4's memfd, permissions and seals | Confirmed as designed |

The X0 appendix (2026-11-24, 07595238) was reviewed by the Session 0 reviewer, static: **go for the code**, with these
fixes, all in the X0 branch:

| Finding | X0 |
|---|---|
| A relink loses what was in the socket: a `TRY` success, a `NOTICE`, a `RELEASE`/`CANCEL` | Calls belong to the peer and are sent again on the relink; the owner caches `TRY`/`OPEN` successes until the holder's low-water mark passes them and replays them; every subscription is armed again ("Recovery on the relink"). Tests: droplink with each in flight |
| Back-pressure by not reading deadlocks two owners; 256 x 64 KiB does not fit 4 MiB | The link is always read; over the queued cap requests wait (at most 256), beyond that 32-byte refusals, a cut at 8 MiB. Replies are served only under the cap, so the queue stays near 4 MiB. Test: both directions busy at once |
| Never answer replies, `NOTICE`, `HELLO`; drop frames before `HELLO` | Done ("Never answered"); test with a stray reply, notice and cut `HELLO` |
| Peer identity from the kernel | Already so (pid = `SO_PEERCRED`, start time from `/proc`); test with a forged `HELLO` pid. Liveness by pidfd: later |
| Lab code out of shipped builds; the socket in a user-owned directory | `installer/package-wine.sh` refuses a staged wineserver with the X0 or E1 lab markers; `scripts/x0lab.py` checks that the socket belongs to the server's account |
| Reference ids by counter | Kept random: a counter restarting at 1 in a new session 0 would give a stale id to a new reference of the same peer |
| The user's server reads its link into 17 bytes | Already the 64 KiB `link_receive` path, with cut and descriptor checks |
| Descriptors on X frames, for X5 | Refused in one place (`bad` in `x_conn_frame`) |

Second round (the reviewer on X0's answers): accepted #2, #3, #4, #6, #7; #1's design right, with two holes. 1b, a
relink after the owner dropped the peer, is fixed in X0 (`peer_nonce` in `HELLO`, test
`x0_relink_after_the_owner_dropped_the_peer_starts_fresh`). 1a, the low-water mark pinned by long calls, is written
down for X1 (explicit acknowledgements; serial arithmetic already).
