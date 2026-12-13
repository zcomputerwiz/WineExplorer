# WO-C: the activation-state registry keys, Windows host and a fresh image

Work order C of `docs/WO_RPC_CALL_ATTRIBUTES_AND_CREATION_DESCRIPTORS.md`. Read-only: key names, value names, value
types and descriptors (SDDL). **No value data was read or recorded**, on either side (some of these values hold product
keys). No key or value was written anywhere. Whether a key goes into the image is the owner's decision; candidates are
listed at the end, nothing was created.

## How it was measured

- Probe: `scripts/probe-spp-registry.c` (MinGW, 64- and 32-bit). It opens each key with `KEY_READ`, prints
  `RegGetKeySecurity` as SDDL (owner, group, DACL), and enumerates values with no data buffer (name and type only).
  It also prints the descriptors of the parents `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion` and `HKLM\SYSTEM`,
  which a created key would inherit from. The 32-bit build also walks the 32-bit view (`KEY_WOW64_32KEY`).
- **Host:** Windows 11 Pro 10.0.26300, UBR 10253, unelevated, from `C:\Excluded`, 2026-12-12. Rows: 3145 lines
  (64-bit), 3168 (32-bit); summarised below (the full listing is in the session notes, not in the repository).
- **Image:** fresh BIOS install of ISO `b1214b` (batch 1214, master 8a0bb601 / 57a73510; Wine 3d083d95,
  `wine-11.19-2920-g3d083d95f3a`; wexcomp d50e8912; session 0 and elevation on), zero-input install on wexgpo3
  (`install-unattended.sh`, PASS), first boot to the desktop, session 0 up (`wex-session0.service` active). The probe
  ran as session 0's LocalSystem (`wex-s0-run`) and as the installed user `wineuser`, both widths; all four runs give
  the same rows.

SIDs below: **TI** = `NT SERVICE\TrustedInstaller` (S-1-5-80-956008885-...), **SPP** = `NT SERVICE\sppsvc`
(S-1-5-80-123231216-...), both derived from the service names (`S-1-5-80-` + SHA-1 of the upper-cased name, UTF-16);
**CAP1024** = the capability SID S-1-15-3-1024-1065365936-...; others are SDDL's short names.

## The table

"Diff" marks each difference between host and image: **absent** = the key does not exist in the image.

### `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\SoftwareProtectionPlatform` (64-bit view)

