<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# E1-S4 account authority

Implemented for static review, 2026-11-06; build and runtime acceptance are
unverified. This does not enable standard-user elevation, advertise
`ACCOUNT_MAP_V1`, issue tokens or change `security_unix_uid_to_sid()`.

The authority is `/etc/wineexplorer/accounts.map`, alongside `sysrun.conf`,
owned by root and the configured system group (normally `root:wexsys`), 0640.
All ancestors must be root-owned directories without group/other write and
without symlink components. **Design correction:** the machine root is 2775
and intentionally writable by wexsys. A root-owned file inside it would still
be replaceable by that group. Moving only the authority beside sysrun.conf
preserves the existing machine-root permission model.

The native tool `tools/wex-accounts/wex-accounts.c` compiles the same parser and
NSS provider as `wine/server/accounts.c`. It is installed root:root 0755 as
`/usr/local/libexec/wineexplorer/wex-accounts`, never setuid/setgid. Only root
can execute its maintenance operations successfully. There is no IPC service,
polkit rule, credential handling or privileged execution interface.

## Format, version 1

ASCII, LF-terminated, exact single spaces, canonical unsigned decimal numbers:

```text
WEXACCOUNTS 1 <generation> <next_rid> <machine_a> <machine_b> <machine_c>
<name> <uid> <incarnation_hex> <active|tombstone> 21 <a> <b> <c> <rid>
```

The last five fields are the SID subauthorities after `S-1-5`; for example,
`21 0 0 0 1000` is the existing `S-1-5-21-0-0-0-1000`. New accounts use the
header's three nonzero randomly generated machine components and monotonically
allocated RIDs starting at 1001. The counter may reach 4294967296 to represent
exhaustion; another allocation then fails. Every record, including a tombstone,
permanently reserves its SID and nonzero 128-bit random incarnation. The fixed
legacy SID is reserved separately and never assigned to a recreated account.
Duplicate SIDs are rejected even across tombstones, as are duplicate keys and
active names/UIDs. Machine components must match the header or be the one
permitted legacy all-zero domain. Limits: 1 MiB, 63-byte supported
ASCII names, 32 lowercase hexadecimal incarnation digits, UID 1..4294967294,
nonzero u64 generation. No skipped lines, trailing fields or embedded NULs.

Each successful changed transaction increments the header generation once;
resync with identical accounts leaves the map bytes and generation unchanged.
All records belong to that header generation. Group eligibility is queried
fresh; this map generation is **not** an implemented S1 `policy_gen` or a
membership cache. Later registration/policy work must bind and recheck policy
snapshots too.

## Format, version 2: domain accounts (2026-11-15)

For users of the Active Directory domain the host is joined to ([DOMAIN_LOGON.md](DOMAIN_LOGON.md), WO 1, with
the conditions agreed with the system tier session):

```text
WEXACCOUNTS 2 <generation> <next_rid> <machine_a> <machine_b> <machine_c> <domain_a> <domain_b> <domain_c> <DOMAIN>
<name> <uid> <incarnation_hex> <active|tombstone> <local|domain> 21 <a> <b> <c> <rid>
```

- A `local` record follows every rule of version 1. A `domain` record is named `DOMAIN\user` (Winbind's name with
  `winbind use default domain = no`; 63 characters at most, the flat name 15), has a UID of 1000 or more and the
  domain RID as it is (500 or more, no counter); while active its SID and name prefix are the header's domain, as
  a tombstone they may be a domain the machine left.
- The header's domain is never the machine's. Every SID once, tombstones included, across both kinds.
- Anything else (an unknown kind, a version 2 header without its domain, a domain SID in a local record, version
  1 records in a version 2 map) makes the whole map invalid, as in version 1.
- A map stays version 1 until the first domain user is admitted; version 1 maps are read and written as before.

**Admission:** `wex-accounts admit` (root, from a `pam_exec` line in the session or account stack) takes the user
only from `PAM_USER` (no argument) and `PAM_TYPE` must be `open_session` or `account`. A plain name is a local
account and changes nothing. A `DOMAIN\user` name must resolve through NSS both ways, with a shell that can log
on, a UID of 1000 or more that no local account or record has; Winbind (`/usr/bin/wbinfo`, run directly with a
clean environment) must give the joined domain and the user's SID as a user (`SID_USER`) of that domain. Then,
under the map lock, the record is added (the map becomes version 2 at the first one). A known identity changes
nothing; a different identity under the name or UID, or a SID a tombstone holds, refuses. Every refusal leaves
the map unchanged and fails the logon.

