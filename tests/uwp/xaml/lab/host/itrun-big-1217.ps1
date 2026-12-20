# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
param(
    [Parameter(Mandatory)][ValidatePattern('^tbr[0-9]+$')][string]$Name,
    [ValidateSet('x64', 'x86')][string]$Arch = 'x64',
    [string]$Zip = 'tb',
    [string]$Session = 'bigtiles5000',
    [string]$GuestEnv = '',
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-f]{64}$')][string]$Want,
    [ValidatePattern('^1\.0\.[0-9]+\.0$')][string]$Probe = '1.0.76.0',
    [switch]$Trace
)
# U1 guest: one of the probe's sessions (big*, focus*) with xamlshim-<Zip>-win-<Arch>.zip and the shim's resident memory
# each second (mem lines). -Want: the SHA-256 of the Uno.UI.dll under test; the run counts only when check-shim-1217.ps1
# finds it in the host's zip, the guest's zip and the guest's prefix, the guest's zip file equal to the host's, and this
# run's nonce in the summary. -Probe: the probe version (its packages under tests/uwp/xaml/cx-probe/build/package).
# -Trace: also append a lab trace build's %TEMP%\bx36.txt to the summary.
$x = 'D:\WSL\g4b2-xfer'; $i = "$x\items"
# a run name is used once: an earlier run's output stays as it is (the guest also refuses an existing run folder)
if (Test-Path -LiteralPath "$i\wine-$Name.txt") { "RUN INVALID: $Name was used before (items\wine-$Name.txt exists); give the run a new name"; exit 1 }
$nonce = [guid]::NewGuid().ToString('N')
$s = [IO.File]::ReadAllText("$x\fs-guest.sh")
$s = $s.Replace('nonce=none', "nonce=$nonce")
$s = $s.Replace('xamlshim-tb-win-', "xamlshim-$Zip-win-").Replace('/fullscreen.txt', "/$Session.txt").Replace('xprobe-$arch.tar', 'iprobe-$arch.tar').Replace("'titlebar exit'", "'$Session exit'").Replace('title bar|caption|xception', 'xception|handler returned|focus at start')
# the pointer parked in the screen's far corner, away from the probe's window, before it starts (no pointer input to it)
$s = $s.Replace('WINEDEBUG=-all', 'WINEDEBUG=-all' + $(if ($GuestEnv) { ' ' + $GuestEnv } else { '' }) + "`n" + 'xdotool mousemove 1279 760 2>/dev/null || true')
$a = $s.IndexOf('(for i in $(seq 200)'); $b = $s.IndexOf('for i in $(seq 90)'); $s = $s.Substring(0, $a) + $s.Substring($b).Replace('kill $shooter', 'true')
$sampler = @'
(for k in $(seq 80); do r=$(ps -eo rss=,args= | grep -i 'xamlprobe.exe' | grep -v grep | awk '{s+=$1} END {print s+0}'); l=$(tail -1 "$state/xamlprobe.txt" 2>/dev/null | tr -d '\r'); echo "mem $k s $r kB, last line: $l"; sleep 1; done) > mem.txt 2>&1 & sampler=$!
'@
if ($Session -match 'keys') {
    # real keys once the probe says it is ready: Down, then Tab (biglistkeys*)
    $sampler += "`n" + '(for k in $(seq 90); do grep -q "keys ready" "$state/xamlprobe.txt" 2>/dev/null && break; sleep 1; done; sleep 0.5; xdotool key Down; sleep 1.5; xdotool key Tab) > /dev/null 2>&1 &'
}
if ($Session -match 'wheel') {
    # the wheel over the list (the window at the screen's corner: 4 px frame, 30 px title; the list 600x500) until the
    # focused row is far out of view, a picture, the pointer back in the corner (biglistwheel*)
    $sampler += "`n" + '(for k in $(seq 90); do grep -q "wheel ready" "$state/xamlprobe.txt" 2>/dev/null && break; sleep 1; done; sleep 0.5; xdotool mousemove 304 280; sleep 0.3; xdotool click --repeat 40 --delay 25 5; sleep 1.5; import -display :99 -window root wheel.png; xdotool mousemove 1279 760) > /dev/null 2>&1 &'
}
if ($Session -match '^view') {
    # ViewProbe: "input ready: KEYS" (each key 1.5 s apart) or "click ready at client X,Y" (the window's content at
    # 4,30 on the screen, as for the wheel), then the pointer back in the corner
    $sampler += "`n" + '(for k in $(seq 90); do l=$(grep -m1 -E "(input|click) ready" "$state/xamlprobe.txt" 2>/dev/null | tr -d "\r"); [ -n "$l" ] && break; sleep 1; done; sleep 0.5; case "$l" in *"input ready: "*) for key in ${l##*input ready: }; do xdotool key $key; sleep 1.5; done;; *"click ready at client "*) c=${l##*at client }; c=${c%%, screen*}; xdotool mousemove $((${c%%,*} + 4)) $((${c##*,} + 30)); sleep 0.3; xdotool click 1; sleep 1.5; import -display :99 -window root click.png; xdotool mousemove 1279 760;; esac) > /dev/null 2>&1 &'
}
$s = $s.Replace('for i in $(seq 90)', $sampler.Replace("`r`n", "`n").TrimEnd() + "`n" + 'for i in $(seq 90)').Replace('echo done > phase', 'kill $sampler; cat mem.txt >> summary; echo done > phase')
$s = $s.Replace('timeout 120 ', 'timeout 200 ')
if ($Trace) {
    $s = $s.Replace('cp "$user/AppData/Local/Temp/xamlshim.txt" shim.txt', 'cp "$user/AppData/Local/Temp/xamlshim.txt" shim.txt; echo "== bx36" >> summary; cat "$user/AppData/Local/Temp/bx36.txt" >> summary 2>&1')
}
[IO.File]::WriteAllText("$x\it-guest.sh", $s)
$build = $Probe.Split('.')[2]
$tar = "$i\iprobe$build-$Arch.tar"
if (-not (Test-Path -LiteralPath $tar)) {
    $d = "$i\pk-$Arch"; New-Item -ItemType Directory -Force $d | Out-Null
    $pa = if ($Arch -eq 'x86') { 'Win32' } else { 'x64' }
    $pk = "D:\DeepThought\wt-titlebar\tests\uwp\xaml\cx-probe\build\package\XamlProbe_${Probe}_${pa}_Test"
    Copy-Item -LiteralPath "$pk\XamlProbe_${Probe}_$pa.msix" -Destination "$d\probe.msix" -Force
    $v = Get-ChildItem -LiteralPath "$pk\Dependencies\$Arch" -Filter '*VCLibs*' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $v) { $v = Get-ChildItem 'C:\Program Files (x86)\Microsoft SDKs\Windows Kits\10\ExtensionSDKs\Microsoft.VCLibs\14.0\Appx\Retail' -Recurse -Filter '*.appx' | Where-Object FullName -match "\\$Arch\\" | Select-Object -First 1 }
    Copy-Item -LiteralPath $v.FullName -Destination "$d\vclibs.appx" -Force
    tar.exe -cf $tar -C $d probe.msix vclibs.appx
}
Copy-Item -LiteralPath $tar -Destination "$x\iprobe-$Arch.tar" -Force
# everything the guest side runs, pushed for this run (u1push stops the run when a push is refused)
& "$x\u1push.ps1" "iprobe-$Arch.tar" "iprobe-$Arch.tar" | Out-Host
& "$x\u1push.ps1" e2e-component.py e2e-component.py | Out-Host
& "$x\u1push.ps1" lab-wm.c lab-wm.c | Out-Host
& "$x\u1run.ps1" tb-wmstart.sh | Select-Object -First 1
$st = & "$x\u1run.ps1" it-guest.sh "$Name $Arch"
$st
$o = @()
if (($st -join ' ') -match '\bstarted\b') {
    for ($k = 0; $k -lt 6; $k++) { $o = & "$x\u1run.ps1" it-guest.sh "$Name $Arch wait"; if (($o -join ' ') -match 'phase: (done|failed)') { break } }
}
& "$x\u1run.ps1" tb-wmstart.sh stop | Out-Null
& "$x\u1run.ps1" wsk-1217.sh $Name | Out-Null
if (($st -join ' ') -notmatch '\bstarted\b') {
    $msg = "RUN INVALID: the guest did not start $Name ($(($st -join ' ').Trim()))"
    [IO.File]::WriteAllText("$i\wine-$Name.txt", "$msg`n"); $msg; exit 1
}
[IO.File]::WriteAllText("$i\wine-$Name.txt", (($o -join "`n") + "`n"))
$chk = & "$i\check-shim-1217.ps1" -Out "$i\wine-$Name.txt" -Zip "$x\xamlshim-$Zip-win-$Arch.zip" -Want $Want -Nonce $nonce; $chk
if ($chk -notmatch '^shim ok') { exit 1 }
$o | Where-Object { $_ -match "^($Session|mem|phase)|focus at start|xception|^== bx36|^bx36" } | Select-Object -First 60
exit 0
