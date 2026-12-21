<!-- SPDX-License-Identifier: GPL-2.0-or-later -->

# One secret per user and one per machine for CryptProtectData (BXSRV-12 design note)

Status: draft 1, 2026-12-21, for the Session 0 reviewer. No code yet. Base: Wine development 8a4efed1, WE master
2788fb9e. Facts about our system are cited from our own docs and code; Windows behaviour is from Microsoft's public
documentation, and the points marked **measure** still need a black-box probe on test data the probe makes itself.

## 1. Today

`dlls/crypt32/protectdata.c` (`load_encryption_key`, development line 705) hashes `GetUserNameA`, a constant string in
the source, the 16-byte salt stored in the blob and the caller's optional entropy, and derives a 3DES key from it.
Everything but the name is in the blob or in the source, so anyone who can read a blob can decrypt it.
`CRYPTPROTECT_LOCAL_MACHINE` is ignored: data that an administrator protects "for the machine" (rsaenh's machine key
sets, `rsaenh.c:1209-1215`) is keyed to that administrator's name, so SYSTEM gets `NTE_BAD_DATA` (the row's
measurement).

## 2. What Windows gives (the target, no stricter)

| Case | Windows | Source |
|---|---|---|
| User scope | only the same user on the same computer decrypts | `CryptProtectData`, `CryptProtectData` example program |
| `CRYPTPROTECT_LOCAL_MACHINE` | **any user on that computer** decrypts | `CryptProtectData` remarks |
| Service impersonating a user | works only with the user's profile loaded (the master keys are in the profile) | .NET `ProtectedData` remarks |
| User changes own password | data stays readable (keys re-wrapped) | `CryptUpdateProtectedState`, DPAPI backup docs |
| Administrator resets a local password | the user's older keys can no longer be opened (data lost) | `CryptUpdateProtectedState` remarks |
| Account deleted and re-created | new SID, old data not readable | (SID-keyed master keys) |
| Another user's blob | fails; **measure** the error (expected `NTE_BAD_KEY_STATE`) | |
| Low integrity, AppContainer caller of the same user | **measure** (expected: works for Low; AppContainer unknown) | |
| Old blob that should be re-protected | `CRYPTPROTECT_VERIFY_PROTECTION` returns TRUE with `CRYPT_I_NEW_PROTECTION_REQUIRED` | `CryptUnprotectData` |

The password binding is the one place where Windows is stricter than this design (section 7, O1): "no stricter" lets
us keep data that Windows would lose after an administrator's reset, and it lets root and the account's own Unix uid
read the secret.

## 3. Our identities (what decides who can reach a secret)

- One Unix uid per account (`E1_S4_ACCOUNTS_MAP.md:28-30`). The user's prefix is `~/.wine`, owned by the user, in a
  0700 home (B215).
- The Windows token never changes the uid. Elevated programs, filtered and full tokens, Low and AppContainer
  processes all keep the uid of their server (`ELEVATION.md:178`, `SYSTEM_TIER_DESIGN.md:45, 97, 168`). "The boundary
  is the uid" (`SESSION0_LAUNCH_CAPABILITY.md:94`); same-uid native code can read everything that uid can
  (`E1_S_STANDARD_USERS.md:120`, `STORED_FILE_DESCRIPTORS.md:114-117`).
- Session 0's server and every process it runs (SYSTEM, LocalService, NetworkService, the broker's decision part) run
  as `wexsys`, not root (`wex-session0.service:25-29`, `SYSTEM_TIER_DESIGN.md:93`). `wexsys` cannot open a user's home
  (B215: error 5).
- Over-the-shoulder elevation (E1-S): Alice's Windows token runs in Bob's uid, Bob's prefix and Bob's server
  (`E1_S_STANDARD_USERS.md:106-113`).
- A SYSTEM token inside a user's session runs under the user's uid and is mapped back to the user's account when it
  reaches session 0 (`SESSION0_CROSS_SERVER.md:1036-1045`).
- The server already has SHA-256/HMAC and a 0600 key file pattern (`server/stored_sd.c`: `wexsd.key`, lines 68-212).

## 4. The design

### 4.1 Where each secret lives

| Secret | File | Owner, mode | Created by, when |
|---|---|---|---|
| a user's | `$WINEPREFIX/wex/protect/<SID>` (the user's prefix) | the user's uid, 0600 in a 0700 folder | the user's own server, at the first protect or unprotect call that needs it |
| SYSTEM, LocalService, NetworkService (their user scope) | `<machine prefix>/wex/protect/<SID>` | `wexsys`, 0600 in 0700 | session 0's server, at first use |
| the machine (`CRYPTPROTECT_LOCAL_MACHINE`) | `<machine prefix>/wex/protect/machine` | `wexsys`, 0600 in 0700 | session 0's server, at first use |
| no session 0 (plain Wine, tests) | the same names in the one prefix | the prefix's owner | that prefix's server |