A logon never changes the map's domain: when Winbind gives another joined domain than a version 2 map has, the
logon is refused (status 9) and nothing changes; only `sync` moves the map to a new domain.

**Sync and domain records:** `sync` leaves domain records to Winbind, and tombstones are permanent, so only a
definitive answer retires one: the controller answers (`wbinfo --ping-dc`) and then a successful name lookup
gives another SID, RID, a known non-user numeric SID type or (NSS answering) UID. A failed name lookup alone
always keeps the record, regardless of its diagnostic wording. To confirm deletion, sync asks
`wbinfo --lookup-sids` about the record's stored SID: only exit status zero and exactly one complete result for
that SID with numeric `SID_NAME_USE` 8 (unmapped) retires it. A still-mapped SID, any nonzero exit, timeout,
unsupported option, unknown type, truncated or malformed result keeps it. This uses wbinfo's successful numeric
results without adding libwbclient to the standalone tool's package and source-build dependencies.

Sync gathers these Winbind/NSS answers before taking the map lock, then re-reads the protected map under the
lock. It applies the batch only if the map bytes are identical to the snapshot probed; any concurrent map
change discards the batch and leaves domain checks for the next sync. Admission, restore and group recording
retain their existing locked identity checks. A different joined domain tombstones all of the old domain's
active records and the header follows the new one. A
local account always wins a UID: a domain record with the UID of a local account becomes a tombstone.

**Restore:** `wex-accounts restore DOMAIN\user` (root, under the lock) makes the newest tombstone of that domain
account active again, with its incarnation key: the same SID is the same account, and its managed profile is
stored under that key. Only when the record is of the map's domain, no active record and no local account has the
name or the UID, NSS gives the same UID both ways with a shell that can log on, and Winbind confirms the same SID
and RID now (an error refuses). Logon itself never re-admits a tombstoned SID.

Lab options (`WEX_ACCOUNTS_TEST` only): `--test-wbinfo PATH` (a fake Winbind) and `--test-winbind-passwd FILE`
(users NSS knows but `/etc/passwd` does not). Tested in `scripts/test_accounts_map.sh` ("domain accounts"): the
admission and its ten refusals by status, sync with the controller away and back, a UID taken by a local account,
a change of domain, and the parser with eleven kinds of damage plus 300 random single-field ones.

**Domain groups (WO 2):** `domain-groups` beside the map, protected as the map is (root, the system group, 0640),
written only by `admit` under the map lock, after the record:

```text
WEXGROUPS 1
<incarnation key> <rid> [<rid>...]
```

one line per active domain record, the RIDs of the groups of the map's domain that Winbind gives for the account
at that logon (`wbinfo --user-domgroups`; groups of other domains are left out). Winbind not answering keeps the
last line and adds nothing; Winbind answering but the file not written fails the logon (an old line could keep a
user in Domain Admins after removal). A line whose key is no longer an active domain record is dropped at the next
write. The server (`accounts_own_domain`) puts these groups in the user's token; `lookup_account` and the server's
`user_is_administrator` take Domain Admins (RID 512) as the administrator group. A missing or malformed file is no
groups.

## Maintenance and lifecycle

```sh
# Explicitly identify the ONE existing interactive account on first provision:
sudo /usr/local/libexec/wineexplorer/wex-accounts sync --initialize --legacy-user bob
sudo /usr/local/libexec/wineexplorer/wex-accounts sync
sudo /usr/local/libexec/wineexplorer/wex-accounts retire alice
sudo /usr/local/libexec/wineexplorer/wex-accounts rename oldname newname
```

