# 离线测量嵌套合成。仅创建本进程的合成画布，不访问运行中的 QQ。
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$BinDir,
    [switch]$CompareHeight
)
$ErrorActionPreference = 'Stop'
if ([IntPtr]::Size -ne 4) {
    throw '请使用 SysWOW64 下的 32 位 Windows PowerShell。'
}

$source = @'
using System;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
// 只在传统 QQ 9.7.23.29400 的 x86 版本验证过这些接口。
public static class SurfaceTest
{
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr LoadLibraryExW(string path, IntPtr file, uint flags);
    // 依赖只从目标 DLL 所在目录和系统目录解析。
    public static void Load(string bin)
    {
        if (LoadLibraryExW(Path.Combine(bin, "xGraphic32.dll"), IntPtr.Zero, 0x100 | 0x800) == IntPtr.Zero)
            throw new Win32Exception();
    }

    [StructLayout(LayoutKind.Sequential)]
    struct Rect
    {
        public int x, y, r, b;
        public Rect(int left, int top, int right, int bottom)
        {
            x = left;
            y = top;
            r = right;
            b = bottom;
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    struct Bits
    {
        public int tag, w, h, stride, fmt;
        public IntPtr p;
    }

    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int CreateSystemCanvas(int w, int h, int src);
    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int DeleteCanvas(int c);
    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int FillSolidRect(int c, uint argb, ref Rect area);
    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int SetCanvasClipRect(int c, ref Rect area);
    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int LockCanvasBits(int c, out Bits bm, ref Rect area);
    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int UnlockCanvasBits(int c);
    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int SetCanvasFilter(int c, int filter);
    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern IntPtr GetCanvasHandle(int c);
    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int GetTexture(int c);
    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl)]
    static extern int ReleaseTexture(int tex);
    [DllImport("xGraphic32.dll", CallingConvention = CallingConvention.Cdecl, ExactSpelling = true,
               EntryPoint = "?DrawTexture9Grid@@YAHTHGCANVAS@@PBUtagRECT@@THGTEXTURE@@11KHEKMH@Z")]
    static extern int Grid(int c, ref Rect dest, int tex, ref Rect src, ref Rect edges, int flags, int tile,
                           int opacity, int color, float dpi, int mode);
    [DllImport("gdi32.dll")]
    static extern bool BitBlt(IntPtr dst, int x, int y, int w, int h, IntPtr src, int sx, int sy, int rop);
    [DllImport("gdi32.dll")]
    static extern bool GdiFlush();
    [DllImport("msimg32.dll")]
    static extern bool AlphaBlend(IntPtr dst, int x, int y, int w, int h, IntPtr src, int sx, int sy, int sw,
                                  int sh, int blend);
    static void Check(bool ok)
    {
        if (!ok)
            throw new InvalidOperationException("Native drawing failed");
    }

    static int NewCanvas(int w, int h)
    {
        int c = CreateSystemCanvas(w, h, 0);
        Check(c != 0 && SetCanvasFilter(c, 0x1000000) != 0);
        return c;
    }

    const int W = 960, H = 1200;
    static int outerHeight = 2384;
    static int screen, texture, depth;
    static bool crop, clip, reuse;
    static int[,] saved = new int[2, 3];
    static long creation, grid, bytes;
    // 复用时各层各自持有三张画布，禁止父层未回写就把同一块存储借给子层。
    static int Acquire(int layer, int index, int w, int h)
    {
        if (reuse && saved[layer, index] != 0)
            return saved[layer, index];
        long t = Stopwatch.GetTimestamp();
        int c = NewCanvas(w, h);
        creation += Stopwatch.GetTimestamp() - t;
        bytes += 4L * w * h;
        if (reuse)
            saved[layer, index] = c;
        return c;
    }

    static void Copy(int dst, int x, int y, int w, int h, int src, int sx, int sy)
    {
        Check(BitBlt(GetCanvasHandle(dst), x, y, w, h, GetCanvasHandle(src), sx, sy, 0xcc0020));
    }