| Key (under `...\SoftwareProtectionPlatform`) | Host: values (type) | Host: SDDL | Image | Diff |
|---|---|---|---|---|
| (the key itself) | AuthorizedContainers SZ, CacheStore SZ, IgnoreContainerOrigin DWORD, InactivityShutdownDelay DWORD, KeepRunningThresholdMins DWORD, NoExpirationUX DWORD, SkipRearm DWORD, TokenStore SZ, UserOperations DWORD, VLActivationInterval DWORD, VLRenewalInterval DWORD, ServiceSessionId BINARY, actionlist BINARY, BackupProductKeyDefault SZ, LicStatusArray BINARY, PolicyValuesArray BINARY, HasOOBERun DWORD (17) | `O:TIG:TID:PAI(A;;KA;;;TI)(A;CIIO;GA;;;TI)(A;;KA;;;SY)(A;CIIO;GA;;;SY)(A;;KA;;;BA)(A;CIIO;GA;;;BA)(A;;KR;;;BU)(A;CIIO;GR;;;BU)(A;;DC;;;SPP)` | ABSENT | **absent** |
| `Activation` | ActivationInterval DWORD, Manual DWORD, NotificationDisabled DWORD, DownlevelActivation DWORD | `O:SYG:SYD:AI` + the parent's ACEs inherited (`ID`): TI, SY, BA full, BU read | ABSENT | **absent** |
| `GenuineApps` | none | inherited (as `Activation`) | ABSENT | **absent** |
| `GenuineApps\{55c92734-d682-4d71-983e-d6ec3f16059f}` | NameResourceLocation EXPAND_SZ | `O:TIG:TID:PAI` TI full; SY, BA, BU, AC, CAP1024 read | ABSENT | **absent** |
| `PayloadOverride` | none | `O:TIG:TID:PAI` TI, SY, BA, **SPP** full; BU read | ABSENT | **absent** |
| `Plugins`, `Plugins\Modules`, `Plugins\Objects` | none | inherited (as `Activation`) | ABSENT | **absent** |
| `Plugins\Modules\<guid>` (2 keys) | ManifestFile SZ, PluginFile SZ | `O:TIG:TID:PAI` TI, SY, BA full; BU read | ABSENT | **absent** |
| `Plugins\Objects\<object>` (30 keys, named `msft:rm/...`, e.g. `msft:rm/algorithm/bios/4.0`) | IsService DWORD, ModuleId SZ (all 30 alike) | `O:TIG:TID:PAI` TI, SY, BA full; BU read (all 30 alike) | ABSENT | **absent** |
| `ReferralData`, `ReferralData\APPID` | none | inherited | ABSENT | **absent** |
| `ReferralData\APPID\55c92734-...` | ReferralId SZ | inherited | ABSENT | **absent** |
| `Setup` | none | inherited | ABSENT | **absent** |
| `Setup\LicenseFolders` | OEM SZ, WindowsComponents SZ | `O:TIG:TID:PAI` TI, SY, BA full; BU read | ABSENT | **absent** |

The `Plugins` subtree (35 keys) is the licensing service's plug-in registration: two modules and the 30 objects that
name them; summarised here rather than listed (the 64-bit listing is 3145 lines, most of them `SYSTEM\WPA`).

### The 32-bit view (`KEY_WOW64_32KEY`)

On the host the 32-bit view is a separate key, smaller than the 64-bit one: the key itself with 9 values
(AuthorizedContainers SZ, IgnoreContainerOrigin, InactivityShutdownDelay, KeepRunningThresholdMins, NoExpirationUX,
SkipRearm, UserOperations, VLActivationInterval, VLRenewalInterval DWORD; same SDDL as the 64-bit key), `Activation`
(3 values: no DownlevelActivation), `GenuineApps\{55c92734-...}` and `PayloadOverride` (as in the 64-bit view). No
`Plugins`, `ReferralData` or `Setup`. Image: **absent**.

### `HKLM\SYSTEM\WPA`

| Key | Host: values | Host: SDDL | Image | Diff |
|---|---|---|---|---|
| `SYSTEM\WPA` | none; 987 subkeys | `O:TIG:TID:PAI(A;;KA;;;TI)(A;CIIO;GA;;;TI)(A;;KA;;;SY)(A;CIIO;GA;;;SY)(A;;KA;;;BA)(A;CIIO;GA;;;BA)(A;;KR;;;BU)(A;CIIO;GR;;;BU)(A;CI;CCDCLCSWRC;;;SPP)` | ABSENT | **absent** |
| `SYSTEM\WPA\8DEC0AF1-0341-4b93-85CD-72606C2DF94C-7P-<n>` (987 keys, n = 1..987) | `(default)` BINARY (each) | `O:NSG:NSD:AI` + inherited (TI, SY, BA full; BU read; SPP create/enumerate/set/read) | ABSENT | **absent** |

`SYSTEM\WPA` is the activation data store itself; its contents come from activation, so it is never a candidate.

### The parents

