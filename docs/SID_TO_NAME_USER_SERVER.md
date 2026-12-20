<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# A user's server names the accounts of the map (design note, follow-up of BSID-1)

Status: draft 1, 2026-12-17, Integration; built (Wine `claude/sidname-user` 2b0d7f98, never shipped) and redone on
development 2c42ba99 on 2026-12-20 (Wine and WE `claude/bsid1-sid-to-name`, d6e0ab75), for the Session 0 reviewer's GO.
Since then BSID-2 and BSID-3 were fixed by BXSRV-9 step 3 (batch 1243, `REGISTRY_HKU_ROUTING.md`): the broker reads the
user's hive from session 0, so the BSID-2 question below is settled and this change gives `USERNAME` only. Builds on
[SID_TO_NAME.md](SID_TO_NAME.md) (BSID-1, Wine `f9374f9c`), which answers on session 0's server only.

## The problem

The elevation broker, the elevated program and every limited program run in the **user's own server**
(`SYSTEM_TIER_T6_BROKER.md`). Its `lookup_account_sid` request answers `STATUS_NOT_SUPPORTED` (guard `session0_server`),
so `LookupAccountSidW` there keeps the old behaviour: only the token's own SID, named by `WINEUSERNAME`. Consequences:

1. A limited program cannot name another local account (Windows lets any user do so; black box in SID_TO_NAME.md).
2. `WINEUSERNAME` is the server's Unix user, so for a token that is **not** the server's user (an administrator's
   password given by a standard user, a service token) the own-token answer names the wrong person.
3. The broker's environment block has no `USERNAME` (BSID-1, suite finding); image check: the block lacks every value
   of `HKCU\Volatile Environment` (BSID-2), because `CreateEnvironmentBlock` reads `HKEY_USERS\<SID>\Volatile
   Environment` in the server it runs on and that key exists only in the user's own server.

## Decision

- The user's server answers `lookup_account_sid` from the map **before** the own-token answer. The guard changes from
  "session 0's server" to "a server that can read the map": the launcher-started user's server reaches the file through
  `sysrun_raise` exactly as `security_init_server_user` → `accounts_own_sid` already does. `NOT_SUPPORTED` stays where
  the server cannot read the map (no launcher, no session 0, a plain developer Wine).
- Same status contract as today: `SUCCESS` name, `NONE_MAPPED` tombstone/unmapped/bad SID, `NOT_SUPPORTED` cannot read.
  `advapi32` is unchanged (W1 order already handles all three statuses). No new frame, no `WEX_SESSION0_VERSION` step,
  no link traffic: this is why the user's own server reading the file is preferred to forwarding over the session link.
- **Disclosure** (what a limited program may learn): the names and RIDs of local accounts in the map. Windows
  discloses local account names to any user; the map's other fields (uid, key, status text) are never returned, and the
  reply carries only name and domain flag. Tombstoned records stay unnamed (1332). Domain records answer with the
  user part and the flat domain name as in BSID-1. Not disclosed: anything for a SID outside the map's machine SID
  (1332). Every caller gets the same answer, AppContainer and low-integrity processes included, as on Windows (review
  S4, BSID-4): on Windows 10 19045.6466 (lab VM, 2026-12-20, `scripts/bsid4-sidcaller.c` run unelevated as a filtered
  administrator token by the UWP agent) a medium, a low-integrity (S-1-16-4096) and an AppContainer caller without
  capabilities each named its own account, the disabled Administrator (500) and Guest (501) and another enabled
  standard user (1001) as `SidTypeUser` in the computer's domain, and got 1332 for RIDs with no account (1002 to 1004,
  4999). So the handler needs no check of the caller's token.
- **Cost**: any limited program can ask, and each question reads the file with raised rights. Keep the parsed map in the
  server and re-read only when the file's mtime/size/inode changes (one `stat` per question, under the same raise as
  today). Bound the cached map (the file is a few KB; a cap on records, as the parser already has). No per-question
  `open`.
- **BSID-2**: the broker's block still reads the wrong registry (`USERPROFILE` is B221's, via `ProfileList`; the rest is the
  `Volatile Environment` gap). Separate question, decided with this note's review: either (a) the block is built inside
  the user's server (the key is there), or (b) the broker reads `HKEY_USERS\<SID>\Volatile Environment` through the
  user's server (`CreateEnvironmentBlock` falls back to it for the token's SID). (b) keeps the block builder where it is
  but needs a read path from the broker into another server's registry (a new, privileged read; the user's server would
  have to answer for a SID that is its own user's only), and the values are the user's wineboot's, written at logon:
  stale if the broker asks before wineboot ran. (a) needs no cross-server read. Name lookup (this change) gives
  `USERNAME` only; the other values need (a) or (b). Recommendation: (a), because the broker already runs in the
  user's server and the elevated process is created there; the block it builds must come from the same place. To be
  confirmed by the reviewer before code; BSID-2 may become its own change.

## Order in `LookupAccountSidW` (unchanged from BSID-1, W1)

Well-known SIDs; for a five-part `S-1-5-21` SID ask the server once and keep the status; `SUCCESS` → name,
`SidTypeUser`, domain = computer name (or the domain flat name); `NONE_MAPPED` → skip the RID-1000 shortcut, keep the
own-token answer; `NOT_SUPPORTED` → old code.

## WoW64

The request is made by `ntdll`'s PE `NtLookupWexAccountSid` through `wine_server_call`, which both widths use; the
32-bit probe is part of the suite case.

## Tests

- Suite (`s0_token`): the broker's block has `USERNAME` (`el_cmd ... echo %USERNAME%` = the requester); a limited
  program (`wine_as "$STD" ... lookupsid`) names another account of the map (the case that today expects 1332 changes to
  `name=` and `use=1`, at 64 and 32 bit); a deleted account gives 1332 from a user's server too; an SID of a foreign
  machine gives 1332.
- `advapi32:security` unchanged (a developer Wine without a launcher gives `NOT_SUPPORTED`).
- Image: elevated `set` shows `USERNAME`; BSID-2's check (`USERPROFILE`, `APPDATA`, ...) depends on its route.
- Legacy `21 0 0 0 1000` record by hand as for BSID-1.

## Open questions for the reviewer

1. Is a standard user naming other local accounts acceptable (as on Windows)? The suite case that now expects 1332 for
   a limited program would flip.
2. BSID-2 route (a) vs (b), and whether it is the same change.
3. Whether the map cache lives in `accounts.c` (one more static, reset on SIGHUP-less mtime change) or per process
   token; recommendation: `accounts.c`, one instance per server.