    // 所有组绘制相同的两块九宫格和同一组色条。插入的仅是包裹它们的离屏合成步骤。
    static void Panel(int c, int layer, int x, int y, int w, int h, int scroll)
    {
        Rect r = new Rect(x, y, x + w, y + h), src = new Rect(0, 0, 48, 48), edge = new Rect(6, 6, 6, 6);
        long t = Stopwatch.GetTimestamp();
        Check(Grid(c, ref r, texture, ref src, ref edge, 0, 0, 255, 0, 1.5f, 0) != 0);
        grid += Stopwatch.GetTimestamp() - t;
        if (layer == 0)
            Layer(c, 1, x + 76, y + 102, scroll - 108);
        else
            for (int i = 0; i < 19; i++)
            {
                Rect mark = new Rect(x + 14, y + 45 + i * 96, x + 146 + 17 * i, y + 70 + i * 96);
                FillSolidRect(c, 0xff1b4279, ref mark);
            }
    }

    // scroll 是本层外框顶部到视口上沿的距离。选定的位移让视口始终处于两层内部。
    // 缩小存储时保留原目标矩形和采样比例，只改变原点，防止把整张图缩到视口。
    static void Layer(int parent, int layer, int x, int y, int scroll)
    {
        int w = layer == 0 ? 791 : 614, h = layer == 0 ? outerHeight : 1907;
        if (layer >= depth)
        {
            Panel(parent, layer, x + 6, y + 6, w - 12, h - 12, scroll);
            return;
        }
        int outerH = crop ? H : h, innerH = crop ? H : h - 12, insetY = crop ? 0 : 6;
        int parentY = crop ? y + scroll : y, contentY = crop ? 6 - scroll : 0;
        // 与目标分支相同，两次保存外框背景，再复制内框，最后逆序合回。
        int backdrop = Acquire(layer, 0, w, outerH);
        Copy(backdrop, 0, 0, w, outerH, parent, x, parentY);
        int composite = Acquire(layer, 1, w, outerH);
        Copy(composite, 0, 0, w, outerH, backdrop, 0, 0);
        int content = Acquire(layer, 2, w - 12, innerH);
        Copy(content, 0, 0, w - 12, innerH, composite, 6, insetY);
        if (clip)
        {
            Rect region = new Rect(0, scroll - 6, w - 12, scroll - 6 + H);
            Check(SetCanvasClipRect(content, ref region) != 0);
        }
        Panel(content, layer, 0, contentY, w - 12, h - 12, scroll);
        Check(AlphaBlend(GetCanvasHandle(composite), 6, insetY, w - 12, innerH, GetCanvasHandle(content), 0, 0, w - 12, innerH,
                         0x01ff0000));
        if (!reuse)
            DeleteCanvas(content);
        Copy(backdrop, 0, 0, w, outerH, composite, 0, 0);
        if (!reuse)
            DeleteCanvas(composite);
        Copy(parent, x, parentY, w, outerH, backdrop, 0, 0);
        if (!reuse)
            DeleteCanvas(backdrop);
    }

    static int[] Pixels()
    {
        Rect area = new Rect(0, 0, W, H);
        Bits v;
        Check(LockCanvasBits(screen, out v, ref area) != 0);
        try
        {
            Check(v.w == W && v.h == H && v.stride == 4 * W && v.p != IntPtr.Zero);
            int[] pix = new int[W * H];
            Marshal.Copy(v.p, pix, 0, pix.Length);
            return pix;
        }
        finally
        {
            UnlockCanvasBits(screen);
        }
    }

    // 计时不含根画布底色和像素比对，包含本次合成、释放和 GDI 批处理完成时间。
    static long Render(int dy)
    {
        Rect area = new Rect(0, 0, W, H);
        Check(FillSolidRect(screen, 0xfff6f4f1, ref area) != 0);
        Check(GdiFlush());
        creation = grid = bytes = 0;
        long t = Stopwatch.GetTimestamp();
        Layer(screen, 0, 60, -dy, dy);
        Check(GdiFlush());
        return Stopwatch.GetTimestamp() - t;
    }

    static void ReleaseSaved()
    {
        foreach (int c in saved)
            if (c != 0)
                DeleteCanvas(c);
        Array.Clear(saved, 0, saved.Length);
    }