| Parent | Host SDDL | Image SDDL | Diff |
|---|---|---|---|
| `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion` | `O:TIG:TID:PAI(A;;KA;;;TI)(A;CIIO;GA;;;TI)(A;;KA;;;SY)(A;CIIO;GA;;;SY)(A;;KA;;;BA)(A;CIIO;GA;;;BA)(A;;KR;;;BU)(A;CIIO;GR;;;BU)(A;;DC;;;SPP)(A;;KR;;;AC)(A;CIIO;GR;;;AC)(A;;KR;;;CAP1024)(A;CIIO;GR;;;CAP1024)` | `O:BAG:BAD:(A;CIIO;KA;;;CO)(A;;KR;;;BU)(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CIIO;GR;;;BU)` | **owner/group** (TI vs BA); **protected** on the host, not in the image; host grants **SPP** create-subkey and **AC**/CAP1024 read; image adds CREATOR OWNER |
| `HKLM\SYSTEM` | `O:BAG:SYD:PAI(A;CI;KR;;;BU)(A;CI;KA;;;BA)(A;CI;KA;;;SY)(A;CI;KA;;;CO)(A;CI;KR;;;AC)(A;CI;KR;;;CAP1024)` | `O:BAG:BAD:(A;CIIO;KA;;;CO)(A;;KR;;;BU)(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CIIO;GR;;;BU)` | **group** (SY vs BA); **protected** on the host; CO is container-inherit on the host, inherit-only in the image; **AC**/CAP1024 read missing in the image |

The image gives every registry key the same default descriptor (Wine's), so the parent rows show a general
difference, not one of these keys.

## What a program sees

- Opening either key in the image fails with `ERROR_FILE_NOT_FOUND` (2), in both views and for both callers (session
  0 and a user). On the host every key listed grants BU read, so a program reading activation state through the registry gets names and values on Windows and "not found" here.
- A program that treats "key not found" as fatal rather than as "not activated" (`0xC004D301` is the documented
  "not activated" answer through the licensing functions, not through the registry) stops on the image.

## Candidates for the image (owner's decision; nothing created)

Rule of the work order: no values Windows fills from activation data are invented. Listed with the descriptor the key
would need to match Windows.

| Candidate | Would hold | Descriptor to match the host | Recommendation |
|---|---|---|---|
| `...\SoftwareProtectionPlatform` (64-bit view), empty | no values | the key's own SDDL above (owner TI; TI, SY, BA full; BU read; SPP `DC`) | candidate: an existing empty key turns "not found" into "no value"; only if a program is seen to need it |
| `...\SoftwareProtectionPlatform` (32-bit view), empty | no values | as the 64-bit key | candidate together with the 64-bit key |
| `...\SoftwareProtectionPlatform\Activation`, empty | no values | inherited from the parent (`AI`, `ID` ACEs) | candidate only if a program reads it |
| Policy-like DWORDs (`SkipRearm`, `NoExpirationUX`, `UserOperations`, `InactivityShutdownDelay`, `KeepRunningThresholdMins`, `VLActivationInterval`, `VLRenewalInterval`, `Activation\Manual`, `Activation\NotificationDisabled`, `Activation\ActivationInterval`, `Activation\DownlevelActivation`) | **not listed as candidates:** their documented defaults were not checked against the host's values (data was not read), and the licensing service, which is not part of Wine, is what reads them | — | intentionally absent |
| `BackupProductKeyDefault`, `LicStatusArray`, `PolicyValuesArray`, `ServiceSessionId`, `actionlist`, `HasOOBERun`, `CacheStore`, `TokenStore`, `AuthorizedContainers`, `IgnoreContainerOrigin` | activation data, product keys, service state or paths of the licensing service | — | intentionally absent |
| `GenuineApps`, `PayloadOverride`, `Plugins`, `ReferralData`, `Setup` subtrees | the licensing service's own registration and data | — | intentionally absent (belongs with the licensing back end, wine-sppsvc, if anywhere) |
| `SYSTEM\WPA` and its 987 subkeys | the activation data store | — | intentionally absent |

Also noted, not part of this work order: Wine's default registry descriptors (parent rows) differ from Windows for
every key (owner, protection, AppContainer read). A key created to match Windows would need its descriptor set
explicitly, since it would otherwise inherit Wine's default.
