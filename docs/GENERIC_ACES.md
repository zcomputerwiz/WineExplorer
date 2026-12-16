# Generic rights in descriptors, and rights that imply others (BXSRV-1, BXSRV-6)

Design, 2026-12-16, for the Session 0 review. Nothing is written yet. On top of B297 (Wine `claude/b293-system-token-2` ee123767).

## What Windows does

Measured on Windows 11 as a standard user, the same at 64 and 32 bit (`docs/probe-results/generic-aces-20261216.txt`).

**Storing** (`scripts/probe-generic-aces.c`, 15 object types; one DACL of 11 entries, given at creation and set later):

1. Generic rights in an allow or deny entry are replaced by the type's plain mapping. No implied rights are added: `GENERIC_READ` on a
   process is stored as 0x20410.
2. The mask is cut to the rights the type has. On a mutex 0x2 is stored as 0.
3. An inherit-only entry stays as given. Other flags do not matter: an inheritable entry is mapped in place, and stays one entry.
4. Giving the descriptor at creation and setting it later store the same.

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

Wine's `process_map_access` and `thread_map_access` have the same table.

## What Wine does (ee123767, plain prefix)

**BXSRV-1.** Entries given explicitly keep their generic rights, for every type but files and new keys. `set_sd_defaults_from_token`
(`server/object.c`) maps only the default DACL (B297), and with the implied rights: 0x21410 where Windows has 0x20410.

**BXSRV-6, found here: the implied rights are added before the check.** `alloc_handle` maps the request with `map_obj_access`, so a
request for 0x400 asks for 0x1400. 147 of 180 rows equal Windows. The others:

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
- `alloc_handle`, `duplicate_handle` (the branch that checks), `xproc_open` and the other callers that check a process or thread map
  the request with it, call `check_object_access`, and then add the implied rights to the result with `map_obj_access`.
- `check_object_access` builds its mapping for those two types plainly, so that entries still carrying generic rights are read by
  rule 1.
- `protection_permits` (B238) keeps judging the final mask, with the implied rights in it.
- `duplicate_handle` compares with what the source handle holds before it checks. That comparison keeps the full mapping: a handle
  with 0x400 also has 0x1000.

### 2. Then the stored form

- `set_sd_defaults_from_token` maps every DACL it is given or takes from the token by rules 1 to 3. `map_default_dacl` becomes that one
  function. An existing DACL that is only carried over is not touched.
- The cut uses `valid_access | mapping.all` of the type. `named_pipe_type`'s `valid_access` alone lacks the file rights.
- `x_default_creation_sd` (`server/session0_xsection.c`) goes. Both callers use an empty static descriptor, as `alpc.c` does.

All 15 measured types already have Windows' mapping in the server, so no mapping changes.

### Not touched

- Files: their descriptor is made from the mode, and the stored one is mapped already (BWO-5).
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
- **Descriptors already in the registry** stay as they are. The check still maps them, so access does not change.
- **Session 0 and a user's server of different versions** do not occur: they come from one build.

## Tests

- `advapi32:security`: rules 1 to 4 on an event, a mutex, a process and a token; rules 5 and 6 on a process and a thread.
- The two probes in suite section `s0_token`, compared with the Windows rows, as a linked user and in session 0.
- `advapi32:security`, `kernel32:process`, `ntdll:om` and `kernel32:sync` against the build before, both widths.

## Questions for the review

1. Is the order right: check first, then the stored form, as two commits on one branch?
2. Rule 2 drops bits from a deny entry that the type does not have. They can never match a request, so nothing is lost. Agreed?
3. A new registry key given an inheritable entry with generic rights gets two entries in Wine (the mapped one and an inherit-only copy,
   B46) where Windows keeps one, mapped. The rights come out the same. Leave it, as a note in the row?
