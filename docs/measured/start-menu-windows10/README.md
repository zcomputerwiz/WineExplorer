# The Start menu of Windows 10 in numbers

Measured with `scripts/probes/startmenu-probe.cs` (docs/FLUENT_START_MENU.md, section 7) on our own Windows 10 machine, 10.0.19045, a virtual machine
without 3D graphics and without a network, 2026-12-28. The program says "windows 6.2" because it has no manifest. Places, sizes and colours only; no pictures.

| File | Screen | Scale | Theme | Parts |
|---|---|---|---|---|
| `start-100-light.txt` | 1920x1080 | 100 % | light (programs and system) | all |
| `start-100-dark.txt` | 1920x1080 | 100 % | dark | edge, focus, hover, menus |
| `start-100-1366x768.txt` | 1366x768 | 100 % | light | edge, tree |
| `start-150-light.txt` | 1920x1080 | 150 % | light | edge, tree, focus |

The theme was set in the registry and the shell started again; the scale by `LogPixels` and a restart. The accent colour is the default one (0078D7).
