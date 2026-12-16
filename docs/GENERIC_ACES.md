# Generic rights in descriptors, and rights that imply others (BXSRV-1, BXSRV-6)

Design, 2026-12-16, accepted by the Session 0 review with three changes (C1 to C3, worked in below). Part 1 (the check) is
Wine `claude/bxsrv1-generic-aces` fdc78e1d, accepted. Part 2 (the stored form) is Wine `claude/bxsrv1-stored-form`, on part 1 and on
the checks of an ACL's sizes (BXSRV-7), since it copies every DACL by the size the ACL gives. Both on top of B297 (Wine
`claude/b293-system-token-2` ee123767).

## What Windows does

Measured on Windows 11 as a standard user, the same at 64 and 32 bit (`docs/probe-results/generic-aces-20261216.txt`).

**Storing** (`scripts/probe-generic-aces.c`, 24 object types; one DACL of 13 entries, given at creation and set later):

1. Generic rights in an allow or deny entry are replaced by the type's plain mapping. No implied rights are added: `GENERIC_READ` on a
   process is stored as 0x20410.
2. The mask is cut to the type's `GENERIC_ALL` mapping. On a mutex 0x2 is stored as 0. An entry with 0x1fffff, or with every bit that is
   not a generic right, is stored as exactly that mapping for every type, also where the type's valid rights are more: a section's
   becomes 0xf001f, without `SYNCHRONIZE`, and so do a token's, a key's, a keyed event's and a completion packet's (C2).
3. An inherit-only entry stays as given. Other flags do not matter: an inheritable entry is mapped in place, and stays one entry.
4. Giving the descriptor at creation and setting it later store the same. A window station was measured only with the descriptor set
   later: a standard user cannot make a named one, and without a name the call opens the one the logon already has. The probe leaves it
   out for that reason.

Files and folders (`scripts/probe-file-masks.c`, `docs/probe-results/file-masks-20261216.txt`) follow rules 1 to 4, and:

- What a new file or folder inherits is mapped and cut in the same way, also from an inherit-only entry.
- A folder that inherits an entry for folders whose mask this changes gets two: the mapped one for itself, and an inherit-only one with
  the mask as it was. An entry that needs no change stays one.
- If the result does not fit into an ACL (64 KiB), the create fails with `ERROR_BAD_INHERITANCE_ACL`.
- Of two equal entries only one is kept. Wine keeps both; the rights are the same.

**Checking** (`scripts/probe-implied-rights.c`, processes and threads; 18 descriptors, ten requests each):

5. The check compares exactly what was asked for, generic rights mapped plainly, with the entries.
6. The implied rights are added afterwards to what was granted, also to `MAXIMUM_ALLOWED` and also when an entry denies them.

| Type | Granted | Adds |
|---|---|---|
| process | `QUERY_INFORMATION` (0x400) | `QUERY_LIMITED_INFORMATION` (0x1000) |
| process | `SET_INFORMATION` (0x200) | `SET_LIMITED_INFORMATION` (0x2000) |
| process | `VM_OPERATION` and `VM_WRITE` (0x28) | `QUERY_LIMITED_INFORMATION` (0x1000) |
| thread | `QUERY_INFORMATION` (0x40) | `QUERY_LIMITED_INFORMATION` (0x800) |
| thread | `SET_INFORMATION` (0x20) | `SET_LIMITED_INFORMATION` (0x400) |
| thread | `SUSPEND_RESUME` (0x2) | `RESUME` (0x1000) |

Wine's `process_map_access` and `thread_map_access` have the same table. `rproc_map_access`, the one of session 0's process
stand-ins, lacked the 0x28 line.

7. A duplicate that asks for more than its source has is checked in the same way: from a handle with 0x1000, asking for 0x400 where
   the entry allows only 0x400 gives 0x1400, and asking for 0x1400 is refused. The same on a thread (C1).
8. A duplicate asked for with `MAXIMUM_ALLOWED` gets a handle without any rights. Wine gives the most allowed; left alone.

## What Wine does (ee123767, plain prefix)

