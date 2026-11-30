# A service starts a process in a user's session (B216 step 2): design note, draft 1

Status: draft 1, 2026-11-30, for the Session 0 reviewer. **No code before the review**; the new trust edge (session 0
starting a process in a user's session) is the owner's decision, which the orchestrator has asked for.

## The case

Office Click-to-Run's service runs in session 0. When it cannot reach the installation source (B215: the source is
in the user's home, which session 0's account cannot read), it starts its own process in the logged-on user's
context, which reads the source with the user's rights. On Windows the service does
`WTSEnumerateSessionsW` (the active "Console" session), `WTSQueryUserToken(session)` and `CreateProcessAsUserW` with
that token (traced in the C2R lab, run 3: `WTSEnumerateSessionsW` then `WTSQueryUserToken`, docs/KNOWN_BUGS.md B216).

Steps 0 and 1 are done: in session 0, `WTSQueryUserToken` gives `ERROR_NO_TOKEN` (1008) instead of the caller's own
(SYSTEM's) token, and `WTSEnumerateSessionsW` lists the linked sessions with seat0's active one as "Console". Step 2
is what makes the fallback work.

## Why it is a small edge

Session 0 can already put code into every user's logon: HKLM `Run` keys, services, scheduled tasks for a group. This
adds immediacy (a process now, in a running session), not reach. It does not let session 0 read the user's files
itself (that stays closed, B215), and it never gives a full (elevated) token: elevation goes only through the
consent path.

## Design

### 1. Who may ask

- Only a caller in session 0 whose token holds **SeTcbPrivilege** gets a user token from `WTSQueryUserToken`; others
  get 1314 (`ERROR_PRIVILEGE_NOT_HELD`), as on Windows. Services running as LocalSystem have it (the system role);
  a service with its own account does not.
- `CreateProcessAsUserW` with that token also needs **SeAssignPrimaryTokenPrivilege** (or the token being a
  restricted version of the caller's, which it is not), as on Windows. Without it: 1314.

### 2. The token

- `WTSQueryUserToken(session)` returns the user's **limited** (filtered) token, as Windows does for a UAC
  administrator: the token the user's explorer runs with, never the linked full token.
- It is represented as a **session 0 token bound to that session's link** (the H3 / X0 `link_bound_token()` pattern,
  docs/SESSION0_CROSS_SERVER.md): account and session id from the link, impersonation level primary, groups and
  integrity as the session's logon token. No new kind of token: what is new is only that session 0 builds one for a
  linked session on request of a TCB caller.
- The token is only good for two things in session 0: querying it (`GetTokenInformation`: user, groups, session id,
  elevation type "limited") and passing it to `CreateProcessAsUserW`. Impersonating it in session 0 is refused, and
  so is `DuplicateTokenEx` to an impersonation token: session 0 must not act as the user in its own server, where the user's rights mean nothing to Linux and
  everything to session 0's objects. (Open question 1.)

### 3. The launch: on the user's side

- `CreateProcessAsUserW` in session 0 with a token bound to session N does not create the process in session 0.
  It sends a **launch request** to session N over session 0's attested link: image path, command line, the
  `STARTUPINFO` subset (show state, desktop name `WinSta0\Default` only), creation flags (`CREATE_SUSPENDED`,
  `CREATE_UNICODE_ENVIRONMENT`, `CREATE_NO_WINDOW`, `CREATE_NEW_CONSOLE`; everything else refused) and the requested
  environment and working directory **as hints**.
- On the user's side the process is started **by the user's uid, in the user's own server**, by the broker's
  existing launch path, not by a new agent:
  - the environment and working directory are built by `launch_prep` (sanitized Windows and Unix environment, the
    profile's variables, a working directory inside the user's own prefix, real-uid changes refused);
  - the start is `create_process_suspended` (suspended, then resumed once the handles are in place).
- A new request kind, **"service launch for this session's own user, not elevated"**, is accepted only:
  - over session 0's attested link (the user's server knows session 0 by the link it made, H3), never from a pipe
    or a local caller;
  - for the session's own user (the token's account must be the session's account);
  - with the limited token (no elevation, no other account).
