#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# appbar-room.sh: docked bars of programs (SHAppBarMessage) take their place out of the work area (BINT-113): appbar-room-probe.c in
# the X11 or the Wayland session, 64- and 32-bit, compared with what Windows 11 does (docs/WINDOWS_APPBARS.md). SESSION=x11
# (default): Xvfb, explorer /shell in the virtual desktop, also a program that knows nothing of the DPI at 144 DPI. SESSION=wayland
# with COMP, the compositor: two outputs, a bar goes to the second one. W: the Wine build under test. OUT, WINEPREFIX (made new,
# removed at the end). A maximized program that hangs
# must not hold up the taskbar ("hung"). The last line is PASS or FAIL. About three minutes.
SESSION=${SESSION:-x11}
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
[ "$SESSION" = x11 ] || [ -x "$COMP" ] || { echo "refusing to run: COMP names the compositor"; exit 2; }
OUT=${OUT:-/root/appbar-out}
export WINEPREFIX=${WINEPREFIX:-/root/appbar-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc python3
mkdir -p "$OUT"; rm -f "${OUT:?}/display" "${OUT:?}"/*.txt
for a in x86_64 i686; do $a-w64-mingw32-gcc -municode -O2 -o "$OUT/appbar-$a.exe" "$SELF_DIR/../appbar-room-probe.c" -lshell32 -luser32 -lgdi32 || exit 2; done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY
if [ "$SESSION" = x11 ]; then
    need_tools Xvfb
    Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/server.log" 2>&1 &
else
    need_tools wlr-randr
    R=$(mktemp -d /tmp/wex-bar-XXXXXX); chmod 700 "$R"
    export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=2 WEX_SHELL_SOCKET=wex-shell-0
    mkdir -p "$R/cfg"; echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
    "$COMP" -C "$R/cfg" >"$OUT/server.log" 2>&1 &
fi
SPID=$!
finish() { (cd "$W" && ./server/wineserver -k); kill $SPID 2>/dev/null; rm -rf "${WINEPREFIX:?}"; [ -z "$R" ] || rm -rf "${R:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
if [ "$SESSION" = x11 ]; then
    till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
    export DISPLAY=:$(cat "$OUT/display"); start="/desktop=Default,1280x800 /shell"
else
    till 40 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; exit 1; }
    export WAYLAND_DISPLAY=wex-shell-0; start=/shell
    wlr-randr --output HEADLESS-1 --custom-mode 1280x800 --pos 0,0 --output HEADLESS-2 --custom-mode 1024x768 --pos 1280,0 >/dev/null 2>&1
fi
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
lab_step reg-driver ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d "$SESSION" /f
[ "$SESSION" != x11 ] || lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
RC=0
shell() { (timeout 600 ./wine explorer.exe $start >>"$OUT/shell.log" 2>&1 &); sleep 15; }
# probe NAME WIDTH [ARGUMENT]
probe() { timeout 150 ./wine "$OUT/appbar-$2.exe" $3 2>/dev/null | tr -d '\r' >"$OUT/$1.txt"; check "$1" "$3"; }
check() { python3 - "$OUT/$1.txt" "$1" "$2" <<'PY' || RC=1
import re, sys
lines = open(sys.argv[1]).read().splitlines(); name = sys.argv[2]; mode = sys.argv[3]; near = 1 if mode == "unaware" else 0
fails = 0; count = 0
def check(what, got, wanted, slack=0):
    global fails, count
    count += 1
    if got != wanted and not (slack and got and len(got) == len(wanted) and all(abs(a - b) <= slack for a, b in zip(got, wanted))):
        fails += 1; print("FAIL %s: %s: %s, expected %s" % (name, what, got, wanted))
monitors = [tuple(map(int, re.search(r": (-?\d+),(-?\d+),(-?\d+),(-?\d+)", l).groups())) for l in lines if l.startswith("monitor ")]
if not monitors or lines[-1] != "end": print("FAIL %s: the probe did not run to its end" % name); sys.exit(1)
steps = []
for l in lines:
    m = re.match(r"\s*(.*?): work (.*); maximized (.*); events (.*)", l)
    if m: steps.append((m[1], [tuple(map(int, w.split(","))) for w in m[2].split()], tuple(map(int, m[3].split(","))), m[4]))
l0, t0, R, B = monitors[0]; T = steps[0][1][0][3]; other = monitors[1:]
check("the taskbar's place is taken at the start", steps[0][1], [(l0, t0, R, T)] + other); check("there is a taskbar", T < B, True)
frame = [a - b for a, b in zip(steps[0][2], steps[0][1][0])]
if mode == "hung":
    want = {"31": (0, 50, R, T), "32": (0, 0, R, T)}
    during = [re.search(r"answers (\d), (\d+) ms; a question (\d+) ms; what is posted (\d), (\d+) ms", l) for l in lines if "meanwhile:" in l]
    check("the taskbar answers within a second while a maximized program hangs", [m[1] == "1" and int(m[2]) < 1000 and int(m[3]) < 1000 and m[4] == "1" and int(m[5]) < 1000 for m in during], [True] * 2)
    check("the program hung all the time", "30 it still hangs: 1" in lines, True)
    check("the new work area is known at once", [s[1][0] for s in steps if s[0] == "29"], [(0, 40, R, T)])
    check("the bar hears of it afterwards", "A:abn1" in {s[0]: s[3] for s in steps}["31"], True)
elif mode == "auto":
    want = {"27": (0, 0, R, B), "28": (0, 0, R, T)}
else:
    b11 = min(T, B - 40)
    want = {"2": (0, 0, R, T), "3": (0, 0, R, T), "4": (0, 0, R, T), "5": (0, 40, R, T), "6": (0, 40, R, T), "7": (0, 40, R, T), "8": (0, 60, R, T),
        "9": (80, 60, R, T), "11": (80, 0, R, b11), "12": (80, 140, R, T), "13": (80, 40, R, T), "14 A hidden": (80, 40, R, T),
        "14 A shown": (80, 40, R, T), "15 A's window elsewhere": (80, 40, R, T), "16": (80, 40, R, T), "17": (80, 0, R, T), "18": (80, 0, R, T),
        "19": (80, 0, R, T), "20": (80, 0, R, T), "21": (0, 0, R, T), "24": (0, 0, R, T), "25 the child's bar": (0, 50, R, T),
        "25 three seconds later": (0, 0, R, T), "26 the child's bar": (0, 50, R, T), "26 three seconds later": (0, 0, R, T),
        "after a new bar": (0, 0, R, T), "after a question": (0, 0, R, T), "after a set": (0, 40, R, T), "after the removal": (0, 0, R, T)}
    if mode == "unaware": want["25 the child's bar"] = want["26 the child's bar"] = (0, 33, R, T)   # the child knows the DPI
    answers = {"2 set without new": (0, 0, R, 40), "4 ask A top 40": (0, 0, R, 40), "7 ask B top 30": (0, 40, R, 30), "7 set B top 30": (0, 40, R, 30),
        "8 set A top 60": (0, 0, R, 60), "9 set B left 80": (0, 60, 80, T), "10 ask A left 50, after B": (80, 0, 50, T),
        "11 set A bottom 40": (0, B - 40, R, T), "12 set A top, 100 from the edge": (0, 100, R, 140), "18 set A edge 7": (0, 0, R, 40)}
    for what, rect in answers.items():
        m = [re.search(r"ret (\d+), edge \d+, rect (.*)", l) for l in lines if l.startswith(what + ":")]
        check(what, m and (int(m[0][1]),) + tuple(map(int, m[0][2].split(","))), (1,) + rect, near)
    said = [re.sub(r"^\d+ ", "", l) for l in lines]
    check("a second ABM_NEW is refused", "new A again: ret 0, edge 0, rect 0,0,0,0" in said, True)
    check("one bar hides at an edge", ["A hides left: ret 1" in said, "B hides left: ret 0" in said, "hidden bar: edge 3: B" in said, "hidden bar: edge 2: A" in said], [True] * 4)
    events = {s[0]: s[3] for s in steps}
    check("the same place again tells nobody", events["6"], "none")
    check("the other bar hears of a place", ["A:abn1" in events["7"], "B:abn1" in events["8"]], [True] * 2)
    check("everybody hears of the work area", ["M:size" in events["5"], "M:setting0x2f" in events["5"], "A:abn1" in events["5"]], [True] * 3)
seen = set()
for step, works, maximized, _ in steps[1:]:
    if step not in want: continue
    seen.add(step)
    rest = [(l, t + 40, r, b) if step == "19" else (l, t, r, b) for l, t, r, b in other]
    check("work area, step " + step, sum(works, ()), sum([want[step]] + rest, ()), near)
    if name.startswith("wayland") and step == "14 A hidden" and maximized != tuple(a + b for a, b in zip(want[step], frame)):
        print("KNOWN %s: the maximized window is at %s while a docked bar is hidden (BINT-113)" % (name, maximized)); continue
    check("the maximized window follows, step " + step, maximized, tuple(a + b for a, b in zip(want[step], frame)), near)
missing = [s for s in want if s not in seen and not (s == "19" and not other)]
check("all steps ran", missing, [])
bar = re.search(r"state (\d+); place ret 1, edge 3, rect (-?\d+),(-?\d+),(-?\d+),(-?\d+)", "\n".join(l for l in lines if l.startswith("1 taskbar")))
check("the taskbar's state and place", bar and tuple(map(int, bar.groups())), (2, 0, T, R, B), near)
if mode == "auto":
    hidden = [l for l in lines if l.startswith("27")]
    check("the hidden taskbar", ["state 1; place ret 1, edge 3, rect 0,%d,%d,%d," % (T, R, B) in hidden[2], hidden[3].endswith("the taskbar")], [True] * 2)
print("PASS %s: %d checks" % (name, count) if not fails else "%s: %d of %d checks failed" % (name, fails, count))
sys.exit(fails > 0)
PY
}
shell
probe "$SESSION-64" x86_64; probe "$SESSION-32" i686; probe "$SESSION-taskbar" x86_64 auto; probe "$SESSION-hung" x86_64 hung
if [ "$SESSION" = x11 ]; then
    ./server/wineserver -k; timeout 30 ./server/wineserver -w
    lab_step reg-dpi ./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 144 /f; timeout 30 ./server/wineserver -w
    shell; probe x11-144-aware x86_64; probe x11-144-unaware i686 unaware
fi
[ $RC = 0 ] && echo "PASS appbar-room $SESSION" || echo "FAIL appbar-room $SESSION"
exit $RC
