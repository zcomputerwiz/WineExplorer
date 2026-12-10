<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# d2ddcspare: D2D's device created in the background (2026-12-10)

Status: on by default from batch 1202 (owner decision, 2026-12-10, after the survey below). Wine
`claude/d2d-dc-spare` 90631efd plus the comment fix 0c551bcf, on F 4ce52880; the window guard 8dbf3be6; default-on
aa47ac51 (`claude/d2ddcspare-default-on`). Off switch: `WINE_D2D_NO_DC_SPARE=1` (any value but empty or `0`), read
until the spare is armed, in the way of `WINE_D3D_CS_CLIENT_YIELD` (BNPAD-17); `WINE_EXPERIMENTAL=d2ddcspare` is no
longer read. Background: the "device creation" item of `DCOMP_SURFACE_FRAMES.md` (part 1 of "Next: the editor thread").

**The decision.** Notepad's first text comes 140 ms after its first frame with the spare against 260 ms without (2
CPUs, median, "The window guard" below). The price is about 19 MB in a windowed program that makes D2D factories but
never a DC or HWND target (Paint in the survey: its own Direct3D devices already load GL, so the spare adds only the
device). The 170 MB case, a windowed D2D program with no Direct3D of its own, was not found among the programs
surveyed; a process without a window arms no spare. Verified at aa47ac51 on U1: with no variable Notepad's editor
takes the spare, with `WINE_D2D_NO_DC_SPARE=1` no spare is made; d2d1 tests 0 failures at 64 and 32 bits (no display:
166 skipped at each width).

## Why

A D2D DC render target (and an HWND or WIC target) uses a D3D10.1 device that its factory creates on first use. In
Notepad that happens on the editor thread, in the first paint, on the path to the first text. The device creation
drains the new command stream while llvmpipe creates its GL context: about 20 ms warm, 290-330 ms cold, when it
includes the first GL initialisation and library loading. Notepad's editor thread creates its factory about 400 ms
before the first DC target, so there is time to make the device in the background.

## As built

- The process's first `D2D1CreateFactory` with the flag set submits one thread-pool callback
  (`TrySubmitThreadpoolCallback`). The callback creates the device and publishes it with a compare-exchange from NULL.
- `d2d_factory_get_device` (DC, HWND and WIC targets) takes the spare with an exchange to NULL, only when the factory
  has no device yet. Exactly one factory gets it. If the spare is not ready, the factory creates its own device as
  before; nothing waits for the spare.
- The callback holds a module reference (`FreeLibraryWhenCallbackReturns`), so d2d1 cannot be unloaded while it runs.
- An unused spare is released at `DLL_PROCESS_DETACH` when FreeLibrary unloads d2d1. At process exit it is left to
  the teardown, like d2d1's shader cache: releasing a wined3d device then would wait on a command-stream thread that
  is already gone.

## Measured (U1, s1184 with B+A, C, E, F and BNPAD-17, under the timing lock)

Notepad, first frame to text, median of 11 launches, flag on and off interleaved, no misses:

| | Flag on | Flag off |
| --- | --- | --- |
| 2 CPUs (`taskset -c 0,1`) | 110 ms | 170 ms |
| 8 CPUs | 130 ms | 160 ms |

Resident memory:

| Case | Flag off | Flag on |
| --- | --- | --- |
| Notepad, 8 s after launch (4 launches each) | 755-756 MB | 754-758 MB (the spare is used) |
| Probe: a factory and no factory-device target | 25.9 MB | 195-197 MB |
| Probe: a DC target created right after the factory (the double-device case) | 197-201 MB | 217-220 MB |

- **Unused spare.** A process that creates a factory but never a DC, HWND or WIC target keeps an unused llvmpipe
  device: about 170 MB. This is why the flag stays off by default. The window guard below spares processes without
  a window.
- **Double device.** When a target comes before the spare is ready, the target creates its own device without
  waiting (3 runs, `+d2d`: "takes the spare" 0 times, the spare finished afterwards). The late spare stays unused
  and costs about 20 MB more; the GL libraries are loaded by then.
- In the probe, a DC target that takes a ready spare is created in 34-39 ms, against 290-330 ms cold.

Tests: the d2d1 tests, 0 failures at 64 bits (25670 tests) and 32 bits (25234 tests), flag on and off.

## The window guard (2026-12-10)

Wine `claude/d2d-dc-spare-guard` 8dbf3be6, on 0c551bcf. Still off by default; it goes in a batch of its own after 1202.

- `d2d_spare_device_start` arms the spare only when the thread creating the factory owns a window, or the process
  has a top-level window (`EnumThreadWindows`, then `EnumWindows` filtered by process id). Otherwise it traces "not
  armed" and leaves the start flag clear, so a later factory checks again.
