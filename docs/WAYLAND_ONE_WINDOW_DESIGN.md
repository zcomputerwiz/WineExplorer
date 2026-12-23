# One window per Windows program in the Wayland session

Design note for BINT-44, BINT-45 and the Wayland part of BINT-42 (`KNOWN_BUGS.md`). Status: reviewed; first step (publish,
choose, zone value) on `claude/wayland-private-socket` in Wine and WineExplorer.
**Measured** means a lab run (headless wexcomp, `wayland-placement-cases.sh` and the user-path runs of 2026-12-21).
**From reading** means nobody ran it.

## The fault

The compositor has two sockets. `wayland-0` is for ordinary programs. `wex-shell-0` is the private one: its clients may use
the shell protocol (`wex_client_is_privileged` in wexcomp decides by the socket's name alone).

The shell makes a frame (`WineExplorerLinuxWindow`) for every window on `wayland-0`, because a Linux program has no window of
its own in Wine. A Windows program on `wayland-0` does have one, so it ends up with two: its own and the frame. Both are in
the taskbar and in Alt+Tab, and only the frame can get the keyboard: **a program on `wayland-0` can't ask for the focus.**
So a Windows program of this session shouldn't be there.

It gets there by inheriting its environment. The shell passes `WAYLAND_DISPLAY=wex-shell-0` to the programs it starts. For a
Linux program it sets the ordinary socket (`apps_launch` in `src/dlls/wexhost/apps.c`), and a Windows program started from
that one, from a terminal for example, inherits `wayland-0`. The driver connects to whatever `WAYLAND_DISPLAY` says
(`wayland_process_init` in `dlls/winewayland.drv/wayland.c`).

## Today, by path

The program in front goes away and the window behind it should get the keyboard. Rounds without keyboard out of 40, all four
paths in one run, Wine 8a4efed1 (measured):

| Front program | What it does | No keyboard | What the design must give |
|---|---|---|---|
| on `wex-shell-0` | closes | 6 | the program behind has one window, and activating it brings the keyboard |
| on `wex-shell-0` | hides | 1 | the same |
| on `wayland-0` | closes | 3 | the front program has no frame that could be picked and destroyed |
| on `wayland-0` | hides | 6 | the same |

In all four paths the program behind was on `wayland-0`. Also measured on `wayland-0`: a click on the taskbar button of the
program's own window brings no keyboard (12 of 12). A program that finds its first instance and brings it to the front fails
(0 of 6). When both of a program's windows are on `wex-shell-0`, its second window came to the front in 40 of 40 rounds after
the first was destroyed.

## Three directions

| | a: the program connects to `wex-shell-0` | b: the shell makes no frame for a program of its own Wine server | c: both windows stay, one rule says which stands for the program |
|---|---|---|---|
| What users see | one window, one button, like a program started from the Start menu | one window and button | one button, if every list applies the rule |
| Keyboard | the driver can ask for it | **still can't ask**: the shell would have to ask for it | through the frame, with today's race |
| Program from another prefix | keeps its frame, works like a Linux program | the same | the same |
| What stays broken | programs that are not found (below) | cause 2 of BINT-45, unless the shell passes on every activation | cause 1 of BINT-45; `FindWindow` can still return the wrong window |
| Where the change is | Wine's Wayland driver, a few lines in the shell | shell and compositor | shell, taskbar, Alt+Tab, Wine's server |

**Recommendation: a.** It removes the second window instead of managing it, and it uses the path that Start menu programs
already take. A trial of c's kind ("the frame yields to the program's own window") ended cause 1 and uncovered three other
faults, because the program's own window was then in front without a way to the keyboard.

## How a program finds the private socket

**Who decides: the driver of the program, from what the shell of the same Wine server has published.** Being on the same
Wine server is the right test, because only then do the program's own windows exist for the shell.

1. When it starts to manage native windows, the shell writes one value into the volatile key `HKCU\Software\Wine\Wayland`
   (it disappears with the Wine server): its `XDG_RUNTIME_DIR`, the name of the ordinary socket and the name of the private
   one. The value's name is made from the first two, so two sessions of one user have two values. The private name is taken
   from the shell's own connection, not from its environment. At a normal exit the shell removes its own value only.
2. The driver looks for that value before it connects. It takes the private socket only if the published runtime directory
   and ordinary socket equal its own `XDG_RUNTIME_DIR` and `WAYLAND_DISPLAY` (not set counts as `wayland-0`). So a program
   told to use another compositor (a nested one, another login session) goes where it was told.
3. It does not look when `WAYLAND_SOCKET` is set (the program was given its connection) or when it is elevated (the launcher
   gave it a checked name). Every program of the user can write the key, so only a plain name counts: no `/`, bounded
   length. It always means a socket in the program's own runtime directory.
4. On the fresh connection it does one plain round trip before anything is bound. If that fails, it disconnects and calls
   `wl_display_connect( NULL )` as today; nothing has to be undone.
5. The shared zone's value (window positions) is named after the socket of the connection. It was named after
   `WAYLAND_DISPLAY`, which no longer names the connection.

**It must never fail to start because of this.** Any doubt leads to `wayland-0`, which is today's behaviour. A compositor
that accepts the connection and never answers would block the round trip, but it would block it on `wayland-0` as well: both
sockets belong to one process.

Changing the environment instead was considered. The shell can't give `wex-shell-0` to a Linux program: it would lose its
frame. A wrapper around `wine` misses programs that are started in other ways.

**Rights: who may connect is the same as for `wayland-0`; what a client may do there is not.**

- Owner and mode are the same for both sockets (measured): the user's own, the mode set by the umask (755 at 022, 700 at
  077), in the runtime directory, which is 700.
