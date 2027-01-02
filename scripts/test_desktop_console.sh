#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2027 WineExplorer contributors
#
# test_desktop_console.sh: installer/systemd/wex-desktop-console with a loginctl of its own
S=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; fail=0
cat >"$T/loginctl" <<'EOF'
#!/bin/sh
case $1 in
list-sessions) cut -d' ' -f1 "$SESSIONS" ;;
show-session) sed -n "s/^$2 //p" "$SESSIONS" | tr ' ' '\n' ;;      # not sorted, as the real one
activate) echo "$2" ;;
esac
EOF
chmod 755 "$T/loginctl"; export SESSIONS=$T/sessions PATH="$T:$PATH"
ok() {   # NAME EXPECTED SESSION...
    printf '%s\n' "${@:3}" >"$SESSIONS"; got=$(sh "$S/installer/systemd/wex-desktop-console" tty7)
    if [ "$got" = "$2" ]; then echo "ok   $1"; else echo "FAIL $1: '$got', not '$2'"; fail=1; fi
}
text='3 VTNr=3 Seat=seat0 Type=tty Class=user State=online' user='2 VTNr=8 Seat=seat0 Type=wayland Class=user State=online'
manager='1 VTNr=0 Seat= Type=unspecified Class=manager State=active' greeter='c1 VTNr=9 Seat=seat0 Type=x11 Class=greeter State=online'
ok "the desktop, not the text logon or the user's services" 2 "$manager" "$user" "$text"
ok "the desktop before the logon screen" 2 "$greeter" "$user" "$text"
ok "the logon screen when nobody is logged on" c1 "$text" "$greeter"
ok "not a session that ends" c1 "${user/online/closing}" "$greeter"
ok "a console that has a session now" '' "${greeter/VTNr=9/VTNr=7}" "$user"
ok "nowhere to go" '' "$text"
ok "a session from elsewhere" '' "${user/seat0/}"
exit $fail
