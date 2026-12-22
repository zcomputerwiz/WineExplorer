#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# U1.1 on Wine: the MSVC-built UWP view probe, registered in a fresh prefix and activated by its application user model
# ids through the U1.0 launcher, for both architectures; the unpackaged control run directly.
#
#   run-wine-lifecycle.sh WINE_BUILD_DIR U1_0_DIR U1_1_DIR RESULTS_DIR
#
# U1_0_DIR holds register-wine.py and x64/ x86/ with launcher.exe; U1_1_DIR holds AppxManifest.xml, expected-*.txt
# and x64/ x86/ with view.exe. RESULTS_DIR must not exist; each architecture gets its own fresh prefix.
# The probe writes %LOCALAPPDATA%\view-MODE.txt; its PASS and FAIL lines are compared, sorted, with expected-MODE.txt.
set -euo pipefail
build=$(readlink -f "$1")
u10=$(readlink -f "$2")
u11=$(readlink -f "$3")
results=$4
test -x "$build/wine" && test -x "$build/server/wineserver"
test ! -e /etc/wineexplorer
# the resources mode reads the package's resources.pri: without it every one of its checks fails with 0x80070002
if [ ! -f "$u11/payload/resources.pri" ]; then
    echo "run-wine-lifecycle.sh: no $u11/payload/resources.pri (copy build/payload, which package.ps1 makes, to U1_1_DIR/payload)" >&2
    exit 2
fi
for arch in x64 x86; do
    if [ ! -f "$u11/$arch/view.exe" ] || [ ! -f "$u10/$arch/launcher.exe" ]; then
        echo "run-wine-lifecycle.sh: no $u11/$arch/view.exe or $u10/$arch/launcher.exe" >&2
        exit 2
    fi
done
mkdir -- "$results"
results=$(readlink -f "$results")
register="$u10/register-wine.py"
export WINESERVER="$build/server/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
key='HKCU\Software\WineExplorer\Shell'
overall=0

note() { printf '%s\n' "$*" | tee -a "$results/summary.txt"; }
wine_run() { local log=$1; shift; timeout --kill-after=10s 180s "$build/wine" "$@" > "$log" 2>&1; }
checks() { tr -d '\r' < "$1" | grep -E '^(PASS|FAIL) ' | LC_ALL=C sort; }
expected() { tr -d '\r' < "$1" | grep -v -e '^#' -e '^$' | LC_ALL=C sort; }

