# A service starts a process in a user's session (B216 step 2): design note, draft 2

Status: draft 2, 2026-11-30, accepted by the Session 0 reviewer with A1. **No code**: whether the trust edge (session 0 starting a
process in a user's session) is built at all is the owner's decision, which the orchestrator has asked for. Draft 1
(a3bca307) and the review are at the end.

## The case

Office Click-to-Run's service runs in session 0. When it cannot reach the installation source (B215: the source is
in the user's home, which session 0's account cannot read), it starts its own process in the logged-on user's
context, which reads the source with the user's rights. On Windows the service does `WTSEnumerateSessionsW` (the
active "Console" session), `WTSQueryUserToken(session)` and `CreateProcessAsUserW` with that token; the C2R lab's run
3 traced the first two (docs/KNOWN_BUGS.md B216). Its log names two contexts it wants there:

- **context 1, the user** ("Failed to spawn process", context 1, then "IdentityContext::ImpersonateAsLoggedOnUser"):
  the source-reading process; this note is for it;
- **context 2, the elevated user** (`C2R::SpawnProcessElevated` "Failed to spawn an elevated process from user
  session", 1245): its elevated process pool. That needs the user's linked full token in the user's session without
  consent. **Out of scope here**: draft 2 never hands out a full token (see "Why it is a small edge"); B218 records
  what Click-to-Run does without it (it falls back to a system process, which then loses the pool's single-instance
  mutex to the setup's own elevated worker).

Steps 0 and 1 are done (Wine `claude/c2r-wts-1169`): in session 0, `WTSQueryUserToken` gives `ERROR_NO_TOKEN` (1008)
instead of the caller's own (SYSTEM's) token, and `WTSEnumerateSessionsW` lists the linked sessions with seat0's
active one as "Console". Step 2 is what makes the context-1 fallback work.

## Why it is a small edge

Session 0 can already put code into every user's logon: HKLM `Run` keys, services, scheduled tasks for a group. This
adds immediacy (a process now, in a running session), not reach. It does not let session 0 read the user's files
itself (that stays closed, B215: the service's own file I/O stays its Linux account's), and it never gives a full
(elevated) token: elevation goes only through the consent path.

## Design

### 1. Who may ask

- Only a caller in session 0 whose token holds **SeTcbPrivilege** gets a user token from `WTSQueryUserToken`; others
  get 1314 (`ERROR_PRIVILEGE_NOT_HELD`), as on Windows. Services running as LocalSystem have it (the system role);
  a service with its own account does not.
- `CreateProcessAsUserW` with that token also needs **SeAssignPrimaryTokenPrivilege**, as on Windows. Without it:
  1314.

### 2. The token

- `WTSQueryUserToken(session)` returns the user's **limited** (filtered) token, as Windows does for a UAC
  administrator: the token the user's explorer runs with, never the linked full token. `TokenLinkedToken` on it
  gives an identification-level token only, never a primary one (that is what context 2 would need).
- It is a **session 0 token bound to that session's link** (the `link_bound_token()` pattern,
  docs/SESSION0_CROSS_SERVER.md): account and session id from the link. No new kind of token.
- **Its contents come from session 0's own account data** (the account, its groups, administrator groups deny-only,
  medium integrity), never from the user's server's description of the token. Otherwise a user's server could claim
  Administrators and give itself administrator rights in session 0 through any service that impersonates it.
- **Impersonation is allowed.** Click-to-Run impersonates the logged-on user itself
  (`IdentityContext::ImpersonateAsLoggedOnUser`), so refusing it would break the path this note is for. A TCB
  service impersonating a limited user's token in session 0 gets no more than it already has: session 0's objects
  see a medium-integrity user with deny-only administrator groups, and the file system still sees the service's own
  Linux account (B215 stays closed: an open of the source while impersonating still gets 5).
- **No request from session 0 to session N is ever authorized by an impersonated token.** `WEX_X_LAUNCH` (below) is
  the only operation that acts in the user's server on session 0's behalf; it is authorized by the TCB and
  assign-primary checks in session 0 and the account check on the user's side, never by "the caller is the user".
