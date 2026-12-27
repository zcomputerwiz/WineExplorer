#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# eventvwr-check.sh: Event Viewer through its window, without a VM. A plain prefix has an EventLog service of its own, so nothing is
# faked: eventlog-probe.exe writes events the way the service's clients do, eventvwr-drive.exe works the console from another process.
#   the tree; the list, the newest or the oldest first; an event that is written while the log is shown; a log nobody may read; the
#   service stopped and started again
#   Event Properties: the text from the message file and Windows' sentence without one, previous and next, the data
#   Filter, Find, saving as .evt, .txt and .csv, opening a saved log, a damaged file, the size of the log, clearing with saving first
#   a log of several thousand events
#   the same as a node of Computer Management, and eventvwr.exe
# Not covered: the Linux log with entries (needs session 0 and the journal bridge: test_sysrun_server.sh, s0_journal), the elevation
# offer, the pictures and the look (OUT has a picture of each step to look at).
# W: the Wine build under test. WINE_INCLUDE: Wine's include folder with wine/wex_eventlog.h (default: this checkout's wine/include).
# OUT, WINEPREFIX (made new, removed at the end). Last line: PASS or FAIL.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/evv-out}
export WINEPREFIX=${WINEPREFIX:-/root/evv-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)   # own_x11_dir starts this script again from there
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb import x86_64-w64-mingw32-gcc
WINE_INCLUDE=${WINE_INCLUDE:-$SELF_DIR/../wine/include}
[ -f "$WINE_INCLUDE/wine/wex_eventlog.h" ] || { echo "refusing to run: no wine/wex_eventlog.h in $WINE_INCLUDE (set WINE_INCLUDE)"; exit 2; }
TOOLS=$OUT/tools; mkdir -p "$TOOLS"; rm -f "$OUT/display" "$OUT"/*.png
CC=x86_64-w64-mingw32-gcc
$CC -municode -O2 -Wall -o "$TOOLS/drive.exe" "$SELF_DIR/eventvwr-drive.c" -luser32 >"$TOOLS/drive.log" 2>&1 ||
    tool_failed eventvwr-drive.exe "$TOOLS/drive.log"
$CC -O2 -idirafter "$WINE_INCLUDE" -o "$TOOLS/probe.exe" "$SELF_DIR/eventlog-probe.c" -ladvapi32 -lntdll >"$TOOLS/probe.log" 2>&1 ||
    tool_failed eventlog-probe.exe "$TOOLS/probe.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 &
XPID=$!
finish() { ./server/wineserver -k; kill $XPID 2>/dev/null; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")

FAIL=0
shot() { import -window root "$OUT/$1.png"; }
pass() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; shot "fail-$((++SHOT))"; }
quit() { bad "$*"; echo "FAIL eventvwr-check"; exit 1; }
drive() { ./wine "$TOOLS/drive.exe" "$@" 2>/dev/null | tr -d '\r'; return "${PIPESTATUS[0]}"; }
probe() { ./wine "$TOOLS/probe.exe" "$@" 2>/dev/null | tr -d '\r'; }
is() { [ "$2" = "$3" ] && pass "$1" || bad "$1: \"$2\", not \"$3\""; }
has() { case "$2" in *"$3"*) pass "$1" ;; *) bad "$1: \"$2\" has no \"$3\"" ;; esac; }
rows() { drive rows; }
wait_rows() { till 40 '[ "$(rows)" = '"$2"' ]' && pass "$1" || bad "$1: $(rows) rows, not $2"; }
dialog() { till 80 'drive dialog "'"$1"'"' || quit "no dialog \"$1\""; sleep 0.5; }
gone() { till 80 '! drive dialog "'"$1"'"' || quit "the dialog \"$1\" does not close"; }

# src/dlls/compmgmt/resource.h
OPEN=1050 SAVEAS=1051 NEWVIEW=1052 CLEAR=1053 DELETE=1054 ALL=1057 FILTER=1058 NEWEST=1059 OLDEST=1060 FIND=1061 EVENT=1062 LOG=1063 EXIT=1005
SOURCE=405 ID=407 DESCRIPTION=417 TYPE_NAME=422 PREVIOUS=423 NEXT=424 WORDS=427 DATA=428 MAXSIZE=436
OK=1 CANCEL=2 YES=6 NO=7

lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
# a log that only the system reads, and nobody here is it
EVK='HKLM\System\CurrentControlSet\Services\EventLog'
lab_step reg-log ./wine reg add "$EVK\\WexDenied" /v CustomSD /t REG_SZ /d 'O:SYG:SYD:(A;;0xf0007;;;SY)' /f
# the consoles are wine.inf's to install: a copy made here hid that eventvwr.msc was missing there (B405)
SYS="$WINEPREFIX/drive_c/windows/system32"
for f in eventvwr.msc compmgmt.msc services.msc lusrmgr.msc; do [ -f "$SYS/$f" ] || quit "wine.inf did not install $f"; done
C="$WINEPREFIX/drive_c"

till 80 'probe count Application | grep -q "count=0"' || quit "the EventLog service does not answer: $(probe count Application)"
probe clear Application >/dev/null
is "the first event" "$(probe report "Linux Kernel" 1 4 prog.exe 11)" "report=0"
probe report WexCheck 2 4711 one two >/dev/null
probe report WexCheck 4 100 "a needle in the haystack" >/dev/null

(timeout 1800 ./wine eventvwr.exe >"$OUT/eventvwr.log" 2>&1 &)
till 240 'drive window "Event Viewer"' || quit "eventvwr.exe opens no console"
till 40 '[ "$(rows)" -ge 4 ]' ; sleep 1; shot logs
is "the first three logs are Windows'" "$(drive names | head -3 | tr '\n' ' ')" "Application Security System "
drive names | grep -qx Linux && pass "the Linux log is in the tree" || bad "no Linux log: $(drive names | tr '\n' ' ')"
has "the list of the logs" "$(drive row 0)" "Application|Log|"
drive names | grep -qx Parameters && bad "the service's own key is shown as a log" || pass "the service's own key is no log"

drive tree 0; wait_rows "Application" 3; sleep 0.5; shot application
has "the line above the list" "$(drive header)" "3 event(s)"
has "the newest first" "$(drive row 0)" "|WexCheck|None|100|N/A|"
has "its type" "$(drive row 0)" "Information|"
drive command $OLDEST; sleep 0.5; has "the oldest first" "$(drive row 0)" "|Linux Kernel|None|4|"
has "an error" "$(drive row 0)" "Error|"
probe report WexCheck 1 7 later >/dev/null
wait_rows "an event that is written while the log is shown appears by itself" 4

drive select 0; drive command $EVENT; dialog "Event Properties"; shot event
has "the text of the message file" "$(drive text "Event Properties" $DESCRIPTION)" "The program prog.exe ended with a core dump (signal 11)."
is "the type" "$(drive text "Event Properties" $TYPE_NAME)" "Error"
drive enabled "Event Properties" $PREVIOUS && bad "previous is on at the first event" || pass "previous is gray at the first event"
drive click "Event Properties" $NEXT; sleep 0.8; TEXT=$(drive text "Event Properties" $DESCRIPTION); shot event-next
has "next, without a message file: Windows' sentence" "$TEXT" "The description for Event ID ( 4711 ) in Source ( WexCheck ) cannot be found."
has "with the event's strings" "$TEXT" "one, two"
drive enabled "Event Properties" $WORDS && bad "Words is on without data" || pass "Bytes and Words are gray without data"
drive click "Event Properties" $PREVIOUS; sleep 0.8
has "previous" "$(drive text "Event Properties" $DESCRIPTION)" "core dump"
drive answer "Event Properties" $CANCEL; gone "Event Properties"

drive command $FILTER; dialog "Application Properties"; shot filter
drive choose "Application Properties" $SOURCE WexCheck && pass "the source is offered" || bad "no source WexCheck in the filter"
drive click "Application Properties" $OK; gone "Application Properties"
wait_rows "the filter" 3; has "the line says so" "$(drive header)" "3 of 4 event(s)"
drive command $FILTER; dialog "Application Properties"; drive set "Application Properties" $ID 100
drive click "Application Properties" $OK; gone "Application Properties"; wait_rows "source and event ID" 1
drive command $ALL; wait_rows "All Records" 4

drive select 0; drive command $FIND; dialog "Find in Application"; shot find
drive set "Find in Application" $DESCRIPTION NEEDLE; drive click "Find in Application" $OK; sleep 1
drive command $EVENT; dialog "Event Properties"
has "Find goes to the event" "$(drive text "Event Properties" $DESCRIPTION)" "a needle in the haystack"
drive answer "Event Properties" $CANCEL; gone "Event Properties"; drive answer "Find in Application" $CANCEL; gone "Find in Application"

save() { drive command $SAVEAS; dialog "Save As"; drive file "Save As" "C:\\$1"; gone "Save As"; till 20 '[ -s "$C/'"$1"'" ]' || bad "$1 is not there"; sleep 0.5; }
save list.csv; is "the .csv has a line for each event" "$(grep -c . "$C/list.csv")" 4
grep -q ',Linux Kernel,Error,None,4,N/A,.*,The program prog.exe' "$C/list.csv" && pass "its columns" || bad "the columns of the .csv: $(head -1 "$C/list.csv")"
grep -q '"The description for Event ID .*one, two\."' "$C/list.csv" && pass "a text with commas is quoted" || bad "no quotation marks in the .csv"
save list.txt; is "the .txt has a line for each event" "$(grep -c . "$C/list.txt")" 4
save saved.evt; is "the .evt has the records" "$(probe openbackup 'C:\saved.evt')" "openbackup=0 records=4"

COUNT=$(drive names | wc -l)
drive command $OPEN; dialog Open; drive file Open 'C:\saved.evt'; gone Open
till 20 '[ "$(drive names | wc -l)" = '$((COUNT + 1))' ]' && pass "a saved log gets an entry" || bad "no entry for the saved log"
wait_rows "with its events" 4; has "under the name of the file" "$(drive header)" "saved.evt"
drive select 3; drive command $EVENT; dialog "Event Properties"
has "their text" "$(drive text "Event Properties" $DESCRIPTION)" "core dump"
drive answer "Event Properties" $CANCEL; gone "Event Properties"
drive command $DELETE; till 20 '[ "$(drive names | wc -l)" = '$COUNT' ]' && pass "Delete takes the entry away" || bad "the entry stays"
[ -f "$C/saved.evt" ] && pass "and keeps the file" || bad "the file is gone"
head -c 300 /dev/urandom > "$C/broken.evt"
drive command $OPEN; dialog Open; drive file Open 'C:\broken.evt'; gone Open; sleep 1
has "a file that is no log says so" "$(drive reason)" "is not an event log"
drive command $DELETE; sleep 0.5
cp "$C/saved.evt" "$C/damaged.evt"
printf '\0\0\0\0\0\0\0\0\0\0' >> "$C/damaged.evt"
drive command $OPEN; dialog Open; drive file Open 'C:\damaged.evt'; gone Open
dialog "Event Viewer"
has "a damaged file warns how many events could be read" "$(drive text "Event Viewer" 65535)" "4 event(s)"
drive answer "Event Viewer" $OK; gone "Event Viewer"
wait_rows "and shows its good beginning" 4
drive command $DELETE; sleep 0.5

N=$(drive names | grep -nx WexDenied | cut -d: -f1); drive tree $((N - 1)); sleep 1.5; shot denied
has "a log that may not be read says why" "$(drive reason)" "You do not have permission to read the log WexDenied."

drive tree 0; wait_rows "back to Application" 4; drive command $LOG; dialog "Application Properties"; shot general
drive set "Application Properties" $MAXSIZE 8001; drive click "Application Properties" $OK; gone "Application Properties"
till 20 'probe info Application | grep -q "maxsize=8257536 "' && pass "the maximum size reaches the service, in steps of 64 KB" || bad "the service has $(probe info Application)"

probe fill WexCheck 5000 20 | grep -q 'fill=0 n=5000' || bad "filling the log"
till 160 '[ "$(rows)" = 5004 ]'   # they come in as the service tells them: 16 to 24 s on a busy machine
wait_rows "a log of 5004 events" 5004; drive command $NEWEST; sleep 0.5; has "its newest" "$(drive row 0)" "|2000|"
has "its oldest" "$(drive row 5003)" "|Linux Kernel|"; shot large

drive command $CLEAR; dialog "Event Viewer"; shot clear; drive answer "Event Viewer" $CANCEL; gone "Event Viewer"
is "Cancel clears nothing" "$(rows)" 5004
drive command $CLEAR; dialog "Event Viewer"; drive answer "Event Viewer" $YES; dialog "Save As"
drive file "Save As" 'C:\before.evt'; gone "Save As"; wait_rows "cleared after saving" 0
is "every event is in the file" "$(probe openbackup 'C:\before.evt')" "openbackup=0 records=5004"
probe report WexCheck 4 1 after >/dev/null; wait_rows "the next event after the clear" 1

./wine sc stop EventLog >/dev/null 2>&1
till 40 'drive reason | grep -q "service is not running"' && pass "the service stops: the window says so" || bad "the service is stopped: $(drive reason)"
./wine sc start EventLog >/dev/null 2>&1
till 80 '[ "$(rows)" = 1 ] && ! drive reason >/dev/null' && pass "it starts again: the events are back" || bad "the service runs again: $(drive reason) $(rows) rows"
BIDI_RLO=$(printf '\xe2\x80\xae')
ESC=$(printf '\033')
probe report WexCheck 4 201 "${ESC}[31mred\u202Eclean ${ESC}[1234567890123456789012345678901mkeep" >/dev/null
wait_rows "an event with escape and bidi characters" 2
drive command $NEWEST; sleep 0.5
drive select 0; drive command $EVENT; dialog "Event Properties"
TEXT=$(drive text "Event Properties" $DESCRIPTION)
has "valid CSI is stripped" "$TEXT" "  redclean"
case "$TEXT" in *"$BIDI_RLO"*) bad "bidi mark stayed: $TEXT" ;; *) pass "bidi mark is dropped" ;; esac
has "malformed CSI drops only ESC" "$TEXT" " [1234567890123456789012345678901mkeep"
drive answer "Event Properties" $CANCEL; gone "Event Properties"
./wine taskkill /f /im mmc.exe >/dev/null 2>&1; till 40 '! drive window "Event Viewer"'

(timeout 600 ./wine mmc.exe 'C:\windows\system32\compmgmt.msc' >"$OUT/compmgmt.log" 2>&1 &)
till 240 'drive window "Computer Management"' || quit "no Computer Management"
sleep 2; has "Event Viewer is a node of Computer Management" "$(drive names 0 | head -1)" "Event Viewer"
drive tree 0 0 0; wait_rows "its Application log" 2; shot compmgmt
./wine taskkill /f /im mmc.exe >/dev/null 2>&1; till 40 '! drive window "Computer Management"'

# the other consoles with a single snap-in, by the names that people type
(timeout 600 ./wine start services.msc >"$OUT/services.log" 2>&1 &)
till 240 'drive window "Services"' && pass "services.msc opens its own console" || bad "no console for services.msc"
sleep 1; is "with nothing below its root" "$(drive names)" ""; shot services
# closed as a person does it: the window goes, and the program with it
drive command $EXIT; till 40 '! drive window "Services"' && pass "Exit closes the console" || bad "Exit does not close the console"
till 40 '! ./wine tasklist 2>/dev/null | grep -qi "^mmc.exe"' && pass "and no process stays behind" || bad "mmc.exe stays behind without a window"
./wine taskkill /f /im mmc.exe >/dev/null 2>&1
(timeout 600 ./wine start lusrmgr.msc >"$OUT/lusrmgr.log" 2>&1 &)
till 240 'drive window "Local Users and Groups"' && pass "lusrmgr.msc opens its own console" || bad "no console for lusrmgr.msc"
sleep 1; is "with Users and Groups below the root" "$(drive names | head -2 | tr '\n' ' ')" "Users Groups "; shot lusrmgr

[ "$FAIL" = 0 ] && { echo "PASS eventvwr-check"; exit 0; }
echo "FAIL eventvwr-check"; exit 1