for arch in x64 x86; do
    out="$results/$arch"
    mkdir -- "$out"
    export WINEPREFIX="$out/prefix"
    mkdir -- "$WINEPREFIX"
    if ! wine_run "$out/wineboot.log" wineboot -i; then note "$arch FAIL wineboot"; overall=1; continue; fi
    appdata="$WINEPREFIX/drive_c/users/$USER/AppData/Local"
    mkdir -p "$appdata" "$WINEPREFIX/drive_c/u1out"
    wine_run "$out/reg.log" reg add "$key" /v UwpCompatibility /t REG_DWORD /d 1 /f

    # the unpackaged control (Windows ends such a process with a fast fail, so it is only run here)
    status=0
    wine_run "$out/unpackaged.log" "$u11/$arch/view.exe" unpackaged 'C:\u1out\unpackaged.txt' none || status=$?
    checks "$WINEPREFIX/drive_c/u1out/unpackaged.txt" > "$out/unpackaged-checks.txt" || true
    expected "$u11/expected-unpackaged.txt" > "$out/expected-unpackaged.txt"
    if [ "$status" = 0 ] && diff -u "$out/expected-unpackaged.txt" "$out/unpackaged-checks.txt" > "$out/unpackaged.diff"; then
        note "$arch PASS unpackaged control ($(tr -d '\r' < "$WINEPREFIX/drive_c/u1out/unpackaged.txt" | grep HRESULT))"
    else
        note "$arch FAIL unpackaged control (exit $status)"; overall=1
    fi

    # the packaged applications
    python3 "$register" stage lifecycle "$arch" "$u11/$arch" "$out/stage" --name WineExplorer.U1View --manifest "$u11/AppxManifest.xml" --payload "$u11/payload"
    names=$(python3 "$register" register "$WINEPREFIX" "$out/stage")
    IFS=$'\t' read -r full family root <<< "$names"
    for spec in View:positive ViewReturn:return ViewSta:sta ViewPkgapi:pkgapi; do
        app=${spec%%:*}; mode=${spec#*:}
        file="$appdata/view-$mode.txt"
        rm -f "$file"
        status=0
        wine_run "$out/$mode.log" "$u10/$arch/launcher.exe" "$family!$app" "$mode" unused "$full" || status=$?
        if [ ! -f "$file" ]; then note "$arch FAIL $mode (no output, launcher exit $status)"; overall=1; continue; fi
        cp "$file" "$out/$mode.txt"
        checks "$out/$mode.txt" > "$out/$mode-checks.txt" || true
        expected "$u11/expected-$mode.txt" > "$out/expected-$mode.txt"
        if diff -u "$out/expected-$mode.txt" "$out/$mode-checks.txt" > "$out/$mode.diff"; then
            note "$arch PASS $mode (all $(wc -l < "$out/expected-$mode.txt") checks, launcher exit $status)"
        else
            note "$arch FAIL $mode (launcher exit $status)"; head -30 "$out/$mode.diff" >> "$results/summary.txt"; overall=1
        fi
        grep -E '^(INFO|TRACE)' "$out/$mode.txt" | tr -d '\r' | sed "s/^/$arch $mode /" >> "$results/observations.txt" || true
    done
    # application data: the package's folders and settings; two runs in one installation (the second sees the first)
    for run in 1 2; do
        mode=appdata; file="$appdata/view-$mode.txt"; rm -f "$file"
        status=0
        wine_run "$out/$mode-$run.log" "$u10/$arch/launcher.exe" "$family!ViewAppdata" "$mode" unused "$full" || status=$?
        for i in $(seq 1 30); do grep -q '^Uninitialize' "$file" 2>/dev/null && break; sleep 1; done
        if [ ! -f "$file" ]; then note "$arch FAIL $mode run $run (no output, launcher exit $status)"; overall=1; continue; fi
        cp "$file" "$out/$mode-$run.txt"
        checks "$out/$mode-$run.txt" > "$out/$mode-$run-checks.txt" || true
        expected "$u11/expected-$mode-$run.txt" > "$out/expected-$mode-$run.txt"
        if diff -u "$out/expected-$mode-$run.txt" "$out/$mode-$run-checks.txt" > "$out/$mode-$run.diff"; then
            note "$arch PASS $mode run $run (all $(wc -l < "$out/expected-$mode-$run.txt") checks)"
        else
            note "$arch FAIL $mode run $run"; head -30 "$out/$mode-$run.diff" >> "$results/summary.txt"; overall=1
        fi
        grep -E '^INFO' "$out/$mode-$run.txt" | tr -d '\r' | sed "s/^/$arch $mode-$run /" >> "$results/observations.txt" || true
    done

    # storage: StorageFolder, StorageFile, FileIO and PathIO in the LocalState folder of the package
    mode=storage; file="$appdata/view-$mode.txt"; rm -f "$file"
    status=0
    wine_run "$out/$mode.log" "$u10/$arch/launcher.exe" "$family!ViewStorage" "$mode" unused "$full" || status=$?
    for i in $(seq 1 30); do grep -q '^Uninitialize' "$file" 2>/dev/null && break; sleep 1; done
    if [ ! -f "$file" ]; then
        note "$arch FAIL $mode (no output, launcher exit $status)"; overall=1
    else
        cp "$file" "$out/$mode.txt"
        checks "$out/$mode.txt" > "$out/$mode-checks.txt" || true
        expected "$u11/expected-$mode.txt" > "$out/expected-$mode.txt"
        if diff -u "$out/expected-$mode.txt" "$out/$mode-checks.txt" > "$out/$mode.diff"; then
            note "$arch PASS $mode (all $(wc -l < "$out/expected-$mode.txt") checks)"
        else
            note "$arch FAIL $mode"; head -40 "$out/$mode.diff" >> "$results/summary.txt"; overall=1
        fi
        grep -E '^INFO' "$out/$mode.txt" | tr -d '\r' | sed "s/^/$arch $mode /" >> "$results/observations.txt" || true
    fi

    # package resources: ResourceLoader and ResourceManager over the resources.pri of the package
    mode=resources; file="$appdata/view-$mode.txt"; rm -f "$file"
    status=0
    wine_run "$out/$mode.log" "$u10/$arch/launcher.exe" "$family!ViewResources" "$mode" unused "$full" || status=$?
    for i in $(seq 1 30); do grep -q '^Uninitialize' "$file" 2>/dev/null && break; sleep 1; done
    if [ ! -f "$file" ]; then
        note "$arch FAIL $mode (no output, launcher exit $status)"; overall=1
    else
        cp "$file" "$out/$mode.txt"
        checks "$out/$mode.txt" > "$out/$mode-checks.txt" || true
        expected "$u11/expected-$mode.txt" > "$out/expected-$mode.txt"
        if diff -u "$out/expected-$mode.txt" "$out/$mode-checks.txt" > "$out/$mode.diff"; then
            note "$arch PASS $mode (all $(wc -l < "$out/expected-$mode.txt") checks)"
        else
            note "$arch FAIL $mode"; head -40 "$out/$mode.diff" >> "$results/summary.txt"; overall=1
        fi
        grep -E '^INFO' "$out/$mode.txt" | tr -d '\r' | sed "s/^/$arch $mode /" >> "$results/observations.txt" || true
    fi

    # settings shared by two processes of the package: A writes and waits, B writes, A writes again, a third reads
    rm -f "$appdata"/view-settings*.txt
    waitline() { local i; for i in $(seq 1 "$3"); do grep -q "^$2" "$1" 2>/dev/null && return 0; sleep 1; done; return 1; }
    # A's launcher is not waited for: on Windows it returns only when A's wait is over, and B must run meanwhile
    wine_run "$out/settingsa.log" "$u10/$arch/launcher.exe" "$family!ViewSettingsA" settingsa unused "$full" &
    first=$!
    if waitline "$appdata/view-settingsa.txt" WAITING 30; then
        wine_run "$out/settingsb.log" "$u10/$arch/launcher.exe" "$family!ViewSettingsB" settingsb unused "$full" || true
        waitline "$appdata/view-settingsb.txt" Uninitialize 30 || true
    fi
    waitline "$appdata/view-settingsa.txt" Uninitialize 45 || true
    wait $first || true
    wine_run "$out/settingsread.log" "$u10/$arch/launcher.exe" "$family!ViewSettingsRead" settingsread unused "$full" || true
    waitline "$appdata/view-settingsread.txt" Uninitialize 30 || true
    # the stress row: W1 waits for W2's marker, both write 1000 values from a common start time (W1 also removes 200
    # that W2 wrote before it), a third process counts
    wine_run "$out/settingsw1.log" "$u10/$arch/launcher.exe" "$family!ViewSettingsW1" settingsw1 unused "$full" &
    first=$!
    if waitline "$appdata/view-settingsw1.txt" WAITING 60; then
        wine_run "$out/settingsw2.log" "$u10/$arch/launcher.exe" "$family!ViewSettingsW2" settingsw2 unused "$full" || true
        waitline "$appdata/view-settingsw2.txt" Uninitialize 120 || true
    fi
    waitline "$appdata/view-settingsw1.txt" Uninitialize 120 || true
    wait $first || true
    wine_run "$out/settingscount.log" "$u10/$arch/launcher.exe" "$family!ViewSettingsCount" settingscount unused "$full" || true
    waitline "$appdata/view-settingscount.txt" Uninitialize 60 || true
    for mode in settingsa settingsb settingsread settingsw1 settingsw2 settingscount; do
        file="$appdata/view-$mode.txt"
        if [ ! -f "$file" ]; then note "$arch FAIL $mode (no output)"; overall=1; continue; fi
        cp "$file" "$out/$mode.txt"
        checks "$out/$mode.txt" > "$out/$mode-checks.txt" || true
        expected "$u11/expected-$mode.txt" > "$out/expected-$mode.txt"
        if grep -q '^Uninitialize' "$out/$mode.txt" && diff -u "$out/expected-$mode.txt" "$out/$mode-checks.txt" > "$out/$mode.diff"; then
            note "$arch PASS $mode (all $(wc -l < "$out/expected-$mode.txt") checks)"
        else
            note "$arch FAIL $mode"; head -20 "$out/$mode.diff" >> "$results/summary.txt"; overall=1
        fi
        grep -E '^INFO' "$out/$mode.txt" | tr -d '\r' | sed "s/^/$arch $mode /" >> "$results/observations.txt" || true
    done

    # presentation and input: the probe presents frames to its CoreWindow and records what arrives while inject.exe
    # moves the mouse, clicks, turns the wheel and types; suspend: suspend.exe minimizes the window and restores it
    # (needs the display: PRESENT=1, run under xvfb-run)
    for spec in present:inject:ViewPresent suspend:suspend:ViewSuspend; do
        [ -n "${PRESENT:-}" ] || break
        mode=${spec%%:*}; helper=${spec#*:}; helper=${helper%%:*}; app=${spec##*:}
        file="$appdata/view-$mode.txt"; rm -f "$file"
        gcc=x86_64-w64-mingw32-gcc; [ "$arch" = x86 ] && gcc=i686-w64-mingw32-gcc
        "$gcc" -O2 -Wall -o "$out/$helper.exe" "$u11/$helper.c"
        wine_run "$out/$helper.log" "$out/$helper.exe" &
        injector=$!
        status=0
        wine_run "$out/$mode.log" "$u10/$arch/launcher.exe" "$family!$app" "$mode" unused "$full" || status=$?
        for i in $(seq 1 90); do
            grep -q -E 'Closed|WATCHDOG' "$file" 2>/dev/null && break
            sleep 1
        done
        wait "$injector" || true
        if [ ! -f "$file" ]; then note "$arch FAIL $mode (no output, launcher exit $status)"; overall=1
        else
            cp "$file" "$out/$mode.txt"
            checks "$out/$mode.txt" > "$out/$mode-checks.txt" || true
            expected "$u11/expected-$mode.txt" > "$out/expected-$mode.txt"
            # a Wine without OpenGL or Vulkan has no 3D device: the swap chain and pixel check are then skipped
            if ! grep -q 'HRESULT D3D11CreateDevice 0x00000000' "$out/$mode.txt"; then
                grep -v back_buffer_holds_the_cleared_colour "$out/expected-$mode.txt" > "$out/expected.tmp"
                mv "$out/expected.tmp" "$out/expected-$mode.txt"
                note "$arch note: no 3D device, the swap chain is not tested"
            fi
            if diff -u "$out/expected-$mode.txt" "$out/$mode-checks.txt" > "$out/$mode.diff"; then
                note "$arch PASS $mode (all $(wc -l < "$out/expected-$mode.txt") checks)"
            else
                note "$arch FAIL $mode"; head -30 "$out/$mode.diff" >> "$results/summary.txt"; overall=1
            fi
            grep -E '^(INFO|TRACE|HRESULT)' "$out/$mode.txt" | tr -d '\r' | sed "s/^/$arch $mode /" >> "$results/observations.txt" || true
        fi
    done
    python3 "$register" unregister "$WINEPREFIX" "$full"

    killed=0; waited=0
    timeout --kill-after=5s 30s "$WINESERVER" -k > /dev/null 2>&1 || killed=$?
    timeout --kill-after=5s 30s "$WINESERVER" -w > /dev/null 2>&1 || waited=$?
    note "$arch cleanup kill=$killed wait=$waited"
    if (( (killed != 0 && killed != 1) || waited != 0 )); then overall=1; fi
done
note "overall=$overall"
exit "$overall"