- To trace in the lab before the code: whether Click-to-Run opens the source while impersonating; if it does, that
  open gets 5 and it must then go on to spawn.

### 3. The launch: on the user's side

- `CreateProcessAsUserW` in session 0 with a token bound to session N does not create the process in session 0.
  It sends a **launch request** to session N over session 0's attested link: image path, command line, the
  `STARTUPINFO` subset (show state; desktop `WinSta0\Default` only), creation flags (`CREATE_UNICODE_ENVIRONMENT`,
  `CREATE_NO_WINDOW`, `CREATE_NEW_CONSOLE`, `CREATE_SUSPENDED`, `CREATE_BREAKAWAY_FROM_JOB`; everything else refused),
  the requested environment and working directory **as hints**.
- **Who runs it: `services.exe` in the user's server** (the review's choice). It is resident for the session's life,
  it is the session's own system process, it is already where session 0's orders go over the link
  (`session0_send_order`), and the user cannot swap it out more easily than any of their own processes. A
  `wexelevate` instance in the user's server (draft 1's choice) would itself have to be started by something already
  running there, so it needs `services.exe` anyway.
- **One launch path at the source level.** `launch_prep`'s environment and working-directory builders (sanitized
  Windows and Unix environment, the profile's variables, the working directory checked without following links,
  real-uid changes refused) move into a small shared static library, used by `services.exe` and by the broker. Only
  those pure builders leave the lab gating (`WEXELEVATE_E1S18`); the E1-S18 consent and credential parts stay gated.
  That is a smaller decision than ungating the broker.
- The start: suspended, the handles set up (below), then resumed unless the service asked for `CREATE_SUSPENDED`.
- The user's side accepts the request kind **"service launch for this session's own user, not elevated"** only:
  - over session 0's attested link (the user's server knows session 0 by the link it made), never from a pipe or a
    local caller;
  - for the session's own user (the token's account must be the session's account);
  - with the limited token (no elevation, no other account).
- The link carries it as a new X op, `WEX_X_LAUNCH` (session link version 15 as built), with the reply: status, process id,
  thread id.

### 4. Paths

The service names files as session 0 sees them (the machine prefix); the user's prefix maps `C:` to its own
`drive_c`. A user prefix links `windows`, `Program Files`, `Program Files (x86)`, `ProgramData` and `Public` to the
machine root (docs/PREFIX_SPLIT.md, S2), so a path under those is the same file on both sides. So:

- the **image** must resolve, in session 0, to a file under one of those shared trees (after following links in
  session 0); otherwise the launch is refused with 2 (`ERROR_FILE_NOT_FOUND`). The user's side opens the same
  Windows path and checks that it is the same file (device and inode, sent with the request); otherwise 2;
- the **working directory**: a shared tree, or the user's own profile directory when the service asks for none or for
  `C:\Windows\System32`; any other directory is replaced by the user's profile directory (logged);
- **paths inside the command line** are passed as they are: the program in the user's session resolves them in its
  own prefix, as a process started by the user would. The audit record keeps the command line (shortened, below), so
  a mismatch shows there.

### 5. Caps

Per calling process in session 0: at most 4 launches pending and 30 per minute; past that, 1450
(`ERROR_NO_SYSTEM_RESOURCES`). Per target session: 16 pending. Each cap logs once at half and at the limit, as the X
caps do (C2 in docs/SESSION0_CROSS_SERVER.md).

### 6. Handles back to the service

- The process id and thread id, and a **process handle limited to `SYNCHRONIZE` and
  `PROCESS_QUERY_LIMITED_INFORMATION`**, as a remote waitable through X1's holder (a stand-in in session 0, the
  process object in the user's server). Waiting and `GetExitCodeProcess` work; `TerminateProcess`, memory access
  and the other rights do not (5).
