#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The U1.1 fixture from its staged binaries, for the batch harness: checks that the staged view.exe was built from
# this tree's sources, then runs run-wine-lifecycle.sh (every mode but present, both architectures).
#
#   run-fixture.sh WINE_BUILD_DIR FIXTURE_DIR RESULTS_DIR
#
# FIXTURE_DIR is what make-fixture.ps1 packs on the Windows host (view.exe needs MSVC and MakePri) and a tar -x puts
# on the runner: u1_0/{x64,x86}/launcher.exe, u1_1/{x64,x86}/view.exe, u1_1/payload/, SHA256SUMS over those files and
# SOURCES.sha256 over the sources they were built from (view.cpp, plm.cpp, launcher.cpp, resources/). The scripts,
# the manifest and the expected lists come from this tree. RESULTS_DIR must not exist.
# Exit status: 0 every mode passed; 1 a check failed; 2 the fixture is missing, damaged or stale (a batch must fail
# on it: the checks did not run).
set -uo pipefail
build=$1; fix=$2; results=$3
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
stop() { echo "u1_1 fixture NOT RUN: $*"; exit 2; }
[ -d "$fix" ] || stop "no $fix (make it with tests/uwp/u1_1/make-fixture.ps1 on the host, unpack the tar there)"
for f in SHA256SUMS SOURCES.sha256 u1_0/x64/launcher.exe u1_0/x86/launcher.exe u1_1/x64/view.exe u1_1/x86/view.exe u1_1/payload/resources.pri; do
    [ -f "$fix/$f" ] || stop "$fix has no $f"
done
( cd "$fix" && sha256sum -c --quiet SHA256SUMS ) || stop "$fix does not match its SHA256SUMS"
have=$(find "$fix" -type f ! -path "$fix/SHA256SUMS" ! -path "$fix/SOURCES.sha256" | wc -l)
[ "$have" = "$(grep -c . "$fix/SHA256SUMS")" ] || stop "$fix holds $have files, its SHA256SUMS names $(grep -c . "$fix/SHA256SUMS"): unpack the tar into an empty folder"
# the staged binaries must come from these sources: a changed view.cpp needs a new fixture
while read -r sum name; do
    [ -n "$name" ] || continue
    case "$name" in view.cpp|plm.cpp) src="$here/$name" ;; launcher.cpp) src="$here/../u1_0/$name" ;; resources/*) src="$here/$name" ;; *) stop "SOURCES.sha256 names $name" ;; esac
    [ -f "$src" ] || stop "no $src"
    now=$(tr -d '\r' < "$src" | sha256sum | cut -d' ' -f1)
    [ "$now" = "$sum" ] || stop "$fix was built from another $name (staged $sum, this tree $now): make the fixture again"
done < "$fix/SOURCES.sha256"
for f in $(cd "$here" && find resources -type f | LC_ALL=C sort); do
    grep -q "  $f\$" "$fix/SOURCES.sha256" || stop "$fix was built without $f: make the fixture again"
done
grep -q ' view.cpp$' "$fix/SOURCES.sha256" || stop "SOURCES.sha256 does not name view.cpp"
[ ! -e "$results" ] || stop "$results exists"
work=$(mktemp -d) || stop "mktemp"
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/u1_0" "$work/u1_1"
cp -a "$fix/u1_0/x64" "$fix/u1_0/x86" "$work/u1_0/" && cp "$here/../u1_0/register-wine.py" "$work/u1_0/" || stop "copy of u1_0"
cp -a "$fix/u1_1/x64" "$fix/u1_1/x86" "$fix/u1_1/payload" "$work/u1_1/" || stop "copy of u1_1"
cp "$here"/expected-*.txt "$here/AppxManifest.xml" "$here/run-wine-lifecycle.sh" "$work/u1_1/" || stop "copy of the lists"
status=0
env -u DISPLAY -u WAYLAND_DISPLAY -u XDG_RUNTIME_DIR bash "$work/u1_1/run-wine-lifecycle.sh" "$build" "$work/u1_0" "$work/u1_1" "$results" || status=$?
[ "$status" != 2 ] || stop "run-wine-lifecycle.sh stopped with status 2 before or while staging (its message is above)"
# every mode must have reported, on both architectures: a run that ends early is not a pass
for arch in x64 x86; do
    for row in "unpackaged control" positive return sta pkgapi "appdata run 1" "appdata run 2" storage resources \
               settingsa settingsb settingsread settingsw1 settingsw2 settingscount; do
        grep -q "^$arch \(PASS\|FAIL\) $row\( \|\$\)" "$results/summary.txt" 2>/dev/null || { echo "u1_1 fixture: no result for $arch $row"; status=1; }
    done
done
[ "$status" = 0 ] && echo "u1_1 fixture PASS" || echo "u1_1 fixture FAILED (status $status)"
[ "$status" = 0 ] || exit 1
