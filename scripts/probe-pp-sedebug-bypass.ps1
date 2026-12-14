# SPDX-License-Identifier: GPL-2.0-or-later
#
# Does SeDebugPrivilege bypass a process's security descriptor in OpenProcess, and does it change what is granted on a
# protected process? Control: an ordinary child process whose DACL is empty (denies everyone). Run it as SYSTEM or from an
# elevated administrator on a Windows host or the Windows 8 VM. Black-box: it only calls documented APIs on its own child
# and OpenProcess on System; it closes every handle.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class WexSd {
    [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] public static extern IntPtr GetCurrentProcess();
    [DllImport("ntdll.dll")] public static extern int NtQueryObject(IntPtr h, int cls, byte[] buf, int len, out int ret);
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool SetKernelObjectSecurity(IntPtr h, uint info, IntPtr sd);
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    public static extern bool ConvertStringSecurityDescriptorToSecurityDescriptor(string s, uint rev, out IntPtr sd, IntPtr size);
    [StructLayout(LayoutKind.Sequential, Pack=1)] public struct TP { public int Count; public long Luid; public int Attr; }
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool OpenProcessToken(IntPtr p, uint a, out IntPtr t);
    [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern bool LookupPrivilegeValue(string s, string n, out long l);
    [DllImport("advapi32.dll", SetLastError=true)] public static extern bool AdjustTokenPrivileges(IntPtr t, bool d, ref TP n, int l, IntPtr p, IntPtr r);
    // attr 2 = enable, 0 = disable; returns 0 when done, 1300 when the privilege is not held
    public static int SetPriv(string name, int attr) {
        IntPtr t; long luid;
        if (!OpenProcessToken(GetCurrentProcess(), 0x28, out t)) return Marshal.GetLastWin32Error();
        if (!LookupPrivilegeValue(null, name, out luid)) return Marshal.GetLastWin32Error();
        TP tp = new TP(); tp.Count = 1; tp.Luid = luid; tp.Attr = attr;
        AdjustTokenPrivileges(t, false, ref tp, 0, IntPtr.Zero, IntPtr.Zero);
        int e = Marshal.GetLastWin32Error(); CloseHandle(t); return e;
    }
    public static long Granted(IntPtr h) {
        byte[] b = new byte[56]; int r;
        if (NtQueryObject(h, 0, b, 56, out r) != 0) return -1;
        return BitConverter.ToUInt32(b, 4);
    }
    public static bool EmptyDacl(IntPtr h) {
        IntPtr sd;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptor("D:", 1, out sd, IntPtr.Zero)) return false;
        return SetKernelObjectSecurity(h, 4, sd);
    }
}
'@

function Try-Open($label, $pid_, $access) {
    $h = [WexSd]::OpenProcess([uint32]$access, $false, [uint32]$pid_)
    if ($h -ne [IntPtr]::Zero) {
        "ROW {0} access=0x{1:x} | ok granted=0x{2:x}" -f $label, $access, [WexSd]::Granted($h)
        [void][WexSd]::CloseHandle($h)
    } else {
        "ROW {0} access=0x{1:x} | fail err={2}" -f $label, $access, [Runtime.InteropServices.Marshal]::GetLastWin32Error()
    }
}

"os: " + [Environment]::OSVersion.Version + "  user: " + (whoami)
$child = Start-Process -FilePath cmd.exe -ArgumentList '/c', 'ping -n 900 127.0.0.1 >nul' -PassThru -WindowStyle Hidden
Start-Sleep 2
$hw = [WexSd]::OpenProcess(0x40000, $false, [uint32]$child.Id)   # WRITE_DAC
"child pid $($child.Id) WRITE_DAC open: " + ($hw -ne [IntPtr]::Zero)
"empty DACL set on the child: " + [WexSd]::EmptyDacl($hw)
[void][WexSd]::CloseHandle($hw)

$cases = @(@('child-emptyDACL', $child.Id), @('System', 4))
foreach ($state in @(@('sedebug-OFF', 0), @('sedebug-ON', 2))) {
    "=== $($state[0]): privilege change result " + [WexSd]::SetPriv('SeDebugPrivilege', $state[1]) + " (0 = done, 1300 = not held)"
    foreach ($c in $cases) {
        foreach ($acc in @(0x1FFFFF, 0x2000000, 0x1000, 0x40)) {
            Try-Open ("{0} {1}" -f $state[0], $c[0]) $c[1] $acc
        }
    }
}
Stop-Process -Id $child.Id -Force -ErrorAction SilentlyContinue
