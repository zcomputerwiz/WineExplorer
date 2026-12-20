<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# The elevation switch: one source, fixed for a server's life (B84, B115 design note)

Status: built, 2026-12-01 (the owner chose the defaults: act like Windows). Wine `claude/b84-b115-elevation-switch`
(efa57f69), WineExplorer `claude/b84-b115-design`; suite section `reg_elev_switch`. The note below is the design as
reviewed. Code references are to the
1171 pin (Wine 02a65bd0); batch 1172 (a9bbe92e) changes none of these files.

## The switch today

`HKLM\Software\Wine\Elevation`, value `Helper`, turns elevation enforcement and, in a launcher-started server, the
system role on. It is unset when the key or the value is missing or the string is empty. Any other state counts as set
(fail closed). Its readers do not share one source:

| Reader | Where | Source | When |
|---|---|---|---|
| `elevation_helper_unset()` / `elevation_enforced()` | `server/registry.c`, `server/security.h` | the server's own tree | every call (about 25 callers: tokens, registry checks, process creation, pipes) |
| `system_role_enabled()` | `server/sysrun.c` | `sysrun_active && elevation_enforced()` | every call (process creation, main image, `sysrun_process_is_system`, desktops) |
| `is_elevation_helper_unset()` | `dlls/ntdll/loader.c` | `NtOpenKey`, which ntdll routes to session 0 on a session 0 machine | once per process, at load: an image that needs elevation is elevated silently when the switch is unset |
| `elevation_enforced()` | `src/programs/wexappx/wexappx.c` | `RegOpenKeyExW`, routed to session 0 | once per install |
| `elevation_helper_unset()` | `dlls/advapi32/security.c` | `RegOpenKeyExW` | each `CreateProcessWithTokenW` |
| `msi_elevation_helper_unset()` | `dlls/msi/custom.c` | `RegOpenKeyExW` | per-machine install through the broker, linked-token elevation |
| `is_elevation_required()` | `dlls/kernelbase/process.c` | `RegOpenKeyExW` | each `CreateProcess` of an image that needs elevation |
| `get_elevation_helper()` | `dlls/shell32/shlexec.c` | `RegOpenKeyExW` | each "runas" |
| `access_checks_enforced()` | `programs/services/rpc.c` | `RegOpenKeyExW` | each SCM client request; **fails open**: any open error but "not found" also returns "not enforced" |
| `needs_elevation_for_all_users()` | `programs/taskmgr/procpage.c` | `RegGetValueW` | Task Manager's "all users" control; fails open on a read error (UI only) |

The user-mode readers were found by a Qwen inventory of the Wine tree (2026-12-01) and checked by hand. Only the
advapi32 test writes the value in the Wine tree; setup scripts and tests outside it write it too (see below).

Which tree a server reads:

- **Session 0** (`wineserver --session0`, `session0_server`) holds the machine hives and reads its live value.
  systemd starts it directly (`installer/systemd/wex-session0.service`), not through the setgid launcher, so
  `sysrun_init` finds the real and saved groups equal and `sysrun_active` stays 0. It has no system role; the switch
  controls its token and registry checks.
- **A user's server** (launcher-started, `sysrun_active`, `session0_client`) loads `system.reg` of the machine root
  once in `init_registry` and never reads it again. R4c (Wine 4720cf25) made session 0 the only writer, so that copy
  is the file as session 0 last saved it.
- **A plain prefix** (no launcher, no session 0) has one server and reads its own live value. Stock Wine has no
  switch.

## The faults

- **B84:** in a user's server the server reads its copy (fixed at its start), while ntdll and wexappx read session 0's
  live value. When the value changes after the user's server started, the two disagree. The bad direction:
  - session 0 says unset: ntdll elevates a program that asks for it with no consent;
  - the user's server still says set: it filters tokens and refuses the writes of limited tokens.

  The machine is half on, half off.
- **B115:** a server that does read a live value can see it change while it runs. The system role then flips for
  processes already running:
  - off to on: a child created while off kept the system group (`sysrun_process_created` returns first), and that
    Unix process keeps the group for good;
  - on to off: `sysrun_process_is_system` turns false for running services, and new elevated programs get unfiltered
    tokens.

  A latch at the end of `init_registry` (Wine faa81a3e) was removed in batch 1137 (dc397d29). The reason given was a
  server whose prefix gets the value after it started (a new prefix), which would keep the role off for its life.

Today the value changes at run time in these places:

- `setup-machine-root.sh` on an update of a machine that predates enforcement (B81 path, `S0_CLIENT=1`: `reg add`
  through session 0);
