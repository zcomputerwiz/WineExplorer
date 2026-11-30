# B164: a bridged pipe open is checked with the client's own access

Design draft 1, 2026-11-29, for the reviewer's sign-off. KNOWN_BUGS B164 (reviewer, B162 review); X0's area. Wine base:
the bridge as in batch 1164 (`claude/bridge-session-services` 8d7fb771, on development 5e66a811).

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
   one (the next free number when this lands: X5 takes 10, so 11 unless the orchestrator says otherwise); a server and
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
5. **What may change for clients.** A client that opens a session 0 pipe with `GENERIC_WRITE` now asks for
   `FILE_APPEND_DATA`, which is `FILE_CREATE_PIPE_INSTANCE` for a pipe (the type's write mapping includes it): a pipe
   whose descriptor does not grant it refuses that client, as the same open from session 0 itself already does since
   B159. Before the code, every client of a bridged pipe is checked for the access it opens with: svcctl (rpcrt4's
   ncacn_np client), eventlog (L2's advapi32), accounts (H1), wexelevate.r9 (the agent), msi's custom action endpoint
   and the services' ncalrpc endpoints (B167 descriptors). A client that asks for more than it uses is narrowed to what
   it uses (as Windows clients must be, see below); none may need a wider descriptor.

## Windows

On Windows the client's open is checked against the pipe's descriptor with the client's own access, and the default
descriptor gives Everyone read only, so another account's `GENERIC_WRITE` open of a pipe made with a NULL descriptor is
refused (Microsoft's documentation of named pipe security; B165 is Wine's missing default). To measure before the code,
with the orchestrator's OK, on the lab Windows VM: a pipe server under one account (NULL descriptor, and one granting
Everyone `0x12019b`), a client under another account opening with `GENERIC_READ`, `GENERIC_READ|GENERIC_WRITE`,
`FILE_READ_DATA|FILE_WRITE_DATA`, `MAXIMUM_ALLOWED`, and the granted access read back with `NtQueryObject`. The rows
become the tests' expectations.

## Tests (suite section s0_bridge, a probe of the session's standard user)

- a session 0 pipe whose descriptor grants Everyone read only: a read-only open succeeds (refused before), a read and
  write open is refused;
- a pipe granting `0x12019b`: `GENERIC_READ|GENERIC_WRITE` is refused (`FILE_CREATE_PIPE_INSTANCE`),
  `FILE_READ_DATA|FILE_WRITE_DATA` succeeds; the handle's access (`NtQueryObject`) is what was asked;
- `MAXIMUM_ALLOWED`: the handle's access is what session 0 granted, not more; `DuplicateHandle` to `WRITE_DAC` fails;
- a pipe shared for read only: a read-only open succeeds, a write open is refused (sharing);
- the existing rows (svcctl, eventlog, accounts, the broker, msi, the B173 refusal) unchanged.

## Questions for the reviewer

1. Handle narrowing by a descriptor on the client end (4a), or a create_file hook (4b)?
2. Should session 0 refuse `WRITE_DAC`, `WRITE_OWNER` and `ACCESS_SYSTEM_SECURITY` on a bridged open outright, as
   meaningless for a proxy end, or leave them to the descriptor (Windows leaves them to the descriptor)?
3. B165 (a NULL descriptor gives no default DACL) changes what step 3 grants for such pipes. B165 first, or
   independent?
