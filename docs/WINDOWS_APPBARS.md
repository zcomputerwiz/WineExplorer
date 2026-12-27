# Docked bars (SHAppBarMessage) on Windows 11

Measured 2026-12-26 on the lab's Windows 11 VM (one monitor, 1024x768 at 96 DPI, taskbar 48 pixels high at the bottom) with
`scripts/appbar-room-probe.c`, twice each with a 64-bit and a 32-bit program: the same but for the order of some notifications.
A and B are two bars of one program, which also has a maximized window. Not measured: several monitors in this series (a bar takes its
place from the monitor it is on, `WINDOWS_MONITOR_DPI.md`, fourth series), other scales, the taskbar at another edge, Windows XP.

## Places

- `ABM_SETPOS` reserves, `ABM_QUERYPOS` only answers. Both return 1, also for a window without `ABM_NEW` (nothing is reserved then) and for an
  edge that does not exist. A second `ABM_NEW` returns 0. `ABM_REMOVE` always returns 1.
- The answer moves only the side at the other bar: B at the top, 30 high, behind A (40 high) gets 0,40,1024,30, a rectangle inside out. The program has
  to add its height again. At the bottom, 40 high, over the taskbar: 0,728,1024,720.
- Who gives way: at the same edge the one that asks for a place farther in or as far out, whichever was there first. A bar at the left or right gives
  way to those at the top and the bottom, and to the taskbar; one at the top or bottom does not give way to those at the sides.
- The work area loses everything up to the bar's inner side: a bar 40 high that lies 100 below the top takes 140, one half as wide as the screen the same.
- The window itself does not count: hidden, or moved elsewhere without a message, its place stays reserved. `ABM_WINDOWPOSCHANGED` and
  `ABM_ACTIVATE` change nothing here.
- A program that ends without `ABM_REMOVE`: the room is back at once (within 0.7 s). A window destroyed while its program goes on keeps its room
  until the program ends.

## Messages

- The other bars get `ABN_POSCHANGED` when a bar's place changes, also if no work area does. The same place again tells nobody.
- When the work area changes, maximized windows are sized first, then every window gets `WM_SETTINGCHANGE` with `SPI_SETWORKAREA`, then all bars get
  `ABN_POSCHANGED`, the one that asked too (twice each).

## Hidden bars and the taskbar

- One bar for each edge. `ABM_SETAUTOHIDEBAR` returns 0 when another one has it, and does not need `ABM_NEW`; `ABM_REMOVE` does not end it, nor does
  the end of the program: the handle stays, and the taskbar then refuses to hide at that edge.
- After a refused attempt `ABM_GETAUTOHIDEBAR` gives no window for that edge although the first bar was not taken away. Not understood, not copied.
- `ABM_GETTASKBARPOS`: the place of the taskbar, for a hidden one that where it comes (0,720,1024,768 with the window at 766).
- `ABM_GETSTATE`: 0, with a hiding taskbar 1. `ABS_ALWAYSONTOP` is not given (since Windows 7; Windows XP does).
- `ABM_SETSTATE` with `ABS_AUTOHIDE` hides it, and the work area is the whole monitor; `ABM_GETAUTOHIDEBAR` then gives the taskbar's window.

## WineExplorer

`src/dlls/wexshell/appbar.c`, checked by `scripts/wexbuild-root/appbar-room.sh`. On purpose different: `ABS_ALWAYSONTOP` as on Windows XP, where the taskbar
has that setting; a destroyed window's room comes back within a second; the handle of a window that is gone holds no edge; `ABN_POSCHANGED` comes once.
