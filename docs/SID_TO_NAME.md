<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# Session 0 names every account of the map (LookupAccountSid, design note)

Status: draft 1, 2026-12-16, Integration. Follow-up of B221 option A (the orchestrator's assignment). For the Session 0
reviewer before the code.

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
  launcher-started user's server reads it too (`security_init_server_user` calls `accounts_own_sid`). So the question
  is answered by session 0's server because the handler is guarded by `session0_server`, not because only it could read
  the file.
- The accounts service (`wexaccounts.exe`) forwards writes and reads to the root helper; it is no source of SIDs.

## Decision

A new server request, `lookup_account_sid`, answered from the map by **session 0's server** (the guard is `session0_server`); no LSA/SAM path in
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

- BSID-1 answered in session 0's server only. The broker and elevated programs run in the user's own server (suite
  finding 2026-12-17: an elevated program has session 145, a user's session), so a user's server answers from the
  map too ([SID_TO_NAME_USER_SERVER.md](SID_TO_NAME_USER_SERVER.md)); the text below on a limited program is the earlier
  state. A limited-token program in a user's session asking for another user's SID still gets 1332 as today: that
  needs the question forwarded over the session link (a new frame and a `WEX_SESSION0_VERSION` step, which every user
  server and `wex-s0-run` must follow together). Left for a second step if the orchestrator wants it; this one touches no
  link.
- Groups (`S-1-5-21-...-<RID>` of a domain group or the admin alias) are not in the map as accounts: unchanged.

## Order inside LookupAccountSidW (review W1)

In session 0 `WINEUSERNAME` is the Unix user of the server (wexsys), so two older answers never reached the map: the
RID-1000 shortcut of the fixed machine SID, and the token's own SID (a program on session 0's server whose token user is
another account, so `LookupAccountSid` on itself and `GetUserNameW`, which uses it, said wexsys). After the well-known SIDs,
a five-part `S-1-5-21` SID is asked of the server once and the status kept: SUCCESS uses the name; NOT_SUPPORTED (a
user's own server) is today's code unchanged; NONE_MAPPED skips the RID-1000 shortcut (a tombstoned or absent legacy
record gives 1332) but keeps the own-token answer, so a machine without a map still names its user. The fixed names of
the table (Administrator, Guest, None, ...) stay for the fixed machine SID unless the map names the account (a map with RID 500 or 501 under the fixed SID gives its spelling, "administrator", not "Administrator"). For a domain account whose domain name is
not known the domain is empty, never the computer's name.

## Windows behaviour to match (black box, to be confirmed on the Windows lab VM before the tests are frozen)

Any local account by SID from a limited token and from SYSTEM; the domain output is the computer's NetBIOS name for a
local account; `SidTypeUser`; a SID of a deleted account (and an unused RID) gives 1332; the account name keeps the case
it was created with. Domain accounts keep the domain path of today.

## Likely route for the deferred part

A limited program in a user's session asking for another user's SID: the user's own server can read the map itself
(see above), so it can answer from it without the session link or a `WEX_SESSION0_VERSION` step. That is a separate
change with its own review; this change leaves the `session0_server` guard alone. Windows lets
a non-elevated user name other local accounts (black box on a Windows 11 lab VM, 2026-12-17: Administrator, Guest and
the own account from a medium-integrity token give the name, the computer's name as domain and use 1; an unused RID
gives 1332), so the deferred part is needed for parity.

## Tests

- advapi32 test (`dlls/advapi32/tests/security.c`): resolves a SID that is not the token's own where the machine has one
  (skips on a machine without; run in the suite as a SYSTEM process in session 0).
- Suite case in `s0_token` (`scripts/test_sysrun_server.sh`): a SYSTEM process names the standard and the administrator
  account by SID with the right type and domain, a tombstoned account and a made-up RID give 1332, a user's own server
  gives the answer it gave before.
- userenv: not covered here: the broker's block gets `USERNAME` only when the user's server answers too (next change).
