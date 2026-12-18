# 单独启动 32 位 Windows PowerShell 运行。只加载指定安装目录中的原生解码库。
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$BinDir
)

$ErrorActionPreference = 'Stop'
if ([IntPtr]::Size -ne 4) {
    throw '请使用 SysWOW64 下的 32 位 Windows PowerShell。'
}

# 传统 QQ 使用的原生接口依赖 x86 调用约定。仅在研究记录所列的版本上验证过。
$source = @'
using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

namespace QQTweaks {
    public static class ImageProbe {
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        private static extern IntPtr LoadLibraryExW(string name, IntPtr file, uint flags);

        public static void Load(string bin) {
            // 依赖只从目标 DLL 所在目录和系统目录解析。
            const uint DLL_LOAD_DIR = 0x100, SYSTEM32 = 0x800;
            foreach (var dll in new[] {"arkIOStub.dll", "arkImage.dll", "xImage.dll"}) {
                if (LoadLibraryExW(Path.Combine(bin, dll), IntPtr.Zero, DLL_LOAD_DIR | SYSTEM32) == IntPtr.Zero)
                    throw new Win32Exception();
            }
        }

        [DllImport("arkIOStub.dll", CallingConvention=CallingConvention.Cdecl)]
        private static extern IntPtr cfileStubCreate(byte[] path, int mode);
        [DllImport("arkIOStub.dll", CallingConvention=CallingConvention.Cdecl)]
        private static extern void cfileStubDelete(IntPtr file);
        [DllImport("arkImage.dll", CallingConvention=CallingConvention.Cdecl)]
        private static extern int arkGetImageType(IntPtr file);
        [DllImport("arkImage.dll", CallingConvention=CallingConvention.Cdecl)]
        private static extern int arkCreateDecoder(IntPtr decoder);
        [DllImport("arkImage.dll", CallingConvention=CallingConvention.Cdecl)]
        private static extern int arkReadImageInfo(IntPtr decoder);
        [DllImport("arkImage.dll", CallingConvention=CallingConvention.Cdecl)]
        private static extern void arkDestroyDecoder(IntPtr decoder);

        // 以下入口使用安装包 xImage.dll 的 C++ 成员函数导出名。
        [DllImport("xImage.dll", CallingConvention=CallingConvention.ThisCall, ExactSpelling=true, EntryPoint="??0CxImage@@QAE@K@Z")]
        private static extern IntPtr Init(IntPtr self, uint type);
        [DllImport("xImage.dll", CallingConvention=CallingConvention.ThisCall, ExactSpelling=true, EntryPoint="??1CxImage@@UAE@XZ")]
        private static extern void Destroy(IntPtr self);
        [DllImport("xImage.dll", CallingConvention=CallingConvention.ThisCall, ExactSpelling=true, EntryPoint="?Decode@CxImage@@QAE_NPAEKK@Z")]
        private static extern byte Decode(IntPtr self, byte[] data, uint length, uint type);
        [DllImport("xImage.dll", CallingConvention=CallingConvention.ThisCall, ExactSpelling=true, CharSet=CharSet.Unicode, EntryPoint="?Load@CxImage@@QAE_NPB_WK@Z")]
        private static extern byte LoadFile(IntPtr self, string path, uint type);
        [DllImport("xImage.dll", CallingConvention=CallingConvention.ThisCall, ExactSpelling=true, EntryPoint="?IsValid@CxImage@@QBE_NXZ")]
        private static extern byte IsValid(IntPtr self);
        [DllImport("xImage.dll", CallingConvention=CallingConvention.ThisCall, ExactSpelling=true, EntryPoint="?GetWidth@CxImage@@QBEKXZ")]
        private static extern uint Width(IntPtr self);
        [DllImport("xImage.dll", CallingConvention=CallingConvention.ThisCall, ExactSpelling=true, EntryPoint="?GetHeight@CxImage@@QBEKXZ")]
        private static extern uint Height(IntPtr self);

        // arkImage.dll 9.7.21.903 的初始化例程清零 0x54 字节，输入流指针位于 +0x48。
        public static bool ReadInfo(string path, out int type) {
            var file = cfileStubCreate(Encoding.UTF8.GetBytes(path + "\0"), 0);
            if (file == IntPtr.Zero) throw new IOException("cfileStubCreate failed");
            try {
                type = arkGetImageType(file);
                var decoder = Marshal.AllocHGlobal(0x54);
                try {
                    if (arkCreateDecoder(decoder) == 0) throw new InvalidOperationException("arkCreateDecoder failed");
                    try {
                        Marshal.WriteIntPtr(decoder, 0x48, file);
                        return arkReadImageInfo(decoder) != 0;
                    } finally { arkDestroyDecoder(decoder); }
                } finally { Marshal.FreeHGlobal(decoder); }
            } finally { cfileStubDelete(file); }
        }

