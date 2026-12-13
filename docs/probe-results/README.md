# Windows host probe results

Raw rows from probes in `scripts/`, run on the Windows host (Windows 11, unelevated, 64-bit, 2026-12-12). The Wine side
is run with the same executables on a Wine guest and compared row by row. Files are named
`<machine>-<probe>-<date>.txt`.

| Probe | Source | Rows | Work order |
|---|---|---|---|
| Directory created with an explicit descriptor | `scripts/probe-dir-sd.c` | `host-win11-dir-sd-20261212.txt`, `wine-b1214b-dir-sd-{s0,user}-{64,32}.txt` (fresh image b1214b, Wine 3d083d95; identical at both widths) | `docs/WO_RPC_CALL_ATTRIBUTES_AND_CREATION_DESCRIPTORS.md` WO-B, `docs/STORED_FILE_DESCRIPTORS.md` |
| `GetEffectiveRightsFromAclW` for SID and name trustees | `scripts/probe-effective-rights.c` | `host-win11-effective-rights-{64,32}.txt` (identical at both widths) | WO-B, BWO-3 |
| `RpcServerInqCallAttributesW` inside a server call | `scripts/probe-rpc-callattrs.{idl,c,cmd}` | `host-win11-rpc-callattrs-20261212.txt` | WO-A |
| Activation-state registry keys: names, value types, SDDL (no value data) | `scripts/probe-spp-registry.c` | `host-win11-spp-registry-summary-{64,32}.txt` (families of keys; the full listing is 3145/3168 lines and stays out of the repository), `wine-b1214b-spp-registry-{64,32}.txt` (fresh image, session 0; the user's rows are identical) | WO-C, `docs/ACTIVATION_REGISTRY_TABLE.md` |
| `RpcServerInqCallAttributesW/A`, second pass (64 and 32 bits) | `scripts/probe-rpc-callattrs2.{idl,c,cmd}` | `host-win11-rpc-callattrs2-{x64,x86}-20261212.txt`; Wine: `wine-lab-rpc-callattrs2-{x64,x86}-20261212.txt` | WO-A |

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

On Wine (b1214b), in session 0 as SYSTEM: the directory is created and owned by SYSTEM, but the DACL read back is
SYSTEM twice (owner and group bits, flags 0x03), control 0x8004, none of the supplied ACEs; children and files are
created (the owner bits let the caller in) with SY, SY, WD; the effective rights were the stub's 0x1fffff (BWO-1, BWO-3).
As a standard user, `CreateDirectoryW` in `C:\ProgramData` gives 5, where Windows succeeds (BWO-2).

### `GetEffectiveRightsFromAclW` (WO-B)

- Only the trustee's own SID, Everyone, and the trustee's direct local groups count: an ACE for Authenticated Users,
  Users or CREATOR OWNER gives a service SID nothing; the current user (an administrator) gets its own, Administrators'
  and Everyone's ACEs but not Users', Authenticated Users' or Interactive's.
- Deny ACEs remove only rights not already allowed by an earlier ACE; an explicit deny after an explicit allow gives
  1336 (`ERROR_INVALID_ACL`). Inherit-only ACEs are skipped; inherited and container-inherit ACEs count.
- Generic rights in an ACE are not mapped (GA, GR give 0). An object ACE gives 1608 (`ERROR_UNKNOWN_PROPERTY`). A NULL
  ACL gives 0x3ffffff; an unknown name gives 1332.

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

### `RpcServerInqCallAttributesW/A`, second pass (WO-A)

The same setup, with the structure filled with 0xcc before each call so that untouched fields show, built at 64 and 32
bits. Both widths give the same rows (the host account name is replaced by `HOSTNAME\username`, same length).

- Sizes, 64-bit: V1 56, V2 112, V3 120 bytes (W and A the same), `RPC_CALL_LOCAL_ADDRESS_V1` 24; 32-bit: 36, 84, 92, 16.
  The offset rows give the field order the Wine header uses.
- Order of checks: the version first (0 and 4 give 87 even outside a call), then the call (1725 with a NULL binding
  outside one, for W and A; **1702** `RPC_S_INVALID_BINDING` for a client binding handle).
- **The principal name length is in bytes, with the terminating null, for both forms**: W 36 for the 17-character name,
  A 18. A buffer below that (W: 0, 2, 18, 34 and 35; A: 2 and 17) gives 234 with the length set and the buffer left alone;
  the other fields are still filled.
- The server principal name over `ncalrpc` is length 0 with the buffer left alone, even after
  `RpcServerRegisterAuthInfoW("wexprobe-spn", WINNT)`.
- Fields left alone: `IsClientLocal` and `ClientPID` without their flags (they stay 0xcc), `CallLocalAddress`,
  `ClientIdentifierBufferLength` (also with `RPC_QUERY_CLIENT_ID`, version 2 or 3), `Flags` (never changed). Version 1
  with the pid or locality flag returns 0.
- Unknown flags (0x1, 0x100), `RPC_QUERY_NO_AUTH_REQUIRED` and `RPC_QUERY_CLIENT_ID`: 0, nothing more filled.
  `RPC_QUERY_CALL_LOCAL_ADDRESS` with a NULL `CallLocalAddress`: 1764 and **nothing filled** (all fields stay 0xcc).
- `OpNum` is the call's operation (1 in `Ping2`); `CallType` 1, `CallStatus` 0, `InterfaceUuid` the interface's.
- `RpcServerInqBindingHandle` returns 0 in a call, and that binding gives the same rows as NULL. Outside a call it
  returns 1725 and leaves the handle alone, also for a NULL pointer (the call is checked first); a NULL pointer in a call
  raises an access violation (0xc0000005): the pointer is not checked.

Wine (branch `claude/rpc-call-attributes`, the same executables in the lab, `wine-lab-*`): every row equals the
host's except those that depend on the account name. The lab's `WEX-G4-VIRGL\debian` is 19 characters, so its lengths
are 40 and 20, and the probe's fixed 36- and 18-byte buffers there give 234 as they should.
