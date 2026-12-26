#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The environment that a Windows program gets when it is started from Linux: every variable arrives whole, also when most of
# them get the prefix WINE_HOST_ (HOME, PATH, XDG_*), as in the short environments that session services pass (B365). No screen.
#
#   W=WINE_BUILD run-environment.sh RUN_DIR
#
# RUN_DIR is made new. The last line is PASS or FAIL.
[ -n "$W" ] && [ -n "$1" ] || { echo "usage: W=WINE_BUILD $0 RUN_DIR"; exit 2; }
run=$1
[ ! -e "$run" ] || { echo "refusing to run: $run exists"; exit 2; }
mkdir -p "$run"; run=$(readlink -f "$run")
unset DISPLAY WAYLAND_DISPLAY
export WINEPREFIX="$run/prefix" WINESERVER="$W/server/wineserver" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
trap '"$WINESERVER" -k 2>/dev/null' EXIT
timeout 300 "$W/wine" wineboot -i > "$run/boot.log" 2>&1
rc=0
last='WEX_LAST=the last variable, which has to arrive whole, up to this end'
# the length of the values moves the place where a buffer that is too small ends
for n in 0 1 2 3 4 6 8 12 16 24; do
  for length in 1 7 23 60; do
    vars=(); value=$(printf '%*s' $length '' | tr ' ' v)
    for i in $(seq $n); do vars+=("XDG_TEST_$i=$value"); done
    env -i HOME=/tmp PATH=/usr/bin:/bin WINEPREFIX="$WINEPREFIX" WINESERVER="$WINESERVER" WINEDEBUG=-all "${vars[@]}" "$last" \
      timeout 60 "$W/wine" cmd /c set > "$run/set-$n-$length.txt" 2>"$run/err-$n-$length.txt"
    tr -d '\r' < "$run/set-$n-$length.txt" > "$run/set.txt"
    whole=$(grep -cE "^WINE_HOST_XDG_TEST_[0-9]+=$value\$" "$run/set.txt")
    if grep -qxF "$last" "$run/set.txt" && [ "$whole" = "$n" ]; then echo "PASS $n variables with the prefix, values of $length"
    else echo "FAIL $n variables with the prefix, values of $length: $whole whole, last: $(grep -a '^WEX_LAST' "$run/set.txt" | cut -c1-120)"; rc=1; fi
  done
done
[ $rc = 0 ] && echo "PASS environment" || echo "FAIL environment"
exit $rc
