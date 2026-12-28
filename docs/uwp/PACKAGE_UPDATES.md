<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Another version of an installed package

`wexappx install` treats a package that is installed in some version as Windows does (BXAML-138). Before, a newer version was put beside the older one, and both stayed until somebody removed them.

## Windows 10 22H2 (19045.6466)

Measured on 2026-12-26 with `Add-AppxPackage` and packages of our own (one program that only waits; signed with a test certificate). The same calls in Wine: `tests/uwp/appmenu/test-updates.sh`.

| Installed | Then | Windows |
| --- | --- | --- |
| 1.0, x64 | the same file | success, nothing changes |
| 1.0, x64 | 1.0 with other contents | 0x80073CFB, already installed |
| 1.0, x64 | 1.0 for x86 | 0x80073CF3, conflict: remove the other one first |
| 1.0, x64 | 2.0 | 2.0 takes the place of 1.0; the application's data stays |
| 2.0, x64 | 1.0, x64 or x86 | 0x80073D06, a higher version is installed |
| 2.0, x64 | 2.0 for x86 | 0x80073CF3 |
| 2.0, x64 | 3.0 for x86 | 3.0 takes its place |
| 3.0, x86 | 1.0 for x64, `ForceUpdateFromAnyVersion` | 1.0 takes its place, the data stays |
| 1.0, and it runs | 1.0 (the same file) or 2.0 | 0x80073D02, in use: the application has to be closed. Also with `ForceUpdateFromAnyVersion` |
| 1.0, and it runs | 2.0, `ForceApplicationShutdown` | the application ends, 2.0 takes its place |
| framework 1.0, in use | framework 2.0 | both are there, and stay also when nobody uses them |

## Here

- The rules are those of the table, for this user's packages and for those of every user, each among themselves. `--any-version` and `--end-programs` are the two options; `PackageManager` passes them on
  (`dlls/appxdeploymentclient`), and the errors come back as on Windows: the exit code of `wexappx` is Windows' error.
- The new package is complete and recorded before the old one goes, so an installation that is cut off leaves the old one, or both; the next one takes the older away.
- A user's installations and removals run one after the other. What one that was cut off has left, the next installation removes.
- The data of an application belongs to the family, not to the version, and is not touched.
- The installer window says "Update" and which version is installed. When the application runs it asks the user to close it and ends nothing. For a version that is already there, or an older one, it offers nothing.
- `StagePackageAsync` puts the package beside the installed version (`--beside`). On Windows a staged package is not yet the user's; Wine has no such state (`stage.c`).
- Files that an earlier removal could not take away no longer stand in the way of the user's own installation.

## Not done

- A package of this user and one of every user do not take each other's place.
- For every user there is no such lock, and files without a record have to be removed by hand (BXAML-140).
- An application of a package for every user that runs in another user's session is not seen (BXAML-137): the package is replaced under it.
- What the installer window of Windows does with an application that runs was not measured.
- An application can write into the folder of its own package here, which Windows does not let it. An unsigned package without a block map then counts as one with other contents when it is installed again; remove it first. Signed packages are compared by their block map.
