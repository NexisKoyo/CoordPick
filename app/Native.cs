// sokuryo_core.dll（C++のコア）の呼び出し。関数の説明は core\src\capi.h にある。
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

namespace CoordPick
{
    internal static class Native
    {
        private const string Dll = "sokuryo_core.dll";

        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        public delegate int Progress(int done, int total, IntPtr user);

        [DllImport(Dll)] private static extern IntPtr sokuryo_version();
        [DllImport(Dll)] private static extern IntPtr sokuryo_run(byte[] options, Progress progress, IntPtr user);
        [DllImport(Dll)] private static extern IntPtr sokuryo_eval_num(byte[] model, byte[] data, int useGpu);
        [DllImport(Dll)] internal static extern IntPtr sokuryo_pdf_open(byte[] pdf);
        [DllImport(Dll)] internal static extern int sokuryo_pdf_page_count(IntPtr doc);
        [DllImport(Dll)] internal static extern IntPtr sokuryo_pdf_render(IntPtr doc, int index, out int width, out int height, out double dpi);
        [DllImport(Dll)] internal static extern void sokuryo_pdf_close(IntPtr doc);
        [DllImport(Dll)] internal static extern void sokuryo_free(IntPtr p);
        [DllImport("kernel32", EntryPoint = "RtlMoveMemory")] internal static extern void CopyMemory(IntPtr dst, IntPtr src, UIntPtr size);

        internal static byte[] Utf8(string s) { return Encoding.UTF8.GetBytes(s + "\0"); }

        private static string TakeString(IntPtr p)
        {
            if (p == IntPtr.Zero) return "";
            int n = 0;
            while (Marshal.ReadByte(p, n) != 0) n++;
            var b = new byte[n];
            Marshal.Copy(p, b, 0, n);
            sokuryo_free(p);
            return Encoding.UTF8.GetString(b);
        }

        public static string Version() { return Marshal.PtrToStringAnsi(sokuryo_version()); }

        /// <summary>PDF 1件を解析する。戻り値は件数の集計。失敗したら例外。</summary>
        public static Dictionary<string, object> Run(Dictionary<string, object> options, Func<int, int, bool> progress)
        {
            Progress cb = (done, total, user) => progress == null || progress(done, total) ? 1 : 0;
            string res = TakeString(sokuryo_run(Utf8(Json.Write(options)), cb, IntPtr.Zero));
            GC.KeepAlive(cb);
            var d = Json.Obj(Json.Parse(res));
            if (!Json.B(d, "ok")) throw new InvalidOperationException(Json.S(d, "error"));
            return Json.Obj(d["result"]);
        }

        /// <summary>専用認識器のONNXで学習データのセルを読み、正解と一致した数を返す（test_ok / test_total が評価用）。</summary>
        public static Dictionary<string, object> EvalNum(string model, string data, bool useGpu)
        {
            var d = Json.Obj(Json.Parse(TakeString(sokuryo_eval_num(Utf8(model), Utf8(data), useGpu ? 1 : 0))));
            if (!Json.B(d, "ok")) throw new InvalidOperationException(Json.S(d, "error"));
            return Json.Obj(d["result"]);
        }

        /// <summary>
        /// GPU用のDLL（CUDA・cuDNN）を探せるようにする。実行ファイルの隣の gpu フォルダに置けば使われる。
        /// なければCPUで動く。開発機では試作のPython環境にあるものを使う。
        /// </summary>
        public static void AddGpuPath()
        {
            var dirs = new List<string>();
            string exe = AppDomain.CurrentDomain.BaseDirectory;
            if (Directory.Exists(Path.Combine(exe, "gpu"))) dirs.Add(Path.Combine(exe, "gpu"));
            string nv = Paths.FindUp(@"proto\.venv\Lib\site-packages\nvidia");
            if (nv != null)
                foreach (string sub in new[] { @"cu13\bin\x86_64", @"cudnn\bin" })
                    if (Directory.Exists(Path.Combine(nv, sub))) dirs.Add(Path.Combine(nv, sub));
            if (dirs.Count > 0)
                Environment.SetEnvironmentVariable("PATH", string.Join(";", dirs) + ";" + Environment.GetEnvironmentVariable("PATH"));
        }
    }

    /// <summary>開いたままのPDF。ページをグレースケールの画像にする。</summary>
    internal sealed class PdfFile : IDisposable
    {
        private IntPtr doc;
        private readonly object gate = new object();
        public int PageCount { get; private set; }

        public PdfFile(string path)
        {
            doc = Native.sokuryo_pdf_open(Native.Utf8(path));
            if (doc == IntPtr.Zero) throw new IOException("PDFを開けません: " + path);
            PageCount = Native.sokuryo_pdf_page_count(doc);
        }

        public Bitmap Render(int index, out double dpi)
        {
            lock (gate)
            {
                dpi = 0;
                if (doc == IntPtr.Zero) return null;
                int w, h;
                IntPtr buf = Native.sokuryo_pdf_render(doc, index, out w, out h, out dpi);
                if (buf == IntPtr.Zero) return null;
                try
                {
                    var bmp = new Bitmap(w, h, PixelFormat.Format8bppIndexed);
                    ColorPalette pal = bmp.Palette;
                    for (int i = 0; i < 256; i++) pal.Entries[i] = Color.FromArgb(i, i, i);
                    bmp.Palette = pal;
                    BitmapData bd = bmp.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format8bppIndexed);
                    for (int y = 0; y < h; y++)
                        Native.CopyMemory(IntPtr.Add(bd.Scan0, y * bd.Stride), IntPtr.Add(buf, y * w), (UIntPtr)(uint)w);
                    bmp.UnlockBits(bd);
                    return bmp;
                }
                finally
                {
                    Native.sokuryo_free(buf);
                }
            }
        }

        public void Dispose()
        {
            lock (gate)
            {
                if (doc != IntPtr.Zero) Native.sokuryo_pdf_close(doc);
                doc = IntPtr.Zero;
            }
        }
    }
}
