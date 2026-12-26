#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The Safe Mode test chain on an installed image, with the stages and both firmwares run side by side.
# Run as root in the VM test distro (WSL Debian; docs/TOOLING.md), from any checkout: the checkout's scripts/ and
# installer/ are copied first, so edits made while it runs do not reach it (bash reads a script as it goes).
#
#   run-chain.sh [-j LANES] [--fws "bios uefi"] [--iso FILE.iso] NAME [STAGE...]
#
#   NAME      the installed test disks are NAME-bios and NAME-uefi (VMTEST_DIR, default /var/tmp/vmtest-gpt)
#   --iso     install them first from FILE.iso (built with --unattended or not: the test's unattend.sif is put in),
#             both firmwares at once, through Vintner Boot (install-unattended.sh, check-vintner.py)
#   STAGE     defaults accounts classic rundialog popups shellrestart wayland startrec journal uwpxaml waylandrestart
#             shellkeys (the shell's keys over a Linux program, and Win+L; X11, then Wayland)
#             (all when none is named), or NAME=PHASE,PHASE
#             for other phases of safe-mode.sh; update: see WEX_CHAIN_UPDATE_FROM. Each stage on each firmware is one job on its own overlay
#             (NAME-STAGE-FW), so jobs do not share a disk. The overlays are forked from one provisioned baseline
#             per firmware (NAME-base-FW: the test accounts and the provisioning boot, once; WEX_CHAIN_BASELINE=0
#             provisions each overlay itself instead).
#   -j        jobs at once (default 3). Each VM has 4 GB and 2 CPUs; WSL's memory (15 GB on the test machine) is the
#             limit, not the CPUs.
#
# Environment passed on to safe-mode.sh: WEX_TEST_PROBES, WEX_TEST_WINE, WEX_SAFEMODE_FILES (default installed),
# WEX_TEST_XAML_ZIP (uwpxaml; scripts/lab/wex-batch.sh sets it from the host's component cache).
# WEX_CHAIN_UPDATE_FROM=OLD: the stage "update" (part of the default stages when this is set): the disks OLD-bios and
# OLD-uefi, installed from the last shipped image, get this image's packages twice (update-install.sh, which never
# writes OLD's disks), then the logons on the updated machine; and once while a user is logged on, with logons before
# any restart (update-in-use.sh). The packages come from --iso (packages-from-iso.sh), or from the folder
# WEX_CHAIN_UPDATE_DEBS. About 30 minutes for each firmware.
# Results: /var/tmp/wex-chain/NAME/ (one log per job, the failure screenshots, summary.txt); the exit status is 0
# when every job passed. A firmware whose install or baseline failed is left out, and the others' stages still run.
set -u
usage() { sed -n '7,26p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }

LANES=3
FWS="bios uefi"
ISO=
while [ $# -gt 0 ]; do
    case "$1" in
        -j) LANES=${2:?}; shift 2 ;;
        --fws) FWS=${2:?}; shift 2 ;;
        --iso) ISO=${2:?}; shift 2 ;;
        -h|--help) usage ;;
        -*) echo "unknown option $1"; usage ;;
        *) break ;;
    esac
done
NAME=${1:-}
[ -n "$NAME" ] || usage
[[ "$NAME" =~ ^[a-zA-Z0-9_-]+$ ]] || { echo "invalid NAME"; exit 2; }
shift
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
[[ "$LANES" =~ ^[1-9][0-9]*$ ]] || { echo "invalid -j"; exit 2; }

phases_of() {   # the safe-mode.sh phases of a stage; nothing for the defaults
    case "$1" in
        defaults) ;;
        accounts|classic|rundialog|popups|startrec|shellrestart|journal|uwpxaml) echo "$1" ;;
        update) echo safe normal waylandauto waylandsafe waylandcmd ;;   # the logons after the updates
        wayland) echo waylanddisplay waylandsafe waylandcmd ;;
        waylandrestart) echo waylandshellrestart ;;
        shellkeys) echo shellkeys waylandshellkeys ;;
        *=*) echo "${1#*=}" | tr ',' ' ' ;;
        *) return 1 ;;
    esac
}
stage_name() { echo "${1%%=*}"; }