Each file holds 32 random bytes (`getrandom`) and a 16-byte random id. It is created with
`O_CREAT|O_EXCL|O_NOFOLLOW`, the folders without following links, and a file that is not a regular file owned by the
server's uid with mode 0600 is refused (as `stored_sd.c` treats `wexsd.key`). It is outside `drive_c`, so copying a
profile folder does not carry it (as on Windows, where a profile copied to another account does not decrypt).

Who can reach what:
- A user's secret: that user's processes of any token (medium, elevated, Low, AppContainer: the uid) and root. Not
  other users, not `wexsys`.
- Machine and service secrets: session 0's server and root only. Users never read them; they ask session 0 (4.3).

### 4.2 Where the key is made: the server, never the secret in a process

A new request `get_protect_key` (scope: user or machine; in: the blob's salt and secret id, or "new"; out: a 32-byte
key and the secret id). The server answers with `HMAC-SHA256(secret, "WineDPAPI1" || scope || salt)`, so a process
learns keys for its salts only, never the secret, and a later change of the file (deleted, replaced) shows as a
different id.

Which secret: the **effective token's user** (the thread's impersonation token, else the process token), as Windows
uses the impersonated user. The server checks it as follows:
- the user's own SID in the user's own server: the user's file;
- any other SID in a user's server (over-the-shoulder Alice in Bob's server, an impersonated token of another
  account): see O2; draft: a file for that SID in Bob's prefix (Bob's uid could read Alice's real secret if it were
  handed out, so it is not);
