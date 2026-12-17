<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# Names below HKEY_USERS go where the hive is (routing note)

Status: 2026-12-17. Reviewed in three rounds; steps 1 and 2 are approved for a batch, step 3 is written (branch
`claude/hku-routing` here and in Wine) and its diff goes to the reviewer before its batch. Where it differs from the
design below, "Step 3 as built" says so. Continues T4a ([SYSTEM_TIER_WORK_ORDERS.md](SYSTEM_TIER_WORK_ORDERS.md)) and answers BSID-2,
BSID-3 and B302. Line numbers are Wine `d330d87b` (batch 1240).

The steps, as the review numbers them: **step 1**, the old copy is never saved; **step 2**, the broker's variables;
**step 3**, the routing with its protocol change.

## Summary

While session 0 holds a user's hive, `HKCU` goes to session 0 and `HKU\<own SID>` goes to the user's server, which has
an old copy. The proposal:

1. **Step 1, first:** the user's server never saves its old copy once it has handed the hive over. Until then it can
   overwrite `user.reg` with that copy and lose the session's `HKCU` changes (measured, below).
2. **Step 2:** the elevation broker sets the machine's values again after the user's. It must not come after step 3,
   which makes the user's values live.
3. **Step 3:** a name below `HKEY_USERS` is turned into its absolute path, and the existing rule decides where it goes.
   The server says *which* SID's hive is held, and a process that asked too early can learn it later.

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

In that run of (a) the `HKCU` value survived, unlike in the lab: the server was killed at the logoff and never made its
last save. Integration then let the server end by itself (BSID-3 d: `HKCU\Software\WexC` and
`HKU\<own SID>\Software\WexU` written, `wineboot --shutdown`): `user.reg` had `WexU` and not `WexC`, as in the lab.

## Design

### Step 1: the old copy is never saved

A flag in `session0.c`, set when the hive is handed over and never cleared, replaces `hive_link != NULL` in
`save_branch`, which every save of the branch goes through (periodic, exit, SIGTERM, `RegFlushKey`). Once session 0 has
had the hive, its saves are the only ones that write `user.reg`. If session 0 dies, up to 5 s of changes are lost, as
T4a already says.

Before the **first** hand-over the local branch is saved, if dirty, so that changes made here go with the hive. If that
fails, the hive is not handed over and the next program tries again. After the first hand-over the local branch is the
old copy and is not saved, and an unreadable `user.reg` no longer makes the server keep the hive.

What stays until step 3: writes through `HKU\<SID>` are always lost, and so are `HKCU` writes made while session 0 is
away.

### Step 3a: from a relative name to the absolute path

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

A hive loaded under the held SID is hidden by the route: `load_registry` merges it into the old copy. After step 1 that
can no longer reach `user.reg`, so this is only noted, not refused.

### Step 3b: which SID, and when it is known

The held hive is always the **server user's** (`ensure_user_hive` compares with `security_server_user_sid()`), but the
reply is a bare flag, and once the hive is held every process gets 1, whatever its user. Proposed reply of
`get_registry_channel` (a `SERVER_PROTOCOL_VERSION` step, now 1017):

- `user_hive`: 0 not yet, 1 held, 2 never in this server's life.
- `VARARG(sid)`: the held hive's SID, when held.

`s0_user_path` then matches two prefixes, each with its `_Classes`:

| Prefix | Active when |
|---|---|
| the held SID | the process knows it is held, from the first answer or a later one |
| the process token's user | the **first** answer was "held", as today |

**A late answer adds only the held SID (R2).** Otherwise learning it would also move `S-1-5-18` in the broker from the
local registry to session 0 in mid-life. For a program of the server's own user the two are the same SID. That
`S-1-5-18` depends on when a process connects is today's behaviour and its own item.

**"Never" applies when:**

- `user.reg` is unreadable or not a regular file before the first hand-over (`hive_kept_here`);
- session 0 refuses because another server of the same user has the hive (`STATUS_OBJECT_NAME_COLLISION`). Today this is
  retried at every program start, so a second server can take the hive in mid-life, when its older programs already use
  the local copy. It should keep the decision.

Everything then stays local and is saved locally, as now. Session 0 not answering, and a failed save before the
hand-over, stay "not yet".

**After a lost channel.** `s0_connect` sets `s0_user_hive` to 0 when the reconnection fails, so `HKCU` silently turns to
the old copy. Once "held" is known it should stay known: the calls then fail as the machine trees' do (T1's rule, no
fallback to the snapshot).

### Step 3c: a process whose first answer was "not yet" (R1)