- The **thread handle is a stand-in with `SYNCHRONIZE`** (not NULL: programs close `pi.hThread` unconditionally).
  With `CREATE_SUSPENDED` it also allows `ResumeThread`, forwarded once to the user's side, and nothing else. Many
  services start suspended to put the process into a job first; a job across servers is not supported (X6's deferred
  list), so `AssignProcessToJobObject` on the stand-in gives 5 and the launch goes on without the job. Click-to-Run's
  own creation flags are to trace before the code; if it needs more than this, it comes back to the review.

### 7. Audit

Every launch, accepted or refused, goes to the journal and to the Event Log under **our own source** (a WineExplorer
session 0 source with documented event IDs, not "Service Control Manager": it keeps the clean room, and an
administrator reading SCM events is not misled). The record: the service's identity (image, service name, token
user), the target session and user, the image path in full, the **command line shortened to 256 characters**
(command lines can carry secrets), the result.

### 8. Restarts and races

- Session 0 restarts while a launch is pending: a request whose link died before the process was resumed is
  cancelled on the user's side (the suspended process is ended). The service is gone anyway.
- **A1, an orphaned suspended process.** A service that asked for `CREATE_SUSPENDED`, got 5 from
  `AssignProcessToJobObject` and closed its handles without resuming would leave the process suspended in the user's
  session for good (it cannot terminate it either). Rule: when every session 0 stand-in of a launched process is
  closed while it is still suspended (never resumed), the user's side ends it. The returned process handle does not
  get `PROCESS_TERMINATE` (kept as small as section 6 says).
- The user logs off while a launch is pending: 1245 (`ERROR_NOT_LOGGED_ON`).
- The session's link goes away between `WTSQueryUserToken` and `CreateProcessAsUserW`: the bound token's session has
  no link any more, 1008.

## Tests (suite section `s0_userlaunch`, and the lab)

- Positive, in the C2R lab: the source back in the user's home (no `/srv/ODT`); the install gets past B215 (expected:
  B215 closes) and stops at B217 (licensing) as before. If Click-to-Run does not take that path, the exact case comes
  back to the review for something narrow, never a general file proxy.
- Suite, 64 and 32 bits:
  - a LocalSystem probe in session 0 gets the linked user's token: its user, session id, "limited" elevation type,
    medium integrity, administrator groups deny-only (from session 0's account data);
  - it impersonates the token: `GetUserName` gives the user; opening a file in the user's home still gives 5;
  - it starts a probe in the user's session, which reports its own session, user, integrity and that it is not
    elevated, and writes into the user's home (it runs as the user's uid);
  - the service waits for it and reads its exit code; `TerminateProcess` gives 5; closing `pi.hThread` works;
  - `CREATE_SUSPENDED` then `ResumeThread` on the stand-in;
  - an image outside the shared trees: 2; a working directory outside them: the profile directory, logged;
  - a caller without SeTcbPrivilege: 1314; with TCB but without SeAssignPrimaryTokenPrivilege: 1314;
  - no linked session, or a session id that is not linked: 1008;
  - the user's side refuses a launch request that did not come over session 0's link (a local caller: 5);
  - the caps: the fifth pending launch and the 31st in a minute give 1450, logged at half;
  - the audit entries (journal and Event Log), the command line shortened;
  - session 0 restarting while a launch is pending: no process left suspended in the user's session;
  - A1: started suspended, the job refused (5), the handles closed without a resume: the process is gone.

## Implementation notes (2026-11-30, from mapping the code before building)

Where the code differs from what draft 2 assumed; the design's intent is unchanged:

- **The token is a new builder.** `link_bound_token()` makes a token from the user's server's description and
  `link_policy` keeps an administrator's described contents (`token_apply_link_policy`). Condition (i) needs a token
  built from session 0's records alone: the SID from `accounts_own_sid`, the groups from `accounts_own_domain`, the
  link policy applied as for a limited administrator (BUILTIN aliases other than Users and Guests deny-only, standard
  privileges, medium integrity, elevation type limited for an administrator), the session id, then
  `token_set_link_bound`. A new server function, `token_create_session_user` (token.c), used only by the
  `WTSQueryUserToken` request.
