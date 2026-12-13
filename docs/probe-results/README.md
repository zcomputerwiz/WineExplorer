# Windows host probe results

Raw rows from probes in `scripts/`, run on the Windows host (Windows 11, unelevated, 64-bit, 2026-12-12). The Wine side
is run with the same executables on a Wine guest and compared row by row. Files are named
`<machine>-<probe>-<date>.txt`.

| Probe | Source | Rows | Work order |
|---|---|---|---|
| Directory created with an explicit descriptor | `scripts/probe-dir-sd.c` | `host-win11-dir-sd-20261212.txt` | `docs/WO_RPC_CALL_ATTRIBUTES_AND_CREATION_DESCRIPTORS.md` WO-B |
| `RpcServerInqCallAttributesW` inside a server call | `scripts/probe-rpc-callattrs.{idl,c,cmd}` | `host-win11-rpc-callattrs-20261212.txt` | WO-A |

## What the rows say

### Directory created with an explicit descriptor (WO-B)

Parent `C:\ProgramData`; the descriptor holds SYSTEM and Administrators full control, a service SID
(`S-1-5-80-<sha1 of the upper-cased name>`) with mask 0x1301bf, Backup Operators `SD`, all with container-inherit
(and a second case with object-inherit too); a third case marks the DACL protected.

- `CreateDirectoryW` succeeds for the caller even though the descriptor grants the caller nothing; the owner is the caller.
- The DACL read back is **exactly the one supplied** (ACE order, SIDs, masks), flags `CI` (0x02) or `OICI` (0x03) as given,
  and **no inherited ACEs from the parent are added**. The control word is 0x9004: self-relative, DACL present, and
  **`SE_DACL_PROTECTED` set**, in all three cases (also without a `P` in the SDDL). A Wine result with parent ACEs merged in,
  or without the protected bit, is a difference.
- The service SID's effective rights computed from the DACL are 0x1301bf (equals the ACE mask).
- The caller, having no ACE, gets 5 (access denied) for a new child directory and for a new file; the owner can still write
  the DACL (implicit WRITE_DAC), which cleanup used.
- A second `CreateDirectoryW` on the existing directory returns error 183 and does not change the DACL.
- With the caller added to the descriptor: the child directory gets all five ACEs as inherited (flags `0x13` =
  `OBJECT_INHERIT | CONTAINER_INHERIT | INHERITED_ACE`), control 0x8004 (not protected); a file in it gets the same
  ACEs with flags `0x10` (`INHERITED_ACE`).

### `RpcServerInqCallAttributesW` (WO-A)

In-process server and client over `ncalrpc`, server registered `RPC_IF_ALLOW_LOCAL_ONLY`, `RpcServerRegisterAuthInfo`
(NTLM) on, client first without and then with `RpcBindingSetAuthInfo(PKT_PRIVACY, WINNT)`.

- Outside a call, with a NULL binding: **1725** (`RPC_S_NO_CALL_ACTIVE`).
- Versions 1, 2 and 3 return 0; **0, 4 and 9 return 87**.
- With no query flag the authentication fields are still filled: authentication level 6, service 10, null session 0; for
  version 2 and later: kernel 0, protocol sequence 3 (`ncalrpc`), call status 0, call type 1, operation 0, interface UUID
  of the call.
- `RPC_QUERY_CLIENT_PID` fills the client pid (the calling process's pid; 0 when the flag is not set); `RPC_QUERY_IS_CLIENT_LOCAL`
  fills `IsClientLocal` = 1 (0 when not set).
- `RPC_QUERY_CALL_LOCAL_ADDRESS` returns **1764** (`RPC_S_CANNOT_SUPPORT`) on `ncalrpc`, alone or combined with other
  flags (the "all" row also returns 1764).
- `RPC_QUERY_CLIENT_PRINCIPAL_NAME`: 0, the client length field becomes 36 (the unit is not established by this probe) with the same
  result with and without client authentication; with a 2-character buffer it returns **234** (`ERROR_MORE_DATA`) and the
  length 36. `RPC_QUERY_SERVER_PRINCIPAL_NAME`: 0 and the server length 0 (no server principal registered).
- `RPC_QUERY_NO_AUTH_REQUIRED` returns 0.

## Windows 8 (build 9200), OpenProcess rights on protected and ordinary processes (2026-12-13)

`win8-ref-pp-rights-user-20261213.txt` (admin, not elevated) and `win8-ref-pp-rights-elevated-20261213.txt` (elevated),
from `scripts/probe-win8-pp-rights.ps1` run in the Windows 8 reference VM's agent overlay (`scripts/win8-lab.sh run`).
Elevated, the System process (the only protected process in the VM) opens TERMINATE, SUSPEND_RESUME, QUERY_LIMITED and
SYNCHRONIZE and refuses everything else, including SET_QUOTA, SET_LIMITED and MAXIMUM_ALLOWED. Ordinary processes open
every right. Not elevated, System, smss and csrss open nothing. The System process also has its own restrictive
descriptor, so the rows do not separate the protected-process mask from it; they are the first Windows data, not the mask.
