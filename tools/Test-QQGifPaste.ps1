# 在独立的 x86 测试进程中观察 QQ 交给编辑器的图片路径或文件事件。
[CmdletBinding(DefaultParameterSetName='Baseline')]
param(
    [Parameter(Mandatory)]
    [string]$BinDir,
    [Parameter(ParameterSetName='Explicit')]
    [switch]$WithFix,
    [Parameter(ParameterSetName='Proxy')]
    [switch]$WithProxy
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
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using Com = System.Runtime.InteropServices.ComTypes;

namespace QQTweaks {
    public static class GifPaste {
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern IntPtr LoadLibraryExW(string path, IntPtr reserved, int flags);
        [DllImport("QQTweaks.dll", CallingConvention=CallingConvention.Cdecl)]
        static extern bool InitializeImages();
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
        [DllImport("gdi32.dll")]
        static extern IntPtr CreateDIBSection(IntPtr dc, byte[] header, int usage, out IntPtr bits,
                                              IntPtr section, int offset);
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
        static readonly ushort Capture = RegisterClipboardFormatW("QQCapture_CLIPBOARDFORMAT");
        static readonly ushort Gif = RegisterClipboardFormatW("GIF");
        static readonly ushort Html = RegisterClipboardFormatW("HTML Format");
        static readonly ushort Png = RegisterClipboardFormatW("PNG");
        static readonly IntPtr Null = IntPtr.Zero;
        static readonly List<Delegate> callbacks = new List<Delegate>();
        static IntPtr af, editor;
        static readonly List<string> pictures = new List<string>();
        static readonly HashSet<Guid> pictureIds = new HashSet<Guid>();
        static readonly List<string> uploads = new List<string>();
        static int fileEvents, rejectAt, pictureMask;
        static bool isDrop;

        delegate int Bind(IntPtr self, IntPtr ctx, ref Guid kind, ref Guid iid, out IntPtr data);
        delegate int RefCount(IntPtr self);
        delegate int EditOption(IntPtr self, IntPtr value);
        delegate int Method(IntPtr self, IntPtr a, IntPtr b);
        delegate int Insert(IntPtr self, IntPtr info, IntPtr a, IntPtr b);
        delegate int Message(IntPtr self, int msg, IntPtr w, IntPtr l, IntPtr result);
        delegate int QueryAcceptData(IntPtr self, IntPtr data, IntPtr format, int operation, int really, IntPtr meta);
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
            ++fileEvents;
            var key = Marshal.StringToHGlobalAnsi("arFiles");
            var output = GlobalAlloc(0x40, 4);
            Slot<Method>(fields, 0xe8)(fields, key, output);
            var files = Marshal.ReadIntPtr(output);
            if (files != Null) {
                Slot<EditOption>(files, 0x60)(files, output);
                int count = Marshal.ReadInt32(output);
                for (int i = 0; i < count; ++i) {
                    Marshal.WriteIntPtr(output, Null);
                    Slot<Method>(files, 0x38)(files, (IntPtr)i, output);
                    var path = Marshal.ReadIntPtr(output);
                    uploads.Add(Marshal.PtrToStringUni(path));
                    Marshal.FreeBSTR(path);
                }
                Marshal.Release(files);
            }
            Marshal.FreeHGlobal(key);
            key = Marshal.StringToHGlobalAnsi("bDrop");
            Slot<Method>(fields, 0x20)(fields, key, output);
            isDrop = Marshal.ReadInt32(output) != 0;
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
                pictureMask = Marshal.ReadInt32(info);
                pictures.Add(Marshal.PtrToStringUni(Marshal.ReadIntPtr(info, 4)));
                pictureIds.Add((Guid)Marshal.PtrToStructure(info + 0x10, typeof(Guid)));
                return pictures.Count == rejectAt ? unchecked((int)0x80004005) : 0;
            }));
            var dispatcher = GlobalAlloc(0x40, 0x2c);
            Marshal.WriteIntPtr(dispatcher, af + 0x2ea508);
            Marshal.WriteIntPtr(dispatcher, 4, af + 0x2ea538);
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

        // 直接走原生 IRichEditOleCallback，探测阶段和实际粘贴/松手必须分开。
        static void Paste(IntPtr dispatcher, IntPtr data, int operation = 0) {
            pictures.Clear();
            pictureIds.Clear();
            uploads.Clear();
            fileEvents = 0;
            var callback = dispatcher + 4;
            var accept = Slot<QueryAcceptData>(callback, 0x20);
            if (accept(callback, data, Null, operation, 0, Null) != 1 || fileEvents != 0 || pictures.Count != 0)
                throw new InvalidDataException("QueryAcceptData probe");
            // QQ 自己处理后返回 E_FAIL，阻止 RichEdit 再处理一次。实际结果检查下方两个回调。
            if (accept(callback, data, Null, operation, 1, Null) != unchecked((int)0x80004005))
                throw new InvalidDataException("QueryAcceptData dispatch");
        }

        static void CheckFiles(IntPtr dispatcher, IntPtr data, string[] paths, bool inline, string label) {
            for (int operation = 0; operation <= 1; ++operation) {
                Paste(dispatcher, data, operation);
                if (inline) {
                    if (fileEvents != 0 || !pictures.SequenceEqual(paths.Select(p => "OSRoot:" + p)))
                        throw new InvalidDataException(label + " image order");
                    if (pictureIds.Contains(Guid.Empty) || pictureIds.Count != paths.Length)
                        throw new InvalidDataException(label + " picture IDs");
                } else if (pictures.Count != 0 || fileEvents != 1 || isDrop != (operation == 1) ||
                           !uploads.SequenceEqual(paths)) {
                    throw new InvalidDataException(label + " file list");
                }
            }
            Console.WriteLine("Paste + drop: {0} -> {1} ({2})", label, inline ? "insert calls" : "files", paths.Length);
        }

        static void CheckBatch(IntPtr dispatcher, bool inline, string label, string[] paths, Bitmap preview = null) {
            var iid = DataId;
            Com.IDataObject data;
            SHCreateDataObject(Null, 0, Null, Null, ref iid, out data);
            try {
                // DROPFILES 后接以双空字符结尾的 UTF-16 文件列表。
                var list = Encoding.Unicode.GetBytes(String.Join("\0", paths) + "\0\0");
                var drop = new byte[20 + list.Length];
                drop[0] = 20;
                drop[16] = 1;
                list.CopyTo(drop, 20);
                Put(data, FileDrop, Memory(drop));
                if (preview != null) Put(data, BitmapFormat, preview.GetHbitmap());
                var obj = Marshal.GetComInterfaceForObject(data, typeof(Com.IDataObject));
                try { CheckFiles(dispatcher, obj, paths, inline, label); }
                finally { Marshal.Release(obj); }
            } finally { Marshal.ReleaseComObject(data); }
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
                    } else if (id == Capture) {
                        Put(data, id, Memory(Encoding.ASCII.GetBytes("CameraCapture\0")));
                    } else if (id == Gif) {
                        Put(data, id, Memory(File.ReadAllBytes(path)));
                    } else if (id == Png) {
                        Put(data, id, Memory(EncodePng(sample)));
                    } else if (id == Html) {
                        var html = "Version:0.9\r\nStartHTML:-1\r\nEndHTML:-1\r\n<html><body><!--StartFragment--><img src=\"" +
                                   new Uri(path).AbsoluteUri + "\"><!--EndFragment--></body></html>\0";
                        Put(data, id, Memory(Encoding.UTF8.GetBytes(html)));
                    } else if (id == BitmapFormat) {
                        PutPixels(data, sample, id);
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

            if (fileEvents != 0 || pictures.Count != 1) throw new InvalidDataException(name);
            var picture = pictures[0];
            // 同一路径也能经普通文件分支插入，额外核对 QQ 富文本和截图的原生参数标志。
            if (formats.Contains(Rich) && pictureMask != 0xf7f ||
                formats.Contains(Capture) && (pictureMask & 0x400) == 0)
                throw new InvalidDataException(name + " picture flags");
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

        // 模拟浏览器同时提供的两份位图。32 位保留原色，24 位按 Alpha 预乘且行尾对齐。
        static void PutPixels(Com.IDataObject data, Bitmap image, ushort format) {
            int bytes = format == BitmapFormat ? 4 : 3;
            int stride = (image.Width * bytes + 3) & ~3;
            var dib = new byte[40 + image.Height * stride];
            dib[0] = 40;
            BitConverter.GetBytes(image.Width).CopyTo(dib, 4);
            BitConverter.GetBytes(bytes == 4 ? -image.Height : image.Height).CopyTo(dib, 8);
            dib[12] = 1;
            dib[14] = (byte)(bytes * 8);
            for (int y = 0; y < image.Height; ++y) {
                int pos = 40 + (bytes == 4 ? y : image.Height - 1 - y) * stride;
                for (int x = 0; x < image.Width; ++x) {
                    var c = image.GetPixel(x, y);
                    int a = bytes == 3 ? c.A : 255;
                    dib[pos++] = (byte)((c.B * a + 127) / 255);
                    dib[pos++] = (byte)((c.G * a + 127) / 255);
                    dib[pos++] = (byte)((c.R * a + 127) / 255);
                    if (bytes == 4) dib[pos++] = c.A;
                }
            }
            if (format == Dib) {
                Put(data, Dib, Memory(dib));
                return;
            }
            IntPtr bits;
            var bitmap = CreateDIBSection(Null, dib, 0, out bits, Null, 0);
            if (bitmap == Null) throw new InvalidOperationException("CreateDIBSection");
            Marshal.Copy(dib, 40, bits, dib.Length - 40);
            Put(data, BitmapFormat, bitmap);
        }

        static void CheckPng(IntPtr dispatcher, string work, Bitmap preview, byte[] png,
                             string label, bool preserve, ushort bitmap = BitmapFormat,
                             int operation = 0, bool capture = false) {
            var iid = DataId;
            Com.IDataObject data;
            SHCreateDataObject(Null, 0, Null, Null, ref iid, out data);
            try {
                // 模拟分配器额外保留的空间，保存时只能写到 PNG 结束块为止。
                Put(data, Png, Memory(png.Concat(new byte[8]).ToArray()));
                PutPixels(data, preview, bitmap);
                if (capture) Put(data, Capture, Memory(Encoding.ASCII.GetBytes("CameraCapture\0")));
                var obj = Marshal.GetComInterfaceForObject(data, typeof(Com.IDataObject));
                try { Paste(dispatcher, obj, operation); }
                finally { Marshal.Release(obj); }
            } finally { Marshal.ReleaseComObject(data); }

            if (fileEvents != 0 || pictures.Count != 1 || pictureIds.Contains(Guid.Empty) ||
                !pictures[0].StartsWith("UserSysWinTemp:RichOle\\") ||
                pictureMask != (capture ? 0x40f : 0xf)) throw new InvalidDataException(label + " dispatch");
            var saved = Path.Combine(work, "RichOle", Path.GetFileName(pictures[0]));
            if (rejectAt == 1) {
                if (File.Exists(saved)) throw new InvalidDataException(label + " leftover");
            } else if (preserve) {
                if (!File.ReadAllBytes(saved).SequenceEqual(png))
                    throw new InvalidDataException(label + " lost original PNG");
                using (var result = new Bitmap(saved)) {
                    for (int y = 0; y < preview.Height; ++y)
                        for (int x = 0; x < preview.Width; ++x)
                            if (result.GetPixel(x, y) != preview.GetPixel(x, y))
                                throw new InvalidDataException(label + " RGBA");
                }
            } else {
                using (var result = new Bitmap(saved)) {
                    var expected = bitmap == BitmapFormat ? ImageFormat.Png : ImageFormat.Jpeg;
                    if (result.RawFormat.Guid != expected.Guid || Image.IsAlphaPixelFormat(result.PixelFormat))
                        throw new InvalidDataException(label + " native bitmap");
                }
            }
            Console.WriteLine("PNG: {0} -> {1}", label, rejectAt == 1 ? "rejected" : preserve ? "original RGBA" : "native");
        }

        static byte[] EncodePng(Bitmap image) {
            using (var stream = new MemoryStream()) {
                image.Save(stream, ImageFormat.Png);
                return stream.ToArray();
            }
        }

        static void CheckTransparency(IntPtr dispatcher, IntPtr file, string path, bool enabled) {
            var work = Path.GetDirectoryName(path);
            using (var image = new Bitmap(7, 5)) {
                image.SetPixel(1, 2, Color.FromArgb(128, 217, 61, 9));
                image.SetPixel(6, 4, Color.Lime);
                var png = EncodePng(image);
                CheckPaste(dispatcher, file, path, image, "QQ + PNG", ImageFormat.Gif, Rich, Png, BitmapFormat);
                CheckPaste(dispatcher, file, path, image, "file + PNG", ImageFormat.Gif, FileDrop, Png, BitmapFormat);
                // 模拟首次粘贴或刚清空临时目录的账号。
                Directory.Move(Path.Combine(work, "RichOle"), Path.Combine(work, "earlier"));
                CheckPng(dispatcher, work, image, png, "first bitmap", enabled);
                CheckPng(dispatcher, work, image, png, "DIB", enabled, Dib);
                CheckPng(dispatcher, work, image, png, "drop", false, operation: 1);
                CheckPng(dispatcher, work, image, png, "screenshot", false, capture: true);
                CheckPng(dispatcher, work, image, png.Take(png.Length - 12).ToArray(), "truncated", false);
                CheckPng(dispatcher, work, image, png.Take(png.Length - 1).ToArray(), "incomplete IEND", false);
                if (enabled) {
                    rejectAt = 1;
                    CheckPng(dispatcher, work, image, png, "editor refuses", true);
                    rejectAt = 0;
                }
                image.SetPixel(6, 4, Color.Red);
                CheckPng(dispatcher, work, image, png, "different last pixel", false);
                using (var g = Graphics.FromImage(image)) g.Clear(Color.Green);
                CheckPng(dispatcher, work, image, EncodePng(image), "opaque", false);
                image.SetPixel(0, 0, Color.FromArgb(192, 45, 145, 245));
                CheckPng(dispatcher, work, image, EncodePng(image), "partial alpha only", enabled);
            }
        }

        public static void Run(string bin, string work, string fix, bool proxy) {
            af = LoadLibraryExW(Path.Combine(bin, "AFCtrl.dll"), Null, 0x900);
            if (af == Null) throw new System.ComponentModel.Win32Exception();
            AddFileSystem(1, "", "OSRoot:", 0, 0, 1);
            AddFileSystem(1, work + "\\", "UserSysWinTemp:", 0, 0, 1);
            bool enabled = !String.IsNullOrEmpty(fix);
            if (enabled) {
                if (LoadLibraryExW(fix, Null, 0x900) == Null) throw new System.ComponentModel.Win32Exception();
                if (proxy) {
                    // 代理在单独线程接入，等图片入口就绪后再用实际回调断言行为。
                    if (!System.Threading.SpinWait.SpinUntil(() => Marshal.ReadByte(af, 0x16683e) == 0xe9, 2000))
                        throw new TimeoutException("GIF input hook");
                } else if (!InitializeImages()) throw new InvalidOperationException("InitializeImages");
            }
            var dispatcher = CreateDispatcher();
            var path = Path.Combine(work, "source.gif");
            var file = FileObject(path, DataId);
            try {
                CheckFiles(dispatcher, file, new[] {path}, enabled, "Shell GIF");
                if (enabled) CheckAnimation(pictures[0]);
                var second = Path.Combine(work, "动图 & 2.GiF");
                var still = Path.Combine(work, "still.gif");
                var png = Path.Combine(work, "other.png");
                var wrong = Path.Combine(work, "other.gif");
                var bad = Path.Combine(work, "bad.gif");
                File.Copy(path, second);
                using (var pixel = new Bitmap(1, 1)) {
                    pixel.Save(still, ImageFormat.Gif);
                    pixel.Save(png, ImageFormat.Png);
                }
                File.Copy(png, wrong);
                File.WriteAllText(bad, "GIF89a", Encoding.ASCII);
                var gifs = new[] {second, path, still, second};
                var mixed = new[] {path, png, second};
                CheckBatch(dispatcher, enabled, "GIFs", gifs);
                CheckBatch(dispatcher, false, "mixed", mixed);
                CheckBatch(dispatcher, false, "PNG", new[] {png});
                CheckBatch(dispatcher, false, "wrong extension", new[] {path, wrong});
                CheckBatch(dispatcher, false, "broken GIF", new[] {path, bad});
                CheckBatch(dispatcher, false, "missing GIF", new[] {path, Path.Combine(work, "gone.gif")});
                var folder = Directory.CreateDirectory(Path.Combine(work, "dir.gif")).FullName;
                CheckBatch(dispatcher, false, "folder", new[] {path, folder});
                if (enabled) {
                    rejectAt = 2;
                    CheckBatch(dispatcher, true, "editor rejects second", new[] {path, second, still});
                    rejectAt = 0;
                }

                using (var sample = new Bitmap(path)) {
                    // 选绿色的第二帧，区分保存当前位图和自行截取原动图的红色首帧。
                    sample.SelectActiveFrame(FrameDimension.Time, 1);
                    if (enabled) {
                        CheckBatch(dispatcher, true, "GIFs + preview", gifs, sample);
                        CheckBatch(dispatcher, false, "mixed + preview", mixed, sample);
                    }
                    CheckPaste(dispatcher, file, path, sample, "QQ + bitmap", ImageFormat.Gif, Rich, BitmapFormat);
                    CheckPaste(dispatcher, file, path, sample, "QQ + file", ImageFormat.Gif, Rich, FileDrop);
                    CheckPaste(dispatcher, file, path, sample, "Capture + file + bitmap", ImageFormat.Gif, Capture, FileDrop, BitmapFormat);
                    CheckPaste(dispatcher, file, path, sample, "File + bitmap", ImageFormat.Gif, FileDrop, BitmapFormat);
                    CheckPaste(dispatcher, file, path, sample, "Bitmap", ImageFormat.Png, BitmapFormat);
                    CheckPaste(dispatcher, file, path, sample, "DIB", ImageFormat.Jpeg, Dib);
                    CheckPaste(dispatcher, file, path, sample, "GIF + HTML + bitmap + DIB",
                               ImageFormat.Png, Gif, Html, BitmapFormat, Dib);
                }
                CheckTransparency(dispatcher, file, path, enabled);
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
$work = [IO.Directory]::CreateDirectory((Join-Path $root ('.tmp\' + [guid]::NewGuid().ToString('N')))).FullName
$oldTemp, $oldTmp = $env:TEMP, $env:TMP
$oldProxyTest = $env:QQTWEAKS_PROXY_TEST
try {
    $env:TEMP = $env:TMP = $work
    [void][IO.Directory]::CreateDirectory((Join-Path $work 'RichOle'))
    Copy-Item -LiteralPath (Join-Path $root 'tests\animated.gif') -Destination (Join-Path $work 'source.gif')
    Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition $source
    $fix = if ($WithFix) {
        Join-Path $root 'build\QQTweaks.dll'
    } elseif ($WithProxy) {
        $env:QQTWEAKS_PROXY_TEST = '1'
        Join-Path $root 'build\version.dll'
    }
    [QQTweaks.GifPaste]::Run($bin, $work, $fix, $WithProxy.IsPresent)
} finally {
    if ($WithProxy) { $env:QQTWEAKS_PROXY_TEST = $oldProxyTest }
    $env:TEMP, $env:TMP = $oldTemp, $oldTmp
    [IO.Directory]::Delete($work, $true)
}
