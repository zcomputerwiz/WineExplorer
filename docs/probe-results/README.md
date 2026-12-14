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

## Windows 8 (build 9200), OpenProcess rights on protected and ordinary processes (2026-12-13, corrected 2026-12-14)

`win8-ref-pp-rights-user-20261213.txt` (admin, not elevated), `win8-ref-pp-rights-elevated-20261213.txt` (elevated),
`win8-ref-pp-rights-sedebug-20261213.txt` (elevated, SeDebugPrivilege on) and
`win8-ref-pp-rights-system-token-20261214.txt` (a SYSTEM token), from `scripts/probe-win8-pp-rights.ps1` run in the
Windows 8 reference VM's agent overlay (`scripts/win8-lab.sh run`). The VM's protected processes are System and the
licensing service (survey below). Elevated, or as SYSTEM, with or without SeDebugPrivilege, System opens TERMINATE,
SUSPEND_RESUME, QUERY_LIMITED and SYNCHRONIZE (0x101801) and refuses everything else with 5, including SET_QUOTA,
SET_LIMITED, DUP_HANDLE, QUERY_INFORMATION, READ_CONTROL and MAXIMUM_ALLOWED. Ordinary processes open every right.
Not elevated, System, smss and csrss open nothing (an admin token without elevation).

**The cap is a mask in the open path, not System's descriptor.** An earlier version of this section said the rows did
not separate the two; `win8-ref-pp-sedebug-bypass-20261214.txt` (`scripts/probe-pp-sedebug-bypass.ps1`, SYSTEM token)
does. An ordinary child given an empty DACL refuses 0x1fffff without SeDebugPrivilege (error 5; only the owner rights
0x60000 come back for MAXIMUM_ALLOWED), and opens at 0x1fffff with it: the privilege bypasses a descriptor on 9200.
System, with the privilege on, still refuses 0x1fffff, MAXIMUM_ALLOWED and 0x40 with 5 and opens 0x1000. A request
outside 0x101801 is refused, not trimmed to the mask.

## Windows 8 (build 9200), survey by protection byte (2026-12-13)

`win8-ref-pp-survey-20261213.txt`, from `scripts/probe-pp-survey.ps1` (same script as the Windows 11 survey below).
The protection byte cannot be read on 9200 (class 61 fails, so every row shows all ones); the protected processes are the two rows with the capped masks. Only the licensing service and System are capped; both open at process 0x101801 and thread 0x100c02 (36 processes). The token opens
with QUERY (the licensing service) or READ_CONTROL (System). Every other process, smss, csrss, services, lsass and
MsMpEng included, opens fully.

## Windows 11 host (26100), survey by protection byte (2026-12-13)

`host-win11-pp-survey-20261213.txt`, elevated with SeDebugPrivilege, one open of each right class per process (477
processes). `PROCESS_QUERY_INFORMATION` is refused on every protected target. Open masks by protection byte:

| Byte | Process | Thread | Token |
|---|---|---|---|
| 0x52 (Windows, full; sppsvc), 0x51 (Windows, light) | 0x103901 | 0x100c02 | 0x8 in every row |
| 0x61 (WinTcb) | 0x103800 | 0x100c00 | 0x2001e (QUERY, QUERY_SOURCE, DUPLICATE, IMPERSONATE, READ_CONTROL) |
| 0x31 (Antimalware) | 0x103800 | 0x100c00 | 0x8 in 4 of 6 rows; 0x2001e in the two third-party and helper processes (MBAMService, DefenderSessionHelper) |
| 0x72 (WinSystem) | 0x101000 | 0x100800 | 0x20000 (System), 0x2001e (Registry, Secure System) |

The token masks for 0x31 and 0x72 are not one value per signer, so the signer alone does not decide them (mechanism
unknown). Process and thread masks are the same in every row of a byte.
`host-win11-pp-rights-elevated-20261213.txt` has the per-right rows for System and the others;
`host-win11-pp-token-rights-20261213.txt` has the token rows for System (every token right fails with 5 on a
`0x1000` process handle).

## Licensing service: access held on a client's event handle (Windows 11, 2026-12-14)

`host-win11-sl-event-handle-20261214.txt`, from `scripts/probe-sl-event-handle-rights.ps1` (elevated, so the handle
table shows object addresses). A client event is duplicated with each of the 15 non-empty subsets of QUERY_STATE,
MODIFY_STATE, SYNCHRONIZE and READ_CONTROL, plus 0x1f0003, and registered with `SLRegisterEvent`
(`msft:rm/event/licensingstatechanged`). Every mask registers. The service's duplicate has granted access 0x3
(QUERY_STATE | MODIFY_STATE) for every client mask, QUERY-only included; the handle count goes 2, 3 on register and
back to 2 on unregister. A null event name gives 0xC004F019, a null application id 0x80070057, an invalid handle
0x80070006. File handles are not measured (no client call that passes one is known).