        // 分开测字节解码和文件加载，避免把扩展名的影响归结为图片内容。
        public static bool ReadPixels(byte[] data, out uint width, out uint height) {
            return CheckImage(image => Decode(image, data, (uint)data.Length, 0), out width, out height);
        }

        public static bool ReadFile(string path, out uint width, out uint height) {
            return CheckImage(image => LoadFile(image, path, 0), out width, out height);
        }

        // 两种入口各用新的 CxImage 对象，避免上一次解码的结果干扰本次测量。
        // 为不透明的 CxImage 对象预留和原实验相同的独立空间。像素由库自己分配。
        private static bool CheckImage(Func<IntPtr, byte> read, out uint width, out uint height) {
            var image = Marshal.AllocHGlobal(65536);
            try {
                Init(image, 0);
                try {
                    bool decoded = read(image) != 0;
                    bool valid = IsValid(image) != 0;
                    width = Width(image);
                    height = Height(image);
                    return decoded && valid;
                } finally { Destroy(image); }
            } finally { Marshal.FreeHGlobal(image); }
        }
    }
}
'@

# 两份 16×16 纯色测试数据由 FFmpeg 的 color 输入编码，不使用 QQ 缓存。
$samples = [ordered]@{
    jpg = '/9j/4AAQSkZJRgABAgAAAQABAAD//gAQTGF2YzYzLjI0LjEwMAD/2wBDAAgEBAQEBAUFBQUFBQYGBgYGBgYGBgYGBgYHBwcICAgHBwcGBgcHCAgICAkJCQgICAgJCQoKCgwMCwsODg4RERT/xABMAAEBAAAAAAAAAAAAAAAAAAAABAEBAQAAAAAAAAAAAAAAAAAABQYQAQAAAAAAAAAAAAAAAAAAAAARAQAAAAAAAAAAAAAAAAAAAAD/wAARCAAQABADASIAAhEAAxEA/9oADAMBAAIRAxEAPwCEA+kX/9k='
    webp = 'UklGRjYAAABXRUJQVlA4ICoAAACQAQCdASoQABAAAgA0JaACdLoAA5gA/uLgv7gzPq6pn/ylfuy9JOjwAAA='
}

$bin = (Get-Item -LiteralPath $BinDir).FullName
$tempRoot = Join-Path (Split-Path -Parent $PSScriptRoot) '.tmp'
$work = [IO.Directory]::CreateDirectory((Join-Path $tempRoot ([guid]::NewGuid().ToString('N')))).FullName
$oldTemp, $oldTmp = $env:TEMP, $env:TMP
try {
    $env:TEMP = $env:TMP = $work
    Add-Type -TypeDefinition $source
    [QQTweaks.ImageProbe]::Load($bin)
    Add-Type -AssemblyName PresentationCore

    # 用系统解码器读取同一份 WebP，再通过 PNG 检查 QQ 的兼容路径。
    $stream = [IO.MemoryStream]::new([Convert]::FromBase64String($samples.webp), $false)
    $target = [IO.MemoryStream]::new()
    try {
        $decoder = [Windows.Media.Imaging.BitmapDecoder]::Create($stream, 'PreservePixelFormat', 'OnLoad')
        $encoder = [Windows.Media.Imaging.PngBitmapEncoder]::new()
        $encoder.Frames.Add([Windows.Media.Imaging.BitmapFrame]::Create([Windows.Media.Imaging.BitmapSource]$decoder.Frames[0]))
        $encoder.Save($target)
        $samples.png = [Convert]::ToBase64String($target.ToArray())
        # 群聊中观察到扩展名为 .jpg 的 PNG 缩略图，复用同一份字节做对照。
        $samples['png-as-jpg'] = $samples.png
    } finally {
        $stream.Dispose()
        $target.Dispose()
    }

    foreach ($format in $samples.Keys) {
        $bytes = [Convert]::FromBase64String($samples[$format])
        $name = if ($format -eq 'png-as-jpg') { 'sample.jpg' } else { "sample.$format" }
        $file = Join-Path $work $name
        try {
            [IO.File]::WriteAllBytes($file, $bytes)
            [int]$type = 0
            [uint32]$width = [uint32]$height = 0
            [uint32]$fileWidth = [uint32]$fileHeight = 0
            $info = [QQTweaks.ImageProbe]::ReadInfo($file, [ref]$type)
            $pixels = [QQTweaks.ImageProbe]::ReadPixels($bytes, [ref]$width, [ref]$height)
            $fromFile = [QQTweaks.ImageProbe]::ReadFile($file, [ref]$fileWidth, [ref]$fileHeight)
            [pscustomobject]@{
                Format = $format
                ArkType = $type
                ArkInfo = $info
                XImageValid = $pixels
                Width = $width
                Height = $height
                XImageFromFile = $fromFile
                FileWidth = $fileWidth
                FileHeight = $fileHeight
            }
        } finally {
            [IO.File]::Delete($file)
        }
    }
} finally {
    $env:TEMP, $env:TMP = $oldTemp, $oldTmp
    [IO.Directory]::Delete($work)
}
