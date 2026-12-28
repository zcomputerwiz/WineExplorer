#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# LightDM greeter: the Windows logon screen (logonui.exe) in the lightdm account's own Wine prefix.
# LightDM runs it as the lightdm account (HOME=/var/lib/lightdm) and passes the protocol pipes in
# LIGHTDM_TO_SERVER_FD / LIGHTDM_FROM_SERVER_FD, which reach logonui.exe through wine and explorer.
# Installed as /usr/local/bin/wex-greeter.sh; prepare its isolated prefix on first use.
# See docs/WINLOGON_AND_DWM.md, phase W2.

# The prefix is the account's ~/.wine: the system role (wex-sysrun) serves only <passwd home>/.wine
# (docs/SAFE_MODE_WORKORDER.md C7). The prefix used to be ~/.wine-logon; move it once.
if [ -z "${WINEPREFIX:-}" ]; then
    home=${HOME:-/var/lib/lightdm}
    if [ ! -e "$home/.wine" ] && [ -d "$home/.wine-logon" ] && [ ! -L "$home/.wine-logon" ]; then
        mv "$home/.wine-logon" "$home/.wine" && echo "=== moved the logon prefix to $home/.wine ==="
    fi
    WINEPREFIX=$home/.wine
fi
export WINEPREFIX
export WINEDLLOVERRIDES="mscoree,mshtml=;winemenubuilder.exe=d"   # (wex_wine_overrides quiet, written out: a logon screen without the library is better than none)
export WINEDEBUG="${WINEDEBUG:--all,err+all}"
WINE="${WINE:-/usr/local/bin/wine}"
# the shared library (scripts/lib/wex-common.sh): installed, else next to this script in the repository
for wex_lib in "${WEX_LIB_DIR:-/usr/local/lib/wineexplorer}/wex-common.sh" "$(dirname -- "$(readlink -f -- "$0")")/lib/wex-common.sh"; do [ -r "$wex_lib" ] && break; done
. "$wex_lib"
echo "=== WineExplorer logon started: $(date) ==="   # the output goes to /var/log/lightdm/seat0-greeter.log

# Safe Mode shows the Welcome screen too, as XP does. The GTK greeter, which needs no Wine, is only the last resort
# for a Wine that does not start: that is what Safe Mode, and Safe Mode with Command Prompt above all, must survive
# (docs/SAFE_MODE.md, docs/SAFE_MODE_WORKORDER.md C4).
# (The overrides serve scripts/test_safemode.py; LightDM starts the greeter with a clean environment.)
SAFE=
LIMIT=()
# WEXMODE tells logonui.exe the mode, as the session scripts tell Explorer (it shows the Administrator in Safe Mode)
WEXMODE=$("${WEX_BOOTMODE_HELPER:-/usr/local/bin/wex-bootmode}" 2>/dev/null) || WEXMODE=normal
export WEXMODE
case "$WEXMODE" in
    safe|safenet|safecmd) SAFE=1; LIMIT=(timeout 300) ;;
esac
# Enable VGA Mode (the menu's start option): a normal start at 640x480, as XP's (docs/SAFE_MODE_WORKORDER.md D2)
WEXOPTION=$("${WEX_BOOTMODE_HELPER:-/usr/local/bin/wex-bootmode}" --option 2>/dev/null) || WEXOPTION=

# Safe Mode runs at 640x480, as XP's basic display driver does (docs/SAFE_MODE_WORKORDER.md C3), and so does Enable
# VGA Mode (D2), whatever logon screen follows (the GTK greeter too). Only this X server changes: the next start's
# begins at its own mode, and the accounts' display profiles stay as they are. The session script does the same
# (wine-explorer-session.sh), for a session that gets an X server of its own.
if [ -n "$SAFE" ] || [ "$WEXOPTION" = vga ]; then wex_low_resolution; fi

gtk_greeter() {
    echo "=== Safe Mode: $1; starting the GTK greeter instead: $(date) ==="
    # black, with no distribution art (work order A4): its configuration directory goes last, which it reads last,
    # so its keys win (installer/lightdm/90-wineexplorer-safe-mode.conf)
    export XDG_DATA_DIRS="${XDG_DATA_DIRS:-/usr/local/share:/usr/share}:${WEX_SAFE_GREETER_DATA:-/usr/share/wineexplorer/safe-greeter}"
    exec "${WEX_GTK_GREETER:-/usr/sbin/lightdm-gtk-greeter}"
}
if [ -n "$SAFE" ] && [ ! -x "$WINE" ]; then gtk_greeter "no Wine at $WINE"; fi

