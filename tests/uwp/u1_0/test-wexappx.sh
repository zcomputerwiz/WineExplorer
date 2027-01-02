#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# End-to-end check of wexappx.exe: real archives of the U1.0 fixture are installed, activated by their
# application user model id and uninstalled, for both architectures; malformed archives are refused and leave
# nothing behind.
#
#   test-wexappx.sh WINE_BUILD_DIR FIXTURE_DIR RUN_DIR
#
# FIXTURE_DIR holds this directory's scripts, wexappx.exe and x64/ and x86/ with the MSVC-built fixture.
# RUN_DIR must not exist; its fresh prefix is the only one touched.
# A screen of its own, never the one of the shell that starts this: all WSL distributions see each other's X servers, and a
# window of this test in the middle of another test's screen makes that one fail.
if [ -z "${WEX_OWN_DISPLAY:-}" ]; then
  exec env -u WAYLAND_DISPLAY WEX_OWN_DISPLAY=1 xvfb-run -a -s '-screen 0 1280x800x24' bash "$0" "$@"
fi
set -uo pipefail
build=$(readlink -f "$1")
fixture=$(readlink -f "$2")
run=$3
test -x "$build/wine" || exit 1
test ! -e /etc/wineexplorer || exit 1
test ! -e "$run" || exit 1
mkdir -- "$run"
run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
mkdir -- "$WINEPREFIX"
overall=0
note() { printf '%s\n' "$*" | tee -a "$run/summary.txt"; }
w() { local log=$1; shift; timeout --kill-after=10s 120s "$build/wine" "$@" > "$log" 2>&1; }
check() { if [ "$1" = 0 ]; then note "PASS $2"; else note "FAIL $2"; overall=1; fi; }
store="$WINEPREFIX/drive_c/users/$USER/AppData/Local/WineExplorer/WindowsApps"
catalog="$WINEPREFIX/appx-catalog"
leftovers() { { ls -A "$store" 2>/dev/null; ls -A "$catalog" 2>/dev/null; } | wc -l; }
# every file and record of the installed packages, with size and time
contents() { find "$store" "$catalog" -mindepth 1 -printf '%p %s %T@\n' 2>/dev/null | sort; }

w "$run/wineboot.log" wineboot -i || { note "FAIL wineboot"; exit 1; }
mkdir -- "$WINEPREFIX/drive_c/u1out" "$run/pkg"
cp "$fixture/wexappx.exe" "$WINEPREFIX/drive_c/windows/system32/wexappx.exe"

