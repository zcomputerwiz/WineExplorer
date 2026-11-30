# B165: a named pipe made without a descriptor gets Windows' default

Design draft 3, 2026-11-29 (draft 2 plus the four-token measurement: the creator entry is the token's owner):
signed off with conditions. KNOWN_BUGS B165 (reviewer, B159 review); X0's area. It comes after B164 (the reviewer's
order: B164 enforces the descriptors that exist; B165 changes every pipe made without one, local and session 0's own,
so it is its own measured change with its own client audit). Wine base: batch 1165's (B179 and X5 in), with B164 and
B183 (claude/b183-proxy-sd-1165).

## The bug

`CreateNamedPipe` with a NULL security attribute (or one whose `lpSecurityDescriptor` is NULL) makes a pipe with no
descriptor in Wine's server (`obj->sd` NULL), so B159's and B179's check (`pipe_client_check`) lets everyone in with any
access. Windows gives such a pipe a default descriptor, and an anonymous pipe (`CreatePipe`) another one.

## Windows (measured 2026-11-29 on the host, Windows 11 build 26300, a Medium token; SIDs written as names)

| made by | descriptor |
| --- | --- |
| `CreateNamedPipe(..., NULL)`, Medium | `O:<user>G:<primary group>D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;<user>)(A;;FR;;;WD)(A;;FR;;;AN)` |
| the same while impersonating a Low copy of the token | the same, plus `S:(ML;;NW;;;LW)`: the effective token decides, its label is written |
| `CreatePipe(&r, &w, NULL, 0)` | `O:<user>G:<primary group>D:(A;;FA;;;<user>)(A;;FA;;;SY)(A;;0x1200a9;;;<logon session>)`: the token's default DACL |

On the lab Windows 10 VM (22H2, with the orchestrator's OK; the probe run elevated through UAC, and as SYSTEM from a
one-shot scheduled task, deleted after):

| token | `CreateNamedPipe(..., NULL)` | `CreatePipe(NULL)` |
| --- | --- | --- |
| elevated administrator | `O:BAG:<group>D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;BA)(A;;FR;;;WD)(A;;FR;;;AN)` | `O:BA...D:(A;;FA;;;BA)(A;;FA;;;SY)(A;;0x1200a9;;;<logon>)` |
| the same, impersonating a Low copy | as above plus `S:(ML;;NW;;;LW)` | |
| SYSTEM (a scheduled task) | `O:SYG:SYD:(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;SY)(A;;FR;;;WD)(A;;FR;;;AN)` | `O:SYG:SYD:(A;;FA;;;SY)(A;;RC;;;OW)(A;;FA;;;<the task's service SID>)` |

So **the creator entry is the token's owner** (`TokenOwner`: the user at Medium, Administrators when elevated, SYSTEM
for SYSTEM), the owner of the pipe the same; a label is written only below Medium (Low: `ML;;NW;;;LW`); an anonymous
pipe's DACL is the token's default DACL in every case.

So a named pipe's default is the named pipe file system's own (full access for SYSTEM, Administrators and the creator,
`FILE_GENERIC_READ` for Everyone and anonymous), not the token's default DACL; an anonymous pipe gets the token's
default DACL, like any object made without a descriptor. B164's measured table already holds the consequence: another
account's write open of a NULL-descriptor pipe is refused (5), its read open and `MAXIMUM_ALLOWED` get 0x120089.

## Design (draft 2: the reviewer's answers)

1. **Server** (`server/named_pipe.c`, the create request): when a named pipe is made without a descriptor, the pipe
   gets the default above, built from **the effective token** (the creating thread's impersonation token if it has
   one, else the process's: a service that creates a pipe while impersonating a client makes that client the creator,
   as the Low row shows): owner and group as for any creation from that token, the creator entry the token's owner
   (measured: the user at Medium, Administrators elevated, SYSTEM for SYSTEM), and the token's mandatory label when it
   is below Medium. Only the first instance makes the pipe's descriptor (later instances are checked against
   it, B162), so the default is set once, at the pipe's creation.
2. **Anonymous pipes** (`CreatePipe`, kernelbase/sync.c; the reviewer's Q1): when `lpSecurityAttributes` or its
   `lpSecurityDescriptor` is NULL, kernelbase passes an explicit descriptor whose DACL is the token's
   `TokenDefaultDacl`, without owner or group (the server fills them from the token, as for any creation). No protocol
   change: Windows' rule is named against unnamed object, and Wine's anonymous pipes only look named (unique names),
   so kernelbase holds that knowledge. Every caller of `CreatePipe` gets it: msvcrt's `_pipe` (file.c:2276, its `sa`
   has no descriptor), cmd (wcmdmain.c:4720), wshom.ocx (shell.c), appxdeploymentclient (stage.c:221, `sa` with no
   descriptor), and the console plumbing that uses it.
