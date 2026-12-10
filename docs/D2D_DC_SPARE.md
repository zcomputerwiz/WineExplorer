<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->
# d2ddcspare: D2D's device created in the background (2026-12-10)

Status: built and measured. Wine `claude/d2d-dc-spare` 90631efd plus the comment fix 0c551bcf, on F 4ce52880.
Approved for batch 1202, off by default (`WINE_EXPERIMENTAL=d2ddcspare`). Background: the "device creation" item of
`DCOMP_SURFACE_FRAMES.md` (part 1 of "Next: the editor thread").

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
  device: about 170 MB. This is why the flag stays off by default. Default-on needs a guard first, for example
  arming the spare only in a process with a window, or creating it lazily at the first GDI-interop call. That is a
  later item.
- **Double device.** When a target comes before the spare is ready, the target creates its own device without
  waiting (3 runs, `+d2d`: "takes the spare" 0 times, the spare finished afterwards). The late spare stays unused
  and costs about 20 MB more; the GL libraries are loaded by then.
- In the probe, a DC target that takes a ready spare is created in 34-39 ms, against 290-330 ms cold.

Tests: the d2d1 tests, 0 failures at 64 bits (25670 tests) and 32 bits (25234 tests), flag on and off.
