<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# Session 0 names every account of the map (LookupAccountSid, design note)

Status: draft 1, 2026-12-16, Integration. Follow-up of B221 option A (the orchestrator's assignment). Built with the
review's W1, W2 and D1 (Wine `claude/sidname`, never shipped); redone on development 2c42ba99 on 2026-12-20 (Wine and
WE `claude/bsid1-sid-to-name`, BSID-1), with the follow-up [SID_TO_NAME_USER_SERVER.md](SID_TO_NAME_USER_SERVER.md),
for the Session 0 reviewer's GO before a batch.

## The problem

`LookupAccountSidW` (dlls/advapi32/security.c) resolves the SID of **the calling process's own token** only (it compares
the SID with the token's user and answers `WINEUSERNAME`); every other `S-1-5-21-<machine>-<RID>` gives
`ERROR_NONE_MAPPED` (1332). A process on session 0's server (services, SYSTEM programs there) can therefore not name the user it acts for. The
same holds for the elevation broker and the elevated program, **which run in the requester's own server**
(`SYSTEM_TIER_T6_BROKER.md`), not on session 0's: `userenv`'s `CreateEnvironmentBlock` sets no `USERNAME` in the block of
the requester's token (B221 found it; `USERPROFILE` is now taken from `ProfileList` by SID), and permission dialogs
show raw SIDs. This change fixes the first case (session 0's server); the second needs the user's own server to answer
too ("Likely route", below). `LookupAccountNameW` is the same the other way round (the caller's own name, the computer, well-known names).

## Prior art (checked)

- No protocol exists for another account's name. `LookupAccountNameW` resolves the own user only; netapi32's
  `NetUserGetInfo` gets a SID through the accounts service's `WEXA_*` operations, which return name, full name, uid, type
  and lock state, **no SID** (`wexaccounts_proto.h`), and the "lookup the server already offers" of
  `LOCAL_USERS_DESIGN.md` is `lookup_account` (`server/accounts.c`): by name or uid, used by session 0's token code.
- The map is read by the server under `sysrun_raise` (`accounts.c`: `protected_directory`, `read_protected`, `parse_map`;
  `accounts_own_sid(uid)` is the model: uid to SID). `/etc/wineexplorer/accounts.map` is 0640 `root:wexsys`, and a
  launcher-started user's server reads it too (`security_init_server_user` calls `accounts_own_sid`). BSID-1 answered in
  session 0's server only (the handler was guarded by `session0_server`, not because only it could read the file); the
  follow-up lifted the guard ([SID_TO_NAME_USER_SERVER.md](SID_TO_NAME_USER_SERVER.md)).
- The accounts service (`wexaccounts.exe`) forwards writes and reads to the root helper; it is no source of SIDs.

## Decision

A new server request, `lookup_account_sid`, answered from the map by **any server that can read it** (BSID-1 first answered in session 0's server only, guard
`session0_server`; the follow-up lifted the guard); no LSA/SAM path in
`wexaccounts.exe` (it has no SIDs, would add a hop and a service that must be running).

- Request: the SID (VARARG). Reply: `STATUS_SUCCESS` with the account name (UNICODE, as in the map, canonical case),
  or `STATUS_NONE_MAPPED` (SID not in the map, a tombstone, or not this machine's/the joined domain's subauthorities),
  or `STATUS_NOT_SUPPORTED` where the server cannot read the map (no launcher, no accounts): the client then
  does what it does today. Names are not secret (the logon screen lists them), so no caller check beyond the usual
  handle-less request; only active records answer (tombstone rows give 1332, as a deleted account does on Windows).
- `server/accounts.c`: `accounts_name_of_sid( const unsigned int subauth[5], char *name, size_t size, int *domain )`, the
  twin of `accounts_own_sid` (same protected read; machine and domain SIDs of version 1 and 2 maps; the RID 500 record
  is the built-in Administrator; the legacy `21 0 0 0 1000` record answers too).
- `advapi32` `LookupAccountSidW`: after the well-known SIDs and before the own-token answer, ask the server; on success
  use type `SidTypeUser`, the domain is the computer name (`wex_domain_of_sid` already gives the flat domain name for a
  joined-domain SID). Order: see "Order inside LookupAccountSidW" below (review W1).
- `userenv` `CreateEnvironmentBlock`: `USERNAME` comes from the same lookup (the slot exists); not derived from the
  profile folder.

## Limits (stated)

- BSID-1 answered in session 0's server only; the follow-up ([SID_TO_NAME_USER_SERVER.md](SID_TO_NAME_USER_SERVER.md))
  lets a user's own server answer too, so the broker, elevated programs and limited programs name accounts (no session
  link frame, no `WEX_SESSION0_VERSION` step). A server that cannot read the map answers `STATUS_NOT_SUPPORTED` and the
  client keeps its old answers.
- Groups (`S-1-5-21-...-<RID>` of a domain group or the admin alias) are not in the map as accounts: unchanged.

## Order inside LookupAccountSidW (review W1)

In session 0 `WINEUSERNAME` is the Unix user of the server (wexsys), so two older answers never reached the map: the
RID-1000 shortcut of the fixed machine SID, and the token's own SID (a program on session 0's server whose token user is
another account, so `LookupAccountSid` on itself and `GetUserNameW`, which uses it, said wexsys). After the well-known SIDs,
a five-part `S-1-5-21` SID is asked of the server once and the status kept: SUCCESS uses the name; NOT_SUPPORTED (the server
cannot read the map) is today's code unchanged; NONE_MAPPED skips the RID-1000 shortcut (a tombstoned or absent legacy
record gives 1332) but keeps the own-token answer, so a machine without a map still names its user, and a process still
names its own SID: a still-running process of a retired account names its tombstoned SID by `WINEUSERNAME`, so its
`GetUserNameW` (which goes through `LookupAccountSidW` on the token user) keeps working, as Windows' does from the logon
session (review of the redo, S1). The fixed names of
the table (Administrator, Guest, None, ...) stay for the fixed machine SID unless the map names the account (a map with RID 500 or 501 under the fixed SID gives its spelling, "administrator", not "Administrator"). For a domain account whose domain name is
not known the domain is empty, never the computer's name.

