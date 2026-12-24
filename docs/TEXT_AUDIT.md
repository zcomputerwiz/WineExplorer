<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->

# Text audit: names, paths and passwords

Baseline: `23648ae3`. Line numbers refer to that revision, including for
repaired sites. The table counts distinct failure points, not calls to `A`
functions. Kind **1** is an ANSI encoding boundary; **2** is a length,
truncation or unchecked conversion failure; **3** is an argument or record
boundary; **4** is an ASCII-only text operation; **5** is a Python
encoding or normalization issue. A row is counted once under its primary kind.
Consequences are from source review unless a regression test is noted.

| Kind | 1 | 2 | 3 | 4 | 5 | Total |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Findings | 5 | 8 | 5 | 3 | 7 | 28 |

## Blocks a user or an operation

| # | Site | Kind | Example | What the user sees | Repair |
| ---: | --- | ---: | --- | --- | --- |
| 1 | `src/programs/oobe/oobe.c:58,1234` | 4 | `名前` | OOBE refuses the full name because it yields no ASCII login name. | Proposal below; no OOBE code change. |
| 2 | `src/programs/logonui/logonui.c:704–718` | 2 | An existing PAM password of 180 `界` characters | The Welcome screen cannot send the password intact: 540 UTF-8 bytes do not fit, and conversion failure is ignored. This is outside the smaller Setup/OOBE password budget. | Decide the supported edit and transport limits together, reject overlong input explicitly, and never submit a failed conversion. |
| 3 | `src/dlls/wexhost/unixlib.c:495–504,1383–1404,1464–1480` | 3 | An SSID containing an octet `00` between two letters, or a non-UTF-8 SSID | The network is shown under a shortened or substituted name and cannot be selected by its exact bytes. | Carry the byte length and raw SSID separately from an escaped UTF-8 display label. Send the original byte array to NetworkManager; use valid UTF-8 for the connection label. Change both ends. |
| 4 | `src/dlls/wexsearch/search_engine.c:159–172,281–283` | 1 | Search for `Łódź` in a UTF-8 text file | Search may not return a file that contains the requested phrase. It scans ACP bytes and UTF-16LE, not UTF-8. | Decode UTF-8 explicitly, keep the legacy formats, and preserve complete sequences across read boundaries. |
| 5 | `src/dlls/wexsearch/search_engine.c:140–155` | 4 | Case-insensitive search for `ÉCOLE` in an ANSI file containing `école` | No match if the case difference is outside ASCII. | Decode before doing a Windows Unicode case-insensitive comparison; do not lower-case individual encoded bytes. |
| 6 | `src/dlls/wexsearch/search_engine.c:234–248` | 2 | A file under a 270-unit path | Search skips the file or its enclosing folder. | Decide long-path support across the walker, result record and open action; do not widen only one buffer. |
| 7 | `src/dlls/sysdm.cpl/compname.c:500–507` | 2 | A description of 43 `界` characters (129 bytes before the terminator) | Apply ignores the failed conversion, so cannot reliably store the typed description. | **Repaired:** reuse `wex_get_dlg_text`; keep the edit and show a warning if it does not fit. C not built. |
| 8 | `installer/textsetup/main.c:100–109` | 3 | Answer-file path `/setup/Åland office.sif` | Instead of unattended Setup, the interactive installer opens because only the portion before the space is read. | Define quoting jointly in the kernel command line producer and parser, or document and enforce a single-token path. File off limits. |
| 9 | `src/programs/tokenbroker/cache.c:115–124` | 1 | Host home `/home/名前` on a Western ACP | The per-user cache path can no longer be mapped back to the real home, impairing session persistence. | Read it wide, convert to the host filesystem encoding expected by Wine, and allocate/check the full path rather than chopping it at a fixed byte count. |
| 10 | `scripts/check-font-targets.py:23–24` | 5 | A `Łódź` family under `LC_ALL=C` with Python UTF-8 mode off | Font verification raises a decode error instead of returning the installed/missing result. | **Repaired and tested:** decode both Fontconfig output and the packaged mapping deliberately as UTF-8. |
| 11 | `scripts/lib/wex-common.sh:68–107` | 3 | A relative hive named `-hive` or `hive=name` | The registry helper fails or reads no matching section because `awk` interprets the filename as an argument with special meaning. | **Repaired and tested:** open the file with a quoted stdin redirect. |
| 12 | `scripts/wex-components.py:4950–4951,4982–4985` | 5 | Terms text containing `é` under an ASCII Python locale | The graphical review or acceptance cannot display the text because sending it to Zenity raises an encoding error. | Specify the UTF-8 encoding of the text pipe. File off limits. |
| 13 | `scripts/wex-graphics.py:27` | 5 | A Vulkan device name containing `™` under an ASCII Python locale | The diagnostics command may fail to decode the device listing. | Establish Vulkan output encoding on the supported Linux hosts and decode it explicitly. |
| 14 | `src/dlls/netshell/net_backend.c:283–296`; `src/dlls/wexhost/wexhost.c:635–649` | 2 | An overlong Wi-Fi password entered as 45 `界` characters (135 UTF-8 bytes) | The smaller bridge field silently cuts the bytes; failed conversions can also send the wrong input. | **Repaired:** reject failed conversion and inputs that do not fit the existing bridge fields. C not built. |