- Measured on U1 (s1184), resident memory 3 s after the factory, flag on: a console probe with a factory and no
  window, 26 MB (195-197 MB before the guard; 26 MB with the flag off). A windowed probe still arms (199 MB), and a DC
  target 3 s later takes the spare: created in 52-152 ms against 427-437 ms with the flag off.
- The d2d1 tests: 0 failures at 64 bits (25670) and 32 bits (25234) with the flag on.
- Notepad still arms it: one launch with `+d2d` (16 factories) shows "Spare device ready" and, 0.6 s later, the
  editor's DC target taking it; no "not armed" line.
- Notepad on 2 CPUs (`np-timing-2cpu.sh`, 11 interleaved launches each way, under the timing lock, load 0.7-2.0),
  gap from the first frame to the text, launches without a window left out (the known lab quirk) and two runs lost
  to interleaved grabber errors: median 140 ms with the flag (7 launches: 80-300) against 260 ms without (8: 120-670).
  The gain of the unguarded spare (110 against 170 ms) holds; the spread is wider in this run. The harness grabs the
  root window with `xwd`, kept for comparability with the earlier figures: it only finds when the tab strip and the
  text appear, with Notepad alone on the screen.

**Idle release: built, measured, dropped.** A thread-pool timer released a spare that no target took after 10 s
(`WINE_D2D_SPARE_IDLE_MS`, 0 in a second test run; the d2d1 tests passed both ways). The release ran, as traced, but
the windowed probe stayed at 199 MB at 3 s and 200 MB at 14 s. The 170 MB is the GL stack the first device loads
(libgallium and libLLVM pages, llvmpipe's JIT, the mesa heap), which Wine never unloads and glibc does not trim; the
device itself is about 20 MB (the double-device case above). Releasing it returns nothing measurable, so it is not
kept.

**Still open before default-on.** A windowed process that uses D2D only for WIC or geometry still pays the GL stack.

Arming later, at a call that announces a target ("option 3"), does not work for Notepad. In the traced launch
(`+timestamp,+d2d`) the editor thread creates its multithreaded `ID2D1Factory` at 85699.158, calls only
QueryInterface/AddRef/Release and `GetDesktopDpi` in the same millisecond, and makes no other D2D call until
`CreateDCRenderTarget` 543 ms later, when it takes the spare. The spare had been armed at the process's first factory
(the UI thread, 85699.011) and was ready at 85699.109. `GetDesktopDpi` at creation is common to most D2D users, so it
announces nothing. Default-on therefore rests only on how common windowed, target-less D2D processes are against the
gain.

**Survey (2026-12-10).** Black-box: d2d1's own traces (`+timestamp,+d2d`) and the process working set 15 s after
launch, flag on and off, three launches each, in a copy of the U1 Notepad prefix (s1184, guard 8dbf3be6) with
Snipping Tool and Paint installed beside Notepad (lab copies, never in a repository).

| Program | Factories | Own D2D devices | DC / HWND targets | Spare | Working set, flag on / off (MB) |
| --- | --- | --- | --- | --- | --- |
| Notepad 11.2609 | 8 | 2 | 1 / 0 | armed, taken by the editor's DC target | 773, 771, 777 / 773, 770, 772 |
| Paint 11.2609 | 2 | 2 | 0 / 0 | armed at the second factory (the first had no window yet), never taken | 371, 369, 369 / 350, 349, 351 |
| Snipping Tool 11.2609 | - | - | - | - | does not start in the lab (no D2D call before it exits) |

What it shows: the spare's cost depends on whether the process uses the GPU anyway, not only on whether it has a DC
target. Paint draws through D2D devices of its own on Direct3D (XAML, Win2D), so GL is loaded already and the unused
spare costs about 19 MB, the device alone, not the 170 MB of the GL stack. The 170 MB case is a windowed process
whose only GPU use would be the spare: D2D for WIC or geometry with no Direct3D at all. None of the three programs
is one. WinUI and XAML programs, the main D2D users here, all bring their own Direct3D devices.

So for default-on: the measured cost is about 19 MB per windowed D2D process that never makes a DC or HWND target
(the XAML programs), against the head start of those that make one (Notepad's first text 140 against 260 ms after
its first frame on 2 CPUs, above), and 170 MB only for a
GPU-less windowed D2D process, which the survey did not find. A cheap way to drop even the 19 MB would be to arm
only once a factory sees no `CreateDevice` on it before its first DC target, but Notepad makes its own devices too,
so that test cannot tell Notepad from Paint; not proposed.