- **`services.exe` gets a queue; orders do not reach it.** `session0_send_order` ends in the user's wineserver, which
  answers itself (`session_order`); nothing hands work to a user-mode process. The user's server gets a small queue:
  `WEX_X_LAUNCH` arriving over session 0's link is queued in the user's server, and `services.exe` (forward mode, a
  thread started only when the server uses session 0) waits on a new request, `get_session_launch`, that only the
  session's own `services.exe` may make (checked by the server: its image and its being the first services.exe of
  the server). It answers with `set_session_launch_result` (process id, thread id, status), which the server turns
  into the X reply. Still one process, the session's own system process, as the review chose.
- **The privilege checks are on held privileges.** `token_has_privilege` looks at enabled ones; SYSTEM's
  `SeAssignPrimaryTokenPrivilege` is held but not enabled. The two checks use `token_find_privilege(..., FALSE)`
  (held), and they apply whether or not elevation is enforced (the stock `token_check_assign_primary` passes anything
  when it is not).
- **The redirect is at `new_process`.** In session 0, a `new_process` request whose token is link-bound to another
  session does not create a process: it starts the X launch and answers `STATUS_PENDING` with a call handle; ntdll
  waits on it and fetches the result (the X3 open pattern, `x_open_remote_process`). The process stand-in is X3's
  `x_rproc`, built from the launch reply instead of an open by pid, with its rights forced to `SYNCHRONIZE |
  PROCESS_QUERY_LIMITED_INFORMATION`; the other operations on it give 5 instead of X3's `STATUS_NOT_SUPPORTED`.
- **The thread stand-in is new**, modelled on `x_rproc`; `resume_thread` on it forwards one `WEX_X_RESUME`;
  `assign_job` on the process stand-in gives 5.
- **The environment is the user's, never the service's (a deviation from the shared builders; accepted by the
  review, 2026-11-30).** `services.exe` builds it with `CreateEnvironmentBlock` from the session user's own logon
  token, in the user's own server, from the user's own profile. A service's `lpEnvironment` is ignored: the user's
  block is always used (Windows would hand a caller that passes none its own environment, so this is stricter).
  Nothing of the service's environment passes on this path, so there is nothing to sanitise, and `launch_prep`
  stays as it is: no shared `launch_env.c`, no change to its lab gating. The working directory and image rules are
  in `programs/services/launch.c`. The block normally has the profile variables from the user's Volatile
  Environment: with HKEY_USERS routing (step 3) `HKU\<SID>` is read where the user's hive is, in session 0 (checked
  on B221 and step 3 merged: the block had all six). Without step 3 the user's services.exe does not see that key, and
  of the six the block has USERPROFILE (from ProfileList) and USERNAME (when LookupAccountSid names the account) at
  most. `env_add_profile` is the fallback: it adds each one the block lacks (USERNAME, USERPROFILE, APPDATA, LOCALAPPDATA, and
  HOMEDRIVE with HOMEPATH as a pair, only when both are missing), from the block's own USERPROFILE when it has one (a profile registered in ProfileList,
  B221), else from the profiles directory and the session user's name.
- **The thread stand-in carries exactly one resume.** Wine's kernelbase creates every process suspended and calls
  `NtResumeThread` itself unless the caller asked for `CREATE_SUSPENDED`; that call is the one `WEX_LAUNCH_RESUME`
  for ordinary callers, and the caller's first `ResumeThread` is it for a `CREATE_SUSPENDED` caller. Any further
  `ResumeThread` on the stand-in gives 5.
- **The audit source is new.** No session 0 component writes Event Log entries yet. The source
  "WineExplorer Session 0" is registered in `wine.inf` with its message file and documented IDs in
  `wevtsvc_msg.mc`; the journal gets the same record through the server's `session0:` log lines.

