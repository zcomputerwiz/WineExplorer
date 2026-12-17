<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# Names below HKEY_USERS go where the hive is (routing note)

Status: draft 2, 2026-12-17 (the image results, BSID-3, and their tests). For the Session 0 reviewer; no code before the review. Continues T4a
([SYSTEM_TIER_WORK_ORDERS.md](SYSTEM_TIER_WORK_ORDERS.md)) and answers BSID-2 and BSID-3. Line numbers are Wine `d330d87b`
(batch 1240).

## Summary

While session 0 holds a user's hive, `HKCU` goes to session 0 and `HKU\<own SID>` goes to the user's server, which has
an old copy. The proposal:

1. **First, on its own:** the user's server never saves its old copy once it has handed the hive over. Today it can
   overwrite `user.reg` with that copy and lose the session's `HKCU` changes (measured, below).
2. A name below `HKEY_USERS` is turned into its absolute path, and the existing rule decides where it goes.
3. The server says *which* SID's hive is held, and a process that asked too early can learn it later.
4. The elevation broker sets the machine's values again after the user's, **before** step 2 makes the user's values live.

## What happens now

Two copies of the hive exist: session 0's (current, saved) and the one the user's server loaded at its start.

| Access | Goes to | Why |
|---|---|---|
| `HKCU\...` | session 0 | `RtlOpenCurrentUser` opens the absolute path `\Registry\User\<SID>` |
| `HKU\<own SID>\...` | the old copy | the name is relative to a local handle of `\Registry\User`; `wexkey_target_init` (`wex_regkey.c:681`) looks only at absolute names and at names relative to a session 0 key |
| `HKU\.DEFAULT\...` | the server's copy of the machine hive | the same; `\Registry\User\.Default` as an absolute path goes to session 0 |
| `\Registry\User\<user's SID>` in the broker | the old copy | the prefix is the process token's user (`s0_set_user_prefix`, :264), `S-1-5-18` there |

### Measured: a write through HKU\<SID> loses the session's HKCU changes

wexgpo2, standard user, `s0_hive`'s set-up, 64-bit `reg.exe`, Wine `6ba137d6` (the registry code concerned is the same
in `d330d87b`). The same steps without the `HKU` write are the control.

| | Control | With one `reg add HKU\<own SID>\Software\WexB` |
|---|---|---|
| `HKCU` value read through `HKU\<SID>` | not found | not found |
| `HKU` value read through `HKCU` | - | not found |
| `HKCU` value in `user.reg` after the server's exit | there | **gone** |
| `HKU` value in `user.reg` after the server's exit | - | there |
| `HKCU` value in the next session | there | **gone** |

Cause: `flush_registry` (`registry.c:3439`) first calls `session0_client_exit`, which writes session 0's last save and
clears `hive_link`; it then saves every branch. `save_branch` (:3409) skips the user's branch only while
`session0_user_hive_remote()`, that is `hive_link != NULL`, so it now writes the old copy over the new file if the old
copy is dirty. Any write through `HKU\<SID>` makes it dirty. From the code, the same happens in the middle of a session
when session 0 goes away (`hive_link_event` clears `hive_link`, and the next periodic save runs); not tested.

So after a clean exit the writes of finding (a) are not just lost: they are saved, together with the old copy, over
everything else.

### Confirmed on an image (BSID-3, Integration)

ISO of WE `b58e8e57`, user `wineuser`:

| | Done | Seen |
|---|---|---|
| a | `reg add HKU\<own SID>\Software\WexT` | succeeds and reads back through `HKU\<SID>`; not in `HKCU` or session 0; gone after a new logon. A value written through `HKCU\Environment` survives the logon |
| b | elevated `reg add HKU\.DEFAULT\Software\WexD` | succeeds and reads back in the elevated program; not in session 0; gone after a new logon |
| c | `WEXV` set through `HKCU\Environment` | in session 0 and in the elevated `reg query HKCU\Environment`; the elevated `set WEXV` says it is not defined |

