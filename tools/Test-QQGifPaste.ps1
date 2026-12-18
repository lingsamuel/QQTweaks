# 在独立的 x86 测试进程中观察 QQ 交给编辑器的图片路径或文件事件。
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$BinDir
)

$ErrorActionPreference = 'Stop'
if ([IntPtr]::Size -ne 4) { throw '请使用 SysWOW64 下的 32 位 Windows PowerShell。' }
$root = Split-Path -Parent $PSScriptRoot
$bin = (Get-Item -LiteralPath $BinDir).FullName
# 分派器和动画对象使用 AFCtrl 内部地址，只能在已核对的模块布局上回放。
$manifest = Join-Path $root 'docs\research\2026-12-19\modules.sha256'
$expected = (Get-Content -LiteralPath $manifest | Where-Object { $_ -match '  AFCtrl\.dll$' }) -split ' '
if ((Get-FileHash -LiteralPath (Join-Path $bin 'AFCtrl.dll')).Hash -ne $expected[0]) {
    throw 'AFCtrl.dll 与测试布局不匹配。'
}

$source = @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using Com = System.Runtime.InteropServices.ComTypes;

namespace QQTweaks {
    public static class GifPaste {
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern IntPtr LoadLibraryExW(string path, IntPtr reserved, int flags);
        [DllImport("kernel32.dll")]
        static extern IntPtr GlobalAlloc(int flags, int size);
        [DllImport("kernel32.dll")]
        static extern IntPtr GlobalLock(IntPtr handle);
        [DllImport("kernel32.dll")]
        static extern bool GlobalUnlock(IntPtr handle);
        [DllImport("kernel32.dll")]
        static extern IntPtr GlobalFree(IntPtr handle);
        [DllImport("user32.dll", CharSet=CharSet.Unicode)]
        static extern ushort RegisterClipboardFormatW(string name);
        [DllImport("shell32.dll", CharSet=CharSet.Unicode, PreserveSig=false)]
        static extern void SHCreateItemFromParsingName(string name, IntPtr ctx, ref Guid iid, out IntPtr item);
        [DllImport("shell32.dll", PreserveSig=false)]
        static extern void SHCreateDataObject(IntPtr folder, int count, IntPtr items, IntPtr inner,
                                             ref Guid iid, out Com.IDataObject data);

        [DllImport("Common.dll", CallingConvention=CallingConvention.Cdecl, CharSet=CharSet.Unicode,
            ExactSpelling=true, EntryPoint="?AddFileSystem@FS@@YAJW4FILESYSTEM_TYPE@@PB_W1HHH@Z")]
        static extern int AddFileSystem(int type, string path, string name, int a, int b, int c);
        [DllImport("Common.dll", CallingConvention=CallingConvention.ThisCall, CharSet=CharSet.Unicode,
            ExactSpelling=true, EntryPoint="??0CTXStringW@@QAE@PB_W@Z")]
        static extern IntPtr MakeString(IntPtr text, string path);
        [DllImport("Common.dll", CallingConvention=CallingConvention.ThisCall, ExactSpelling=true,
            EntryPoint="??1CTXStringW@@QAE@XZ")]
        static extern void FreeString(IntPtr text);
        [DllImport("AFUtil.dll", CallingConvention=CallingConvention.Cdecl, ExactSpelling=true,
            EntryPoint="?_GetDataGlobleData@Misc@Util@@YAPAXPAUIDataObject@@G@Z")]
        static extern IntPtr GetData(IntPtr data, ushort format);

        const ushort BitmapFormat = 2, Dib = 8, FileDrop = 15;
        static readonly Guid DataId = typeof(Com.IDataObject).GUID;
        static readonly ushort Rich = RegisterClipboardFormatW("QQ_Unicode_RichEdit_Format");
        static readonly ushort Gif = RegisterClipboardFormatW("GIF");
        static readonly ushort Html = RegisterClipboardFormatW("HTML Format");
        static readonly IntPtr Null = IntPtr.Zero;
        static readonly List<Delegate> callbacks = new List<Delegate>();
        static IntPtr af, editor;
        static string picture, upload;
        static int insertions;

