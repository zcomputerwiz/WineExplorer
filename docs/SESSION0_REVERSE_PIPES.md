# Session 0 reaches a user's RPC endpoint (B284): design note, draft 3

Status: draft 3, 2026-12-15, x0-link-protocol: draft 2 plus the Windows measurements W1–W4, all cases measured
(W1's deny-SYSTEM case read after the VM's reset). The orchestrator's review of draft 1 is at the end. **No code
yet**:
- The Session 0 reviewer's verdict is still to come; its session was offline for draft 1.
- The owner decides on the trust edge: a user's server now answers SYSTEM services' calls, which is normal on Windows.

Wine work follows on `claude/b284-*` off Wine development after both.

## The case

Office Click-to-Run's service (`OfficeClickToRun.exe /service`, SYSTEM, session 0) works through process pools,
each serving an `ncalrpc` endpoint:

- **the user pool** (`C2RClientAPI_Server_User16`). Since B216 step 2 the service starts it in the logged-on user's
  session with the user's limited token. On batch 1227 it serves its endpoint 0.1 s after the launch.
- **the elevated pool** (`C2RClientAPI_Server_Elevated16`), which setup's consented worker serves in the user's
  session.

The service looks for both with `WaitNamedPipeW("\\.\pipe\lrpc\<name>", 1)` polls (246 in 30 s for the user pool)
and finds neither. It then gives up on the user pool: "Process started, but RPC endpoint failed to respond", then
B215's stop (it reads the home source itself, error 5). For the elevated pool it starts its own, which is B218, then
B285.

On Windows `\RPC Control` is one object directory for the machine. An ALPC port that a process in session 65 creates
is visible to a service in session 0 under the same name. Whether the service may connect is decided by the port's
security descriptor (the RPC runtime's default for `ncalrpc`, or the one the server gave
`RpcServerUseProtseqEp`). The user pool's server then checks its callers itself.

In WineExplorer every server has its own pipe namespace. The T5.2 bridge (`server/named_pipe.c`) carries opens in one
direction only. When a user's server does not have `lrpc\NAME` (`named_pipe_device_lookup_name`, `session0_client`,
`pipe_bridge_lookup`), it asks session 0 for the same name over the session link: B17, the `WEX_SESSION0_PIPE` and
`WEX_SESSION0_PIPE_WAIT` requests. Session 0's server has no route to a user's server. This note adds one.

## What Windows does: measured (draft 3)

### The run

Windows 10 lab VM (Copilot-Win10-B), 2026-12-15. The probe was our own program (lab only, not in the repository):
an `ncalrpc` endpoint with `RpcMgmtIsServerListening` and an authorization callback that impersonates the caller,
and a byte-mode named pipe with `ImpersonateNamedPipeClient`. The processes:

| Who | Account | Session | Integrity | SeImpersonatePrivilege |
|---|---|---|---|---|
| SYSTEM (`schtasks /ru SYSTEM`) | `S-1-5-18` | 0 | System | enabled |
| the limited user (`/ru lab /it /rl limited`) | lab | 1 | Medium | absent |
| the elevated user (`/rl highest`) | lab | 1 | High | enabled |

### Results

