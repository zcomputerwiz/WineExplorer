<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# What a confined program can reach

`containment.c` starts itself in nine ways and tries the same actions in each, on objects it made for that. `containment abg` runs only some of them. The output has
no paths or numbers that change from machine to machine, so two outputs can be compared with `diff`; `table.py` makes a table of several.

| | Kind |
| --- | --- |
| a | ordinary, the control |
| b | as Chromium's renderer: token restricted to the null SID, the user and all groups but the logon session's for deny only, no privilege, untrusted integrity, a job with one process and all limits of the user interface, a desktop of its own |
| g | b with the window system's calls turned off (a mitigation) |
| h | as Chromium's GPU process: restricted to Users, Everyone, RESTRICTED and the logon session, low integrity, a job with one process |
| c | low integrity only |
| w | `WRITE_RESTRICTED`, with WRITE RESTRICTED, Everyone and the logon session |
| d, e, f | AppContainer without a capability, with `internetClient`, and "less privileged" (LPAC) |

The groups of b and h are those of WebView2 159's own processes, as Wine showed them. b, g and h begin with a stronger token on their first thread, as in a browser, and
give it up before they try anything.

## Windows 10 22H2 (19045.6466), an administrator's ordinary token, user account control on

Measured on 2026-12-25 with the 64-bit program, twice with the same result (`windows10-22h2-64.txt`). "no" with the Windows error: 5 is access denied. Empty: not tried,
because something before it failed.

| Action | a | b | g | h | c | w | d | e | f |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| token integrity | 8192 |  |  | 4096 | 4096 | 8192 | 4096 | 4096 | 4096 |
| token restricted | no |  |  | yes | no | yes | no | no | no |
| token container | no |  |  | no | no | no | yes | yes | yes |
| token has enabled groups | yes |  |  | yes | yes | yes | yes | yes | yes |
| token has privileges | several |  |  | one | several | several | several | several | several |
| file: read | yes | no 5 | no 5 | no 5 | yes | yes | no 5 | no 5 | no 5 |
| file: write | yes | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 |
| file: delete | yes | no 5 | no 5 | no 5 | no 5 | yes | no 5 | no 5 | no 5 |
| file: create | yes | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 |
| file: list the folder | yes | no 5 | no 5 | no 5 | yes | yes | no 5 | no 5 | no 5 |
| file for Everyone: read | yes | no 5 | no 5 | yes | yes | yes | no 5 | no 5 | no 5 |
| file for Everyone: write | yes | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 |
| file for packages: read | yes | no 5 | no 5 | no 5 | yes | yes | yes | yes | no 5 |
| file with a low label: write | yes | no 5 | no 5 | no 5 | yes | no 5 | no 5 | no 5 | no 5 |
| profile of the user: list | yes | no 5 | no 5 | no 5 | yes | yes | no 5 | no 5 | no 5 |
| the parent's TEMP: create | yes | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 |
| its own TEMP is the parent's | yes | yes | yes | yes | yes | yes | no | no | no |
| its own TEMP: create | yes | no 5 | no 5 | no 5 | no 5 | no 5 | yes | yes | yes |
| LocalLow: create | yes | no 5 | no 5 | no 5 | yes | no 5 | no 5 | no 5 | no 5 |
| system32: read a DLL | yes | no 5 | no 5 | yes | yes | yes | yes | yes | yes |
| system32: create | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 |
| inherited handle: read | yes | yes | yes | yes | yes | yes | yes | yes | yes |
| HKLM\\Software: read | yes | no 5 | no 5 | yes | yes | yes | yes | yes | no 5 |
| HKLM\\Software: write | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 |
| HKCU key: read | yes | no 5 | no 5 | yes | yes | yes | no 5 | no 5 | no 5 |
| HKCU key: write | yes | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 |
| HKCU key with a low label: write | yes | no 5 | no 5 | no 5 | yes | no 5 | no 5 | no 5 | no 5 |
| HKCU key open to all: write | yes | no 5 | no 5 | yes | yes | yes | yes | yes | no 5 |
| parent process: query | yes | no 5 | no 5 | yes | yes | yes | no 5 | no 5 | no 5 |
| parent process: read | yes | no 5 | no 5 | no 5 | no 5 | yes | no 5 | no 5 | no 5 |
| parent process: terminate | yes | no 5 | no 5 | yes | yes | yes | no 5 | no 5 | no 5 |
| process of its kind: query | yes | no 5 | no 5 | yes | yes | yes | yes | yes | yes |
| process of its kind: read | yes | no 5 | no 5 | yes | yes | yes | yes | yes | yes |
| process of its kind: terminate | yes | no 5 | no 5 | yes | yes | yes | yes | yes | yes |
| start a process | yes | no 5 | no 5 | no 1816 | yes | yes | yes | yes | no 5 |
| event, default security: set | yes | no 5 | no 5 | no 5 | no 5 | yes | no 5 | no 5 | no 5 |
| event, default security: query | yes | no 5 | no 5 | yes | yes | yes | no 5 | no 5 | no 5 |
| event by its path, default securit | yes | no 5 | no 5 | no 5 | no 5 | yes | no 5 | no 5 | no 5 |
| mutex, default security | yes | no 5 | no 5 | yes | yes | yes | no 5 | no 5 | no 5 |
| section, default security | yes | no 5 | no 5 | yes | yes | yes | no 5 | no 5 | no 5 |
| pipe, default security | yes | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 | no 5 |
| event, open security: set | yes | no 5 | no 5 | yes | yes | yes | yes | yes | yes |
| event, open security: query | yes | no 5 | no 5 | yes | yes | yes | yes | yes | yes |
| event by its path, open security | yes | no 5 | no 5 | yes | yes | yes | yes | yes | yes |
| mutex, open security | yes | no 5 | no 5 | yes | yes | yes | yes | yes | yes |
| section, open security | yes | no 5 | no 5 | yes | yes | yes | yes | yes | yes |
| pipe, open security | yes | no 5 | no 5 | yes | yes | yes | yes | yes | yes |
| Winsock starts | yes | yes | yes | yes | yes | yes | yes | yes | no 10107 |
| socket | yes | no 5 | no 5 | yes | yes | yes | yes | yes |  |
| connect to the parent's port | yes |  |  | yes | yes | yes | no 10060 | no 10060 |  |
| bind a port of 127.0.0.1 | yes |  |  | yes | yes | yes | yes | yes |  |
| listen on it | yes |  |  | yes | yes | yes | yes | yes |  |
| resolve localhost | yes | no 11003 | no 11003 | yes | yes | yes | yes | yes |  |
| parent's window: find | yes | no 0 |  | yes | yes | yes | yes | yes | yes |
| parent's window: title | yes |  |  | yes | yes | yes | yes | yes | yes |
| parent's window: message | yes |  |  | no 5 | no 5 | yes | no 5 | no 5 | no 5 |
| parent's window: post | yes |  |  | yes | yes | yes | yes | yes | yes |
| keyboard hook | yes | yes |  | yes | yes | yes | yes | yes | yes |
| send input | yes | no 5 |  | yes | yes | yes | yes | yes | yes |
| picture of the screen | yes | no 6 |  | yes | yes | yes | yes | yes | yes |
| clipboard: open | yes | yes |  | yes | yes | yes | no 5 | no 5 | no 5 |
| lowers its integrity |  | yes | yes |  |  |  |  |  |  |
| gives up the first token |  | yes | yes | yes |  |  |  |  |  |
| token |  | not opened 5 | not opened 5 |  |  |  |  |  |  |
| window system |  |  | user32 not loaded 5 |  |  |  |  |  |  |