        delegate int Bind(IntPtr self, IntPtr ctx, ref Guid kind, ref Guid iid, out IntPtr data);
        delegate int RefCount(IntPtr self);
        delegate int EditOption(IntPtr self, IntPtr value);
        delegate int Method(IntPtr self, IntPtr a, IntPtr b);
        delegate int Insert(IntPtr self, IntPtr info, IntPtr a, IntPtr b);
        delegate int Message(IntPtr self, int msg, IntPtr w, IntPtr l, IntPtr result);
        [UnmanagedFunctionPointer(CallingConvention.ThisCall)]
        delegate int Member(IntPtr self);
        [UnmanagedFunctionPointer(CallingConvention.ThisCall)]
        delegate int MemberArg(IntPtr self, IntPtr arg);

        static T Function<T>(IntPtr address) {
            return (T)(object)Marshal.GetDelegateForFunctionPointer(address, typeof(T));
        }
        static T Slot<T>(IntPtr obj, int offset) {
            return Function<T>(Marshal.ReadIntPtr(Marshal.ReadIntPtr(obj), offset));
        }

        // 从 Windows Shell 获取文件对象。不打开或写入系统剪贴板。
        static IntPtr FileObject(string path, Guid iid) {
            var itemId = new Guid("43826d1e-e718-42ee-bc55-a1e261c37bfe");
            var dataHandler = new Guid("b8c0bd9f-ed24-455c-83e6-d5390c4fe8c4");
            IntPtr item, data;
            SHCreateItemFromParsingName(path, Null, ref itemId, out item);
            try {
                Marshal.ThrowExceptionForHR(Slot<Bind>(item, 12)(item, Null, ref dataHandler, ref iid, out data));
                return data;
            } finally { Marshal.Release(item); }
        }

        static IntPtr Memory(byte[] bytes, int skip = 0) {
            var handle = GlobalAlloc(0x42, bytes.Length - skip);
            Marshal.Copy(bytes, skip, GlobalLock(handle), bytes.Length - skip);
            GlobalUnlock(handle);
            return handle;
        }

        // 让 Shell 管理介质的生命周期，交给 QQ 的是 IDataObject::GetData 返回的副本。
        static void Put(Com.IDataObject data, ushort id, IntPtr handle) {
            var medium = id == BitmapFormat ? Com.TYMED.TYMED_GDI : Com.TYMED.TYMED_HGLOBAL;
            var fmt = new Com.FORMATETC { cfFormat=(short)id, dwAspect=Com.DVASPECT.DVASPECT_CONTENT,
                                         lindex=-1, tymed=medium };
            var value = new Com.STGMEDIUM { tymed=medium, unionmember=handle };
            data.SetData(ref fmt, ref value, true);
            Marshal.ThrowExceptionForHR(data.QueryGetData(ref fmt));
        }

        static void Callback(int offset, Delegate fn) {
            callbacks.Add(fn);
            Marshal.WriteIntPtr(Marshal.ReadIntPtr(editor), offset, Marshal.GetFunctionPointerForDelegate(fn));
        }

        // 文件粘贴事件的 arFiles 与图片插入是两个独立出口，检查传递的路径本身。
        static int OnEvent(IntPtr self, IntPtr id, IntPtr fields) {
            if ((int)id != 0x3ea) return 0;
            var key = Marshal.StringToHGlobalAnsi("arFiles");
            var output = GlobalAlloc(0x40, 4);
            Slot<Method>(fields, 0xe8)(fields, key, output);
            var files = Marshal.ReadIntPtr(output);
            if (files != Null) {
                Marshal.WriteIntPtr(output, Null);
                Slot<Method>(files, 0x38)(files, Null, output);
                var first = Marshal.ReadIntPtr(output);
                upload = Marshal.PtrToStringUni(first);
                Marshal.FreeBSTR(first);
                Marshal.Release(files);
            }
            Marshal.FreeHGlobal(key);
            GlobalFree(output);
            return 0;
        }