| | Case | Result |
|---|---|---|
| **W1** | SYSTEM (session 0) calls the limited user's `ncalrpc:[b284U]` (session 1), default descriptor | **reached** (`RpcMgmtIsServerListening` 0), authentication level 6 |
| W1 | the user's descriptor `D:(A;;GA;;;OW)(A;;GA;;;BA)` | reached, because SYSTEM's token has Administrators |
| W1 | the user's descriptor `D:(D;;GA;;;SY)(A;;GA;;;OW)(A;;GA;;;BA)` (denies SYSTEM), `ncalrpc` | **refused**: `RpcMgmtIsServerListening` 5 (access denied) |
| W1 | the same descriptor on the user's pipe | `WaitNamedPipe` **succeeds**; the open fails with error 5 |
| W1 | an endpoint nobody serves | 1715, at once |
| **W2** | SYSTEM: `WaitNamedPipe` and open of the user's `\\.\pipe\b284U` | both succeed |
| W2 | what the two ends see | `GetNamedPipeServerSessionId` 1 at the client; `GetNamedPipeClientSessionId` 0 and the real client pid at the server |
| W2 | wait for a pipe that does not exist yet | error 2 at once (not a 1 s wait) |
| W2 | the same name after the user starts serving | found |
| **W3** | the limited user's server impersonates the SYSTEM client | **identification** (level 1), RPC and pipe alike |
| W3 | the elevated user's server impersonates the SYSTEM client | **impersonation** (level 2) |
| W3 | SYSTEM's server impersonates the limited user | impersonation (level 2) |
| **W4** | SYSTEM registers the limited user's `ncalrpc` name | 1740 (`RPC_S_DUPLICATE_ENDPOINT`) |
| W4 | the limited user registers SYSTEM's `ncalrpc` name | 1740 |
| W4 | `FILE_FLAG_FIRST_PIPE_INSTANCE` on an existing pipe, either account | error 5 |
| W4 | SYSTEM adds a plain instance to the user's pipe | **created** |
| W4 | the limited user adds an instance to SYSTEM's pipe | error 5 |
| W4 | the limited user opens SYSTEM's pipe read/write | error 5 (the default pipe descriptor gives Everyone read only) |
| W4 | the limited user calls SYSTEM's endpoint | reached |

**W4's pipe rule:** whether another account may add a pipe instance is decided by the pipe's descriptor
(`FILE_CREATE_PIPE_INSTANCE`). It is not decided by the first holder.

### What this changes in the design

- **R3 matches Windows for standard users.** A standard user's server gets identification. The cap stays for
  elevated servers, which get impersonation on Windows (open point 3: only when a measured program needs it).
- **R5 matches Windows.** A wait for a name that nobody holds fails at once (`STATUS_OBJECT_NAME_NOT_FOUND`); there
  is no wait for a name to appear. Click-to-Run polls for exactly this reason. The wait checks no access: it
  succeeds for a pipe whose descriptor denies the caller (W1), and only the open is refused. `WEX_X_PIPE_WAIT`
  therefore runs no `pipe_client_check`; `WEX_X_PIPE_OPEN` does.
- **The descriptor decides, as T6 expects.** A user's endpoint that denies SYSTEM refuses session 0 with access
  denied (5), for `ncalrpc` and for the pipe's open alike.
- **R1's lone-holder exposure (R2 step 2) is Windows' too.** In `ncalrpc` one name has one holder across accounts
  (1740 both ways).
- **R6 keeps pipes out**, and W4 shows why: pipes have their own rule (more instances by descriptor), which a later
  pipe bridge would have to follow.

### Documented expectations (draft 1), kept for the record

Documented, and to be confirmed on the host (black-box only: our own probe programs, a pipe and an `ncalrpc`
endpoint of our own, a SYSTEM task through `schtasks /ru SYSTEM` on the Windows lab VM or the host):

- **W1.** A SYSTEM process in session 0 opens a user's `ncalrpc` endpoint by name, through `\RPC Control`. The port's
  descriptor decides: the runtime's default for `ncalrpc` admits the creator, SYSTEM and Administrators. The probe
  connects from SYSTEM to a user's endpoint with the default descriptor and with a descriptor that excludes SYSTEM.
- **W2.** Named pipes are different: `\Device\NamedPipe` is one namespace too, so `\\.\pipe\X` made in session 65 is
  the same `\\.\pipe\X` for session 0. The probe repeats W1 for a plain pipe and for `WaitNamedPipe` (both directions,
  with and without a listening instance).
- **W3.** Impersonation. A SYSTEM client with the default SQOS (impersonation) is impersonated by:
  - a standard user's server: identification, because the server lacks SeImpersonatePrivilege and the client is
    another account (Microsoft's documented rule, which `server/token.c` already applies at
    `token_impersonation_level`);
  - an elevated administrator's server: impersonation, because it holds SeImpersonatePrivilege.

  The probe measures both, with `GetTokenInformation(TokenImpersonationLevel)` on the thread token after
  `RpcImpersonateClient` or `ImpersonateNamedPipeClient`.
