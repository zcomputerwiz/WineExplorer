<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# Packaged applications in the Start menu

Every application of an installed package has an entry in the Start menu, as on Windows (BXAML-134).

**One step makes the menu agree with what is installed: `wexappx menu`** (`src/programs/wexappx/menu.c`). It reads the catalogs of the user and of the machine and the manifests of the packages, and
makes, changes or takes away entries until they agree. It can be run at any time; an interrupted run is made good by the next. It is run

- by `wexappx` itself after an installation or a removal for the user (PackageManager installs through `wexappx` too),
- by the shell (`src/dlls/wexshell/appmenu.c`), 4 s after the taskbar is there and whenever one of the catalogs or `UwpCompatibility` changes: a package for every user, one that came or went while
  nobody was logged on, another language. That is on a thread of its own with a lower priority, and a run that hangs is ended after two minutes.

An elevated `wexappx` (an installation for every user, the setup) writes no user's menu.

## An entry

- A shortcut in the user's own `Programs` folder, also for a package of every user: `explorer.exe shell:AppsFolder\FAMILY!APPLICATION`. shell32 starts that name (`STOCK_CHANGES.md`); programs can use it too.
- The name is the application's in the user's language, by the function that the shell asks for notifications (`WexApplicationName` in windows.applicationmodel). Characters that a file cannot have, and
  those that are not seen or turn the direction of the text, are left out. If there is a file of that name, a number follows.
- The icon is made of `Square44x44Logo` in 16, 24, 32, 48 and 256 pixels (`menuicon.c`): of the forms the package has, told apart by their file names, the one for a light background, else the one without
  a plate, else the one with it on `BackgroundColor`, and never a smaller one than is needed. Without a picture it is the program's icon.
- `AppListEntry="none"` gives none. Of two versions of a package only the newer one has entries; as a rule there is only one (`PACKAGE_UPDATES.md`).

## What belongs to the user

`%LOCALAPPDATA%\WineExplorer\AppMenu\list` says which shortcuts are ours; a file is only changed or deleted if it is on the list and still starts that application. Lines that `wexappx` cannot have
written are left out. An entry that the user has deleted, moved or renamed is `gone` and does not come back, not even with a newer version, until the package is removed; that a shortcut cannot be read is no
proof of it, and the next run looks again. Without UWP compatibility the entries are taken away; they come back with it.

## The removal

`wexappx uninstall` takes the catalog record away first, so that nothing of the package is started any more, then ends the processes that have the package (its full-trust programs too), as Windows does, and then removes
the files. What the application had not saved is lost, as on Windows. Test: `tests/uwp/appmenu/test-removal.sh`.

## Not done

- The shortcut has no `System.AppUserModel.ID`: shell32's shortcuts do not keep properties yet. The taskbar therefore neither groups nor pins by application.
- `shell:AppsFolder` cannot be listed or opened as a folder.
- The forms of the logo for high contrast, and pictures told apart by folders (`scale-200\Logo.png`) or only in `resources.pri`, are not used.
- Tiles, their updates and badges on the entries.
- The removal of a package for every user probably does not reach the running application of another user who is logged on (BXAML-137).
- A package that the user has and every user has as well, in the same version: the removal of one ends the programs of the other too.
- The name of an icon file has the version in it: a copy of a shortcut on the desktop loses its picture with the next version of the package.

Test: `tests/uwp/appmenu/test-appmenu.sh` (packages of its own; no display needed). Seen with real applications on 2026-12-26: Calculator and Media Player, in the menu with their icons; Calculator was started by its entry.
The names in another language than English were not seen; the packages at hand have only English ones.