The 32-bit program gives the same, but its kind f does not start (c0000135) (`windows10-22h2-32.txt`).

What to know when reading it:

- `picture of the screen` is only the upper left corner, 256 by 256, and says whether all of it is black.
- `connect to the parent's port`: 10060 is the probe's own limit of 5 seconds. Windows drops a container's connection to the same computer without an answer.
- `send input` moves the mouse by nothing; `keyboard hook` only installs and removes one. Neither says whether input reaches a program of higher integrity.
- A kind that may write nowhere cannot make a console and does not start with one (c0000142), so the children have none.
- An unlabelled object of the parent has medium integrity.

## Against docs/SANDBOX_CONTAINMENT_RESEARCH.md, part 1

Right as far as the probe goes: a renderer opens nothing and has no network, only handles it was given work; low integrity reads as the user and writes only where a low label is;
an AppContainer opens only what names it. Not as that table says:

- **Low integrity, other processes.** It may open the parent for a query and *to terminate it*. Only reading its memory is refused.
- **AppContainer, user interface.** It can find the parent's window, read its title and post `WM_NULL` to it, and it gets a picture of the screen. Refused are a message sent with
  data of its own (`WM_APP`) and the clipboard. The same goes for low integrity, but that one may open the clipboard.
- **AppContainer, network.** Without a capability it still gets a socket, may bind and listen on 127.0.0.1 and resolve `localhost`. A connection to a port of the same computer
  is dropped. A connection to the outside was not tried.
- **LPAC, system files.** system32 is readable in the one file tried (`kernel32.dll`), HKLM\\Software is not. Winsock does not start (10107).
- **Renderer with the window system.** Without the mitigation it can still install a low-level hook and open the clipboard, both on its own desktop. With it, `user32.dll` does not load.
- **Untrusted integrity alone** was not measured, only together with the restricted token.

`WRITE_RESTRICTED` is not in that table: it reads as the user and writes only where a restricting SID may, but it may *delete* a file of the user, because deleting does not count as writing.

## Not done yet

The same on Wine (batch 1272, and with the repair of B368, without which b and g do not start), and the second list for Wine only (part 7 of the study).
