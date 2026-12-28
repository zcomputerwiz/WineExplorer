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

## A version that is only staged (Windows 10 22H2)

Measured on 2026-12-28 with a signed package of our own in three versions. In Wine: `tests/uwp/staged`.

| Installed | Then | Windows |
| --- | --- | --- |
| 1.0 | 2.0 is staged (`StagePackageAsync`) | 1.0 stays the installed one and starts. `GetPackagesByPackageFamily`, `FindPackagesByPackageFamily` and `FindPackagesForUser` give 1.0 only; for 2.0 `GetPackagePathByFullName` and `OpenPackageInfoByFullName` say ERROR_NOT_FOUND, `GetStagedPackagePathByFullName` finds it |
| 1.0, and it runs; 2.0 staged | `RegisterPackageByFullNameAsync` of 2.0 | 0x80073D02, nothing changes |
| the same | with `DeferRegistrationWhenPackagesAreInUse` | success, but not registered: further starts give 1.0, also after its programs have ended; the next start after that gives 2.0 |
| the same | with `ForceTargetApplicationShutdown` | the program ends, 2.0 takes the place of 1.0 |
| 1.0; 2.0 staged | `RegisterPackageByFullNameAsync` of 2.0, nothing runs | only 2.0 is there, 1.0 is not even staged any more |
| 3.0 | 1.0 is staged | success, and nothing of 1.0 is there afterwards |
| 1.0; 2.0 staged | 3.0 is staged | only 3.0 is staged, 2.0 is gone |
| 1.0; 2.0 staged | 2.0 is added from its file | only 2.0 is there |
| 1.0; 2.0 staged | 1.0 is removed | both are gone |
| 1.0; 2.0 staged | 2.0 is removed | 1.0 stays the installed one |
| 1.0 | `RegisterPackageByFullNameAsync` of 2.0, which is not staged | 0x80070002 |
| nothing | a start | 0x80073CF1 |

## Here

- The rules are those of the table, for this user's packages and for those of every user, each among themselves. `--any-version` and `--end-programs` are the two options; `PackageManager` passes them on
  (`dlls/appxdeploymentclient`), and the errors come back as on Windows: the exit code of `wexappx` is Windows' error.
- An update and a registration have one step that counts: the record of the new version gets its name. It says whose place the version takes (`x-replaces`), so when what follows is cut off, the server, the app-service broker, the package functions, the list and the Start menu all know which one is meant. `wex_record_pick` in `wine/wex_appx_record.h` is the one rule: of several registered packages of a family the one counts that nobody replaces; when that is not exactly one, a start fails. Who lists packages leaves out the replaced ones.
- The old version goes in the same run, unless one of its programs was started after the last look and before the step that counts: that program goes on, and the version goes later. What was cut off is finished by the next run of `wexappx`, and by `wexappx menu`, which the shell runs at the logon. Nobody asked for that now, so it ends no program: while one of the old version runs, its files stay, and a later run comes back. For packages of every user the next deployment of an administrator does it.
- A user's installations and removals run one after the other. What one that was cut off has left, the next installation removes.
- The data of an application belongs to the family, not to the version, and is not touched.
- The installer window says "Update" and which version is installed. When the application runs it asks the user to close it and ends nothing. For a version that is already there, or an older one, it offers nothing.
- `StagePackageAsync` (`--beside`) stages an application's package as in the table above. Its record has another name (`PackageFullName.wexstaged`), which nobody looks at who looks for packages, a server from before this state neither. `wexappx register` and `RegisterPackageByFullNameAsync` make it the installed one, and look for the frameworks it needs again. `wexappx list --staged` shows what is staged, `uninstall` removes it.
- `ProvisionPackageForAllUsersAsync` installs the file that the family was staged from (its path is remembered for the user), because the elevated copy checks a file and not a folder that the user can write to. When the file is gone or elevation is not available, the caller gets the error and the staged version is registered for this user; when the consent is refused, or the package itself is the reason, it stays only staged. After a success nothing of it is staged any more. A program that stages under one account and provisions under another gets the error: the staged package is the other user's.
- A framework that is staged can be used at once, other than on Windows: its versions stay beside each other, it is never started, and a package that needs it is found to be installable right after the staging, as before.
- Files that an earlier removal could not take away no longer stand in the way of the user's own installation.

## Not done

- `DeferRegistrationWhenPackagesAreInUse`: the registration at the next start when nothing runs.
- What Windows does with 2.0 when 3.0 is staged already was not measured. Here it is not kept, as beside an installed 3.0.
- A package of this user and one of every user do not take each other's place.
- For every user there is no such lock, and files without a record have to be removed by hand (BXAML-140).
- An application of a package for every user that runs in another user's session is not seen (BXAML-137): the package is replaced under it.
- What the installer window of Windows does with an application that runs was not measured.
- An application can write into the folder of its own package here, which Windows does not let it. An unsigned package without a block map then counts as one with other contents when it is installed again; remove it first. Signed packages are compared by their block map.