**BXSRV-1.** Entries given explicitly keep their generic rights, for every type but files and new keys. `set_sd_defaults_from_token`
(`server/object.c`) maps only the default DACL (B297), and with the implied rights: 0x21410 where Windows has 0x20410.

**BXSRV-6, found here: the implied rights are added before the check.** `alloc_handle` maps the request with `map_obj_access`, so a
request for 0x400 asks for 0x1400. 166 of 210 rows equal Windows. The others:

- *Refused in Wine, granted on Windows.* An entry that allows just `PROCESS_QUERY_INFORMATION` does not let anybody open the process
  for it. The same for each line of the table above, and when a deny entry names only the implied right.
- *Granted in Wine, refused on Windows.* With `GENERIC_READ` in an allow entry, a request for 0x1000 alone is granted. Small: whoever
  has 0x400 has 0x1000.

**The two belong together.** Storing 0x20410 while the request still asks for 0x21410 would refuse opens that work today. That is
C1 of B297's review. Once the check follows rules 5 and 6, the plain mask is right, and B297's difference goes too.

## Proposed change

### 1. The check first

- A helper next to `map_obj_access`, `map_request_access( obj, access )`: the plain mapping for processes and threads, `map_obj_access`
  for every other type (a key's drops the WOW64 bits, a mailslot's has its own rules).
- `alloc_handle`, `alloc_global_handle`, `duplicate_handle` (the branch that checks) and `xproc_open` check the request mapped with it,
  and then add the implied rights to the result with `map_obj_access`. `sysrun_check_process_access` passes plain rights and drops
  the result, so it stays.
- `duplicate_handle` checks for the caller, then for the destination, and with `DUPLICATE_MAKE_GLOBAL` a third time in
  `alloc_global_handle`. The implied rights are added after the last check, or the next one would ask for them (C1).
- `process_map_access` also serves the process stand-ins, in place of `rproc_map_access`.
- `check_object_access` builds its mapping for those two types plainly, so that entries still carrying generic rights are read by
  rule 1.
- `protection_permits` (B238) keeps judging the final mask, with the implied rights in it.
- `duplicate_handle` compares with what the source handle holds before it checks. That comparison keeps the full mapping: a handle
  with 0x400 also has 0x1000.

### 2. Then the stored form

- `set_sd_defaults_from_token` maps every DACL it is given or takes from the token by rules 1 to 3. `map_default_dacl` becomes that one
  function. An existing DACL that is only carried over is not touched.
- The cut uses the type's `mapping.all` (rule 2), not `valid_access`: five types have `SYNCHRONIZE` in the second only.
- `x_default_creation_sd` (`server/session0_xsection.c`) goes. Both callers use an empty static descriptor, as `alpc.c` does.

- Types that are not measured (devices, the type objects, the shared graphics objects) get their generic rights mapped and no cut. The
  stand-ins for another server's processes and threads do not go through this function: their descriptor comes from there.
- The descriptors session 0 keeps for its files (`user.WINESD`) use the same mask rule when a file is created, for the DACL given and
  for what it inherits. One set with generic rights before this change is not mapped when it is read: it reads back as it was until its
  DACL is set again. The check maps it, so the access is right.

All 24 measured types already have Windows' mapping in the server, so no mapping changes.

### Not touched

- Files outside session 0: their descriptor is made from the mode.
- `AccessCheck` and the like: the caller gives the mapping.
- The mandatory label check uses the type's plain mapping already (B94).
- SACL entries. Not measured: setting them needs a privilege the probe did not have.

## Risks

- **Every process and thread open goes through the changed check.** It can only become wider in the refused rows above, and those are
  Windows' results. It becomes narrower in the rows of the second kind: a program that asks for 0x1000 where only `GENERIC_READ` is
  allowed is refused, as on Windows. Wine's own programs may rely on the old result, so c3, c4, s0_token, s0_xproc and
  s0_hardening have to run.
- **Our own descriptors.** Those the server or our programs give processes and threads may have been written for the old order. Each
  one has to be read; where one allows 0x400 and means 0x1000 too, it must say so.