There are two kinds: a program of the server's own user that met a busy session 0 (a logon, B26), and a process of
another SID, such as the broker, that connected before the user's first program. The first kind is the worse one. Its
first answer comes with its first `HKLM` access, and kernelbase then caches the `HKEY_CURRENT_USER` handle
(`create_special_root_hkey`). Everything below that handle is relative to a local key, so the program would stay on the
old copy until it ends. What it writes *before* the hand-over is kept by step 1's save; what it writes afterwards is
lost.

**Ask again: `get_session0_user_hive`.** It has the same two reply fields and no descriptor. For a caller of the server's
own user the server tries the hand-over, as `get_registry_channel` does, because the caller's token is the one to
describe. For any other caller it only reports.

An attempt can block the user's server for 2 s (`link_request`). The server therefore remembers when the last attempt
failed and answers "not yet" at once for the next second, however many programs ask.

**When a process asks again:**

1. **Before the first `HKCU` open settles.** A program of the server's own user that is about to open a path of its own
   hive locally for the first time asks again, every 250 ms for at most 5 s, until the answer is "held" or "never". This
   is once per process, and only after a "not yet". Nothing is cached yet, so success means no local handle at all.
2. **Later**, at a name below `\Registry\User\S-` that would stay local: once, without waiting.

The 5 s are a proposal: a program start at a logon already waits for session 0's machine registry, and 5 s is the
silence that B113's test makes the server's exit survive.

**Names below an old local handle.** A process that has ever had "not yet" asks for the path of **every** local parent
(`NtQueryKey(KeyNameInformation)`, with a buffer that grows), not only of `\Registry\User` and `\Registry`. A name at or
below `\Registry\User\<held SID>` or its `_Classes` then goes to session 0, including an empty name, which opens the
parent again. All other processes pay nothing. The query needs no access right on the parent (`enum_key` with index -1).

**What is still not covered:** values set or read directly on a handle opened before the hand-over, and notifications on
it. They use the old copy until it is closed. Point 1 is there to make such handles rare.

### Not covered

- **`NtSaveKey`** does not work with a session 0 key (a known T1 limit). `reg save HKU\<SID>` gives the old copy today
  and would fail, as `reg save HKCU` already does. A refusal is better than wrong data; making it work is separate.
- **Impersonation.** A channel carries the process's primary token. A SYSTEM process of the session that impersonates
  the user would open `HKU\<SID>` as SYSTEM, where the local server checks the impersonated token today. The user has
  full access to the hive anyway, except the policy trees. Nothing found does this; the T1 limit now reaches one more
  hive.
- **`RegNotifyChangeKeyValue(HKEY_USERS, subtree)`** sees local changes only, as now. A watch on `HKU\<SID>` itself
  works, because that key is then session 0's.
- **Other accounts' hives** that session 0 holds are still not visible in a session (T4a's open point).

## ProfileList (B302)

`ProfileList` is one of the keys that stay in each session's own server (`WEX_SESSION_MACHINE_KEYS`,
`wex_session0.h:497`). That server has the copy of its start, so a profile registered later is not seen. Nothing is
overwritten: those copies are `HIVE_MACHINE_COPY`, which `save_branch` never writes. Step 1 stays with the user's branch.

**Proposed: take `ProfileList` off the list**, so that the whole key is session 0's. This is its own commit, after step 3.

- **Only ntdll's routing uses the list now** (`wex_regkey.c:136`). The server's use went with the merge of a shared
  hive file (R4).
- **Nothing in it is per session.** `ProfilesDirectory`, `ProgramData`, `Default` and `Public` are the machine's, and
  the entry of each SID is the same in every session of that account.
- **Routing only `ProfileList\S-1-...` is the weaker choice.** An enumeration of `ProfileList` would still show the old
  entries, and a name relative to a local `ProfileList` handle (`wineboot.c:1793`) would need step 3c's query.

What changes for those who write it:

| Writer | After the change |
|---|---|
| `wex-register-profiles.sh` (B221), through session 0 | seen at once in every session |
| wineboot, `ProfileList\<own SID>` (`wineboot.c:1790`) | a limited user is refused, and wineboot ignores it. An administrator's limited half as well |
| shell32 (`shellpath.c:2571`) | creates with write access and falls back to `KEY_READ`, as it already must for a limited token |

**The condition:** the entry must be registered before the user's first elevated program, because the session no longer
makes its own. B221 does that at the account sync and at the logon, so this must not ship before B221's WE part. A
machine without it would lose the `USERPROFILE` that wineboot's local entry gives today.

