# Bug-fix session: handoff for the Orchestrator

One document for everything this session (Claude, worktree `project-state-lab-setup-1ed635`, started 2026-12-01)
has finished or left open. It is kept up to date on branch `claude/bugfix-session-handoff`; merge it with any batch.
Newest entries first. Bug numbers are the existing KNOWN_BUGS rows; this session took no new numbers.

## Ready for a batch

| Bug | WineExplorer branch | Wine branch (base 02a65bd0) | Suite rows | Status |
|---|---|---|---|---|
| B63 | `claude/b63-msiexec-unfrozen` (head 64a6f773) | `claude/b63-msi-doc-none` (head df1da7fd) | `c4_msiexec_unread_package_runs_marked_unfrozen`, `c4_msiexec_dll_registration_is_refused` (section `c4_msi_doc`; not run yet) | lab-verified, Codex 4 rounds |
| B98 | `claude/b98-xpath-unary` (head fa63a049, docs only) | `claude/b98-xpath-unary` (7c8f207e) | Wine `msxml3:domdoc` (7 new rows) | lab + Windows 11 verified, Codex clean |

Both Wine branches start from the 1171 pin (02a65bd0) and touch different files (msi/msiexec vs msxml3): they merge
into `development` independently. Pin after the merge as usual.

## B63: msiexec started by the elevation broker with no frozen package

- **Fault:** the broker freezes (lease, hash) the package only when it can read it from msiexec's command line.
  Attached forms (`/iC:\x.msi`, `/packageX`), long paths and `/j` froze nothing, and the elevated msiexec then
  opened whatever the path led to at run time.
- **Fix, Wine side:**
  - The broker now marks every msiexec it starts without a frozen package with `WEXELEVATE_DOC_NONE=1`.
  - With the marker set, msi opens no package, patch or transform outside `%windir%\Installer`.
    It refuses the file before downloading or parsing it.
  - Product-code maintenance (`/x {code}`, repair) still works.
  - msiexec refuses `/y` and `/z` (DLL registration) when the broker started it.
  - A recache (`REINSTALLMODE=v`) checks a new copy before it replaces the cached package.
  - A package copy that cannot be made writable is refused.
- **Fix, broker side:**
  - The broker recognises msiexec by its name or by the SHA-256 of the machine's msiexec.exe.
  - It fails closed when it cannot check.
  - It refuses `/y` and `/z` before consent.
  - The lab-only standard-user launch (`WEXELEVATE_E1S18`) now passes the same variables.
- **Measured** on wexgpo2 (msi and msiexec of the 1171 pin with the change; wine-gecko package):
  - `/i` of a new package with the marker: 1392, nothing installed.
  - `/x` by an unfrozen path: 1392.
  - `/x {code}`: uninstalls.
  - `/y` and `""/z`: 5 with the marker, the normal load error without it.
  - Recache with a wrong hash: 1392; the cached package keeps its bytes and no extra file is left behind.
  - Recache with the right hash: succeeds, and the cache holds the checked copy.
  - A refused read-only copy leaves no file.
  - Broker: compiles with x86_64 and i686 MinGW, with the lab defines and the shipping define, under `-Wall -Werror`.
- **Not covered (in the KNOWN_BUGS row):**
  - Another build of msiexec under another name is an ordinary program to the broker.
  - Registered patches open from `LocalPackage` (HKLM, administrators only), unchecked as before.
  - The standard-user path change is compile-checked only.
  - Codex round 4, accepted: if clearing the read-only attribute fails, the refused copy may stay in the Installer
    directory. It cannot be deleted then, and it has a random name. Making that fail needs control of an
    administrator-only directory.
- **Upstream:** not needed. Upstream has no broker, and the variables are never set there.

## B98: msxml3 XPath unary minus

- **Fault:** `xpath_push_unary_step` left `ch2` at 0, so a unary minus evaluated step 0 again. Any comparison with a
  negative number gave the wrong answer (`-1 = -1` was false).
- **Fix:** one line (`step->ch2 = -1`) plus seven test rows.
- **Results:**
  - Fixed Wine (64 and 32 bit) and Windows 11 (64 and 32 bit): 0 failures in `msxml3:domdoc`.
  - Stock Wine fails all seven new rows.
- **Not fixed:** Windows msxml3 refuses `--1` with E_FAIL; Wine accepts it (valid XPath 1.0). This is a parity
  quirk only, with no row.
- **Upstream:** WineHQ master has the same bug, and there is no merge request yet. This is a good candidate to send
  upstream.

## Lab state left behind

- wexgpo2, on loan; X0's tree was used read-only:
  - `/root/b98-src`, `/root/b98-build`, `/root/b98-pfx`, `/root/b98-msi-pfx`, `/root/b63-we`.
  - All are recorded in WineExplorer-local `notes/LAB_MACHINES.md`.
  - Delete them once B63 and B98 are merged.
- No VMs are running. Nothing was started on wexbuild or wexgpo.

## Delegation notes

- Codex reviews ran through `codex exec --sandbox read-only` from PowerShell.
  When its shell failed, the diffs were inlined in the prompt.
- Antigravity did the upstream check for B98. It needed `allow_all` to fetch pages; the first, read-only run
  returned an empty answer.
- Qwen was not used.
