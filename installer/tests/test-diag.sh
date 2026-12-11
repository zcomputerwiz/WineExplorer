# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# Sourced by VM test scripts (safe-mode.sh). Diagnostics for a guest that stops part-way (B93: LightDM starts
# Xorg and never opens the logon, with nothing in the journal):
#   diag_install    with the overlay mounted at $MNT (attach rw): installs wex-test-stuck-dump.service (the guest
#                   writes its state when Alt+SysRq+W is pressed; needs no login and no D-Bus) and debug logging for
#                   LightDM, accounts-daemon and systemd-logind. Test images only.
#   diag_capture    from fail(), while the VM still runs: presses Alt+SysRq+W, saves what the guest sends on the
#                   serial port meanwhile to $OUT/$PHASE-stuck-state-serial.txt.
#   diag_collect    with the stopped overlay mounted: copies the guest's own copy to $OUT/$PHASE-stuck-state.txt
#                   and says where it is.
# Needs: V (vmtest.py), TEST, OUT, PHASE, MNT, HERE, STATE.

DIAG_GUEST_DIR=usr/local/libexec/wex-tests

diag_install() {
    local unit=$MNT/usr/lib/systemd/system src dir
    install -D -m 755 "$HERE/wex-stuck-dump.py" "$MNT/$DIAG_GUEST_DIR/wex-stuck-dump.py" || return 1
    printf '%s\n' '# installer/tests/test-diag.sh' 'kernel.sysrq = 1' > "$MNT/etc/sysctl.d/90-wex-test-sysrq.conf" || return 1
    cat > "$unit/wex-test-stuck-dump.service" <<'EOF'
# installer/tests/test-diag.sh, test images only
[Unit]
Description=Test image: write the system state to the disk and the serial port on Alt+SysRq+W
DefaultDependencies=no
After=systemd-journald.socket
Before=sysinit.target

[Service]
ExecStart=/usr/local/libexec/wex-tests/wex-stuck-dump.py
Restart=always
RestartSec=1
OOMScoreAdjust=-900

[Install]
WantedBy=sysinit.target
EOF
    mkdir -p "$MNT/etc/systemd/system/sysinit.target.wants" || return 1
    ln -sf /usr/lib/systemd/system/wex-test-stuck-dump.service \
        "$MNT/etc/systemd/system/sysinit.target.wants/wex-test-stuck-dump.service" || return 1
    # LightDM with -d: its log (and the journal) name what it waits on. The command is the unit's own, with the flag.
    for src in lightdm accounts-daemon; do
        local line f=
        for f in "$unit/$src.service" "$MNT/lib/systemd/system/$src.service"; do [ -f "$f" ] && break || f=; done
        [ -n "$f" ] || continue
        line=$(sed -n 's/^ExecStart=//p' "$f" | head -n 1)
        [ -n "$line" ] || continue
        case "$src" in
            lightdm) line="$line -d" ;;
            accounts-daemon) line="$line --debug" ;;
        esac
        dir=$unit/$src.service.d
        mkdir -p "$dir" || return 1
        printf '%s\n' '# installer/tests/test-diag.sh, test images only' '[Service]' 'ExecStart=' "ExecStart=$line" \
            > "$dir/wex-test-debug.conf" || return 1
    done
    # B268: is plymouthd still alive when LightDM starts? One line in /var/log/wex-test/plymouth-at-lightdm.txt (and in
    # the journal): the pid, or "none", and the VT the kernel says is active.
    dir=$unit/lightdm.service.d
    mkdir -p "$dir" || return 1
    printf '%s\n' '# installer/tests/test-diag.sh, test images only' '[Service]' \
        "ExecStartPre=-/bin/sh -c 'mkdir -p /var/log/wex-test; echo \"uptime \$(cut -d. -f1 /proc/uptime) plymouthd: \$(pidof plymouthd || echo none), active VT \$(cat /sys/class/tty/tty0/active)\" | tee -a /var/log/wex-test/plymouth-at-lightdm.txt'" \
        > "$dir/wex-test-plymouth.conf" || return 1
    mkdir -p "$unit/systemd-logind.service.d" || return 1
    printf '%s\n' '# installer/tests/test-diag.sh, test images only' '[Service]' 'Environment=SYSTEMD_LOG_LEVEL=debug' \
        > "$unit/systemd-logind.service.d/wex-test-debug.conf" || return 1
}

diag_capture() {   # the VM runs
    local listen_pid
    "${V[@]}" listen "$TEST" 50 > "$OUT/$PHASE-stuck-state-serial.txt" 2>&1 &
    listen_pid=$!
    sleep 1
    "${V[@]}" key "$TEST" alt-sysrq-w >/dev/null 2>&1 || true
    wait "$listen_pid" 2>/dev/null || true
    if grep -q 'WEX-STUCK-STATE END' "$OUT/$PHASE-stuck-state-serial.txt" 2>/dev/null; then
        echo "  the guest's state (units, bus, blocked tasks), read on the serial port: $OUT/$PHASE-stuck-state-serial.txt"
    fi
}

diag_collect() {   # the stopped overlay is mounted at $MNT
    local f n=0
    : > "$OUT/$PHASE-stuck-state.txt"
    for f in "$MNT"/var/log/wex-test/stuck-state-*.txt; do
        [ -f "$f" ] || continue
        n=$((n + 1))
        { echo "##### $f"; cat "$f"; } >> "$OUT/$PHASE-stuck-state.txt"
    done
    if [ "$n" -gt 0 ]; then
        echo "  the guest's state when it stopped (units, bus, blocked tasks): $OUT/$PHASE-stuck-state.txt ($n dump)"
    else
        rm -f "$OUT/$PHASE-stuck-state.txt"
        echo "  no state dump on the guest's disk (the dump service did not run or did not finish)"
    fi
}

diag_clean() {   # the overlay is mounted read-write: forget the dumps, so that the next phase's failure shows its own
    rm -rf "$MNT"/var/log/wex-test
}

# For scripts that fail on the spot (session0.sh, elevation.sh): the capture, the stop and the disk copy in one call.
# Needs running, attach (ro) and detach, and STATE.
diag_on_fail() {
    running "$STATE/disk.qcow2" || return 0
    PHASE=${DIAG_NAME:-fail}
    mkdir -p "$OUT"
    diag_capture
    "${V[@]}" key "$TEST" alt-sysrq-s >/dev/null 2>&1; sleep 3
    "${V[@]}" stop "$TEST" >/dev/null 2>&1; sleep 3
    if attach ro >/dev/null 2>&1; then diag_collect; detach; fi
}
