#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The XAML provider probe (build.cmd's MSVC builds) on a WoW64 Wine build, x64 and x86: a fresh prefix with the uwp-xaml
# component (the XamlShim release zips, unpacked and registered the way scripts/wex-components.py does it, optionally
# with the files of a newer build on top), the package installed by wexappx (unsigned, --development), the broker
# started as WineExplorer's session starter starts it, the Client launched through the U1.0 launcher. Its RESULT
# lines are compared with expected-windows.txt.
#
#   run-wine.sh WINE_BUILD_DIR FIXTURE_DIR XAMLSHIM_ZIP_DIR RUN_DIR [OVERLAY_DIR]
#
# FIXTURE_DIR holds launcher.exe (tests/uwp/u1_0) and x64/, x86/ with xamlsvc.exe. XAMLSHIM_ZIP_DIR holds
# xamlshim-<version>-win-x64.zip and -win-x86.zip, the version wex-components.py names. OVERLAY_DIR: x64.tar and
# x86.tar of component files (paths relative to the component's folder) that replace the release's. RUN_DIR must not
# exist. Prints PASS/FAIL lines; overall=0 when everything passed.
set -uo pipefail
build=$(readlink -f "$1")
fixture=$(readlink -f "$2")
zips=$(readlink -f "$3")
run=$4
overlay=${5:+$(readlink -f "$5")}
here=$(dirname "$(readlink -f "$0")")
repo=$(readlink -f "$here/../../../..")
test -x "$build/wine" || exit 1
test ! -e "$run" || exit 1
mkdir -- "$run"
run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}"
# no Mono or Gecko install at wineboot; the component's .NET runtime needs Wine's own mscoree afterwards (IL-only
# assemblies are loaded through it)
unset WINEDLLOVERRIDES WAYLAND_DISPLAY XDG_RUNTIME_DIR
mkdir -- "$WINEPREFIX"
overall=0
note() { printf '%s\n' "$*" | tee -a "$run/summary.txt"; }
w() { local log=$1; shift; timeout --kill-after=10s 600s "$build/wine" "$@" > "$log" 2>&1; }
check() { if [ "$1" = 0 ]; then note "PASS $2"; else note "FAIL $2"; overall=1; fi; }
provider_pids() {
  local f
  for f in /proc/[0-9]*/cmdline; do
    grep -qa 'WineExplorer\.AppSvcXaml' "$f" 2>/dev/null && grep -qa -- '-ServerName:Provider' "$f" 2>/dev/null &&
        basename "$(dirname "$f")"
  done
}

WINEDLLOVERRIDES=mscoree,mshtml= w "$run/wineboot.log" wineboot -i || { note "FAIL wineboot"; exit 1; }
sys32="$WINEPREFIX/drive_c/windows/system32"
cp "$build/programs/wexappx/x86_64-windows/wexappx.exe" "$sys32/wexappx.exe"
cp "$build/programs/appservicebroker/x86_64-windows/appservicebroker.exe" "$sys32/appservicebroker.exe"
w "$run/reg.log" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f

# the uwp-xaml component, both architectures, with the steps of wex-components.py (the prefix stands in for the machine)
for arch in x64 x86; do
  python3 - "$repo/scripts/wex-components.py" "$zips" "$WINEPREFIX" "$build/wine" "$arch" > "$run/component-$arch.log" 2>&1 <<'EOF'
import glob, importlib.util, os, re, subprocess, sys, tempfile
from pathlib import Path
spec = importlib.util.spec_from_file_location('components', sys.argv[1])
c = importlib.util.module_from_spec(spec)
spec.loader.exec_module(c)
zips, machine, wine, arch = sys.argv[2], Path(sys.argv[3]), sys.argv[4], sys.argv[5]
names = re.findall(r"xamlshim-[0-9.]+-win-%s\.zip" % arch, open(sys.argv[1], encoding='utf-8').read())
zip_path = Path(zips) / names[0]
c.UWP_XAML_OWNER = os.getuid()
c.machine_group_gid = lambda: machine.stat().st_gid
os.chmod(machine / 'drive_c/Program Files', 0o755)
files, classes = c.uwp_xaml_unpack(zip_path, machine, arch)
print(f'{zip_path.name}: unpacked {len(files)} files, {len(classes)} classes')
with tempfile.NamedTemporaryFile('w', encoding='utf-8', newline='', suffix='.reg', delete=False) as out:
    out.write(c.uwp_xaml_registry_text(arch, classes))
env = dict(os.environ, WINEPREFIX=str(machine), WINEDEBUG='-all')
r = subprocess.run([wine, 'reg.exe', 'import', out.name], env=env, capture_output=True)
subprocess.run([os.path.join(os.path.dirname(wine), 'server/wineserver'), '-w'], env=env)
print('reg import', r.returncode)
# the receipt form verify reads: architectures with their files (x64 always among them; each one checked on its own)
c.verify_uwp_xaml(machine, {'architectures': ['x64'], 'files': {'x64': files}, 'classes': classes}, full=True) \
    if arch == 'x64' else c.verify_uwp_xaml(machine, {'architectures': ['x64', arch], 'files': {'x64': {}, arch: files},
                                                      'classes': classes}, full=True)