- Another user is refused on both, also with a runtime directory of 755 at umask 022. Only a 755 directory together with
  umask 000 lets another user in, and then on both (measured).
- A sandbox with a security context gets a socket of its own name, so the driver doesn't look for the private one. A sandbox
  that hides the private socket falls under step 4 (from reading).
- A Windows program with limited rights is the same Unix user, so it can connect to either, as today (from reading).
- A client of the private socket may also use the shell's protocols: layers, session lock, outputs, gamma, other programs'
  windows, workspaces (from reading). Every program of the user could already connect there, and Start menu programs do. The
  change moves more programs there, so one that misuses it has more reach than on `wayland-0`.

**What a program on the private socket could do to others** (from reading wexcomp ab76788c; no condition for the first step,
because Start menu programs can do it today):

| Request | Harm | Check? |
|---|---|---|
| `ext_session_lock_manager_v1` | locks the session with a screen of its own: a false password prompt, or no way back | **yes**: nobody needs it |
| `set_shell_keys`, `hold_keyboard` | the last caller replaces the shell's list: Alt+Tab and the Windows key are gone, and it can keep every key typed into a Linux program | **yes**: no second caller while the first is connected |
| `zwlr_layer_shell_v1` | a surface over everything that takes the keyboard | **yes**: nobody needs it |
| `set_peek`, `set_thumbnails` | hides the other windows; replaces the taskbar's previews. The picture is drawn by the compositor, the caller can't read it | useful: the shell only; an annoyance, no loss |
| `set_effects` | changes the look of a window whose handle it knows | no: harmless |
| `activate`, `set_foreign_focus`, `capture_foreign_pointer` | takes the keyboard or the pointer without being asked | not here: the driver needs `activate` for its own windows; whether a program may come to the front is Wine's decision |
| `associate_foreign`, `commit_foreign`, `configure_foreign`, `resize_foreign` | moves and resizes a Linux program's window that has no frame yet | no: a program may move other windows on XP too |
| `zwlr_foreign_toplevel_manager_v1`, workspaces | activates, minimizes or closes other windows | no: the same on XP |
| output, power and gamma management | changes the resolution, turns a monitor off | no: the same on XP |