## Windows behaviour to match (black box, to be confirmed on the Windows lab VM before the tests are frozen)

Any local account by SID from a limited token and from SYSTEM; the domain output is the computer's NetBIOS name for a
local account; `SidTypeUser`; a SID of a deleted account (and an unused RID) gives 1332; the account name keeps the case
it was created with. Domain accounts keep the domain path of today.

## The limited program in a user's session (done in the follow-up)

The user's own server can read the map itself, so it answers without the session link: the guard was lifted in the
follow-up change. Windows lets a non-elevated user name other local accounts (black box on a Windows 11 lab VM,
2026-12-17: Administrator, Guest and the own account from a medium-integrity token give the name, the computer's name as
domain and use 1; an unused RID gives 1332), which is what a limited program now gets.

## Tests

- advapi32 test (`dlls/advapi32/tests/security.c`): resolves a SID that is not the token's own where the machine has one
  (skips on a machine without; run in the suite as a SYSTEM process in session 0).
- Suite case in `s0_token` (`scripts/test_sysrun_server.sh`): a SYSTEM process in session 0 names the standard and the
  administrator account by SID with the right type and domain, a tombstoned account and a made-up RID give 1332; a
  limited program in a user's own server names the other account at 64 and 32 bit, and an unmapped RID, a SID of another
  machine and a deleted account give 1332 there too; the elevated program has `GetUserName` and, in the block the broker
  builds, `USERNAME` of its requester. A domain account's `USERNAME`, `USERDOMAIN` and `GetUserName` come from the map
  in its own session (`dom_logon`).
