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
#   diag_busy_install   (part of diag_install) with the overlay mounted at $MNT: installs wex-test-busy-server.service, which
#                   records a wineserver that uses half a processor or more for a minute (wex-busy-server.py).
#   diag_busy_collect   (part of diag_collect; also for a test that passed) with the stopped overlay mounted: copies those
#                   records to $OUT/busy-server-*.txt, with the names of requests and functions, and says so.
# Needs: V (vmtest.py), TEST, OUT, PHASE, MNT, HERE, STATE.

DIAG_GUEST_DIR=usr/local/libexec/wex-tests

diag_busy_install() {
    local unit=$MNT/usr/lib/systemd/system
    install -D -m 755 "$HERE/wex-busy-server.py" "$MNT/$DIAG_GUEST_DIR/wex-busy-server.py" || return 1
    cat > "$unit/wex-test-busy-server.service" <<'EOF'
# installer/tests/test-diag.sh, test images only
[Unit]
Description=Test image: record what a wineserver does that keeps a processor busy

[Service]
ExecStart=/usr/bin/python3 -u /usr/local/libexec/wex-tests/wex-busy-server.py watch
Restart=on-failure
RestartSec=30

[Install]
WantedBy=multi-user.target
EOF
    mkdir -p "$MNT/etc/systemd/system/multi-user.target.wants" || return 1
    ln -sf /usr/lib/systemd/system/wex-test-busy-server.service \
        "$MNT/etc/systemd/system/multi-user.target.wants/wex-test-busy-server.service"
}

diag_busy_collect() {   # the stopped overlay is mounted at $MNT; a record is reported once, whatever the test's result
    local f to protocol=$HERE/../../wine/include/wine/server_protocol.h
    for f in "$MNT"/var/log/wex-test/busy-server-*.txt; do
        [ -f "$f" ] || continue
        to=$OUT/${f##*/}
        [ ! -e "$to" ] || continue
        python3 "$HERE/wex-busy-server.py" resolve "$f" "$MNT" "$protocol" > "$to" 2>/dev/null && [ -s "$to" ] || cp "$f" "$to"
        echo "  NOTE: a wineserver kept a processor busy ($(sed -n '3p' "$f")); what it did: $to"
    done
    return 0
}

diag_install() {
    local unit=$MNT/usr/lib/systemd/system src dir
    diag_busy_install || return 1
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
        line=$(sed -n 's/^ExecStart=//p' "$f" | sed -n 1p)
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
    rm -f "$OUT/$PHASE-session0-logs.txt"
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
    diag_busy_collect
    # session 0's own logs (wineboot, services.exe, one file per service), which are not in the journal (B108)
    for f in "$MNT"/var/log/wineexplorer/session0.log "$MNT"/var/log/wineexplorer/services/*.log; do
        [ -s "$f" ] || continue
        { echo "##### ${f#"$MNT"}"; tail -n 300 "$f"; } >> "$OUT/$PHASE-session0-logs.txt"
    done
    if [ -s "$OUT/$PHASE-session0-logs.txt" ]; then echo "  session 0's logs: $OUT/$PHASE-session0-logs.txt"; fi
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

# The boot menu that did not show by itself (startrec/menu-timeout, b1245a UEFI; B161 1167, B198 1180a): what the next start
# held, written to $OUT/menu-timeout-capture.txt only when the step fails (the passing path adds one silent copy of the
# firmware's variable store, menu_before, taken while the VM is off).
#   menu_before   VM off, just before the start: the variable store as the last start left it.
#   menu_capture  from the failing step, the VM running: the variable store now and before (UEFI), the serial
#                 transcript, and, once the serial console answers, the guest's own view: the ESP (mount options, the
#                 loader's files with their times), the EFI variables, vintner-bless and the journal lines of this boot
#                 and the one before (boot -1 is where the menu timeout was written and the bless ran).
menu_before() {
    [ -f "$STATE/efivars.fd" ] && cp -p "$STATE/efivars.fd" "$OUT/menu-efivars-before.fd" 2>/dev/null
    return 0
}

menu_capture() {
    local f="$OUT/menu-timeout-capture.txt" body
    {
        echo "##### menu-timeout capture, $(date '+%F %T'), firmware $FIRMWARE"
        if [ -f "$STATE/efivars.fd" ] && command -v virt-fw-vars >/dev/null 2>&1; then
            if [ -f "$OUT/menu-efivars-before.fd" ]; then
                echo "##### EFI variables (Loader*, Boot*) in the variable store before this start"
                virt-fw-vars -i "$OUT/menu-efivars-before.fd" -p -x 2>&1 | grep -iE -A2 'Loader|Boot|Timeout' | sed -n 1,80p
            fi
            echo "##### EFI variables (Loader*, Boot*) in the variable store now"
            virt-fw-vars -i "$STATE/efivars.fd" -p -x 2>&1 | grep -iE -A2 'Loader|Boot|Timeout' | sed -n 1,80p
        fi
        echo "##### the serial transcript (the firmware and the loader write nothing there unless a console is set): tail"
        tail -n 40 "$VMTEST_SERIAL_LOG" 2>/dev/null
    } > "$f" 2>&1
    if wait_serial 120; then
        body='date; uptime -s; echo; echo "## mounts of vfat"; findmnt -t vfat -o TARGET,SOURCE,OPTIONS;
esp=$(findmnt -n -o TARGET -t vfat | head -n 1); mnt=;
if [ -z "$esp" ]; then dev=$(lsblk -rno PATH,PARTTYPE | grep -i c12a7328 | cut -d" " -f1 | head -n 1); echo "ESP not mounted; device $dev, read-only copy at /run/menu-esp"; mkdir -p /run/menu-esp; mount -o ro "$dev" /run/menu-esp && esp=/run/menu-esp; mnt=1; fi;
echo; echo "## ESP $esp: files and times"; ls -l --time-style=full-iso "$esp" "$esp/loader" 2>&1; echo; echo "## loader.conf"; cat "$esp/loader/loader.conf" 2>&1;
echo; echo "## EFI variables"; for v in /sys/firmware/efi/efivars/Loader* /sys/firmware/efi/efivars/Boot*; do [ -e "$v" ] && { echo "$v: $(od -An -tx1 -v "$v" | tr -s " \n" " ")"; }; done;
[ -n "$mnt" ] && umount /run/menu-esp;
echo; echo "## boots"; journalctl --list-boots --no-pager 2>&1 | tail -n 4;
echo; echo "## vintner-bless"; systemctl status vintner-bless --no-pager -l 2>&1 | head -n 25; systemctl list-units "vintner*" --all --no-pager 2>&1 | head -n 12;
for b in -1 0; do echo; echo "## journal, boot $b: vintner, bless, Boot1, loader, vfat, ESP"; journalctl -b $b --no-pager -o short-monotonic 2>&1 | grep -iE "vintner|bless|boot1|loader|vfat|menu|efi" | tail -n 80; done'
        {
            echo
            echo "##### the guest, as root"
            as_root "sh -c '$body'" 120 2>&1
        } >> "$f" 2>&1 || true
    else
        echo "##### the serial console did not answer: no guest view (the disk's journal is saved by the phase's own failure path)" >> "$f"
    fi
    echo "  the boot menu's capture (variables, ESP, vintner-bless, journal): $f ($(wc -l < "$f") lines)"
}