- **The child's view comes from the user's server (the review, 2026-11-30, after the first runs).** The session's
  `services.exe` runs with the machine root's view: it was started over the system-role connection, so its
  `WINEPREFIX` (`/var/lib/wexsys-*/machine`) and its whole Unix environment belong to that start, and a child inherits
  its parent's Unix environment. A launched program would have seen the machine root's `C:` and the launcher's
  `HOME`, display and session bus. So `services.exe` starts a launch with `NtCreateUserProcess` and the process
  attribute `WEX_PS_ATTRIBUTE_LAUNCH_ID`; ntdll sends `WEX_LAUNCH_SESSION_CHILD` with the id in `new_process`; the
  server accepts it only from the registered launcher (C1) and only for a launch it took, and answers with the
  child's Unix environment: `WINEPREFIX` = the user server's own prefix, and an allowlist of the server's own
  variables (the user's first program started it): `HOME`, `USER`, `LOGNAME`, `XDG_RUNTIME_DIR`,
  `WAYLAND_DISPLAY`, `DISPLAY`, `XAUTHORITY`, `DBUS_SESSION_BUS_ADDRESS`, `LANG`, `LANGUAGE`, `LC_*`, `PATH`. ntdll
  builds the child's environment from it; of its own only Wine's loader variables pass. No caller-supplied prefix:
  nothing to verify, nothing to forge; without the flag nothing changes. The working directory is passed in the
  user's view (kernelbase would check it in the launcher's: the first runs' 267) and checked on disk through the user
  server's prefix (`Z:` + prefix + `drive_c`; links inside the user's own prefix are followed, which only decides
  whether the check passes: the child resolves it as the user anyway).
- **Not this change: the session's other services.** The services the session's `services.exe` starts (T5.4's
  session services) also run with the machine root's view. That is the system role's existing design; this launch
  path is for session 0's launches only and is not a template for them without a design of their own.

The review of these notes (2026-11-30) accepted them, with four points settled in the code:

- **C1, which process collects launches.** Not an image name or "the first caller" (every process of the user's
  server has the user's uid): a mark the server records about the session's service manager. The mark used is
  named in the code and in STOCK_CHANGES when it is built.
- **C2, nothing collects.** A queued launch that no `services.exe` takes within 30 s fails with 1053
  (`ERROR_SERVICE_REQUEST_TIMEOUT`); the per-session limit of 16 pending applies to this queue.
- **C3, each side builds tokens from its own data.** The process `services.exe` starts gets its token from the user's
  server: the session's own logon token, filtered as the user's explorer has it, with the user server's logon SID (so
  it can open its window station and desktop); never groups from session 0. Test row: the launched probe's groups
  equal those of a process the user starts.
- **C4, the held-privilege checks** (`SeTcbPrivilege`, `SeAssignPrimaryTokenPrivilege`, held rather than enabled; not
  measured on Windows, the closest black-box behaviour) apply only on the new path, to tokens bound to a session;
  the stock `token_check_assign_primary` stays as it is for local tokens.
- The wine.inf entry and the message IDs of the new source are listed in STOCK_CHANGES; a cancel before the resume
  aborts the launch on the user's side; closing the thread stand-in counts for A1 as closing the process one does.

## The implementation's review (2026-11-30)

The reviewer's R1 to R5 are built as written; the notes N1 to N5 are answered here and in the Wine commit:

- **R1** the child's environment: a launch whose allowlisted environment does not fit fails (STATUS_BUFFER_TOO_SMALL)
  instead of being cut at 8 KB; ntdll accepts up to 32 KB.
- **R2** ntdll builds the child's Unix environment in the parent, before `fork`; the child only assigns `environ`.
- **R3** the launch entry records the process its launcher created; `set_session_launch_result` accepts only that
  process, still suspended and the launcher's child. A launch that times out or whose services.exe went away ends
  its suspended child.