Provisioning builds or installs the helper, then runs sync at the end when the
system role is enabled. `WEX_ACCOUNTS_BIN` selects a trusted prebuilt tool;
packaging provides `wex-accounts.bin`. `WEX_ACCOUNTS_LEGACY_USER` supplies the
explicit initial legacy account. Setup passes it only before initialization;
later updates retain the existing binding, including after a legacy rename.
Without it the legacy SID remains unassigned;
provisioning never guesses from root, SUDO_USER, the first passwd entry or UID
1000. Once initialized, a legacy binding cannot be added or reassigned. Existing
ordinary tokens/prefixes keep their current SID regardless. New lookup of a
server's own UID with a different mapped SID denies `LEGACY_CONFLICT`; this
does not claim migration for that prefix. Multiple preexisting interactive
prefixes with the same old local SID require separate migration review.

`--directory PATH` is a root-tool-only provisioning override: the directory
must already exist and pass all ancestor checks, and must contain protected
`sysrun.conf`. The production server always uses `/etc/wineexplorer`. Alternate
config directories in fixtures do not configure a production server. Setup
preserves an existing protected `admin_group=` choice, or accepts the root
provisioner's `WEX_ADMIN_GROUP`; sudo remains the compatibility default.

### Built-in Administrator (reserved RID 500)

`builtin_administrator=NAME` in the protected `sysrun.conf` (at most one line, S4
name grammar; a duplicate or invalid line makes the configuration invalid for sync
and lookup) names the native account that every sync, including the automatic
path/timer unit, maps with the reserved RID 500, the well-known built-in
Administrator SID `S-1-5-21-<machine>-500`. Setup writes it from
`WEX_BUILTIN_ADMINISTRATOR`, by default `administrator` (the account the package creates for Safe Mode C4;
`WEX_BUILTIN_ADMINISTRATOR=` with an empty value writes none; 2026-11-12), and preserves an existing line on
update; `wex-sysrun`
ignores the key. Rules:

* RID 500 is assigned once. While no record (active or tombstone) holds RID 500 and
  NAME is a local account, sync maps NAME with RID 500. If NAME already has an
  active counter-RID record, that record is retired once and replaced by a new
  record (new incarnation, new SID); data keyed to the old SID is not migrated.
* NAME must be a member of the administrator group, else sync fails and writes
  nothing. A legacy-bound NAME also fails.
* RID 500 is never reassigned: after NAME is retired, a recreated account of any
  name gets a counter RID. A rename keeps it (the record is unchanged).
* The parser accepts RID 500 for exactly one non-legacy record (the SID collision
  check covers tombstones). The S12 profile layout treats RID 500 as a mapped
  account (`server/wex_profile_storage.c`).

### wex-is-admin

`/usr/local/libexec/wineexplorer/wex-is-admin USER` answers whether USER is an
administrator with the server's own rule and parser (it compiles
`server/accounts.c`): `admin_group=` of the protected `sysrun.conf`, default
`sudo`, membership through `getgrouplist` including the primary group, two-way
NSS agreement. It needs no privileges and prints nothing. Exit status: 0
administrator; 1 not an administrator or not decidable (unknown user, root, NSS
disagreement, a duplicate or invalid key, a missing group, an unprotected
configuration); 2 usage error. Callers treat every nonzero status as "not an
administrator". Setup installs it beside `wex-accounts`; packaging provides
`wex-is-admin.bin`.

Sync enumerates at most 26214 local `/etc/passwd` candidates and requires canonical
`getpwnam_r`/`getpwuid_r` agreement, including primary GID, and unique names/UIDs.
The 1 MiB map size also bounds its records, including tombstones. Lookup scans
that map but does not enumerate the host passwd database: it checks only the
selected record against both NSS lookups. An unrelated duplicate UID is found
only if it changes the UID round trip; full ambiguity detection belongs to sync.
The bounded reentrant passwd/group buffers grow on ERANGE up to 1 MiB; lookup
fails closed if resolution exceeds that bound. A mapped local entry replaced
by a matching directory-only NSS identity between syncs is not detectable by
this lookup alone; lifecycle synchronization remains required.
Root is excluded. Directory-only NSS accounts are outside this local subset.
Records may include service users to reserve their identity, but lookup denies
accounts with empty shell or the standard false/nologin shells. This limited
shell exclusion is not a complete distro service-account eligibility policy;
PAM account checks and production supported-account policy remain later work.
NSS enumeration/round-trip errors fail the transaction without publishing.

