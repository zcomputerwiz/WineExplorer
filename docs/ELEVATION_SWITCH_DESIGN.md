<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# The elevation switch: one source, fixed for a server's life (B84, B115 design note)

Status: design draft, 2026-12-01, for the Orchestrator's decision. Nothing is built yet. Code references are to the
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

Which tree a server reads:

- **Session 0** (`wineserver --session0`, `session0_server`) holds the machine hives and reads its live value.
  Its `sysrun_active` is 0, so it has no system role; the switch controls its token and registry checks.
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

Windows reads its equivalent (`EnableLUA`) at boot: a change asks for a restart. WineExplorer does the same: **each
server fixes the switch once and keeps it for its life, and on a session 0 machine every server takes session 0's
value.** A change takes effect when session 0 restarts (the machine's boot), and for a user when the user logs on
again after that.

### 1. Session 0 fixes its value at its start

At the end of `init_registry`, when `session0_server` is set, `elevation_helper_unset()` stores what it reads in a
static. From then on it returns that value and ignores the live tree. `regedit` still shows and changes the value,
and the change applies from the next start, as on Windows.

### 2. A user's server takes session 0's value at registration

- After `WEX_SESSION0_SESSION_ID` in `session0_init`, a user's server sends one new request,
  `WEX_SESSION0_ELEVATION`. Session 0 answers with its fixed value in `value` (bit 0 set means enforced). The
  request and reply structures are unchanged, so no new layout is needed; `WEX_SESSION0_VERSION` goes up by one.
- The user's server stores the answer before `init_registry` runs. `elevation_helper_unset()` returns it and never
  reads its own copy.
- No answer, a refusal or an older session 0: the user's server takes "enforced". `sysrun_active` servers already
  refuse to start without session 0, so this only covers a mixed update.
- **Relink** (session 0 restarted while the user's server runs): the server asks again. If the answer differs, it
  logs `wineserver: session 0 now has elevation <on|off>; this session keeps <..> until the user logs on again` and
  keeps its own value. It never changes within its life (B115).

### 3. ntdll and wexappx ask their own server

- A new server request `get_elevation_policy` (reply: `enforced`), answered from `elevation_enforced()`.
  `is_elevation_helper_unset()` in `dlls/ntdll/loader.c` calls it instead of reading the key. That makes ntdll agree
  with its server whatever the registry says, and no registry rename or deletion can make ntdll elevate silently.
- wexappx and any other user-mode reader that must agree with the server use the same answer, through a Wine-private
  ntdll export (`__wine_elevation_enforced`, one line around the request).
- **Plain prefixes are unchanged:** their server is not fixed (neither `session0_server` nor `session0_client`) and
  answers from its live tree. That is what ntdll reads today, so `test_token_security_regressions.cpp`, which sets
  every state of the value in a running prefix, still works.

### 4. B115's per-process record is not needed

The row suggested recording, with each process, the role it was created under. Once no server can see the value
change, the role cannot differ between a process and its server, so no record is kept.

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
  - `elev_switch_relink_keeps`: restart session 0 with the value changed while a user's server runs; the user's
    server logs the difference and keeps its value.

## Changes to stock Wine (for STOCK_CHANGES)

- `server/protocol.def`: `get_elevation_policy` (one request; protocol version bump).
- `server/registry.c`: the fixed value in `elevation_helper_unset()`.
- `server/session0.c`, `include/wine/wex_session0.h`: the WineExplorer link request.
- `dlls/ntdll/loader.c`: `is_elevation_helper_unset()` asks the server.
- `dlls/ntdll`: the `__wine_elevation_enforced` export.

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

## Open questions for the Orchestrator

1. Is "a change takes effect at the next restart of session 0" acceptable? Windows asks for a reboot for `EnableLUA`.
2. Should the AD guest images turn enforcement on at install instead of switching it during the test?
3. A relink with a different value: should the user's server only log it (proposed), or end the session? Ending the
   session is closer to a Windows reboot but loses the user's work.
