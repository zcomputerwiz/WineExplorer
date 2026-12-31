#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# audio-power-check.sh: Volume Control and Power Options through their dialogs, without a VM.
#   Sound: a real PulseAudio of the test's own with two playback and two recording devices that lead nowhere (PipeWire answers
#   the same protocol). The sliders and boxes of sndvol32 are moved, pactl says what the server has; then pactl changes
#   something and the window has to follow. The devices, Wave with two programs, Recording with Select, Properties, /r, gray menu items.
#   Devices: Sounds and Audio Devices chooses the default ones, 64- and 32-bit; devices come and go while it is open; none.
#   Keys: the keyboard's volume keys, with a Windows program and with a Linux program in front.
#   Card: a card with speakers, headphones, HDMI, microphone and line input (fake-sound-card.c), of which one output and one input are in use.
#   Power: the shell runs on Xorg with the dummy driver (it has DPMS, Xvfb does not) and a system bus of the test's own with
#   power-fake-bus.py. The schemes of powercfg.cpl are changed, saved under a new name and deleted; xset says what the X
#   server does; a standby after a minute without input, with the lock before it.
# Debian 13's dummy driver (0.4.0) has no DPMS any more: there the parts power and sleep need the real display of a VM.
# Not covered: a real sleep, the greeter, PipeWire itself, Wayland (the settings are gray there).
# W: the Wine build under test. OUT, WINEPREFIX (made new, removed at the end). PARTS: default "devices card sound keys power sleep" (sleep takes
# four minutes). SOUND_SERVER=pipewire: PipeWire with WirePlumber instead of PulseAudio, for the parts devices, card and sound. Needs libpulse-dev and gcc, pulseaudio, pulseaudio-utils, dbus, python3-dbus, python3-gi, xserver-xorg-core,
# xserver-xorg-video-dummy, x11-xserver-utils, xdotool. Last line: PASS or FAIL audio-power-check.
[ -n "$W" ] || { echo "refusing to run: W is not set (the build under test)"; exit 2; }
OUT=${OUT:-/root/audiopower-out}
export WINEPREFIX=${WINEPREFIX:-/root/audiopower-pfx}
[ ! -e "$WINEPREFIX" ] || { echo "refusing to run: $WINEPREFIX exists (it is made new and removed)"; exit 2; }
SELF_DIR=$(cd "$(dirname "$0")" && pwd)   # own_x11_dir starts this script again from there
. "$SELF_DIR/wexbuild-root/lib-lab-tools.sh"
own_x11_dir "$@"
need_tools x86_64-w64-mingw32-gcc Xorg xset xdotool import pulseaudio pactl pacat dbus-daemon dbus-send python3
python3 -c 'import dbus; from gi.repository import GLib' 2>/dev/null || { echo "refusing to run: python3-dbus or python3-gi is missing"; exit 2; }
PARTS=${PARTS:-devices card sound keys power sleep}
mkdir -p "$OUT"; rm -rf "$OUT/display" "$OUT/run" "$OUT/config" "$OUT/state" "$OUT"/*.log "$OUT"/*.png; mkdir -m 700 "$OUT/run"
x86_64-w64-mingw32-gcc -municode -o "$OUT/audio-power-check.exe" "$SELF_DIR/audio-power-check.c" -luser32 -lwinmm >"$OUT/build.log" 2>&1 ||
    tool_failed audio-power-check "$OUT/build.log"
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d" WINE_X11_RETAIN_DESKTOP=1
export XDG_RUNTIME_DIR=$OUT/run XDG_CONFIG_HOME=$OUT/config XDG_STATE_HOME=$OUT/state PULSE_SERVER=unix:$OUT/run/pulse.sock
export XDG_SEAT_PATH=/org/freedesktop/DisplayManager/Seat0 XDG_SESSION_ID=test
unset WAYLAND_DISPLAY DISPLAY DBUS_SESSION_BUS_ADDRESS
PIDS=
finish() { (cd "$W" && ./server/wineserver -k); kill $PIDS 2>/dev/null; rm -rf "${WINEPREFIX:?}"; }
trap finish EXIT
till() { local i; for i in $(seq "$1"); do eval "$2" && return 0; sleep 0.25; done; return 1; }
FAIL=0
pass() { echo "PASS $*"; }
bad() { echo "FAIL $*"; FAIL=1; import -window root "$OUT/fail-$((++SHOT)).png" 2>/dev/null; }
quit() { bad "$*"; echo "FAIL audio-power-check"; exit 1; }
same() { [ "$2" = "$3" ] && pass "$1 ($2)" || bad "$1: ${2:-nothing}, expected $3"; }

# ---- the servers: X with DPMS, sound, system bus
# Debian's PulseAudio and PipeWire keep a program's volume apart from the device's
mkdir -p "$OUT/config/pulse"; echo "flat-volumes = no" >"$OUT/config/pulse/daemon.conf"
pactl() { LC_ALL=C command pactl "$@"; }
cat >"$OUT/xorg.conf" <<'EOC'
Section "ServerFlags"
  Option "AutoAddDevices" "false"
  Option "AutoAddGPU" "false"
  Option "DontVTSwitch" "true"
EndSection
Section "Device"
  Identifier "D"
  Driver "dummy"
  VideoRam 64000
EndSection
Section "Monitor"
  Identifier "M"
  HorizSync 5.0-1000.0
  VertRefresh 5.0-200.0
  Option "DPMS" "true"
  Modeline "1280x800" 83.50 1280 1352 1480 1680 800 803 809 831
EndSection
Section "Screen"
  Identifier "S"
  Device "D"
  Monitor "M"
  DefaultDepth 24
  SubSection "Display"
    Depth 24
    Modes "1280x800"
  EndSubSection
EndSection
EOC
Xorg -noreset -config "$OUT/xorg.conf" -logfile "$OUT/xorg.log" -novtswitch -sharevts -keeptty -displayfd 3 3>"$OUT/display" >"$OUT/xorg.out" 2>&1 &
PIDS="$PIDS $!"
till 80 '[ -s "$OUT/display" ]' || { echo "FAIL no X server"; exit 1; }
export DISPLAY=:$(cat "$OUT/display")
case " $PARTS " in *" power "*|*" sleep "*)
    xset q | grep -q 'DPMS is' || { echo "refusing to run: this X server has no DPMS (xorg.log); PARTS=sound works without"; exit 2; } ;;
esac
xset s off -dpms                                        # as wine-explorer-session.sh starts

if [ "$SOUND_SERVER" = pipewire ]; then
    need_tools pipewire wireplumber pipewire-pulse
    export PULSE_SERVER=unix:$OUT/run/pulse/native
    for i in pipewire wireplumber pipewire-pulse; do $i >"$OUT/$i.log" 2>&1 & PIDS="$PIDS $!"; sleep 1; done
    till 40 'pactl info >/dev/null 2>&1' || quit "no sound server (pipewire-pulse.log)"
    pactl load-module module-null-sink sink_name=speakers sink_properties=device.description=Speakers >/dev/null
    pactl load-module module-null-sink sink_name=headphones sink_properties=device.description=Headphones >/dev/null
    pactl load-module module-remap-source source_name=deskmic master=headphones.monitor source_properties="'device.description=DeskMicrophone device.form_factor=microphone'" >/dev/null
    pactl load-module module-remap-source source_name=tape master=headphones.monitor source_properties=device.description=TapeRecorder >/dev/null
    # a null sink that has never played has no volume to set
    for i in speakers headphones; do timeout 2 pacat --playback --device=$i /dev/zero >/dev/null 2>&1; done
    for i in deskmic tape; do timeout 2 pacat --record --device=$i >/dev/null 2>&1; done
else
pulseaudio -n --daemonize=no --use-pid-file=no --exit-idle-time=-1 --log-target=stderr \
    -L "module-native-protocol-unix socket=$OUT/run/pulse.sock auth-anonymous=1" \
    -L "module-null-sink sink_name=speakers sink_properties=device.description=Speakers" \
    -L "module-null-sink sink_name=headphones sink_properties=device.description=Headphones" \
    -L "module-remap-source source_name=deskmic master=headphones.monitor source_properties='device.description=DeskMicrophone device.form_factor=microphone'" \
    -L "module-remap-source source_name=tape master=headphones.monitor source_properties=device.description=TapeRecorder" \
    >"$OUT/pulse.log" 2>&1 &
PIDS="$PIDS $!"
fi
till 40 'pactl info >/dev/null 2>&1' || quit "no sound server (pulse.log)"
till 40 'pactl list short sources | grep -q tape' || quit "the sound server has not all devices (pulse.log)"
pactl set-default-sink speakers; pactl set-default-source tape
pactl set-sink-volume speakers 50%; pactl set-sink-volume headphones 30%

dbus-daemon --session --nofork --address="unix:path=$OUT/run/system-bus" >"$OUT/bus.log" 2>&1 &
PIDS="$PIDS $!"
till 40 '[ -S "$OUT/run/system-bus" ]' || quit "no system bus"
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=$OUT/run/system-bus
: >"$OUT/calls.log"
python3 "$SELF_DIR/power-fake-bus.py" "$DBUS_SYSTEM_BUS_ADDRESS" "$OUT/calls.log" >"$OUT/fake.log" 2>&1 &
PIDS="$PIDS $!"
till 40 'grep -q READY "$OUT/fake.log"' || quit "the stand-in services do not start (fake.log)"
fake() { dbus-send --bus="$DBUS_SYSTEM_BUS_ADDRESS" --print-reply --dest=org.wineexplorer.Test1 /test "org.wineexplorer.Test1.$@" >/dev/null; }

cd "$W" || exit 2
lab_step boot ./wine wineboot -i; timeout 60 ./server/wineserver -w
lab_step reg-x11 ./wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f
lab_step reg-desktop ./wine reg add 'HKCU\Software\Wine\Explorer\Desktops\Default' /v EnableShell /t REG_DWORD /d 1 /f
cp "$OUT/audio-power-check.exe" "$WINEPREFIX/drive_c/"
timeout 30 ./server/wineserver -w
(timeout 1500 ./wine explorer.exe /desktop=Default,1280x800 /shell >"$OUT/shell.log" 2>&1 &)
hand() { timeout 60 ./wine 'C:\audio-power-check.exe' "$@" 2>/dev/null | tr -d '\r' | iconv -f latin1 -t utf-8; }
till 60 '[ "$(hand window class:Shell_TrayWnd)" = 1 ]' || quit "no taskbar"
sleep 3

# ---- sound
sink() { pactl get-sink-volume "$1" | grep -o '[0-9]*%' | tr -d '%' | head -2 | paste -sd ' '; }       # left right
sink_mute() { pactl get-sink-mute "$1" | sed 's/Mute: //'; }
stream_volumes() { pactl list sink-inputs | sed -n 's/^\tVolume:.* \([0-9]*\)% .*/\1/p' | paste -sd ' '; }
strip() { hand strips | sed -n "$1p"; }
strip_is() { WANT=$2; till 24 '[ "$(strip '"$1"')" = "$WANT" ]'; same "$3" "$(strip "$1")" "$2"; }
ALL="1 1 1 1 1"
if [[ " $PARTS " = *" devices "* || " $PARTS " = *" card "* ]]; then
    # Sounds and Audio Devices: 1201 and 1203 are the lists, 1202 and 1204 their Volume buttons, 1001 to 1007 the Volume page
    S="Sounds and Audio Devices Properties"
    chosen() { hand get "$S" $1 | sed 's/.* text //'; }
    chosen_is() { WANT=$2; till 24 '[ "$(chosen '$1')" = "$WANT" ]'; same "$3" "$(chosen $1)" "$2"; }
    grays() { local i; for i in "$@"; do hand get "$S" $i | cut -d' ' -f2; done | paste -sd ' '; }
    items() { hand items "$S" $1 | paste -sd '|'; }
    items_are() { WANT=$2; till 24 '[ "$(items '$1')" = "$WANT" ]'; same "$3" "$(items $1)" "$2"; }
    default_is() { WANT=$2; till 24 '[ "$(pactl get-default-'$1')" = "$WANT" ]'; same "$3" "$(pactl get-default-$1)" "$2"; }
    python3 -c 'import sys, wave; w = wave.open(sys.argv[1], "w"); w.setparams((1, 2, 44100, 0, "NONE", "")); w.writeframes(bytes(88200))' "$OUT/tone.wav"
    player_sink() { local i=$(pactl list short sink-inputs | awk '{ print $2; exit }'); pactl list short sinks | awk -v i="$i" '$1 == i { print $2 }'; }
