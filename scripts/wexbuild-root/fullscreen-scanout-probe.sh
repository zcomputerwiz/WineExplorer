#!/bin/bash
# EXCLUSIVE: uses fixed paths (/root/gdbso, /root/labwc-gdb.sh, /root/pc-out): no concurrent lab runs.
# Structural probe for direct scanout of a hosted full-screen native (BINT-26 follow-up). wlroots tries direct scanout only when the
# output's render list has exactly one entry, and calls wlr_output_is_direct_scanout_allowed then; so a count of those calls
# (timestamped, next to the case's timestamped steps) says in which phases the list was a single buffer. The headless lab backend cannot
# scan out, so this is not the real measurement (needs a DRM output and a full-screen player). Run in wexbuild as root:
#   COMP_LABWC=/root/wexcomp-b301-build/labwc W=/root/WE-prefetch/build/wow64 bash fullscreen-scanout-probe.sh
cat > /root/gdbso <<'G'
set pagination off
set breakpoint pending on
handle SIGUSR1 nostop noprint pass
break wlr_output_is_direct_scanout_allowed
commands
silent
shell date +%T.%N | tr '\n' ' '
printf "TRYSCANOUT\n"
continue
end
run
G
printf '#!/bin/sh\nexec gdb -batch -x /root/gdbso --args %s "$@"\n' "${COMP_LABWC:-/root/wexcomp-b301-build/labwc}" > /root/labwc-gdb.sh
chmod +x /root/labwc-gdb.sh
here=$(dirname "$0")
NAMES=foot NATIVE=foot OUTPUTS=1 FSTARTS=${FSTARTS:-restored} FSETTLE=3 WINEDEBUG=-all WLR_RENDERER=pixman COMP=/root/labwc-gdb.sh \
    W=${W:-/root/WE-prefetch/build/wow64} CASE=${CASE:-fullscreen} timeout 600 bash "$here/wayland-placement-cases.sh" 2>&1 |
    while IFS= read -r l; do echo "$(date +%T.%N) $l"; done | grep -a 'full screen\|back from\|PASS\|FAIL\|scanout' | cut -c1-170
pkill -f "gdb -batch -x /root/gdbso" 2>/dev/null   # a timed-out run leaves gdb and labwc holding the lab socket
echo "single-entry render lists (timestamps):"; grep -a TRYSCANOUT /root/pc-out/comp.log