- **R4** the audit of section 7 is in. Not from the session's service manager: advapi32's `ReportEvent` is still a
  stub (the Event Log's L2 client is not built), and neither it nor the caller is the one to write its own audit.
  Session 0's server keeps each launch's outcome in a ring of numbered records (at most 64, the oldest dropped; its
  log keeps every line); session 0's EventLog service reads them (`get_session_launch_audit`: SYSTEM with
  SeTcbPrivilege in session 0 only) and, at most a second later, writes them to the System log (the launch token's
  user as the record's SID) under the source **"WineExplorer Session 0"**, event **9100** (started) or **9101**
  (refused). Inserts: %1 the caller's process in session 0, %2 the session, %3 the user, %4 the image, %5 the
  command line (at most 256 characters), %6 the result. The server's log line stays.
- **A2** (the re-review): reading never removes a record, so the service that made a launch (it holds SeTcb too)
  cannot take its own records away before the Event Log writes them. The reader asks for the first record numbered
  above its own cursor; a gap in the numbers (the ring dropped records it never read) is written as **9102** with the
  count, so a loss is never silent. After a restart of the EventLog service its cursor starts at the oldest record
  the ring keeps: records may then be written twice, never lost. When session 0 restarts, its server's numbers start
  again at 1, and the EventLog service (a process of session 0) restarts with it and with a fresh cursor, so a stale
  cursor never hides new records.
- **R5** the prefix given to services.exe comes from the user server's own config directory, not its environment.
- **N1** standard handles (`STARTF_USESTDHANDLES`, inherited handles) are refused with STATUS_NOT_SUPPORTED: session
  0's handles mean nothing in the user's server and there is no handle broker.
- **N2** the launch token must be `WTSQueryUserToken`'s, unchanged: copies with privileges or groups removed
  (restricted, filtered) and any other modified token give 5; a restriction cannot yet be carried faithfully to the
  user's server, so it is refused rather than widened. **Any change is refused (N2b)**, not only reductions: a new
  security descriptor, a default DACL, even `TokenSessionId` set to the same session give a new modified id and 5,
  although the user's side would ignore those changes. A compatibility risk only; if Click-to-Run or another program
  trips it, the refusal narrows to real reductions (groups or privileges removed, restricting SIDs, a lower
  integrity, a `TokenSessionId` other than the session's).
- **N3** `SetTokenInformation(TokenSessionId)` on a copy of a session 0 token gives a token that still belongs to
  session 0's server: `CreateProcessAsUser` with it runs the program in session 0's server, as SYSTEM with the machine
  prefix, and the process is a process of session 0 (its session comes from its server, not from the token's field;
  Windows would put it in session N). Nothing crosses: only `WTSQueryUserToken`'s token does. Suite row
  `ul_sessionid_copy_runs_in_session0`.
- **N4** the image check compares device as well as file index and size.
- **N5** the cap table: pending slots are never reused for another caller; a full table refuses (1450), no eviction.

## Draft 2's review (2026-11-30)

Accepted, with A1 (added in section 8, with its test row). Ready for the owner's decision; no code before it.
Context 2 stays out of scope; a possible follow-up ("a launch elevated on the strength of an existing consented
process of that user") is recorded on B218.

## Draft 1 and its review (2026-11-30)

| Point | Draft 2 |
|---|---|
| Q2: (b) needs something already running to start it; take (a), share only the pure builders | `services.exe` in the user's server; `launch_prep`'s environment and directory builders into a shared static library, the rest stays gated |
| Q1: do not refuse impersonation (Click-to-Run impersonates itself); state conditions (i) contents from session 0's account data, (ii) no request authorized by an impersonated token | Allowed, with both conditions; trace whether the source is opened while impersonating |
| Path translation missing | Section 4: image and working directory only from the shared machine trees, checked on both sides |
| Caps missing | Section 5 |
| Q3: a `SYNCHRONIZE` stand-in, not NULL; trace the creation flags; `ResumeThread` only if needed | Stand-in; `CREATE_SUSPENDED` with `ResumeThread` only; jobs refused (5) |
| Q4: our own Event Log source; the command line shortened | Section 7 |
| (new) Click-to-Run's context 2 wants an elevated process in the user's session | Out of scope: no full token; B218 |
