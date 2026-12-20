# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
param([string]$Name, [string]$Arch = 'x64', [string]$Zip = 'tb', [string]$Session = 'bigtiles5000', [string]$GuestEnv = '')
# U1 guest: one of the probe's 1.0.76.0 sessions (big*, focus*) with the shim's resident memory each second (mem lines)
$x='D:\WSL\g4b2-xfer'; $i="$x\items"
$s=[IO.File]::ReadAllText("$x\fs-guest.sh")
$s=$s.Replace('xamlshim-tb-win-',"xamlshim-$Zip-win-").Replace('/fullscreen.txt',"/$Session.txt").Replace('xprobe-$arch.tar','iprobe-$arch.tar').Replace("'titlebar exit'","'$Session exit'").Replace('title bar|caption|xception','xception|handler returned|focus at start')
# the pointer parked in the screen's far corner, away from the probe's window, before it starts (no pointer input to it)
$s=$s.Replace('WINEDEBUG=-all', 'WINEDEBUG=-all' + $(if ($GuestEnv) { ' ' + $GuestEnv } else { '' }) + "`n" + 'xdotool mousemove 1279 760 2>/dev/null || true')
$a=$s.IndexOf('(for i in $(seq 200)'); $b=$s.IndexOf('for i in $(seq 90)'); $s=$s.Substring(0,$a)+$s.Substring($b).Replace('kill $shooter','true')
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
$s=$s.Replace('for i in $(seq 90)', $sampler.Replace("`r`n","`n").TrimEnd() + "`n" + 'for i in $(seq 90)').Replace('echo done > phase', 'kill $sampler; cat mem.txt >> summary; echo done > phase')
$s=$s.Replace('timeout 120 ','timeout 200 ')
$s=$s.Replace('cp "$user/AppData/Local/Temp/xamlshim.txt" shim.txt', 'cp "$user/AppData/Local/Temp/xamlshim.txt" shim.txt; echo "== bx36" >> summary; cat "$user/AppData/Local/Temp/bx36.txt" >> summary 2>&1')
[IO.File]::WriteAllText("$x\it-guest.sh",$s)
if (-not (Test-Path "$i\iprobe76-$Arch.tar")) {
    $d="$i\pk-$Arch"; New-Item -ItemType Directory -Force $d | Out-Null
    $pa = if ($Arch -eq 'x86') { 'Win32' } else { 'x64' }
    Copy-Item "D:\DeepThought\wt-titlebar\tests\uwp\xaml\cx-probe\build\package\XamlProbe_1.0.76.0_${pa}_Test\XamlProbe_1.0.76.0_$pa.msix" "$d\probe.msix" -Force
    $v = Get-ChildItem "D:\DeepThought\wt-titlebar\tests\uwp\xaml\cx-probe\build\package\XamlProbe_1.0.76.0_${pa}_Test\Dependencies\$Arch" -Filter '*VCLibs*' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $v) { $v = Get-ChildItem 'C:\Program Files (x86)\Microsoft SDKs\Windows Kits\10\ExtensionSDKs\Microsoft.VCLibs\14.0\Appx\Retail' -Recurse -Filter '*.appx' | Where-Object FullName -match "\\$Arch\\" | Select-Object -First 1 }
    Copy-Item $v.FullName "$d\vclibs.appx" -Force
    tar.exe -cf "$x\iprobe-$Arch.tar" -C $d probe.msix vclibs.appx; Copy-Item "$x\iprobe-$Arch.tar" "$i\iprobe76-$Arch.tar"
}
Copy-Item "$i\iprobe76-$Arch.tar" "$x\iprobe-$Arch.tar" -Force
& "$x\u1push.ps1" "iprobe-$Arch.tar" "iprobe-$Arch.tar" | Out-Null
& "$x\u1run.ps1" tb-wmstart.sh | Select-Object -First 1
& "$x\u1run.ps1" it-guest.sh "$Name $Arch"
for ($k = 0; $k -lt 6; $k++) { $o = & "$x\u1run.ps1" it-guest.sh "$Name $Arch wait"; if (($o -join ' ') -match 'phase: (done|failed)') { break } }
& "$x\u1run.ps1" tb-wmstart.sh stop | Out-Null
& "$x\u1push.ps1" wsk-1217.sh wsk-1217.sh | Out-Null; & "$x\u1run.ps1" wsk-1217.sh $Name | Out-Null
[IO.File]::WriteAllText("$i\wine-$Name.txt", (($o -join "`n") + "`n"))
$chk = & "$i\check-shim-1217.ps1" -Out "$i\wine-$Name.txt" -Zip "$x\xamlshim-$Zip-win-$Arch.zip"; $chk
if ($chk -notmatch '^shim ok') { exit 1 }
$o | Where-Object { $_ -match "^($Session|mem|phase)|focus at start|xception" } | Select-Object -First 60
exit 0