3. **No change to an explicit descriptor**, including an explicit NULL DACL (`D:NO_ACCESS_CONTROL`), which still opens
   to everyone, as on Windows.
4. **Through the session 0 bridge nothing changes** (the reviewer's C3): a session reaches only rpcrt4's endpoints
   (explicit since B167) and the listed pipes (svcctl, eventlog, accounts, wexelevate.r9, msi's endpoint; all
   explicit, B164's audit), so no cross-session client loses write access because of B165.

## Client audit (before the code)

Every pipe Wine and WineExplorer make without a descriptor, who opens it, and whether the default lets them:

| pipe | made by | opened by | under the default | action |
| --- | --- | --- | --- | --- |
| a service's control pipe, plain prefix (`programs/services/services.c`, `sddl` NULL when there is no system role) | services.exe (the user) | the service (the same user) | the creator: full | none |
| a service's control pipe, system role | services.exe | the service's account | explicit already (`D:(A;;GA;;;SY)[(A;;GA;;;LS\|NS)]`) | none |
| msi's custom action pipe `msica_<pid>_<arch>` (`dlls/msi/custom.c`) | the msi process | the custom action server it starts (the same user; SYSTEM for a deferred no-impersonate action run by an elevated msiexec?) | the creator, SYSTEM: full | check who opens it under the system tier; an explicit descriptor (creator and SYSTEM) if any other account does |
| the console signal pipe (`dlls/kernelbase/console.c`, `inherit_attr` without a descriptor) | the console's process | its console host (the same user) | the creator: full | check the host's account under the system tier |
| anonymous pipes (`CreatePipe`) | any | the creator, then handed on | the token's default DACL (step 2) | none |
| rpcrt4's ncalrpc and ncacn_np endpoints (`rpc_transport.c`, `listen_sd` set on both paths from B167's endpoint descriptor) | the server | its clients | explicit | none |
| the EventLog's pipes (`dlls/wevtsvc/wevtsvc.c:1000`) | session 0's EventLog | its clients | explicit (`D:P(A;;0x12018b;;;WD)(A;;GA;;;SY)`) | none |
| kernel32's `CreateNamedPipeA` (`kernel32/sync.c`), kernelbase's `CreateNamedPipeW` (`kernelbase/sync.c`) | pass-through | | the caller's attribute | none |
| `NtCreateNamedPipeFile` (ntdll, wow64's thunk) | pass-through | | the caller's descriptor | none |
| `CreatePipe` callers: msvcrt `_pipe`, cmd, wshom.ocx, appxdeploymentclient | the caller | the caller, then by handle | the token's default DACL (step 2) | none |
| WineExplorer's pipes (`src/`) | | | all made with explicit descriptors (wexaccounts' `D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12018b;;;WD)`, the broker's, the EventLog's) | none |

The audit is finished before the code: each "check" row is read from the source and, under the system tier, tried in
the suite (an msi install with a deferred no-impersonate action, `c7_msi`; a console program under the system role).

## Tests (the reviewer's C4)

- kernel32:pipe: a NULL-descriptor pipe's descriptor (`GetSecurityInfo`) is the default (the creator's SID in it);
  another account's write open is refused and its read open gets 0x120089 (a restricted token, as in B164's
  measurement); an anonymous pipe's descriptor is the token's default DACL; a creation while impersonating a Low copy
  of the token gets the Low label and the impersonated creator (C2); an explicit NULL DACL still opens to everyone;
- the four measured tokens (Medium, Low, elevated, SYSTEM) as expectations, as far as the suite can make them;
- upstream kernel32:pipe or advapi32 rows that flip from `todo_wine` count as part of the change (STOCK_CHANGES);
- the existing suite sections that make pipes (s0_bridge, c7_msi, the service sections, the EventLog's) unchanged;
- 32-bit and 64-bit.

## The reviewer's decisions (draft 1: GO with conditions)

- Q1: kernelbase builds the anonymous pipe's descriptor (step 2), no protocol change.
- Q2: the creator entry follows the measurement, of four tokens (Medium, Low, elevated, SYSTEM): the token's owner.
- C1: every creator of a pipe in the audit (the table); C2: the effective token (step 1, and a test); C3: the bridge
  (step 4); C4: the tests above; C5: a STOCK_CHANGES entry and the KNOWN_BUGS close; the two "check" rows (msica_,
  the console signal pipe) are tried in the suite before the code.
