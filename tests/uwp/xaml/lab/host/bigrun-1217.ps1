# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# U1 guest: the big and focus sessions of probe 1.0.59.0 with xamlshim-<Zip>, x64 (big and focus) and x86 (focus)
param([int]$n=360, [string]$Zip='itc')
$i='D:\WSL\g4b2-xfer\items'; $x='D:\WSL\g4b2-xfer'
& { $ErrorActionPreference='Continue'
foreach ($a in 'x64','x86') { & "$x\u1push.ps1" "xamlshim-$Zip-win-$a.zip" "xamlshim-$Zip-win-$a.zip" | Out-Null }
$runs = @(@('x64','biglistnobivkeys1000'),@('x86','biglistnobivkeys1000'),@('x64','biglistnobiv1000'),@('x86','biglistnobiv1000'),@('x64','biglistdellast1000'),@('x86','biglistdellast1000'),@('x64','biglistdel1000'),@('x64','biglistheld1000'),@('x64','biglistmove1000'),@('x64','biglistkeys1000'),@('x64','biglistwheel1000'),@('x86','biglistdel1000'),@('x86','biglistheld1000'),@('x86','biglistmove1000'),@('x86','biglistkeys1000'),@('x86','biglistwheel1000'))
foreach ($r in $runs) { $name="tbr$n"; $n++; "### $($r[1]) $($r[0]) ($name)"; & "$i\itrun-big-1217.ps1" -Name $name -Arch $r[0] -Zip $Zip -Session $r[1] }
& "$x\u1run.ps1" mrck.sh 2>&1 | Select-Object -Last 1 }
exit 0