Reading the screen, the window list and the clipboard, and sending keys and clicks through virtual devices, are open on
**both** sockets, on purpose (`protocol_is_shell_only` in wexcomp). The private socket adds nothing there.

### Closing the three requests (BINT-54; built in wexcomp `claude/close-shell-requests`)

**Who uses them** (from reading wexcomp 2478c3d1, WE 162139d4, Wine 5949abef):

| Request | The shell | Wine's driver | Lock screen | Others |
|---|---|---|---|---|
| `ext_session_lock_manager_v1` | no | no | no: Win+L is LightDM's `Seat.Lock`, a session of its own (`WAYLAND_DEFAULT.md`) | wexcomp's test of the shell keys |
| `zwlr_layer_shell_v1` | no: taskbar and desktop use `wex_window_v1` layers | no | no | none found |
| `set_shell_keys`, `hold_keyboard` | yes: wexhost in the shell's process, one connection | no | no | wexcomp's test |

**Step 1: nobody gets the session lock and the layer shell.** `server_global_filter` hides both on every socket. No question of
who the shell is arises. `WEXCOMP_TEST_PROTOCOLS=1`, read when the compositor starts, shows them again on the private socket for
wexcomp's own tests, but only while every backend is headless: a program of the user can write to the files the session takes its
environment from, and the variable alone would open both at the next logon. If the shell needs one of them one day, that change has to bring its own check.

**Step 2: the shell keys belong to the first caller until its connection ends.** While one client holds the list,
`set_shell_keys` from another client does nothing; the holder may change its list. `hold_keyboard` already works for the holder
only. When the holder's connection ends the list is dropped, as today.

- *A shell that restarts after a crash:* the kernel closes the dead shell's connection at once, and the session script starts the
  new one 2 s later and only when no other shell of the account runs. It finds the list free.
- *A program that waits for the crash* can be first and keep the keys until it ends; Alt+Tab and the Windows key then fail over
  Linux programs. Today it can do that at any time, so this is less, not nothing.

**What a refused program sees**

- Step 1: the protocol is not in the registry, as on `wayland-0` today and under a compositor without it. Programs handle that
  (they report that the compositor lacks the protocol).
- Step 2: nothing: no error and no key events. The compositor logs the caller's and the holder's process id at the error level,
  so the session log shows it without debugging; at most ten lines for each holder. The shell sends its list only once: if it is refused, it doesn't
  ask again, not even after the holder has gone. A protocol error would end the
  program's connection, and with it its windows. An event would need a new protocol version, and only the shell could use it.

**Not chosen: recognizing the shell's process.** A socket passed by the session script (`WAYLAND_SOCKET`) serves one connection,
while the shell has several (the driver's and wexhost's), and a shell started by the user or from Task Manager would have none. The
caller's process id, program name or a secret in the environment can be copied by any program of the same user.

**What remains of the false lock screen.** Any program can still show a full-screen window that looks like one, as on XP. It can't
lock the session with it, and Alt+Tab and the Windows key lead out of it, with one exception: a client that connects to
`wex-shell-0` without Wine (measured with a full-screen `foot`: neither key does anything, before this change as after it). The
compositor leaves the keys to a client of the private socket, because in a Windows program Wine handles them.

**Limits.** This stops misuse through the compositor. It is no wall between programs of one user: a Windows program can also change
the shell's memory or set a keyboard hook, as on XP.

**Tests:** `tests/wex/run-closed-protocols.sh`: neither protocol is offered on either socket, binding them by their number is refused,
and the same with the variable on a backend that isn't headless (`run.sh` runs it, too). `tests/wex/run.sh`, shell keys: a second caller changes nothing,
and after the first disconnects the next caller gets the keys. In the lab, three rounds each: a full-screen Windows program on either
socket and a full-screen Linux program on `wayland-0` in front, and the shell killed with -9 and started again with a Linux program
in front: Alt+Tab and the Windows key work. Win+L in a VM: run 2026-12-22 on batch 1261's installed images (`shellkeys`, `waylandshellkeys`), passes.

