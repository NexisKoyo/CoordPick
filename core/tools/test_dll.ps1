# sokuryo_core.dll を P/Invoke で呼ぶ確認（C# の画面から呼ぶのと同じ経路）。
#   pwsh core\tools\test_dll.ps1 <pdf> <出力先> [<ページ指定>] [<OCR結果の保存先>] [-InstallDir <DLLのフォルダ>]
#   -InstallDir にインストール先を渡すと、そこのDLLとモデル（<Dir>\models）で確かめる
param([string]$Pdf, [string]$Out, [string]$Pages = "", [string]$Cache = "", [string]$InstallDir = "")
$ErrorActionPreference = "Stop"
$dir = Join-Path $PSScriptRoot "..\build\Release" | Resolve-Path
$root = Join-Path $PSScriptRoot "..\.." | Resolve-Path
if ($InstallDir) { $dir = Resolve-Path $InstallDir; $root = $dir; if (Test-Path "$dir\gpu") { $env:PATH = "$dir\gpu;$env:PATH" } }
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class Sokuryo {
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    public delegate int Progress(int done, int total, IntPtr user);
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] public static extern bool SetDllDirectory(string path);
    [DllImport("sokuryo_core.dll")] public static extern IntPtr sokuryo_version();
    [DllImport("sokuryo_core.dll")] public static extern IntPtr sokuryo_run(byte[] options, Progress cb, IntPtr user);
    [DllImport("sokuryo_core.dll")] public static extern int sokuryo_page_count(byte[] pdf);
    [DllImport("sokuryo_core.dll")] public static extern IntPtr sokuryo_render_page(byte[] pdf, int index, out int w, out int h, out double dpi);
    [DllImport("sokuryo_core.dll")] public static extern void sokuryo_free(IntPtr p);
    public static byte[] U8(string s) { return Encoding.UTF8.GetBytes(s + "\0"); }
    public static string Take(IntPtr p) {
        int n = 0; while (Marshal.ReadByte(p, n) != 0) n++;
        byte[] b = new byte[n]; Marshal.Copy(p, b, 0, n); sokuryo_free(p);
        return Encoding.UTF8.GetString(b);
    }
    public static int Last;
    public static int OnProgress(int done, int total, IntPtr user) { Last = done; return 1; }
}
"@
[Sokuryo]::SetDllDirectory($dir.Path) | Out-Null
"版: " + [Runtime.InteropServices.Marshal]::PtrToStringAnsi([Sokuryo]::sokuryo_version())
"ページ数: " + [Sokuryo]::sokuryo_page_count([Sokuryo]::U8($Pdf))
$w = 0; $h = 0; $dpi = 0.0
$buf = [Sokuryo]::sokuryo_render_page([Sokuryo]::U8($Pdf), 0, [ref]$w, [ref]$h, [ref]$dpi)
"1ページ目の描画: ${w}x${h} dpi=$dpi バッファ=" + ($buf -ne [IntPtr]::Zero)
[Sokuryo]::sokuryo_free($buf)
$opt = @{ pdf = $Pdf; out = $Out; pages = $Pages; models = (Join-Path $root "models"); profiles = (Join-Path $Out "profiles.json") }
if ($Cache) { $opt.cache = $Cache }
$cb = [Sokuryo+Progress] { param($done, $total, $user) [Sokuryo]::OnProgress($done, $total, $user) }
$res = [Sokuryo]::Take([Sokuryo]::sokuryo_run([Sokuryo]::U8(($opt | ConvertTo-Json -Compress)), $cb, [IntPtr]::Zero))
"結果: $res"
"進捗の通知: 最後は " + [Sokuryo]::Last + " ページ目"
"存在しないPDF: " + [Sokuryo]::Take([Sokuryo]::sokuryo_run([Sokuryo]::U8('{"pdf":"nai.pdf","out":"' + ($Out -replace '\\', '/') + '"}'), $null, [IntPtr]::Zero))