- **W4.** Name collision. A name that session 0 holds cannot be created again in a user's session (one namespace): the
  probe measures the error (`RPC_S_DUPLICATE_ENDPOINT` for `ncalrpc`; for pipes, `FILE_FLAG_FIRST_PIPE_INSTANCE`
  versus a different creator).

## The design

### R1. Session 0's own names first (no squatting, as B173)

A session 0 process that opens or waits for `lrpc\NAME` gets session 0's own pipe whenever session 0 has it. That is
the existing `find_object` in `named_pipe_device_lookup_name`, before any bridge. The reverse lookup happens only for
a name that session 0 does not have *and* that no session 0 process may own. A user's program that registers a
session 0 service's endpoint name while that service is stopped or restarting must not catch the service's clients.
Session 0 refuses to bridge outward:

- **names on the forward list** (`pipe_bridge_allowed`: `svcctl`, `eventlog`, `accounts`, the R9 broker);
- **every `lrpc\` name a session 0 process has ever created** (the remembered set). It persists across session 0's
  restarts, because the window that matters is right after one: a user's program could create a service's name
  before the service comes back, and session 0 would bridge the service's clients to it.
  - **Storage:** a small file in session 0's state, beside the machine prefix:
    `/var/lib/wineexplorer/session0-lrpc-names`, one name per line, UTF-8. Session 0's server runs as `wexsys`
    (`wex-session0.service`), not root, so the file is `wexsys`-owned, mode 0600, in a directory no user can
    write. That keeps it out of every user's reach, which is what a root-owned file was for (the orchestrator's
    review). If it must be root's, a root helper would have to write it for the server. Draft 2 does not propose
    that.
  - **Reading it:** session 0's server reads it at start, before any session link accepts an X call. A missing file
    is an empty set (the first boot); a file it cannot read or parse refuses all outward bridging, with a log line.
  - **Adding a name:** the server appends a name the first time a session 0 process creates it. It writes the new
    set to a temporary file and renames it over the old one (`fsync` first), so a crash leaves the old set or the
    new one.
  - **Bound:** 4096 names. Past that, new names are not added and outward bridging is refused for every name not
    in the set, with one log line: a fail-closed limit, not a silent one.
  - **Removing a name:** no automatic removal. A service that is uninstalled leaves its name in the set: a user's
    endpoint of that name is then never reached from session 0, which errs toward session 0. An administrator can
    clear the file (documented in the admin notes).
  - **Rejected alternative:** refusing all outward bridging until the SCM's autostart pass ends. It closes the
    restart window but not a service that stops and starts later (demand start, a crash and restart). The set
    covers both.
- **the names B17 keeps per server**: the per-session rpcss endpoints, pid/OXID names, `lsasspirpc`. They serve their
  own server's processes only, as in the forward direction;
- **names of services that session 0's SCM knows**: the endpoints a service's registry entry or `RpcEpRegister`
  named. Optional: if the remembered set covers the cases measured in the lab, this rule is left out.

This is stricter than Windows (W4: there, the first holder wins either way). It errs toward session 0: a user's
endpoint that shares a name with a session 0 one is never reached from session 0, and that is logged once per name.

### R2. Which session's server answers

With one namespace on Windows, a name exists at most once (W4). Here each user's server may hold the same name: every
logged-on user's Click-to-Run pool is `C2RClientAPI_Server_User16`. Session 0 picks one:

1. **The session the caller launched into.** Session 0 already records each B216 step 2 launch ("launch by process
   02a8 into session 65").
   - The records are keyed by the launching process only, with no parent chain until a program needs one.
     Click-to-Run's service launches directly.
   - The newest launch of that process wins.
   - A record is dropped when its session logs off (its link ends) or when the launching process ends.
   - **A caller with a record looks in that session only, and never falls through to step 2.** Otherwise a second
     user who created the name first would win against the pool the service started. If session N does not have the
     name (yet), the answer is not found, and the service polls again.

   This is Click-to-Run's case: the service waits for the pool it started.
2. **A caller without a record: the only linked session that has the name.** Session 0 asks each linked session's
   server (R4). If exactly one answers "present", that one is used.
   - **This step can connect a SYSTEM service to an endpoint that someone else squatted.** It is the same exposure as
     Windows' first-holder rule (W4): there, too, a user's program that holds a name first is the one a service
     reaches. R1 keeps session 0's own services out of it, and the endpoint's server is still checked by the
     service's own RPC security (server principal, `RpcBindingSetAuthInfoEx`), as on Windows. The step is kept, and
     T3 tests it.
3. **Otherwise** (none, or more than one): not found, with a log line naming the sessions that had it. No guess by
   "active console": a second user's pool would serve the first user's service call.

Rejected alternatives:

- **The client's own session**: session 0, so never a user's server.
- **The active console session always**: wrong with fast user switching.
- **A session that the service names**: no Windows API carries a session for `ncalrpc` or a pipe name.
  `Global\`-style prefixes do not exist for `\RPC Control`.

### R3. No impersonation of a SYSTEM client by a user's server

On Windows a standard user's server gets identification only (W3). Ours must not do better, and a user's server must
never hold something it could use as SYSTEM. In a user's server, a token is data that the server's own access checks
read. Two things limit what a SYSTEM description there can do:

- **Session 0 sends the client's description at identification level at most.** The SQOS sent is
  `min(asked, SecurityIdentification)`, or anonymous when asked. The user's server builds the client token from it as
  it builds every token from session 0: `link_bound_token` in the user's server takes session 0's description for any
  account, session 0 only (X0 condition 1). It then applies the local rules of B147 and B104
  (`token_impersonation_level`: a higher-integrity client gives identification). So `RpcImpersonateClient` in the user
  pool gives an identification token: enough for `GetTokenInformation` (who is calling), useless for access.
  - This is below Windows for an elevated administrator's server (W3: impersonation there). Click-to-Run's elevated
    pool does not need it: it is the server and does its work with its own token. If a measured program needs it,
    the cap can follow W3 later, for a server process that holds SeImpersonatePrivilege only.
- **Nothing a user's server holds turns into SYSTEM in session 0.** If a user's thread impersonated the client token
  and opened a session 0 object (a bridged pipe, an X reference), its server would describe that token to session 0.
  Session 0's `link_bound_token` binds every description from a user's server to that server's own account and
  session (L1, E6), so it arrives as the user, or is refused. This is the guarantee; the cap above is
  defence in depth. A negative test checks it (T4).

The same holds for the client's process id (`GetNamedPipeClientProcessId`). The id comes from session 0's id blocks
(R6), which no user's server has, so it names no process in the user's session. It is reported as is, so the user
pool can log its caller, and as 0 when session 0 has no id to give.

### R4. The wire: an X call from session 0

The forward direction uses requests of the session link (`WEX_SESSION0_PIPE`, `WEX_SESSION0_PIPE_WAIT`) because the
user's server asks. Here session 0 asks, so it becomes an X call on the same link (X0's frames carry both
directions):

- `x_call_fd( peer, WEX_X_PIPE_OPEN, ... )` with the name, the caller's description (`x_describe_caller`), the
  access asked (B164), the capped SQOS (R3) and session 0's end of a socket pair;
- `WEX_X_PIPE_WAIT` with the name only (a wait checks no access, as in the forward direction and on Windows: W1's deny-SYSTEM pipe).

The user's server accepts the call as session 0's `pipe_bridge_accept` does today, with the roles swapped:

- `pipe_client_check` against the pipe's descriptor (W1: the user pool's descriptor decides whether SYSTEM may
  connect);
- the sharing check;
- a listening instance, then a `pipe_bridge` joined to the socket.

Session 0 gets a client end whose peer is a bridge, as a user's server does in `pipe_bridge_open_remote`:

- B183's proxy descriptor;
- B164's narrowed grant;
- `server_session` = the user's session (GetNamedPipeServerSessionId);
- the server's process id from the reply. It is an id of the user's server, so it is not given out in session 0:
  reported as 0, as the forward direction did before R6.

Code shared with the forward direction: `create_pipe_bridge`, the framing, the drain, B164's check and B183's proxy
descriptor. Only the request and the lookup are new.

**Asynchronous and capped.** Both calls are asynchronous X calls (`x_call` / `x_call_fd` return `STATUS_PENDING`;
the `done` function finishes the open or the wait):

- The caller's open or `FSCTL_PIPE_WAIT` is an async on session 0's side. No session 0 thread blocks.
- The calls count against X0's per-peer in-flight cap (`WEX_X_MAX_INFLIGHT`, 256 per link) and the queued-bytes cap.
  A peer at its cap gets no new call: the open fails with `STATUS_PIPE_NOT_AVAILABLE`, the wait answers "absent".
- **Each call has a reply timeout of 5 s** (a timer per call). When it fires, session 0 completes the caller's async
  as not found (open) or absent (wait), and closes its end of the socket pair. It marks the call abandoned, so a
  late reply is dropped and its descriptor closed.
- A user's server that never answers therefore costs session 0 one capped call slot for 5 s: never a thread, never
  the link. It is not cut off for being slow. A peer that times out 16 calls in a row is logged once.

**Version and stock changes.**

- The session link version goes from 16 to 17 (`WEX_SESSION0_VERSION`, "17: B284, PIPE_OPEN and PIPE_WAIT X calls
  from session 0"). Session 0 sends the new calls only to peers that announced 17 or later. For an older peer the
  answer is not found, as today.
- The server protocol (`SERVER_PROTOCOL_VERSION`, 1017 on development) does not change: no client request is added.
  The lookup happens inside session 0's server, under the existing open and `FSCTL_PIPE_WAIT` requests. If the
  implementation needs a request after all (none is planned), the bump goes with it.
- `docs/STOCK_CHANGES.md` gets one entry:
  - `server/named_pipe.c`: the reverse lookup in `named_pipe_device_lookup_name` for session 0, the R1 set and its
    file, and the accept of an X pipe call in a user's server;
  - `server/session0_x.c`: the two X types, the caps and the timeout;
  - `server/session0.c`: R2's launch records, keyed by process.

  Each stock-file hunk is listed with its reason, as the T5.2 entries are.

### R5. WaitNamedPipe

`FSCTL_PIPE_WAIT` in session 0 for an `lrpc\` name that session 0 does not have and that R1 does not refuse:

- **R2 picks the session**, and session 0 sends `WEX_X_PIPE_WAIT` to that server. Without a launch record, it asks
  every linked session; the answer is "present" only if exactly one has the name.
- **Answer present**: the wait returns success at once.
- **Answer absent**: the wait times out as a local wait does. Session 0 asks again on each poll; Click-to-Run polls
  with a 1 ms timeout.
- **A wait with a longer timeout** is answered when it ends, not when the name appears in the user's server. No
  subscription to a remote server's pipe creation. This is the same limit as the forward direction (B17's "waiting
  for an endpoint that is not listening yet").
- **Cost**: one X round trip per poll; 246 polls in 30 s is well within the link's capacity. Session 0 keeps no state
  between polls.
- **Ending early**: a wait's X call is asynchronous with R4's 5 s reply timeout. A local wait that ends first (its
  own timeout, 1 ms for Click-to-Run) completes as absent. The late answer is dropped.

### R6. Scope

- `lrpc\` names only, as the forward rule (`is_lrpc_pipe_name`). Plain pipes (`ncacn_np`, a service's own pipes in a
  user's session) stay out until a program needs them. Then they need a name list, as B17's left part says.
- Callers: any session 0 process. The user's endpoint's descriptor decides (W1), as it does for SYSTEM on Windows.
  Services that are not SYSTEM (LocalService, NetworkService, `wexsys`'s other roles) arrive with their own
  description.
- No forward-and-back chains: a user's server never bridges a reverse-bridged end back to session 0 or on to a third
  session. The bridge end is a `pipe_bridge`, and `pipe_bridge_lookup` is not consulted for opens that come in over X.

## Tests (X0 style, tests/session0)

- **T1** (positive): a session 0 SYSTEM program opens and calls a user's `ncalrpc` endpoint, with the default
  descriptor and with the user's own descriptor.
- **T2** (R1): a user's program creates `lrpc\<a session 0 service's name>` while that service is stopped; the
  service's client in session 0 does not reach it. Also a name on the forward list, and a remembered name.
  - The persisted set: restart session 0's server with the service not yet started, while the user's squatting
    program already holds the name. The service's client is not bridged.
  - A corrupt set file refuses all outward bridging.
  - A full set refuses names outside it.