fi
if [[ " $PARTS " = *" devices "* ]]; then
    for CPL_RUNDLL in ${RUNDLLS:-'C:\windows\system32\rundll32.exe' 'C:\windows\syswow64\rundll32.exe'}; do
        case $CPL_RUNDLL in *syswow64*) BITS=32 ;; *) BITS=64 ;; esac; echo "-- $BITS bit"
        pactl set-default-sink speakers; pactl set-default-source tape; pactl set-sink-volume speakers 50%; pactl set-sink-volume headphones 30%
        (./wine "$CPL_RUNDLL" shell32.dll,Control_RunDLL mmsys.cpl >/dev/null 2>&1 &)
        till 80 '[ "$(hand window "$S")" = 1 ]' || quit "Sounds and Audio Devices does not open"
        chosen_is 1001 Speakers "the Volume page names the default device"
        same "its volume" "$(hand pos "$S" 1002)" 50; same "its controls are there" "$(grays 1002 1003 1004 1006 1007)" "$ALL"
        import -window root "$OUT/sounds-volume-$BITS.png"
        hand page "$S" 2; till 40 '[ -n "$(items 1201)" ]'
        items_are 1201 "Speakers|Headphones" "the playback devices"; items_are 1203 "DeskMicrophone|TapeRecorder" "the recording devices"
        chosen_is 1201 Speakers "the default one is chosen"; chosen_is 1203 TapeRecorder "for recording too"
        same "lists and Volume buttons can be used" "$(grays 1201 1202 1203 1204)" "1 1 1 1"; same "Apply is gray" "$(grays 12321)" 0
        import -window root "$OUT/sounds-audio-$BITS.png"
        hand choose "$S" 1201 Headphones; same "a choice: Apply" "$(grays 12321)" 1; same "nothing is set before it" "$(pactl get-default-sink)" speakers
        # a device comes and one goes while the choice waits
        M=$(pactl load-module module-null-sink sink_name=tv sink_properties=device.description=Television)
        items_are 1201 "Speakers|Headphones|Television" "a new device comes into the list"; chosen_is 1201 Headphones "the choice stays"
        hand choose "$S" 1201 Television; pactl unload-module "$M"
        items_are 1201 "Speakers|Headphones" "it goes again"; chosen_is 1201 Speakers "the choice with it"; same "Apply is gray again" "$(grays 12321)" 0
        (timeout 120 ./wine 'C:\audio-power-check.exe' play "Z:$OUT/tone.wav" >/dev/null 2>&1 &)
        till 60 '[ "$(player_sink)" = speakers ]'; same "a Windows program plays on the default device" "$(player_sink)" speakers
        hand choose "$S" 1201 Headphones; hand choose "$S" 1203 DeskMicrophone; hand click "$S" 12321
        default_is sink headphones "Apply sets the playback device"; till 24 '[ "$(player_sink)" = headphones ]'; same "a Windows program that plays moves to it" "$(player_sink)" headphones; default_is source deskmic "and the recording device"
        ./wine taskkill /f /im audio-power-check.exe >/dev/null 2>&1
        chosen_is 1201 Headphones "the list shows it"; same "Apply is gray" "$(grays 12321)" 0
        hand page "$S" 0; chosen_is 1001 Headphones "the Volume page follows"; same "with the volume" "$(hand pos "$S" 1002)" 30
        hand track "$S" 1002 45; same "its slider" "$(sink headphones)" "45 45"; same "the other device is left alone" "$(sink speakers)" "50 50"
        hand click "$S" 1003; till 12 '[ "$(sink_mute headphones)" = yes ]'; same "Mute" "$(sink_mute headphones)" yes
        pactl set-sink-mute headphones 0; till 12 'hand get "$S" 1003 | grep -q "checked 0"' && pass "Mute follows another program" || bad "Mute does not follow"
        pactl set-sink-volume headphones 30%; till 12 '[ "$(hand pos "$S" 1002)" = 30 ]'; same "the slider too" "$(hand pos "$S" 1002)" 30
        hand page "$S" 2; pactl set-default-sink speakers; chosen_is 1201 Speakers "another program chooses the device"
        hand choose "$S" 1201 Headphones; hand click "$S" 2; till 24 '[ "$(hand window "$S")" = 0 ]'
        same "Cancel sets nothing" "$(pactl get-default-sink)" speakers
        (./wine "$CPL_RUNDLL" shell32.dll,Control_RunDLL mmsys.cpl >/dev/null 2>&1 &); till 80 '[ "$(hand window "$S")" = 1 ]'
        hand page "$S" 2; till 40 '[ -n "$(items 1203)" ]'; hand click "$S" 1204
        till 80 '[ "$(hand window "class:Volume Control")" = 1 ]'; till 24 'hand strips | grep -q TapeRecorder'
        same "Volume for recording opens the recording window" "$(hand strips | cut -d'|' -f1 | sort | paste -sd ' ')" "Microphone TapeRecorder"
        hand command 'class:Volume Control' 103
        # two of a kind, and a name with a letter that is not ASCII and an &
        M=$(pactl load-module module-null-sink sink_name=second sink_properties=device.description=Speakers)
        N=$(pactl load-module module-null-sink sink_name=dock "sink_properties='device.description=\"Küche & Bad\"'")
        items_are 1201 "Speakers|Headphones|2- Speakers|Küche & Bad" "two of a kind and other letters"
        hand choose "$S" 1201 "2- Speakers"; hand click "$S" 1; default_is sink second "the second one is the one that was chosen"
        pactl unload-module "$M"; pactl unload-module "$N"
        (PULSE_SERVER=unix:$OUT/run/none ./wine "$CPL_RUNDLL" shell32.dll,Control_RunDLL mmsys.cpl >/dev/null 2>&1 &)
        till 80 '[ "$(hand window "$S")" = 1 ]'; same "no device: the Volume page says so" "$(chosen 1001)" "No Audio Device"
        same "and is gray" "$(grays 1002 1003 1004 1006 1007)" "0 0 0 0 0"
        hand page "$S" 2; sleep 2; same "so are lists and buttons" "$(grays 1201 1202 1203 1204)" "0 0 0 0"
        hand click "$S" 2; till 24 '[ "$(hand window "$S")" = 0 ]'
    done
    pactl set-default-sink speakers; pactl set-default-source tape; pactl set-sink-volume speakers 50%; pactl set-sink-volume headphones 30%
