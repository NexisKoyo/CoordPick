// 専用認識器（数値列）の学習し直し（設計書 6.4）。
// 学習データは、検算で値を確かめられたセルと、人が確認・修正した行のセル。資料ごとに取り込んでためておく。
// 学習は別プロセスの学習ツール（sokuryo_trainer.exe）で行い、取り分けた評価用のセルで今のモデルと比べて、
// 悪くなっていないときだけ差し替える。版は残してあり、いつでも前の版に戻せる。
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace CoordPick
{
    /// <summary>学習データと、学習し直したモデルの置き場所。どちらも利用者ごとのデータフォルダに置く。</summary>
    internal static class ModelStore
    {
        public const string Id = "lineprinter_num";
        public const int MinTrain = 200, MinTest = 50;      // これより少ないと学習しない（評価が当てにならない）

        public static string Root { get { return Dir(Path.Combine(Paths.AppData, "models", Id)); } }
        public static string DataRoot { get { return Dir(Path.Combine(Paths.AppData, "train", Id)); } }
        public static string BundledOnnx { get { return Path.Combine(Paths.Models, Id + ".onnx"); } }
        public static string BundledCkpt { get { return Path.Combine(Paths.Models, Id + ".ckpt"); } }
        /// <summary>
        /// 同梱の版を学習したときのデータ。学習のときに利用者のデータと混ぜ（元の帳票を忘れないように）、
        /// 取り分けてある評価用のセルは、学習し直したモデルが元の帳票で悪くなっていないかの確認に使う。
        /// </summary>
        public static string BundledData { get { return Path.Combine(Paths.Models, Id + "_base"); } }
        public static bool HasBundledData { get { return File.Exists(Path.Combine(BundledData, "labels.jsonl")); } }

        private static string Dir(string p) { Directory.CreateDirectory(p); return p; }
        private static string ActiveFile { get { return Path.Combine(Root, "active.txt"); } }

        /// <summary>使っている版の名前。同梱の版なら空。</summary>
        public static string Active
        {
            get
            {
                string v = File.Exists(ActiveFile) ? File.ReadAllText(ActiveFile).Trim() : "";
                return v != "" && File.Exists(Path.Combine(Root, v, "model.onnx")) ? v : "";
            }
            set { File.WriteAllText(ActiveFile, value ?? ""); }
        }

        /// <summary>解析に使うONNX。同梱の版のときは空（コアが既定の場所のものを使う）。</summary>
        public static string ActiveOnnx { get { string v = Active; return v == "" ? "" : Path.Combine(Root, v, "model.onnx"); } }
        public static string CurrentOnnx { get { string a = ActiveOnnx; return a == "" ? BundledOnnx : a; } }
        public static string CurrentCkpt { get { string v = Active; return v == "" ? BundledCkpt : Path.Combine(Root, v, "model.ckpt"); } }

        public static List<string> Versions()
        {
            return Directory.GetDirectories(Root).Select(Path.GetFileName)
                .Where(n => n.StartsWith("v") && File.Exists(Path.Combine(Root, n, "model.onnx"))).OrderBy(n => n).ToList();
        }

        public static string NextVersion()
        {
            int max = 0;
            foreach (string d in Directory.GetDirectories(Root))
            {
                int n;
                string name = Path.GetFileName(d);
                if (name.StartsWith("v") && int.TryParse(name.Substring(1), out n)) max = Math.Max(max, n);
            }
            return "v" + (max + 1).ToString("000");
        }

        public static Dictionary<string, object> Meta(string version)
        {
            string p = Path.Combine(Root, version, "meta.json");
            return File.Exists(p) ? Json.Obj(Json.Load(p)) : new Dictionary<string, object>();
        }

        /// <summary>学習ツールの場所。GPU版があればそれを、なければCPU版を使う。見つからなければ null。</summary>
        public static string TrainerExe(bool allowGpu, out bool gpuBuild)
        {
            string exe = AppDomain.CurrentDomain.BaseDirectory;
            var cands = new List<KeyValuePair<string, bool>>();
            if (allowGpu)
            {
                cands.Add(new KeyValuePair<string, bool>(Path.Combine(exe, "trainer_gpu", "sokuryo_trainer.exe"), true));
                cands.Add(new KeyValuePair<string, bool>(Paths.FindUp(@"core\build_trainer_gpu\Release\sokuryo_trainer.exe"), true));
            }
            cands.Add(new KeyValuePair<string, bool>(Path.Combine(exe, "trainer", "sokuryo_trainer.exe"), false));
            cands.Add(new KeyValuePair<string, bool>(Paths.FindUp(@"core\build_trainer_cpu\Release\sokuryo_trainer.exe"), false));
            if (!allowGpu)
            {   // CPUで実行する指定でも、GPU版しかなければそれをCPUで動かす
                cands.Add(new KeyValuePair<string, bool>(Path.Combine(exe, "trainer_gpu", "sokuryo_trainer.exe"), true));
                cands.Add(new KeyValuePair<string, bool>(Paths.FindUp(@"core\build_trainer_gpu\Release\sokuryo_trainer.exe"), true));
            }
            foreach (var c in cands)
                if (c.Key != null && File.Exists(c.Key)) { gpuBuild = c.Value; return c.Key; }
            gpuBuild = false;
            return null;
        }

        public sealed class DataSet
        {
            public string Name, Dir;
            public int Train, Test, Human;
        }

        /// <summary>取り込んである学習データ（資料ごと）。</summary>
        public static List<DataSet> DataSets()
        {
            var list = new List<DataSet>();
            foreach (string d in Directory.GetDirectories(DataRoot).OrderBy(x => x))
            {
                string labels = Path.Combine(d, "labels.jsonl");
                if (!File.Exists(labels)) continue;
                var ds = new DataSet { Name = Path.GetFileName(d), Dir = d };
                foreach (string line in File.ReadLines(labels, Encoding.UTF8))
                {
                    if (line.IndexOf('{') < 0) continue;
                    if (line.Contains("\"split\":\"test\"")) ds.Test++; else ds.Train++;
                    if (line.Contains("\"source\":\"human\"")) ds.Human++;
                }
                list.Add(ds);
            }
            return list;
        }
    }

    /// <summary>学習の画面。</summary>
    internal sealed class TrainDialog : Form
    {
        private readonly Func<string, Task<Dictionary<string, object>>> collect;     // この資料の学習データを書き出す（なければ null）
        private readonly string docName;
        private readonly bool allowGpu;
        private readonly Label lblModel = new Label { Name = "lblTrainModel", AutoSize = true, Location = new Point(14, 12) };
        private readonly ListView listData = new ListView { Name = "listTrainData", View = View.Details, FullRowSelect = true, HideSelection = false, MultiSelect = false, Location = new Point(14, 64), Size = new Size(752, 132) };
        private readonly Label lblTotal = new Label { Name = "lblTrainTotal", Location = new Point(14, 234), Size = new Size(752, 40) };
        private readonly Button btnCollect = new Button { Name = "btnTrainCollect", Text = "この資料のデータを取り込む", Location = new Point(14, 200), Size = new Size(200, 28) };
        private readonly Button btnRemove = new Button { Name = "btnTrainRemove", Text = "選んだデータを外す", Location = new Point(222, 200), Size = new Size(150, 28) };
        private readonly ListView listVer = new ListView { Name = "listTrainVer", View = View.Details, FullRowSelect = true, HideSelection = false, MultiSelect = false, Location = new Point(14, 304), Size = new Size(752, 130) };
        private readonly Button btnUse = new Button { Name = "btnTrainUse", Text = "選んだ版を使う", Location = new Point(14, 438), Size = new Size(150, 28) };
        private readonly ProgressBar bar = new ProgressBar { Name = "barTrain", Location = new Point(14, 482), Size = new Size(752, 16) };
        private readonly Label lblStatus = new Label { Name = "lblTrainStatus", Location = new Point(14, 504), Size = new Size(752, 60) };
        private readonly Button btnStart = new Button { Name = "btnTrainStart", Text = "学習を始める", Location = new Point(444, 568), Size = new Size(120, 30) };
        private readonly Button btnStop = new Button { Name = "btnTrainStop", Text = "中止", Location = new Point(572, 568), Size = new Size(84, 30), Enabled = false };
        private readonly Button btnClose = new Button { Name = "btnTrainClose", Text = "閉じる", Location = new Point(682, 568), Size = new Size(84, 30) };
        private Process proc;
        private bool busy, stopped;
        private string lastError = "";
        private Dictionary<string, object> done;

        /// <summary>使う版が変わったか（閉じたあと、呼び出し側が解析し直す）。</summary>
        public bool ModelChanged { get; private set; }

        public TrainDialog(Font font, string docName, bool allowGpu, Func<string, Task<Dictionary<string, object>>> collect)
        {
            this.collect = collect;
            this.docName = docName;
            this.allowGpu = allowGpu;
            Text = "数値の認識器の学習";
            Name = "dlgTrain";
            Font = font;
            FormBorderStyle = FormBorderStyle.FixedDialog;
            StartPosition = FormStartPosition.CenterParent;
            ClientSize = new Size(780, 610);
            MinimizeBox = MaximizeBox = false;
            ShowInTaskbar = false;

            var lblData = new Label { Text = "学習データ（検算で確かめられた値と、人が確認・修正した行。資料ごとに取り込む）", AutoSize = true, Location = new Point(14, 44) };
            listData.Columns.Add("資料", 380);
            listData.Columns.Add("学習用", 90, HorizontalAlignment.Right);
            listData.Columns.Add("評価用", 90, HorizontalAlignment.Right);
            listData.Columns.Add("うち人の確認", 110, HorizontalAlignment.Right);
            var lblVer = new Label { Text = "モデルの版（学習し直しても前の版は残る。いつでも戻せる）", AutoSize = true, Location = new Point(14, 284) };
            listVer.Columns.Add("版", 150);
            listVer.Columns.Add("作成", 140);
            listVer.Columns.Add("学習用", 80, HorizontalAlignment.Right);
            listVer.Columns.Add("評価（前の版 → この版）", 220);
            listVer.Columns.Add("", 100);
            Controls.AddRange(new Control[] { lblModel, lblData, listData, btnCollect, btnRemove, lblTotal, lblVer, listVer, btnUse, bar, lblStatus, btnStart, btnStop, btnClose });
            CancelButton = btnClose;

            btnCollect.Click += (s, e) => Collect();
            btnRemove.Click += (s, e) => RemoveData();
            btnUse.Click += (s, e) => UseSelected();
            btnStart.Click += (s, e) => Start();
            btnStop.Click += (s, e) => { stopped = true; Kill(); };
            btnClose.Click += (s, e) => Close();
            listData.SelectedIndexChanged += (s, e) => UpdateButtons();
            listVer.SelectedIndexChanged += (s, e) => UpdateButtons();
            FormClosing += (s, e) =>
            {
                if (!busy) return;
                if (MessageBox.Show(this, "学習の途中です。中止して閉じますか？", Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) { e.Cancel = true; return; }
                stopped = true;
                Kill();
            };
            Fill();
            bool gpu;
            if (ModelStore.TrainerExe(allowGpu, out gpu) == null)
                lblStatus.Text = "学習ツールが入っていません。学習するには「学習パック」を追加でインストールしてください。\r\nデータの取り込みと、版の切り替えはこのままできます。";
            else if (!File.Exists(ModelStore.BundledCkpt))
                lblStatus.Text = "出発点にする重み（" + Path.GetFileName(ModelStore.BundledCkpt) + "）が見つかりません。";
            else
                lblStatus.Text = "「学習を始める」を押すと、今のモデルを出発点に学習し直します（" + (gpu ? "GPUで1〜2分。GPUが使えなければCPUで10分前後" : "CPUで10分前後") + "）。";
        }

        private void Fill()
        {
            string act = ModelStore.Active;
            lblModel.Text = "使っているモデル:  " + (act == "" ? "同梱の版（出荷時）" : act + "（学習し直した版）");
            listData.Items.Clear();
            int train = 0, test = 0;
            foreach (ModelStore.DataSet d in ModelStore.DataSets())
            {
                listData.Items.Add(new ListViewItem(new[] { d.Name, d.Train.ToString(), d.Test.ToString(), d.Human > 0 ? d.Human.ToString() : "" }) { Tag = d });
                train += d.Train;
                test += d.Test;
            }
            lblTotal.Text = "取り込んだデータの合計:  学習用 " + train + " セル / 評価用 " + test + " セル" +
                (train < ModelStore.MinTrain || test < ModelStore.MinTest ? "    （学習には 学習用 " + ModelStore.MinTrain + "・評価用 " + ModelStore.MinTest + " セル以上が必要です）" : "");
            if (ModelStore.HasBundledData) lblTotal.Text += "\r\n学習のときは、同梱のデータ（同梱の版を学習した帳票のセル）も混ぜます。元の帳票を読めなくならないようにするためです。";
            lblTotal.Tag = train >= ModelStore.MinTrain && test >= ModelStore.MinTest;
            listVer.Items.Clear();
            listVer.Items.Add(new ListViewItem(new[] { "同梱の版（出荷時）", "", "", "", act == "" ? "使用中" : "" }) { Tag = "" });
            foreach (string v in ModelStore.Versions())
            {
                Dictionary<string, object> m = ModelStore.Meta(v);
                string ev = m.Count == 0 ? "" : Json.I(m, "old_ok") + " → " + Json.I(m, "new_ok") + " / " + Json.I(m, "test");
                listVer.Items.Add(new ListViewItem(new[] { v, Json.S(m, "created"), m.Count == 0 ? "" : Json.I(m, "train").ToString(), ev, act == v ? "使用中" : "" }) { Tag = v });
            }
            UpdateButtons();
        }

        private void UpdateButtons()
        {
            bool gpu;
            bool canTrain = ModelStore.TrainerExe(allowGpu, out gpu) != null && File.Exists(ModelStore.BundledCkpt) && lblTotal.Tag is bool b && b;
            btnCollect.Enabled = !busy && collect != null;
            btnRemove.Enabled = !busy && listData.SelectedItems.Count > 0;
            btnUse.Enabled = !busy && listVer.SelectedItems.Count > 0 && (string)listVer.SelectedItems[0].Tag != ModelStore.Active;
            btnStart.Enabled = !busy && canTrain;
            btnStop.Enabled = busy && proc != null;
            btnClose.Enabled = true;
        }

        // ---------------- 学習データ ----------------

        private async void Collect()
        {
            if (busy || collect == null) return;
            busy = true;
            UpdateButtons();
            lblStatus.Text = "この資料から学習データを取り込んでいます…";
            string dir = Path.Combine(ModelStore.DataRoot, docName);
            try
            {
                Dictionary<string, object> res = await collect(dir);
                Dictionary<string, object> t = Json.Obj(Json.Get(res, "train"));
                int n = Json.I(t, "cells");
                if (n == 0 && Directory.Exists(dir)) Directory.Delete(dir, true);
                lblStatus.Text = n == 0
                    ? "この資料には、学習に使えるセルがありませんでした。\r\n対象は、専用の認識器で読む様式の表（項目対応の確認画面で指定）のうち、検算で確かめられた値と、人が確認・修正した行です。"
                    : "取り込みました: " + n + " セル（うち評価用 " + Json.I(t, "test") + "、人の確認・修正による " + Json.I(t, "human") + "）。";
            }
            catch (Exception ex)
            {
                lblStatus.Text = "取り込めませんでした: " + ex.Message;
            }
            busy = false;
            Fill();
        }

        private void RemoveData()
        {
            var d = listData.SelectedItems.Count > 0 ? listData.SelectedItems[0].Tag as ModelStore.DataSet : null;
            if (d == null) return;
            if (MessageBox.Show(this, "「" + d.Name + "」の学習データ（" + (d.Train + d.Test) + " セル）を外します。\r\n資料の解析結果や、学習済みのモデルは変わりません。", Text, MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK) return;
            try { Directory.Delete(d.Dir, true); } catch (Exception ex) { lblStatus.Text = "外せませんでした: " + ex.Message; }
            Fill();
        }

        // ---------------- 版の切り替え ----------------

        private void UseSelected()
        {
            if (listVer.SelectedItems.Count == 0) return;
            string v = (string)listVer.SelectedItems[0].Tag;
            ModelStore.Active = v;
            ModelChanged = true;
            lblStatus.Text = (v == "" ? "同梱の版" : v) + " を使うようにしました。画面を閉じると、開いている資料を読み直します。";
            Fill();
        }

        // ---------------- 学習 ----------------

        private void Start()
        {
            bool gpuBuild;
            string exe = ModelStore.TrainerExe(allowGpu, out gpuBuild);
            if (busy || exe == null) return;
            string tmp = Path.Combine(ModelStore.Root, "_work");
            try { if (Directory.Exists(tmp)) Directory.Delete(tmp, true); } catch (IOException) { }
            var args = new StringBuilder();
            Action<string, string> add = (k, v) => args.Append(k).Append(" \"").Append(v.TrimEnd('\\')).Append("\" ");
            add("--data", ModelStore.DataRoot);
            if (ModelStore.HasBundledData) add("--data", ModelStore.BundledData);
            add("--out", tmp);
            add("--template", ModelStore.BundledOnnx);
            add("--base", ModelStore.CurrentCkpt);
            if (!allowGpu) args.Append("--device cpu ");
            var psi = new ProcessStartInfo(exe, args.ToString())
            {
                UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true,
                StandardOutputEncoding = Encoding.UTF8, WorkingDirectory = Path.GetDirectoryName(exe),
            };
            busy = true;
            stopped = false;
            done = null;
            lastError = "";
            bar.Value = 0;
            lblStatus.Text = "学習ツールを起動しています…";
            DateTime t0 = DateTime.Now;
            try
            {
                proc = new Process { StartInfo = psi, EnableRaisingEvents = true };
                proc.OutputDataReceived += (s, e) => { if (e.Data != null) BeginInvoke((Action)(() => OnLine(e.Data, t0))); };
                proc.ErrorDataReceived += (s, e) => { if (!string.IsNullOrWhiteSpace(e.Data)) lastError = e.Data; };
                proc.Exited += (s, e) => BeginInvoke((Action)(() => OnExit(tmp)));
                proc.Start();
                proc.BeginOutputReadLine();
                proc.BeginErrorReadLine();
            }
            catch (Exception ex)
            {
                busy = false;
                proc = null;
                lblStatus.Text = "学習ツールを起動できませんでした: " + ex.Message;
            }
            UpdateButtons();
        }

        private void OnLine(string line, DateTime t0)
        {
            if (line.IndexOf('{') < 0) return;
            Dictionary<string, object> j;
            try { j = Json.Obj(Json.Parse(line)); } catch (Exception) { return; }
            switch (Json.S(j, "event"))
            {
                case "start":
                    lblStatus.Text = "学習用 " + Json.I(j, "train") + " セル、評価用 " + Json.I(j, "test") + " セル。" + (Json.S(j, "device") == "cuda" ? "GPU" : "CPU") + " で学習します…";
                    break;
                case "epoch":
                    int ep = Json.I(j, "epoch"), n = Math.Max(1, Json.I(j, "epochs"));
                    bar.Maximum = n;
                    bar.Value = Math.Min(n, ep);
                    double sec = (DateTime.Now - t0).TotalSeconds;
                    lblStatus.Text = "学習中  " + ep + " / " + n + " 回目    残り およそ " + FormatSec(sec / ep * (n - ep));
                    break;
                case "error":
                    lastError = Json.S(j, "message");
                    break;
                case "done":
                    done = j;
                    break;
            }
        }

        private static string FormatSec(double s)
        {
            return s < 90 ? Math.Max(1, (int)Math.Round(s)) + " 秒" : Math.Round(s / 60) + " 分";
        }

        private void Kill()
        {
            try { if (proc != null && !proc.HasExited) proc.Kill(); } catch (Exception) { }
        }

        private async void OnExit(string tmp)
        {
            int code = -1;
            try { code = proc.ExitCode; } catch (Exception) { }
            proc.Dispose();
            proc = null;
            UpdateButtons();
            if (stopped || code != 0 || done == null || !File.Exists(Path.Combine(tmp, "model.onnx")))
            {
                busy = false;
                bar.Value = 0;
                lblStatus.Text = stopped ? "学習を中止しました。モデルは変わっていません。" : "学習できませんでした: " + (lastError != "" ? lastError : "学習ツールが異常終了しました（終了コード " + code + "）");
                TryDelete(tmp);
                UpdateButtons();
                return;
            }
            // 差し替える前に、実際の認識と同じ経路（ONNX）で、取り分けた評価用のセルを読み比べる
            lblStatus.Text = "学習が終わりました。評価用のセルで、今のモデルと読み比べています…";
            string oldOnnx = ModelStore.CurrentOnnx, newOnnx = Path.Combine(tmp, "model.onnx"), data = ModelStore.DataRoot;
            try
            {
                Dictionary<string, object> a = await Task.Run(() => Native.EvalNum(oldOnnx, data, allowGpu));
                Dictionary<string, object> b = await Task.Run(() => Native.EvalNum(newOnnx, data, allowGpu));
                int oldOk = Json.I(a, "test_ok"), newOk = Json.I(b, "test_ok"), total = Json.I(b, "test_total");
                string cmp = "評価用 " + total + " セルのうち正しく読めた数:  今のモデル " + oldOk + "  →  新しいモデル " + newOk;
                // 同梱の版を学習した帳票のセルでも読み比べる（新しい資料に合わせた結果、元の帳票を読めなくなっていないか）
                int baseOld = 0, baseNew = 0, baseTotal = 0;
                if (ModelStore.HasBundledData)
                {
                    lblStatus.Text = cmp + "\r\n同梱のデータ（元の帳票）でも読み比べています…";
                    string bd = ModelStore.BundledData;
                    Dictionary<string, object> c = await Task.Run(() => Native.EvalNum(oldOnnx, bd, allowGpu));
                    Dictionary<string, object> d = await Task.Run(() => Native.EvalNum(newOnnx, bd, allowGpu));
                    baseOld = Json.I(c, "test_ok"); baseNew = Json.I(d, "test_ok"); baseTotal = Json.I(d, "test_total");
                    cmp += "\r\n同梱のデータ（元の帳票）の評価用 " + baseTotal + " セル:  今のモデル " + baseOld + "  →  新しいモデル " + baseNew;
                }
                if (newOk >= oldOk && baseNew >= baseOld && total >= ModelStore.MinTest)
                {
                    string ver = ModelStore.NextVersion(), dst = Path.Combine(ModelStore.Root, ver);
                    Directory.Move(tmp, dst);
                    Json.Save(Path.Combine(dst, "meta.json"), new Dictionary<string, object>
                    {
                        { "created", DateTime.Now.ToString("yyyy-MM-dd HH:mm") }, { "base", ModelStore.Active == "" ? "同梱" : ModelStore.Active },
                        { "train", Json.I(done, "train") }, { "test", total }, { "old_ok", oldOk }, { "new_ok", newOk },
                        { "base_total", baseTotal }, { "base_old", baseOld }, { "base_new", baseNew },
                        { "device", Json.S(done, "device") }, { "seconds", Json.Get(done, "seconds") }, { "epochs", Json.I(done, "epochs") },
                    });
                    ModelStore.Active = ver;
                    ModelChanged = true;
                    lblStatus.Text = cmp + "\r\n悪くなっていないので、新しいモデル（" + ver + "）に差し替えました。画面を閉じると、開いている資料を読み直します。";
                }
                else
                {
                    TryDelete(tmp);
                    lblStatus.Text = cmp + "\r\n" + (newOk >= oldOk && baseNew < baseOld ? "元の帳票で" : "") + "今のモデルより悪くなったので、差し替えませんでした。モデルは変わっていません。";
                }
            }
            catch (Exception ex)
            {
                TryDelete(tmp);
                lblStatus.Text = "評価できなかったので、差し替えませんでした: " + ex.Message;
            }
            busy = false;
            Fill();
        }

        private static void TryDelete(string dir)
        {
            try { if (Directory.Exists(dir)) Directory.Delete(dir, true); } catch (Exception) { }
        }
    }
}
