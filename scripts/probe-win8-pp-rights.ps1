# SPDX-License-Identifier: GPL-2.0-or-later
#
# Which OpenProcess rights does Windows 8 (build 9200) grant on its own protected processes, compared with an ordinary
# process? Run it with scripts/win8-lab.sh run. Black-box: it only calls OpenProcess and closes the handle.
param([switch]$Inner)
# Without -Inner the script runs itself again elevated (the UAC prompt has to be accepted), and prints that run's output.
if (-not $Inner) {
    $out = 'C:\Users\Public\wex-pp-rights.txt'
    Remove-Item $out -ErrorAction SilentlyContinue
    $cmd = "& '" + $MyInvocation.MyCommand.Path + "' -Inner *>&1 | Out-File $out -Encoding ASCII; 'DONE' | Out-File $out -Append -Encoding ASCII"
    # no -Wait: a non-elevated parent may not wait on an elevated child
    Start-Process powershell -Verb RunAs -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', $cmd
    for ($i = 0; $i -lt 120; $i++) {
        Start-Sleep 1
        if ((Test-Path $out) -and ((Get-Content $out -ErrorAction SilentlyContinue) -contains 'DONE')) { break }
    }
    if (Test-Path $out) { Get-Content $out } else { 'elevated run produced no output (UAC declined or timed out)' }
    return
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class WexOp {
    [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
}
'@

$rights = [ordered]@{
    TERMINATE = 0x1; CREATE_THREAD = 0x2; VM_OPERATION = 0x8; VM_READ = 0x10; VM_WRITE = 0x20; DUP_HANDLE = 0x40
    CREATE_PROCESS = 0x80; SET_QUOTA = 0x100; SET_INFORMATION = 0x200; QUERY_INFORMATION = 0x400
    SUSPEND_RESUME = 0x800; QUERY_LIMITED = 0x1000; SET_LIMITED = 0x2000
    DELETE = 0x10000; READ_CONTROL = 0x20000; WRITE_DAC = 0x40000; WRITE_OWNER = 0x80000; SYNCHRONIZE = 0x100000
    MAXIMUM_ALLOWED = 0x2000000; ALL_ACCESS = 0x1FFFFF
}

"os: " + [Environment]::OSVersion.Version + "  user: " + (whoami)
$wi = [Security.Principal.WindowsIdentity]::GetCurrent()
"integrity/elevated: " + ([Security.Principal.WindowsPrincipal]$wi).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)

# the processes to look at: System (pid 4), audiodg if it exists, and two ordinary ones as the control
$targets = @(@{ name = 'System'; pid = 4 })
foreach ($n in 'audiodg', 'smss', 'csrss', 'explorer') {
    $p = Get-Process -Name $n -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($p) { $targets += @{ name = $n; pid = $p.Id } } else { "no process named $n" }
}
foreach ($n in 'lsass', 'services', 'wininit', 'MsMpEng') {
    $p = Get-Process -Name $n -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($p) { $targets += @{ name = $n; pid = $p.Id } }
}
$targets += @{ name = 'self'; pid = $PID }

function Show-Matrix($label) {
    foreach ($t in $targets) {
        "=== $label $($t.name) pid $($t.pid)"
        foreach ($r in $rights.GetEnumerator()) {
            $h = [WexOp]::OpenProcess([uint32]$r.Value, $false, [uint32]$t.pid)
            if ($h -ne [IntPtr]::Zero) { "ROW $label $($t.name) $($r.Key) | ok"; [void][WexOp]::CloseHandle($h) }
            else { "ROW $label $($t.name) $($r.Key) | fail err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        }
    }
}

Show-Matrix 'plain'

# SeDebugPrivilege bypasses a process's security descriptor but not process protection: opens that now succeed were
# blocked by the descriptor, opens that still fail are blocked by something else (protection).
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class WexPriv {
    [StructLayout(LayoutKind.Sequential, Pack=1)] public struct TP { public int Count; public long Luid; public int Attr; }
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool OpenProcessToken(IntPtr p, uint a, out IntPtr t);
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern bool LookupPrivilegeValue(string s, string n, out long l);
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool AdjustTokenPrivileges(IntPtr t, bool d, ref TP n, int l, IntPtr p, IntPtr r);
    [DllImport("kernel32.dll")] public static extern IntPtr GetCurrentProcess();
    public static int Enable(string name) {
        IntPtr t; long luid;
        if (!OpenProcessToken(GetCurrentProcess(), 0x28, out t)) return Marshal.GetLastWin32Error();
        if (!LookupPrivilegeValue(null, name, out luid)) return Marshal.GetLastWin32Error();
        TP tp = new TP(); tp.Count = 1; tp.Luid = luid; tp.Attr = 2;
        AdjustTokenPrivileges(t, false, ref tp, 0, IntPtr.Zero, IntPtr.Zero);
        return Marshal.GetLastWin32Error();   // 0 = enabled, 1300 = not held
    }
}
'@
"SeDebugPrivilege enable result (0 = enabled, 1300 = not held): " + [WexPriv]::Enable('SeDebugPrivilege')
Show-Matrix 'debug'