    static void Select(int d, string mode)
    {
        depth = d;
        crop = mode.StartsWith("crop");
        clip = mode == "clip";
        reuse = mode.EndsWith("pool");
    }

    // 一次运行依次完成所有组，任何像素不同都停止计时并报告坐标。
    public static void Run(bool compareHeight)
    {
        screen = NewCanvas(W, H);
        int tile = NewCanvas(48, 48);
        try
        {
            Rect box = new Rect(0, 0, 48, 48);
            Check(FillSolidRect(tile, 0xff4080a0, ref box) != 0);
            // 高度对照只改变最外层画布高度。纹理沿纵向保持一致，两种高度共用同一份像素基准。
            Rect stripe = compareHeight ? new Rect(8, 0, 40, 48) : new Rect(8, 8, 40, 26);
            Check(FillSolidRect(tile, 0xffef1739, ref stripe) != 0);
            texture = GetTexture(tile);
            Check(texture != 0);
            string[] modes = { "flat", "full", "full-pool", "clip", "crop", "crop-pool" };
            // 以 420 为固定起点，取窗口 B 的下行观测点和目标终点。这里不模拟定时器。
            int[] offsets = { 437, 453, 468, 495, 506, 525, 533, 545, 552, 554 };
            int[][] reference = new int[offsets.Length][];
            Select(0, "flat");
            for (int i = 0; i < offsets.Length; i++)
            {
                Render(offsets[i]);
                reference[i] = Pixels();
                Check(reference[i][(648 - offsets[i]) * W + 170] == unchecked((int)0xff1b4279));
                Check(reference[i][123 * W + 5] == unchecked((int)0xfff6f4f1));
                Check(reference[i][123 * W + 100] != reference[i][123 * W + 5]);
            }
            string prefix = compareHeight ? "outer_height," : "";
            Console.WriteLine(prefix + "depth,mode,pass,step,offset,new_bytes,total_ms,create_ms,grid_ms");
            // 每轮轮换顺序，各组只在本轮内复用画布。
            int groups = 1 + 2 * (modes.Length - 1);
            for (int pass = 0; pass < 3; pass++)
                for (int k = 0; k < groups; k++)
                {
                    int slot = (k + 4 * pass) % groups;
                    // 默认成对比较一层与两层。高度对照固定一层，按窗口 A、C 的实测高度配对。
                    int d = slot == 0 ? 0 : (compareHeight ? 1 : 1 + (slot - 1) % 2);
                    outerHeight = compareHeight && slot > 0 && slot % 2 == 0 ? 11762 : 2384;
                    prefix = compareHeight ? outerHeight + "," : "";
                    string m = modes[(slot + 1) / 2];
                    Select(d, m);
                    // 预热并逐像素核对。读取的都是独立进程创建的合成画布。
                    for (int i = 0; i < offsets.Length; i++)
                    {
                        Render(offsets[i]);
                        int[] pixels = Pixels();
                        for (int j = 0; j < pixels.Length; j++)
                            if (pixels[j] != reference[i][j])
                                throw new Exception(String.Format(
                                    "depth={0} mode={1} step={2} x={3} y={4} expected={5:X} actual={6:X}", d,
                                    m, i, j % W, j / W, reference[i][j], pixels[j]));
                    }
                    for (int i = 0; i < offsets.Length; i++)
                    {
                        long ticks = Render(offsets[i]);
                        double scale = 1000.0 / Stopwatch.Frequency;
                        Console.WriteLine(prefix + String.Format(System.Globalization.CultureInfo.InvariantCulture,
                                                        "{0},{1},{2},{3},{4},{5},{6:F4},{7:F4},{8:F4}", d, m,
                                                        pass, i, offsets[i], bytes, ticks * scale,
                                                        creation * scale, grid * scale));
                    }
                    ReleaseSaved();
                }
        }
        finally
        {
            ReleaseSaved();
            if (texture != 0)
                ReleaseTexture(texture);
            DeleteCanvas(tile);
            DeleteCanvas(screen);
        }
    }
}
'@
Add-Type -TypeDefinition $source
[SurfaceTest]::Load((Resolve-Path -LiteralPath $BinDir).ProviderPath)
[SurfaceTest]::Run($CompareHeight.IsPresent)
