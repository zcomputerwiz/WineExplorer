#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# x11-control-categories.sh: the Control Panel by category (docs/CONTROL_PANEL.md, "Category View"), without a VM: the home page,
# every category's links and left pane, the window and tab that each link opens (and that it opens once), Back, Forward, Up,
# keyboard and mouse, the switch to the classic view and back, the policy, Folder Options, an applet that no category knows, a narrow window,
# the left pane in high contrast, 144 DPI. scripts/control-categories-probe.c works the window from outside.
# The names of the windows are those of the applets, which for some are still Wine's or ReactOS' and not XP's (OPEN_STEPS.md, OS-24).
# W: the Wine build under test. BITS=32: the 32-bit Explorer. OUT, WINEPREFIX (made new, removed at the end).
# The last line is PASS or FAIL. About four and a half minutes.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/x11controlcategories-out} BITS=${BITS:-64}
export WINEPREFIX=${WINEPREFIX:-/root/x11controlcategories-pfx}
SELF_DIR=$(cd "$(dirname "$0")" && pwd)
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
. "$SELF_DIR/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools Xvfb xwininfo import convert x86_64-w64-mingw32-gcc i686-w64-mingw32-gcc x86_64-w64-mingw32-windres i686-w64-mingw32-windres
CC=x86_64-w64-mingw32-gcc RC_TOOL=x86_64-w64-mingw32-windres EXPLORER='C:\windows\explorer.exe'
[ "$BITS" = 64 ] || { CC=i686-w64-mingw32-gcc RC_TOOL=i686-w64-mingw32-windres EXPLORER='C:\windows\syswow64\explorer.exe'; }
mkdir -p "$OUT"; rm -f "${OUT:?}"/*.png "${OUT:?}/display" "${OUT:?}/shell.log" "${OUT:?}/steps.log"
$CC -O2 -Wall -o "$OUT/probe.exe" "$SELF_DIR/../control-categories-probe.c" -lgdi32 -lcomctl32 >"$OUT/build.log" 2>&1 || tool_failed probe "$OUT/build.log"
# an applet as a program would install it, with a name that Windows' own has. It asks when it is loaded, as long as there is $OUT/ask
mkdir -p "$OUT/program"; rm -f "${OUT:?}/ask" "${OUT:?}/exit"
cat >"$OUT/unknown.c" <<'CEOF'
#include <windows.h>
#include <cpl.h>
__declspec(dllexport) LONG CALLBACK CPlApplet(HWND parent, UINT msg, LPARAM a, LPARAM b)
{
    CPLINFO *info = (CPLINFO *)b;
    if (msg == CPL_INIT && GetFileAttributesW(L"Z:" ASK) != INVALID_FILE_ATTRIBUTES) MessageBoxW(NULL, L"x", L"An applet asks", MB_OK);
    if (msg == CPL_INIT || msg == CPL_GETCOUNT) return 1;
    if (msg == CPL_INQUIRE) { info->idIcon = 1; info->idName = 1; info->idInfo = 2; info->lData = 0; }
    if (msg == CPL_DBLCLK) MessageBoxW(parent, L"x", L"The unknown applet", MB_OK);
    return 0;
}
CEOF
printf '%s\n' 'STRINGTABLE { 1 "Unknown Applet" 2 "No category names it" }' >"$OUT/unknown.rc"
{ $RC_TOOL "$OUT/unknown.rc" "$OUT/unknown.o" && $CC -shared -Wl,--kill-at -DASK="L\"$OUT/ask\"" -o "$OUT/program/desk.cpl" "$OUT/unknown.c" "$OUT/unknown.o" -luser32; } >"$OUT/build.log" 2>&1 ||
    tool_failed "the applet" "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="winedbg.exe=d;mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
unset WAYLAND_DISPLAY DISPLAY
cd "$W" || exit 2
Xvfb -displayfd 3 -screen 0 1280x800x24 3>"$OUT/display" >"$OUT/xvfb.log" 2>&1 & XPID=$!
finish() { ./server/wineserver -k; kill $XPID; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.5; done; return 1; }
till 40 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
RC=0
ok() { echo "PASS $*"; }
bad() { RC=1; echo "FAIL $*"; }
PANEL='::{20D04FE0-3AEA-1069-A2D8-08002B30309D}\::{21EC2020-3AEA-1069-A2DD-08002B30309D}'
CHOICE='HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\ControlPanel'
POLICY='Software\Microsoft\Windows\CurrentVersion\Policies\Explorer'

start_shell() {
    (timeout 900 ./wine explorer.exe /desktop=Default,1280x800 /shell >>"$OUT/shell.log" 2>&1 &)
    till 120 'xwininfo -root -tree 2>/dev/null | grep -q "\"explorer.exe\".* 1280x[2-9][0-9]+"' || { echo "FAIL no taskbar"; exit 1; }
    sleep 2
}
stop_shell() { ./server/wineserver -k; timeout 30 ./server/wineserver -w; sleep 1; }
# with warn+heap, freed memory is filled: a program that still uses it does not get away with it
open_panel() { (WINEDEBUG=-all,warn+heap timeout 900 ./wine "$EXPLORER" "$PANEL" >"$OUT/panel.log" 2>&1; echo "exit: $?" >"$OUT/exit") & }
# steps STEP...: what the probe says, to LAST
steps() { LAST=$(timeout 150 ./wine "$OUT/probe.exe" "$@" 2>/dev/null | tr -d '\r'); printf '== %s\n%s\n' "$*" "$LAST" >>"$OUT/steps.log"; }
# expect NAME TEXT: LAST is TEXT
expect() {
    if [ "$LAST" = "$2" ]; then ok "$1"; return; fi
    bad "$1:"; diff <(echo "$2") <(echo "$LAST") | sed 's/^/     /'
}
have() { grep -qxF -- "$2" <<<"$LAST" && ok "$1" || bad "$1: no line \"$2\" ($OUT/steps.log)"; }
have_not() { grep -qxF -- "$2" <<<"$LAST" && bad "$1: \"$2\" ($OUT/steps.log)" || ok "$1"; }
page() { have "$1" "title: $2"; }
shot() { import -window root "$OUT/$1.png"; }
# shown TITLE PAGE-LINES PANE-LINES (separated by ;): the text of `show` for a page of the categories
shown() {
    printf 'title: %s\naddress: %s\nstatus: \nicons: hidden\n' "$1" "$1"
    tr ';' '\n' <<<"$2" | sed 's/^/page: /; s/ -$/ (not available)/'
    tr ';' '\n' <<<"$3" | sed 's/^/pane: /; s/ -$/ (not available)/'
}
opened() { printf 'opened: %s\n' "$@"; }

lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
timeout 30 ./server/wineserver -w
start_shell; open_panel

HOME_PAGE='Pick a category;Appearance and Themes;Network and Internet Connections;Add or Remove Programs;Sounds, Speech, and Audio Devices;Performance and Maintenance;Printers and Other Hardware;User Accounts;Date, Time, Language, and Regional Options;Accessibility Options'
steps size 900 640 show; shot home
expect "a new account sees the categories" "$(shown 'Control Panel' "$HOME_PAGE" 'Control Panel;Switch to Classic View;See Also;Windows Update;Help and Support -')"
grep -q '^page:' <<<"$LAST" || { echo "FAIL x11 control-categories ($BITS bit)"; exit 1; }

steps bits; have "the window belongs to a $BITS-bit Explorer" "bits: $BITS"
steps type show; have "the keyboard goes to the page at once" "typed: Appearance and Themes"; page "and Backspace is Back" "Control Panel"

T='Pick a task...' I='or pick a Control Panel icon'
C='Appearance and Themes'
steps open "$C" show; shot category
expect "$C" "$(shown "$C" "$C;$T;Change the computer's theme;Change the desktop background;Choose a screen saver -;Change the screen resolution;$I;Display;Folder Options;Taskbar and Start Menu" 'See Also;Fonts;Mouse Pointers;High Contrast;User Account Picture')"
steps open "Change the computer's theme" opened open 'Change the desktop background' opened open 'Change the screen resolution' opened \
    open Display opened open 'Folder Options' opened open 'Taskbar and Start Menu' opened pane 'Mouse Pointers' opened pane 'High Contrast' opened \
    pane 'User Account Picture' opened
expect "$C: what opens" "$(opened 'Display Properties > Themes' 'Display Properties > Desktop' 'Display Properties > Settings' \
    'Display Properties > Themes' 'Folder Options > General' 'Taskbar and Start Menu Properties > Taskbar' 'Mouse Properties > Pointers' \
    'Accessibility Options > Display' 'User Accounts')"
steps pane Fonts show; page "Fonts is a folder" Fonts; have "with its icons" "icons: shown"
steps back show; page "Back shows the category again" "$C"
steps back show; page "Back once more: the home page" "Control Panel"
steps forward show; page "Forward: the category" "$C"
steps up show; page "Up: the home page" "Control Panel"
steps backspace show; page "Backspace: the category" "$C"
steps appback show; page "the mouse's Back button: the home page" "Control Panel"

go=(); for i in $(seq 18); do go+=(open "$C" up); done
steps "${go[@]}" open "$C" back show; page "Back after more pages than are remembered" "Control Panel"
steps open "$C" up back show; page "and one page later" "$C"; steps up

C='Network and Internet Connections'
steps open "$C" show
expect "$C" "$(shown "$C" "$C;$T;Set up or change your Internet connection -;Create a connection to the network at your workplace -;Set up or change your home or small office network -;Set up a wireless network for a home or small office -;Change Windows Firewall settings -;$I;Internet Options;Network Connections" 'See Also;My Network Places;Printers and Other Hardware;Remote Desktop -;Phone and Modem Options -')"
steps open 'Internet Options' opened; expect "$C: what opens" "$(opened 'Internet Settings > General')"
steps open 'Network Connections' show; page "Network Connections is a folder" "Network Connections"
steps back show; page "and back" "$C"
steps pane 'Printers and Other Hardware' show; page "from category to category" "Printers and Other Hardware"

C='Printers and Other Hardware'
expect "$C" "$(shown "$C" "$C;$T;View installed printers or fax printers;Add a printer;$I;Game Controllers;Keyboard;Mouse;Printers and Faxes" 'See Also;Add Hardware -;Display;Sounds, Speech, and Audio Devices;Power Options;System')"
steps open 'Add a printer' opened
case $LAST in 'opened: nothing') bad "$C: Add a printer opens nothing";; opened:*) ok "$C: Add a printer opens the wizard";; *) bad "$C: Add a printer: $LAST";; esac
steps open 'Game Controllers' opened open Keyboard opened open Mouse opened pane Display opened pane 'Power Options' opened \
    pane System opened
expect "$C: what opens" "$(opened 'Game Controllers > Joysticks' 'Keyboard Properties > Speed' 'Mouse Properties > Buttons' \
    'Display Properties > Themes' 'Power Options Properties > Power Schemes' 'System Properties > General')"
steps open 'Printers and Faxes' show; page "Printers and Faxes is a folder" "Printers and Faxes"
steps back open 'View installed printers or fax printers' show; page "and its task" "Printers and Faxes"
steps back pane 'Sounds, Speech, and Audio Devices' show

C='Sounds, Speech, and Audio Devices'
expect "$C" "$(shown "$C" "$C;$T;Adjust the system volume;Change the sound scheme;Change the speaker settings;$I;Sounds and Audio Devices" 'See Also;Accessibility Sound Options;Advanced Volume Controls')"
steps open 'Adjust the system volume' opened open 'Change the sound scheme' opened open 'Change the speaker settings' opened \
    open 'Sounds and Audio Devices' opened pane 'Accessibility Sound Options' opened pane 'Advanced Volume Controls' opened
expect "$C: what opens" "$(opened 'Sounds and Audio Devices Properties > Volume' 'Sounds and Audio Devices Properties > Sounds' \
    'Sounds and Audio Devices Properties > Volume' 'Sounds and Audio Devices Properties > Volume' 'Accessibility Options > Sound' 'Volume Control')"

C='Performance and Maintenance'
steps up open "$C" show
expect "$C" "$(shown "$C" "$C;$T;See basic information about your computer;Adjust visual effects;Free up space on your hard disk -;Back up your data -;Rearrange items on your hard disk to make programs run faster -;$I;Administrative Tools;Automatic Updates;Power Options;System" 'See Also;File Types;System Restore -')"
steps open 'See basic information about your computer' opened open 'Adjust visual effects' opened open 'Automatic Updates' opened \
    open 'Power Options' opened open System opened pane 'File Types' opened
expect "$C: what opens" "$(opened 'System Properties > General' 'System Properties > Advanced' 'Automatic Updates > Automatic Updates' \
    'Power Options Properties > Power Schemes' 'System Properties > General' 'Folder Options > File Types')"
steps open 'Administrative Tools' show; page "Administrative Tools is a folder" "Administrative Tools"

C='Date, Time, Language, and Regional Options'
steps back up open "$C" show
expect "$C" "$(shown "$C" "$C;$T;Change the date and time;Change the format of numbers, dates, and times;Add other languages;$I;Date and Time;Regional and Language Options" 'See Also;Scheduled Tasks -')"
steps open 'Change the date and time' opened open 'Change the format of numbers, dates, and times' opened open 'Add other languages' opened \
    open 'Date and Time' opened open 'Regional and Language Options' opened
expect "$C: what opens" "$(opened 'Date and Time > Date && Time' 'Regional Options > Regional Options' \
    'Regional Options > Languages' 'Date and Time > Date && Time' 'Regional Options > Regional Options')"

C='Accessibility Options'
steps up up-key show
expect "$C, by the arrow up" "$(shown "$C" "$C;$T;Adjust the contrast for text and colors on your screen;Configure Windows to work for your vision, hearing, and mobility needs;$I;Accessibility Options" 'See Also;Magnifier -;On-Screen Keyboard -')"
steps open 'Adjust the contrast for text and colors on your screen' opened open 'Configure Windows to work for your vision, hearing, and mobility needs' opened \
    open "$C" opened up open 'Add or Remove Programs' opened open 'User Accounts' opened pane 'Windows Update' opened
expect "$C, and the two categories without a page: what opens" "$(opened 'Accessibility Options > Display' 'Accessibility Options > Keyboard' \
    'Accessibility Options > Keyboard' 'Add/Remove Programs > Install/Uninstall' 'User Accounts' 'Windows Update')"
steps show; page "they leave the home page in the window" "Control Panel"

# narrow: one column, so the sixth category is below the fifth, and what does not fit scrolls
steps size 440 760 click 50 442 show; shot narrow; page "one column in a narrow window; the mouse opens, too" "Printers and Other Hardware"
steps up size 900 760 scrolls; have "a large window does not scroll" "scrolls: no"
steps size 440 400 scrolls; have "a small one does" "scrolls: yes"
steps size 900 640

# the classic view
steps pane 'Switch to Classic View' show focus; shot classic
have "Switch to Classic View: the icons have the keyboard" "focus: SysListView32"
have "Switch to Classic View: the icons" "icons: shown"; have "without a page" "no page"; have "and the way back" "pane: Switch to Category View"
./wine reg query "$CHOICE" /v StartupPage 2>/dev/null | grep -q 'StartupPage.*0x1' && ok "the choice is kept" || bad "the choice is not in the registry"
stop_shell; start_shell; open_panel
steps size 900 640 show; have "still the icons in a new session" "icons: shown"
steps pane 'Switch to Category View' show; have "and back to the categories" "page: Pick a category"

# the policy: 1 classic, 0 categories, the computer's before the user's; no link while it is there
policy() { ./wine reg add "$1\\$POLICY" /v ForceClassicControlPanel /t REG_DWORD /d "$2" /f >/dev/null 2>&1; }
policy HKCU 1; steps policy show; have "the policy: classic" "icons: shown"; have_not "without a link" "pane: Switch to Category View"
policy HKLM 0; steps policy show; have "the computer's policy goes first: categories" "page: Pick a category"; have_not "without a link" "pane: Switch to Classic View"
for r in HKCU HKLM; do ./wine reg delete "$r\\$POLICY" /v ForceClassicControlPanel /f >/dev/null 2>&1; done
steps policy show; have "no policy: the link is back" "pane: Switch to Classic View"

./wine reg add "HKCU\\$POLICY" /v NoFolderOptions /t REG_DWORD /d 1 /f >/dev/null 2>&1
steps refresh policy open 'Performance and Maintenance' show; have_not "NoFolderOptions: no File Types" "pane: File Types"
steps up open 'Appearance and Themes' show; have_not "and no Folder Options" "page: Folder Options"
./wine reg delete "HKCU\\$POLICY" /v NoFolderOptions /f >/dev/null 2>&1
steps refresh policy show; have "without it they are back" "page: Folder Options"; steps up

# Folder Options, "Use Windows classic folders" (14102) and "Show common tasks in folders" (14101): without a left pane, the icons
steps open 'Appearance and Themes' open 'Folder Options' choose 14102 show; have "classic folders: the icons" "icons: shown"; have "no page" "no page"
steps folderoptions choose 14101 up show; have "common tasks: the categories again" "icons: hidden"; have "with the link" "pane: Switch to Classic View"

# an applet of a program, and its folder with an icon of shell32.dll, as Folder Options has it (each Explorer has its registry)
FOLDER='{5C1A9D0E-7B42-4C6B-9B1E-2D6F0A3C8E11}'
./wine reg add "HKCR\\CLSID\\$FOLDER" /ve /d 'Unknown Folder' /f /reg:$BITS >/dev/null 2>&1
./wine reg add "HKCR\\CLSID\\$FOLDER\\DefaultIcon" /ve /d 'C:\windows\system32\shell32.dll,-210' /f /reg:$BITS >/dev/null 2>&1
./wine reg add "HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ControlPanel\\NameSpace\\$FOLDER" /f /reg:$BITS >/dev/null 2>&1
have_not "no other options" "pane: Other Control Panel Options"
./wine reg add 'HKCU\Software\Microsoft\Windows\CurrentVersion\Control Panel\Cpls' /v unknown /d "$(./wine winepath -w "$OUT/program/desk.cpl" 2>/dev/null | tr -d '\r')" /f >/dev/null 2>&1
steps refresh show; have "an unknown applet: Other Control Panel Options" "pane: Other Control Panel Options"
steps pane 'Other Control Panel Options' show
have "it is there, although its file is a desk.cpl" "page: Unknown Applet"; have "the folder, too" "page: Unknown Folder"
page "on a page of its own" "Other Control Panel Options"
steps open 'Unknown Applet' opened; expect "and opens" "$(opened 'The unknown applet')"
steps up open 'Appearance and Themes' show; have_not "not among Windows' own" "page: Unknown Applet"
[ "$(grep -c '^page: Folder Options$\|^page: Display$' <<<"$LAST")" = 2 ] && ok "which are there" || bad "Display and Folder Options are not there once each"

# it asks while the folder is read again: the window works on, and can go to another folder, and can be closed
box='An applet asks'
steps up; : >"$OUT/ask"
steps start-refresh wait "$box" open 'Appearance and Themes' show; page "an applet that asks: the window works on" "Appearance and Themes"; shot asks
steps up up show; page "and goes to another folder" "My Computer"
rm "$OUT/ask"; steps dismiss "$box" size 880 640 show; page "where it stays after the answer" "My Computer"; have "without a page" "no page"; have "with the icons" "icons: shown"
steps back show; page "and back" "Control Panel"; have "with the pages" "icons: hidden"
steps pane 'Other Control Panel Options' show; have "and the applet" "page: Unknown Applet"
: >"$OUT/ask"; steps up start-refresh wait "$box" close; have "closed while it asks" "closed: yes"
rm "$OUT/ask"; steps dismiss "$box"
till 30 '[ -s "$OUT/exit" ]'; [ "$(cat "$OUT/exit" 2>/dev/null)" = "exit: 0" ] && ok "Explorer ends in good order" || bad "Explorer: $(cat "$OUT/exit" 2>/dev/null) ($OUT/panel.log)"
rm -f "${OUT:?}/exit"; open_panel; steps size 900 640 show; page "and opens again" "Control Panel"

# high contrast: the left pane's links can be read. In the pane's part of the picture there are the theme's text colour and
# the two of a selection (the first heading), as on Windows XP, and not the blue for light windows (RGB 33, 93, 198); here, and in My Computer, which has a group of each kind and plain text
colors() { import -window root -crop 212x420+8+128 +repage "$OUT/$1.png"; convert "$OUT/$1.png" -depth 8 txt:- | grep -oiE '#[0-9a-f]{6}' | sort | uniq -c >"$OUT/$1.txt"; }
readable() {
    colors "$2"
    grep -qi '#FFFFFF' "$OUT/$2.txt" && grep -qi '#8EE3F0' "$OUT/$2.txt" && grep -qi '#263B50' "$OUT/$2.txt" && ! grep -qi '#215DC6' "$OUT/$2.txt" && ok "$1" || bad "$1 ($OUT/$2.png)"
}
dir=$WINEPREFIX/drive_c/windows/Resources/Themes; [ -d "$dir" ] || dir=$WINEPREFIX/drive_c/windows/resources/themes; mkdir -p "$dir"
cp "$SELF_DIR/../../src/resources/themes/HighContrastBlack.theme" "$SELF_DIR/../../src/resources/themes/Classic.theme" "$dir/"
theme() { (timeout 60 ./wine explorer.exe "/theme:C:\\windows\\Resources\\Themes\\$1.theme" >/dev/null 2>&1 &); sleep 8; }
theme HighContrastBlack
steps size 900 640 show; readable "high contrast: the left pane of the Control Panel" contrast
steps up show; page "Up from the Control Panel" "My Computer"; readable "high contrast: the left pane of My Computer" contrast-computer
theme Classic

# 144 DPI: at the height where 96 DPI has the third category stands the second
./wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d 144 /f >/dev/null 2>&1
stop_shell; start_shell; open_panel
steps size 1200 740 click 60 235 show; shot dpi144; page "144 DPI: everything is larger" "Network and Internet Connections"

[ $RC = 0 ] && echo "PASS x11 control-categories ($BITS bit)" || echo "FAIL x11 control-categories ($BITS bit)"
exit $RC
