# 在 64 位 PowerShell 中观测传统 QQ。只查询进程信息，不读取内存内容。
[CmdletBinding()]
param()

if ([IntPtr]::Size -ne 8) {
    throw '请在 64 位 PowerShell 7 中运行此脚本。'
}

if (-not ('QQTweaks.ResourceProbe' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace QQTweaks {
    public static class ResourceProbe {
        // 调用方为 64 位，MEMORY_BASIC_INFORMATION 按调用方的指针宽度布局。
        [StructLayout(LayoutKind.Sequential)]
        private struct MemoryInfo {
            public long Address, AllocationBase;
            public uint AllocationProtect;
            public ushort PartitionId;
            public long Size;
            public uint State, Protect, Type;
        }

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern SafeProcessHandle OpenProcess(uint access, bool inherit, int pid);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool IsWow64Process(SafeProcessHandle process, out bool wow64);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern long VirtualQueryEx(SafeProcessHandle process, IntPtr address,
            out MemoryInfo info, long length);
        [DllImport("user32.dll")]
        private static extern uint GetGuiResources(SafeProcessHandle process, uint flag);

        // 对本次启用 LARGE_ADDRESS_AWARE 的 x86 客户端统计 4 GiB 地址范围。
        // 总空闲量包含小碎片，最大块按 Windows 的 64 KiB 分配粒度对齐起点。
        public static void Measure(int pid, out long free, out long largest,
            out uint gdi, out uint gdiPeak, out uint user, out uint userPeak) {
            const uint PROCESS_QUERY_INFORMATION = 0x400, MEM_FREE = 0x10000;
            const long granularity = 65536, limit = (1L << 32) - granularity;
            using (var process = OpenProcess(PROCESS_QUERY_INFORMATION, false, pid)) {
                if (process.IsInvalid) throw new Win32Exception();
                bool wow64;
                if (!IsWow64Process(process, out wow64)) throw new Win32Exception();
                if (!wow64) throw new NotSupportedException("Expected a WOW64 QQ process.");
                gdi = GetGuiResources(process, 0);
                user = GetGuiResources(process, 1);
                gdiPeak = GetGuiResources(process, 2);
                userPeak = GetGuiResources(process, 4);
                free = largest = 0;
                var length = Marshal.SizeOf(typeof(MemoryInfo));
                for (long address = granularity; address < limit;) {
                    MemoryInfo info;
                    if (VirtualQueryEx(process, (IntPtr)address, out info, length) == 0)
                        throw new Win32Exception();
                    long end = Math.Min(limit, info.Address + info.Size);
                    if (info.State == MEM_FREE) {
                        free += end - address;
                        long aligned = (address + granularity - 1) & ~(granularity - 1);
                        largest = Math.Max(largest, end - aligned);
                    }
                    address = end;
                }
            }
        }
    }
}
'@
}

foreach ($qq in Get-Process -Name QQ -ErrorAction SilentlyContinue) {
    [long]$free = [long]$largest = 0
    [uint32]$gdi = [uint32]$gdiPeak = [uint32]$user = [uint32]$userPeak = 0
    try {
        [QQTweaks.ResourceProbe]::Measure($qq.Id, [ref]$free, [ref]$largest,
            [ref]$gdi, [ref]$gdiPeak, [ref]$user, [ref]$userPeak)
        [pscustomobject]@{
            Time = [DateTimeOffset]::Now.ToString('o')
            ProcessId = $qq.Id
            GDI = $gdi
            GDIPeak = $gdiPeak
            USER = $user
            USERPeak = $userPeak
            FreeMiB = [math]::Round($free / 1MB, 2)
            LargestFreeMiB = [math]::Round($largest / 1MB, 2)
        }
    } catch {
        Write-Error "QQ PID $($qq.Id) - $($_.Exception.GetBaseException().Message)"
    }
}
