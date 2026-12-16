#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# hosted-paint-150.sh: B288, the island probe's owner window at 150% under the wexcomp shell session. Runs the probe
# (ISLAND_OWNED=1, Direct3D islands on, DWM calls on or off by ISLAND_NODWM) four ways on a headless wexcomp (~/labwc with
# the shell socket; wlr-randr must be installed) and prints how many light-grey (the editor area) pixels the compositor's
# frame has: 100% unhosted, 150% unhosted (native windows, no explorer /shell), 150% unhosted without the DWM calls, 150%
# hosted (explorer /shell with WEX_WAYLAND_NATIVE_WINDOWS=1), then three hosted 150% sizes (the B288 cases). Needs the probe as ~/ibp2-x86_64.exe and ~/cnt.py. 2026-12-15
{
cd ~
B=$HOME/t1229/wow64
one() { label=$1; hosted=$2; scale=$3; nodwm=$4; size=$5
  R=/tmp/b288; rm -rf $R; mkdir -p $R/cfg; chmod 700 $R
  printf '<?xml version="1.0"?>\n<labwc_config><core><decoration>none</decoration></core></labwc_config>\n' > $R/cfg/rc.xml
  export XDG_RUNTIME_DIR=$R WLR_BACKENDS=headless WLR_RENDERER=gles2 WLR_RENDERER_ALLOW_SOFTWARE=1 WLR_HEADLESS_OUTPUTS=1
  unset DISPLAY WAYLAND_DISPLAY
  LABWC_WEX_SHELL_SOCKET=wex-shell-0 $HOME/labwc -C $R/cfg > $R/comp.log 2>&1 &
  C=$!
  for i in $(seq 1 60); do [ -S $R/wayland-0 ] && [ -S $R/wex-shell-0 ] && break; sleep .2; done
  WAYLAND_DISPLAY=wex-shell-0 wlr-randr --output HEADLESS-1 --custom-mode 1280x800 >/dev/null 2>&1
  export WINEPREFIX=$HOME/shpfx WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINEDEBUG=-all
  cd $B
  # B290 capture-on-failure (CAPTURE=1, the default for hosted runs): the shell and the probe log to files in $R from the
  # start (+explorer,+win,+waylanddrv, and WAYLAND_DEBUG for the shell, each uncapped); they are kept in
  # ~/b290-captures/ only when the frame is all black (the probe never logged its popups, owned5=0), else dropped
  CAPTURE=${CAPTURE:-1}
  date +%s.%N > $R/t-start
  if [ $hosted = 1 ] && [ $CAPTURE = 1 ]; then export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1; (env WINEDEBUG=err+all,+explorer,+win,+waylanddrv,+timestamp WAYLAND_DEBUG=1 timeout 120 ./wine explorer.exe /shell >$R/explorer.log 2>&1 &); sleep 15
  elif [ $hosted = 1 ]; then export WAYLAND_DISPLAY=wex-shell-0 WEX_WAYLAND_NATIVE_WINDOWS=1; (timeout 120 ./wine explorer.exe /shell >$R/wine.log 2>&1 &); sleep 15
  else export WAYLAND_DISPLAY=wayland-0; unset WEX_WAYLAND_NATIVE_WINDOWS; fi
  [ -n "$scale" ] && { WAYLAND_DISPLAY=wex-shell-0 wlr-randr --output HEADLESS-1 --scale $scale; sleep 4; }
  rm -f /tmp/ibz.log
  PRB="env"; [ $hosted = 1 ] && [ $CAPTURE = 1 ] && PRB="env WINEDEBUG=err+all,+win,+waylanddrv,+timestamp"
  ($PRB ISLAND_OWNED=1 ${nodwm:+ISLAND_NODWM=1} ${size:+ISLAND_SIZE=$size} ISLAND_FOCUS_LOG=/tmp/ibz.log ISLAND_SECONDS=30 timeout 60 ./wine Z:/home/wexb136/ibp2-x86_64.exe >>$R/wine.log 2>&1 &)
  STK=$R/stacks; rm -rf $STK; mkdir -p $STK
  for i in $(seq 1 600); do
    grep -q "^owned 5" /tmp/ibz.log 2>/dev/null && break
    # the probe reported a lock wait (BNPAD-44 after 10 s): dump its threads while it is still hung (it exits after 60 s)
    if [ $CAPTURE = 1 ] && [ ! -e $STK/done ] && grep -aq "BNPAD-44" $R/wine.log 2>/dev/null; then
      pgrep -af ibp2 > $STK/pgrep.txt 2>&1; which gdb >> $STK/pgrep.txt 2>&1
      for p in $(pgrep -f ibp2 | head -5); do gdb -p $p -batch -ex "thread apply all bt 25" > $STK/stacks-$p.txt 2>&1; done
      touch $STK/done
    fi
    sleep .2
  done
  sleep 6
  grim -t ppm $R/z0.ppm
  echo "== $label hosted=$hosted scale=${scale:-1} nodwm=${nodwm:-0} owned5=$(grep -c "^owned 5" /tmp/ibz.log 2>/dev/null) bnpad=$(cat $R/wine.log $R/explorer.log 2>/dev/null | grep -ac BNPAD-44): $(python3 "$(dirname "$0")/hosted-paint-150.py" $R/z0.ppm)"
  cp $R/z0.ppm ~/b288c-$label.ppm
  # the process list at the time of the frame, then keep the logs of an all-black hosted start (B290)
  ps -eo pid,ppid,stat,etime,args --forest > $R/ps.txt 2>&1
  if [ $hosted = 1 ] && [ $CAPTURE = 1 ] && ! grep -q '^owned 5' /tmp/ibz.log 2>/dev/null; then
    d=~/b290-captures/$label-$(date +%s); mkdir -p $d
    cp -r $R/stacks $R/ps.txt $R/t-start /tmp/ibz.log $d/ 2>/dev/null; date +%s.%N > $d/t-frame
    gzip -c $R/explorer.log > $d/explorer.log.gz; gzip -c $R/wine.log > $d/probe.log.gz; gzip -c $R/comp.log > $d/comp.log.gz
    gzip -c $R/z0.ppm > $d/z0.ppm.gz; WAYLAND_DISPLAY=wex-shell-0 wlr-randr > $d/randr.txt 2>&1
    echo "   captured an all-black start in $d"
  fi
  $B/server/wineserver -k; kill $C; wait $C 2>/dev/null
  cd ~
}
one ns100 0 "" ""
one ns150 0 1.5 ""
one ns150n 0 1.5 1
one h150 1 1.5 ""
# B288: a window the shell's 120->180 conversion makes wider than the output (880x520 becomes 1328 wide, the window
# clamps it to 1292; 1280 is the output width): an unfixed driver commits a transparent dummy buffer over its contents
# (grey ~32000); a window that stays within the output (640x380) paints either way. A frame is good above 300000.
one h150w 1 1.5 "" 880,520
one h150w2 1 1.5 "" 880,400
one h150s 1 1.5 "" 640,380
echo G288CDONE
} > ~/hosted-paint-150.out 2>&1