STAGES=("$@")
NAMED=${#STAGES[@]}
# the longest first, so the short ones fill the lanes around it
[ ${#STAGES[@]} -gt 0 ] || STAGES=(defaults startrec shellkeys wayland classic accounts rundialog popups shellrestart journal uwpxaml waylandrestart)
[ "$NAMED" != 0 ] || [ -z "${WEX_CHAIN_UPDATE_FROM:-}" ] || STAGES=(update "${STAGES[@]}")
for s in "${STAGES[@]}"; do
    phases_of "$s" >/dev/null || { echo "unknown stage $s"; exit 2; }
done
UPDATE_FROM=${WEX_CHAIN_UPDATE_FROM:-}
if [[ " ${STAGES[*]} " == *" update "* ]]; then
    [[ "$UPDATE_FROM" =~ ^[a-zA-Z0-9_-]+$ ]] && [ "$UPDATE_FROM" != "$NAME" ] ||
        { echo "the stage update needs WEX_CHAIN_UPDATE_FROM, the NAME of the last shipped image's installed disks"; exit 2; }
    [ -n "${WEX_CHAIN_UPDATE_DEBS:-}${ISO}" ] || { echo "the stage update needs --iso or WEX_CHAIN_UPDATE_DEBS"; exit 2; }
fi

export VMTEST_DIR=${VMTEST_DIR:-/var/tmp/vmtest-gpt}
export WEX_SAFEMODE_FILES=${WEX_SAFEMODE_FILES:-installed}
# The screenshot checks crop a few hundred pixels with ImageMagick and read them with Tesseract; both start a thread per
# CPU for each call, so the jobs' screenshots took about 8 of the host's 16 CPUs (batch 1148) and starved the guests
# (their serial consoles stopped answering, KNOWN_BUGS B129). One thread each is as fast for images this small.
export MAGICK_THREAD_LIMIT=${MAGICK_THREAD_LIMIT:-1} OMP_THREAD_LIMIT=${OMP_THREAD_LIMIT:-1}
HERE=$(cd "$(dirname "$0")" && pwd)
CHECKOUT=$(cd "$HERE/../.." && pwd)
OUT=/var/tmp/wex-chain/$NAME
SRC=$OUT/src
if [ "${WEX_CHAIN_COPY:-}" != "$SRC" ]; then
    # Copy the checkout's tests, then run this script from the copy: bash reads a script as it runs, so an edit of
    # the checkout's run-chain.sh during a run broke it at its end (2026-11-14, the last jobs lost with it).
    mkdir -p "$OUT" "$VMTEST_DIR"
    if [ "$NAMED" = 0 ] || [ -n "$ISO" ]; then
        rm -f "$OUT"/*.log "$OUT"/*.png "$OUT"/*.rc "$OUT/summary.txt"
    else
        # a rerun of named stages under the chain's NAME keeps the other stages' logs (batch 1194 lost the whole
        # chain's logs to a rerun of one stage); only the named stages' own files go, and summary.txt grows
        for s in "${STAGES[@]}"; do
            for fw in $FWS; do rm -f "$OUT/$(stage_name "$s")-$fw".{log,rc} "$OUT/$(stage_name "$s")-$fw"-*.png; done
        done
        rm -f "$OUT"/baseline-*.log "$OUT"/baseline-*.rc
    fi
    rm -rf "$SRC" && mkdir -p "$SRC"
    tar -C "$CHECKOUT" --exclude='*.vdi' --exclude='*.iso' --exclude=installer/live-build/config/packages.chroot \
        --exclude=installer/test-evidence --exclude=__pycache__ -cf - scripts installer | tar -C "$SRC" -xf - || exit 1
    # the names of wineserver's requests, for the record of a busy one (wex-busy-server.py)
    [ ! -f "$CHECKOUT/wine/include/wine/server_protocol.h" ] ||
        install -D -m 644 "$CHECKOUT/wine/include/wine/server_protocol.h" "$SRC/wine/include/wine/server_protocol.h" || exit 1
    [ -f "$SRC/installer/tests/safe-mode.sh" ] || { echo "no copy of the tests"; exit 1; }
    ARGS=(-j "$LANES" --fws "$FWS")
    [ -n "$ISO" ] && ARGS+=(--iso "$ISO")
    WEX_CHAIN_COPY=$SRC exec bash "$SRC/installer/tests/run-chain.sh" "${ARGS[@]}" "$NAME" "${STAGES[@]}"
fi

total=$(awk '/^MemTotal:/ { print int($2 / 1048576) }' /proc/meminfo)
if [ $((LANES * 4 + 2)) -gt "$total" ]; then
    echo "warning: $LANES VMs of 4 GB at once on ${total} GB; consider -j $(( (total - 2) / 4 ))"
fi

log() { echo "$(date +%T) $*" | tee -a "$OUT/summary.txt"; }
overall=0
start_all=$(date +%s)

if [ -n "$ISO" ]; then   # the installs, both firmwares at once
    [ -f "$ISO" ] || { echo "no $ISO"; exit 2; }
    W=$OUT/iso
    mkdir -p "$W"
    sed 's|^; TargetDisk = /dev/sda .*$|TargetDisk = /dev/vda|' "$SRC/installer/setupinfs/unattend.sif.example" \
        > "$W/unattend-test.sif"
    rm -f "$W/unattended.iso"
    python3 "$SRC/installer/tests/prepare-unattended-iso.py" "$ISO" "$W/unattend-test.sif" "$W/unattended.iso" \
        > "$OUT/prepare-iso.log" 2>&1 || { log "FAIL: the unattended ISO (prepare-iso.log)"; exit 1; }
    log "install $NAME on $FWS"
    pids=()
    for fw in $FWS; do
        ( WEX_TEST_LOADER=vintner WEX_TEST_FIRMWARE=$fw bash "$SRC/installer/tests/install-unattended.sh" \
              "$W/unattended.iso" "$NAME-$fw" > "$OUT/install-$fw.log" 2>&1
          echo $? > "$OUT/install-$fw.rc" ) &
        pids+=($!)
        sleep 30   # the two setups' first minutes (the ISO read) apart
    done
    wait "${pids[@]}"
    rm -rf "$W"
    # A firmware whose install failed is left out; the stages still run on the other one (an install failure on BIOS
    # cost the UEFI results too, review 2026-11-23 #5). The overall result stays a failure.
    installed=
    for fw in $FWS; do
        if [ "$(cat "$OUT/install-$fw.rc" 2>/dev/null)" = 0 ] && grep -q '^PASS: zero-input install' "$OUT/install-$fw.log"; then
            log "PASS install $fw"
            installed="$installed $fw"
        else
            log "FAIL install $fw: $(grep -m1 '^FAIL' "$OUT/install-$fw.log")"
            overall=1
        fi
    done
    FWS=${installed# }
    [ -n "$FWS" ] || { log "no firmware installed; no stages run"; exit 1; }
    [ "$overall" = 0 ] || log "stages only on $FWS"
fi

if [ -n "$UPDATE_FROM" ] && [[ " ${STAGES[*]} " == *" update "* ]] && [ -z "${WEX_CHAIN_UPDATE_DEBS:-}" ]; then
    rm -rf "$OUT/debs"
    if bash "$SRC/installer/tests/packages-from-iso.sh" "$ISO" "$OUT/debs" > "$OUT/packages.log" 2>&1; then
        log "PASS the packages of $(basename "$ISO") for the update"
    else
        log "FAIL the packages of $(basename "$ISO") for the update: $(grep -m1 '^FAIL\|^no ' "$OUT/packages.log")"   # the stage fails
    fi
fi

present=
for fw in $FWS; do
    if [ -f "$VMTEST_DIR/$NAME-$fw/disk.qcow2" ]; then
        present="$present $fw"
    else
        log "FAIL: no installed disk $NAME-$fw"
        overall=1
    fi
done
FWS=${present# }
[ -n "$FWS" ] || exit 1
for fw in $FWS; do   # nothing else in the chain shows it when the launcher has not got its rights (BXSRV-25)
    r=$(bash "$SRC/installer/tests/check-launcher.sh" "$NAME-$fw" 2>&1) && log "PASS $r" || { log "FAIL launcher $fw: $r"; overall=1; }
done

# One provisioned baseline per firmware (review 2026-11-23, "Needs a decision" #2): the overlay, the test accounts
# and prefixes and the provisioning boot once (NAME-base-FW, safe-mode.sh WEX_SAFEMODE_BASELINE=make), and every
# stage's overlay forked from it, instead of twelve provisioning boots. The cold provisioning is still run, and
# checked, once per firmware; the stages start from the disk it left (Vintner Boot's counts and generation as after
# a provisioning boot of their own). WEX_CHAIN_BASELINE=0: each stage provisions its own overlay, as before.
BASELINE=${WEX_CHAIN_BASELINE:-1}
[ "${STAGES[*]}" != update ] || BASELINE=0   # the updated machine is another one
if [ "$BASELINE" = 1 ]; then
    log "provisioned baselines on $FWS"
    for fw in $FWS; do
        while [ "$(jobs -rp | wc -l)" -ge "$LANES" ]; do wait -n; done
        ( t0=$(date +%s)
          WEX_TEST_FIRMWARE=$fw WEX_SAFEMODE_BASELINE=make bash "$SRC/installer/tests/safe-mode.sh" "$NAME-$fw" \
              "$NAME-base-$fw" > "$OUT/baseline-$fw.log" 2>&1
          echo "$? $(( ($(date +%s) - t0) / 60 ))" > "$OUT/baseline-$fw.rc" ) &
        sleep 20   # the two provisioning boots' starts apart
    done
    wait
    based=
    for fw in $FWS; do
        read -r rc minutes < "$OUT/baseline-$fw.rc" 2>/dev/null || { rc=x minutes='?'; }
        if [ "$rc" = 0 ]; then
            log "PASS baseline $fw ($minutes min)"
            based="$based $fw"
        else
            log "FAIL baseline $fw ($minutes min): $(grep '^FAIL' "$OUT/baseline-$fw.log" | head -n 2 | tr '\n' ' ')"
            for f in "$VMTEST_DIR/$NAME-base-$fw"/safe-mode/provision-fail.png; do
                [ -f "$f" ] && cp "$f" "$OUT/baseline-$fw-provision-fail.png"
            done
            overall=1
        fi
    done
    FWS=${based# }
    [ -n "$FWS" ] || { log "no baseline; no stages run"; exit 1; }
fi

run_update() {   # run_update FW: the last shipped image's machine gets this image's packages, then the logons
    local fw=$1 debs=${WEX_CHAIN_UPDATE_DEBS:-$OUT/debs} in_use=0
    [ -f "$VMTEST_DIR/$UPDATE_FROM-$fw/disk.qcow2" ] ||
        { echo "FAIL: no installed disk $UPDATE_FROM-$fw (run-chain.sh --iso its image $UPDATE_FROM defaults makes it)"; return 1; }
    # its result counts at the end: the other update is looked at in any case
    WEX_TEST_FIRMWARE=$fw bash "$SRC/installer/tests/update-in-use.sh" --debs "$debs" "$UPDATE_FROM-$fw" "$NAME-inuse-$fw" || in_use=1
    WEX_TEST_FIRMWARE=$fw bash "$SRC/installer/tests/update-install.sh" --times 2 --user --logs --debs "$debs" \
        "$UPDATE_FROM-$fw" "$NAME-updated-$fw" || return 1
    # shellcheck disable=SC2046   # the phases are words
    WEX_TEST_FIRMWARE=$fw WEX_SAFEMODE_BASELINE='' bash "$SRC/installer/tests/safe-mode.sh" "$NAME-updated-$fw" \
        "$NAME-update-$fw" $(phases_of update) && [ "$in_use" = 0 ]
}
run_job() {   # run_job STAGE FW
    local stage=$1 fw=$2 name test rc t0 source=$NAME-$fw mode=
    name=$(stage_name "$stage")
    test=$NAME-$name-$fw
    if [ "$BASELINE" = 1 ]; then source=$NAME-base-$fw mode=use; fi
    t0=$(date +%s)
    if [ "$stage" = update ]; then
        run_update "$fw" > "$OUT/$name-$fw.log" 2>&1
    else
        # shellcheck disable=SC2046   # the phases are words
        WEX_TEST_FIRMWARE=$fw WEX_SAFEMODE_BASELINE=$mode bash "$SRC/installer/tests/safe-mode.sh" "$source" "$test" \
            $(phases_of "$stage") > "$OUT/$name-$fw.log" 2>&1
    fi
    rc=$?
    for f in "$VMTEST_DIR/$test"/safe-mode/*-fail.png; do
        [ -f "$f" ] && cp "$f" "$OUT/$name-$fw-$(basename "$f")"
    done
    if [ "$rc" != 0 ]; then   # and what the guest said: its journal of the failed boot, the serial console's record
        for f in "$VMTEST_DIR/$test"/safe-mode/*-journal.txt "$VMTEST_DIR/$test"/safe-mode/serial-transcript.log; do
            [ -f "$f" ] && cp "$f" "$OUT/$name-$fw-$(basename "$f")"
        done
    fi

    if [ "$stage" = update ]; then   # and of the update in use
        for f in "$VMTEST_DIR/$NAME-inuse-$fw"/in-use/*-fail.png "$VMTEST_DIR/$NAME-inuse-$fw"/in-use/journal.txt; do
            [ -f "$f" ] && cp "$f" "$OUT/$name-$fw-in-use-$(basename "$f")"
        done
    fi
    for f in "$VMTEST_DIR/$test"/safe-mode/*-stuck-state*.txt; do   # B93: the guest's state when a phase failed
        [ -f "$f" ] && cp "$f" "$OUT/$name-$fw-$(basename "$f")"
    done
    echo "$rc $(( ($(date +%s) - t0) / 60 ))" > "$OUT/$name-$fw.rc"
    # WSL keeps the page cache (the job's disk reads) from Windows until it is dropped; clean pages only
    sync
    echo 1 > /proc/sys/vm/drop_caches
}

log "stages on $FWS, $LANES at once: ${STAGES[*]}"
for stage in "${STAGES[@]}"; do
    for fw in $FWS; do
        while [ "$(jobs -rp | wc -l)" -ge "$LANES" ]; do wait -n; done
        log "start $(stage_name "$stage") $fw"
        run_job "$stage" "$fw" &
        # QEMU starts (and, without baselines, the overlays' provisioning boots) apart
        if [ "$BASELINE" = 1 ]; then sleep 5; else sleep 20; fi
    done
done
wait

for stage in "${STAGES[@]}"; do
    name=$(stage_name "$stage")
    for fw in $FWS; do
        read -r rc minutes < "$OUT/$name-$fw.rc" 2>/dev/null || { rc=x minutes='?'; }
        if [ "$rc" = 0 ]; then
            log "PASS $name $fw ($minutes min)"
        else
            log "FAIL $name $fw ($minutes min): $(grep '^FAIL\|^not ok' "$OUT/$name-$fw.log" | head -n 3 | cut -c1-300 | tr '\n' ' ')"
            overall=1
        fi
    done
done
log "done in $(( ($(date +%s) - start_all) / 60 )) min, overall=$overall; logs in $OUT"
rm -rf "$SRC"
exit "$overall"