Missing/name-changed/UID-changed active records become tombstones before new
records are added. Plain sync treats an unannounced rename conservatively as a
new identity. **Contract correction:** S1 requires a genuine rename to retain
the key, while the proposed plain name/UID comparison cannot distinguish that
from UID reuse. Use the explicit root-only `rename OLD NEW` immediately after
the host rename: it requires OLD absent and NEW holding the same UID, with no
active NEW mapping, and preserves key/SID. It is an authoritative lifecycle
assertion, never an inference from UID equality alone.
Before a host rename, stop `wex-accounts.path`, `wex-accounts.timer` and any
active `wex-accounts.service`, then perform the host rename and immediately run
`wex-accounts rename OLD NEW` as root. Restart the path and timer afterward.
This also applies to the legacy account; update any external provisioning
configuration that refers to its old name. The watcher must not sync between
the host rename and the authoritative rename command.

The accounts helper (`wex-accountsd`) cannot stop the watcher, and need not: before
it renames an account it leaves a note, `/var/lib/wex-accountsd/rename`, with both
names and the UID (`tools/wex-accounts/rename_note.h`). Every sync reads it after it
has read the accounts, so a sync that sees the new name finds the note too, and
applies the same rule as `rename OLD NEW`. The note goes when the map has the new
name or when it can no longer be true. While the old name is still there it counts
for ten minutes and until the next start (it names the boot): a rename that never
came must not wait for the next account with that UID. (Root's own `userdel` and
`useradd` with the same two names and UID within that time still pass for the
rename, as the paragraph below says of an account made again.) When it cannot be read, the
sync fails and is tried again. It counts only as a regular file of the
folder's owner that nobody else can write; it says nothing that the helper could not
do anyway, since the account of that UID stays the same one. The built-in
Administrator is never renamed this way.

Sync cannot detect an account deleted and recreated with the identical name
and UID between observations. Root lifecycle tooling must `retire NAME` before
recreation (or sync while the account is absent), then sync. Retirement does not
re-add a present account in the same transaction. Out-of-band useradd/userdel,
failed notifications and restored old maps are not magically detected. Root
administrators must serialize host lifecycle operations with this maintenance;
there is no cross-tool NSS/account-database transaction in S4. Until that
operational requirement and the later policy/registration gates are validated,
the provider must not be advertised for production credential elevation.

The S4 review fix deliberately removed `sync_account_map()` and its call from
`wexhost`'s `user_create()`: an unprivileged fork cannot execute root-only sync
successfully. This is an intentional production lifecycle correction, not S6
test code; do not restore that ineffective call. Provisioning performs the
initial/end-of-update sync and the root lifecycle path performs later syncs.
Wexhost does not invoke the root-only tool. On a running systemd host with
default paths, provisioning enables a root path unit watching `/etc/passwd`
and a one-minute retry timer, both calling the oneshot sync service. Package
installation stages these units. Alternate tool/config paths, non-systemd
systems and offline provisioning require equivalent root lifecycle integration;
the units use the default paths only. Sync is asynchronous, may fail or race
host account changes, and does not replace explicit retirement/rename handling.
Inspect the service journal and retry failures; it cannot make account creation
transactional with the authority.

The tool holds a nonblocking exclusive `.accounts.lock`, validated on its open
descriptor. It refuses an already-running writer. It writes a random O_EXCL
temporary file in the same checked directory, sets root:system-group 0640,
flushes and fsyncs it, renames it atomically, and fsyncs the directory. The
root-only `.accounts.initialized` guard prevents a missing map from silently
resetting RID/key history on reinstall. The first complete map is fsynced as
`.accounts.pending` before the guard; a root `sync` validates and publishes
those exact bytes if interrupted after the guard. An unguarded pending file is
discarded and initialization retried; an unguarded missing map is likewise
initialized by root sync. Provide the same `--legacy-user` choice if the first
attempt did not reach the guard. A guard with neither map nor
pending map still fails closed, because published history may have been lost.
Under the lock, exact random `.accounts-` temporary names are removed. A
post-rename directory-fsync failure reports failure even if a new map is visible;
re-read under the lock for recovery. Never remove tombstones or reset the counter.
Backup/rollback of this authority must preserve history; root disk rollback is
outside the lookup's ability to detect.

## Private lookup API

```c
enum wex_account_status lookup_account(const char *name, uid_t uid,
    uint64_t negotiated_caps, struct wex_account *result);
```