- a SYSTEM or service token in a user's server: the user's file (the token is the user's, as session 0 maps it);
- session 0's own tokens: the service files in the machine prefix;
- a session 0 thread impersonating a user: forwarded to that user's server over the existing reverse channel
  (`SESSION0_REVERSE_PIPES.md`), which answers for its own SID only. If the user's server is not running, the call
  fails as Windows fails without a loaded profile (**measure** the error; draft `ERROR_FILE_NOT_FOUND` mapped as
  Windows maps it).

### 4.3 The machine scope

A user's server forwards a machine-scope request to session 0 (the routing of `SESSION0_CROSS_SERVER.md`), which
derives with the machine secret for any caller: any user on the computer decrypts, as on Windows. Without session 0,
the prefix's own `machine` file is used. rsaenh's machine key sets (`HKLM\Software\Wine\Crypto\RSA`, session 0's
registry) then open for SYSTEM and for every administrator alike, which is what the BXSRV-12 measurement lacked.

### 4.4 crypt32

- New blobs: `info0` becomes `"Wine Crypt32 v2"`, `info1` carries the scope and the 16-byte secret id, the cipher is
  AES-256 (`CALG_AES_256`, `MS_ENH_RSA_AES_PROV`) and the MAC SHA-512, as Windows 7 and later use; the key is
  `SHA-512(server key || optional entropy)` through `CryptDeriveKey`. The entropy never leaves the process.
- `CRYPTPROTECT_LOCAL_MACHINE` selects the machine scope; `CRYPTPROTECT_UI_FORBIDDEN` and `CRYPTPROTECT_AUDIT` stay
  ignored as today.
- Errors: a blob whose secret id is not the caller's (another user, a re-created account, a deleted secret) fails with
  the error Windows gives (**measure**); a blob that fails its MAC keeps `NTE_BAD_DATA`.

### 4.5 32-bit and 64-bit

The key comes from the server, so both architectures of one prefix share it; no file is per architecture. Only
`HKLM\...\Crypto\RSA` may land under `Wow6432Node` for 32-bit callers (registry redirection, untested; a separate
question for rsaenh, not this note).

### 4.6 Existing blobs

- The old format (`info0` = `"Wine Crypt32 ok"`) still decrypts with the old derivation, for any caller whose name
  matches, as today. It protects nothing, but refusing it would lose every saved password and machine key set.
- `CRYPTPROTECT_VERIFY_PROTECTION` on an old blob returns TRUE with `CRYPT_I_NEW_PROTECTION_REQUIRED`, as Windows
  does for a blob that should be re-protected, and a `WARN_ONCE` names the old format. crypt32 cannot rewrite the
  caller's storage itself; programs that save again (most password stores) re-protect in the new format.
- rsaenh rewrites a machine or user key set it loaded from an old blob at its next save, and could save at load (O3).

### 4.7 Password change, blank password, profiles, no session 0

- No password goes into the secret, so a password change, an administrator's reset and a blank password change
  nothing (less strict than Windows only for the reset, O1).
- Profile folder copied to another account: its blobs fail (the secret is per SID, in the prefix). Prefix copied as a
  whole: works, as a profile with its `Protect` folder and the same password does on Windows.
- Account deleted: its tombstone keeps the SID unused (`E1_S4_ACCOUNTS_MAP.md:36-38`); a new account has a new SID
  and a new file; its prefix, with the old file, stays unless removed (`LOCAL_USERS_DESIGN.md:95`).
- No session 0 (plain Wine, the module tests): everything lives in the one prefix and the one server; user and
  machine scopes have separate files, so the behaviour of the scopes stays testable.

## 5. Smallest change to stock Wine

- `server/protocol.def`: `get_protect_key` (protocol +1). `server/protect.c` (new, WE-only file): the files, the
  HMAC (shared with `stored_sd.c` by moving the SHA-256 there into a small `server/sha256.c`), the forwards.
- `dlls/crypt32/protectdata.c`: the v2 format, the server call through a private ntdll export
  (`NtGetWexProtectKey`, as `NtLookupWexAccountSid`), the old format read-only.
- `dlls/rsaenh`: none required; O3 optional.
- Listed in `STOCK_CHANGES.md` as one section.

Alternative considered: crypt32 reading the file through an ntdll Unix call, with no server request. It is smaller
for the user scope, but session 0 cannot read users' homes and users cannot read the machine file, so the machine
scope and impersonation need the servers anyway; and the secret would then sit in every calling process.

## 6. B72 (token broker cache)

Recommend: once this lands, the token broker protects its refresh tokens with `CryptProtectData` (user scope), as
Windows' Web Account Manager keeps its cache with DPAPI. The cache file's group-read bits (0640, B72) then expose
only ciphertext. The Secret Service stays an option for interactive sessions (password-bound like Windows, but not
reachable from services, `ssh` logons or session 0), O4.

## 7. Choices for the owner (with recommendations)

- **O1, password binding.** (a) No password in the secret: Unix permissions protect it; root and the account's own
  uid can read it; nothing is lost on an administrator's reset. (b) Wrap each user's secret with a key from the logon
  password (needs the password in a PAM step that WE does not have today, `wex-domain-admit-pam.sh:19-20`, a key
  holder per logon, and loses data on reset, as Windows). **Recommend (a)**; (b) only if the owner wants root and
  administrators kept out, and then through the Secret Service rather than our own PAM step.
- **O2, another account's token in a user's uid** (over-the-shoulder Alice in Bob's server, a user impersonating
  another account's token). (a) A secret for Alice's SID kept in Bob's prefix: Alice's elevated program can protect
  and read its own data there, Alice's real data is not exposed to Bob's uid. (b) Fail. **Recommend (a)**; it matches
  how E1-S already gives Alice a prefix-local profile owned by Bob's uid (`E1_S_STANDARD_USERS.md:149, 154`).
- **O3, old blobs.** (a) Read forever, re-protect when programs save, rsaenh re-saves at load. (b) Stop reading them
  after a release. **Recommend (a)**.
- **O4, B72.** **Recommend** DPAPI for the token cache now, the Secret Service later as an option.

## 8. Measurements before code (Windows lab VM, test data only)

A probe of ours, GPL-headed, makes every blob itself; it reads no existing master key, credential store or blob and
prints no key material, only return values and error codes. Run where the orchestrator and the UWP agent agree.
1. User A's blob unprotected by user B: the error.
2. A `CRYPTPROTECT_LOCAL_MACHINE` blob of A unprotected by B, by SYSTEM, by a Low and an AppContainer process of B.
3. User scope from a Low and from an AppContainer process of A (protect and unprotect, both ways with A's medium).
4. A service impersonating A without A's profile loaded: the error.
5. `CRYPTPROTECT_VERIFY_PROTECTION` on a fresh blob (expect TRUE, no `CRYPT_I_NEW_PROTECTION_REQUIRED`).

## 9. Tests (when built)

crypt32 `protectdata.c` tests (both architectures): round trips per scope, entropy, a tampered blob, the old format
read with `CRYPT_I_NEW_PROTECTION_REQUIRED`. Suite: user B cannot unprotect A's blob; a machine blob of A opens for B
and for SYSTEM (the BXSRV-12 measurement as a test, through rsaenh's machine key set); a 32-bit and a 64-bit program
share one user's blobs; a session 0 service impersonating a logged-on user succeeds, and fails once that user's server
is gone; the secret files' owner and mode.

## Sources

- [CryptProtectData](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptprotectdata)
- [Example C Program: Using CryptProtectData](https://learn.microsoft.com/en-us/windows/win32/seccrypto/example-c-program-using-cryptprotectdata)
- [CryptUnprotectData](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptunprotectdata)
- [ProtectedData class](https://learn.microsoft.com/en-us/dotnet/api/system.security.cryptography.protecteddata)
- [CryptUpdateProtectedState](https://learn.microsoft.com/en-us/windows/win32/api/dpapi/nf-dpapi-cryptupdateprotectedstate)
- [DPAPI backup keys on AD domain controllers](https://learn.microsoft.com/en-us/windows/win32/seccng/cng-dpapi-backup-keys-on-ad-domain-controllers)
- [DPAPI MasterKey backup failures](https://learn.microsoft.com/en-us/troubleshoot/windows-server/certificates-and-public-key-infrastructure-pki/dpapi-masterkey-backup-failures)