print('COMPONENT-OK')
EOF
  grep -q COMPONENT-OK "$run/component-$arch.log"; check $? "$arch uwp-xaml component installed"
  if [ -n "$overlay" ]; then
    dll=$(find "$WINEPREFIX/drive_c/Program Files/WineExplorer/Xaml/$arch" -name XamlShim.dll | head -1)
    tar -xf "$overlay/$arch.tar" -C "$(dirname "$dll")"; check $? "$arch overlay $(tar -tf "$overlay/$arch.tar" | wc -l) files"
  fi
done

for arch in x64 x86; do
  stage="$run/pkg-$arch"
  mkdir -p "$stage" "$run/$arch"
  cp "$fixture/$arch/xamlsvc.exe" "$stage/"
  cp "$fixture/$arch/xamlsvc.exe" "$stage/provider.exe"
  printf 'logo' > "$stage/logo.png"
  printf 'logo' > "$stage/small.png"
  sed -e 's/@NAME@/WineExplorer.AppSvcXaml/' -e 's/@PUBLISHER@/CN=WineExplorer U1 Oracle/' -e 's/@VERSION@/1.0.0.0/' \
      -e "s/@ARCH@/$arch/" "$here/AppxManifest.xml" | tr -d '\r' > "$stage/AppxManifest.xml"
  printf '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>' > "$stage/[Content_Types].xml"
  (cd "$stage" && python3 -c 'import sys,zipfile,os
z=zipfile.ZipFile(sys.argv[1],"w",zipfile.ZIP_DEFLATED)
for f in sorted(os.listdir(".")):
    z.write(f,f.replace("[","%5B").replace("]","%5D"))
z.close()' "$run/xamlsvc-$arch.appx")
  w "$run/$arch/install.log" wexappx install --development "Z:$run/xamlsvc-$arch.appx"; rc=$?
  full=$(tr -d '\r' < "$run/$arch/install.log" | sed -n 's/^Installed //p')
  family=$(tr -d '\r' < "$run/$arch/install.log" | sed -n 's/^Application: \(.*\)!.*$/\1/p' | head -1)
  if [ "$rc" != 0 ] || [ -z "$full" ] || [ -z "$family" ]; then note "FAIL $arch install (exit $rc)"; overall=1; continue; fi
  "$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null

  # the broker, as WineExplorer's session starter starts it (see ../run-wine.sh)
  ("$build/wine" 'C:\windows\system32\appservicebroker.exe' > "$run/$arch/broker.log" 2>&1 &)
  sleep 3

  start=$SECONDS
  w "$run/$arch/launcher.log" "$fixture/launcher.exe" "$family!Client" run unused "$full"; rc=$?
  note "$arch launcher exit $rc after $((SECONDS - start)) s"
  local_state=
  done_ok=1
  while [ $((SECONDS - start)) -lt 120 ]; do
    [ -n "$local_state" ] || local_state=$(find "$WINEPREFIX/drive_c/users" -maxdepth 6 -type d -path "*/Packages/$family/LocalState" | head -1)
    if [ -n "$local_state" ] && grep -qs '^CLIENT-DONE' "$local_state"/xaml-client-*.txt; then done_ok=0; break; fi
    sleep 1
  done
  check $done_ok "$arch client done ($((SECONDS - start)) s)"
  note "$arch provider processes: $(provider_pids | wc -l)"
  # what the provider shows: no window of its own (a process started for an app service has none on Windows)
  [ -n "$local_state" ] && cp "$local_state"/xaml-*.txt "$run/$arch/" 2>/dev/null
  python3 - "$run/$arch" "$here/expected-windows.txt" > "$run/$arch/compare.txt" <<'EOF'
import glob, os, re, sys
d, expected = sys.argv[1], sys.argv[2]
lines = []
for path in glob.glob(os.path.join(d, 'xaml-*.txt')):
    role = os.path.basename(path).split('-')[1]
    for line in open(path, encoding='utf-8', errors='replace'):
        line = line.rstrip('\r\n')
        if line.startswith('RESULT '):
            lines.append(role + ' ' + line)
lines.sort()
open(os.path.join(d, 'results.txt'), 'w').write('\n'.join(lines) + '\n')
want = [l.rstrip('\r\n') for l in open(expected, encoding='utf-8') if l.strip()]
missing = [l for l in want if l not in lines]
extra = [l for l in lines if l not in want]
for l in missing: print('missing ' + l)
for l in extra: print('unexpected ' + l)
print('COMPARE-' + ('MATCHES' if not missing and not extra else 'DIFFERS') + ' %d results' % len(lines))
EOF
  sed "s/^/$arch: /" "$run/$arch/compare.txt" | tee -a "$run/summary.txt"
  grep -q '^COMPARE-MATCHES' "$run/$arch/compare.txt"; check $? "$arch results match expected-windows.txt"
  "$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
  w "$run/$arch/uninstall.log" wexappx uninstall "$full"; check $? "$arch uninstall"
done
"$WINESERVER" -k 2>/dev/null
note "overall=$overall"
exit $overall