## Wrong display or incomplete diagnostics

| # | Site | Kind | Example | What the user sees | Repair |
| ---: | --- | ---: | --- | --- | --- |
| 15 | `src/programs/setup/setup.c:414–434` | 1 | Owner `Иван`, organization `Łódź` on a Western ACP | Characters may turn into `?`; words passed between UTF-8 and ANSI controls can also display as mojibake. | Use the existing UTF-8 dialog helpers for both fields and agree on encoding with the consumer of the registration file. File off limits. |
| 16 | `src/programs/setup/setup.c:166–174,188–190` | 2 | An unattended owner value of 43 `界` characters | The conversion fails without an actionable length error; the requested owner is not reliably recorded. | Replace unchecked reads/conversions with checked answer-file reads and a field-specific error. File off limits. |
| 17 | `src/dlls/wexhost/unixlib.c:504–507,685–688,971–983` | 2 | An externally set 43-character `界` description or account display name; a 260-byte avatar path | Host/account strings can be shortened, possibly through a multibyte character. The description, label or picture can be wrong or missing. | Use a checked per-field size contract or fetch the full string; truncate at a UTF-8 boundary only for display. Review every reader before changing the generic property helper. |
| 18 | `src/dlls/wexhost/unixlib.c:983–989` | 3 | An existing account with a tab in its full name | The whole account is omitted from the Welcome list, rather than just displaying a sanitized name. | Keep identity and display text separate and use explicit field lengths or coordinated escaping. |
| 19 | `src/dlls/wexhost/apps.c:140–180` | 2 | A long Linux application description ending in repeated `😀` around the record boundary | Menu metadata may end in a partial sequence; fields after it can disappear. | Allocate complete records or clip display fields on a UTF-8 boundary. Keep app ID and icon path intact. |
| 20 | `src/dlls/wexhost/apps.c:140–145,176–180` | 3 | The absolute icon path `/home/ada/Pictures/two` + newline + `lines.png` | Icon path is changed to a name with a space, so the icon does not load. | Escape path fields and decode them at the consumer, or use explicit lengths. The display label may still flatten line breaks for the menu. |
| 21 | `src/dlls/netshell/net_backend.c:194–195` | 1 | An interface named `wlł0` on a mismatched ACP | Wireless fallback may classify the interface as Ethernet because its sysfs directory cannot be opened. | Convert the UTF-8 path explicitly and use the wide file API, or check through the host bridge. |
| 22 | `src/dlls/mi/mi_main.c:26–37` | 1 | `MI_TRACE=C:\名前\mi.log` on a Western ACP | No trace is produced at the requested path. | Read the environment and open the file with the wide APIs. |
| 23 | `installer/tests/check-lightdm.py:40`; `installer/tests/check-interactive-accounts.py:12–36` | 5 | `/etc/passwd` with GECOS `Jörg Müller` in a UTF-8 test image | The acceptance check can abort under an ASCII locale before checking the image. | Decode image files explicitly; choose a byte-preserving policy for system files where UTF-8 is not guaranteed. |

## Limited to particular configurations or tool inputs

