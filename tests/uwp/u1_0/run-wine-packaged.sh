#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# U1.0 packaged run on Wine: the unchanged MSVC-built fixture, registered in a fresh prefix and activated by
# its application user model id through launcher.exe (IApplicationActivationManager), for both architectures.
#
#   run-wine-packaged.sh WINE_BUILD_DIR FIXTURE_DIR RESULTS_DIR
#
# FIXTURE_DIR holds this directory's scripts and x64/ and x86/ with probe.exe, component.dll and launcher.exe.
# RESULTS_DIR must not exist. Each architecture gets its own fresh prefix under it; only that prefix's
# wineserver is stopped.
# A screen of its own, never the one of the shell that starts this: all WSL distributions see each other's X servers, and a
# window of this test in the middle of another test's screen makes that one fail.
if [ -z "${WEX_OWN_DISPLAY:-}" ]; then
  exec env -u WAYLAND_DISPLAY WEX_OWN_DISPLAY=1 xvfb-run -a -s '-screen 0 1280x800x24' bash "$0" "$@"
fi
set -euo pipefail
build=$(readlink -f "$1")
fixture=$(readlink -f "$2")
results=$3
test -x "$build/wine" && test -x "$build/server/wineserver"
test ! -e /etc/wineexplorer
mkdir -- "$results"
results=$(readlink -f "$results")
register="$fixture/register-wine.py"
export WINESERVER="$build/server/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
key='HKCU\Software\WineExplorer\Shell'
overall=0

note() { printf '%s\n' "$*" | tee -a "$results/summary.txt"; }

wine_run() {  # wine_run LOG command...: bounded, returns the exit code
    local log=$1; shift
    local status=0
    timeout --kill-after=10s 120s "$build/wine" "$@" > "$log" 2>&1 || status=$?
    return "$status"
}

stop_server() {
    local killed=0 waited=0
    timeout --kill-after=5s 30s "$WINESERVER" -k > /dev/null 2>&1 || killed=$?
    timeout --kill-after=5s 30s "$WINESERVER" -w > /dev/null 2>&1 || waited=$?
    note "$1 cleanup kill=$killed wait=$waited"
    if (( (killed != 0 && killed != 1) || waited != 0 )); then overall=1; fi
}

