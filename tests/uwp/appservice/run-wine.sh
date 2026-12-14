#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# The app services probe (build.cmd's MSVC builds) on a WoW64 Wine build, x64 and x86 (docs/uwp/APP_SERVICES.md,
# phase 4 on): a fresh prefix, the package installed by wexappx (unsigned, --development), the Client launched through
# the U1.0 launcher, then companion.exe once without package identity, as run.ps1 does on Windows. Compared with the
# Windows lists (stable.txt), and checked:
#  - every process the broker started for an open (-ServerName: on its command line; the Provider in the
#    single-declarer package, the Client in the default one) runs as measured on Windows: CreateView, Initialize, Suspending
#    on the view's thread, a Resuming before each BackgroundActivated, BackgroundActivated on another thread; never
#    SetWindow, Load, Run, a view activation, EnteredBackground or LeavingBackground (no window);
#  - every task ends: each BackgroundActivated gets its Canceled (reason 7) when the caller closes;
#  - no provider process is left once the package is idle (the broker's grace, BROKER_GRACE_MS 15 s, plus margin).
#
#   run-wine.sh WINE_BUILD_DIR FIXTURE_DIR RUN_DIR [single|default]
#
# FIXTURE_DIR holds launcher.exe (tests/uwp/u1_0) and x64/, x86/ with appsvc.exe and companion.exe. RUN_DIR must not
# exist. single (the default): package.ps1 -NoClientService, compared with expected-single-declarer.txt; default:
# expected-default.txt. Lines of FullTrustProcessLauncher (phase 5) are listed apart, not compared. Prints PASS/FAIL
# lines; overall=0 when everything passed.
set -uo pipefail
build=$(readlink -f "$1")
fixture=$(readlink -f "$2")
run=$3
variant=${4:-single}
here=$(dirname "$(readlink -f "$0")")
test -x "$build/wine" || exit 1
test ! -e "$run" || exit 1
case "$variant" in single) expected="$here/expected-single-declarer.txt" ;; default) expected="$here/expected-default.txt" ;;
  *) exit 1 ;; esac
mkdir -- "$run"
run=$(readlink -f "$run")
export WINEPREFIX="$run/prefix" WINESERVER="$build/server/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}" WINEDLLOVERRIDES=mscoree,mshtml=
unset WAYLAND_DISPLAY XDG_RUNTIME_DIR
mkdir -- "$WINEPREFIX"
overall=0
note() { printf '%s\n' "$*" | tee -a "$run/summary.txt"; }
w() { local log=$1; shift; timeout --kill-after=10s 600s "$build/wine" "$@" > "$log" 2>&1; }
check() { if [ "$1" = 0 ]; then note "PASS $2"; else note "FAIL $2"; overall=1; fi; }
# the Wine processes the broker started for an open: their command line holds the package's path and -ServerName:
# (Provider's provider.exe in the single-declarer package, the Client's appsvc.exe in the default one)
provider_pids() {
  local f
  for f in /proc/[0-9]*/cmdline; do
    grep -qa 'WineExplorer\.AppSvc' "$f" 2>/dev/null && grep -qa -- '-ServerName:' "$f" 2>/dev/null &&
        ! grep -qa 'run-wine' "$f" 2>/dev/null && basename "$(dirname "$f")"
  done
}
wait_no_provider() {   # LABEL SECONDS: wait until no provider process is left
  local start=$SECONDS
  while [ $((SECONDS - start)) -lt "$2" ]; do
    [ -z "$(provider_pids)" ] && { note "$1: no provider process after $((SECONDS - start)) s"; return 0; }
    sleep 1
  done
  note "$1: provider processes still running after $2 s: $(provider_pids | tr '\n' ' ')"
  return 1
}

w "$run/wineboot.log" wineboot -i || { note "FAIL wineboot"; exit 1; }
sys32="$WINEPREFIX/drive_c/windows/system32"
cp "$build/programs/wexappx/x86_64-windows/wexappx.exe" "$sys32/wexappx.exe"
cp "$build/programs/appservicebroker/x86_64-windows/appservicebroker.exe" "$sys32/appservicebroker.exe"
w "$run/reg.log" reg add 'HKCU\Software\WineExplorer\Shell' /v UwpCompatibility /t REG_DWORD /d 1 /f

