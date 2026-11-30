# B164: a bridged pipe open is checked with the client's own access

Design draft 2, 2026-11-29 (draft 1 plus the Windows measurement and its consequence, step 5), for the reviewer's
sign-off. Session link version 11 is reserved for it (the orchestrator). KNOWN_BUGS B164 (reviewer, B162 review);
X0's area. Wine base: the bridge as in batch 1164 (`claude/bridge-session-services` 8d7fb771, on development 5e66a811).

## The bug

A program in a session opens `\pipe\WexSession0\<name>`; its server sends the PIPE request to session 0
(`session0_open_pipe`, `WEX_SESSION0_PIPE`), and session 0 joins the pipe in `pipe_bridge_accept`. That check uses a
fixed mask, `FILE_GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES` (before B159, `FILE_GENERIC_WRITE`), not what
the client asked for:

- a client that asks for less (read only) is refused where the pipe's descriptor grants what it asked for;
- a client that asks for more (`WRITE_DAC`, `FILE_CREATE_PIPE_INSTANCE`, `MAXIMUM_ALLOWED`) is checked for the fixed
  mask only, and its handle in the session (the local client end, `create_pipe_client`) carries whatever it asked
  for: nothing session 0 checked;
- the sharing check demands both `FILE_SHARE_READ` and `FILE_SHARE_WRITE`, where a local open needs only the one that
  matches the access (`named_pipe_open_file`).

A local open has done it right since B159: `map_obj_access( &pipe->obj, access )` with the pipe type's file mapping,
then `check_object_access` against the pipe's descriptor, and the sharing check by the generic bits asked for.

## Principle

**A bridged open is checked in session 0 exactly as a local open is checked in the pipe's own server**, with the
client's request, and the handle in the session never carries more than session 0 granted.

## Design

1. **Wire.** The PIPE request carries the client's access after the opener's process id (4 bytes, the value
   `named_pipe_open_file` received, generic bits and `MAXIMUM_ALLOWED` as asked). `WEX_SESSION0_VERSION` goes up by
   one, to 11 (reserved; X5 takes 10); a server and
   session 0 of different versions do not link, as for every earlier change of the link protocol. PIPE_WAIT carries
   nothing new (no instance, no access).
2. **Holder** (the session's server): `named_pipe_open_file` passes `access` to `pipe_bridge_open_remote`, which passes
   it to `session0_open_pipe`. The B147 check (no open below impersonation level) stays where it is.
3. **Session 0** (`pipe_bridge_accept`): the fixed mask goes. With the access received:
   - the sharing check as in `named_pipe_open_file` (`GENERIC_READ` needs `FILE_SHARE_READ`, `GENERIC_WRITE`
     `FILE_SHARE_WRITE`), so a read-only client of a read-shared pipe gets in;
   - `checked = map_obj_access( &pipe->obj, access )`, `check_object_access( token, &pipe->obj, &checked )` with the
     link-bound token (B132) as now; `MAXIMUM_ALLOWED` gives what the descriptor grants;
   - the rule 3 pipes (a session's system role only) and the per-session-service refusal (B173) stay before it.
   The reply's `value` (unused for PIPE today) carries the granted access.
4. **The handle in the session.** The holder must not hand out more than session 0 granted. `pipe_bridge_open_remote`
   gets the granted access back from `session0_open_pipe` and keeps it on the client end; the handle's access is
   narrowed to it where the handle is made. Two ways, the first preferred:
   - a) the client end's own object gets a descriptor granting exactly the granted rights to everyone (as X5's holder
     section does, `section_set_sd`), so the ordinary handle check (`alloc_handle`) refuses a request beyond it and
     resolves `MAXIMUM_ALLOWED` to it. No change outside named_pipe.c;
   - b) a narrowing hook in the create_file path for bridged ends. More general, but it touches file.c.
   A request session 0 refused never reaches the holder's handle (the open fails with session 0's status).