# Waits at most $1 seconds for the logon prefix's Wine server to end; one that does not end (a process left behind,
# such as the desktop that never closed in B100) is ended, so the logon screen comes late instead of never. Said in
# this log and in the journal. (WEX_GREETER_SERVER_WAIT shortens the wait for scripts/test_safemode.py.)
SERVER_WAIT=${WEX_GREETER_SERVER_WAIT:-60}
wait_server() {
    local server rc
    server="$(dirname "$WINE")/wineserver"
    timeout "$1" "$server" -w
    rc=$?
    [ "$rc" -eq 124 ] || return 0   # it ended (or there is none to wait for)
    echo "=== the Wine server of $WINEPREFIX did not end within $1 s; ending it: $(date) ==="
    logger -t wex-greeter "the Wine server of $WINEPREFIX did not end within $1 s; ended it" 2>/dev/null || true
    # as long again to save the registry (wineserver -k kills it after 10 s)
    wex_end_wineserver "$server" "$1" || { "$server" -k; timeout 10 "$server" -w || true; }
}

# update the prefix after a Wine (re)install before showing anything (as the session script does). A made prefix
# always has user.reg; under the system role its HKLM comes from the machine root and it has no system.reg.
if [ ! -e "$WINEPREFIX/user.reg" ] || wex_prefix_needs_update "$WINEPREFIX"; then
    # built-in DLLs as links to the packaged files (docs/PREFIX_SPLIT.md), not 1.7 GB of copies
    "${LIMIT[@]}" env -u DISPLAY WINELINKFAKEDLLS=1 "$WINE" wineboot.exe -u && wex_prefix_updated "$WINEPREFIX"
    wait_server "$SERVER_WAIT"
fi

RES=$(xrandr 2>/dev/null | sed -nE 's/.*current ([0-9]+) x ([0-9]+).*/\1x\2/p' | head -1)
if [ -z "$SAFE" ]; then
    # XP themes its logon desktop: the classic Log On to Windows dialog and its message boxes have the Luna caption.
    # So the logon prefix gets the default theme, Open Luna, once, as the session script gives it to an account
    # (wine-explorer-session-common.sh); Safe Mode draws classic in any case (uxtheme with SM_CLEANBOOT). The logon
    # prefix's C:\windows is its own, without the themes (the machine root has them): Luna is copied in first, as the
    # session script copies the themes into such a prefix.
    THEME_DATA_DIR="${WEX_THEME_DATA_DIR:-/usr/local/share/wineexplorer/themes}"
    THEMES="$WINEPREFIX/drive_c/windows/Resources/Themes"
    if ! grep -qs '^"CurrentTheme"=' "$WINEPREFIX/user.reg"; then
        if [ ! -L "$WINEPREFIX/drive_c/windows" ] && [ -w "$WINEPREFIX/drive_c/windows" ] \
                && [ -f "$THEME_DATA_DIR/Luna.theme" ] && [ -f "$THEME_DATA_DIR/Luna/Luna.msstyles" ]; then
            mkdir -p "$THEMES"
            [ -e "$THEMES/Luna.theme" ] || install -m644 "$THEME_DATA_DIR/Luna.theme" "$THEMES/Luna.theme"
            [ -e "$THEMES/Luna" ] || cp -r "$THEME_DATA_DIR/Luna" "$THEMES/Luna"
        fi
        if [ -f "$THEMES/Luna.theme" ] && [ -f "$THEMES/Luna/Luna.msstyles" ]; then
            echo "=== applying the default theme (Open Luna) to the logon prefix ==="
            "$WINE" explorer.exe '/theme=C:\windows\Resources\Themes\Luna.theme' \
                || echo "=== the default theme was not applied (exit $?) ==="
            wait_server "$SERVER_WAIT"
        fi
    fi
    # The layouts of /etc/default/keyboard, whatever the last session set. This does not choose the active one of two: a new
    # X server begins with the first, and setxkbmap leaves the active one as it is.
    if [ -x /usr/local/sbin/wex-apply-regional ]; then
        /usr/local/sbin/wex-apply-regional --apply-x11 || echo "=== warning: could not reset keyboard layout for logon ==="
    fi
    exec "$WINE" explorer.exe "/desktop=Logon,${RES:-1024x768}" logonui.exe
fi

echo "=== Safe Mode logon started: $(date) ==="
if ! timeout 120 env -u DISPLAY "$WINE" cmd.exe /c exit 0 >/dev/null 2>&1; then
    gtk_greeter "Wine does not start in $WINEPREFIX"
fi
if [ -x /usr/local/sbin/wex-apply-regional ]; then
    /usr/local/sbin/wex-apply-regional --apply-x11 || echo "=== warning: could not reset keyboard layout for Safe Mode logon ==="
fi
# Not exec, so that the GTK greeter can still take over if the logon screen fails. LightDM stops the greeter with
# SIGTERM: pass it on to Wine and end, as the exec'd Wine does in a normal start.
"$WINE" explorer.exe "/desktop=Logon,${RES:-1024x768}" logonui.exe &
logon=$!
trap 'kill -TERM "$logon" 2>/dev/null; wait "$logon"; exit 0' TERM INT
wait "$logon"
status=$?
trap - TERM INT
if [ "$status" -ne 0 ]; then gtk_greeter "the logon screen ended with status $status"; fi
exit 0