- **Who runs it on the user's side.** A server does not create processes; a process in it does. Today
  `launch_prep` and the E1-S18 broker code are a lab unit (`WEXELEVATE_E1S18`, empty in a shipping build), and the
  shipping broker (`wexelevate`, a LocalSystem service) runs in session 0 and starts elevated processes there.
  Choices, for the review (open question 2):
  - **(a)** the user session's own service manager (`services.exe` in the user's server, which already forwards to
    session 0, F1) takes the launch order and runs the launch code in-process: no new process, but it puts the
    launch code into `services.exe`;
  - **(b)** the user session's broker instance: the same `wexelevate` image started in the user's server for this
    request kind only (no consent, no elevation code paths), so the launch code stays in one image;
  - **(c)** the session's shell host (`wexhost` in explorer): always running while the user is logged on, but it
    is the user's own process and the request would then be checked by code the user controls.
  Draft 1 proposes **(b)**: one launch path in one image, as the review asked, and the user's side of the check
  runs in a process the user cannot inject into more easily than any of their own (the same as (a)).
- The link carries the request as a new X op (`WEX_X_LAUNCH`, session link version 13) with the reply: status,
  process id, thread id.

### 4. Handles back to the service

- The service gets the process id and thread id, and a **process handle limited to `SYNCHRONIZE` and
  `PROCESS_QUERY_LIMITED_INFORMATION`**, as a remote waitable through X1's holder (a stand-in in session 0, the
  process object in the user's server). Waiting and `GetExitCodeProcess` work; `TerminateProcess`, memory access
  and thread handles do not.
- The thread handle in `PROCESS_INFORMATION` is a stand-in with `SYNCHRONIZE` only, or NULL if Click-to-Run accepts
  that (to measure, open question 3).
- `CREATE_SUSPENDED` from the service would need a thread handle with `THREAD_SUSPEND_RESUME` to resume it, which
  the service does not get. Draft 1 refuses `CREATE_SUSPENDED` from a service until a program needs it (Click-to-Run's
  spawn flags: to trace).

### 5. Audit

Every launch, accepted or refused, goes to the journal and to the Event Log (System, source "Service Control
Manager" or our own source, open question 4): the service's identity (image, service name, token user), the target
session and user, the image and command line, the result.

### 6. Restarts and races

- Session 0 restarts while a launch is pending: the user's side finishes or abandons it by its own rules (a request
  whose link died before the process was resumed is cancelled: the suspended process is terminated). The service is
  gone anyway.
- The user logs off while a launch is pending: the request fails with 1245 (`ERROR_NOT_LOGGED_ON`).
- The session's link goes away between `WTSQueryUserToken` and `CreateProcessAsUserW`: the bound token's session no
  longer has a link, and `CreateProcessAsUserW` gives 1008.

## Tests (suite section, and the lab)

- Positive: Click-to-Run's own path in the C2R lab: the source back in the user's home (no `/srv/ODT`), the install
  gets past B215 (expected: B215 closes) and stops at B217 (licensing) as before.
- Suite (`s0_wts` or a new `s0_userlaunch`), 64 and 32 bits:
  - a LocalSystem probe in session 0 gets the linked user's token: its user, session id and "limited" elevation type;
  - it starts a probe in the user's session; that probe reports its own session, user, integrity (medium) and that
    it is not elevated, and writes into the user's home (proof it runs as the user's uid);
  - the service waits for it and reads its exit code; `TerminateProcess` on the returned handle gives 5;
  - a session 0 caller without SeTcbPrivilege: 1314; with TCB but without SeAssignPrimaryTokenPrivilege: 1314 from
    `CreateProcessAsUserW`;
  - no linked session (or a session id that is not linked): 1008;
  - the user's side refuses a launch request that did not come over session 0's link (a local caller of the request
    kind gets 5);
  - impersonating the returned token in session 0 is refused;
  - session 0 restarting while a launch is pending: no process left suspended in the user's session.

## Open questions for the review

1. Refuse impersonation of the user's token in session 0 entirely, or allow `SecurityIdentification` only (enough
   for `GetTokenInformation`, never for access)?
2. The user-side executor: (a) `services.exe`, (b) a `wexelevate` instance in the user's server, (c) `wexhost`.
   Draft 1 proposes (b). (b) and (a) both need `launch_prep` out of the lab gating, a decision of its own.
3. The thread handle: a `SYNCHRONIZE` stand-in or NULL? `CREATE_SUSPENDED` refused until needed?
4. The Event Log source for the audit entry.