for arch in x64 x86; do
  stage="$run/pkg-$arch"
  mkdir -p "$stage" "$run/$arch"
  cp "$fixture/$arch/appsvc.exe" "$fixture/$arch/companion.exe" "$stage/"
  cp "$fixture/$arch/appsvc.exe" "$stage/provider.exe"
  printf 'logo' > "$stage/logo.png"
  printf 'logo' > "$stage/small.png"
  sed -e 's/@NAME@/WineExplorer.AppSvc/' -e 's/@PUBLISHER@/CN=WineExplorer U1 Oracle/' -e 's/@VERSION@/1.0.0.0/' \
      -e "s/@ARCH@/$arch/" "$here/AppxManifest.xml" | tr -d '\r' > "$stage/AppxManifest.xml"
  if [ "$variant" = single ]; then
    sed -i '/<uap:AppService Name="com.wineexplorer.self" \/>/d' "$stage/AppxManifest.xml"
    ! grep -q 'com.wineexplorer.self' "$stage/AppxManifest.xml" || { note "FAIL $arch: the client service was not removed"; overall=1; continue; }
  fi
  printf '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>' > "$stage/[Content_Types].xml"
  (cd "$stage" && python3 -c 'import sys,zipfile,os
z=zipfile.ZipFile(sys.argv[1],"w",zipfile.ZIP_DEFLATED)
for f in sorted(os.listdir(".")):
    z.write(f,f.replace("[","%5B").replace("]","%5D"))
z.close()' "$run/appsvc-$arch.appx")
  w "$run/$arch/install.log" wexappx install --development "Z:$run/appsvc-$arch.appx"; rc=$?
  full=$(tr -d '\r' < "$run/$arch/install.log" | sed -n 's/^Installed //p')
  family=$(tr -d '\r' < "$run/$arch/install.log" | sed -n 's/^Application: \(.*\)!.*$/\1/p' | head -1)
  if [ "$rc" != 0 ] || [ -z "$full" ] || [ -z "$family" ]; then note "FAIL $arch install (exit $rc)"; overall=1; continue; fi
  "$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null

  # The broker, started as WineExplorer's session starter starts it: by a process without package identity. A test
  # prefix has no starter, and a broker the packaged Client starts itself (the phase 3 fallback) inherits the
  # Client's package identity, so it cannot give a provider it starts a package of its own (KNOWN_BUGS BAPPS).
  ("$build/wine" 'C:\windows\system32\appservicebroker.exe' > "$run/$arch/broker.log" 2>&1 &)
  sleep 3

  # the Client, launched by its application user model id; its checks start the provider
  start=$SECONDS
  w "$run/$arch/launcher.log" "$fixture/launcher.exe" "$family!Client" run unused "$full"; rc=$?
  note "$arch launcher exit $rc after $((SECONDS - start)) s"
  local_state=$(find "$WINEPREFIX/drive_c/users" -maxdepth 6 -type d -path "*/Packages/$family/LocalState" | head -1)
  done_ok=1
  while [ $((SECONDS - start)) -lt 180 ]; do
    [ -n "$local_state" ] || local_state=$(find "$WINEPREFIX/drive_c/users" -maxdepth 6 -type d -path "*/Packages/$family/LocalState" | head -1)
    if [ -n "$local_state" ] && grep -qs '^DONE' "$local_state"/client-*.txt; then done_ok=0; break; fi
    sleep 1
  done
  check $done_ok "$arch client checks done ($((SECONDS - start)) s)"
  # the client exits after its checks; the provider it used ends after the broker's grace
  wait_no_provider "$arch after the client" 45; check $? "$arch no provider left after the client (grace)"

  # a desktop program without package identity: the broker starts a fresh provider for it
  w "$run/$arch/unpackaged.log" "$stage/companion.exe" unpackaged "$family" "Z:$run/$arch/unpackaged.txt"; rc=$?
  note "$arch unpackaged companion exit $rc"
  wait_no_provider "$arch after the unpackaged companion" 45; check $? "$arch no provider left after the unpackaged companion"

  [ -n "$local_state" ] && cp "$local_state"/*.txt "$run/$arch/" 2>/dev/null
  grep -lqs -- '-ServerName:' "$run/$arch"/client-*.txt "$run/$arch"/provider-*.txt
  check $? "$arch a process was started for the opens"

  # results: as run.ps1 (RESULT lines with their source, sorted; stable.txt without the per-connection lines)
  python3 - "$run/$arch" "$expected" > "$run/$arch/compare.txt" <<'EOF'
import glob, os, re, sys
d, expected = sys.argv[1], sys.argv[2]
lines = []
for path in glob.glob(os.path.join(d, '*.txt')):
    base = os.path.basename(path)[:-4]
    if not re.match(r'^(client-\d+|provider-\d+|companion-.*|unpackaged)$', base):
        continue
    source = re.sub(r'^(client|provider)-\d+$', r'\1', base)
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            line = line.rstrip('\r\n')
            if line.startswith('RESULT '):
                lines.append(source + ' ' + line[7:])
lines.sort()
stable = [l for l in lines if not re.search(r'_conn\d+_|^client (provider|second_connection)_conn ', l)]
with open(os.path.join(d, 'results.txt'), 'w') as f: f.write('\n'.join(lines) + '\n')
with open(os.path.join(d, 'stable.txt'), 'w') as f: f.write('\n'.join(stable) + '\n')
want = [l.rstrip('\r\n') for l in open(expected, encoding='utf-8') if l.strip()]
# phase 5 (FullTrustProcessLauncher, the companion's processes) is not there yet: listed, not compared
phase5 = re.compile(r'fulltrust|companion')
missing = [l for l in want if l not in stable and not phase5.search(l)]
extra = [l for l in stable if l not in want and not phase5.search(l)]
for l in want:
    if phase5.search(l) and l not in stable: print('phase5-missing ' + l)
for l in missing: print('missing ' + l)
for l in extra: print('unexpected ' + l)
print('COMPARE-' + ('MATCHES' if not missing and not extra else 'DIFFERS') + ' %d results, %d stable' % (len(lines), len(stable)))
EOF
  sed "s/^/$arch: /" "$run/$arch/compare.txt" | tee -a "$run/summary.txt" | grep -vE '^[a-z0-9]+: phase5-' || true
  grep -q '^COMPARE-MATCHES' "$run/$arch/compare.txt"; check $? "$arch results match $(basename "$expected") (phase 5 lines aside)"

  # the provider processes' order of events (measured on Windows, docs/uwp/APP_SERVICES.md §4)
  python3 - "$run/$arch" > "$run/$arch/lifecycle.txt" <<'EOF'
import glob, os, re, sys
ok = True
files = []
for path in sorted(glob.glob(os.path.join(sys.argv[1], 'client-*.txt')) + glob.glob(os.path.join(sys.argv[1], 'provider-*.txt'))):
    # a process the broker started for an open: its command line has -ServerName: (a user launch has none)
    if any(l.startswith('INFO ') and ' -ServerName:' in l for l in open(path, encoding='utf-8', errors='replace')):
        files.append(path)
for path in files:
    events = []
    for line in open(path, encoding='utf-8', errors='replace'):
        m = re.match(r'EVENT \+\d+ms tid=(\d+) (.*)$', line.rstrip('\r\n'))
        if m: events.append((m.group(1), m.group(2)))
    name = os.path.basename(path)
    bad = []
    view = None
    state = None
    open_tasks = {}
    for tid, ev in events:
        word = ev.split(' ')[0]
        if word in ('SetWindow', 'Load', 'Run', 'ViewActivated', 'EnteredBackground', 'LeavingBackground', 'Visible=1'):
            bad.append('unexpected ' + ev)
        elif word == 'CreateView':
            view = tid
        elif word == 'Initialize':
            if tid != view: bad.append('Initialize off the view thread')
            state = 'initialized'
        elif word == 'Suspending':
            if tid != view: bad.append('Suspending off the view thread')
            if state not in ('initialized', 'running'): bad.append('Suspending in state %s' % state)
            if open_tasks: bad.append('Suspending with tasks running: %s' % sorted(open_tasks))
            state = 'suspended'
        elif word == 'Resuming':
            if tid != view: bad.append('Resuming off the view thread')
            if state != 'suspended': bad.append('Resuming in state %s' % state)
            state = 'running'
        elif word == 'BackgroundActivated':
            if tid == view: bad.append('BackgroundActivated on the view thread')
            if state != 'running': bad.append('BackgroundActivated in state %s' % state)
            m = re.search(r'conn=(\d+)', ev)
            if m: open_tasks[m.group(1)] = True
        elif word == 'Canceled':
            m = re.search(r'conn=(\d+) reason=(\d+)', ev)
            if not m or m.group(2) != '7': bad.append('Canceled not SystemPolicy: ' + ev)
            elif m: open_tasks.pop(m.group(1), None)
    if view is None: bad.append('no CreateView')
    if state is None: bad.append('no Initialize')
    if not any(w.startswith('BackgroundActivated') for _, w in events): bad.append('no BackgroundActivated')
    if open_tasks: bad.append('tasks never canceled: %s' % sorted(open_tasks))
    seq = ' '.join(e.split(' ')[0] for _, e in events if not e.startswith(('request', 'responded', 'start ')))
    print('%s: %s' % (name, seq))
    for b in bad: print('%s: BAD %s' % (name, b))
    ok = ok and not bad
print('LIFECYCLE-' + ('OK' if ok and files else 'BAD') + ' %d processes started for opens' % len(files))
EOF
  sed "s/^/$arch: /" "$run/$arch/lifecycle.txt" | tee -a "$run/summary.txt" > /dev/null
  grep -q '^LIFECYCLE-OK' "$run/$arch/lifecycle.txt"; check $? "$arch provider lifecycle as on Windows (no window, events in order)"

  "$WINESERVER" -k 2>/dev/null; "$WINESERVER" -w 2>/dev/null
  w "$run/$arch/uninstall.log" wexappx uninstall "$full"; check $? "$arch uninstall"
done
"$WINESERVER" -k 2>/dev/null
note "overall=$overall"
exit $overall