**Size:** wexcomp only, about 60 lines and the tests. No change to the protocol, Wine or the shell.

## Which programs still get two windows

| Program | Why | What it does then |
|---|---|---|
| from another prefix, or Proton | another Wine server, another registry | one frame in our session; its own window is unknown to our shell, so there is no second button |
| of another user, or elevated | an elevated program gets a checked `WAYLAND_DISPLAY`; whether it shares the Wine server and the user's key is not checked | as today, until the test below says otherwise |
| started before the shell | nothing is published yet | not reached in a session: with a program running first in a fresh Wine server the shell doesn't start at all (measured, BINT-52); the session script stops Wine before it starts the shell |
| still running after a shell restart | keeps the socket it has | no change: the private ones stay private |

The first row is measured for another prefix: no window of its own in our session, one frame. An elevated program on the
ordinary socket has its own window and a frame, as today (measured).

## What the frame has been hiding

- A hidden program's own frame is picked as the next window, the shell destroys it 1 ms later, and nothing is picked after
  it. Without a frame this can't happen to a Windows program; **a Linux program with two windows may still show it.**
- Alt+Tab does nothing when no window is in front (BINT-49). Direction a removes one way to get there, not the fault.
- `activate_other_window` may pick the topmost taskbar after a minimize (M1). Independent of the socket.

## Two rules for Wine's foreground check

Direction a gives a program the means to take the keyboard. Whether it is allowed to is a separate check
(`set_foreground_window` in `server/queue.c`): it refuses a process that is neither the foreground process nor its direct
child when its last input is older than that of the window in front.

- **Second start (BINT-42).** A second instance finds the first one's window and calls `SetForegroundWindow` or
  `SwitchToThisWindow`. The activation runs in the process of the target window, so the server judges the first instance and
  not the caller. The check should judge the process that asked. What Windows does for a caller in the background is not
  measured.
- **Hotkeys.** Windows lets the process that receives a hotkey set the foreground. The server should treat the receiver of
  `WM_HOTKEY` that way, for that one hotkey. It would cover every program with a global hotkey. The Start menu has its own
  narrow answer to the same problem (BINT-48).

Also noted: Alt+Tab attaches its input to the window in front (`AttachThreadInput`), so a hung program could block it. This is
from reading; with a hung program in the lab the taskbar still answered at once.

## Tests before it ships

1. The four paths above, 40 rounds each: 0 of 40 without keyboard on each. The shipped pair runs for comparison.
2. A Windows program from a Linux terminal: one taskbar button, one Alt+Tab entry, keyboard after a click on its button.
3. Second start from a terminal; `wex-winctl` by class and by process.
4. Fallback: no key, a wrong socket name, a private socket that refuses, a stale value, `WAYLAND_DISPLAY` set to another
   compositor, `WAYLAND_SOCKET` set. The program must start each time.
5. Two sessions of one user; placement on the second monitor; another prefix; an elevated program; a program started before the shell; a shell restart with programs running.
6. A 32-bit program, a full-screen program, and the destroy and Alt+Tab rounds.
7. X11 session: unchanged, because the Wayland driver isn't used there.

## Order of work

1. The shell publishes the socket (WineExplorer), the driver uses it (Wine), tests 2 and 4.
2. Tests 1, 3, 5 and 6; then BINT-45 again. Direction a passes alone, with the shipped taskbar rule. BINT-37 comes on top of
   it with its whole list, `fs-below` with a program from a terminal included: it needs a.
3. BINT-49 and M1, which stay after direction a.
4. The two foreground rules, each on its own, after a measurement on Windows.