        // 仅提供编辑器回调，窗口句柄保持为空。每轮复用同一个分派器，格式顺序由原库注册。
        static IntPtr CreateDispatcher() {
            editor = GlobalAlloc(0x40, 4);
            Marshal.WriteIntPtr(editor, GlobalAlloc(0x40, 0x56c));
            Callback(0, new Method(delegate(IntPtr self, IntPtr iid, IntPtr result) {
                if (iid != af + 0x296e48) return unchecked((int)0x80004002);
                Marshal.WriteIntPtr(result, self);
                return 0;
            }));
            Callback(4, new RefCount(delegate { return 2; }));
            Callback(8, new RefCount(delegate { return 1; }));
            Callback(0x3c, new Method(OnEvent));
            Callback(0x260, new EditOption(delegate { return 0; }));
            Callback(0x440, new EditOption(delegate(IntPtr self, IntPtr result) {
                Marshal.WriteInt32(result, 1);
                return 0;
            }));
            Callback(0x47c, new EditOption(delegate { return 0; }));
            Callback(0x498, new Message(delegate { return 0; }));
            Callback(0x568, new Insert(delegate(IntPtr self, IntPtr info, IntPtr a, IntPtr b) {
                picture = Marshal.PtrToStringUni(Marshal.ReadIntPtr(info, 4));
                ++insertions;
                return 0;
            }));
            var dispatcher = GlobalAlloc(0x40, 0x2c);
            Marshal.WriteIntPtr(dispatcher, 0x14, editor);
            Function<Member>(af + 0x15f15d)(dispatcher);
            return dispatcher;
        }

        // 将编辑器收到的原路径交回 AFCtrl 的 CxImage 动画对象，逐帧读取播放时长。
        static void CheckAnimation(string path) {
            var text = Marshal.AllocHGlobal(4);
            var image = Marshal.AllocHGlobal(0x18);
            MakeString(text, path);
            Function<Member>(af + 0x17b472)(image);
            try {
                Slot<MemberArg>(image, 4)(image, text);
                if (Marshal.ReadInt32(image, 8) != 3) throw new InvalidDataException("GIF frame count");
                for (int i = 0; i < 3; ++i) {
                    Slot<MemberArg>(image, 0x14)(image, (IntPtr)i);
                    if (Slot<Member>(image, 0xc)(image) != (i + 1) * 100)
                        throw new InvalidDataException("GIF frame delay");
                }
            } finally {
                Function<Member>(af + 0x17b488)(image);
                FreeString(text);
                Marshal.FreeHGlobal(image);
                Marshal.FreeHGlobal(text);
            }
        }

        static void Paste(IntPtr dispatcher, IntPtr data) {
            picture = upload = null;
            insertions = 0;
            Marshal.ThrowExceptionForHR(Function<Method>(af + 0x15e6f5)(dispatcher, data, Null));
        }

        static void CheckPaste(IntPtr dispatcher, IntPtr file, string path, Bitmap sample,
                               string name, ImageFormat expected, params ushort[] formats) {
            var iid = DataId;
            Com.IDataObject data;
            SHCreateDataObject(Null, 0, Null, Null, ref iid, out data);
            try {
                foreach (var id in formats) {
                    if (id == Rich) {
                        var xml = "<QQRichEditFormat><Info version=\"1001\"></Info><EditElement type=\"1\" filepath=\"" +
                                  path.Replace("&", "&amp;") + "\" shortcut=\"\"></EditElement></QQRichEditFormat>\0";
                        Put(data, id, Memory(Encoding.UTF8.GetBytes(xml)));
                    } else if (id == FileDrop) {
                        Put(data, id, GetData(file, FileDrop));
                    } else if (id == Gif) {
                        Put(data, id, Memory(File.ReadAllBytes(path)));
                    } else if (id == Html) {
                        var html = "Version:0.9\r\nStartHTML:-1\r\nEndHTML:-1\r\n<html><body><!--StartFragment--><img src=\"" +
                                   new Uri(path).AbsoluteUri + "\"><!--EndFragment--></body></html>\0";
                        Put(data, id, Memory(Encoding.UTF8.GetBytes(html)));
                    } else if (id == BitmapFormat) {
                        Put(data, id, sample.GetHbitmap());
                    } else if (id == Dib) {
                        using (var rgb = new Bitmap(sample))
                        using (var stream = new MemoryStream()) {
                            rgb.Save(stream, ImageFormat.Bmp);
                            // CF_DIB 从 BITMAPINFO 开始，去掉 BMP 文件头。
                            Put(data, id, Memory(stream.ToArray(), 14));
                        }
                    }
                }
                var obj = Marshal.GetComInterfaceForObject(data, typeof(Com.IDataObject));
                try { Paste(dispatcher, obj); }
                finally { Marshal.Release(obj); }
            } finally { Marshal.ReleaseComObject(data); }

            if (upload != null || insertions != 1) throw new InvalidDataException(name);
            if (expected.Guid == ImageFormat.Gif.Guid) {
                if (picture != "OSRoot:" + path) throw new InvalidDataException(name);
                CheckAnimation(picture);
                Console.WriteLine("{0} -> GIF, 3 frames (100/200/300 ms)", name);
            } else {
                const string prefix = "UserSysWinTemp:RichOle\\";
                if (!picture.StartsWith(prefix)) throw new InvalidDataException(name);
                var saved = Path.Combine(Path.GetDirectoryName(path), "RichOle", Path.GetFileName(picture));
                using (var result = new Bitmap(saved)) {
                    var color = result.GetPixel(0, 0);
                    if (result.RawFormat.Guid != expected.Guid || result.GetFrameCount(FrameDimension.Page) != 1 ||
                        color.G < 120 || color.R > 10 || color.B > 10) throw new InvalidDataException(name);
                    Console.WriteLine("{0} -> {1}, 1 frame, RGB({2},{3},{4})", name, expected, color.R, color.G, color.B);
                }
            }
        }