fi
if [[ " $PARTS " = *" card "* ]]; then
    gcc -shared -fPIC -o "$OUT/fake-sound-card.so" "$SELF_DIR/fake-sound-card.c" -lpulse -ldl >"$OUT/fake-card.log" 2>&1 || tool_failed fake-sound-card "$OUT/fake-card.log"
    export FAKE_CARD=$OUT/card; mkdir -p "$FAKE_CARD"; rm -f "$FAKE_CARD"/*
    cat >"$FAKE_CARD/switch" <<'EOC'
#!/bin/bash
# the devices of the card with another profile: those of the old one go, the new ones come
echo "$1" >>"$FAKE_CARD/turned"; old=$(cat "$FAKE_CARD/outport"); sleep 0.3
for i in $(LC_ALL=C pactl list short modules | awk '/name=card_/ { print $1 }'); do pactl unload-module $i; done
sink=card_analog; [[ $1 != *hdmi* ]] || sink=card_hdmi
pactl load-module module-null-sink sink_name=$sink sink_properties=device.description=$sink
[[ $1 != *input* ]] || pactl load-module module-remap-source source_name=card_input master=headphones.monitor source_properties=device.description=card_input
# WirePlumber gives the new device the socket that it remembers, after a program may have set another
[ $sink = card_hdmi ] || { sleep 0.15; echo "$old" >"$FAKE_CARD/outport"; }
EOC
    chmod +x "$FAKE_CARD/switch"
    in_use() { echo "$(pactl get-default-$1) $(cat "$FAKE_CARD/$2")"; }
    use_is() { WANT=$3; till 24 '[ "$(in_use '"$1 $2"')" = "$WANT" ]'; same "$4" "$(in_use $1 $2)" "$3"; }
    # a plug: the server tells of the card; here of a device
    plug() { echo "$1" >"$FAKE_CARD/unplugged"; pactl set-sink-volume speakers $((++PLUG % 2 + 47))%; }
    A="(Built-in Audio)"
    for CPL_RUNDLL in ${RUNDLLS:-'C:\windows\system32\rundll32.exe' 'C:\windows\syswow64\rundll32.exe'}; do
        case $CPL_RUNDLL in *syswow64*) BITS=32 ;; *) BITS=64 ;; esac; echo "-- card, $BITS bit"
        P=output:analog-stereo+input:analog-stereo; echo $P >"$FAKE_CARD/profile"; echo analog-output-speaker >"$FAKE_CARD/outport"
        echo analog-input-mic >"$FAKE_CARD/inport"; : >"$FAKE_CARD/unplugged"; rm -f "$FAKE_CARD"/{screen,stubborn,secret}
        "$FAKE_CARD/switch" $P >/dev/null; pactl set-default-sink card_analog; pactl set-default-source card_input
        (LD_PRELOAD="$OUT/fake-sound-card.so" ./wine "$CPL_RUNDLL" shell32.dll,Control_RunDLL mmsys.cpl >/dev/null 2>&1 &)
        till 80 '[ "$(hand window "$S")" = 1 ]' || quit "Sounds and Audio Devices does not open"
        chosen_is 1001 "Speakers $A" "the Volume page names the socket"
        hand page "$S" 2; till 40 '[ -n "$(items 1201)" ]'
        items_are 1201 "Speakers|Headphones|Speakers $A|Headphones $A|HDMI / DisplayPort $A" "all sockets of the card"
        items_are 1203 "DeskMicrophone|TapeRecorder|Microphone $A|Line In $A" "for recording too"
        chosen_is 1201 "Speakers $A" "the one in use is chosen"; chosen_is 1203 "Microphone $A" "for recording too"
        import -window root "$OUT/sounds-card-$BITS.png"
        (timeout 200 ./wine 'C:\audio-power-check.exe' play "Z:$OUT/tone.wav" >/dev/null 2>&1 &)
        till 60 '[ "$(player_sink)" = card_analog ]'; same "a Windows program plays on the speakers" "$(player_sink)" card_analog
        hand choose "$S" 1201 "HDMI / DisplayPort $A"; same "a choice alone turns nothing" "$(in_use sink profile)" "card_analog $P"
        hand click "$S" 12321; use_is sink profile "card_hdmi output:hdmi-stereo+input:analog-stereo" "Apply turns the card to HDMI and keeps its input"
        till 24 '[ "$(player_sink)" = card_hdmi ]'; same "the program moves to it" "$(player_sink)" card_hdmi
        chosen_is 1201 "HDMI / DisplayPort $A" "the list shows it"; same "Apply is gray" "$(grays 12321)" 0
        items_are 1201 "Speakers|Headphones|HDMI / DisplayPort $A|Speakers $A|Headphones $A" "the speakers are still offered"
        plug analog-output-headphones; items_are 1201 "Speakers|Headphones|HDMI / DisplayPort $A|Speakers $A" "headphones pulled out: not in the list"
        plug ""; items_are 1201 "Speakers|Headphones|HDMI / DisplayPort $A|Speakers $A|Headphones $A" "and in again"
        # the headphones do not come: after an error the card is what it was, and what plays is heard
        : >"$FAKE_CARD/turned"; echo 1 >"$FAKE_CARD/stubborn"; hand choose "$S" 1201 "Headphones $A"; hand click "$S" 12321
        till 40 '[ "$(wc -l <"$FAKE_CARD/turned")" = 2 ]'; same "a socket that does not come: tried, and turned back" "$(paste -sd " " "$FAKE_CARD/turned")" "$P output:hdmi-stereo+input:analog-stereo"
        use_is sink profile "card_hdmi output:hdmi-stereo+input:analog-stereo" "the old device is the default one again"
        till 24 '[ "$(player_sink)" = card_hdmi ]'; same "the program is heard again" "$(player_sink)" card_hdmi
        chosen_is 1201 "HDMI / DisplayPort $A" "the list shows what is in use"; rm "$FAKE_CARD/stubborn"
        # both at once: the other profile makes the input anew as well
        hand choose "$S" 1201 "Headphones $A"; hand choose "$S" 1203 "Line In $A"; hand click "$S" 12321
        use_is sink profile "card_analog $P" "another profile and another input at once"; use_is sink outport "card_analog analog-output-headphones" "the headphones"
        use_is source inport "card_input analog-input-linein" "the line input"
        chosen_is 1201 "Headphones $A" "both lists show it"; chosen_is 1203 "Line In $A" "the other one"
        hand choose "$S" 1201 "Speakers $A"; hand click "$S" 12321; use_is sink outport "card_analog analog-output-speaker" "back to the speakers: the same profile"
        till 24 '[ "$(player_sink)" = card_analog ]'; same "the program is still with it" "$(player_sink)" card_analog
        ./wine taskkill /f /im audio-power-check.exe >/dev/null 2>&1
        echo "WEX 2412" >"$FAKE_CARD/screen"; plug ""; items_are 1201 "Speakers|Headphones|Speakers $A|Headphones $A|WEX 2412 $A" "a screen has its own name"
        # a choice that waits goes with its plug
        hand choose "$S" 1201 "WEX 2412 $A"; plug hdmi-output-0; chosen_is 1201 "Speakers $A" "a screen that is pulled out takes the choice along"
        hand page "$S" 0; chosen_is 1001 "Speakers $A" "the Volume page"
        echo 1 >"$FAKE_CARD/secret"; plug hdmi-output-0; chosen_is 1001 card_analog "nothing is known of the card: the device is still there"
        hand click "$S" 2; till 24 '[ "$(hand window "$S")" = 0 ]'
    done
    for i in $(pactl list short modules | awk '/name=card_/ { print $1 }'); do pactl unload-module $i; done; unset FAKE_CARD
    pactl set-default-sink speakers; pactl set-default-source tape; pactl set-sink-volume speakers 50%; pactl set-sink-volume headphones 30%
fi
if [[ " $PARTS " = *" sound "* ]]; then
    # a click on the speaker in the notification area opens the slider (WM_APP+210, WM_LBUTTONUP; 1501 its trackbar)
    hand lparam 'class:Volume Tray Window' 0x80d2 1002 0x202
    till 40 '[ "$(hand pos "class:#32770" 1501)" = 50 ]' && pass "the taskbar's slider shows the volume" || bad "the taskbar's slider: $(hand pos 'class:#32770' 1501)"
    pactl set-sink-volume speakers 65%
    till 40 '[ "$(hand pos "class:#32770" 1501)" = 35 ]' && pass "and follows another program" || bad "the taskbar's slider does not follow: $(hand pos 'class:#32770' 1501)"
    import -window root "$OUT/tray.png"
    hand command 'class:#32770' 2; pactl set-sink-volume speakers 50%
    (./wine sndvol32.exe >/dev/null 2>&1 &)
    till 80 '[ "$(hand window "class:Volume Control")" = 1 ]' || quit "sndvol32 opens no window"
    strip_is 1 "Volume Control|50|0|0|0|1" "the master strip shows the default device"
    strip_is 2 "Wave|0|0|0|0|0" "Wave is gray while nothing plays"
    same "there is no strip for what the computer does not have" "$(hand strips | wc -l)" 2
    import -window root "$OUT/mixer.png"
    same "Advanced Controls" "$(hand menu 'class:Volume Control' 102)" gray
    same "Help Topics" "$(hand menu 'class:Volume Control' 201)" gray

    hand slide 1 volume 80; same "volume 80" "$(sink speakers)" "80 80"
    hand slide 1 balance -50; same "balance half to the left" "$(sink speakers)" "80 40"
    hand slide 1 volume 40; same "the balance stays when the volume changes" "$(sink speakers)" "40 20"
    hand slide 1 volume 0; hand slide 1 volume 60; same "and over volume 0" "$(sink speakers)" "60 30"
    same "the other device is left alone" "$(sink headphones)" "30 30"
    hand press 1 mute; same "Mute all" "$(sink_mute speakers)" yes
    hand press 1 mute; same "Mute all off" "$(sink_mute speakers)" no

    pactl set-sink-volume speakers 25%; strip_is 1 "Volume Control|25|0|0|0|1" "the window follows another program"
    pactl set-sink-mute speakers 1; strip_is 1 "Volume Control|25|0|1|0|1" "also when that one mutes"
    pactl set-sink-mute speakers 0
    pacat --playback --volume=65536 /dev/zero >/dev/null 2>&1 & A=$!
    pacat --playback --volume=32768 /dev/zero >/dev/null 2>&1 & B=$!
    PIDS="$PIDS $A $B"
    till 24 '[ "$(strip 2 | cut -d"|" -f1,2,6)" = "Wave|100|1" ]'
    same "two programs play: Wave shows the louder one" "$(strip 2 | cut -d'|' -f1,2,6)" "Wave|100|1"
    hand slide 2 volume 70; same "Wave sets both" "$(stream_volumes)" "70 70"
    hand press 2 mute; same "Wave mutes both" "$(pactl list sink-inputs | grep -c 'Mute: yes')" 2
    kill $A $B; strip_is 2 "Wave|0|0|0|0|0" "and is gray again after they ended"

    pactl set-default-sink headphones; strip_is 1 "Volume Control|30|0|0|0|1" "another default device: the strip is that one"
    pactl set-default-sink speakers

    hand command 'class:Volume Control' 101                              # Options > Properties
    till 60 '[ "$(hand window Properties)" = 1 ]' || quit "no Properties"
    same "Properties: the devices" "$(hand items Properties 1011 | sort | paste -sd ' ')" "Headphones Speakers"
    same "Properties: Other is gray" "$(hand get Properties 1014 | cut -d' ' -f2)" 0
    import -window root "$OUT/properties.png"
    hand choose Properties 1011 Headphones; hand click Properties 1
    strip_is 1 "Volume Control|30|0|0|0|1" "the device chosen in Properties"
    hand slide 1 volume 35; same "its volume" "$(sink headphones)" "35 35"; same "not the default device's" "$(sink speakers)" "25 25"
    hand command 'class:Volume Control' 101; till 60 '[ "$(hand window Properties)" = 1 ]' || quit "no Properties"
    hand click Properties 1013; sleep 1; hand click Properties 1; sleep 1    # Recording, OK
    hand strips >"$OUT/recording.txt"; import -window root "$OUT/recording.png"
    same "Recording has a strip for each device" "$(cut -d'|' -f1 "$OUT/recording.txt" | sort | paste -sd ' ')" "Microphone TapeRecorder"
    same "Select marks the default one" "$(grep '|1|1$' "$OUT/recording.txt" | cut -d'|' -f1)" TapeRecorder
    N=$(grep -n '^Microphone' "$OUT/recording.txt" | cut -d: -f1)
    hand press "$N" select; sleep 1
    same "Select makes it the default" "$(pactl get-default-source)" deskmic
    same "and the mark moves" "$(hand strips | grep '|1|1$' | cut -d'|' -f1)" Microphone
    hand slide "$N" volume 45
    same "the recording volume" "$(pactl get-source-volume deskmic | grep -o '[0-9]*%' | head -1)" 45%
    hand command 'class:Volume Control' 103
    till 40 '[ "$(hand window "class:Volume Control")" = 0 ]' && pass "Exit closes it" || bad "Exit does not close it"

    (./wine sndvol32.exe /r >/dev/null 2>&1 &)
    till 80 '[ "$(hand window "Recording Control")" = 1 ]' && pass "/r starts with the recording devices" || bad "/r: no Recording Control"
    hand command 'class:Volume Control' 103; sleep 1
fi

# ---- the volume keys
if [[ " $PARTS " = *" keys "* ]]; then
    volume_is() { WANT=$2; till 24 '[ "$(sink speakers)" = "$WANT $WANT" ]'; same "$1" "$(sink speakers)" "$2 $2"; }
    mute_is() { WANT=$2; till 24 '[ "$(sink_mute speakers)" = "$WANT" ]'; same "$1" "$(sink_mute speakers)" "$2"; }
    keys_with() {   # WHO: the program in front
        pactl set-sink-volume speakers 50%; pactl set-sink-mute speakers no; sleep 1
        xdotool key XF86AudioRaiseVolume; volume_is "$1: louder" 52
        xdotool key XF86AudioLowerVolume; volume_is "$1: softer" 50
        xdotool key XF86AudioMute; mute_is "$1: no sound" yes
        xdotool key XF86AudioMute; mute_is "$1: sound again" no
        xdotool key XF86AudioMute; mute_is "$1: no sound once more" yes
        xdotool key XF86AudioRaiseVolume; mute_is "$1: louder ends no sound" no; volume_is "$1: and is louder" 52
    }
    (./wine notepad.exe >/dev/null 2>&1 &)
    till 80 '[ "$(hand window class:Notepad)" = 1 ]' || quit "no Notepad"
    sleep 1; keys_with "a Windows program"
    if command -v xterm >/dev/null; then
        xterm -T KeysOfLinux >/dev/null 2>&1 & PIDS="$PIDS $!"
        till 80 '[ "$(hand window KeysOfLinux)" = 1 ]' || quit "no xterm"
        sleep 1; keys_with "a Linux program"
    fi
fi

# ---- power schemes. The ids: 1001 list, 1002 Save As, 1003 Delete, 1004/1005 monitor, 1006 disk, 1008/1009 standby, 1010 hibernate,
# 1014 the name in Save Scheme, 0x3021 Apply
SHEET='Power Options Properties'
CFG='HKCU\Control Panel\PowerCfg'
dpms() { xset q | awk '/Standby:/ {s = $2} /DPMS is/ {e = $3} END {print e == "Enabled" ? s : "off"}'; }
dpms_is() { WANT=$1; till 24 '[ "$(dpms)" = "$WANT" ]'; same "$2" "$(dpms)" "$1"; }
active() { ./wine reg query "$CFG" /v CurrentPowerPolicy 2>/dev/null | awk '$1 == "CurrentPowerPolicy" {print $3}' | tr -d '\r'; }
open_sheet() { (./wine control.exe "powercfg.cpl$1" >/dev/null 2>&1 &); till 80 '[ "$(hand window "$SHEET")" = 1 ]' || quit "no Power Options"; sleep 1; }
close_sheet() { hand click "$SHEET" 1; till 40 '[ "$(hand window "$SHEET")" = 0 ]' || quit "Power Options does not close"; sleep 1; }
if [[ " $PARTS " = *" power "* ]]; then
    dpms_is 1200 "the shell applies Home/Office Desk: monitor after 20 minutes"
    same "the processor's profile" "$(grep -c '^set ActiveProfile balanced' "$OUT/calls.log")" 1
    fake Battery boolean:true boolean:true; dpms_is 300 "on batteries: after 5 minutes"
    fake Battery boolean:true boolean:false; dpms_is 1200 "plugged in again"

    open_sheet; import -window root "$OUT/schemes.png"
    same "XP's six schemes" "$(hand items "$SHEET" 1001 | wc -l)" 6
    same "the hard disk time is gray" "$(hand get "$SHEET" 1006 | cut -d' ' -f2)" 0
    same "hibernation is gray without logind's yes" "$(hand get "$SHEET" 1010 | cut -d' ' -f2)" 0
    hand choose "$SHEET" 1001 "Max Battery"
    same "Max Battery: monitor" "$(hand get "$SHEET" 1005 | sed 's/.* text //')" "After 1 min"
    dpms_is 1200 "nothing changes before Apply"
    hand click "$SHEET" 12321; dpms_is 900 "Apply: monitor after 15 minutes"
    same "the active scheme is stored" "$(active)" 5
    hand choose "$SHEET" 1004 "After 3 mins"; hand click "$SHEET" 12321; dpms_is 180 "a changed time is applied"

    hand choose "$SHEET" 1004 "Never"; hand click "$SHEET" 1002
    till 40 '[ "$(hand window "Save Scheme")" = 1 ]' || quit "no Save Scheme"
    hand type "Save Scheme" 1014 "Film night"; hand click "Save Scheme" 1; sleep 1
    same "Save As: a seventh scheme" "$(hand items "$SHEET" 1001 | tail -1)" "Film night"
    hand click "$SHEET" 12321; dpms_is off "the monitor never turns off in it"
    hand choose "$SHEET" 1001 "Max Battery"
    same "the scheme it came from is as before" "$(hand get "$SHEET" 1004 | sed 's/.* text //')" "After 3 mins"
    close_sheet; same "OK stores the scheme shown" "$(active)" 5

    open_sheet; hand choose "$SHEET" 1001 "Film night"; hand click "$SHEET" 1003; sleep 1
    till 40 '[ "$(hand window "Power Schemes")" = 1 ]' && hand command "Power Schemes" 6 || bad "Delete does not ask"
    sleep 1
    same "Delete" "$(hand items "$SHEET" 1001 | wc -l)" 6
    hand page "$SHEET" 2; sleep 0.5; import -window root "$OUT/advanced.png"
    same "the power button is shown" "$(hand get "$SHEET" 1203)" "enabled 0 visible 1 checked 0 text Shut down"
    same "the password prompt can be chosen" "$(hand get "$SHEET" 1202 | cut -d' ' -f1-6)" "enabled 1 visible 1 checked 1"
    hand page "$SHEET" 3; sleep 0.5
    same "Enable hibernation shows no" "$(hand get "$SHEET" 1301 | cut -d' ' -f1-6)" "enabled 0 visible 1 checked 0"
    close_sheet
    open_sheet ,,1; same "Open Power Meter's page" "$(hand get "$SHEET" 1103)" "enabled 1 visible 1 checked 0 text 80%"
    import -window root "$OUT/meter.png"; close_sheet
fi

if [[ " $PARTS " = *" sleep "* ]]; then
    open_sheet; hand choose "$SHEET" 1001 "Presentation"; hand choose "$SHEET" 1008 "After 1 min"
    : >"$OUT/calls.log"; close_sheet
    fake Blocked string:sleep; xdotool key shift; sleep 100
    same "no standby while a program blocks it" "$(grep -c '^suspend' "$OUT/calls.log")" 0
    fake Blocked string:; xdotool key shift; sleep 40
    same "no standby before the time is over" "$(grep -c '^suspend' "$OUT/calls.log")" 0
    till 320 'grep -q "^awake" "$OUT/calls.log"' && pass "standby after a minute without input" || bad "no standby"
    sleep 2; cp "$OUT/calls.log" "$OUT/calls-sleep.log"
    same "first the lock, then the sleep" "$(sed -n '/^suspend/,/^awake/p' "$OUT/calls-sleep.log" | paste -sd ,)" \
        "suspend,lock,inhibitor released,asleep after the inhibitors,awake"
    same "the shell waits for the next one" "$(tail -1 "$OUT/calls-sleep.log")" "inhibit sleep delay"
    sleep 35; same "it does not sleep again at once" "$(grep -c '^suspend' "$OUT/calls.log")" 1
fi

[ "$FAIL" = 0 ] && { echo "PASS audio-power-check"; exit 0; }
echo "FAIL audio-power-check"; exit 1
