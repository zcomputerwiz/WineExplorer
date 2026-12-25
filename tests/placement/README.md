# What WINDOWPLACEMENT counts from

`placement.exe [arrange]` prints a window's rectangle beside what `GetWindowPlacement` says, and where `SetWindowPlacement` puts it, on every monitor: as the monitors
are, then with a strip reserved at the left (50) and at the top (30) of one monitor after the other, as a taskbar does. `arrange` extends the desktop and puts the other
monitors to the right and to the left of the first one, 1024x768 each; it changes the display settings, so it is for a lab machine only.

    cl /MT /D_CRT_SECURE_NO_WARNINGS placement.c user32.lib shell32.lib gdi32.lib
    x86_64-w64-mingw32-gcc -o placement.exe placement.c -lgdi32

Windows 10 19045 with one monitor (Hyper-V, 2026-12-25). **With one monitor at (0,0) `rcWork` and `rcWork - rcMonitor` are the same, so this does not tell which of the two
Windows uses; two monitors were not measured.** What it does show: the minimum position is moved like the rectangle, tool windows are not moved, and what was read can be
set again, maximized too.

```
as it is: monitor 0 (0,0)-(1024,768) primary, work (0,0)-(1024,728)
 on monitor 0
  normal                       window (200,150)-(600,450), show 1, normal (200,150)-(600,450), min (-1,-1), max (-1,-1)
  moved away and set again     window (200,150)-(600,450), show 1, normal (200,150)-(600,450), min (-1,-1), max (-1,-1)
  maximized                    window (-8,-8)-(1032,736), show 3, normal (200,150)-(600,450), min (-1,-1), max (-1,-1)
  minimized                    window (-32000,-32000)-(-31840,-31972), show 2, normal (200,150)-(600,450), min (-32000,-32000), max (-1,-1)
  restored                     window (200,150)-(600,450), show 1, normal (200,150)-(600,450), min (-32000,-32000), max (-1,-1)
  maximized one set again      window (-8,-8)-(1032,736), show 3, normal (200,150)-(600,450), min (-1,-1), max (-1,-1)
  set to monitor + (100,120)   window (100,120)-(500,420), show 1, normal (100,120)-(500,420), min (-1,-1), max (-1,-1)
  tool window                  window (200,150)-(600,450), show 1, normal (200,150)-(600,450), min (-1,-1), max (-1,-1)
strips on monitor 0: monitor 0 (0,0)-(1024,768) primary, work (50,30)-(1024,728)
 on monitor 0
  normal                       window (200,150)-(600,450), show 1, normal (150,120)-(550,420), min (-1,-1), max (-1,-1)
  moved away and set again     window (200,150)-(600,450), show 1, normal (150,120)-(550,420), min (-1,-1), max (-1,-1)
  maximized                    window (42,22)-(1032,736), show 3, normal (150,120)-(550,420), min (-1,-1), max (-1,-1)
  minimized                    window (-32000,-32000)-(-31840,-31972), show 2, normal (150,120)-(550,420), min (-32050,-32030), max (-1,-1)
  restored                     window (200,150)-(600,450), show 1, normal (150,120)-(550,420), min (-32050,-32030), max (-1,-1)
  maximized one set again      window (42,22)-(1032,736), show 3, normal (150,120)-(550,420), min (-1,-1), max (-1,-1)
  set to monitor + (100,120)   window (150,150)-(550,450), show 1, normal (100,120)-(500,420), min (-1,-1), max (-1,-1)
  tool window                  window (200,150)-(600,450), show 1, normal (200,150)-(600,450), min (-1,-1), max (-1,-1)
```