# real archives of the three fixture variants, per architecture (deflated, plus the usual package files)
for arch in x64 x86; do
  for case in positive missing_class missing_dll; do
    stage="$run/pkg/$arch-$case"
    python3 "$fixture/register-wine.py" stage "$case" "$arch" "$fixture/$arch" "$stage"
    printf '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>' > "$stage/[Content_Types].xml"
    mkdir "$stage/Assets"; printf 'asset' > "$stage/Assets/note.txt"
    (cd "$stage" && python3 -c 'import sys,zipfile,os
z=zipfile.ZipFile(sys.argv[1],"w",zipfile.ZIP_DEFLATED)
for base,dirs,files in os.walk("."):
    for f in sorted(files):
        p=os.path.relpath(os.path.join(base,f),".")
        z.write(p,p.replace(os.sep,"/").replace("[","%5B").replace("]","%5D"))
z.close()' "$run/pkg/$arch-$case.appx")
  done
done

# switched off: nothing is installed
w "$run/reg-off.log" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 0 /f
w "$run/gate-off.log" wexappx install --development "Z:$run/pkg/x64-positive.appx"; rc=$?
[ "$rc" != 0 ] && [ "$(leftovers)" = 0 ]; check $? "install refused while the gate is off"
w "$run/reg.log" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f

# --development is required
w "$run/no-flag.log" wexappx install "Z:$run/pkg/x64-positive.appx"; rc=$?
[ "$rc" != 0 ] && [ "$(leftovers)" = 0 ]; check $? "install refused without --development"

for arch in x64 x86; do
  : > "$run/$arch-actual.txt"; : > "$run/$arch-hresults.txt"
  for case in positive missing_class missing_dll; do
    w "$run/$arch-$case-install.log" wexappx install --development "Z:$run/pkg/$arch-$case.appx"; rc=$?
    full=$(tr -d '\r' < "$run/$arch-$case-install.log" | sed -n 's/^Installed //p')
    aumid=$(tr -d '\r' < "$run/$arch-$case-install.log" | sed -n 's/^Application: //p')
    if [ "$rc" != 0 ] || [ -z "$full" ] || [ -z "$aumid" ]; then note "FAIL $arch $case install (exit $rc)"; overall=1; continue; fi
    # as on Windows (docs/uwp/PACKAGE_UPDATES.md): the same file once more is a success that changes nothing, the same version with
    # other contents is refused (0x80073CFB, of which the shell sees the low byte)
    before=$(contents)
    w "$run/$arch-$case-again.log" wexappx install --development "Z:$run/pkg/$arch-$case.appx"; rc=$?
    [ "$rc" = 0 ] && [ "$(contents)" = "$before" ]; check $? "$arch $case second install changes nothing"
    # (missing_dll only lacks a file of positive)
    other=positive; [ "$case" = positive ] && other=missing_dll
    w "$run/$arch-$case-other.log" wexappx install --development "Z:$run/pkg/$arch-$other.appx"; rc=$?
    [ "$rc" = $((0x80073cfb & 255)) ] && [ "$(contents)" = "$before" ]; check $? "$arch $case other contents of the same version refused"
    w "$run/$arch-$case-list.log" wexappx list; tr -d '\r' < "$run/$arch-$case-list.log" | grep -x -F "$full" >/dev/null; check $? "$arch $case listed"
    [ -f "$store/$full/[Content_Types].xml" ] && [ -f "$store/$full/Assets/note.txt" ]; check $? "$arch $case files extracted"
    w "$run/$arch-$case-launch.log" "$fixture/$arch/launcher.exe" "$aumid" "$case" "C:\\u1out\\$arch-$case.txt" "$full"; rc=$?
    text="$WINEPREFIX/drive_c/u1out/$arch-$case.txt"
    if [ -f "$text" ]; then
      tr -d '\r' < "$text" > "$run/$arch-$case.txt"
      if [ "$case" = positive ]; then cat "$run/$arch-$case.txt" >> "$run/$arch-actual.txt"
      elif [ "$rc" = 0 ] && grep -q -x 'PASS negative_activation' "$run/$arch-$case.txt"; then
        echo "PASS $case" >> "$run/$arch-actual.txt"; grep -E "^HRESULT $case " "$run/$arch-$case.txt" >> "$run/$arch-hresults.txt"
      else echo "FAIL $case" >> "$run/$arch-actual.txt"; fi
    else echo "FAIL $case (no output, exit $rc)" >> "$run/$arch-actual.txt"; fi
    w "$run/$arch-$case-uninstall.log" wexappx uninstall "$full"; rc=$?
    [ "$rc" = 0 ] && [ "$(leftovers)" = 0 ]; check $? "$arch $case uninstall leaves nothing"
    w "$run/$arch-$case-gone.log" "$fixture/$arch/launcher.exe" "$aumid" "$case" 'C:\u1out\never.txt' "$full"
    grep -q 'ActivateApplication: 0x80270254' "$run/$arch-$case-gone.log"; check $? "$arch $case not activatable after uninstall"
  done
  grep -v -e '^#' -e '^$' -e unpackaged "$fixture/expected.txt" > "$run/expected.txt"
  diff -u "$run/expected.txt" "$run/$arch-actual.txt" > "$run/$arch-diff.txt"; check $? "$arch installed fixture: nine packaged checks"
  grep -v unpackaged "$fixture/observations.txt" | diff -u - "$run/$arch-hresults.txt" > "$run/$arch-diff-hr.txt"; check $? "$arch installed fixture: HRESULTs match Windows"
done

# the U1.1 UWP view probe, when its directory is given (WEX_U11_DIR: AppxManifest.xml, expected-positive.txt and
# x64/ x86/ with view.exe): a real archive, installed by wexappx, activated, uninstalled. The manifest's EntryPoint
# has to reach Load through the catalog record.
if [ -n "${WEX_U11_DIR:-}" ]; then
  u11=$(readlink -f "$WEX_U11_DIR")
  for arch in x64 x86; do
    stage="$run/pkg/u11-$arch"
    python3 "$fixture/register-wine.py" stage lifecycle "$arch" "$u11/$arch" "$stage" --name WineExplorer.U1View --manifest "$u11/AppxManifest.xml"
    (cd "$stage" && python3 -c 'import sys,zipfile,os
z=zipfile.ZipFile(sys.argv[1],"w",zipfile.ZIP_DEFLATED)
for base,dirs,files in os.walk("."):
    for f in sorted(files):
        p=os.path.relpath(os.path.join(base,f),".")
        z.write(p,p.replace(os.sep,"/"))
z.close()' "$run/pkg/u11-$arch.appx")
    w "$run/u11-$arch-install.log" wexappx install --development "Z:$run/pkg/u11-$arch.appx"; rc=$?
    full=$(tr -d '\r' < "$run/u11-$arch-install.log" | sed -n 's/^Installed //p')
    family=$(tr -d '\r' < "$run/u11-$arch-install.log" | sed -n 's/^Application: \(.*\)!View$/\1/p')
    if [ "$rc" != 0 ] || [ -z "$full" ] || [ -z "$family" ]; then note "FAIL $arch u11 install (exit $rc)"; overall=1; continue; fi
    out="$store/../../view-positive.txt"
    rm -f "$out"
    w "$run/u11-$arch-launch.log" "$fixture/$arch/launcher.exe" "$family!View" positive unused "$full"
    tr -d '\r' < "$out" 2> /dev/null | grep -E '^(PASS|FAIL) ' | LC_ALL=C sort > "$run/u11-$arch-checks.txt"
    grep -v -e '^#' -e '^$' "$u11/expected-positive.txt" | LC_ALL=C sort | diff -u - "$run/u11-$arch-checks.txt" > "$run/u11-$arch.diff"; check $? "$arch u11 view installed by wexappx: all checks, EntryPoint reaches Load"
    w "$run/u11-$arch-uninstall.log" wexappx uninstall "$full"; [ $? = 0 ] && [ "$(leftovers)" = 0 ]; check $? "$arch u11 uninstall leaves nothing"
  done
fi

# malformed archives: refused, nothing left behind (and one good archive with app services, in $run/pkg)
bad="$run/bad"; mkdir "$bad"
python3 - "$run/pkg/x64-positive" "$bad" "$run/pkg" <<'EOF'
import os, sys, zipfile, struct
stage, out, good_dir = sys.argv[1], sys.argv[2], sys.argv[3]
files = {}
for base, dirs, names in os.walk(stage):
    for n in names:
        p = os.path.join(base, n)
        files[os.path.relpath(p, stage).replace(os.sep, '/')] = open(p, 'rb').read()
def make(name, extra=(), drop=(), manifest=None, method=zipfile.ZIP_DEFLATED, dest=None):
    z = zipfile.ZipFile(os.path.join(dest or out, name + '.appx'), 'w', method)
    for k, v in files.items():
        if k in drop: continue
        if k == 'AppxManifest.xml' and manifest is not None: v = manifest
        z.writestr(k.replace('[', '%5B').replace(']', '%5D'), v)
    for k, v in extra: z.writestr(k, v)
    z.close()
m = files['AppxManifest.xml'].decode()
make('traversal', extra=[('../escape.txt', b'x')])
make('absolute', extra=[('/abs.txt', b'x')])
make('drive', extra=[('C:/drive.txt', b'x')])
make('backslash', extra=[('dir\\file.txt', b'x')])
make('encoded-separator', extra=[('dir%2Ffile.txt', b'x')])
make('stream', extra=[('probe.exe:stream', b'x')])
make('duplicate-case', extra=[('PROBE.EXE', b'x')])
make('file-and-directory', extra=[('probe.exe/inner.txt', b'x')])
make('dot-component', extra=[('a/./b.txt', b'x')])
make('trailing-dot', extra=[('name./b.txt', b'x')])
make('no-manifest', drop=('AppxManifest.xml',))
make('no-executable', drop=('probe.exe',))
make('dependency', manifest=m.replace('<Dependencies>', '<Dependencies><PackageDependency Name="Other.Framework" MinVersion="1.0.0.0" Publisher="CN=X" />').encode())
make('bad-version', manifest=m.replace('Version="1.0.0.0"', 'Version="1.0.0"').encode())
make('bad-app-id', manifest=m.replace('Id="Probe"', 'Id="..\\\\Probe"').encode())
make('exe-traversal', manifest=m.replace('Executable="probe.exe"', 'Executable="..\\\\probe.exe"').encode())
make('not-xml', manifest=b'<Package><Identity')
make('dtd', manifest=m.replace('<Package', '<!DOCTYPE Package [<!ENTITY x "y">]><Package', 1).encode())
make('bomb', extra=[('zeros.bin', b'\0' * (64 * 1024 * 1024))])
# app services and full-trust processes (APP_SERVICES.md phase 1): a good declaration, then one broken rule each
def svc(name, entry=''):
    return ('<uap:Extension Category="windows.appService"%s><uap:AppService Name="%s" /></uap:Extension>'
            % (' EntryPoint="%s"' % entry if entry else '', name))
def ft(exe, groups=()):
    attr = ' Executable="%s"' % exe if exe is not None else ''
    if not groups: return '<desktop:Extension Category="windows.fullTrustProcess"%s />' % attr
    return ('<desktop:Extension Category="windows.fullTrustProcess"%s><desktop:FullTrustProcess>%s'
            '</desktop:FullTrustProcess></desktop:Extension>' % (attr, ''.join(
                '<desktop:ParameterGroup GroupId="%s" Parameters="%s" />' % g for g in groups)))
def with_ext(*ext):
    return m.replace('</Application>', '<Extensions>' + ''.join(ext) + '</Extensions></Application>').encode()
make('appsvc', dest=good_dir, manifest=with_ext(svc('com.wineexplorer.probe'), svc('com.wineexplorer.task', 'Probe.Task'),
                                               ft('probe.exe', [('Sync', '/sync now'), ('Empty', '')])))
make('svc-duplicate-case', manifest=with_ext(svc('com.wineexplorer.probe'), svc('COM.WINEEXPLORER.PROBE')))
make('svc-tab-in-name', manifest=with_ext(svc('a&#9;b')))
make('svc-bad-entry', manifest=with_ext(svc('name', 'Bad\\Entry')))
make('svc-outside-app', manifest=m.replace('<Capabilities>', '<Extensions>' + svc('x') + '</Extensions><Capabilities>').encode())
make('ft-two-executables', manifest=with_ext(ft('probe.exe'), ft('other.exe')))
make('ft-group-twice-case', manifest=with_ext(ft('probe.exe', [('G', '1'), ('g', '2')])))
make('ft-bad-group-id', manifest=with_ext(ft('probe.exe', [('a b', '1')])))
make('ft-no-executable', manifest=with_ext(ft(None)))
make('ft-parameters-too-long', manifest=with_ext(ft('probe.exe', [('G', 'x' * 1025)])))
make('ft-executable-too-long', manifest=with_ext(ft('a' * 600 + '.exe')))
make('ft-missing-file', manifest=with_ext(ft('missing.exe')))
make('ft-device-name', manifest=with_ext(ft('sub\\nul.exe')))
# a full-trust process without the runFullTrust capability (MakeAppx refuses it too), and with the capability in
# the plain foundation namespace instead of the restricted one
no_cap = '<Capabilities><rescap:Capability Name="runFullTrust" /></Capabilities>'
assert no_cap in m
make('ft-without-runfulltrust', manifest=with_ext(ft('probe.exe')).replace(no_cap.encode(), b''))
make('ft-runfulltrust-wrong-namespace', manifest=with_ext(ft('probe.exe')).replace(
    no_cap.encode(), b'<Capabilities><Capability Name="runFullTrust" /></Capabilities>'))
make('app-id-twice-case', manifest=m.replace('</Applications>', '<Application Id="probe" Executable="probe.exe" '
                                             'EntryPoint="Windows.FullTrustApplication" /></Applications>').encode())
# a member whose data does not match its checksum
good = open(os.path.join(out, 'no-executable.appx'), 'rb').read()
make('crc')
data = bytearray(open(os.path.join(out, 'crc.appx'), 'rb').read())
pos = data.find(b'PK\x01\x02')
struct.pack_into('<I', data, pos + 16, 0x12345678)
open(os.path.join(out, 'crc.appx'), 'wb').write(data)
open(os.path.join(out, 'truncated.appx'), 'wb').write(good[:len(good) // 2])
open(os.path.join(out, 'garbage.appx'), 'wb').write(b'not an archive at all' * 10)
EOF
for f in "$bad"/*.appx; do
  name=$(basename "$f" .appx)
  w "$run/bad-$name.log" wexappx install --development "Z:$f"; rc=$?
  [ "$rc" != 0 ] && [ "$(leftovers)" = 0 ] && [ ! -e "$WINEPREFIX/drive_c/users/$USER/AppData/Local/WineExplorer/escape.txt" ]
  check $? "malformed archive refused: $name ($(tr -d '\r' < "$run/bad-$name.log" | head -1 | cut -c1-90))"
done
# the good app services archive: the record has the lines, and the application still starts as the plain one does
w "$run/appsvc-install.log" wexappx install --development "Z:$run/pkg/appsvc.appx"; rc=$?
full=$(tr -d '\r' < "$run/appsvc-install.log" | sed -n 's/^Installed //p')
aumid=$(tr -d '\r' < "$run/appsvc-install.log" | sed -n 's/^Application: //p')
if [ "$rc" != 0 ] || [ -z "$full" ] || [ -z "$aumid" ]; then note "FAIL appsvc install (exit $rc)"; overall=1
else
  iconv -f UTF-16LE -t UTF-8 "$catalog/$full.wexappx" > "$run/appsvc-record.txt"
  printf '%s\n' $'appservice\tProbe\tcom.wineexplorer.probe' $'appservice\tProbe\tcom.wineexplorer.task\tProbe.Task' \
      $'fulltrust\tProbe\tprobe.exe' $'fulltrust\tProbe\tprobe.exe\tSync=/sync now' $'fulltrust\tProbe\tprobe.exe\tEmpty=' \
      > "$run/appsvc-expected-lines.txt"
  grep -E '^(appservice|fulltrust)' "$run/appsvc-record.txt" | diff -u "$run/appsvc-expected-lines.txt" - > "$run/appsvc-record.diff"
  check $? "appsvc record lines"
  w "$run/appsvc-launch.log" "$fixture/x64/launcher.exe" "$aumid" positive 'C:\u1out\appsvc.txt' "$full"
  tr -d '\r' < "$WINEPREFIX/drive_c/u1out/appsvc.txt" 2> /dev/null > "$run/appsvc.txt"
  [ -s "$run/appsvc.txt" ] && diff -u "$run/x64-positive.txt" "$run/appsvc.txt" > "$run/appsvc-launch.diff"
  check $? "appsvc package launches like the plain one"
  w "$run/appsvc-uninstall.log" wexappx uninstall "$full"; [ $? = 0 ] && [ "$(leftovers)" = 0 ]; check $? "appsvc uninstall leaves nothing"
fi

# uninstall takes a full name only
w "$run/uninstall-traversal.log" wexappx uninstall '..\..\..\Desktop'; [ $? != 0 ]; check $? "uninstall refuses a path"

timeout --kill-after=5s 30s "$WINESERVER" -k > /dev/null 2>&1; killed=$?
timeout --kill-after=5s 30s "$WINESERVER" -w > /dev/null 2>&1; waited=$?
note "cleanup kill=$killed wait=$waited"
note "overall=$overall"
echo "$overall" > "$run/exit"
exit "$overall"
