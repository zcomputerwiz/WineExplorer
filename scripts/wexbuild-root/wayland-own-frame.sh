#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# wayland-own-frame.sh: a Linux program goes full screen and back, and is maximized and restored, three times each, in the Wayland
# session (BINT-123, BINT-124). Once a program that draws its own frame, as GTK programs and Firefox do (a shadow that is not part
# of its window, a header bar), and once one with the Windows frame. Headless wexcomp, explorer /shell, wayland-resnap-client.c.
# In each state the picture shows the program at its place and size, without its shadow or header bar where it must not have them;
# afterwards it is back at its place with its size; no layout runs into a time limit. The one with its own frame is then sized by two
# of its corners and moved by its header bar with a virtual pointer (wex-vpointer.c).
# Then the group of the program with its own frame ends while its frame is maximized or full screen, by a test hook of the compositor,
# and is made again: the program must still know its state (it is told a change only, and there is none); or it is made again after
# the frame was restored: it must stay restored.
# COMP and W: the compositor and the wow64 build under test. WLR_RENDERER: pixman (default). KIND: own, windows, again-max, again-fs,
# again-restored, hiding or scaled for one of them. hiding: the taskbar hides itself; it comes over the maximized program, not over full screen (BINT-128). scaled: the program with its own frame, on a second monitor at 150 %, sized by its left edges. OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About ten minutes.
[ -n "$W" ] && [ -x "$COMP" ] || { echo "refusing to run: W and COMP name the builds under test"; exit 2; }
OUT=${OUT:-/root/wlown-out}
export WINEPREFIX=${WINEPREFIX:-/root/wlown-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLS=${TOOLS:-$OUT/tools}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools gcc wayland-scanner grim wlr-randr python3
XP=/usr/share/wayland-protocols
[ -r $XP/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml ] || { echo "refusing to run: needs wayland-protocols"; exit 2; }
mkdir -p "$OUT" "$TOOLS"; rm -f "${OUT:?}"/*.png "${OUT:?}"/*.txt
for f in stable/xdg-shell/xdg-shell unstable/xdg-decoration/xdg-decoration-unstable-v1; do n=$(basename $f -unstable-v1)
    wayland-scanner client-header $XP/$f.xml "$TOOLS/$n-client.h"; wayland-scanner private-code $XP/$f.xml "$TOOLS/$n-code.c"; done
gcc -I"$TOOLS" -o "$TOOLS/resnap-client" "$SELF_DIR/../wayland-resnap-client.c" "$TOOLS/xdg-shell-code.c" "$TOOLS/xdg-decoration-code.c" \
    -lwayland-client || exit 2
[ -n "$VP" ] || { build_wl wex-vpointer wlr-virtual-pointer-unstable-v1 vp.h; VP=$TOOLS/wex-vpointer; }
R=$(mktemp -d /tmp/wex-own-XXXXXX); chmod 700 "$R"
export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=${WLR_RENDERER:-pixman} WLR_HEADLESS_OUTPUTS=$([ "$KIND" = scaled ] && echo 2 || echo 1) WEX_SHELL_SOCKET=wex-shell-0
export WLR_RENDERER_ALLOW_SOFTWARE=1
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset DISPLAY WAYLAND_DISPLAY WEX_TEST_DROP_GROUP
case $KIND in again-*) export WEX_TEST_DROP_GROUP=1 ;; esac
mkdir -p "$R/cfg"
echo '<?xml version="1.0"?><labwc_config><core><decoration>server</decoration></core></labwc_config>' >"$R/cfg/rc.xml"
"$COMP" -C "$R/cfg" >"$OUT/comp.log" 2>&1 &
CPID=$!
finish() { watch_lines "$OUT/comp.log"; rm -f "$R"/*-client; (cd "$W" && ./server/wineserver -k); kill $CPID 2>/dev/null; rm -rf "${WINEPREFIX:?}" "${R:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -S "$R/wex-shell-0" ]' || { echo "FAIL no compositor"; head "$OUT/comp.log"; exit 1; }
export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1
wlr-randr --output HEADLESS-1 --custom-mode 1280x800@60Hz >/dev/null 2>&1
[ "$KIND" != scaled ] || wlr-randr --output HEADLESS-1 --pos 0,0 --output HEADLESS-2 --custom-mode 1920x1200@60Hz --scale 1.5 --pos 1280,0 >/dev/null 2>&1
cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
[ "$KIND" != hiding ] || lab_step reg-hiding ./wine reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Taskbar' /v AutoHide /t REG_DWORD /d 1 /f
lab_step reg-wayland ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland /f
timeout 30 ./server/wineserver -w
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
(timeout 900 ./wine explorer.exe /shell >"$OUT/shell.log" 2>&1 &); sleep 15

# the boxes of the program's area without its header bar, and of the header bar, in the picture $1
boxes() { python3 - "$1" <<'PY'
import sys
from PIL import Image, ImageChops
im = Image.open(sys.argv[1]).convert("RGB")
def box(colour):
    mask = None
    for band, value in zip(im.split(), colour):
        near = band.point(lambda p, v=value: 255 if abs(p - v) < 4 else 0)
        mask = near if mask is None else ImageChops.multiply(mask, near)
    return "%d,%d,%d,%d" % (mask.getbbox() or (0, 0, 0, 0))
print(box((0x33, 0x88, 0x55)), box((0x22, 0x44, 0x66)))
PY
}
shot() { grim $([ "$KIND" = scaled ] && echo -s 1 || echo -o HEADLESS-1) "$OUT/$1.png" && boxes "$OUT/$1.png"; }
# state NAME WANTED: the picture shows this within five seconds, and still after another two and a half (a late time limit)
state() { local got
    till 10 'got=$(shot '"$kind-$1"'); [ "$got" = "'"$2"'" ]'; sleep 2.5; got=$(shot "$kind-$1")
    [ "$got" = "$2" ] && ok "$kind: $1 ($got)" || bad "$kind: $1: at $got, expected $2"; }
# drag X Y DX DY: with the button, in STEPS steps (three), GAP ms (100) apart; 15 is what a mouse does. An even and an odd number: a place that was sent back at each second step
# showed with an even one only.
drag() { local n=${STEPS:-3} i m=""; for i in $(seq $n); do m="$m move $(($1 + $3 * i / n)) $(($2 + $4 * i / n)) sleep ${GAP:-100}"; done
    "$VP" ${vw:-1280} 800 move $1 $2 sleep 150 down sleep 200 $m sleep 150 up sleep 300 move 640 790 >>"$OUT/pointer.log" 2>&1; }
# corners: sized by each of its corners and back
corners() { local a b c d x k n gx gy dx dy w; IFS=', ' read -r a x c d x b x <<<"$start"   # the window: a,b to c,d
    for k in bl:6:-6:-60:45 tl:6:6:-60:-45 tr:-6:6:60:-45 br:-6:-6:60:45; do IFS=: read -r n gx gy dx dy <<<"$k"
        [ $gx -gt 0 ] && gx=$((a + gx)) || gx=$((c + gx)); [ $gy -gt 0 ] && gy=$((b + gy)) || gy=$((d + gy)); w=($a $b $c $d)
        [ $dx -lt 0 ] && w[0]=$((a + dx)) || w[2]=$((c + dx)); [ $dy -lt 0 ] && w[1]=$((b + dy)) || w[3]=$((d + dy))
        drag $gx $gy $dx $dy; state "sized by the corner $n in $STEPS steps of $GAP ms" "${w[0]},$((w[1] + 40)),${w[2]},${w[3]} ${w[0]},${w[1]},${w[2]},$((w[1] + 40))"
        drag $((gx + dx)) $((gy + dy)) $((-dx)) $((-dy)); state "and back from $n in $STEPS steps of $GAP ms" "$start"; done; }
# knows STATE: what the compositor told the program last ends like this ("maximized", "full screen" or a number for neither)
knows() { local last; last=$(grep '^configure' "$OUT/$kind.txt" | tail -1 | tr -d '\r')
    [[ $last =~ $1$ ]] && ok "$kind: $2, told: $last" || bad "$kind: $2, told: $last"; }
start_client() {
    (cd "$R" && env $1 RESNAP_FSFILE="$R/fs" RESNAP_MAXFILE="$R/max" RESNAP_HOLDFILE="$R/hold" RESNAP_STATES=1 WAYLAND_DISPLAY=wayland-0 timeout 900 "$TOOLS/resnap-client" "$R/never" 420 300 \
        >"$OUT/$kind.txt" 2>&1 &)
    till 20 '[ "$(shot $kind-start)" != "0,0,0,0 0,0,0,0" ]'; sleep 2; start=$(shot $kind-start); echo "$kind: starts at $start"; }
again() { kind=$1; local start; start_client RESNAP_CSD=1
    if [ $kind = again-restored ]; then touch "$R/hold" "$R/max"
        till 10 'grep -q "dropping the hosted group" "$OUT/comp.log"'; sleep 0.5; rm -f "$R/max"; sleep 1; rm -f "$R/hold"
    elif [ $kind = again-max ]; then touch "$R/max"; state "maximized" "0,40,1280,772 0,0,1280,40"; knows maximized "maximized, hosted again"
    else touch "$R/fs"; state "full screen" "0,0,1280,800 0,0,0,0"; knows "full screen" "full screen, hosted again"; fi
    # that it came back shows in what the program is told and in "back": alone it is told its own size without a state
    grep -q 'test hook: dropping the hosted group' "$OUT/comp.log" || bad "$kind: the group did not end, nothing was tested"
    rm -f "$R/max" "$R/fs"; state "back" "$start"; knows '[0-9]' "back"
    pkill -f "$TOOLS/resnap-client"; sleep 2; }
# scaled: in logical pixels, two of them allowed: the picture of the program is stretched there
near() { local got; for i in $(seq 10); do grim -s 1 "$OUT/$kind-$1.png"; got=$(boxes "$OUT/$kind-$1.png")
        python3 -c 'import sys; a, b = ([int(v) for v in t.replace(" ", ",").split(",")] for t in sys.argv[1:]); sys.exit(any(abs(p - q) > 2 for p, q in zip(a, b)))' "$got" "$2" && break; [ $i = 10 ] && {
        bad "$kind: $1: at $got, expected $2"; return; }; sleep 0.5; done; ok "$kind: $1 ($got)"; }
scaled() { kind=scaled; local l=1710 t=236 r=2130 b=536 y k n gy dy; vw=2560   # it opens in the middle of the monitor with the pointer
    # before the modern frames 14 pixels above the middle
    "$VP" $vw 800 move 1800 700 >>"$OUT/pointer.log" 2>&1; start_client RESNAP_CSD=1
    [ "$(echo "$start" | cut -d, -f5)" -lt 245 ] 2>/dev/null || t=250 b=550
    near "opens on the second monitor" "$l,$((t + 40)),$r,$b $l,$t,$r,$((t + 40))"
    # 44 pixels are 66 there. A size that ends between two real pixels is rounded, and the window grows by one or two (BINT-127).
    for k in 2:100 7:100 7:15; do STEPS=${k%:*} GAP=${k#*:}; for k in bl:-6:44 tl:6:-44; do IFS=: read -r n gy dy <<<"$k"
        [ $n = bl ] && y=$((b + gy)) || y=$((t + gy))
        drag $((l + 6)) $y -60 $dy; [ $n = bl ] && set -- $t $((b + 44)) || set -- $((t - 44)) $b; sleep 2.5
        near "sized by the corner $n in $STEPS steps of $GAP ms" "$((l - 60)),$(($1 + 40)),$r,$2 $((l - 60)),$1,$r,$(($1 + 40))"
        drag $((l - 54)) $((y + dy)) 60 $((-dy)); sleep 2.5; near "and back from $n in $STEPS steps of $GAP ms" "$l,$((t + 40)),$r,$b $l,$t,$r,$((t + 40))"; done; done
    # there is no taskbar on this monitor: maximized it covers all of it, and is not full screen (BINT-128)
    local max="1280,40,2560,800 1280,0,2560,40"
    touch "$R/max"; near "maximized" "$max"; sleep 2.5; knows maximized "maximized without a taskbar"
    touch "$R/fs"; near "full screen from maximized" "1280,0,2560,800 0,0,0,0"; sleep 2.5; knows "full screen" "full screen from maximized"
    rm -f "$R/fs"; near "maximized again" "$max"; sleep 2.5; knows maximized "maximized again"
    rm -f "$R/max"; near "restored" "$l,$((t + 40)),$r,$b $l,$t,$r,$((t + 40))"; sleep 2.5; knows '[0-9]' "restored"
    pkill -f "$TOOLS/resnap-client"; sleep 2; }
# the last two rows are the taskbar's while it is hidden
# BINT-129: over a Linux program the shell does not see the pointer leave the taskbar, and it stays
known() { local got; sleep 1; got=$(shot "$kind-$1"); [ "$got" = "$2" ] && ok "$kind: $1 ($got)" || { [ "$got" = "$3" ] && echo "KNOWN $kind: $1: at $got (BINT-129)" || bad "$kind: $1: at $got, expected $2"; }; }
hiding() { kind=hiding; local max="0,40,1280,798 0,0,1280,40" over="0,40,1280,772 0,0,1280,40" full="0,0,1280,800 0,0,0,0"
    to() { "$VP" 1280 800 move 600 $((800 - $1)) sleep 50 move 640 $((800 - $1)) >>"$OUT/pointer.log" 2>&1; sleep 1; }
    to 400; start_client RESNAP_CSD=1
    touch "$R/max"; state "maximized" "$max"; knows maximized "maximized, the taskbar hides itself"
    to 1; state "the taskbar comes over it" "$over"; to 400; known "and goes" "$max" "$over"
    touch "$R/fs"; state "full screen from maximized" "$full"; knows "full screen" "full screen from maximized"
    to 1; state "no taskbar over full screen" "$full"; to 400
    rm -f "$R/fs"; sleep 5; known "maximized again" "$max" "$over"; knows maximized "maximized again"
    to 1; state "the taskbar comes again" "$over"; to 400
    rm -f "$R/max"; state "restored" "$start"
    pkill -f "$TOOLS/resnap-client"; sleep 2; }
run() { kind=$1; local i start full max limits
    limits=$(grep -c 'timed out\|safety cap' "$OUT/comp.log")
    start_client $2
    # the area is 420x300, with its header bar in the first 40 rows
    python3 - $kind $start <<'PY' && ok "$kind: starts with its size" || bad "$kind: starts at $start"
import sys
area, header = ([int(v) for v in a.split(",")] for a in sys.argv[2:4])
own = sys.argv[1] == "own"
sys.exit(not ([area[2] - area[0], area[3] - area[1]] == [420, 260 if own else 300] and (header == [area[0], area[1] - 40, area[2], area[1]] if own else not any(header))))
PY
    [ $kind = windows ] || { STEPS=2 GAP=100 corners; STEPS=7 GAP=100 corners; STEPS=7 GAP=15 corners; }
    full="0,0,1280,800 0,0,0,0"
    [ $kind = own ] && max="0,40,1280,772 0,0,1280,40" || max="0,26,1280,772 0,0,0,0"
    for i in 1 2 3; do
        touch "$R/fs"; state "full screen $i" "$full"; rm -f "$R/fs"; state "back from full screen $i" "$start"
        touch "$R/max"; state "maximized $i" "$max"; rm -f "$R/max"; state "restored $i" "$start"
    done
    touch "$R/max"; state "maximized before full screen" "$max"; touch "$R/fs"; state "full screen from maximized" "$full"
    rm -f "$R/fs"; state "maximized again" "$max"; rm -f "$R/max"; state "restored at last" "$start"
    if [ $kind = own ]; then local a b c d x; IFS=', ' read -r a x c d x b x <<<"$start"   # the window: a,b to c,d
        drag $((c - 6)) $((d - 6)) 60 45; state "sized by the bottom right corner" "$a,$((b + 40)),$((c + 60)),$((d + 45)) $a,$b,$((c + 60)),$((b + 40))"
        drag $((c + 54)) $((d + 39)) -60 -45; state "and back" "$start"
        drag $((a + 6)) $((b + 6)) -48 -36; state "sized by the top left corner" "$((a - 48)),$((b + 4)),$c,$d $((a - 48)),$((b - 36)),$c,$((b + 4))"
        drag $((a - 42)) $((b - 30)) 48 36; state "back again" "$start"
        drag $((a + 100)) $((b + 20)) 75 60; state "moved by its header bar" "$((a + 75)),$((b + 100)),$((c + 75)),$((d + 60)) $((a + 75)),$((b + 60)),$((c + 75)),$((b + 100))"
    fi
    # as on Windows, a maximized window is not moved by its title bar, and it comes back to its place
    now=$(shot $kind-now); touch "$R/max"; state "maximized to be pulled down" "$max"; knows maximized "maximized"
    drag 400 12 60 180; state "pulled by its title bar it stays maximized" "$max"; knows maximized "pulled"
    rm -f "$R/max"; state "restored after that" "$now"; knows '[0-9]' "restored after that"
    limits=$(($(grep -c 'timed out\|safety cap' "$OUT/comp.log") - limits))
    [ $limits = 0 ] && ok "$kind: no time limit was reached" || bad "$kind: $limits layouts ran into a time limit"
    # its shadow is transparent, so the picture does not show whether it still draws one
    [ $kind = windows ] || { grep -q ' maximized$' "$OUT/$kind.txt" && grep -q ' full screen$' "$OUT/$kind.txt"; } &&
        ok "$kind: the program knows its state" || bad "$kind: the program was not told that it is maximized or full screen"
    pkill -f "$TOOLS/resnap-client"; sleep 2; }
case $KIND in
again-*) again $KIND ;;
scaled) scaled ;;
hiding) hiding ;;
*)  [ "$KIND" = windows ] || run own RESNAP_CSD=1
    [ "$KIND" = own ] || run windows RESNAP_TITLE=Windows
    # another compositor each: the hook ends one group
    [ -n "$KIND" ] || for k in again-max again-fs again-restored hiding scaled; do
        KIND=$k OUT=$OUT/$k WINEPREFIX=$WINEPREFIX-$k TOOLS=$OUT/$k/tools bash "$0" "$@" | grep -v '^PASS wayland'; [ ${PIPESTATUS[0]} = 0 ] || RC=1; done ;;
esac
[ $RC = 0 ] && echo "PASS wayland own-frame" || echo "FAIL wayland own-frame"
exit $RC
