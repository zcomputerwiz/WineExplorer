#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# undo-files.sh: Undo of a copy and of a move takes back what the operation made and nothing else (BINT-184), without a VM, 64
# and 32 bit: folders over folders that were there, files that were added since, an operation that was cancelled, two drives.
# undo-files-probe.c has the form of the cases. What undo deletes is in the Recycle Bin. W: the Wine build under test.
# OUT, WINEPREFIX (made new, removed at the end). The last line is PASS or FAIL. About four minutes,
# most of them for the 3000 files.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/undofiles-out}
export WINEPREFIX=${WINEPREFIX:-/root/undofiles-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc
mkdir -p "$OUT/y" "$OUT/data/Trash"; rm -f "${OUT:?}/display"
for a in x86_64 i686; do
    $a-w64-mingw32-gcc -municode -O2 -o "$OUT/probe-$a.exe" "$SELF_DIR/../undo-files-probe.c" -lole32 -lshell32 -luuid -luser32 || exit 2
done
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" XDG_DATA_HOME=$OUT/data
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
mount -t tmpfs none "$OUT/y" || exit 2          # another file system: a move is a copy there (the lab's mounts are its own)
Xvfb -displayfd 3 -screen 0 1024x768x24 -noreset 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID; umount "$OUT/y"; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
for i in $(seq 40); do [ -s "$OUT/display" ] && break; sleep 0.5; done
export DISPLAY=:$(cat "$OUT/display")
lab_step boot ./wine wineboot -i; timeout 30 ./server/wineserver -w
ln -sfn "$OUT/y" "$WINEPREFIX/dosdevices/y:"
# a case and under it what is to be: the questions' buttons, the files, the Recycle Bin. A folder on another file system cannot go to
# the Recycle Bin: a second question says so before it is deleted
cat >"$OUT/cases.txt" <<'X'
one file | s/a=new d/ | copy | s/a | d | | | y
= yn/ | d/ s/ s/a=new | a=new
three files | s/a=1 s/b=2 s/c=3 d/ d/z=old | copy | s/a s/b s/c | d | | | y
= yn/ | d/ d/z=old s/ s/a=1 s/b=2 s/c=3 | a=1 b=2 c=3
undo refused | s/a=1 s/b=2 d/ | copy | s/a s/b | d | | | n
= yn/ | d/ d/a=1 d/b=2 s/ s/a=1 s/b=2 |
one deleted since | s/a=1 s/b=2 d/ | copy | s/a s/b | d | | -d/a | y
= yn/ | d/ s/ s/a=1 s/b=2 | b=2
all deleted since | s/a=1 d/ | copy | s/a | d | | -d/a |
= | d/ s/ s/a=1 |
a file replaced | s/b=new d/b=old d/z=old | copy | s/b | d | y | | y
= undo:yn/ | d/ d/z=old s/ s/b=new | b=new
new folder | s/x/a=1 s/x/in/c=3 s/x/none/ d/ | copy | s/x | d | | | y
= yn/ | d/ s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 s/x/none/ | x/ x/a=1 x/in/ x/in/c=3 x/none/
a file added since | s/x/a=1 s/x/in/c=3 s/x/two/e=5 d/ | copy | s/x | d | | d/x/in/mine=m | y
= yn/ | d/ d/x/ d/x/in/ d/x/in/mine=m s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 s/x/two/ s/x/two/e=5 | a=1 c=3 two/ two/e=5
an empty folder added since | s/x/a=1 d/ | copy | s/x | d | | d/x/mine/ | y
= yn/ | d/ d/x/ d/x/mine/ s/ s/x/ s/x/a=1 | a=1
folder over folder | s/x/a=1 s/x/b=2 d/x/b=old d/x/z=old | copy | s/x | d | yy | | y
= undo:yn/ | d/ d/x/ d/x/z=old s/ s/x/ s/x/a=1 s/x/b=2 | a=1 b=2
folders in folders that were there | s/x/in/a=1 s/x/in/deep/b=2 s/x/new/c=3 d/x/in/w=old d/x/in/deep/v=old | copy | s/x | d | yyy | | y
= undo:yn/ | d/ d/x/ d/x/in/ d/x/in/deep/ d/x/in/deep/v=old d/x/in/w=old s/ s/x/ s/x/in/ s/x/in/a=1 s/x/in/deep/ s/x/in/deep/b=2 s/x/new/ s/x/new/c=3 | a=1 b=2 new/ new/c=3
folder over folder, cancelled | s/x/a=1 s/x/b=2 s/x/c=3 d/x/b=old d/x/z=old | copy | s/x | d | yc | | y
= undo:yn/ | d/ d/x/ d/x/b=old d/x/z=old s/ s/x/ s/x/a=1 s/x/b=2 s/x/c=3 | a=1
files, cancelled | s/a=1 s/b=2 s/c=3 d/b=old | copy | s/a s/b s/c | d | c | | y
= undo:yn/ | d/ d/b=old s/ s/a=1 s/b=2 s/c=3 | a=1
folder over folder, No to one, a file added | s/x/a=1 s/x/b=2 s/x/in/c=3 d/x/b=old | copy | s/x | d | yn | d/x/in/mine=m | y
= undo:yn/ | d/ d/x/ d/x/b=old d/x/in/ d/x/in/mine=m s/ s/x/ s/x/a=1 s/x/b=2 s/x/in/ s/x/in/c=3 | a=1 c=3
move, folder over folder, No to one | s/x/a=1 s/x/b=2 s/x/in/c=3 d/x/b=old | move | s/x | d | yn | |
= undo: | d/ d/x/ d/x/b=old s/ s/x/ s/x/a=1 s/x/b=2 s/x/in/ s/x/in/c=3 |
move, one file | s/a=1 d/ | move | s/a | d | | |
= | d/ s/ s/a=1 |
move, new folder | s/x/a=1 s/x/in/c=3 s/x/none/ d/ | move | s/x | d | | |
= | d/ s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 s/x/none/ |
move, a file added since | s/x/a=1 s/x/in/c=3 s/x/two/e=5 d/ | move | s/x | d | | d/x/in/mine=m |
= | d/ d/x/ d/x/in/ d/x/in/mine=m s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 s/x/two/ s/x/two/e=5 |
move, folder over folder | s/x/a=1 s/x/in/c=3 s/x/new/e=5 d/x/z=old d/x/in/w=old | move | s/x | d | yy | |
= undo: | d/ d/x/ d/x/in/ d/x/in/w=old d/x/z=old s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 s/x/new/ s/x/new/e=5 |
move, folder over folder, cancelled | s/x/a=1 s/x/b=2 s/x/c=3 d/x/b=old d/x/z=old | move | s/x | d | yc | |
= undo: | d/ d/x/ d/x/b=old d/x/z=old s/ s/x/ s/x/a=1 s/x/b=2 s/x/c=3 |
move, the folder is there again | s/x/a=1 s/x/in/c=3 d/ | move | s/x | d | | s/x/q=mine |
= | d/ s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 s/x/q=mine |
drives, new folder | s/x/a=1 s/x/in/c=3 y:d/ | copy | s/x | y:d | | | yy
= yn/yn/ | s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 y:d/ |
drives, folder over folder, a file added | s/x/a=1 s/x/in/c=3 y:d/x/z=old | copy | s/x | y:d | y | y:d/x/in/mine=m | y
= undo:yn/ | s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 y:d/ y:d/x/ y:d/x/in/ y:d/x/in/mine=m y:d/x/z=old | a=1 c=3
drives, move | s/x/a=1 s/x/in/c=3 y:d/ | move | s/x | y:d | | |
= | s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 y:d/ |
drives, move, folder over folder, a file added | s/x/a=1 s/x/in/c=3 y:d/x/z=old | move | s/x | y:d | y | y:d/x/in/mine=m |
= undo: | s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 y:d/ y:d/x/ y:d/x/in/ y:d/x/in/mine=m y:d/x/z=old |
a backslash after the target | s/x/a=1 s/x/in/c=3 d/ | copy | s/x | d/x// | | | y
= yn/ | d/ s/ s/x/ s/x/a=1 s/x/in/ s/x/in/c=3 | x/ x/a=1 x/in/ x/in/c=3
move, two of one name | s/1/f=1 s/2/f=2 d/ | move | s/1/f s/2/f | d | y | |
= undo: | d/ s/ s/1/ s/2/ s/2/f=2 |
move, files in the way, No and Yes | s/a=1 s/b=2 d/ | move | s/a s/b | d | | s/a=mine s/b=mine | ny
= undo:yn/yn/ | d/ d/b=2 s/ s/a=1 s/b=mine |
move, files in the way, closed | s/a=1 s/b=2 d/ | move | s/a s/b | d | | s/a=mine s/b=mine | c
= undo:yn/ | d/ d/a=1 d/b=2 s/ s/a=mine s/b=mine |
no Recycle Bin | s/a=1 s/b=2 d/ | copy | s/a s/b | d | | -bin | yyn
= yn/yn/yn/ | d/ d/b=2 s/ s/a=1 s/b=2 |
many files | s/x/f#3000=1 d/x/z=old | copy | s/x | d | y | | y
= undo:yn/ | 3005 | 3000
many files, moved | s/x/f#3000=1 d/x/z=old | move | s/x | d | y | |
= undo: | 3005 |
X
bad=0
for a in x86_64 i686; do
    grep -v '^=' "$OUT/cases.txt" | timeout 300 ./wine "Z:$OUT/probe-$a.exe" "Z:$OUT/data/Trash" 2>"$OUT/times-$a.txt" | tr -d '\r' >"$OUT/got-$a.txt"
    while IFS= read -r line; do
        case $line in =*) ;; *) name=${line%% |*}; continue;; esac
        # the form of what the probe says; of the questions only those of undo, unless undo: stands there
        IFS='|' read -r asked files bin <<<"${line#= }"
        got=$(grep -F "$name | " "$OUT/got-$a.txt" | head -1)
        g_asked=${got#"$name | "}; g_asked=${g_asked%% | files*}; g_undo=${g_asked#*undo:}
        g_files=${got#* | files}; g_files=${g_files%% | bin*}; g_bin=${got#* | bin}
        case $asked in *undo:*) want=${asked#*undo:};; *) want=$asked;; esac
        want=$(echo $want) files=$(echo $files) bin=$(echo $bin)
        if [ -n "$got" ] && [ "$g_undo" = "$want" ] && [ "$(echo $g_files)" = "$files" ] && [ "$(echo $g_bin)" = "$bin" ]; then
            echo "PASS $a $name"
        else
            echo "FAIL $a $name: undo asked $g_undo, files $g_files, bin $g_bin"
            echo "     expected $want | $files | $bin"; bad=1
        fi
    done <"$OUT/cases.txt"
done
[ $bad = 0 ] && { echo "PASS undo-files"; exit 0; }
echo "FAIL undo-files"; exit 1
