<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# Session 0 names every account of the map (LookupAccountSid, design note)

Status: draft 1, 2026-12-16, Integration. Follow-up of B221 option A (the orchestrator's assignment). For the Session 0
reviewer before the code.

## The problem

`LookupAccountSidW` (dlls/advapi32/security.c) resolves the SID of **the calling process's own token** only (it compares
the SID with the token's user and answers `WINEUSERNAME`); every other `S-1-5-21-<machine>-<RID>` gives
`ERROR_NONE_MAPPED` (1332). A SYSTEM process in session 0 (the elevation broker, services, an elevated ACL editor) can
therefore not name the user it acts for: `userenv`'s `CreateEnvironmentBlock` sets no `USERNAME` in the block of the
requester's token (B221 found it; `USERPROFILE` is now taken from `ProfileList` by SID), and permission dialogs show raw
SIDs. `LookupAccountNameW` is the same the other way round (the caller's own name, the computer, well-known names).

## Prior art (checked)

- No protocol exists for another account's name. `LookupAccountNameW` resolves the own user only; netapi32's
  `NetUserGetInfo` gets a SID through the accounts service's `WEXA_*` operations, which return name, full name, uid, type
  and lock state, **no SID** (`wexaccounts_proto.h`), and the "lookup the server already offers" of
  `LOCAL_USERS_DESIGN.md` is `lookup_account` (`server/accounts.c`): by name or uid, used by session 0's token code.
- The map is read by **session 0's server** (`accounts.c`: `protected_directory`, `read_protected`, `parse_map` under
  `sysrun_raise`; `accounts_own_sid(uid)` is the model: uid to SID). `/etc/wineexplorer/accounts.map` is 0640
  `root:wexsys`: a user's own server cannot read it, only session 0's.
- The accounts service (`wexaccounts.exe`) forwards writes and reads to the root helper; it is no source of SIDs.

## Decision

A new server request, `lookup_account_sid`, answered from the map by **session 0's server**; no LSA/SAM path in
`wexaccounts.exe` (it has no SIDs, would add a hop and a service that must be running).

- Request: the SID (VARARG). Reply: `STATUS_SUCCESS` with the account name (UNICODE, as in the map, canonical case),
  or `STATUS_NONE_MAPPED` (SID not in the map, a tombstone, or not this machine's/the joined domain's subauthorities),
  or `STATUS_NOT_SUPPORTED` where the server cannot read the map (a user's own server, no session 0 role): the client then
  does what it does today. Names are not secret (the logon screen lists them), so no caller check beyond the usual
  handle-less request; only active records answer (tombstone rows give 1332, as a deleted account does on Windows).
- `server/accounts.c`: `accounts_name_of_sid( const unsigned int subauth[5], char *name, size_t size, int *domain )`, the
  twin of `accounts_own_sid` (same protected read; machine and domain SIDs of version 1 and 2 maps; the RID 500 record
  is the built-in Administrator; the legacy `21 0 0 0 1000` record answers too).
- `advapi32` `LookupAccountSidW`: where the SID is neither a well-known SID nor the token's own, ask the server; on
  success use type `SidTypeUser`, the domain is the computer name (`wex_domain_of_sid` already gives the flat domain
  name for a joined-domain SID). Order: well-known, own token (unchanged), then the server.
- `userenv` `CreateEnvironmentBlock`: `USERNAME` comes from the same lookup (the slot exists); not derived from the
  profile folder.

## Limits (stated)

- Only session 0's clients (SYSTEM services, the broker, elevated programs, which run on session 0's server) are
  answered. A limited-token program in a user's session asking for another user's SID still gets 1332 as today: that
  needs the question forwarded over the session link (a new frame and a `WEX_SESSION0_VERSION` step, which every user
  server and `wex-s0-run` must follow together). Left for a second step if the orchestrator wants it; this one touches no
  link.
- Groups (`S-1-5-21-...-<RID>` of a domain group or the admin alias) are not in the map as accounts: unchanged.

## Windows behaviour to match (black box, to be confirmed on the Windows lab VM before the tests are frozen)

Any local account by SID from a limited token and from SYSTEM; the domain output is the computer's NetBIOS name for a
local account; `SidTypeUser`; a SID of a deleted account (and an unused RID) gives 1332; the account name keeps the case
it was created with. Domain accounts keep the domain path of today.

## Tests

- advapi32 test (`dlls/advapi32/tests/security.c`): resolves a SID that is not the token's own where the machine has one
  (skips on a machine without; run in the suite as a SYSTEM process in session 0).
- Suite case in `s0_token` (`scripts/test_sysrun_server.sh`): a SYSTEM process names the standard and the administrator
  account by SID with the right type and domain, a tombstoned account and a made-up RID give 1332, a user's own server
  gives the answer it gave before.
- userenv: the elevated environment block has `USERNAME` (check 4 of B221's image run, `set` in the elevated `cmd`).
