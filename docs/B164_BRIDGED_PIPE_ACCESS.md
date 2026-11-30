# B164: a bridged pipe open is checked with the client's own access

Design draft 3, 2026-11-29 (draft 2 plus the reviewer's decisions and conditions, and the C6 measurement): signed
off with conditions; the client audit (C3) is done (no client needs narrowing). Session link version 11 is reserved for it
(the orchestrator). KNOWN_BUGS B164 (reviewer, B162 review); X0's area. Wine base: the bridge as in batch 1164
(`claude/bridge-session-services` 8d7fb771, on development 5e66a811).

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
4. **The handle in the session** (the reviewer's Q1, Q2, C1). The holder never hands out more than session 0 granted:
   - `pipe_bridge_open_remote` gets the granted access back from `session0_open_pipe` and intersects it with its own
     mapped request (unless `MAXIMUM_ALLOWED`), as `x_object_result` does: session 0 is trusted, the check is cheap
     and catches our own bugs;
   - a bridged client end gets **its own descriptor** (a field on the end, set in `pipe_bridge_open_remote`, granting
     exactly that access to everyone, as X5's `section_set_sd`); `pipe_end_get_sd` and `pipe_client_sd` (B159) return
     it when set, so the handle check (`alloc_handle`) narrows the handle and resolves `MAXIMUM_ALLOWED` to it. Today
     every end of a pipe shares the pipe's descriptor; a bridged end's must not, since each bridged client may have been
     granted a different mask. No file.c hook;
   - `WRITE_DAC`, `WRITE_OWNER` and `ACCESS_SYSTEM_SECURITY` on a proxy end could only change the proxy, never session
     0's pipe (a silent no-op claiming success). Session 0 checks the full request as Windows does, so a denial matches
     Windows; the holder then drops the three from `MAXIMUM_ALLOWED`, fails an explicit request for one with
     `STATUS_ACCESS_DENIED` (a FIXME once), and `set_sd` on a bridged end gives `STATUS_ACCESS_DENIED`. A deviation
     for STOCK_CHANGES: on Windows the creator's `MAXIMUM_ALLOWED` gets `WRITE_DAC` (the 0x16019b row);
   - the holder's proxy pipe (the local `named_pipe` standing for session 0's, `s0_name` set) has the default
     descriptor and decides nothing: `named_pipe_open_file` sends a session 0 pipe's open to session 0 before any local
     check, and session 0's check is the only one;
   - `NtQuerySecurityObject` on a bridged end shows the per-end descriptor (a documented deviation: Windows shows the
     server pipe's).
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

More descriptors, the creator's opens (the owner, whose implicit `READ_CONTROL | WRITE_DAC` still need 0x100080):

| request | `0x3` | `0x100003` | `0x100083` | `0x12018b` |
| --- | --- | --- | --- | --- |
| `FILE_READ_DATA\|FILE_WRITE_DATA` | 5 | 5 | 100083 | 100083 |
| `GENERIC_READ` | 5 | 5 | 5 | 120089 |
| `GENERIC_WRITE` | 5 | 5 | 5 | 5 (no `FILE_WRITE_EA`) |
| `FILE_GENERIC_READ\|FILE_WRITE_DATA` | 5 | 5 | 5 | 12008b |
| `MAXIMUM_ALLOWED` | 5 | 5 | 160083 | 16018b |
| `READ_CONTROL\|WRITE_DAC` | 5 | 5 | 160080 | 160080 |
| `FILE_CREATE_PIPE_INSTANCE` | 5 | 5 | 100084 | 100084 |

So `SYNCHRONIZE | FILE_READ_ATTRIBUTES` are checked, not only granted: without them nothing opens, `MAXIMUM_ALLOWED` and
the owner's implicit rights included.

The instance bit granted unchecked gives no authority (the reviewer's C6): a client handle opened with only
`FILE_CREATE_PIPE_INSTANCE` gets 5 from `WriteFile`, `ReadFile` and `SetNamedPipeHandleState`, the creator's and
another account's, on the NULL and the `0x12019b` pipe; a further instance by name follows the descriptor (B162: the
creator on the NULL pipe makes one, nobody on `0x12019b`). In Wine a pipe end has no Unix fd, so `NtWriteFile`'s
`FILE_APPEND_DATA` fallback ends in the server's write request, which needs `FILE_WRITE_DATA`; kernel32's rows prove
it locally (B179), s0_bridge's bridged.

The rows are the tests' expectations, for local and bridged opens alike. (The lab VM was offered for this and not
needed: the restricted token stands in for another account.)

## Client audit (the reviewer's C3)

Each client of a bridged pipe, the access it opens with (from its source, Wine 1164 a8585085 and WE master 5248f51f),
and what the pipe's descriptor grants it under `pipe_client_check` (checked: the mapped request without the instance
bit, plus 0x100080). No client opens with `WRITE_DAC`, `WRITE_OWNER` or `ACCESS_SYSTEM_SECURITY`; none needs narrowing.

| client | pipe (its descriptor) | opens with | checked | result |
| --- | --- | --- | --- | --- |
| rpcrt4 ncacn_np and ncalrpc (`RPC_PIPE_CLIENT_ACCESS`, rpc_transport.c) | `svcctl` and the services' endpoints (B167: Everyone `0x12019b`) | `FILE_GENERIC_READ\|FILE_WRITE_DATA\|FILE_WRITE_ATTRIBUTES` (0x12018b) | 0x12018b | granted |
| netapi32's svcctl open (wexaccounts.c) | `svcctl` (Everyone `0x12019b`) | `GENERIC_READ\|GENERIC_WRITE` | 0x12019b | granted (refused locally today: B179) |
| netapi32's accounts client (wexaccounts.c) | `accounts` (`D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12018b;;;WD)`) | `GENERIC_READ\|FILE_WRITE_DATA\|FILE_WRITE_ATTRIBUTES` | 0x12018b | granted |
| the session agent (wexelevate standard.c) | `wexelevate.r9` (`D:P(A;;GA;;;SY)(A;;0x12018b;;;AU)`, rule 3) | `GENERIC_READ\|FILE_WRITE_DATA\|FILE_WRITE_ATTRIBUTES` | 0x12018b | granted |
| the EventLog clients (the suite's probe; L2's advapi32 to come) | `eventlog` (`D:P(A;;0x12018b;;;WD)(A;;GA;;;SY)`) | `GENERIC_READ\|FILE_WRITE_DATA\|FILE_WRITE_ATTRIBUTES` (eventlog-probe.c; L2 should do the same) | 0x12018b | granted |
| msi's custom action client (rpcrt4 ncalrpc) | msi's endpoint (B173: `O:user D:(A;;GA;;;user)(A;;GA;;;SY)`) | 0x12018b | 0x12018b | granted (the user) |

## Tests (suite section s0_bridge, a probe of the session's standard user)

- a session 0 pipe whose descriptor grants Everyone read only: a read-only open succeeds (refused before), a read and
  write open is refused;
- a pipe granting `0x12019b`: `GENERIC_READ|GENERIC_WRITE` succeeds with 0x12019f (the instance bit unchecked),
  `READ_CONTROL|WRITE_DAC` is refused; the handle's access (`NtQueryObject`) is the table's, locally and bridged;
- `MAXIMUM_ALLOWED`: the handle's access is what session 0 granted, not more; `DuplicateHandle` to `WRITE_DAC` fails;
- a pipe shared for read only: a read-only open succeeds, a write open is refused (sharing);
- Q2: an explicit `WRITE_DAC` open is refused (5); a `MAXIMUM_ALLOWED` handle has no `WRITE_DAC`; `SetSecurityInfo`
  on a bridged handle fails;
- C6: a handle with only `FILE_CREATE_PIPE_INSTANCE` cannot write, read or set the pipe's state (5 each);
- `NtQuerySecurityObject` on a bridged end gives the per-end descriptor;
- one 32-bit client;
- the existing rows (svcctl, eventlog, accounts, the broker, msi, the B173 refusal) unchanged.

## The reviewer's decisions (draft 1 and 2: GO with conditions)

- Q1: a descriptor on the bridged end itself (step 4); no file.c hook.
- Q2: refused on a proxy end (step 4), a STOCK_CHANGES deviation.
- Q3: independent, B164 first. B165 (a NULL descriptor's default DACL) changes every NULL-descriptor pipe, local and
  session 0's own; it is its own measured change with its own client audit (session 0 services that make
  NULL-descriptor pipes and expect session users to write would break).
- C1 holder intersection (step 4); C2 settled by the host measurement; C3 the audit table above, before the code;
  C4 link version 11, reserved by the orchestrator; C5 the tests above; C6 the instance bit's rows (Windows above).
- The local half of step 5 goes first, alone: B179 (KNOWN_BUGS), Wine `claude/b179-pipe-client-access`, for the batch
  after 1164; the bridge's use of `pipe_client_check` follows here.
