# B165: a named pipe made without a descriptor gets Windows' default

Design draft 1, 2026-11-29, for the reviewer's sign-off. KNOWN_BUGS B165 (reviewer, B159 review); X0's area. It comes
after B164 (the reviewer's order: B164 enforces the descriptors that exist; B165 changes every pipe made without one,
local and session 0's own, so it is its own measured change with its own client audit). Wine base: batch 1165's (B179
and X5 in), with B164 and B183 (claude/b183-proxy-sd-1165).

## The bug

`CreateNamedPipe` with a NULL security attribute (or one whose `lpSecurityDescriptor` is NULL) makes a pipe with no
descriptor in Wine's server (`obj->sd` NULL), so B159's and B179's check (`pipe_client_check`) lets everyone in with any
access. Windows gives such a pipe a default descriptor, and an anonymous pipe (`CreatePipe`) another one.

## Windows (measured 2026-11-29 on the host, Windows 11 build 26300, a Medium token; SIDs written as names)

| made by | descriptor |
| --- | --- |
| `CreateNamedPipe(..., NULL)` | `O:<user>G:<primary group>D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;<user>)(A;;FR;;;WD)(A;;FR;;;AN)` |
| `CreatePipe(&r, &w, NULL, 0)` | `O:<user>G:<primary group>D:(A;;FA;;;<user>)(A;;FA;;;SY)(A;;0x1200a9;;;<logon session>)`: the token's default DACL |

So a named pipe's default is the named pipe file system's own (full access for SYSTEM, Administrators and the creator,
`FILE_GENERIC_READ` for Everyone and anonymous), not the token's default DACL; an anonymous pipe gets the token's
default DACL, like any object made without a descriptor. B164's measured table already holds the consequence: another
account's write open of a NULL-descriptor pipe is refused (5), its read open and `MAXIMUM_ALLOWED` get 0x120089.

To measure before the code (host, black-box): the creator entry under an elevated token (the user or Administrators,
which is the token's owner then) and under a SYSTEM token (a service); whether the label is set (none seen at Medium).

## Design

1. **Server** (`server/named_pipe.c`, the create request): when a named pipe is made without a descriptor, the pipe
   gets the default above, built from the creating thread's token (owner the token's user, group its primary group;
   the creator entry the token's user, pending the elevated measurement). Only the first instance makes the pipe's
   descriptor (later instances are checked against it, B162), so the default is set once, at the pipe's creation.
2. **Anonymous pipes** (`CreatePipe`, kernelbase): Wine makes them as named pipes with a unique name. They get the
   token's default DACL instead: kernelbase passes the request with a flag (or an explicit descriptor built from
   `TokenDefaultDacl`), so the server does not apply the named default. The pipe's ends stay as they are (an anonymous
   pipe is opened by its creator only, then handed on by handle).
3. **No change to an explicit descriptor**, including an explicit NULL DACL (`D:NO_ACCESS_CONTROL`), which still opens
   to everyone, as on Windows.

## Client audit (before the code)

Every pipe Wine and WineExplorer make without a descriptor, who opens it, and whether the default lets them:

| pipe | made by | opened by | under the default | action |
| --- | --- | --- | --- | --- |
| a service's control pipe, plain prefix (`programs/services/services.c`, `sddl` NULL when there is no system role) | services.exe (the user) | the service (the same user) | the creator: full | none |
| a service's control pipe, system role | services.exe | the service's account | explicit already (`D:(A;;GA;;;SY)[(A;;GA;;;LS\|NS)]`) | none |
| msi's custom action pipe `msica_<pid>_<arch>` (`dlls/msi/custom.c`) | the msi process | the custom action server it starts (the same user; SYSTEM for a deferred no-impersonate action run by an elevated msiexec?) | the creator, SYSTEM: full | check who opens it under the system tier; an explicit descriptor (creator and SYSTEM) if any other account does |
| the console signal pipe (`dlls/kernelbase/console.c`, `inherit_attr` without a descriptor) | the console's process | its console host (the same user) | the creator: full | check the host's account under the system tier |
| anonymous pipes (`CreatePipe`) | any | the creator, then handed on | the token's default DACL (step 2) | none |
| WineExplorer's pipes (`src/`) | | | all made with explicit descriptors (wexaccounts' `D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12018b;;;WD)`, the broker's, the EventLog's) | none |

The audit is finished before the code: each "check" row is read from the source and, under the system tier, tried in
the suite (an msi install with a deferred no-impersonate action, `c7_msi`; a console program under the system role).

## Tests

- kernel32:pipe: a NULL-descriptor pipe's descriptor (`GetSecurityInfo`) is the default (the creator's SID in it);
  another account's write open is refused and its read open gets 0x120089 (a restricted token, as in B164's
  measurement); an anonymous pipe's descriptor is the token's default DACL;
- the existing suite sections that make pipes (s0_bridge, c7_msi, the service sections, the EventLog's) unchanged;
- 32-bit and 64-bit.

## Questions for the reviewer

1. The anonymous pipe's flag: a new create option bit in the request, or kernelbase building the token's default DACL
   itself (no protocol change)?
2. Under an elevated token Windows may use Administrators as owner; the creator entry: the token's user, or its owner?
   (To be measured; the design follows the measurement.)