Tests: B221's F3 case in mid-session (remove `ProfileImagePath` through session 0; the next elevated program's `TEMP` is
`C:\windows\temp`), and the reverse, an entry added in mid-session. On an image: create an account, log on at once, and
look at `USERPROFILE` and `TEMP` in an elevated `set`.

## Security: the user's variables in the elevated block

`CreateEnvironmentBlock` adds `HKU\<SID>\Environment` and `\Volatile Environment` after the machine's values and protects
only `SystemRoot` and `SystemDrive` (`userenv_main.c:169`). The limited user can write both keys. So B260's hole is
open by another way until step 2 ships: a `ProgramFiles` in `HKCU\Environment` reaches the elevated program from the
next start of the user's server on. With step 3 alone it would reach it at once.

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

### Step 2: the decision

**The broker sets the machine's values again after building the user's block**, for:

- `SystemRoot`, `SystemDrive`, `windir`: as Windows;
- `ComSpec`, `ProgramFiles`, `ProgramFiles(x86)`, `ProgramW6432`, `CommonProgramFiles`, `CommonProgramFiles(x86)`,
  `CommonProgramW6432`, `ProgramData`, `ALLUSERSPROFILE`: the reviewer's list, stricter than Windows. They name places
  only an administrator writes, and B260 meant to keep them out of the user's hands. A program that needs a user's own
  value for one of these in an elevated process is hard to imagine.

Not on the list: `TEMP`, `TMP` and `Path` (the user's on Windows too; the machine's part of `Path` comes first), and
`PATHEXT` and `PSModulePath`, where a user's own value is legitimate (the reviewer agrees).

**How.** The values come from `CreateEnvironmentBlock(&block, NULL, FALSE)`: the machine's values with `.Default`'s
variables, which only an administrator can write. A name that block lacks is removed from the user's. One helper, used
by the launch in `main.c` and by the block in `standard.c`.

**Why in the broker and not in `userenv`.** The function lets the user's values through on Windows, and programs that
build a block for an ordinary process expect that. The broker is where the privilege changes. `userenv`'s skip of
`SystemRoot` and `SystemDrive` stays.

**Order.** This goes in before step 3 or with it, never after.

## Effect on the findings

| Finding | After the change |
|---|---|
| BSID-2: the elevated block lacks the `Volatile Environment` values | the broker reads them from session 0. `USERNAME` comes with them, if wineboot has run |
| (a) writes through `HKU\<own SID>` | go to session 0 and are saved; step 1 ends the overwriting (BXSRV-9) |
| (b) elevated writes to `HKU\.DEFAULT` (`generalp.c:1119`, `:1224`) | go to session 0. A limited program is refused there by the key's descriptor |
| (c) `HKCU\Environment` in the elevated block is old | live, with the broker's list applied |

## Work and tests

In this order, each its own commit:

1. Step 1. Suite, `s0_hive` (BXSRV-9): an `HKCU` value survives a write through `HKU\<SID>` when the server is told to
   end, gets SIGTERM and ends by itself; an account without a `user.reg`; a local save that fails before the hand-over;
   session 0 stopped for longer than a periodic save and started again, with `user.reg` unreadable at first.
2. Step 2. Suite, `c4_shipping`: the user sets each listed name in `HKCU\Environment`, and the elevated `set`, at both
   widths, shows the machine's; `PATHEXT` and a new name show the user's.
3. Step 3: protocol, server and `ntdll`. Suite, at both widths:
   - BSID-3 a: `HKU\<own SID>` and `HKCU` read each other's writes, session 0 has both, and both are in `user.reg`
     after the exit and in the next session;
   - BSID-3 b: an elevated write to `HKU\.DEFAULT` is in session 0's hive and in the next session, and a limited one is
     refused;
   - BSID-3 c: a variable set through `HKCU\Environment` is in the next elevated `set`, without a new logon;
   - the machine-variable test of step 2 again, now that the user's values are live;
   - the elevated block has the `Volatile Environment` values;
   - R1: a program starts while session 0 is stopped with SIGSTOP. Continued within 5 s: its `HKCU` is session 0's.
     Continued later: a key it opens below its cached `HKCU` handle is session 0's, and what it wrote before the
     hand-over is there too;
   - R1: ten programs start against a stopped session 0, and the user's server still answers other requests;
   - R2: a broker that connects before the user's first program sees `HKU\<SID>` afterwards, and its `HKU\S-1-5-18`
     stays what it was;
   - `RegLoadKey` below `HKEY_USERS`, under a plain name and under another SID: load, write, read, unload;
   - a second server of the same user stays local for its whole life, and its changes are saved as now.
   Module tests: `ntdll:reg`, `advapi32:registry`, `userenv`. Cost: `reg query HKU\...` and a program start, before and
   after.