- **T3** (R2):
  - **Launch record:** two linked sessions hold the same name. A session 0 program that launched into session B
    reaches B's.
  - **No fall-through:** the launcher's session lacks the name while another session has it. The answer is not
    found.
  - **Stale record:** after session B logs off, B's record is gone.
  - **Lone holder, as on Windows:** a program without a record reaches a lone squatter, exactly as Windows' first
    holder would be reached.
  - **Two holders, no record:** not found, with the log line.
- **T4** (R3): the user's server impersonates the bridged SYSTEM client.
  - The level is identification.
  - A user thread that sets that token and opens a session 0 pipe arrives in session 0 as the user, or is refused.
  - `GetNamedPipeClientProcessId` is 0 or a session 0 id.
- **T5** (R5): `WaitNamedPipe` from session 0 succeeds once the user's endpoint listens, and times out before. The
  1 ms poll loop costs less than a set per-poll budget, measured under the timing lock.
- **T6** (descriptor): a user's endpoint whose descriptor excludes SYSTEM refuses session 0's open with access denied
  (W1's deny-SYSTEM case: `ncalrpc` 5; for the pipe, the wait succeeds and the open fails with 5).
- **T7** (R4): a user's server (a lab build hook) that never answers PIPE_OPEN or PIPE_WAIT.
  - Session 0's open fails and its wait answers absent after 5 s.
  - No session 0 thread is blocked meanwhile: another session 0 program's local pipe and X calls on the same link
    still complete.
  - 257 hung calls hit the in-flight cap and fail at once.
  - The link stays up, and a late reply after the timeout is dropped with its descriptor closed.
- **Click-to-Run**: the lab rerun (B215, B218), source in the home and in `/srv/ODT`.

## Open points

None left from draft 1; the orchestrator's review settled them:
1. **The remembered set** persists (R1); the SCM list stays optional.
2. **Launch records** are keyed by the process only, with no fall-through (R2).
3. **The identification cap** stays; W3 for elevated servers only when a measured program needs it.
4. **The wire:** X frames.

To come: the Session 0 reviewer's verdict and the owner's decision on the trust edge. W1–W4 are measured.

## Review of draft 1 (the orchestrator, 2026-12-15, standing in while the reviewer's session was offline)

The design is sound: R3's cap with `link_bound_token` as the real guarantee, B164 and B183 reused, `lrpc` only, no
chains. Five changes, all in draft 2:

1. **R1:** the remembered set must survive a session 0 restart, the window that matters. Persist it in session 0's
   state, read before the link accepts an X call (preferred over refusing until the SCM's autostart pass ends). R1
   now does this.
2. **R2:** with a launch record, look only in session N and never fall through to step 2. Key the records by the
   launching process, newest launch wins, drop records of logged-off sessions. R2 step 1 now does this.
3. **R2 step 2** can connect a SYSTEM service to a squatted endpoint: the same exposure as Windows' first-holder rule.
   Keep it, say so, and test it. R2 step 2 and T3 now do this.
4. **R4 and R5:** asynchronous X calls under X0's in-flight caps, with a reply timeout, so that a silent user's
   server costs one capped call, never a thread or the link. R4, R5 and T7 now do this.
5. **Protocol:** name the version bumps and the STOCK_CHANGES entry. R4 now does this.

The trust edge (a user's server answers SYSTEM services' calls) goes to the owner, as B216 step 2 did, with the
reviewer's verdict, before any Wine code.
