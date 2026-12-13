# SPDX-License-Identifier: GPL-2.0-or-later
#
# Which token rights does OpenProcessToken grant on a protected process, for an elevated caller with SeDebugPrivilege that
# holds only a QUERY_LIMITED process handle? Black-box: it opens the process and its token, then closes both.
# Without -Inner the script runs itself again elevated (the UAC prompt has to be accepted) and prints that run's output.
param([switch]$Inner)
if (-not $Inner) {
    $out = Join-Path $env:PUBLIC 'wex-pp-token.txt'
    Remove-Item $out -ErrorAction SilentlyContinue
    $cmd = "& '" + $MyInvocation.MyCommand.Path + "' -Inner *>&1 | Out-File $out -Encoding ASCII; 'DONE' | Out-File $out -Append -Encoding ASCII"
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
public static class WexTok {
    [StructLayout(LayoutKind.Sequential, Pack=1)] public struct TP { public int Count; public long Luid; public int Attr; }
    [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint a, bool i, uint pid);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] public static extern IntPtr GetCurrentProcess();
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool OpenProcessToken(IntPtr p, uint a, out IntPtr t);
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern bool LookupPrivilegeValue(string s, string n, out long l);
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool AdjustTokenPrivileges(IntPtr t, bool d, ref TP n, int l, IntPtr p, IntPtr r);
    [DllImport("ntdll.dll")] public static extern int NtQueryInformationProcess(IntPtr h, int cls, out uint info, int len, out int ret);
    public static int Enable(string name) {
        IntPtr t; long luid;
        if (!OpenProcessToken(GetCurrentProcess(), 0x28, out t)) return Marshal.GetLastWin32Error();
        if (!LookupPrivilegeValue(null, name, out luid)) return Marshal.GetLastWin32Error();
        TP tp = new TP(); tp.Count = 1; tp.Luid = luid; tp.Attr = 2;
        AdjustTokenPrivileges(t, false, ref tp, 0, IntPtr.Zero, IntPtr.Zero);
        return Marshal.GetLastWin32Error();
    }
    // protection byte (class 61): bits 0-2 type (0 none, 1 light, 2 full), bits 4-7 signer; -1 if the query failed
    public static long Protection(IntPtr h) {
        uint v; int ret;
        int st = NtQueryInformationProcess(h, 61, out v, 4, out ret);
        return st == 0 ? (long)(v & 0xFF) : -1;
    }
}
'@

"os: " + [Environment]::OSVersion.Version + "  user: " + (whoami)
"SeDebugPrivilege enable result (0 = enabled): " + [WexTok]::Enable('SeDebugPrivilege')

$tok = [ordered]@{
    ASSIGN_PRIMARY = 0x1; DUPLICATE = 0x2; IMPERSONATE = 0x4; QUERY = 0x8; QUERY_SOURCE = 0x10; ADJUST_PRIVILEGES = 0x20
    ADJUST_GROUPS = 0x40; ADJUST_DEFAULT = 0x80; ADJUST_SESSIONID = 0x100; READ_CONTROL = 0x20000; MAXIMUM_ALLOWED = 0x2000000
}
$targets = @(@{ name = 'System'; pid = 4 })
foreach ($n in 'smss', 'csrss', 'wininit', 'services', 'MsMpEng', 'lsass', 'explorer') {
    $p = Get-Process -Name $n -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($p) { $targets += @{ name = $n; pid = $p.Id } } else { "no process named $n" }
}
$targets += @{ name = 'self'; pid = $PID }

foreach ($t in $targets) {
    # QUERY_LIMITED (0x1000) alone, then QUERY_LIMITED|QUERY_INFORMATION (0x1400) for comparison
    foreach ($pa in 0x1000, 0x1400) {
        $h = [WexTok]::OpenProcess([uint32]$pa, $false, [uint32]$t.pid)
        $label = "$($t.name) pid $($t.pid) proc=0x{0:x}" -f $pa
        if ($h -eq [IntPtr]::Zero) { "ROW $label | process open fail err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())"; continue }
        "ROW $label | process open ok, protection byte 0x{0:x}" -f [WexTok]::Protection($h)
        foreach ($r in $tok.GetEnumerator()) {
            $th = [IntPtr]::Zero
            if ([WexTok]::OpenProcessToken($h, [uint32]$r.Value, [ref]$th)) { "ROW $label token $($r.Key) | ok"; [void][WexTok]::CloseHandle($th) }
            else { "ROW $label token $($r.Key) | fail err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        }
        [void][WexTok]::CloseHandle($h)
    }
}