**Case (a) ends differently from the lab run:** on the image the `HKU` value is gone and the `HKCU` value survives; in
the lab it is the other way round. The lab's server ended by itself and ran `flush_registry`. A likely reason is that
the image's server was killed at the logoff (systemd ends the session's processes, as in B273) and never made that last
save, so session 0's earlier save stayed. Not checked. Until it is, take it that the overwriting depends on how the
server ends, not that an image is safe from it.

## Design

### 1. The old copy is never saved (separate change, first)

A flag in `session0.c`, set when `ensure_user_hive` succeeds and never cleared, replaces `hive_link != NULL` in
`save_branch`. Once session 0 has had the hive, its saves are the only ones that write `user.reg`. If session 0 dies, up
to 5 s of changes are lost, as T4a already says; the old copy would not have had them either.

`ensure_user_hive` also saves the local branch, if dirty, before it takes the snapshot of `user.reg`. Non-volatile
changes made here before the hand-over then go with the hive. Volatile keys do not.

This is a few lines, needs no protocol step and fixes a data loss, so it should not wait for the rest.

### 2. From a relative name to the absolute path

In `wexkey_target_init`, for a local (untagged) `RootDirectory`, when the process uses session 0 (`s0_state >= 0`):

- **Filter on the name, no server call:** the first component starts with `S-1-` or is `.Default` (below
  `\Registry\User`), or is `User` or `Machine` (below `\Registry`). Other names take today's path at today's cost.
- **Then ask what the parent is:** `NtQueryKey(KeyNameInformation)` on it, with a small fixed buffer. Only
  `\Registry\User` and `\Registry` count. A longer name, or an error, means another key: local, as now.
- Join the two, and `s0_route_path` decides. If it says session 0, the target is remote with an owned absolute path and
  no remote parent. If it says local, the **original attributes are used unchanged**.

One thing to get right: `NtCreateKey` and `NtOpenKeyEx` pass `attr->RootDirectory` to `wexkey_session0_call`, which
refuses an untagged handle with `STATUS_INVALID_HANDLE`. A remote target made from a local parent must pass no parent
and send the absolute name.

`HKEY_USERS` stays a local handle. So these do not change:

- `RegLoadKey(HKEY_USERS, name)` and `RegUnLoadKey`: the parent and the loaded hive are both local.
- Opening a loaded hive: its name is not the held SID, so it is local. A hive loaded under *another* SID passes the
  filter, costs one query and stays local.
- Enumerating `HKEY_USERS`: the local list, in which the user's SID is present because the old copy is.

A loaded hive named as the held SID would be hidden by the route: `load_registry` merges it into the existing local key.
Proposal: refuse it while the hive is held. What Windows does when the name is already a loaded hive, and with which
status, is still to be measured.

### 3. Which SID, and when it is known

The held hive is always the **server user's** (`ensure_user_hive` compares with `security_server_user_sid()`), but the
reply is a bare flag, and once `hive_link` is set every process gets 1, whatever its user. Proposed reply of
`get_registry_channel` (a `SERVER_PROTOCOL_VERSION` step, now 1017):

- `user_hive`: 0 not yet, 1 held, 2 never in this server's life.
- `VARARG(sid)`: the held hive's SID, when held.

`s0_user_path` then matches two prefixes, each with its `_Classes`: the held SID, and the process token's user as today.
In the broker that adds the user's hive and keeps `S-1-5-18`.

**Learning it later.** A process whose answer was "not yet" asks again, through a small request without a descriptor
(`get_session0_user_hive`, same two fields), when it meets a name below `\Registry\User\S-` that it would keep local.
"Held" and "never" are final, so in practice only a process that connected before the user's first program asks twice.
The request only reports; it never hands the hive over, because session 0 needs the description of a token of that user
and the broker has none.