        public static void Run(string bin, string work) {
            af = LoadLibraryExW(Path.Combine(bin, "AFCtrl.dll"), Null, 0x900);
            if (af == Null) throw new System.ComponentModel.Win32Exception();
            AddFileSystem(1, "", "OSRoot:", 0, 0, 1);
            AddFileSystem(1, work + "\\", "UserSysWinTemp:", 0, 0, 1);
            var dispatcher = CreateDispatcher();
            var path = Path.Combine(work, "source.gif");
            var file = FileObject(path, DataId);
            try {
                Paste(dispatcher, file);
                if (upload != path || insertions != 0) throw new InvalidDataException("Shell CF_HDROP");
                Console.WriteLine("Shell -> CF_PasteFile, arFiles[0] = source.gif");

                using (var sample = new Bitmap(path)) {
                    // 选绿色的第二帧，区分保存当前位图和自行截取原动图的红色首帧。
                    sample.SelectActiveFrame(FrameDimension.Time, 1);
                    CheckPaste(dispatcher, file, path, sample, "QQ + bitmap", ImageFormat.Gif, Rich, BitmapFormat);
                    CheckPaste(dispatcher, file, path, sample, "File + bitmap", ImageFormat.Gif, FileDrop, BitmapFormat);
                    CheckPaste(dispatcher, file, path, sample, "Bitmap", ImageFormat.Png, BitmapFormat);
                    CheckPaste(dispatcher, file, path, sample, "DIB", ImageFormat.Jpeg, Dib);
                    CheckPaste(dispatcher, file, path, sample, "GIF + HTML + bitmap + DIB",
                               ImageFormat.Png, Gif, Html, BitmapFormat, Dib);
                }
            } finally {
                Marshal.Release(file);
                Function<Member>(af + 0x15f296)(dispatcher);
                GlobalFree(dispatcher);
                GlobalFree(Marshal.ReadIntPtr(editor));
                GlobalFree(editor);
                callbacks.Clear();
            }
        }
    }
}
'@

# 16×16 红、绿、蓝循环 GIF，三帧分别停留 100、200、300 ms。
$sample = 'R0lGODlhEAAQAIEAAP8AAAAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQACgAAACwAAAAAEAAQAAAIHQABCBxIsKDBgwgTKlzIsKHDhxAjSpxIsaLFgQEBACH5BAEUAAEALAAAAAAQABAAgQCAAAAAAAAAAAAAAAgdAAEIHEiwoMGDCBMqXMiwocOHECNKnEixosWBAQEAIfkEAR4AAQAsAAAAABAAEACBAAD/AAAAAAAAAAAACB0AAQgcSLCgwYMIEypcyLChw4cQI0qcSLGixYEBAQA7'
$work = [IO.Directory]::CreateDirectory((Join-Path $root ('.tmp\' + [guid]::NewGuid().ToString('N')))).FullName
$oldTemp, $oldTmp = $env:TEMP, $env:TMP
try {
    $env:TEMP = $env:TMP = $work
    [void][IO.Directory]::CreateDirectory((Join-Path $work 'RichOle'))
    [IO.File]::WriteAllBytes((Join-Path $work 'source.gif'), [Convert]::FromBase64String($sample))
    Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition $source
    [QQTweaks.GifPaste]::Run($bin, $work)
} finally {
    $env:TEMP, $env:TMP = $oldTemp, $oldTmp
    [IO.Directory]::Delete($work, $true)
}
