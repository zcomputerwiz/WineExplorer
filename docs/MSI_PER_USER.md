<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Windows Installer packages for one user (B407)

State: 2026-12-26, draft 2, with the reviewer's two conditions; for batch 1277. Written (Wine `claude/b407-per-user-msi-wine`), neither compiled nor tested yet.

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
| File types, program ids and classes of the package | `HKEY_CLASSES_ROOT`, which makes new keys in the machine's part | file types are passed over, classes end the install |
| Use counts of shared DLLs | `HKLM\...\SharedDLLs` | passed over; harmless |

So a copy made by a service is not enough. The rest of the registration (product, features, components, upgrade code below `HKCU\Software\Microsoft\Installer`, icons in the
user's folder) is the user's already.

## Two ways

**A. As Windows:** a service of session 0 makes the copy and the entries below `UserData\<user>`. Every program of every user could then have LocalSystem write files of any
content and size into the machine's folder, and entries into the machine's registry. That needs limits for each user, a sweep of what was never registered, a narrow set of requests
and a review of all that. It does not work where there is no session 0.

**B. In the user's own place:** what is the user's is kept with the user, by `msi` itself.

- The copy goes to `%LOCALAPPDATA%\Microsoft\Installer`: it is large and belongs to this machine. (`msi` keeps the icons of such a package in `%APPDATA%\Microsoft\Installer`.)
- The entries go below `HKCU`, with the same paths as below `HKLM`. Add or Remove Programs reads the user's `Uninstall` key already.
- Nothing privileged is added.

**What may believe that place.** Any program of the user can write it, the path of the package to run included. An administrator's elevated programs have the same `HKCU` and the same
folders as the limited ones. So:

- **C1.** An elevated program never reads the user's part. A product there is unknown to it: it can neither repair nor remove it, and `msiexec` ends with an error before it opens a
  package.
- **C2.** What is looked for decides the place, not an order: a product of the machine, or a managed one, is looked for in `HKLM` only. An entry of the user's cannot stand in for it.

**B is the decision.** What a program can see of the difference: `MsiGetProductInfo` and the other functions answer the same. Only a program that reads `UserData` in the registry
itself, past `msi`, finds nothing, and an administrator does not see the products of other users with `MsiEnumProductsEx` for everybody.

## How

1. `msi_has_user_part()` in `registry.c` is the one question: elevation is enforced, and this program is not elevated. `in_user_part()` adds the context and the user (C2). The functions
   that open or delete keys below `UserData`, the uninstall entry and the upgrade code go through `open_data_key()` and `delete_data_key()`. **Writing:** `HKCU` in that case, else
   `HKLM`, as today. Wine's own behaviour stays where elevation is off, and so do its tests.
2. **Reading:** a program that is not elevated looks for a product of its user in the user's part, then in `HKLM`, since an elevated program may have installed it for the user before.
   An elevated one looks in `HKLM` only. `MsiEnumRelatedProducts`, the search for older versions and `MsiEnumComponents(Ex)` go through the same parts. Two questions come without a
   context: "is it installed?", before a package's context is known, and the product of a component. A program that is not elevated asks both parts there, and only it is misled
   by a false entry.
3. `msi_create_empty_local_file()` makes the copy in the user's place in the same case. An install for the machine never gets there: it is handed to the consent window before it is
   opened.
3a. File types, program ids and classes go to `HKCU\Software\Classes` in the same case.
4. `Uninstall` for a package of one user belongs below `HKCU` on Windows too, as far as I know. To be measured first, with a package of our own on the Windows lab machine; the
   same run shows which of the entries above Windows keeps for one user.

## Not decided

- An elevated program that installs or removes a package for one user goes on using `HKLM`. Then the user cannot remove that product without elevation. Whether its `HKCU` and `%APPDATA%`
  are the user's own is a question of the profile of elevated programs, and is looked at together with that.
- **Type libraries.** Wine registers them for the machine only; `RegisterTypeLibForUser` is a name for the same. A package for one user that has one still fails.
- `ALLUSERS=2` with `MSIINSTALLPERUSER`: the context has to be settled before the consent window is asked. To be checked, not changed here.

## Tests

`c7_msi`: the row that expects 1627 today becomes an install: files, uninstall entry in the user's part, nothing new in `C:\windows\Installer` and `HKLM`, no consent window. Then repair,
a newer version that replaces the older one, and removal, after which no file, key or copy is left. **For C1:** the copy is exchanged for a package that says who ran it; the user's own
repair runs it (the control), an elevated repair or removal does not. Not in the suite yet: a patch. The same as a standard user, with a 32-bit and a 64-bit package. A
package for the machine with the same upgrade code beside it. Wine's `msi` tests with elevation off: no change. By hand on an installed machine: a double click on `user.msi`, and its
removal in Add or Remove Programs.

Size: M.