A key opened locally before that stays local, with the old values, until it is closed. Names relative to `HKEY_USERS`
are right from the next open on, because the parent's path is looked up at each open.

**When "never" applies:**

- `user.reg` is unreadable or not a regular file (`hive_kept_here`, as now).
- Session 0 refuses because another server of the same user has the hive (`STATUS_OBJECT_NAME_COLLISION`). Today this is
  retried at every program start, so a second server can take the hive in mid-life, when its older programs already use
  the local copy. It should keep the decision, as an unreadable `user.reg` does.
- Session 0 not answering stays "not yet".

In both "never" cases everything stays local and is saved locally, as now.

**After a lost channel.** `s0_connect` sets `s0_user_hive` to 0 when the reconnection fails, so `HKCU` silently turns to
the old copy. Once "held" is known it should stay known: the calls then fail as the machine trees' do (T1's rule, no
fallback to the snapshot).

### 4. Not covered

- **`NtSaveKey`** does not work with a session 0 key (a known T1 limit). `reg save HKU\<SID>` gives the old copy today
  and would fail, as `reg save HKCU` already does. A refusal is better than wrong data; making it work is separate.
- **Impersonation.** A channel carries the process's primary token. A SYSTEM process of the session that impersonates
  the user would open `HKU\<SID>` as SYSTEM, where the local server checks the impersonated token today. The user has
  full access to the hive anyway, except the policy trees. Nothing found does this; the T1 limit now reaches one more
  hive.
- **`RegNotifyChangeKeyValue(HKEY_USERS, subtree)`** sees local changes only, as now. A watch on `HKU\<SID>` itself
  works, because that key is then session 0's.
- **Other accounts' hives** that session 0 holds are still not visible in a session (T4a's open point).

## Security: the user's variables in the elevated block

`CreateEnvironmentBlock` adds `HKU\<SID>\Environment` and `\Volatile Environment` after the machine's values and protects
only `SystemRoot` and `SystemDrive` (`userenv_main.c:169`). The limited user can write both keys. So B260's hole is
still open by another way: a `ProgramFiles` in `HKCU\Environment` reaches the elevated program from the next start of
the user's server on. With step 2 it would reach it at once.

### What Windows does

Measured 2026-12-17 in the Windows 10 lab VM, administrator with UAC consent. Markers were put in one key at a time, and
the block was the same as before after they were removed. The 64-bit and 32-bit `CreateEnvironmentBlock` agree.

| Variable set by the user | `CreateEnvironmentBlock` | Elevated `cmd /c set` |
|---|---|---|
| `SystemRoot`, `SystemDrive`, `windir` | the user's | **the machine's** |
| `ComSpec`, `ProgramFiles`, `ProgramFiles(x86)`, `ProgramW6432`, `CommonProgramFiles` and its two variants, `ProgramData`, `ALLUSERSPROFILE`, `PUBLIC` | the user's | the user's |
| `PATHEXT`, `PSModulePath`, `OS`, `COMPUTERNAME`, `NUMBER_OF_PROCESSORS`, `DriverData` | the user's | the user's |
| `TEMP`, and any new name | the user's | the user's |
| `Path` | added to the machine's | added to the machine's |
| `USERNAME`, `USERDOMAIN` | not changed | not changed |
| `USERPROFILE`, `APPDATA`, `LOCALAPPDATA` | only from `Volatile Environment` | only from `Volatile Environment` |

So Windows takes back three names for an elevated process and leaves the rest to the user. The function itself protects
none.

### Decision proposed

**The broker sets the machine's values again after building the user's block**, for:

- `SystemRoot`, `SystemDrive`, `windir`: as Windows;
- `ComSpec`, `ProgramFiles`, `ProgramFiles(x86)`, `ProgramW6432`, `CommonProgramFiles`, `CommonProgramFiles(x86)`,
  `CommonProgramW6432`, `ProgramData`, `ALLUSERSPROFILE`: the reviewer's list, stricter than Windows. They name places
  only an administrator writes, and B260 meant to keep them out of the user's hands. A program that needs a user's own
  value for one of these in an elevated process is hard to imagine.

