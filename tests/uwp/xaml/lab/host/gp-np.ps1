# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
param([switch]$NoEdit, [switch]$NoProbe)
$u='D:\DeepThought\uno-xbg'; $i='D:\WSL\g4b2-xfer\items'; $t='D:\DeepThought\wt-titlebar\tests\uwp\xaml\cx-probe'; $s='C:\Users\Owner\AppData\Local\Temp\claude\f10dd599a76cdd8a\cc6dd05f-7e73-49f2-be6b-aa4119777252\scratchpad'
if (-not $NoEdit) { python "$i\gp.py"; if ($LASTEXITCODE) { exit 0 } }
if (-not $NoProbe) {
  foreach ($p in 'x64','Win32') { & "$t\build.ps1" -Platform $p -Thumbprint 'E0F4CA62442CBDFD948AD938739BEE8B2932C233' > "$i\build-$p.log"; Select-String -Path "$i\build-$p.log" -Pattern 'error ' | Select-Object -First 8 | ForEach-Object Line }
  $v=([xml](Get-Content "$t\Package.appxmanifest")).Package.Identity.Version; $n=$v.Split('.')[2]
  Get-ChildItem "$t\build\package" -Recurse -Filter "XamlProbe_${v}_*.msix" | ForEach-Object Name
  $r=[IO.File]::ReadAllText("$i\itrun.ps1"); $r=$r -replace 'iprobe\d+-',"iprobe$n-" -replace '1\.0\.\d+\.0',$v; [IO.File]::WriteAllText("$i\itrun.ps1",$r)
}
& "$i\build-np.ps1" > "$i\build-shim.log"; Get-Content "$i\build-shim.log" | Select-String 'rc|failed|error' | Select-Object -First 14 | ForEach-Object Line
foreach ($f in 'selftest-acc.txt','selftest-x86.txt') { Get-Content "$s\$f" | Select-String 'grouped|follows|FAIL|\d failed' | ForEach-Object Line }
exit 0