- the AD guest tests (`installer/tests/ad/machine-guest.sh`, `join-guest.sh`, `join-ps-guest.sh`: `reg add` and
  `reg delete` through session 0, with the user's session running or logged on again);
- any administrator with `regedit`.

## Decision proposed: the switch is a boot setting

Windows reads its equivalent (`EnableLUA`) at boot: a change asks for a restart. WineExplorer does the same: **on a
session 0 machine every server takes session 0's value, fixed when session 0 starts, and keeps it for its life; a
user's server whose session 0 comes back with another value ends.** A change takes effect when session 0 restarts
(the machine's boot), and for a user at the next logon after that.

Plain prefixes (no launcher, no session 0) keep reading their live value, as today. Their token and registry checks
can therefore still change while the server runs. That is deliberate: they have no system role (`sysrun_active` is
0) and no second server to disagree with, and the token tests change the value in a running prefix.

### 1. Session 0 fixes its value at its start

At the end of `init_registry`, when `session0_server` is set, `elevation_helper_unset()` stores what it reads in a
static. From then on it returns that value and ignores the live tree. `regedit` still shows and changes the value,
and the change applies from the next start, as on Windows.

This runs before `main_loop`. Session 0 creates its listener earlier (in `session0_init`), but it dispatches no
request until the main loop, so no user's server can register before the value is fixed. Since BXSRV-18 (1) it also
records the value (`session0.elevation`) and tells systemd it is ready only then (`session0_switch_fixed`).

### 2. A user's server takes session 0's value when it registers

- The answer to `WEX_SESSION0_SESSION_ID` carries the policy: `struct wex_session0_reply` gets a `flags` field
  (bit 0 set means enforced), and `WEX_SESSION0_VERSION` goes up by one.
  - Every reply grows by 4 bytes. Both sides come from the same build.
  - `struct wex_session0_hive_save` must grow with it (a second reserved field). `hive_link_receive` reads a save
    frame into a reply buffer and drops any frame whose size differs (`n != sizeof(reply)`). A larger reply with an
    unchanged save frame would silently drop every user hive save. A
    `C_ASSERT( sizeof(struct wex_session0_hive_save) == sizeof(struct wex_session0_reply) )` in
    `wex_session0.h` keeps them equal. These are the only two uses: `wex_session0_reply` appears only in
    `server/session0.c`. `scripts/lab/system-tier-t1.sh` reads only the version number.
  - Session 0 already refuses any other version (`hdr->version != WEX_SESSION0_VERSION`, `server/session0.c`).
  - A launcher-started server that cannot register does not start (`session0_init`).

  So a mixed update is refused as it is today, and no "no answer" fallback is needed. There is no separate request,
  and no extra round trip or timeout.
- **Encoding:** session 0 sets `flags` to 0 in every reply and to `WEX_SESSION0_ELEVATION_ENFORCED` (bit 0) or 0
  in a successful `SESSION_ID` reply. The user's server treats a reply with any other bit set as a failed
  registration: a launcher-started server does not start, and a relink counts as a mismatch. No bit pattern reads
  as "not enforced" except an exact 0.
- **A server that never registered** (a development server, `sysrun_active` 0, whose first `request_session_id`
  failed and which runs on with `session0_client` set) got no policy. It reads its live value for its whole life, as
  a plain prefix does. It never adopts a policy later, even if it links afterwards. The policy comes only with the
  first registration, and the server keeps a `policy_from_session0` flag for that. It has no system role, so this is
  the plain-prefix case with a session link.
- `request_session_id` stores the flag in `session0_init`, before `init_registry` runs. In a user's server,
  `elevation_helper_unset()` returns it and never reads its own copy. `init_registry` does not set or overwrite it
  (only `session0_server` fixes it there).
- **Relink** (session 0 restarted while the user's server runs): `request_session_id( default_session_id )`
  compares the new reply's flag with the one this server keeps.
  - If it differs, the relink fails, and the server ends its session: it logs
    `wineserver: session 0 restarted with elevation <on|off>; this session ran with <off|on> and ends`, then calls
    `shutdown_master_socket()` (`server/process.c`, what `wineserver -k` does). It schedules no further relink.
  - Today a failed relink only calls `schedule_relink` again (backing off up to a minute). The mismatch is a new,
    final case next to it, told apart by a distinct return from `request_session_id`.
  - A server never changes its value (B115).
  - While its link is down the user's server has no session 0 at all; the mismatch is found at the relink, before
    the link is used. The server then kills its processes at once (`shutdown_master_socket` → `kill_all_processes`)
    and exits once they are gone. The shutdown is not instant, but no request of the user's session reaches the new
    session 0 under the old policy (B84 across a restart). Ending the session costs the user's unsaved work. It happens only when an
    administrator changes the switch and session 0 restarts, which on Windows is a reboot.
- **BXSRV-18: the sessions end through root as session 0 comes back.** The relink check alone left the old value in
  force until a user's server linked again: from session 0's exit until the relink, seconds with the socket watch, but
  for ever while session 0 answered without linking.
  - Step 3: a server that session 0 refuses (an answer without an id, other than "busy") for about 60 s ends as on a
    mismatch (`SESSION0_RELINK_BOUND`, `relink` in `server/session0.c`).
  - Step 1: session 0 records the value it fixed in `session0.elevation` in its directory, next to `session0.ids`
    ("VALUE PID STARTTIME": "0" or "1", its pid and its start time in clock ticks after boot; mode 0644), and sends
    `READY=1` only after that (it used to send it when the socket listened, before the registry was loaded; the
    service's `TimeoutStartSec` is 10 minutes, since the load now counts). Root's step `wex-session0-switch`
    (`scripts/wex-session0-switch.sh`, the first `ExecStartPre=-` after the socket check of
    `wex-session0-services.service`, which runs after every start of session 0; capped at 60 s, each `loginctl` call at
    5 s) compares it with the value root applied last (`/run/wineexplorer/session0-elevation`; at boot no session runs
    yet). It records the new value first, then, on a change, ends every launcher-started wineserver (effective or
    saved group the system group) of an account other than root and session 0's that started before this session 0's
    process:
    - in a graphical session of the server's own user, the session, with `loginctl terminate-session`, as Log Off
      does, so that no desktop stays frozen. Graphical: logind `Type` x11, wayland or mir; or a type that is not set
      ("unspecified", or no answer within 5 s, as with xrdp-sesman or some autologin setups) with a seat or a display
      manager's PAM service (lightdm, gdm, sddm, xrdp-sesman and their autologin services). The session's `User` must
      be the server's uid: a cgroup is inherited, so another account's server started from someone's terminal with
      `sudo -u` or `su` sits in that someone's session, which must not end (each property is asked in its own call);
    - in any other session (ssh, also with X forwarding; a tty; another account's session) or in none, only the server
      (SIGTERM, SIGKILL after 10 s): the session itself is not the switch's business;
    - each pid is checked again (start time and owner) just before it is signalled, as one session's end can take
      several servers with it.
    A server that started after session 0 took the new value and stays. A logon that was still waiting for session 0
    while it was down (B291's 30 s) has an older server and is ended too. Session 0 cannot do this itself: its
    account must not signal other accounts' processes and stays below Linux root.
  - The relink mismatch exit stays as the backstop, also for a server the step missed (it records the new value before
    it ends anything, so a step killed halfway does not end sessions again at the next ordinary restart). Root's step
    trusts session 0's record only as far as session 0 is trusted anyway: read from one bounded open, it must be
    session 0's own regular file and name this session 0 process. Any other record (missing, a link, malformed, an
    earlier run's) ends nothing and removes root's applied value, so that the next run acts on nothing either. The
    directory is the machine root, root and the system group, mode 2775 (as the suite's checks show it): another
    member of the system group (a launcher-started server keeps it as its saved group) can remove or replace the
    record, but a replacement is not session 0's own file and is refused, so the worst it can do is make the step end
    nothing, which leaves the relink check. A
    session 0 that writes a false change can end the users' sessions, which it could already do by refusing their
    relinks. The step's test hooks (`WEX_*` paths, a fake `loginctl`) come from its caller's environment, which
    systemd and sudo's `env_reset` keep clean; it honours a path hook only when it is absolute, no link, root's own
    and not writable by group or others (with its directories), and ignores it with a message otherwise.

### 3. ntdll and wexappx ask their own server

- A new server request `get_elevation_policy` (reply: `enforced`), answered from `elevation_enforced()`.
  `is_elevation_helper_unset()` in `dlls/ntdll/loader.c` calls it instead of reading the key. If the request
  fails, ntdll treats the switch as set (never a silent elevation). That makes ntdll agree
  with its server whatever the registry says, and no registry rename or deletion can make ntdll elevate silently.
- Every user-mode reader in the table uses the same answer, through a Wine-private ntdll export
  (`__wine_elevation_enforced`, one line around the request): advapi32, msi, kernelbase, shell32, services,
  taskmgr and wexappx.
  - Their seven copies of the "unset" rule go away.
  - The fail-open reads in services and taskmgr go with them.
  - The services one is worth fixing on its own before the design lands. It is a two-line change: "not found"
    means unset, any other open error means enforced.
- **Plain prefixes are unchanged:** their server is not fixed (it is not session 0 and got no policy from session 0)
  and answers from its live tree. That is what ntdll reads today, so `test_token_security_regressions.cpp`, which sets
  every state of the value in a running prefix, still works.

### 4. B115's per-process record is not needed

The row suggested recording, with each process, the role it was created under. The role exists only in
`sysrun_active` servers, and every one of them is a user's server on a session 0 machine (it does not start without
session 0). Each one fixes the value in `session0_init`, before `init_registry` and before it creates any process.
A process and its server can therefore never have been under different values, so no record is kept.

The B115 latch problem (a new prefix gets its value after its server started) does not come back:

- a user's server takes session 0's value, not its prefix's;
- session 0's machine root gets the value before session 0 first starts (setup appends it to the file while no
  server runs);
- the suite (`test_sysrun_server.sh`) and `wexdev.sh` append it to `system.reg` before they start session 0.

### 5. Setup and tests

- `setup-machine-root.sh`, update path: it sets the value through session 0 as now, then restarts session 0 (as the
  B81 path already does once). Otherwise it prints that the change takes effect after the next restart.
- The AD guest tests that turn enforcement on for one part, then off again, restart `wex-session0` after each change
  and log the user on again. `machine-guest.sh` already logs on again. `join-guest.sh` and `join-ps-guest.sh` keep
  the user's session and need a new logon (`host_step logon`). Better still: the image turns enforcement on at
  install, as every installed machine has had it since 2026-11-23, so these tests need no switching.
- New suite rows (section `c_elev_switch`, session 0 machine):
  - `elev_switch_fixed_in_session0`: set the value through session 0 while it runs; a limited token's HKLM write is
    still refused, and an image that needs elevation is still not elevated silently.
  - `elev_switch_ntdll_agrees_with_server`: delete the value through session 0; `get_elevation_policy` in a running
    user's session still says enforced, and the needs-elevation image goes to the consent dialog, not silent
    elevation.
  - `elev_switch_after_restart`: after a restart of session 0 and a new logon, the new value applies.
  - `elev_switch_relink_ends`: restart session 0 with the value changed while a user's server runs; the user's
    server logs the difference and ends. With the value unchanged it relinks as today.

## Changes to stock Wine (for STOCK_CHANGES)

- `server/protocol.def`: `get_elevation_policy` (one request; protocol version bump).
- `server/registry.c`: the fixed value in `elevation_helper_unset()`.
- `server/session0.c`, `include/wine/wex_session0.h`: the policy flag in the registration reply, the version
  bump, and the relink check.
- `dlls/ntdll/loader.c`: `is_elevation_helper_unset()` asks the server.
- `dlls/ntdll`: the `__wine_elevation_enforced` export.
- `dlls/advapi32`, `dlls/msi`, `dlls/kernelbase`, `dlls/shell32`, `programs/services`, `programs/taskmgr`: call
  the export instead of reading the key.

None of this goes upstream: upstream has no switch.

## Not chosen

- **Session 0 refuses writes to the key at run time** (the value cannot change, so every reader agrees without a
  protocol change). Rejected because renaming or deleting `Software\Wine` or `Software` would still change what a
  live reader sees, and a guard on every ancestor is fragile. It also hides an ordinary configuration value from
  `regedit`.
- **Session 0 pushes changes to user servers over the session link, one way (off to on only)**, as the B115 row
  suggested. Rejected because a process created while off keeps the system group in its Unix process, and nothing
  can take that group away from outside. A clean off-to-on change needs new processes, which is what a restart gives.
- **A fixed value in every server from its own tree, without asking session 0.** Rejected because a user's server
  started after a run-time change would read the new value from the saved file while session 0 kept the old one, so
  B84 would come back.

## Review (Codex, 2026-12-01, first draft)

The first draft was rejected with two blockers; both are taken into this version:

- **Blocker 1:** a relink with a different policy kept the old value and only logged it, so session 0 and the user's
  server disagreed. Now the relink fails and the session ends.
- **Blocker 2:** a separate request with a fallback to "enforced" could never be reached, because session 0 refuses
  other versions before any request. Now the policy rides on the registration reply, and mixed versions are refused
  as today.

Should-fixes taken:

- Plain prefixes are named as the one place that stays live.
- ntdll treats a failed request as enforced.
- The value is fixed before `main_loop`.
- Why session 0's `sysrun_active` is 0 is now stated.
- The per-process record argument now rests on every `sysrun_active` server fixing its value before it creates a
  process.

Round 2 (code inlined: Codex's shell failed) accepted it with changes, all taken:

- The relink mismatch returns a distinct result from `request_session_id`, closes the new socket and schedules no
  retry.
- The shutdown is not instant; the note now says what is guaranteed.
- The `flags` encoding and its validation are defined.
- A development server that never registered reads its live value for life.

Growing both frame structures together keeps every shown send and receive the same size.

Still open from the review was whether every user-mode reader had been found. A Qwen inventory of the Wine tree found
six more, now in the table above.

## Open questions for the Orchestrator

1. Is "a change takes effect at the next restart of session 0" acceptable? Windows asks for a reboot for `EnableLUA`.
2. Should the AD guest images turn enforcement on at install instead of switching it during the test?
3. A relink with a different value ends the user's session (proposed). The alternative is to refuse the relink and
   keep the session without session 0 until the user logs off. That keeps the user's work, but the machine registry
   fails meanwhile.
