<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Windows Installer packages for one user (B407)

State: 2026-12-26, draft 1, by reading only; for batch 1277.

## What stands in the way

A package without `ALLUSERS` installs for the user who starts it. It asks for no consent and its files go into the user's folders. On an installed machine `msi` needs the
machine for it all the same, in these places:

| What | Where it goes today | What happens without the right |
| --- | --- | --- |
| The local copy of the package, and of a patch | `C:\windows\Installer` (`msi_create_empty_local_file`) | the install ends at once, 1627 |
| The entry in Add or Remove Programs | `HKLM\...\Uninstall\{product}` | `RegisterProduct` fails |
| The product's properties, with the path of the local copy | `HKLM\...\Installer\UserData\<user>\Products\...\InstallProperties` | nobody finds the package for repair or removal; the copy is deleted at the end |
| Features and patches | the same, `Features`, `Patches` | `PublishFeatures` fails |
| Components | the same, `Components` | passed over without a word: a later removal does not know the files and leaves them |
| The upgrade code | `HKLM\...\Installer\UpgradeCodes` | passed over: a newer version does not find the older one and installs beside it |
| Use counts of shared DLLs | `HKLM\...\SharedDLLs` | passed over; harmless |

So a copy made by a service is not enough. The rest of the registration (product, features, components, upgrade code below `HKCU\Software\Microsoft\Installer`, icons in the
user's folder) is the user's already.

## Two ways

**A. As Windows:** a service of session 0 makes the copy and the entries below `UserData\<user>`. Every program of every user could then have LocalSystem write files of any
content and size into the machine's folder, and entries into the machine's registry. That needs limits for each user, a sweep of what was never registered, a narrow set of requests
and a review of all that. It does not work where there is no session 0.

**B. In the user's own place:** what is the user's is kept with the user, by `msi` itself.

- The copy goes to `%APPDATA%\Microsoft\Installer`, where `msi` keeps the icons of such a package already.
- The entries go below `HKCU`, with the same paths as below `HKLM`. Add or Remove Programs reads the user's `Uninstall` key already.
- Nothing privileged is added, and no elevated program reads anything there without the user's own `HKCU`.

**B is the proposal.** What a program can see of the difference: `MsiGetProductInfo` and the other functions answer the same. Only a program that reads `UserData` in the registry
itself, past `msi`, finds nothing, and an administrator does not see the products of other users with `MsiEnumProductsEx` for everybody.

## How

1. One function in `registry.c` gives the root for the machine's or the user's part, and the nine functions that open or delete keys below `UserData`, the uninstall entry and
   the upgrade code use it. **Rule for writing:** `HKCU` when the package is for one user, elevation is enforced and the program is not elevated; else `HKLM`, as today. Wine's own
   behaviour stays where elevation is off, and so do its tests.
2. **Rule for reading:** the user's part first, then `HKLM`, since an elevated program may have installed a package for the user before. `MsiEnumRelatedProducts` and
   `MsiEnumComponents(Ex)` go through both.
3. `msi_create_empty_local_file()` makes the copy in the user's place when the program is not elevated. A package for the machine never gets there: it is handed to the consent
   window before it is opened.
4. `Uninstall` for a package of one user belongs below `HKCU` on Windows too, as far as I know. To be measured first, with a package of our own on the Windows lab machine; the
   same run shows which of the entries above Windows keeps for one user.

## Not decided

- An elevated program that installs or removes a package for one user goes on using `HKLM`. Then the user cannot remove that product without elevation. Whether its `HKCU` and `%APPDATA%`
  are the user's own is a question of the profile of elevated programs, and is looked at together with that.
- `ALLUSERS=2` with `MSIINSTALLPERUSER`: the context has to be settled before the consent window is asked. To be checked, not changed here.

## Tests

`c7_msi`: the row that expects 1627 today becomes an install: files, uninstall entry in the user's part, nothing new in `C:\windows\Installer` and `HKLM`, no consent window. Then repair,
a newer version that replaces the older one, a patch, and removal, after which no file, key or copy is left. The same as a standard user, with a 32-bit and a 64-bit package. A
package for the machine with the same upgrade code beside it. Wine's `msi` tests with elevation off: no change. By hand on an installed machine: a double click on `user.msi`, and its
removal in Add or Remove Programs.

Size: M.