4. `ProfileList` off the per-session list (B302), with its tests above.
5. Image: BSID-3's three cases as Integration ran them, each also after a new logon; case (a) after a logoff and after a
   clean end of the server; an elevated `set` with a user's `ProgramFiles` and `ComSpec`; and
   intl.cpl's "apply to the default user".

## Step 3 as built

The second look added S1 to S3; the rest came up while building.

- **S1, a collision is checked.** An attempt that timed out is still handled when session 0 wakes up, so the hive may be
  held for the same server's own earlier attempt. Session 0 replaces the holder when it is the same server process or
  when its link has ended. The reverse order happens too: an abandoned attempt handled after the live one is dropped,
  because its own link has ended. Only another running server's hold means "never".
- **S2, one question per open**, not one per process, until the answer is final. A question for another user's path than
  the held one is not asked.
- **S3, the pause covers every request that can block.** It doubles from 1 s to 8 s after each unanswered one and ends
  with the first answer. The design gated only the hand-over. The test showed that this is not enough: each program
  start also asks for a registry channel, which blocked the server for 2 s of its own, and ten programs made it
  answer nobody for 12 s. While session 0 is silent, `get_registry_channel` therefore returns `STATUS_RETRY`, and the
  program waits in its own process, up to 15 s. A failure that session 0 answered costs little: only a program that asks
  again waits 1 s.
- **`wait` in the answer.** The 5 s of waiting are for a silent or restarting session 0. A failure that may last, such as
  a `user.reg` that cannot be written, gives "not yet" without `wait`, else every program start would take 5 s longer.
- **"Not yet" can carry a SID:** session 0 had the hive and has it no longer. Names of it stay session 0's and fail until
  it is back, as the machine trees' do.
- **`<SID>_Classes` was broken** in session 0, whose strings gave the link a wrong name. Nothing noticed, because `HKCR`
  goes through `Software\Classes`. It works now, and `Software\Classes` exists from the start.
- **`HKU\.DEFAULT` was not readable for other users** in session 0: it had the descriptor of a user's tree. Windows gives
  Users read access (measured), and so does session 0 now. It mattered only once the names went there. Only `.DEFAULT` and
  the `<SID>_Classes` links have it (the review's F1). `HKU\S-1-5-18` is SYSTEM's `HKCU`, where `advapi32` keeps saved
  credentials with their key and `rsaenh` private keys; Windows keeps those in protected files, so its readable `S-1-5-18`
  is no model. The descriptor is the only protection: a program can send a request of its own on its channel. The first
  version of the code kept `S-1-5-18` private too, since SYSTEM is the user of session 0's server (its description here
  and in `STOCK_CHANGES.md` was wrong), but made every tree of another name readable, such as a loaded hive.
- **A full queue of connections at session 0** (`EAGAIN`) counts as silence: a pause and `STATUS_RETRY`.

Measured on wexgpo2, builds alternating under the timing lock (`old` is Wine `ee123767`):

| | old | new |
|---|---|---|
| `reg query HKU\<own SID>\Environment` (300 runs each) | 103 ms | 98 ms |
| `reg query HKCU\Environment` | 100 ms | 99 ms |
| `reg query HKU\.DEFAULT\Environment` | 130 ms | 129 ms |
| first program of a session (15 starts each) | 1.23 s | 1.22 s |

With session 0 stopped for 12 s and ten programs starting, the user's server answers nobody for at most 2.0 s at a time,
6.0 s in all.

Known limits:

- While session 0 is silent, the thread that waits for a channel (up to 15 s) holds the registry mutex with signals blocked.
  The program's other threads cannot use session 0's keys meanwhile, and suspending that thread is delayed.
- Session 0 restarts, and a new server of the same user with another prefix hands its hive over before the first server
  does. The first one's hand-over then collides after its hive was given away, and its programs' `HKCU` fails until the
  other server ends. Rare, and failing is safer than using the old copy.

Open:

- **Two servers of one user after session 0 restarts.** Both have had a hive or kept one; the one that kept its own stays
  local for its life, so the first still gets it back.
- **`TEMP` in the elevated block** becomes the user's live value. The fix is on B221's branch and must ship before step 3
  or with it.

Decided in the reviews: `PATHEXT` and `PSModulePath` stay the user's; the token's own SID keeps today's behaviour;
loading a hive over the held SID is only noted; 5 s of waiting, once per process; a hand-over that does not block the
server is not required.