Not on the list: `TEMP`, `TMP` and `Path` (the user's on Windows too; the machine's part of `Path` comes first), and
`PATHEXT` and `PSModulePath`, where a user's own value is legitimate (question 2).

**How.** The values come from `CreateEnvironmentBlock(&block, NULL, FALSE)`: the machine's values with `.Default`'s
variables, which only an administrator can write. A name that block lacks is removed from the user's. One helper, used
by the launch in `main.c` and by the block in `standard.c`.

**Why in the broker and not in `userenv`.** The function lets the user's values through on Windows, and programs that
build a block for an ordinary process expect that. The broker is where the privilege changes. `userenv`'s skip of
`SystemRoot` and `SystemDrive` stays.

**Order.** This goes in before step 2 or with it, never after.

## Effect on the findings

| Finding | After the change |
|---|---|
| BSID-2: the elevated block lacks the `Volatile Environment` values | the broker reads them from session 0. `USERNAME` comes with them, if wineboot has run |
| (a) writes through `HKU\<own SID>` | go to session 0 and are saved; step 1 ends the overwriting |
| (b) elevated writes to `HKU\.DEFAULT` (`generalp.c:1119`, `:1224`) | go to session 0. A limited program is refused there by the key's descriptor |
| (c) `HKCU\Environment` in the elevated block is old | live, with the broker's list applied |

## Work and tests

In this order, each its own commit:

1. Server: the old copy is never saved; a local save before the snapshot. Suite, `s0_hive`: the table above as a test
   (an `HKCU` value survives a write through `HKU\<SID>`), and session 0 stopped in mid-session.
2. Broker: the machine's values after the user's. Suite, `c4_elevated`: the user sets each listed name in
   `HKCU\Environment`, and the elevated `set` shows the machine's; `TEMP` and a new name show the user's.
3. Protocol, server and `ntdll`: the SID, the three states, the later question, the routing. Suite, at both widths:
   - BSID-3 a: `HKU\<own SID>` and `HKCU` read each other's writes, session 0 has both, and both are in `user.reg`
     after the exit and in the next session;
   - BSID-3 b: an elevated write to `HKU\.DEFAULT` is in session 0's hive and in the next session, and a limited one is
     refused;
   - BSID-3 c: a variable set through `HKCU\Environment` is in the next elevated `set`, without a new logon;
   - the machine-variable test of commit 2 again, now that the user's values are live;
   - the elevated block has the `Volatile Environment` values;
   - a broker that connects before the user's first program sees them afterwards;
   - `RegLoadKey` below `HKEY_USERS`, under a plain name and under another SID: load, write, read, unload;
   - a second server of the same user stays local for its whole life, and its changes are saved as now.
   Module tests: `ntdll:reg`, `advapi32:registry`, `userenv`. Cost: `reg query HKU\...` and a program start, before and
   after.
4. Image: BSID-3's three cases as Integration ran them, each also after a new logon; case (a) after a logoff and after a
   clean end of the server; an elevated `set` with a user's `ProgramFiles` and `ComSpec`; and intl.cpl's "apply to the default user".

## Questions for the reviewer

1. May step 1 ship alone, in the next batch? It is recommended: it is a data loss in today's builds.
2. `PATHEXT` and `PSModulePath`: leave them to the user, as Windows does (proposed), or take them back too?
3. Is "the process token's user", next to the held SID, still wanted? For `S-1-5-18` in a user's session it means session
   0's own `HKU\S-1-5-18`, but only once the user's hive is held; before that it is the local one. Proposed: keep today's
   behaviour here and treat it as its own item.
4. Is the refusal to load a hive over the held SID wanted now, or is a note enough?