5. **The client open's own rules (measured, below), in one helper for both paths.** Windows checks a client open with
   the mapped request plus `SYNCHRONIZE | FILE_READ_ATTRIBUTES`, **without** `FILE_CREATE_PIPE_INSTANCE`
   (`FILE_APPEND_DATA`, which `GENERIC_WRITE` brings): that bit is never checked against the descriptor on a client
   open, yet the handle gets it (a client end cannot make instances with it: instances are made on the name, checked
   apart, B162). So a `GENERIC_WRITE` client of a `0x12019b` pipe gets in on Windows, and Wine's local open (B159)
   refuses it today: the same deviation as the bridge's. A helper `pipe_client_check( token, pipe, access, &granted )`
   does it for `named_pipe_open_file` and `pipe_bridge_accept` alike: map, drop `FILE_CREATE_PIPE_INSTANCE` from the
   check, add `SYNCHRONIZE | FILE_READ_ATTRIBUTES`, check (resolving `MAXIMUM_ALLOWED`), then give back what was asked
   (the instance bit included) or, for `MAXIMUM_ALLOWED`, what the descriptor grants. No client of a bridged pipe
   (svcctl, eventlog, accounts, wexelevate.r9, msi's custom action endpoint, the services' ncalrpc endpoints) then
   needs a wider descriptor; each is still checked once against the new rows.

## Windows

Measured 2026-11-29 on the Windows host (Windows 11, build 26300; a black-box probe in one process: a pipe instance per
attempt, the client open by `CreateFile`, the handle's access by `NtQueryObject(ObjectBasicInformation)`). "Other" is
the same user with a restricted token (the user's SID and Administrators deny-only), so only Everyone-type ACEs apply;
"anonymous" impersonates the anonymous token. Granted access in hex, or the error:

| request | NULL descriptor: creator | other | anonymous | `D:(A;;0x12019b;;;WD)`: creator | other | anonymous |
| --- | --- | --- | --- | --- | --- | --- |
| `GENERIC_READ` | 120089 | 120089 | 120089 | 120089 | 120089 | 5 |
| `GENERIC_READ\|GENERIC_WRITE` | 12019f | 5 | 5 | 12019f | 12019f | 5 |
| `GENERIC_WRITE` | 120196 | 5 | 5 | 120196 | 120196 | 5 |
| `FILE_READ_DATA\|FILE_WRITE_DATA` | 100083 | 5 | 5 | 100083 | 100083 | 5 |
| `FILE_GENERIC_READ\|FILE_WRITE_DATA` | 12008b | 5 | 5 | 12008b | 12008b | 5 |
| `MAXIMUM_ALLOWED` | 1f01ff | 120089 | 120089 | 16019b | 12019b | 5 |
| `READ_CONTROL\|WRITE_DAC` | 160080 | 5 | 5 | 160080 | 5 | 5 |
| `FILE_CREATE_PIPE_INSTANCE` | 100084 | 100084 | 100084 | 100084 | 100084 | 5 |

What it shows:

- the default descriptor (B165) gives Everyone and anonymous read: their write opens fail with 5;
- every grant carries `SYNCHRONIZE | FILE_READ_ATTRIBUTES` (0x100080) besides the request;
- `FILE_CREATE_PIPE_INSTANCE` (4) is not checked on a client open: `GENERIC_WRITE` (0x120196, which has it) gets into
  a `0x12019b` pipe, and a bare 4 is granted wherever the client may read the attributes;
- `MAXIMUM_ALLOWED` gives what the descriptor grants (the owner's implicit `READ_CONTROL | WRITE_DAC` for the creator,
  0x16019b on the `0x12019b` pipe).

The rows are the tests' expectations, for local and bridged opens alike. (The lab VM was offered for this and not
needed: the restricted token stands in for another account.)

## Tests (suite section s0_bridge, a probe of the session's standard user)

- a session 0 pipe whose descriptor grants Everyone read only: a read-only open succeeds (refused before), a read and
  write open is refused;
- a pipe granting `0x12019b`: `GENERIC_READ|GENERIC_WRITE` succeeds with 0x12019f (the instance bit unchecked),
  `READ_CONTROL|WRITE_DAC` is refused; the handle's access (`NtQueryObject`) is the table's, locally and bridged;
- `MAXIMUM_ALLOWED`: the handle's access is what session 0 granted, not more; `DuplicateHandle` to `WRITE_DAC` fails;
- a pipe shared for read only: a read-only open succeeds, a write open is refused (sharing);
- the existing rows (svcctl, eventlog, accounts, the broker, msi, the B173 refusal) unchanged.

## Questions for the reviewer

1. Handle narrowing by a descriptor on the client end (4a), or a create_file hook (4b)?
2. Should session 0 refuse `WRITE_DAC`, `WRITE_OWNER` and `ACCESS_SYSTEM_SECURITY` on a bridged open outright, as
   meaningless for a proxy end, or leave them to the descriptor (Windows leaves them to the descriptor)?
3. B165 (a NULL descriptor gives no default DACL) changes what step 3 grants for such pipes. B165 first, or
   independent?
