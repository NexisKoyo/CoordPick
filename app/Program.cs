using System;
using System.Windows.Forms;

namespace CoordPick
{
    internal static class Program
    {
        // 使い方: CoordPick.exe [<pdf> [<ページ指定>] [--run]]
        [STAThread]
        private static void Main(string[] args)
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Native.AddGpuPath();
            Application.Run(new MainForm(args));
        }
    }
}
