# Session 0 reaches a user's RPC endpoint (B284): design note, draft 6

Status: draft 6, 2026-12-15, x0-link-protocol. **Accepted** at draft 5 by the Session 0 reviewer after three changes
(C1–C3). Draft 6 is the design as built (Wine `claude/b284-reverse-pipes` off development 0b010a30). It adds two
amendments the code needed, sent to the orchestrator before the code:

- **A1, the open in two steps.** Wine has no asynchronous `NtCreateFile`: the server must answer an open at once, so
  "the caller's open is an async" (draft 5, R4) cannot be built. Session 0's first open of a stand-in starts the X
  call and fails with `STATUS_PIPE_NOT_AVAILABLE` (`ERROR_PIPE_BUSY`). rpcrt4 (`rpcrt4_conn_open_pipe`) then calls
  `WaitNamedPipe( NMPWAIT_USE_DEFAULT_WAIT )` and opens again, as any pipe client does on a busy pipe. The wait
  pends on the call in flight and ends with it; the outcome (the connected end, or the error) is held for that
  process and name for 5 s, and the next open takes it. A stand-in's default wait is 6 s, past the 5 s reply
  timeout.
  The orchestrator approved A1 with two conditions: the held end goes only to a retry from the same process, for
  the same name, with no more access and the same SQOS (anything else gets a fresh open); one nobody claims within
  5 s, or whose process ends first, is closed, freeing the user's instance, and logged once per name. S9, T9.
  **R1 (the reviewer's review of the final code, 2026-12-15):** the X open describes the opening thread's token
  (impersonated or not), so the end held for it is bound to that identity. The open keeps its description
  (`op->desc`), and a retry takes the held end only if `x_describe_caller` of the retrying thread matches it byte
  for byte. Otherwise the retry is a fresh open. Without this, thread B of the same process, impersonating a user,
  could take the end that was opened for SYSTEM thread A. T9 has the case: a second thread on another token gets
  busy (a fresh open), and the first thread still connects.
- **A2, found answers serve one second.** Click-to-Run polls `WaitNamedPipe` every millisecond; a fan-out per
  poll would be 1000 X round trips a second per session. A found answer (one holder, or two) serves the polls and
  opens of the next second. An absent answer fails the poll at once with error 2 (W2) and is not reused, so a poll
  loop sees a new endpoint within two polls (the orchestrator's condition, T5). S10.
- **A3, how the wait ends and a session with no free instance (found in the suite, the orchestrator's go).** The
  opener's wait ends by the open's outcome, as Windows' waits do (W1, W2): a connected end or a denial (the pipe
  exists, its descriptor refuses) ends it successfully and the next open gets the outcome, so rpcrt4 reports access
  denied (5), not `RPC_S_SERVER_TOO_BUSY` (1723); not found (the name is gone in the session asked, or nobody holds
  it) fails it with error 2, as R5 answers an absent name; no free instance until the window closes is the wait's
  timeout. A session whose pipe has no free instance (none listening yet, because the server makes the next after an
  accept, or all connected) answers `STATUS_PIPE_NOT_AVAILABLE`; session 0 asks again every 100 ms by a server
  timer, inside the open's one 5 s window, each OPEN an X call under the peer's in-flight cap. No session 0 thread
  waits. rpcrt4 opens a new connection per binding, so without this a second connection to one endpoint failed.
  T4b, T6, T6b.
- **The X frame builder takes description sizes from a table by type** (`x_type_desc`, sized by `WEX_X_LAST_TYPE` at
  compile time); an unknown request type, or a description on a type that has none, is refused with an `x0: err:`
  line. A fixed list had left `WEX_X_PIPE_OPEN` out, and every reverse open went with a description size of 0.
- **Test limitations under Wine.** `RpcMgmtSetAuthorizationFn` is a stub, so T4 reads the level inside the server's
  own procedure (`RpcImpersonateClient`, `OpenThreadToken`, `GetTokenInformation(TokenImpersonationLevel)`,
  `RpcRevertToSelf`), which works; the authorization callback is not tested. `RpcMgmtIsServerListening` with a
  binding only checks that the endpoint exists and makes no connection, so T1 checks a real procedure call.
- **Version 17 means all servers ship together.** The link refuses any version but its own (`session0.c`), so there
  is no "older peer" to send nothing to: session 0's server and every user's server are updated together, as for
  every link version before.
- **As built, also:** the set's registry helpers are in `server/registry.c`, and it is saved within a second of a
  change (a burst of names shares one save); a timed-out open is logged once per open, a timed-out wait is not
  logged (draft 5's "16 in a row" counter is not built); T7's hung server is the user's wineserver stopped with
  SIGSTOP instead of a lab hook (a real server that answers nothing, no lab-only code).

Draft 5 changes:

- **C1:** dynamic `LRPC<pid>.<counter>` names stay out of the remembered set, and a full set evicts uninstalled
  images' names first (R1, T2).
- **C2:** one code path per job. The X open's accept is `pipe_bridge_accept` parameterized by direction (R4). R2's
  records are B216's `struct x_launch`, with lifetime rules added (R2, T3).
- **C3:** without a launch record, the open is a presence fan-out and then one OPEN to the holder. A holder count
  that changes between the steps gives not found (R2, T3).
- **The reviewer's recommendation, taken:** the set lives in session 0's machine registry instead of a new file (R1).
- **Also from the review:** S1's line on images at user-writable paths, and T4's filtered-token case.

Draft 4 (below) is unchanged in everything else.

- **The owner approved the trust edge** (a user's server answers SYSTEM services' calls, as on Windows), in their
  words: "we don't want to be more restrictive than Windows if possible - yes, please do run it past the reviewer
  agent".
- **Draft 4 follows that:**
  - R3 follows W3: an elevated administrator's server gets impersonation, a standard user's server gets
    identification.
  - R1 is written as Windows' first-holder rule carried across separate namespaces. A name leaves the set when its
    creating image is uninstalled.
  - R5's absent answer fails at once, as W2 measured.
  - Every rule still stricter than Windows is listed with its reason in "Where this is still stricter than Windows".
- **Draft 3:** the W1–W4 measurements. **Draft 2:** the orchestrator's review of draft 1 (at the end).
- The reviewer's verdict on draft 4 is at the end.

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

- **R3 follows W3 in both cases** (draft 4). A standard user's server gets identification. An elevated
  administrator's server gets impersonation.
- **R5 matches Windows.** A wait for a name that nobody holds fails at once (`STATUS_OBJECT_NAME_NOT_FOUND`); there
  is no wait for a name to appear. Click-to-Run polls for exactly this reason. The wait checks no access: it
  succeeds for a pipe whose descriptor denies the caller (W1), and only the open is refused. `WEX_X_PIPE_WAIT`
  therefore runs no `pipe_client_check`; `WEX_X_PIPE_OPEN` does.
- **The descriptor decides, as T6 expects.** A user's endpoint that denies SYSTEM refuses session 0 with access
  denied (5), for `ncalrpc` and for the pipe's open alike.
- **The first holder keeps a name (W4).** In `ncalrpc` one name has one holder across accounts (1740 both ways). R1
  reproduces that for session 0's services, and R2 step 2's lone-holder exposure is Windows' too.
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

### R1. Session 0's names keep their first holder (Windows' rule across separate namespaces)

On Windows `\RPC Control` is one namespace, and the first holder of a name keeps it: a second registration fails
with 1740, whoever makes it (W4). A service's endpoint already exists in that namespace when users log on, so a
user's program cannot take it. Here session 0 and each user have separate namespaces, so nothing stops a user's
server from creating a service's name. Without R1, session 0 would then bridge the service's clients to it, most of
all right after session 0's server restarts, before the service is back: a window Windows does not have, because
its namespace does not restart apart from its users. R1 reproduces the first-holder rule. A name that session 0's
services hold, or held first, stays theirs.

A session 0 process that opens or waits for `lrpc\NAME` gets session 0's own pipe whenever session 0 has it. That is
the existing `find_object` in `named_pipe_device_lookup_name`, before any bridge. The reverse lookup happens only for
a name that session 0 does not have *and* that is not session 0's by the rule above. Session 0 refuses to bridge
outward:

- **names on the forward list** (`pipe_bridge_allowed`: `svcctl`, `eventlog`, `accounts`, the R9 broker);
- **every static `lrpc\` name a session 0 process has created** (the remembered set). It persists across session 0's
  restarts, because the window that matters is right after one: a user's program could create a service's name
  before the service comes back, and session 0 would bridge the service's clients to it.
  - **Static names only (draft 5, the reviewer's C1).** rpcrt4 names every dynamic `ncalrpc` endpoint
    `LRPC%08lx.%08lx` (process id, counter: `dlls/rpcrt4/rpc_transport.c:216`). Every service start, restart and COM
    apartment makes new ones, never reused. They need no remembering: while their process lives, session 0 holds
    them and `find_object` answers first, and once it ends the endpoint mapper no longer hands them out. As built
    (N1, the reviewer's correction): `is_lrpc_pipe_name` drops every name that begins with `LRPC` or `OLE_`, not
    only the exact dynamic form, along with `epmapper`, `irpcss`, `irot` and `lsasspirpc`. Such names are never
    added, and they are not bridged in either direction, forward or reverse. B17's per-server names are refused the
    same way (below), and so are COM's per-apartment `OLE_` endpoints (S11). Without this, restarts alone would fill the set on a long-running
    machine and turn B284 off for every other name.
  - **Storage (draft 5, the reviewer's recommendation):** a key in session 0's machine registry,
    `HKLM\System\WineExplorer\Session0LrpcNames`. Each value is named after an endpoint name, and its data
    (`REG_SZ`) is the creating image. The key's descriptor gives SYSTEM and Administrators full control and nobody
    else any access; a key that came without a stored descriptor has the same default (BXSRV-33). Session 0's server already persists the machine registry with an atomic save in a format it
    already parses, and machine-registry writes go through session 0 anyway. So the set needs no new path, parser
    or `fsync` code in `server/`, which keeps the stock change smaller. An administrator who clears it with regedit
    does an ordinary admin action. Draft 4's file (`/var/lib/wineexplorer/session0-lrpc-names`) is dropped.
  - **Reading it:** session 0's server loads the machine registry at start, before any session link accepts an X
    call, so the set is there before the first reverse lookup. A missing key is an empty set (the first boot).
  - **Adding a name:** the server adds a value the first time a session 0 process creates a static name, then saves
    the machine branch at once (the existing save, not the periodic flush). With static names only this is rare,
    about once per service endpoint per install. A crash leaves the old save or the new one.
  - **Bound:** 4096 names. When the set is full, the server first evicts names whose image is gone (below). Only if
    none can be evicted are new names not added, and outward bridging is refused for every name not in the set,
    with one log line: a fail-closed limit, not a silent one.
  - **Removing a name (draft 4):** on Windows a name is free once its owner is gone, so it should be free here too.
    The value's data is the image that created the name: the creating process's main executable, as the server
    knows it, by its Unix path. When a lookup reaches a name whose image no longer exists on disk (an uninstall
    removed it), the server deletes the value, saves, and goes on with the reverse lookup. Some images cannot be
    dropped this way: a shared host (Wine's `svchost.exe`, `services.exe`) or an image that stays installed. Their
    names stay, and an administrator can delete the values.
    - *Why the image and not the service:* Wine's tokens carry no per-service SID (`S-1-5-80-…`), so the server
      cannot tell which service a process runs. Learning of `DeleteService` from the SCM would need a new server
      request, and with it a protocol bump. The image check needs neither. The reviewer accepted it (open point 5).
      The SCM route becomes worth its request when a shared-host (svchost) service creates a static `lrpc` name that
      should become free.
  - **Rejected alternative:** refusing all outward bridging until the SCM's autostart pass ends. It closes the
    restart window but not a service that stops and starts later (demand start, a crash and restart). The set
    covers both.
- **the names B17 keeps per server**: the per-session rpcss endpoints, pid/OXID names, `lsasspirpc`. They serve their
  own server's processes only, as in the forward direction;
- **names of services that session 0's SCM knows**: the endpoints a service's registry entry or `RpcEpRegister`
  named. Optional: if the remembered set covers the cases measured in the lab, this rule is left out.

A user's endpoint refused under this rule is logged once per name.

**Where R1 still differs from Windows:** a name that a session 0 service created, and whose service still exists but
does not serve it now (stopped, demand-start not yet started, or a service that dropped the endpoint). On Windows a
user's program could register that name while it is free. Here it stays session 0's while the image that created
it is installed. The difference is kept, and kept to this case: telling "stopped for now" from "gone for good" is
what the window after session 0's restart needs, and an installed image is the owner that can come back for it. See
"Where this is still stricter than Windows".

### R2. Which session's server answers

With one namespace on Windows, a name exists at most once (W4). Here each user's server may hold the same name: every
logged-on user's Click-to-Run pool is `C2RClientAPI_Server_User16`. Session 0 picks one:

1. **The session the caller launched into.** Session 0 already records each B216 step 2 launch ("launch by process
   02a8 into session 65").
   - **One table (draft 5, the reviewer's C2):** that record is the lookup table, not a second one in `session0.c`.
     B216's `struct x_launch` (`server/session0_xproc.c`) already holds the target session and the launched pid. It
     gains the launching process's id and a list entry. Today it is freed when its process and thread stand-ins are
     closed (`launch_release`), which Click-to-Run may do right after the launch. So the R2 role gets its own
     reference: the record stays on the list until one of the lifetime rules below drops it, and only then is it
     freed.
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
   - **An open takes two steps (draft 5, the reviewer's C3).** First a presence fan-out, `WEX_X_PIPE_WAIT`-style, to
     every linked session (R5's question, which takes nothing). Then one `WEX_X_PIPE_OPEN` to the one holder. Sending
     OPEN to every session would take a listening instance in each, and every holder but one would have to give its
     instance back.
   - **If the count changes between the steps:** the OPEN fails because the holder no longer has the name, or a
     second session created it meanwhile (the OPEN's reply does not show that). The first case answers not found.
     In the second, session 0 connects to the session it asked, which held the name when it was the only holder;
     the next lookup sees two holders and answers not found. Session 0 does not retry inside one open: the next
     poll decides. T3 covers both.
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

### R3. Impersonating a SYSTEM client: the level Windows gives (W3)

Draft 4 follows W3 in both cases, at the owner's word ("we don't want to be more restrictive than Windows if
possible"):

| The user's server | Windows (W3) | Here |
|---|---|---|
| standard user, no SeImpersonatePrivilege | identification | identification |
| elevated administrator, SeImpersonatePrivilege enabled | impersonation | impersonation |

- **Session 0 sends the client's SQOS as asked**, with delegation lowered to impersonation as every local Wine pipe
  does (`token_impersonation_level`), or anonymous when asked. Drafts 1–3 capped it at identification; draft 4 drops
  the cap.
- **The user's server builds the client token** from session 0's description as it builds every token from session
  0: `link_bound_token` in the user's server takes session 0's description for any account, session 0 only (X0
  condition 1). It then applies its local rule, `token_impersonation_level` (`server/token.c`, B147 and B104). That
  rule is already Windows': a server whose primary token holds SeImpersonatePrivilege keeps the client's level. A
  server without it gets identification for another account or a more trusted client. No new level logic is needed
  in either server; the rule that already decides local pipes decides bridged ones.
- **The result:** `RpcImpersonateClient` in Click-to-Run's user pool (limited token) gives an identification token:
  enough for `GetTokenInformation` (who is calling), useless for access. In the elevated pool it gives an
  impersonation token for SYSTEM, as on Windows.
- **Correction found by T4 (2026-12-15).** The local rule was not quite Windows': since B99 (Wine 15703732) it
  capped a client of higher integrity at identification even with SeImpersonatePrivilege enabled, so the elevated
  server got level 1. A three-row probe on the Windows 10 lab VM settled it:
  - an elevated administrator gets level 2 of a SYSTEM client, by `SetThreadToken` and by `ImpersonateNamedPipeClient`
    alike;
  - B99's Low copy of that token gets 1 because lowering the integrity disables SeImpersonatePrivilege (and
    SeDebugPrivilege).

  The fix is Wine `claude/impersonation-privilege-order`: the enabled privilege first, in both paths, and the lowering
  disables the two measured privileges. It is its own commit and gate, and ships before or with B284.

**Nothing a user's server holds turns into SYSTEM in session 0.** If a user's thread impersonates the client token and
opens a session 0 object (a bridged pipe, an X reference), its server describes that token to session 0. Session 0's
`link_bound_token` binds every description from a user's server to that server's own account and session (L1, E6), so
it arrives as the user, or is refused. That is the guarantee, at either level, and T4 checks it.

**Why this is no weaker than Windows.** An elevated administrator can already become SYSTEM on Windows: install or
reconfigure a service, schedule a task as SYSTEM (as W1–W4 did), or take a SYSTEM process's token with
SeDebugPrivilege. Impersonating a SYSTEM client that chose to call its endpoint adds nothing to that. Here the
impersonation token is less than on Windows. It is SYSTEM inside the administrator's own server only: in that
server's access checks, for that session's objects. Its files and processes are still the user's Unix account's, and
session 0 sees the user. The administrator's way to SYSTEM in session 0 stays the SCM (an installed service) through
the consent prompt, as before. A standard user gets identification, so it gains nothing it could use.

The same holds for the client's process id (`GetNamedPipeClientProcessId`). The id comes from session 0's id blocks
(R6), which no user's server has, so it names no process in the user's session. It is reported as is, so the user
pool can log its caller, and as 0 when session 0 has no id to give.

### R4. The wire: an X call from session 0

The forward direction uses requests of the session link (`WEX_SESSION0_PIPE`, `WEX_SESSION0_PIPE_WAIT`) because the
user's server asks. Here session 0 asks, so it becomes an X call on the same link (X0's frames carry both
directions):

- `x_call_fd( peer, WEX_X_PIPE_OPEN, ... )` with the name, the caller's description (`x_describe_caller`), the
  access asked (B164), the SQOS as asked (R3) and session 0's end of a socket pair;
- `WEX_X_PIPE_WAIT` with the name only (a wait checks no access, as in the forward direction and on Windows: W1's deny-SYSTEM pipe).

The user's server accepts the call with **the same function** as session 0's `pipe_bridge_accept`, parameterized by
direction (draft 5, the reviewer's C2), not with a copy whose roles are swapped. B164's narrowed grant, B183's proxy
descriptor, `pipe_client_check` and the sharing check then cannot drift between the two directions. The function
does:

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

Code shared with the forward direction: the accept function, `create_pipe_bridge`, the framing, the drain, B164's
check and B183's proxy descriptor. On the opening side, too, session 0's client end is made by the function that
makes it in `pipe_bridge_open_remote`, parameterized by direction. Only the X call types and the lookup are new.

**Asynchronous and capped.** Both calls are asynchronous X calls (`x_call` / `x_call_fd` return `STATUS_PENDING`;
the `done` function finishes the open or the wait):

- The caller's `FSCTL_PIPE_WAIT` is an async on session 0's side; its open answers busy at once and is taken by the
  next open (draft 6, A1). No session 0 thread blocks.
- The calls count against X0's per-peer in-flight cap (`WEX_X_MAX_INFLIGHT`, 256 per link) and the queued-bytes cap.
  A peer at its cap gets no new call: the open fails with `STATUS_PIPE_NOT_AVAILABLE`, the wait answers "absent".
- **Each call has a reply timeout of 5 s** (a timer per call). When it fires, session 0 completes the caller's async
  as not found (open) or absent (wait). The call is abandoned, so a late reply is dropped and the descriptor it
  carries (session 0's end of the user's socket pair) closed.
- A user's server that never answers therefore costs session 0 one capped call slot for 5 s: never a thread, never
  the link. It is not cut off for being slow. A timed-out open is logged (draft 6).

**Version and stock changes.**

- The session link version goes from 16 to 17 (`WEX_SESSION0_VERSION`, "17: B284, PIPE_OPEN and PIPE_WAIT X calls
  from session 0"). The link accepts only its own version, so session 0's server and the users' servers ship
  together (draft 6).
- The server protocol (`SERVER_PROTOCOL_VERSION`, 1017 on development) does not change: no client request is added.
  The lookup happens inside session 0's server, under the existing open and `FSCTL_PIPE_WAIT` requests. If the
  implementation needs a request after all (none is planned), the bump goes with it.
- `docs/STOCK_CHANGES.md` gets one entry:
  - `server/named_pipe.c`: the reverse lookup in `named_pipe_device_lookup_name` for session 0, the R1 set (a
    machine-registry key, through the registry's existing functions), and `pipe_bridge_accept` and the client-end
    maker parameterized by direction;
  - `server/session0_x.c`: the two X types, the caps and the timeout;
  - `server/session0_xproc.c`: B216's `struct x_launch` gains the launcher's id, a list entry and R2's lifetime
    rules.

  Each stock-file hunk is listed with its reason, as the T5.2 entries are.

### R5. WaitNamedPipe

`FSCTL_PIPE_WAIT` in session 0 for an `lrpc\` name that session 0 does not have and that R1 does not refuse:

- **R2 picks the session**, and session 0 sends `WEX_X_PIPE_WAIT` to that server. Without a launch record, it asks
  every linked session; the answer is "present" only if exactly one has the name.
- **Answer present**: the wait returns success at once.
- **Answer absent**: the wait fails at once with `STATUS_OBJECT_NAME_NOT_FOUND`, as W2 measured on Windows (error 2,
  not a wait for the timeout). Drafts 1–3 let it run to its timeout; draft 4 follows W2. Session 0 asks again on
  each poll; Click-to-Run polls with a 1 ms timeout.
- **Answer present but busy** (the name exists, no instance listens): the wait runs to its timeout, as a local wait
  for a busy pipe does. The user's server reports the change only when asked again (next item).
- **A wait with a longer timeout** is answered when it ends, not when the name appears in the user's server. No
  subscription to a remote server's pipe creation. This is the same limit as the forward direction (B17's "waiting
  for an endpoint that is not listening yet").
- **Cost**: at most one fan-out a second per name: an answer serves the polls of the next second (draft 6, A2).
  T5 measures the poll loop's cost per poll.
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

## Where this is still stricter than Windows (draft 4)

The owner's rule: not more restrictive than Windows where possible. Draft 4 removed three restrictions:
- R3's identification cap: elevated servers now get impersonation.
- R5's absent wait running to its timeout: it now fails at once.
- R1's names that never leave the set: a deleted service's names now leave it.

What remains, each with its reason:

| # | Rule | Windows | Here | Reason |
|---|---|---|---|---|
| S1 | R1: a name that session 0 created and does not serve now | a user may register it while it is free | stays session 0's while its creating image is installed; for a shared host (`svchost.exe`), until an administrator clears it | Separate namespaces need it: after session 0's server restarts, every service is "not serving now", and the set is what stands in for Windows' one namespace. Kept small: an uninstalled image's names leave the set (T8). An image installed on a path users can write lets them free its names by deleting it: the same class as Windows' writable-service-binary hole, not a new one. |
| S2 | R1: the set full (4096 static names, none evictable) | no such state | no outward bridging for names outside the set; logged | Session 0 could no longer tell its new names from a user's, and failing open would let a user catch a service's clients. With static names only and eviction of uninstalled images' names first, it is a fault, not normal running. (Draft 4's unreadable-file state is gone with the file: the set is in the machine registry.) |
| S3 | R2 step 1: the launcher's session lacks the name, another session has it | one namespace: the launched pool's registration fails with 1740 and the service reaches the other holder | not found; the service polls on | On Windows that race breaks the service too (its own pool cannot start). Here the launched pool can still serve, so waiting for it is the better result. Reaching another user's pool would cross users. |
| S4 | R2 step 3: two sessions hold the name, no launch record | cannot happen (one holder) | not found, logged | Windows has no answer to copy. Picking one would be a guess across users. |
| S5 | R6: plain pipes (`ncacn_np`, a program's own pipes) in a user's session | SYSTEM opens them (W2) | not bridged; only `lrpc\` names | No measured program needs it yet. Pipes have their own instance rule (W4, more instances by descriptor), which a pipe bridge must follow. Lifted when a program needs it, under the same R1–R5. |
| S6 | R4: `GetNamedPipeServerProcessId` in session 0 | the server's real pid | 0 | The id is in the user's server's id space and would name a wrong process in session 0. It refuses no access; it only hides a number. |
| S7 | R4/R5: 256 calls in flight per link, 5 s reply timeout | none (local ALPC) | over the cap: not available / absent; after 5 s: not found / absent | A user's server is a separate process that can hang. The caps keep session 0's threads and link safe, and they apply only under load or to a hung server. |
| S8 | R5: a wait on a busy name (exists, no listening instance) | wakes when an instance listens | runs to its timeout; asked again on the next poll | No subscription to a remote server's pipe creation (as B17's forward direction). Callers that poll, Click-to-Run among them, see no difference. |
| S9 | A1 (draft 6): the first open of a reverse `lrpc\` name | opens at once | `ERROR_PIPE_BUSY` once; the open after `WaitNamedPipe` takes the connected end held for it | Wine's server answers an open at once and cannot wait for another server. Busy is a documented answer every pipe client handles (rpcrt4 waits and opens again). The held end goes only to the same process, same name, no more access and the same SQOS; unclaimed, it is closed after 5 s or when the process ends, logged once per name (the orchestrator's conditions 1 and 2, T9). |
| S10 | A2 (draft 6): presence after the name appeared or went | always current | a found answer (one holder or two) serves for up to 1 s; an open of a stale "present" gives not found and the next poll decides. An absent answer is never reused | One fan-out per poll at 1 ms would be 1000 round trips a second per session. Only found answers are reused, so a poll loop sees a new endpoint within two polls (T5). |
| S11 | R6 as built (N1): names beginning with `LRPC` or `OLE_` | a service reaches a user's dynamic endpoints and COM apartments (callbacks to a user's objects) | never bridged, in either direction: no service-to-user COM callbacks, no dynamic endpoints across sessions | The rule is a prefix test (`is_lrpc_pipe_name`), kept narrow on purpose: dynamic names would fill R1's set and are owned by whoever runs first. It is lifted when a measured program needs a callback or a dynamic endpoint across sessions. |

Not stricter, kept for the record: B17's per-server names (per-session rpcss endpoints, pid/OXID names,
`lsasspirpc`) are not bridged outward. On Windows each is one machine-wide object, held by session 0's own service,
so the first-holder rule (R1) gives the same answer.

## Tests (X0 style, tests/session0)

- **T1** (positive): a session 0 SYSTEM program opens and calls a user's `ncalrpc` endpoint, with the default
  descriptor and with the user's own descriptor.
- **T2** (R1): a user's program creates `lrpc\<a session 0 service's name>` while that service is stopped; the
  service's client in session 0 does not reach it. Also a name on the forward list, and a remembered name.
  - The persisted set: restart session 0's server with the service not yet started, while the user's squatting
    program already holds the name. The service's client is not bridged.
  - **Dynamic names (C1):** session 0 programs create and end 5000 dynamic endpoints (`LRPC<pid>.<counter>`); the
    set is unchanged.
  - **Full set:** filled with 4096 static names, a few of them from an image then removed. A new static name evicts
    those first. With none evictable, the set refuses names outside it, with one log line.
  - **Registry:** the set survives a session 0 restart through the machine registry. A standard user cannot read
    the key. An administrator deleting a value frees that name.
- **T3** (R2):
  - **Launch record:** two linked sessions hold the same name. A session 0 program that launched into session B
    reaches B's.
  - **No fall-through:** the launcher's session lacks the name while another session has it. The answer is not
    found.
  - **Stale record:** after session B logs off, B's record is gone.
  - **Lone holder, as on Windows:** a program without a record reaches a lone squatter, exactly as Windows' first
    holder would be reached.
  - **Two holders, no record:** not found, with the log line.
  - **A record that outlives its handles (C2):** the launcher closes the launch's process and thread handles at once.
    Its record still answers R2, and it is dropped when the launcher ends.
  - **The count changes between the steps (C3):** with no record, the lone holder ends its endpoint between the
    fan-out and the OPEN: not found, and the next poll answers not found too. A second session creates the name
    between the two steps: the OPEN reaches the one asked, and the next lookup answers not found (two holders). No
    session but the holder loses a listening instance.
- **T4** (R3): the user's server impersonates the bridged SYSTEM client, in both W3 cases.
  - **A standard user's server** (limited token, no SeImpersonatePrivilege): the level is identification
    (`GetTokenInformation(TokenImpersonationLevel)` 1), for `RpcImpersonateClient` and `ImpersonateNamedPipeClient`.
  - **An elevated administrator's server** (SeImpersonatePrivilege enabled): the level is impersonation (2), and the
    token's user is `S-1-5-18`.
  - **A filtered (UAC split) token (draft 5, the reviewer):** a medium-integrity process of the same administrator,
    served by the same user's server, gets identification. The serving process's token decides, not the account.
    (W3's limited case on the lab VM was this kind of token: the `lab` account is an administrator run with
    `/rl limited`.)
  - **In both cases** a user thread that sets that token and opens a session 0 pipe, or uses an X reference, arrives
    in session 0 as the server's own user and session, or is refused. It never arrives as SYSTEM. In the elevated
    case this is the test that matters.
  - A client that asks for identification or anonymous gets that level in both servers.
  - `GetNamedPipeClientProcessId` is 0 or a session 0 id.
  - The negative case for the corrected order (`dlls/advapi32/tests/security.c` `test_impersonation_cap_pipe`): a
    pipe server whose SeImpersonatePrivilege the integrity lowering disabled gets identification of a client of
    higher integrity, as `SetThreadToken` does (`test_impersonation_cap`).
- **T8** (R1, draft 4): a session 0 test service (its own image) creates `lrpc\X`, which enters the set with that
  image. After the service is stopped, X still refuses a user's endpoint `X`. After the service is deleted and its
  image removed, the next lookup drops X from the set (logged), and the user's endpoint is reached from session 0
  (R2). The machine registry no longer has X after a session 0 restart.
- **T5** (R5): `WaitNamedPipe` from session 0 succeeds once the user's endpoint listens. Before the name exists it
  fails at once with error 2 (W2), even with a long timeout. The 1 ms poll loop costs less than a set per-poll budget, measured under the timing lock.
  Draft 6 (the orchestrator's condition 4): a 1 ms `WaitNamedPipe` loop sees "present" within two polls of the
  endpoint listening.
- **T9** (A1, draft 6): a plain `CreateFile` of a reverse `lrpc\` name, no wait loop: one `ERROR_PIPE_BUSY`, then
  success after `WaitNamedPipe` (64 and 32 bit). An open that is never made again: the held end is closed after 5 s,
  logged once, and the user's one listening instance serves the next client. R1: after the first thread's wait,
  a second thread of the same process on another token (a copy without privileges) opens: busy, a fresh open, not
  the first thread's end; the first thread then connects (`b284_t9_held_end_not_for_another_token`).
- **T4b** (A3, the orchestrator's): two RPC connections to one endpoint back to back, and two at once (64 and 32
  bit): both served, both at identification.
- **T6** (descriptor): a user's endpoint whose descriptor excludes SYSTEM refuses session 0's open with access denied
  (W1's deny-SYSTEM case: `ncalrpc` 5; for the pipe, the wait succeeds and the open fails with 5).
- **T6b** (A3, the orchestrator's): a name gone when the OPEN reaches its session fails the wait with error 2, not a
  successful wait followed by not found. Staged without a race: a launcher's open goes straight to the session it
  launched into (R2), which does not hold the name. Also a name nobody holds, asked without a launch.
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
3. **The identification cap:** dropped in draft 4. R3 follows W3 at the owner's word.
4. **The wire:** X frames.
5. **New in draft 4, for the reviewer:** R1 removes a name when its creating image is gone from disk, with no new
   server request. The other way is for the SCM to tell the server on `DeleteService`, which is exact for services
   in shared hosts but needs a request and a server protocol bump. Draft 4 proposes the image check. **The reviewer
   accepted the image check**; the SCM route waits for a shared-host service with a static name that should become
   free.

Settled since: the owner approved the trust edge (2026-12-15), and W1–W4 are measured. The reviewer accepted
draft 4 after C1–C3, which draft 5 makes. No open points remain.

## The Session 0 reviewer's verdict on draft 4 (2026-12-15)

**Accept, after three changes to the note; then Wine code can start.**
- **Agreed as written:** R3, R4's asynchronous capped X calls, R5 following W2, R6's scope and S1–S8.
- **R3's reasoning holds:** `link_bound_token` is the real guarantee at either level. An elevated administrator
  gains nothing they could not already get through the SCM.

1. **C1 (needed):** keep dynamic endpoint names (`LRPC%08lx.%08lx`) out of the remembered set, or restarts fill it
   to 4096 and S2 turns B284 off. Evict names whose image is gone before refusing. Test 5000 dynamic endpoints.
   Draft 5: R1, T2.
2. **C2 (needed):** one code path per job.
   - The X open's accept is `pipe_bridge_accept` parameterized by direction, not a copy.
   - R2 reuses B216 step 2's launch record with lifetime rules, not a second table.

   Draft 5: R2, R4, T3.
3. **C3 (needed):** R2 step 2's open is a presence fan-out, then OPEN to the one holder. A holder count that changes
   between the two steps gives not found, and the next poll decides. Draft 5: R2, T3.

Also from the review:
- **Recommended:** keep the set in session 0's machine registry instead of a new file (atomic save, existing parser,
  registry through session 0, an ordinary admin action to clear it). Taken in draft 5.
- **Open point 5:** the image check is accepted. S1 gains a line: an image at a user-writable path lets users free
  its names, the same class as Windows' writable-service-binary hole.
- **T4:** add a filtered (UAC split) token; the serving process's token decides, not the account. Done.

## The orchestrator's points for draft 4 (2026-12-15, after the owner's answer)

1. **R3 follows W3.** A user's server that holds SeImpersonatePrivilege (an elevated administrator) gets
   impersonation; a standard user's server gets identification. `link_bound_token` stays the guarantee in session 0.
   Say why that is no weaker than Windows, and make T4 cover both cases. Done: R3, T4.
2. **R1 is written as Windows' first-holder rule**, and where it still differs (a name session 0 once held but no
   longer serves), say so and keep the difference small. Done: R1 (an uninstalled image's names leave the set), T8, S1, open point 5.
3. **Anything else stricter than Windows:** list it with a reason, or remove it. Done: "Where this is still stricter
   than Windows" (S1–S8). R5's absent answer was changed rather than listed.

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
