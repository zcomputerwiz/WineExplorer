#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The part of wifi-vm.sh that runs in its VM, as root; the folder of this file is shared with the host.
D=/run/wifi-vm START=$(sed 's/.*wifivm=\([0-9]\).*/\1/' /proc/cmdline)
exec >"$D/log-$START.txt" 2>&1
. "$D/params"
pass() { echo "PASS $BITS: $*" >>"$D/result"; }
bad() { echo "FAIL $BITS: $*" | sed "s/$KEY/(password)/g; s/$WRONG/(wrong password)/g" >>"$D/result"; }
is() { local what=$1; shift; if "$@"; then pass "$what"; else bad "$what"; fi; }
finish() { sync; touch "$D/ended-$START"; systemctl poweroff; exit; }

for t in nmcli wpa_supplicant dnsmasq Xorg pkcheck; do command -v $t >/dev/null || { bad "the image has no $t"; finish; }; done
# the build where it is on the host, for the user of the first start
for t in "src:$SRC" "build:$BUILD"; do
    p=${t#*:}; mkdir -p "$p"; for ((q = 1; q; )); do p=$(dirname "$p"); [ "$p" = / ] && q=0 || chmod a+x "$p"; done
    mount -t 9p -o trans=virtio,version=9p2000.L,ro,cache=loose,msize=262144 "${t%%:*}" "${t#*:}" || { bad "no ${t#*:}"; finish; }
done

# wlan0 is NetworkManager's; an access point on each of the others
ap() {   # ap N FREQUENCY NAME LINE...
    local n=$1; { printf 'network={\nmode=2\nfrequency=%s\nssid="%s"\n' "$2" "$3"; shift 3; printf '%s\n' "$@" '}'; } >/run/ap$n.conf
    ip link set wlan$n up; ip addr add 10.9.$n.1/24 dev wlan$n
    wpa_supplicant -B -i wlan$n -D nl80211 -c /run/ap$n.conf -f "$D/ap$n-$START.txt"
}
leaving() { ap 6 2462 Leaving key_mgmt=SAE proto=RSN pairwise=CCMP ieee80211w=2 "psk=\"$KEY\""; }
radios() {
    local n
    mkdir -p /run/NetworkManager/conf.d
    printf '[keyfile]\nunmanaged-devices=%s\n' "$(printf 'interface-name:wlan%s;' 1 2 3 4 5 6 7)" >/run/NetworkManager/conf.d/wifi-vm.conf
    nmcli general reload conf
    modprobe mac80211_hwsim radios=8 || { bad "the image has no mac80211_hwsim"; finish; }
    sleep 1
    ap 1 2412 HomeWifi key_mgmt=WPA-PSK proto=RSN pairwise=CCMP "psk=\"$KEY\""
    ap 2 2437 Quiet key_mgmt=WPA-PSK proto=RSN pairwise=CCMP "psk=\"$KEY\"" ignore_broadcast_ssid=1
    ap 3 2462 NewRouter key_mgmt=SAE proto=RSN pairwise=CCMP ieee80211w=2 "psk=\"$KEY\""
    ap 4 2412 OpenCafe key_mgmt=NONE
    ap 5 2437 Mixed "key_mgmt=WPA-PSK SAE" proto=RSN pairwise=CCMP ieee80211w=1 "psk=\"$KEY\""
    leaving
    ap 7 2437 QuietNew key_mgmt=SAE proto=RSN pairwise=CCMP ieee80211w=2 "psk=\"$KEY\"" ignore_broadcast_ssid=1
    dnsmasq --port=0 --bind-interfaces --except-interface=lo --except-interface=wlan0 --log-facility="$D/dhcp-$START.txt" \
        $(for n in 1 2 3 4 5 6 7; do echo "--interface=wlan$n --dhcp-range=10.9.$n.10,10.9.$n.99,1h"; done)
}

connected() { nmcli -t -f DEVICE,STATE,CONNECTION device | grep -qx "wlan0:connected:$1"; }
connected_soon() { local i; for ((i = 0; i < 60; i++)); do connected "$1" && return; sleep 1; done; false; }
file_of() { grep -ls "^ssid=$1\$" /etc/NetworkManager/system-connections/*; }
key_on_disk() { local f; f=$(file_of "$1") && grep -qx "psk=$KEY" "$f"; }   # only the disk counts: the memory is gone after a restart
forgotten() {   # NetworkManager may still be trying, up to 25 seconds
    local i
    for ((i = 0; i < 45; i++)); do nmcli -t -f NAME connection | grep -qx "$1" || break; sleep 1; done
    [ $i -lt 45 ] && ! file_of "$1"
}
cut_off() { pkill -KILL -u wexsetup; sleep 1; }   # as when the program or the computer stops
radio_on_saved() {   # systemd saves the state some seconds after the change; without it the radio is off after a restart
    local i
    for ((i = 0; i < 30; i++)); do cat /var/lib/systemd/rfkill/*wlan* | grep -q 1 || return 0; sleep 1; done
    return 1
}
profiles() { nmcli -t -f TYPE connection | grep -c wireless; }
drive_as=wexsetup
run() { su -s /bin/bash $drive_as -c ". /run/$([ $drive_as = bob ] && echo bob || echo wifi-vm)-env; $1"; }
picture() { local i; sleep 1; echo "$1" >"$D/picture.new"; mv "$D/picture.new" "$D/picture"; for ((i = 0; i < 100; i++)); do [ -e "$D/picture" ] || return; sleep 0.2; done; }
drive() {   # drive WHAT STEP...: the steps of setup-slow-probe.exe
    local what=$1 steps= got; shift
    printf -v steps ' %q' "$@"
    got=$(run "timeout 300 ./wine 'Z:$D/probe.exe' 45$steps 2>/dev/null; echo \"status \$?\"" | tr -d '\r')
    if [ "$got" = "status 0" ]; then pass "$what"; else bad "$what: $got"; fi
}

prepare() {   # Setup's user, rights and stage as wex-oobe.sh has them
    . "$D/wex-setup-common.sh"
    cp "$D/49-wexsetup.rules" /etc/polkit-1/rules.d/
    mkdir -p /etc/wineexplorer/setup; echo oobe >/etc/wineexplorer/setup/stage; wex_setup_prepare_user
    touch /var/log/wineexplorer-oobe.log; chown wexsetup:adm /var/log/wineexplorer-oobe.log
    Xorg :0 vt7 -ac -nolisten tcp -noreset -s 0 -dpms >"$D/xorg-$START.txt" 2>&1 & sleep 3
    printf '%s\n' 'export DISPLAY=:0 WINEPREFIX=/var/lib/wexsetup/.wine WINEDEBUG=-all TZ=UTC LC_ALL=C.UTF-8' \
        'export WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"' "cd $(printf %q "$BUILD")" >/run/wifi-vm-env
    [ -d /var/lib/wexsetup/.wine/drive_c/windows ] || run 'timeout 400 ./wine wineboot -i; ./server/wineserver -w'
}
page() {
    local dir=system32 p
    [ "$BITS" = 64 ] || dir=syswow64
    run "./wine 'C:\\windows\\$dir\\oobe.exe'" &
    drive "the page opens" click:12324 click:12324 shows:"Checking your Internet"
    p=$(for p in $(pgrep -f 'oobe\.exe'); do cat /proc/$p/maps; done | grep -c 'i386-windows/ntdll')
    is "oobe.exe is the one with $BITS bits" [ "$BITS:$((p > 0))" = "$([ "$BITS" = 64 ] && echo 64:0 || echo 32:1)" ]
}

# somebody who is no administrator, on the screen, with an agent that writes down each question of polkit's and answers it with an
# administrator's password
standard_user() {
    local i
    useradd -m -s /bin/bash bob; useradd -m -G sudo alice; echo "alice:$KEY" | chpasswd
    cat >/run/agent.py <<'EOF'
import os, subprocess, sys, dbus, dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib
class Agent(dbus.service.Object):
    @dbus.service.method('org.freedesktop.PolicyKit1.AuthenticationAgent', in_signature='sssa{ss}sa(sa{sv})')
    def BeginAuthentication(self, action, message, icon, details, cookie, identities):
        print(action, file=sys.stderr, flush=True)
        helper = subprocess.Popen(['/usr/lib/polkit-1/polkit-agent-helper-1', 'alice'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        helper.stdin.write(cookie + '\n'); helper.stdin.flush()
        for line in helper.stdout:
            if line.startswith('PAM_PROMPT'): helper.stdin.write(sys.argv[1] + '\n'); helper.stdin.flush()
        if helper.wait(): raise dbus.DBusException('refused', name='org.freedesktop.PolicyKit1.Error.Failed')
    @dbus.service.method('org.freedesktop.PolicyKit1.AuthenticationAgent', in_signature='s')
    def CancelAuthentication(self, cookie): pass
DBusGMainLoop(set_as_default=True)
bus = dbus.SystemBus(); agent = Agent(bus, '/agent')
session = dbus.Struct(('unix-session', dbus.Dictionary({'session-id': os.environ['XDG_SESSION_ID']}, signature='sv')), signature='sa{sv}')
bus.get_object('org.freedesktop.PolicyKit1', '/org/freedesktop/PolicyKit1/Authority').RegisterAuthenticationAgent(
    session, 'C', '/agent', dbus_interface='org.freedesktop.PolicyKit1.Authority')
GLib.MainLoop().run()
EOF
    sed 's,/var/lib/wexsetup,/home/bob,' /run/wifi-vm-env >/run/bob-env
    cat >/run/bob.sh <<EOF
python3 /run/agent.py $KEY 2>/home/bob/asked &
. /run/bob-env
timeout 400 ./wine wineboot -i; touch /home/bob/ready
./wine 'C:\\windows\\$([ "$BITS" = 64 ] && echo system32 || echo syswow64)\\rundll32.exe' netshell.dll,NetConnections_RunDLL wireless
touch /home/bob/closed; ./server/wineserver -k; sleep infinity
EOF
    # a session on the seat, of the screen's own terminal: the active one
    systemd-run --unit=bob -p User=bob -p PAMName=login -p Environment="XDG_SEAT=seat0 XDG_VTNR=7 XDG_SESSION_CLASS=user XDG_SESSION_TYPE=x11" \
        -p StandardOutput="append:$D/bob.txt" -p StandardError="append:$D/bob.txt" bash /run/bob.sh
    for ((i = 0; i < 400; i++)); do [ -e /home/bob/ready ] && break; sleep 1; done
}
on_the_screen() { [ "$(loginctl show-session "$(loginctl show-seat seat0 -P ActiveSession)" -P Name)" = bob ]; }
closed() { local i; for ((i = 0; i < 60; i++)); do [ -e /home/bob/closed ] && return; sleep 1; done; false; }
asked() { cat /home/bob/asked >&2; [ "$(grep -c . /home/bob/asked)" = "$1" ] && grep -q settings.modify.system /home/bob/asked; }

leave() {
    is "the connections are root's, for all users" saved_right
    is "no password and no name of a network in our logs" not_logged
    run './server/wineserver -k'; rm -f /etc/wineexplorer/setup/stage
}
saved_right() {
    local f
    for f in /etc/NetworkManager/system-connections/*; do
        [ "$(stat -c '%U %a' "$f")" = "root 600" ] && ! grep -q '^permissions=.' "$f" || return 1
    done
}
not_logged() { [ -s /var/log/wineexplorer-oobe.log ] && ! grep -qE "$KEY|$WRONG|HomeWifi|Quiet|NewRouter|OpenCafe|Mixed|Leaving" /var/log/wineexplorer-*; }

LIST=1021 CONNECT=1022 OTHER=1023 REFRESH=1024 NAME=1091 SECURITY=1092 PASSWORD=1093 NEXT=12324
REFUSED="did not accept the password. Check it" UNSURE="or the signal is too weak. Check the password"
case $START in
1)
    prepare; page
    drive "no adapter" shows:"No network adapter was found" gray:$CONNECT gray:$OTHER value:"$NEXT=&Skip >"; picture no-adapter
    radios
    drive "the adapter is found, and its networks" cells:$LIST="HomeWifi|Excellent|WPA2-PSK" cells:$LIST="NewRouter|Excellent|WPA3" \
        cells:$LIST="Mixed|Excellent|WPA2/WPA3-PSK" cells:$LIST="OpenCafe|Excellent|Not secured" value:"$NEXT=&Skip >"; picture networks
    drive "the password is asked for" row:$LIST=HomeWifi click:$CONNECT shows:"This network needs a password"; picture password
    drive "a wrong password is asked for again" text:$PASSWORD="$WRONG" click:1 shows:"$REFUSED"; picture wrong-password
    is "nothing is saved" forgotten HomeWifi
    drive "the right password" text:$PASSWORD="$KEY" click:1 shows:'is connected to "HomeWifi"' value:"$NEXT=&Next >"; picture connected
    is "NetworkManager says so, too" connected HomeWifi
    is "the connection is on the disk with its password" key_on_disk HomeWifi
    nmcli radio wifi off
    drive "turned off" shows:"click Turn On" value:$REFRESH="&Turn On" gray:$OTHER; picture turned-off
    drive "turned on" click:$REFRESH value:$REFRESH="&Refresh" none:"This computer is connected to"
    is "the computer remembers that" radio_on_saved
    leave ;;
2)
    radios
    is "connected after the restart, nobody logged on" connected_soon HomeWifi
    prepare; page
    drive "a hidden network by its name" click:$OTHER shows:"Type the name of the network"; picture other-network
    drive "hidden, a wrong password" text:$NAME=Quiet text:$PASSWORD="$WRONG" click:1 shows:"$REFUSED"
    drive "hidden, the right password" text:$PASSWORD="$KEY" click:1 shows:'is connected to "Quiet"'
    drive "WPA3, a wrong password" row:$LIST=NewRouter click:$CONNECT text:$PASSWORD="$WRONG" click:1 shows:'Connecting to "NewRouter"'; picture connecting
    drive "WPA3, it is asked for again" shows:"$UNSURE"; picture wrong-password-or-weak
    drive "WPA3, the right password" text:$PASSWORD="$KEY" click:1 shows:'is connected to "NewRouter"'
    drive "WPA2 with WPA3, a wrong password" row:$LIST=Mixed click:$CONNECT text:$PASSWORD="$WRONG" click:1 shows:"$UNSURE"
    drive "WPA2 with WPA3, the right password" text:$PASSWORD="$KEY" click:1 shows:'is connected to "Mixed"'
    drive "hidden and WPA3, a wrong password" click:$OTHER text:$NAME=QuietNew pick:$SECURITY=WPA3 text:$PASSWORD="$WRONG" click:1 shows:"$UNSURE"
    drive "hidden and WPA3, the right password" text:$PASSWORD="$KEY" click:1 shows:'is connected to "QuietNew"'
    drive "WPA3 by its name, as an open network" click:$OTHER text:$NAME=Leaving pick:$SECURITY=None click:1 \
        shows:'Could not connect to "Leaving"' shows:"The network was not found"
    drive "a saved network, a wrong password" click:$OTHER text:$NAME=Mixed text:$PASSWORD="$WRONG" click:1 shows:"$UNSURE" click:2 shows:'Could not connect to "Mixed"'
    is "it keeps the old one" key_on_disk Mixed
    is "and connects with it" nmcli -w 60 connection up Mixed
    drive "an access point is there" cells:$LIST="Leaving|Excellent|WPA3"
    pkill -f /run/ap6.conf; sleep 1
    drive "and is switched off: not found" row:$LIST=Leaving click:$CONNECT text:$PASSWORD="$KEY" click:1 \
        shows:'Could not connect to "Leaving"' shows:"The network was not found"; picture not-found
    drive "an open network, after a warning" row:$LIST=OpenCafe click:$CONNECT shows:"not secured"; picture open-network
    drive "an open network" box:6="not secured" shows:'is connected to "OpenCafe"'
    drive "a name that is not there" click:$OTHER text:$NAME=Nowhere text:$PASSWORD="$KEY" click:1 shows:'Could not connect to "Nowhere"'
    leaving
    drive "a new network, and the program is stopped while it connects" row:$LIST=Leaving click:$CONNECT text:$PASSWORD="$WRONG" click:1 shows:'Connecting to "Leaving"'
    cut_off
    is "nothing of it is saved" forgotten Leaving
    page
    drive "a saved network, and the program is stopped while it tries another password" click:$OTHER text:$NAME=Mixed text:$PASSWORD="$WRONG" click:1 shows:'Connecting to "Mixed"'
    cut_off
    is "the old password is still on the disk" key_on_disk Mixed
    # NetworkManager still has the password of the attempt that was cut off, and gives it as the old one
    page
    drive "and another wrong one after that" click:$OTHER text:$NAME=Mixed text:$PASSWORD="$WRONG-2" click:1 shows:"$UNSURE" click:2 shows:'Could not connect to "Mixed"'
    is "the old password is on the disk after both" key_on_disk Mixed
    drive "the hidden one again" click:$OTHER text:$NAME=Quiet text:$PASSWORD="$KEY" click:1 shows:'is connected to "Quiet"'
    is "one connection for each network" [ "$(profiles)" = 6 ]
    leave ;;
3)
    radios
    is "connected to the hidden network after the restart" connected_soon Quiet
    is "the network whose attempt was cut off connects with its old password" nmcli -w 60 connection up Mixed
    prepare; standard_user
    drive_as=bob
    drive "the network dialog, for somebody who is no administrator" row:1303=Leaving text:1309="$KEY" text:1311="$KEY"
    is "that is the one at the screen" on_the_screen
    picture dialog-of-a-standard-user
    drive "connects" click:1315
    is "the dialog closes after it has connected" closed
    is "NetworkManager says so" connected_soon Leaving
    is "its connection is on the disk" key_on_disk Leaving
    is "polkit has asked for an administrator once" asked 1 ;;
esac
journalctl -b --no-pager -u NetworkManager -u wpa_supplicant -u polkit >"$D/journal-$START.txt"
finish