A non-NULL name selects name lookup; NULL selects UID lookup. Success returns
canonical name, UID, primary GID, binary 16-byte incarnation, five host-order SID
subauthorities (revision 1, NT authority 5), fresh administrator membership and
map generation. Administrator membership uses the one configured group and
`getgrouplist`, including primary and supplementary groups. A nonadministrator
returns success with administrator=0; that never grants eligibility.

Every failure zeroes the entire result. Status numbers, private to this API:

| Value | `WEX_ACCOUNT_` suffix | Meaning |
| --- | --- | --- |
| 0 | OK | Complete snapshot returned. |
| 1 | UNKNOWN | No mapped name/UID. |
| 2 | TOMBSTONED | Only historical records match. |
| 3 | NSS_MISMATCH | Active mapping no longer agrees with current local/NSS name/UID. |
| 4 | SID_COLLISION | Two records reserve the same SID. |
| 5 | MAP_UNREADABLE | Map I/O/allocation/read failure. |
| 6 | MAP_UNPROTECTED | Unsafe owner, writable mode, ancestor, symlink, type, group or hardlink. |
| 7 | MAP_INVALID | Malformed/oversized map/config, duplicate identity/key or invalid counter. |
| 8 | ADMIN_GROUP_MISSING | Configured administrator group unavailable. |
| 9 | NSS_ERROR | Local enumeration, NSS round trip or group expansion failed/ambiguous. |
| 10 | UNSUPPORTED | Mapped account outside the implemented shell subset. |
| 11 | LEGACY_CONFLICT | Legacy SID ambiguity or incompatible self/ordinary mapping. |
| 12 | CAPABILITY_MISSING | ACCOUNT_MAP_V1 bit 6 absent. |

An inaccessible/missing ancestor fails protection; inaccessible/missing map
contents fail unreadable. SID validation checks the entire map before returning
any account. Files must be regular, root-owned, not group/other writable,
single-linked and opened without following symlinks. The map must have the
configured system GID. On Linux, any extended POSIX access ACL on the map,
configuration, lock, marker or traversed directory is rejected, even a
read-only ACL; unsupported xattr filesystems are accepted, other xattr errors
fail closed. Non-Linux targets currently fail the ACL check closed. Directories
are traversed with checked open descriptors and openat; the server temporarily
uses the existing sysrun group helpers only
for this private lookup and restores the group on all exits.

This API is compiled but unused in the production server. Its capability
argument is a readiness gate, **not endpoint authentication**. Only later
authenticated registration may supply it. There is no new Wine request,
export, environment switch, capability advertisement or production test hook.
`WEX_ACCOUNTS_TEST` builds a standalone lab tool with fake passwd/group paths,
a simulated server UID, capability-denial control and lookup command. The
normal tool and server lack these overrides and commands.

## Qwen validation handoff

Run `sudo bash scripts/test_accounts_map.sh` only in the disposable Linux lab.
It builds production and test native tools, uses a root-owned `/run` fixture,
and changes no real accounts or system configuration. It covers first sync,
byte-idempotent resync, added/deleted/recreated accounts, reused UID, explicit
retirement/rename, both membership routes and an alternate configured group,
missing group, SID collision, duplicate NSS UID, malformed/oversized map, capability
denial, legacy self conflict, mode/owner/config/ancestor/symlink/hardlink tamper,
lost-map and lock-contention refusal, unsupported service shell, failure-output
clearing and production CLI hook rejection.

Performed here: source/path/cleanup review, Git whitespace checks and Git Bash
`bash -n` on setup, packaging and the new fixture. No test execution.
**Unverified:** native and Wine builds/linking; all test execution; libc/NSS EOF,
enumeration and allocation-failure behavior; actual primary/supplementary group
expansion (the fake group fixture covers logic only); server sysrun raise/drop
and wexsys read access; old filtered-admin/standard denial controls and both
client architectures; provisioning/package installation/updates and real
CreateUser notifications; lock contention; crashes, disk-full, RNG failure,
fsync/rename failure and initialization recovery; actual root-only permissions
and ACL inheritance; production artifact hook exclusion; out-of-band lifecycle
coordination and rollback recovery. No VM, WSL, build or runtime test was run.