| # | Site | Kind | Example | What the user sees | Repair |
| ---: | --- | ---: | --- | --- | --- |
| 24 | `src/dlls/devmgr/devmgr.c:704–710` | 2 | A machine argument longer than `MAX_PATH - 1` | The ANSI wrapper did not report failure before calling the wide wrapper with the conversion buffer. | **Repaired:** return the conversion error to the caller. Keep the ANSI code page for this compatibility export. C not built. |
| 25 | `scripts/wex-components.py:2477` | 5 | Protected configuration path containing `Ærø` with Python in an ASCII locale | A machine maintenance operation can fail to decode the configuration reader's output. | Decode bytes using the reader's filesystem-path contract, preserving bytes if the underlying path is not UTF-8. File off limits. |
| 26 | `installer/stage-runtime-assets.py:112` | 5 | A future catalog asset name serialized as literal `名前` in JSON | Staging would fail to decode the catalog in an ASCII locale. The shipped catalog does not demonstrate this failure. | Read JSON as UTF-8 and use a local catalog fixture. |
| 27 | `installer/tools/update-iso-menu.py:17–21` | 5 | GRUB config containing a localized `Łódź` label | The helper depends on the invoking locale to preserve non-ASCII labels. | Read and write the config as UTF-8; test against a localized label. |
| 28 | `scripts/lib/wex-common.sh:81–101` | 4 | Case-insensitive request for `Software\Éditeur` with `é` in the hive under `LC_ALL=C` | The generic section helper misses the matching key. All current in-tree consumers query ASCII keys. | Use Wine's registry comparison semantics if a caller needs non-ASCII keys, or document the helper as ASCII-only. |

## Boundaries and exclusions

- B325 and B342 are already fixed in the baseline. An ANSI call taking only a
  resource ordinal, numeric message, fixed IP address, version token or Base64
  data is not by itself a Unicode bug. ACP input for legacy Windows formats or
  `...A` exports is not automatically wrong either.
- `scripts/wex-greeter.sh:24,64,91` uses quoted paths, and its theme probe is
  for a fixed registry key. It does not read or parse passwords or display
  names; those travel through `logonui` and `wexhost`. No separate reproducible
  greeter-script defect was confirmed by this pass.
- Setup computer names, workgroups, login IDs, system unit names and component
  IDs are not necessarily free-form labels. The host/domain rules need to be
  agreed before allowing more characters. Likewise, do not normalize passwords,
  filesystem paths, desktop IDs or SSID octets: equivalence for display does
  not imply equality for these values.
- This is a source inventory of confirmed or well-bounded candidates, not an
  exhaustive count of all text paths in `src/`, packaged scripts or
  `installer/`. No independent printer-name failure was established. No Wine,
  VM or C build was used.

## B343 proposal: separate the display name from the login ID

Keep the original full name as UTF-8. Propose a separate ASCII login on screen
before creating the account, and let the user edit it. Case-fold and decompose
the name, drop combining marks and other unsupported characters from the
suggestion, and use a small explicit map for Latin letters that do not
decompose (`æ → ae`, `ø → o`, `ł → l`, `œ → oe`). Preserve internal hyphens
and underscores; strip leading ones; prefix digit-leading suggestions with
`user-`. If no usable characters remain, suggest `user` rather than guessing
how to romanize another script. Do not silently normalize an existing login.
This also addresses the second symptom of finding #1: `Jörg Müller` currently
becomes `jrgmller` in classic logon and the profile directory.

The proposed portable maximum is 32 ASCII bytes, including any numeric suffix.
Reserve built-in names and names already present or selected in this OOBE
run; compare suggestions case-insensitively. Try `-2`, `-3`, and so on,
shortening the stem to keep the suffix within the limit. Recheck at creation
and prompt again if another account took the name. The final implementation
must agree with the platform's account-name policy and authoritative
availability check. There is no runtime change in this work order.

| Full name | First suggestion | If taken |
| --- | --- | --- |
| `Jörg Müller` (composed or decomposed) | `jorgmuller` | `jorgmuller-2` |
| `Ærø` | `aero` | `aero-2` |
| `Łódź` | `lodz` | `lodz-2` |
| `Иван`, `محمد`, `名前`, `😀` | `user` | `user-2`, then `user-3`, etc. |
| `O'Neil Smith` | `oneilsmith` | `oneilsmith-2` |
| `-Ada` | `ada` | `ada-2` |
| 32 `A`s | 32 `a`s | 30 `a`s followed by `-2` |

The examples, normalization, collision and length cases are executable in
`scripts/test_oobe_account_name_proposal.py` without Wine.