- **Descriptors already in the registry** are mapped when a key's `#sd=` line is loaded, and saved mapped later (C3). The check mapped
  them before, so access does not change (tested, see below).
- **`SYNCHRONIZE` on those five types.** An entry that gives it by hand loses it. Measured on Windows 11 with an entry of 0x1fffff: an
  open or duplicate that asks for it is refused (error 5) for a section, a token and a key. Assumed, not measured, for a keyed event
  and a completion packet; their stored masks are measured like the others.
- **Session 0 and a user's server of different versions** do not occur: they come from one build.

## Tests

Part 1, on ee123767 with it (64 and 32 bit each):

- `probe-implied-rights`: 204 of 210 rows equal Windows (166 before). The other six are rule 8.
- `advapi32:security`, `test_implied_rights`: 14 opens and a duplicate. It passes on Windows 11 and fails on the build before.
- Suite `s0_token`: the rows of the probe for a standard user and in session 0, and the standard user's list of processes: its own open
  for 0x1000, 0x400 and 0x401, those of the system role for 0x1000 only, each with its image's name, the same as before.
- Suite `s0_xproc`, `s0_hardening`, `c3_std`, `c3_adm`, `c4_std`, `c4_control`, `c4_lease`, `c4_dwm`, `c4_dwm_popup` pass.
- `advapi32:security`, `kernel32:process`, `thread`, `toolhelp`, `sync`, `debugger`, `ntdll:om`, `thread`, `psapi:psapi_main` against the
  build before: no new failures.
- Not run: the protected process rules (lab builds only), `DUPLICATE_MAKE_GLOBAL`, the full suite.

Part 2, Wine `claude/bxsrv1-stored-form` 142d293c (64 and 32 bit each; the files' part follows below):

- `advapi32:security`, `test_stored_dacl_masks`: rules 1 to 4 on an event, a mutex, a process and a token. It passes on Windows 11 too.
- Suite `s0_token`: 40 rows of `probe-generic-aces`, for a standard user and in session 0, equal Windows 11's. The whole probe differs
  from Windows only for a file, a mailslot and a new key (two entries, B46), and in a token's control flags.
- `probe-implied-rights`: 204 of 210 rows, as with part 1.
- A key with an old `#sd=` line: the same access, mapped when loaded, saved mapped, unchanged by a second load and save.
- Suite `s0_xproc`, `s0_hardening`, `s0_hive`, `c3_std`, `c3_adm`, `c4_std`, `c4_control` pass.
- The module tests of part 1 against part 1's build: no new failures. `ntdll:reg`: none at all.
- The full probe and the key's load and save ran on an earlier build of part 2, the rest on 142d293c. Not run: the full suite.

Part 2 with the files (8888eb97), on the merge with B300, BXSRV-3 and BXSRV-6 (`claude/bxsrv1-b300-merge` a92753f4):

- Suite `s0_stored_sd`: the 65 entries of `probe-file-masks` equal Windows 11's, for files and folders, given, set later and inherited.
- Suite `s0_owner_rights`, `s0_token`, `s0_xproc`, `s0_hive`, `c3_std`, `c3_adm`, `c4_std`, `c4_control` pass.
- `advapi32:security` and `ntdll:reg`: no failures. `ntdll:om`: the same two as before.
- With BXSRV-8 (86b1051b), without which a new key's DACL over 64 KiB would be written past its end:
  `s0_token`, `s0_hive`, `s0_hardening`, `s0_stored_sd` pass; `advapi32:security`, `advapi32:registry`, `ntdll:reg`: no failures.
- Not tested: the inherited ACL that does not fit. The lab's file system is not expected to hold a descriptor that large.

## The review's answers

1. The check first, then the stored form, as two commits.
2. Cutting deny entries is right: the allow entries are cut as well, so nothing can grant such a bit.
3. The two entries of a new registry key (the mapped one and an inherit-only copy, B46) stay, where Windows keeps one. The rights come
   out the same.