for arch in x64 x86; do
    out="$results/$arch"
    mkdir -- "$out"
    export WINEPREFIX="$out/prefix"
    mkdir -- "$WINEPREFIX"
    trap 'stop_server "$arch (interrupted)"' EXIT
    if ! wine_run "$out/wineboot.log" wineboot -i; then note "$arch FAIL wineboot"; overall=1; stop_server "$arch"; continue; fi
    mkdir -- "$WINEPREFIX/drive_c/u1out"
    bin="$fixture/$arch"
    actual="$out/actual.txt"
    : > "$actual"

    activate() {  # activate CASE: register, activate through the launcher, unregister; prints the exit code
        local case=$1 names full family root status=0
        python3 "$register" stage "$case" "$arch" "$bin" "$out/stage-$case"
        names=$(python3 "$register" register "$WINEPREFIX" "$out/stage-$case")
        IFS=$'\t' read -r full family root <<< "$names"
        wine_run "$out/$case.log" "$bin/launcher.exe" "$family!Probe" "$case" "C:\\u1out\\$case.txt" "$full" || status=$?
        python3 "$register" unregister "$WINEPREFIX" "$full"
        echo "$status"
    }

    # switched off for the computer: activation must fail and start nothing
    wine_run "$out/reg.log" reg add 'HKLM\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 0 /f /reg:64
    status=$(activate positive)
    if [ "$status" != 0 ] && [ ! -e "$WINEPREFIX/drive_c/u1out/positive.txt" ] &&
       grep -q 'ActivateApplication: 0x80070032' "$out/positive.log"; then
        note "$arch PASS gate_machine_off"
    else
        note "$arch FAIL gate_machine_off (exit $status)"; overall=1
    fi
    rm -rf "$out/stage-positive"; mv "$out/positive.log" "$out/gate-default.log"

    # the user's value counts before the computer's; of the wrong value or type it is off
    wine_run "$out/reg.log" reg add 'HKLM\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f /reg:64
    wine_run "$out/reg.log" reg add "$key" /v UwpCompatibility /t REG_DWORD /d 2 /f
    status=$(activate positive)
    if [ "$status" != 0 ] && [ ! -e "$WINEPREFIX/drive_c/u1out/positive.txt" ]; then note "$arch PASS gate_wrong_value"
    else note "$arch FAIL gate_wrong_value (exit $status)"; overall=1; fi
    rm -rf "$out/stage-positive"; mv "$out/positive.log" "$out/gate-value.log"
    wine_run "$out/reg.log" reg add "$key" /v UwpCompatibility /t REG_SZ /d 1 /f
    status=$(activate positive)
    if [ "$status" != 0 ] && [ ! -e "$WINEPREFIX/drive_c/u1out/positive.txt" ]; then note "$arch PASS gate_wrong_type"
    else note "$arch FAIL gate_wrong_type (exit $status)"; overall=1; fi
    rm -rf "$out/stage-positive"; mv "$out/positive.log" "$out/gate-type.log"

    # on without a value
    wine_run "$out/reg.log" reg delete "$key" /v UwpCompatibility /f
    wine_run "$out/reg.log" reg delete 'HKLM\Software\WineExplorer\Shell' /v UwpCompatibility /f /reg:64

    for case in positive missing_class missing_dll unpackaged; do
        if [ "$case" = unpackaged ]; then
            status=0
            wine_run "$out/$case.log" "$bin/probe.exe" unpackaged 'C:\u1out\unpackaged.txt' unpackaged || status=$?
        else
            status=$(activate "$case")
        fi
        text="$WINEPREFIX/drive_c/u1out/$case.txt"
        if [ ! -f "$text" ]; then
            note "$arch FAIL $case (no output, exit $status)"; echo "FAIL $case" >> "$actual"; overall=1
            continue
        fi
        tr -d '\r' < "$text" > "$out/$case.txt"
        if [ "$case" = positive ]; then
            cat "$out/$case.txt" >> "$actual"
        elif [ "$status" = 0 ] && [ "$(wc -l < "$out/$case.txt")" = 2 ] &&
             grep -q -x 'PASS negative_activation' "$out/$case.txt" &&
             grep -q -E -x "HRESULT $case 0x[0-9A-F]{8}" "$out/$case.txt"; then
            echo "PASS $case" >> "$actual"
            grep -E "^HRESULT $case " "$out/$case.txt" >> "$out/hresults.txt"
        else
            echo "FAIL $case" >> "$actual"
        fi
    done
    grep -v -e '^#' -e '^$' "$fixture/expected.txt" > "$out/expected.txt"
    if diff -u "$out/expected.txt" "$actual" > "$out/diff.txt"; then note "$arch PASS expected.txt (all ten checks)"
    else note "$arch FAIL expected.txt"; cat "$out/diff.txt" >> "$results/summary.txt"; overall=1; fi
    # the HRESULTs observed on Windows 11
    touch "$out/hresults.txt"
    if diff -u "$fixture/observations.txt" "$out/hresults.txt" > "$out/diff-hresults.txt"; then
        note "$arch PASS observations.txt (HRESULTs match Windows)"
    else note "$arch FAIL observations.txt"; cat "$out/diff-hresults.txt" >> "$results/summary.txt"; overall=1; fi

    # the catalog is empty again: activation fails with "not registered"
    status=0
    wine_run "$out/unregistered.log" "$bin/launcher.exe" 'WineExplorer.U1Oracle.Probe_0000000000000!Probe' positive \
        'C:\u1out\never.txt' none || status=$?
    if [ "$status" != 0 ] && grep -q 'ActivateApplication: 0x80270254' "$out/unregistered.log"; then
        note "$arch PASS unregistered_application"
    else
        note "$arch FAIL unregistered_application (exit $status)"; overall=1
    fi

    # what the server itself refuses, without the manager and its gate (context-negatives.c)
    if [ -f "$bin/context-negatives.exe" ]; then
        catalog="$WINEPREFIX/appx-catalog"
        python3 "$register" stage positive "$arch" "$bin" "$out/stage-negatives"
        names=$(python3 "$register" register "$WINEPREFIX" "$out/stage-negatives")
        IFS=$'\t' read -r full family root <<< "$names"
        corrupt="$catalog/WineExplorer.Corrupt_1.0.0.0_${arch}__0000000000000.wexappx"
        printf 'WEXAPPX 1\nbogus line\n' | iconv -f ASCII -t UTF-16LE > "$corrupt"
        # the app service and full-trust lines (and a reserved "x-" line) leave the application's record good: the
        # positive checks below run on a record that has them
        printf '%s\n' $'appservice\tProbe\tWineExplorer.ProbeService' $'appservice\tProbe\tWithTask\tProbe.Task' \
            $'fulltrust\tProbe\tprobe.exe' $'fulltrust\tProbe\tprobe.exe\tSync=/sync now' $'x-later\tanything\tat all' |
            iconv -f ASCII -t UTF-16LE >> "$catalog/$full.wexappx"
        # each of these (one or two lines) makes a record corrupt: an unknown keyword, the new kinds in a wrong form,
        # paths outside the package or naming a DOS device, and declarations that disagree with each other
        bad_lines=($'service\tApp\tName' $'appservice\t-Bad\tName' $'appservice\tApp' $'appservice\tApp\t'
                   $'fulltrust\tApp\t..\\escape.exe' $'fulltrust\tApp\tx.exe\tnoequals' $'fulltrust\tApp\tx.exe\t=x'
                   $'x-\tApp\tName' $'appservice\tApp\tName\tEntry\tExtra'
                   $'fulltrust\tApp\tC:\\x.exe' $'fulltrust\tApp\t\\x.exe' $'fulltrust\tApp\tsub/x.exe'
                   $'app\tDev\tCON' $'app\tDev\tsub\\nul.exe' $'fulltrust\tApp\taux .txt' $'class\tA.B\tLPT1.dll'
                   $'fulltrust\tApp\tCOM9' $'fulltrust\tApp\tCONOUT$.exe'
                   $'appservice\tOther\tName' $'fulltrust\tOther\tx.exe'
                   $'appservice\tApp\tName\nappservice\tApp\tNAME'
                   $'app\tX\tx.exe\napp\tx\ty.exe'
                   $'fulltrust\tApp\ta.exe\nfulltrust\tApp\tb.exe\tG=1'
                   $'fulltrust\tApp\ta.exe\nfulltrust\tApp\ta.exe'
                   $'fulltrust\tApp\ta.exe\tG=1\nfulltrust\tApp\ta.exe\tg=2')
        bad_aumids=()
        for n in control "${!bad_lines[@]}"; do
            bad_full="WineExplorer.Bad$n""_1.0.0.0_${arch}__0000000000000"
            line=""
            [ "$n" = control ] || line="${bad_lines[$n]}"$'\n'
            printf 'WEXAPPX 1\nroot\tC:\\bad\\%s\napp\tApp\tapp.exe\n%s' "$bad_full" "$line" |
                iconv -f ASCII -t UTF-16LE > "$catalog/$bad_full.wexappx"
            bad_aumids+=("WineExplorer.Bad$n""_0000000000000!App")
        done
        # a symbolic link in a middle component of a package path is refused (the files are there either way)
        link_rec() {  # link_rec NAME ROOT_DIR [EXTRA_LINE...]: the record of WineExplorer.NAME with root C:\ROOT_DIR\<full>
            local name=$1 dir=$2 lfull="WineExplorer.$1_1.0.0.0_${arch}__0000000000000"; shift 2
            { printf 'WEXAPPX 1\nroot\tC:\\%s\\%s\napp\tApp\tapp.exe\n' "$dir" "$lfull"; [ $# = 0 ] || printf '%s\n' "$@"; } |
                iconv -f ASCII -t UTF-16LE > "$catalog/$lfull.wexappx"
        }
        dc="$WINEPREFIX/drive_c"
        for n in LinkCtl LinkApp LinkFt; do
            mkdir -p "$dc/linkreal/WineExplorer.$n""_1.0.0.0_${arch}__0000000000000/real"
            : > "$dc/linkreal/WineExplorer.$n""_1.0.0.0_${arch}__0000000000000/app.exe"
        done
        : > "$dc/linkreal/WineExplorer.LinkFt_1.0.0.0_${arch}__0000000000000/real/ft.exe"
        ln -s real "$dc/linkreal/WineExplorer.LinkFt_1.0.0.0_${arch}__0000000000000/sub"
        ln -s linkreal "$dc/linkvia"
        link_rec LinkCtl linkreal
        link_rec LinkApp linkvia
        link_rec LinkFt linkreal $'fulltrust\tApp\tsub\\ft.exe' $'app\tApp2\tapp.exe' $'fulltrust\tApp2\treal\\ft.exe'
        export LINK_CONTROL="WineExplorer.LinkCtl_0000000000000!App" LINK_APP="WineExplorer.LinkApp_0000000000000!App" \
               LINK_FT="WineExplorer.LinkFt_0000000000000!App"
        status=0
        wine_run "$out/negatives.log" "$bin/context-negatives.exe" "$family!Probe" "$full" \
            "$root\\probe.exe" 'C:\windows\system32\cmd.exe' \
            'WineExplorer.Corrupt_0000000000000!App' "${bad_aumids[@]}" || status=$?
        unset LINK_CONTROL LINK_APP LINK_FT
        rm -rf -- "$dc/linkvia" "$dc/linkreal" "$catalog"/WineExplorer.Link*_1.0.0.0_"${arch}"__0000000000000.wexappx
        rm -f -- "$corrupt" "$catalog"/WineExplorer.Bad*_1.0.0.0_"${arch}"__0000000000000.wexappx
        python3 "$register" unregister "$WINEPREFIX" "$full"
        tr -d '\r' < "$out/negatives.log" > "$out/negatives.txt"
        if [ "$status" = 0 ] && ! grep -q '^FAIL' "$out/negatives.txt" && grep -q '^PASS other_image_refused' "$out/negatives.txt"; then
            note "$arch PASS context negatives ($(grep -c '^PASS' "$out/negatives.txt") checks)"
        else
            note "$arch FAIL context negatives (exit $status)"; grep -E '^(FAIL|INFO)' "$out/negatives.txt" >> "$results/summary.txt" || true
            overall=1
        fi
    fi

    trap - EXIT
    stop_server "$arch"
done
note "overall=$overall"
exit "$overall"
