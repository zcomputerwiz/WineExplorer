#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# printers-check.sh: printers as programs see them, without a VM: a CUPS of the test's own on its own socket, with
# ippeveprinter as the network printer behind it. 64 and 32 bit.
#   a printer that is added while Windows programs run; the default printer; a page through GDI arrives at the printer;
#   the jobs of a stopped printer: list, pause, resume, cancel; a limited user is refused what only administrators may do;
#   a document that CUPS refuses: the program hears of it and no job is left; no CUPS: an empty list at once, no wait.
# Everything runs as an ordinary user of the script's own (wexprint, made and removed), CUPS as root.
# Not covered: a machine registry that the user may not write (an installed machine), the Printers folder, the wizard and
# the queue window, USB printers, finding printers on the network.
# W: the Wine build under test, readable for everybody. OUT (made new, removed first). Needs root, cups (the whole package:
# its parts alone cannot convert PostScript for a driverless printer), cups-ipp-utils. Last line: PASS or FAIL printers-check.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
[ "$(id -u)" = 0 ] || { echo "refusing to run: it needs root for its CUPS and its user"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
need_tools cupsd lpadmin lpstat ippeveprinter x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc runuser useradd xvfb-run
OUT=${OUT:-/var/tmp/printers-out}; U=wexprint
id $U >/dev/null 2>&1 && { echo "refusing to run: the user $U exists"; exit 2; }
rm -rf "${OUT:?}"; mkdir -p "$OUT/cups/state" "$OUT/cups/cache" "$OUT/cups/tmp" "$OUT/cups/spool" "$OUT/paper" "$OUT/home"
for a in x86_64:64 i686:32; do
    ${a%:*}-w64-mingw32-gcc -municode -O2 -Wall -o "$OUT/probe${a#*:}.exe" "$SELF_DIR/printers-probe.c" -lwinspool -lgdi32 \
        >"$OUT/build.log" 2>&1 || tool_failed "printers-probe (${a#*:} bit)" "$OUT/build.log"
done
useradd -M -d "$OUT/home" -s /bin/bash $U || exit 2
PIDS=
as_user() { runuser -u $U -- env -i PATH="$PATH" HOME="$OUT/home" CUPS_SERVER="$OUT/cups/sock" WINEPREFIX="$OUT/home/pfx" \
    WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" "$@"; }
finish() { as_user "$W/server/wineserver" -k; kill $PIDS 2>/dev/null; sleep 1; pkill -u $U; userdel $U 2>/dev/null; }
trap finish EXIT
chown -R $U: "$OUT/home" "$OUT/paper"; chmod 755 "$OUT" "$OUT/cups"
FAIL=0
pass() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; }
is() { [ "$2" = "$3" ] && pass "$1" || bad "$1: \"$2\", not \"$3\""; }
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
probe() { local b=$1; shift; as_user timeout 120 "$W/wine" "$OUT/probe$b.exe" "$@" 2>/dev/null | tr -d '\r'; }
lp_root() { local p=$1; shift; CUPS_SERVER="$OUT/cups/sock" "$p" "$@"; }

cat >"$OUT/cups/cupsd.conf" <<EOC
Listen $OUT/cups/sock
LogLevel debug
WebInterface No
Browsing Off
<Location />
  Order allow,deny
  Allow all
</Location>
<Location /admin>
  AuthType Default
  Require user root
  Order allow,deny
  Allow all
</Location>
<Policy default>
  JobPrivateAccess default
  JobPrivateValues default
  <Limit Hold-Job Release-Job Restart-Job Cancel-Job Set-Job-Attributes>
    Require user @OWNER root
    Order deny,allow
  </Limit>
  <Limit CUPS-Add-Modify-Printer CUPS-Delete-Printer CUPS-Set-Default Pause-Printer Resume-Printer Purge-Jobs>
    AuthType Default
    Require user root
    Order deny,allow
  </Limit>
  <Limit All>
    Order deny,allow
  </Limit>
</Policy>
EOC
cat >"$OUT/cups/cups-files.conf" <<EOC
ServerRoot $OUT/cups
StateDir $OUT/cups/state
CacheDir $OUT/cups/cache
TempDir $OUT/cups/tmp
RequestRoot $OUT/cups/spool
ErrorLog $OUT/cups/error_log
AccessLog $OUT/cups/access_log
PageLog $OUT/cups/page_log
SystemGroup root
EOC
cupsd -f -c "$OUT/cups/cupsd.conf" -s "$OUT/cups/cups-files.conf" >"$OUT/cupsd.log" 2>&1 & PIDS="$PIDS $!"
till 40 'lp_root lpstat -r 2>/dev/null | grep -q "is running"' || { echo "FAIL CUPS does not start"; tail -5 "$OUT/cupsd.log"; echo "FAIL printers-check"; exit 1; }
runuser -u $U -- ippeveprinter -r off -k -p 8631 -d "$OUT/paper" "Lab Printer" >"$OUT/ippeve.log" 2>&1 & PIDS="$PIDS $!"
sleep 2

as_user timeout 300 xvfb-run -a "$W/wine" wineboot -i >"$OUT/boot.log" 2>&1
is "no printer yet" "$(probe 64 list)" ""
# a program that keeps running, so that the next ones do not start Wine anew
as_user "$W/wine" "$OUT/probe64.exe" list >/dev/null 2>&1
lp_root lpadmin -p LabIPP -E -v ipp://127.0.0.1:8631/ipp/print -m everywhere >"$OUT/lpadmin.log" 2>&1 || bad "lpadmin: $(tail -1 "$OUT/lpadmin.log")"
for b in 64 32; do
    is "$b bit: a printer that was just added" "$(probe $b list | cut -d'|' -f1,2)" "LabIPP|CUPS:LabIPP"
    probe $b default LabIPP >/dev/null; is "$b bit: it can be made the default" "$(probe $b default)" LabIPP
    rm -f "$OUT"/paper/*
    is "$b bit: a page" "$(probe $b print LabIPP "Page from $b bit" | tail -1)" printed
    till 80 '[ -n "$(find "$OUT/paper" -type f -size +0 2>/dev/null)" ]' && pass "$b bit: it arrives at the printer ($(ls "$OUT/paper" | head -1))" || bad "$b bit: nothing arrives at the printer"
done

# two programs that print at the same time: each document arrives whole
rm -f "$OUT"/paper/*; lp_root cupsdisable LabIPP
for x in Alpha Beta; do probe 64 pages LabIPP "Long$x" 60 >"$OUT/long-$x" & done; wait %- %+ 2>/dev/null; till 240 '[ -s "$OUT/long-Alpha" ] && [ -s "$OUT/long-Beta" ]'
is "two long documents at once" "$(cat "$OUT/long-Alpha" "$OUT/long-Beta" | tr '\n' ' ')" "printed printed "
for x in Alpha Beta; do
    F=$(grep -a -l "(Long$x page 1)\|Long$x" "$OUT"/cups/spool/d* 2>/dev/null | head -1); O=Alpha; [ $x = Alpha ] && O=Beta
    N=$(grep -a -c '^%%Page:' "$F" 2>/dev/null)
    [ "$N" = 60 ] && ! grep -a -q "Long$O" "$F" && pass "Long$x has its 60 pages and nothing of the other" || bad "Long$x: ${N:-no file} pages in ${F:-no file}, $(grep -a -c "Long$O" "$F" 2>/dev/null) lines of the other"
done
lp_root cancel -a LabIPP; lp_root cupsenable LabIPP
[ -z "$(find "$OUT/home" -name '*.SPL' 2>/dev/null)" ] && pass "no spool file is left" || bad "spool files: $(find "$OUT/home" -name '*.SPL' | head -3 | tr '\n' ' ')"

# the wizard's way of adding, as root and as the user
chmod 755 /root 2>/dev/null
is "a limited user may not add a printer" "$(probe 64 add LabWiz ipp://127.0.0.1:8631/ipp/print | cut -d' ' -f1,2)" "status 0xc0000022"
GOT=$(env CUPS_SERVER="$OUT/cups/sock" WINEPREFIX="$OUT/rootpfx" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" timeout 300 xvfb-run -a "$W/wine" "$OUT/probe64.exe" add LabWiz ipp://127.0.0.1:8631/ipp/print 2>/dev/null | tr -d '\r')
is "root adds one as the wizard does" "$(echo "$GOT" | cut -d' ' -f1,2)" "status 0"; echo "     $GOT"
till 40 'lp_root lpstat -p LabWiz 2>/dev/null | grep -q "is idle"' && pass "it is ready" || bad "it is not ready: $(lp_root lpstat -p LabWiz 2>&1)"
rm -f "$OUT"/paper/*; is "a page for it" "$(probe 64 print LabWiz "Wizard page" | tail -1)" printed
till 80 '[ -n "$(find "$OUT/paper" -type f -size +0 2>/dev/null)" ]' && pass "it arrives" || bad "nothing arrives: $(grep -a 'LabWiz\|Wizard' "$OUT/cups/error_log" | tail -2 | cut -c1-200)"
lp_root lpadmin -x LabWiz 2>/dev/null; env WINEPREFIX="$OUT/rootpfx" "$W/server/wineserver" -k

# a stopped printer keeps its jobs
lp_root cupsdisable LabIPP
is "a page for a stopped printer" "$(probe 64 print LabIPP "Waiting page" | tail -1)" printed
till 40 'probe 64 jobs LabIPP | grep -q "Waiting page"' && pass "the job is in the queue" || bad "the queue: $(probe 64 jobs LabIPP)"
JOB=$(probe 64 jobs LabIPP | grep "Waiting page" | cut -d'|' -f1)
is "with the user's name" "$(probe 32 jobs LabIPP | grep "Waiting page" | cut -d'|' -f3)" $U
is "the user pauses it" "$(probe 64 job LabIPP "$JOB" pause)" done
is "it is held" "$(probe 64 jobs LabIPP | grep "Waiting page" | cut -d'|' -f4)" 0x1
is "and goes on" "$(probe 64 job LabIPP "$JOB" resume)" done
is "and cancels it" "$(probe 32 job LabIPP "$JOB" cancel)" done
till 40 '! probe 64 jobs LabIPP | grep -q "Waiting page"' && pass "the queue is empty" || bad "the queue: $(probe 64 jobs LabIPP)"
is "a limited user may not stop the printer" "$(probe 64 printer LabIPP pause)" "error 5"
lp_root lpstat -p LabIPP | grep -q disabled && pass "nothing changed" || bad "the printer was started"

# a printer that takes no PostScript: a raw queue whose job asks for a format nobody knows
lp_root lpadmin -p LabBad -E -v file:///dev/null -o document-format=application/x-nobody >/dev/null 2>&1
if as_user lpoptions -p LabBad -o document-format=application/x-nobody >/dev/null 2>&1; then
    GOT=$(probe 64 print LabBad "Refused page" | tail -1)
    [ "$GOT" != printed ] && pass "a refused document is an error ($GOT)" || bad "a refused document counts as printed"
    is "and leaves no job" "$(probe 64 jobs LabBad)" ""
fi
lp_root lpadmin -x LabBad 2>/dev/null

# root's printer goes away, then CUPS as a whole
lp_root lpadmin -x LabIPP; is "a printer that was removed" "$(probe 64 list)" ""
kill ${PIDS%% [0-9]*} 2>/dev/null; pkill -f "cupsd -f -c $OUT/cups/cupsd.conf"; till 40 '! pgrep -f "cupsd -f -c $OUT/cups" >/dev/null'; rm -f "$OUT/cups/sock"
S=$SECONDS; is "without CUPS: no printer" "$(probe 64 list)" ""
[ $((SECONDS - S)) -le 10 ] && pass "and no wait ($((SECONDS - S)) s)" || bad "that took $((SECONDS - S)) s"

[ $FAIL = 0 ] && { echo "PASS printers-check"; exit 0; }
echo "FAIL printers-check"; exit 1
