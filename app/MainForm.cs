// 主画面。左にページ一覧、右上にページ画像（座標ブロックは赤枠）、右下に読み取り結果の表・プロット・重複・項目対応。
using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace CoordPick
{
    internal sealed class MainForm : Form
    {
        // ---- 状態 ----
        private string pdfPath, workDir;
        private PdfFile pdf;
        private DocResult doc;
        private int currentPage;
        private PointRow selected;
        private Dictionary<string, Dictionary<string, object>> corrections = new Dictionary<string, Dictionary<string, object>>();
        private bool running, rerunPending, filling;
        private volatile bool cancel;
        private readonly List<PageImage> imageCache = new List<PageImage>();
        private int loadingPage;
        private bool pageDirty;      // 解析し直したので「このページ」の表を作り直す
        private string pagesSpec = "";   // 最後に「解析」を押したときのページ指定（修正の反映はこの範囲で行う）
        private bool plotFit = true;     // 次の更新でプロットを全体表示に戻す
        private bool loadingState;

        // ---- 部品 ----
        private readonly ToolStripButton btnOpen = new ToolStripButton("PDFを開く") { Name = "btnOpen" };
        private readonly ToolStripTextBox txtPages = new ToolStripTextBox { Name = "txtPages", AutoSize = false, Width = 170, ToolTipText = "OCRするページ。プリンターのページ指定と同じ書き方です。\n例: 1-5,100-  → 1〜5ページと100ページ以降\n　　32-150,153 → 32〜150ページと153ページ\n　　-10 → 10ページまで\n空欄なら全ページ" };
        private readonly ToolStripLabel lblPages = new ToolStripLabel("") { Name = "lblPages" };
        private readonly ToolStripButton btnRun = new ToolStripButton("解析") { Name = "btnRun", Enabled = false };
        private readonly ToolStripButton btnCancel = new ToolStripButton("中止") { Name = "btnCancel", Enabled = false };
        private readonly ToolStripButton btnCsv = new ToolStripButton("CSV出力") { Name = "btnCsv", Enabled = false };
        private readonly ToolStripButton btnClear = new ToolStripButton("結果をクリア") { Name = "btnClear", Enabled = false, ToolTipText = "この資料の解析結果を消して、解析前の状態に戻す" };
        private readonly ToolStripButton btnTrain = new ToolStripButton("学習…") { Name = "btnTrain", ToolTipText = "数値の認識器を、たまったデータで学習し直す。版の切り替えもここで行う" };
        private readonly ToolStripButton btnCpu = new ToolStripButton("CPUだけで実行") { Name = "btnCpu", CheckOnClick = true, ToolTipText = "オンにするとGPUを使わない" };
        private readonly ToolStripButton btnForce = new ToolStripButton("OCRをやり直す") { Name = "btnForce", CheckOnClick = true, ToolTipText = "保存済みのOCR結果を使わずに読み直す" };
        private readonly ToolStripLabel lblDevice = new ToolStripLabel("") { Name = "lblDevice", Alignment = ToolStripItemAlignment.Right };
        private readonly ToolStripStatusLabel lblStatus = new ToolStripStatusLabel("PDFを開いてください") { Spring = true, TextAlign = ContentAlignment.MiddleLeft };
        private readonly ToolStripProgressBar progress = new ToolStripProgressBar { Width = 220, Visible = false };
        private readonly CheckBox chkOnlyBlocks = new CheckBox { Text = "座標ブロックのあるページだけ", Dock = DockStyle.Top, Height = 26, Padding = new Padding(6, 2, 0, 0), Name = "chkOnlyBlocks" };
        private readonly CheckBox chkOnlyReview = new CheckBox { Text = "要確認のあるページだけ", Dock = DockStyle.Top, Height = 24, Padding = new Padding(6, 0, 0, 0), Name = "chkOnlyReview" };
        private readonly CheckBox chkMap = new CheckBox { Text = "背景地図", AutoSize = true, Name = "chkMap", Margin = new Padding(6, 5, 4, 0) };
        private readonly ComboBox cmbSource = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 160, Name = "cmbSource" };
        private readonly ComboBox cmbZone = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 330, Name = "cmbZone" };
        private readonly ComboBox cmbAlpha = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 64, Name = "cmbAlpha" };
        private readonly ListView pageList = new ListView { ShowItemToolTips = true, Dock = DockStyle.Fill, View = View.Details, FullRowSelect = true, HideSelection = false, MultiSelect = false, Name = "pageList" };
        private readonly PageView view = new PageView { Dock = DockStyle.Fill, Name = "pageView" };
        private readonly StripView strip = new StripView { Dock = DockStyle.Top, Height = 64, Name = "strip" };
        private readonly TabControl tabs = new TabControl { Dock = DockStyle.Fill, Name = "tabs" };
        private readonly DataGridView gridPage = new DataGridView { Name = "gridPage" };
        private readonly DataGridView gridReview = new DataGridView { Name = "gridReview" };
        private readonly DataGridView gridAll = new DataGridView { Name = "gridAll" };
        private readonly DataGridView gridBlock = new DataGridView { Name = "gridBlock" };
        private readonly DataGridView gridDup = new DataGridView { Name = "gridDup" };
        private readonly DataGridView gridProf = new DataGridView { Name = "gridProf" };
        private readonly Label lblBlock = new Label { Dock = DockStyle.Top, Height = 24, Padding = new Padding(4, 4, 0, 0) };
        private readonly PlotView plot = new PlotView { Dock = DockStyle.Fill, Name = "plot" };
        private readonly SplitContainer mainSplit = new SplitContainer { Dock = DockStyle.Fill };
        private readonly SplitContainer rightSplit = new SplitContainer { Dock = DockStyle.Fill, Orientation = Orientation.Horizontal };
        private TabPage tabPage, tabReview, tabAll, tabBlock, tabPlot, tabDup, tabProf;

        private readonly string[] startArgs;

        public MainForm(string[] args)
        {
            startArgs = args;
            Text = "CoordPick";
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }
            Font = new Font("Yu Gothic UI", 9f);
            ClientSize = new Size(1500, 940);
            StartPosition = FormStartPosition.CenterScreen;
            BuildUi();
        }

        // ================= 画面の組み立て =================

        private void BuildUi()
        {
            var tools = new ToolStrip { GripStyle = ToolStripGripStyle.Hidden, Padding = new Padding(4, 2, 4, 2) };
            tools.Items.AddRange(new ToolStripItem[] {
                btnOpen, new ToolStripSeparator(), new ToolStripLabel("OCR対象ページ:"), txtPages, lblPages, btnRun, btnCancel,
                new ToolStripSeparator(), btnCsv, btnClear, new ToolStripSeparator(), btnCpu, btnForce, new ToolStripSeparator(), btnTrain, lblDevice });
            btnOpen.Click += (s, e) => OpenDialog();
            btnRun.Click += (s, e) => StartRun(true);
            btnCancel.Click += (s, e) => { cancel = true; lblStatus.Text = "中止しています…"; };
            // ダイアログはツールバーのクリック処理を抜けてから開く（処理の中で開くと、UIオートメーションからダイアログの中が読めなくなる）
            btnCsv.Click += (s, e) => BeginInvoke((Action)ExportCsv);
            btnClear.Click += (s, e) => BeginInvoke((Action)ClearResults);
            btnTrain.Click += (s, e) => BeginInvoke((Action)OpenTraining);
            txtPages.TextChanged += (s, e) => UpdatePagesLabel();
            txtPages.KeyDown += (s, e) => { if (e.KeyCode == Keys.Enter && btnRun.Enabled) { e.SuppressKeyPress = true; StartRun(true); } };

            var status = new StatusStrip();
            status.Items.AddRange(new ToolStripItem[] { lblStatus, progress });

            pageList.Columns.Add("ページ", 62);
            pageList.Columns.Add("ブロック", 62, HorizontalAlignment.Right);
            pageList.Columns.Add("点", 48, HorizontalAlignment.Right);
            pageList.Columns.Add("要確認", 58, HorizontalAlignment.Right);
            pageList.SelectedIndexChanged += (s, e) =>
            {
                if (filling || pageList.SelectedItems.Count == 0) return;
                selected = null;
                ShowPage((int)pageList.SelectedItems[0].Tag, false);
            };
            chkOnlyBlocks.CheckedChanged += (s, e) => FillPageList();
            chkOnlyReview.CheckedChanged += (s, e) => FillPageList();
            mainSplit.Panel1.Controls.Add(pageList);
            mainSplit.Panel1.Controls.Add(chkOnlyReview);
            mainSplit.Panel1.Controls.Add(chkOnlyBlocks);

            view.BlockClicked += OnBlockClicked;
            view.BlockMenu += ShowBlockMenu;
            view.BlockExcludeKey += SetBlockExcluded;
            plot.PointClicked += p => SelectPoint(p, null);

            // プロットの背景地図の設定
            var mapBar = new FlowLayoutPanel { Dock = DockStyle.Top, Height = 32, WrapContents = false, Name = "mapBar" };
            foreach (TileSource ts in Tiles.Sources) cmbSource.Items.Add(ts.Name);
            cmbZone.Items.Add("（座標系を選ぶ）");
            cmbZone.Items.AddRange(Geo.ZoneNames);
            cmbAlpha.Items.AddRange(new object[] { "0%", "25%", "50%", "75%" });
            cmbSource.SelectedIndex = 0; cmbZone.SelectedIndex = 0; cmbAlpha.SelectedIndex = 0;
            Func<string, Label> cap = t => new Label { Text = t, AutoSize = true, Margin = new Padding(10, 7, 0, 0) };
            mapBar.Controls.AddRange(new Control[] { chkMap, cmbSource, cap("座標系:"), cmbZone, cap("地図の透明度:"), cmbAlpha });
            chkMap.CheckedChanged += (s, e) => MapSettingChanged(true);
            cmbSource.SelectedIndexChanged += (s, e) => MapSettingChanged(false);
            cmbZone.SelectedIndexChanged += (s, e) => MapSettingChanged(false);
            cmbAlpha.SelectedIndexChanged += (s, e) => MapSettingChanged(false);

            foreach (DataGridView g in new[] { gridPage, gridReview, gridAll }) SetupPointGrid(g);
            SetupListGrid(gridBlock);
            SetupListGrid(gridDup);
            SetupListGrid(gridProf);
            gridDup.Columns.Add("kind", "種別");
            gridDup.Columns.Add("label", "点名／点番号");
            gridDup.Columns.Add("detail", "内容");
            gridDup.Columns.Add("count", "件数");
            gridDup.Columns.Add("where", "場所（選ぶと最初の場所へ移動。ダブルクリックで次の場所）");
            gridDup.Columns["kind"].Width = 220; gridDup.Columns["label"].Width = 130; gridDup.Columns["detail"].Width = 420;
            gridDup.Columns["count"].Width = 50; gridDup.Columns["where"].Width = 520;
            gridDup.SelectionChanged += (s, e) => JumpDup(false);
            gridDup.CellDoubleClick += (s, e) => JumpDup(true);

            gridProf.Columns.Add("id", "様式");
            gridProf.Columns.Add("state", "状態");
            gridProf.Columns.Add("blocks", "この資料のブロック数");
            gridProf.Columns.Add("map", "項目名 → 意味");
            gridProf.Columns["id"].Width = 170; gridProf.Columns["state"].Width = 90; gridProf.Columns["blocks"].Width = 140; gridProf.Columns["map"].Width = 900;
            gridProf.CellDoubleClick += (s, e) => EditSelectedProfile();
            var btnProf = new Button { Text = "選んだ様式の対応を確認・変更…", Dock = DockStyle.Top, Height = 30, Name = "btnProfile" };
            btnProf.Click += (s, e) => EditSelectedProfile();

            tabPage = Tab("このページ", gridPage);
            tabReview = Tab("要確認", gridReview);
            tabAll = Tab("全点", gridAll);
            tabBlock = Tab("ブロックの読み（全列）", gridBlock, lblBlock);
            tabPlot = Tab("プロット", plot, mapBar);
            tabDup = Tab("重複", gridDup);
            tabProf = Tab("項目対応", gridProf, btnProf);

            var bottom = new Panel { Dock = DockStyle.Fill };
            bottom.Controls.Add(tabs);
            bottom.Controls.Add(strip);
            rightSplit.Panel1.Controls.Add(view);
            rightSplit.Panel2.Controls.Add(bottom);
            mainSplit.Panel2.Controls.Add(rightSplit);

            Controls.Add(mainSplit);
            Controls.Add(tools);
            Controls.Add(status);

            lblDevice.Click += (s, e) =>
            {
                if (gpuReason.Length > 0)
                    MessageBox.Show(this, gpuReason + "\n\n（Ctrl+C でこの文章を写せます）", "GPUを使えなかった理由", MessageBoxButtons.OK, MessageBoxIcon.Information);
            };
            Load += (s, e) =>
            {
                mainSplit.SplitterDistance = 252;
                rightSplit.SplitterDistance = (int)(rightSplit.Height * 0.56);
                lblDevice.Text = "コア " + Native.Version();
                lblDevice.ToolTipText = "解析でOCRをすると、GPUとCPUのどちらで動いたかをここに出す";
                if (startArgs.Length > 0 && File.Exists(startArgs[0]))
                {
                    OpenPdf(startArgs[0]);
                    if (startArgs.Length > 1 && !startArgs[1].StartsWith("--")) txtPages.Text = startArgs[1];
                    if (startArgs.Contains("--map-ok")) GlobalSettings()["map_notice_ok"] = true;      // 動作確認用: 地図の通信の確認を出さない
                    if (startArgs.Contains("--run")) StartRun(true);
                }
            };
            FormClosing += (s, e) => { cancel = true; };
            FormClosed += (s, e) => { foreach (PageImage i in imageCache) i.Dispose(); pdf?.Dispose(); };
            AllowDrop = true;
            DragEnter += (s, e) => { if (e.Data.GetDataPresent(DataFormats.FileDrop)) e.Effect = DragDropEffects.Copy; };
            DragDrop += (s, e) =>
            {
                var files = e.Data.GetData(DataFormats.FileDrop) as string[];
                if (files != null && files.Length > 0 && files[0].EndsWith(".pdf", StringComparison.OrdinalIgnoreCase)) OpenPdf(files[0]);
            };
        }

        private TabPage Tab(string title, Control main, Control top = null)
        {
            var t = new TabPage(title);
            main.Dock = DockStyle.Fill;
            t.Controls.Add(main);
            if (top != null) t.Controls.Add(top);
            tabs.TabPages.Add(t);
            return t;
        }

        private static void SetupListGrid(DataGridView g)
        {
            g.AllowUserToAddRows = false;
            g.AllowUserToDeleteRows = false;
            g.AllowUserToResizeRows = false;
            g.RowHeadersVisible = false;
            g.ReadOnly = true;
            g.MultiSelect = false;
            g.SelectionMode = DataGridViewSelectionMode.FullRowSelect;
            g.BackgroundColor = SystemColors.Window;
            g.BorderStyle = BorderStyle.None;
            g.ColumnHeadersHeightSizeMode = DataGridViewColumnHeadersHeightSizeMode.AutoSize;
            g.RowTemplate.Height = 24;
        }

        /// <summary>点の一覧の表。点番号・点名・X・Yはその場で直せる。</summary>
        private void SetupPointGrid(DataGridView g)
        {
            SetupListGrid(g);
            g.ReadOnly = false;
            g.MultiSelect = true;       // 複数の行をまとめて直す（上位の桁を補う）ため
            g.SelectionMode = DataGridViewSelectionMode.CellSelect;
            g.EditMode = DataGridViewEditMode.EditOnKeystrokeOrF2;
            Action<string, string, int, bool> add = (name, title, width, edit) =>
                g.Columns.Add(new DataGridViewTextBoxColumn { Name = name, HeaderText = title, Width = width, ReadOnly = !edit, SortMode = DataGridViewColumnSortMode.NotSortable });
            add("where", "場所", 96, false);
            add("no", "点番号", 80, true);
            add("name_raw", "点名（読み）", 100, true);
            add("name", "点名（CSV）", 100, false);
            add("x", "X", 110, true);
            add("y", "Y", 110, true);
            add("xs", "Xの状態", 96, false);
            add("ys", "Yの状態", 96, false);
            g.Columns.Add(new DataGridViewCheckBoxColumn { Name = "confirmed", HeaderText = "確認済", Width = 56 });
            g.Columns.Add(new DataGridViewCheckBoxColumn { Name = "excluded", HeaderText = "除外", Width = 48 });
            add("note", "備考", 760, false);
            foreach (string c in new[] { "x", "y" }) g.Columns[c].DefaultCellStyle.Alignment = DataGridViewContentAlignment.MiddleRight;
            foreach (string c in new[] { "no", "name_raw", "x", "y" }) g.Columns[c].HeaderCell.Style.Font = new Font(Font, FontStyle.Bold);

            g.SelectionChanged += (s, e) =>
            {
                if (filling || g.CurrentRow == null || !g.Focused && !g.IsCurrentCellInEditMode) return;
                var p = g.CurrentRow.Tag as PointRow;
                if (p != null && (selected == null || selected.Key != p.Key)) SelectPoint(p, g);
            };
            g.CellClick += (s, e) =>
            {
                if (e.RowIndex < 0) return;
                var p = g.Rows[e.RowIndex].Tag as PointRow;
                if (p != null && (selected == null || selected.Key != p.Key)) SelectPoint(p, g);
            };
            g.CurrentCellDirtyStateChanged += (s, e) =>
            {
                if (g.CurrentCell is DataGridViewCheckBoxCell && g.IsCurrentCellDirty) g.CommitEdit(DataGridViewDataErrorContexts.Commit);
            };
            g.CellValueChanged += (s, e) => { if (!filling && e.RowIndex >= 0) OnCellEdited(g, e.RowIndex, g.Columns[e.ColumnIndex].Name); };

            var menu = new ContextMenuStrip();
            menu.Items.Add("この行の修正を取り消す", null, (s, e) =>
            {
                var p = g.CurrentRow?.Tag as PointRow;
                if (p == null || !corrections.Remove(p.Key)) return;
                SaveCorrections();
                Reanalyze();
            });
            menu.Items.Add(new ToolStripMenuItem("選んだ行の上位の桁を補う...", null, (s, e) => BeginInvoke((Action)(() => FillUpperDigits(g)))) { Name = "miUpperDigits" });
            menu.Items.Add(new ToolStripMenuItem("選んだ行をまとめて同じ値にする...", null, (s, e) => BeginInvoke((Action)(() => SetSameValue(g)))) { Name = "miSameValue" });
            g.ContextMenuStrip = menu;
        }

        /// <summary>選んだ行（複数可）の1つの項目（点番号・点名・X・Y）を、まとめて同じ値にする。結果は人の修正として残す。</summary>
        private void SetSameValue(DataGridView g)
        {
            List<PointRow> rows = g.SelectedCells.Cast<DataGridViewCell>().Select(c => c.OwningRow).Distinct()
                .OrderBy(r => r.Index).Select(r => r.Tag as PointRow).Where(p => p != null && !p.BlockExcluded).ToList();
            if (rows.Count == 0) { lblStatus.Text = "同じ値にする行を選んでください（Ctrl や Shift を押しながらクリックすると複数選べます）"; return; }
            // 最初に出す項目は、いま居る列。値は、いま居る行（なければ最初の行）のもの
            PointRow cur = g.CurrentRow?.Tag as PointRow;
            if (cur == null || !rows.Contains(cur)) cur = rows[0];
            Func<PointRow, string, string> val = (p, col) =>
                col == "no" ? p.No : col == "name_raw" ? p.NameRaw : col == "x" ? (p.X != "" ? p.X : p.XRaw) : (p.Y != "" ? p.Y : p.YRaw);
            string column = g.CurrentCell != null ? g.Columns[g.CurrentCell.ColumnIndex].Name : "";
            if (column == "name") column = "name_raw";
            using (var dlg = new SameValueDialog(rows.Count, column, SameValueDialog.Items.Select(it => val(cur, it[0]) ?? "").ToArray()))
            {
                if (dlg.ShowDialog(this) != DialogResult.OK) return;
                string key = dlg.Column == "name_raw" ? "name" : dlg.Column;
                int done = 0;
                foreach (PointRow p in rows)
                {
                    if (val(p, dlg.Column) == dlg.Value) continue;
                    Dictionary<string, object> c;
                    if (!corrections.TryGetValue(p.Key, out c))
                        c = new Dictionary<string, object> { { "page", p.Page }, { "block", p.Block }, { "row", p.Row }, { "x_raw", p.XRaw }, { "y_raw", p.YRaw } };
                    c[key] = dlg.Value;
                    corrections[p.Key] = c;
                    ++done;
                }
                if (done > 0) { SaveCorrections(); selected = cur; Reanalyze(); }
                string title = SameValueDialog.Items.First(it => it[0] == dlg.Column)[1];
                lblStatus.Text = done + " 行の" + title + "を「" + dlg.Value + "」にしました" + (done < rows.Count ? "（" + (rows.Count - done) + " 行は元から同じ値）" : "");
            }
        }
        /// <summary>選んだ行（複数可）のX・Yに、省略されている上位の桁を補う。結果は人の修正として残す。</summary>
        private void FillUpperDigits(DataGridView g)
        {
            List<PointRow> rows = g.SelectedCells.Cast<DataGridViewCell>().Select(c => c.OwningRow).Distinct()
                .OrderBy(r => r.Index).Select(r => r.Tag as PointRow).Where(p => p != null && !p.BlockExcluded).ToList();
            if (rows.Count == 0) { lblStatus.Text = "上位の桁を補う行を選んでください（Ctrl や Shift を押しながらクリックすると複数選べます）"; return; }
            Func<PointRow, bool, string> val = (p, isX) => isX ? (p.X != "" ? p.X : p.XRaw) : (p.Y != "" ? p.Y : p.YRaw);
            // 候補: 最初に選んだ行と同じブロックで、それより上にある、整数部の桁数が多い行のうち最も近いもの
            Func<bool, string> suggest = isX =>
            {
                int n = rows.Max(p => UpperDigits.IntLen(val(p, isX)));
                if (n == 0) return "";
                PointRow first = rows[0];
                PointRow up = doc.Points.Where(p => p.Page == first.Page && p.Block == first.Block && p.Row < first.Row && UpperDigits.IntLen(val(p, isX)) > n)
                    .OrderByDescending(p => p.Row).FirstOrDefault();
                return up == null ? "" : UpperDigits.Suggest(val(up, isX), n);
            };
            using (var dlg = new OffsetDialog(rows.Count, suggest(true), suggest(false)))
            {
                if (dlg.ShowDialog(this) != DialogResult.OK) return;
                int done = 0;
                var failed = new List<string>();
                foreach (PointRow p in rows)
                {
                    var set = new Dictionary<string, string>();
                    foreach (bool isX in new[] { true, false })
                    {
                        string off = isX ? dlg.OffX : dlg.OffY;
                        if (off == "") continue;
                        string why, v = UpperDigits.Apply(off, val(p, isX), out why);
                        if (v != null && !Regex.IsMatch(v, @"^-?\d+\.\d+$")) { v = null; why = "小数点のない値になる"; }
                        if (v == null) { failed.Add(p.Where + " の" + (isX ? "X" : "Y") + "（" + val(p, isX) + "）: " + why); set = null; break; }
                        set[isX ? "x" : "y"] = v;
                    }
                    if (set == null) continue;      // XとYの片方だけ直ることのないよう、行ごと見送る
                    Dictionary<string, object> c;
                    if (!corrections.TryGetValue(p.Key, out c))
                        c = new Dictionary<string, object> { { "page", p.Page }, { "block", p.Block }, { "row", p.Row }, { "x_raw", p.XRaw }, { "y_raw", p.YRaw } };
                    foreach (var kv in set) c[kv.Key] = kv.Value;
                    corrections[p.Key] = c;
                    ++done;
                }
                if (done > 0) { SaveCorrections(); selected = rows[0]; Reanalyze(); }
                lblStatus.Text = done + " 行の上位の桁を補いました" + (failed.Count > 0 ? "。" + failed.Count + " 行は補えませんでした" : "");
                if (failed.Count > 0)
                    MessageBox.Show(this, "次の行は補えなかったので、そのままにしました。\r\n\r\n" + string.Join("\r\n", failed.Take(12)) + (failed.Count > 12 ? "\r\n…ほか " + (failed.Count - 12) + " 行" : ""),
                                    "上位の桁を補う", MessageBoxButtons.OK, MessageBoxIcon.Information);
            }
        }

        // ================= PDFを開く =================

        private void OpenDialog()
        {
            using (var dlg = new OpenFileDialog { Filter = "PDF (*.pdf)|*.pdf", Title = "資料のPDFを開く" })
                if (dlg.ShowDialog(this) == DialogResult.OK) OpenPdf(dlg.FileName);
        }

        private void OpenPdf(string path)
        {
            if (running) { MessageBox.Show(this, "解析中です。終わってから開いてください。", Text); return; }
            try
            {
                var opened = new PdfFile(path);
                pdf?.Dispose();
                pdf = opened;
            }
            catch (Exception ex)
            {
                MessageBox.Show(this, ex.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
                return;
            }
            foreach (PageImage i in imageCache) i.Dispose();
            imageCache.Clear();
            pdfPath = path;
            workDir = Paths.WorkDir(path);
            Text = "CoordPick - " + Path.GetFileName(path);
            corrections = LoadCorrections();
            LoadState();
            doc = DocResult.Exists(workDir) ? DocResult.Load(workDir) : null;
            selected = null;
            currentPage = 0;
            btnRun.Enabled = true;
            plotFit = true;
            chkOnlyReview.Checked = false;
            chkOnlyBlocks.Checked = doc != null;
            RefreshAll();
            lblStatus.Text = doc == null ? "全 " + pdf.PageCount + " ページ。OCR対象ページを指定して「解析」を押してください（例 1-5,100-。空欄なら全ページ）" : Summary();
        }

        // ================= 解析 =================

        private void StartRun(bool byUser)
        {
            if (pdf == null || running) return;
            if (byUser)
            {
                List<int> target = PageSpec.Parse(txtPages.Text, pdf.PageCount);
                if (target == null || target.Count == 0)
                {
                    MessageBox.Show(this, (target == null ? "OCR対象ページの書き方を確かめてください。" : "指定に当てはまるページがありません（全 " + pdf.PageCount + " ページ）。") +
                        "\r\n\r\n例:  1-5,100-   （1〜5ページと100ページ以降）\r\n　　 32-150,153 （32〜150ページと153ページ）\r\n　　 空欄        （全ページ）", "OCR対象ページ", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    return;
                }
                pagesSpec = PageSpec.Normalize(txtPages.Text);
                txtPages.Text = pagesSpec;
                plotFit = true;
            }
            running = true;
            cancel = false;
            rerunPending = false;
            btnRun.Enabled = btnOpen.Enabled = btnClear.Enabled = false;
            btnCancel.Enabled = true;
            progress.Visible = byUser;
            progress.Value = 0;
            if (byUser) lblStatus.Text = "解析中…（初回はOCRに時間がかかります）";
            string pages = pagesSpec;
            SaveState();
            var opt = new Dictionary<string, object>
            {
                { "pdf", pdfPath }, { "pages", pages }, { "out", workDir },
                { "cache", Environment.GetEnvironmentVariable("SOKURYO_CACHE") ?? Path.Combine(workDir, "ocr") },
                { "profiles", Paths.Profiles }, { "models", Paths.Models },
                { "corrections", Path.Combine(workDir, "corrections.json") },
                { "use_gpu", !btnCpu.Checked }, { "force_ocr", byUser && btnForce.Checked },
                { "num_model", ModelStore.ActiveOnnx },
            };
            DateTime t0 = DateTime.Now;
            Task.Run(() => Native.Run(opt, (done, total) =>
            {
                if (byUser) BeginInvoke((Action)(() =>
                {
                    progress.Maximum = Math.Max(1, total);
                    progress.Value = Math.Min(done, progress.Maximum);
                    lblStatus.Text = "OCR " + done + " / " + total + " ページ";
                }));
                return !cancel;
            })).ContinueWith(t => BeginInvoke((Action)(() => RunFinished(t, byUser, t0))));
        }

        private void RunFinished(Task<Dictionary<string, object>> t, bool byUser, DateTime t0)
        {
            running = false;
            btnRun.Enabled = btnOpen.Enabled = true;
            btnCancel.Enabled = false;
            progress.Visible = false;
            btnForce.Checked = false;
            if (t.IsFaulted)
            {
                string msg = t.Exception.InnerException?.Message ?? t.Exception.Message;
                lblStatus.Text = "解析できませんでした: " + msg;
                if (byUser && !cancel) MessageBox.Show(this, msg, Text, MessageBoxButtons.OK, MessageBoxIcon.Error);
                return;
            }
            Dictionary<string, object> res = t.Result;
            if (Json.I(res, "ocr_pages") > 0)
                ShowDevice(Json.B(res, "gpu"), Json.S(res, "gpu_error"), btnCpu.Checked);
            doc = DocResult.Load(workDir);
            if (byUser) chkOnlyBlocks.Checked = true;
            RefreshAll();
            lblStatus.Text = Summary() + (byUser ? "    （" + (DateTime.Now - t0).TotalSeconds.ToString("0.0") + " 秒）" : "");
            if (rerunPending) { StartRun(false); return; }
            if (byUser) AskNewProfiles();
        }

        /// <summary>修正や項目対応の変更を反映する。OCRは保存済みなので1〜2秒で終わる。</summary>
        private void Reanalyze()
        {
            if (running) rerunPending = true; else StartRun(false);
        }

        private string Summary()
        {
            if (doc == null) return "";
            int blocks = doc.Blocks.Values.Sum(b => b.Count);
            return "ページ " + doc.Pages.Count + "   ブロック " + blocks + "   行 " + doc.Points.Count + "   CSVに出る点 " + doc.Points.Count(p => p.Use) +
                   "   エラー行 " + doc.Points.Count(p => p.HasError && !p.Excluded) + "   要確認 " + doc.Points.Count(p => p.NeedsReview) + "   重複の報告 " + doc.Dups.Count;
        }

        private string gpuReason = "";

        /// <summary>右上に、OCRがGPUとCPUのどちらで動いたかを出す。GPUを使えなかったときは理由も見られるようにする。</summary>
        private void ShowDevice(bool gpu, string error, bool cpuOnly)
        {
            if (gpu) { gpuReason = ""; lblDevice.Text = "GPU（CUDA）で実行"; lblDevice.ToolTipText = "OCRはGPUで動いた"; }
            else if (cpuOnly) { gpuReason = ""; lblDevice.Text = "CPUで実行"; lblDevice.ToolTipText = "「CPUだけで実行」がオンなのでGPUを使っていない"; }
            else if (error.Length > 0)
            {
                gpuReason = error;
                lblDevice.Text = "CPUで実行（GPU不可・クリックで理由）";
                lblDevice.ToolTipText = error;
            }
            else { gpuReason = ""; lblDevice.Text = "CPUで実行"; lblDevice.ToolTipText = ""; }
        }

        // ================= 認識器の学習 =================

        private void OpenTraining()
        {
            if (running) { MessageBox.Show(this, "解析中です。終わってから開いてください。", Text); return; }
            Func<string, Task<Dictionary<string, object>>> collect = null;
            if (pdf != null && doc != null) collect = CollectTrainData;
            using (var dlg = new TrainDialog(Font, workDir == null ? "" : Path.GetFileName(workDir), !btnCpu.Checked, collect))
            {
                dlg.ShowDialog(this);
                // 使うモデルが変わったら読み直す（数値の読み直しだけなので、OCR全体よりずっと短い）
                if (dlg.ModelChanged && pdf != null && doc != null)
                {
                    lblStatus.Text = "新しいモデルで数値を読み直しています…";
                    StartRun(false);
                }
            }
        }

        /// <summary>開いている資料から、学習データ（値を確かめられたセルの画像と値）を書き出す。</summary>
        private Task<Dictionary<string, object>> CollectTrainData(string trainOut)
        {
            if (running) throw new InvalidOperationException("解析中です");
            running = true;
            btnRun.Enabled = btnOpen.Enabled = btnClear.Enabled = false;
            var opt = new Dictionary<string, object>
            {
                { "pdf", pdfPath }, { "pages", pagesSpec }, { "out", workDir },
                { "cache", Environment.GetEnvironmentVariable("SOKURYO_CACHE") ?? Path.Combine(workDir, "ocr") },
                { "profiles", Paths.Profiles }, { "models", Paths.Models },
                { "corrections", Path.Combine(workDir, "corrections.json") },
                { "use_gpu", !btnCpu.Checked }, { "force_ocr", false },
                { "num_model", ModelStore.ActiveOnnx }, { "train_out", trainOut },
            };
            var tcs = new TaskCompletionSource<Dictionary<string, object>>();
            Task.Run(() => Native.Run(opt, null)).ContinueWith(t => BeginInvoke((Action)(() =>
            {
                running = false;
                btnRun.Enabled = btnOpen.Enabled = true;
                btnClear.Enabled = doc != null;
                if (t.IsFaulted) tcs.SetException(t.Exception.InnerException ?? t.Exception); else tcs.SetResult(t.Result);
            })));
            return tcs.Task;
        }

        // ================= 結果のクリア =================

        private void ClearResults()
        {
            if (pdf == null || doc == null || running) return;
            bool hasFix = corrections.Count > 0;
            using (var dlg = new Form { Text = "結果をクリア", Name = "dlgClear", FormBorderStyle = FormBorderStyle.FixedDialog, StartPosition = FormStartPosition.CenterParent,
                                        ClientSize = new Size(470, 190), MinimizeBox = false, MaximizeBox = false, ShowInTaskbar = false, Font = Font })
            {
                var msg = new Label { Text = "この資料の解析結果を消して、解析前の状態に戻します。\r\nPDFと、登録済みの項目名の対応は変わりません。", Location = new Point(16, 14), Size = new Size(440, 40) };
                var chkFix = new CheckBox { Name = "chkClearFix", Text = "人が行った修正・確認・除外も消す（" + corrections.Count + " 件）", Location = new Point(18, 62), Size = new Size(440, 24), Enabled = hasFix };
                var chkOcr = new CheckBox { Name = "chkClearOcr", Text = "保存済みのOCR結果も消す（次の解析で読み直すので時間がかかる）", Location = new Point(18, 90), Size = new Size(440, 24) };
                var ok = new Button { Name = "btnClearOk", Text = "クリア", DialogResult = DialogResult.OK, Location = new Point(262, 146), Size = new Size(92, 30) };
                var ng = new Button { Name = "btnClearCancel", Text = "キャンセル", DialogResult = DialogResult.Cancel, Location = new Point(364, 146), Size = new Size(92, 30) };
                dlg.Controls.AddRange(new Control[] { msg, chkFix, chkOcr, ok, ng });
                dlg.AcceptButton = ok; dlg.CancelButton = ng; dlg.ActiveControl = ng;
                if (dlg.ShowDialog(this) != DialogResult.OK) return;
                try
                {
                    foreach (string f in new[] { "points_all.json", "duplicates.json", "points.csv", "report.txt" })
                        File.Delete(Path.Combine(workDir, f));
                    string blocks = Path.Combine(workDir, "blocks");
                    if (Directory.Exists(blocks)) Directory.Delete(blocks, true);
                    if (chkFix.Checked) { corrections.Clear(); File.Delete(CorrectionsPath); }
                    string ocr = Path.Combine(workDir, "ocr");       // SOKURYO_CACHE で別の場所を使っているときは触らない
                    if (chkOcr.Checked && Environment.GetEnvironmentVariable("SOKURYO_CACHE") == null && Directory.Exists(ocr)) Directory.Delete(ocr, true);
                }
                catch (Exception ex)
                {
                    MessageBox.Show(this, "消せないファイルがありました。\r\n" + ex.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                }
                bool fixKept = !chkFix.Checked && hasFix;
                doc = DocResult.Exists(workDir) ? DocResult.Load(workDir) : null;
                selected = null;
                plotFit = true;
                chkOnlyReview.Checked = false;
                chkOnlyBlocks.Checked = doc != null;
                RefreshAll();
                lblStatus.Text = "解析結果をクリアしました。" + (fixKept ? "人の修正は残してあり、同じページを解析すると再び反映されます。" : "") + "「解析」でやり直せます。";
            }
        }

        // ================= 表示の更新 =================

        private void RefreshAll()
        {
            FillPageList();
            IEnumerable<PointRow> pts = doc == null ? Enumerable.Empty<PointRow>() : doc.Points;
            FillPoints(gridReview, pts.Where(p => p.NeedsReview).OrderBy(p => p.Priority).ThenBy(p => p.Page).ThenBy(p => p.Block).ThenBy(p => p.Row));
            FillPoints(gridAll, pts);
            FillDups();
            FillProfiles();
            var problems = new HashSet<string>(doc == null ? Enumerable.Empty<string>() :
                doc.Dups.Where(d => !d.Kind.StartsWith("完全重複")).SelectMany(d => d.Where));
            plot.SetPoints(pts.Where(p => p.Use), problems, plotFit);
            plotFit = false;
            tabReview.Text = "要確認 (" + gridReview.Rows.Count + ")";
            tabAll.Text = "全点 (" + gridAll.Rows.Count + ")";
            tabDup.Text = "重複 (" + gridDup.Rows.Count + ")";
            btnCsv.Enabled = doc != null;
            btnClear.Enabled = doc != null && !running;

            pageDirty = true;
            PointRow keep = selected == null || doc == null ? null : doc.Points.FirstOrDefault(p => p.Key == selected.Key);
            selected = null;
            if (keep != null) { SelectPoint(keep, null); return; }
            int page = currentPage;
            if (page == 0)
                page = doc == null ? 1 : doc.Pages.Where(p => doc.BlocksOf(p).Count > 0).DefaultIfEmpty(doc.Pages.DefaultIfEmpty(1).First()).First();
            // ブロックのあるページだけを並べているときは、ブロックのあるページを開く
            if (doc != null && chkOnlyBlocks.Checked && doc.BlocksOf(page).Count == 0)
                page = doc.Pages.Where(p => doc.BlocksOf(p).Count > 0).DefaultIfEmpty(page).First();
            if (pdf != null) ShowPage(page, true);
        }

        private void FillPageList()
        {
            filling = true;
            pageList.BeginUpdate();
            pageList.Items.Clear();
            // 解析していないページも並べる（ページ指定で一部だけ解析した資料でも全ページを見られるように）
            IEnumerable<int> pages = pdf != null ? Enumerable.Range(1, pdf.PageCount) : Enumerable.Empty<int>();
            var analyzed = new HashSet<int>(doc == null ? Enumerable.Empty<int>() : doc.Pages);
            ILookup<int, PointRow> byPage = (doc == null ? Enumerable.Empty<PointRow>() : doc.Points).ToLookup(p => p.Page);
            foreach (int p in pages)
            {
                int nb = doc == null ? 0 : doc.BlocksOf(p).Count;
                if (doc != null && chkOnlyBlocks.Checked && nb == 0) continue;
                int review = byPage[p].Count(x => x.NeedsReview);
                if (doc != null && chkOnlyReview.Checked && review == 0) continue;
                bool done = analyzed.Contains(p);
                var item = new ListViewItem(new[] { "p" + p, done ? nb.ToString() : doc == null ? "" : "未解析", done ? byPage[p].Count(x => x.Use).ToString() : "", review > 0 ? review.ToString() : "" }) { Tag = p };
                if (review > 0) item.BackColor = Color.FromArgb(255, 244, 200);
                else if (doc != null && nb == 0) item.ForeColor = Color.Gray;
                if (doc != null && !done) item.ToolTipText = "このページはまだ解析していません（OCR対象ページに含めて「解析」）";
                if (p == currentPage) item.Selected = true;
                pageList.Items.Add(item);
            }
            pageList.EndUpdate();
            filling = false;
        }

        private void FillPoints(DataGridView g, IEnumerable<PointRow> points)
        {
            filling = true;
            g.Rows.Clear();
            var rows = new List<DataGridViewRow>();
            foreach (PointRow p in points)
            {
                var r = new DataGridViewRow { Tag = p };
                r.CreateCells(g, p.Where, p.No, p.NameRaw, p.Name, p.X != "" ? p.X : p.XRaw, p.Y != "" ? p.Y : p.YRaw,
                              Labels.Status(p.XStatus), Labels.Status(p.YStatus), p.Confirmed, p.Excluded, p.Note);
                r.Cells[6].Style.BackColor = r.Cells[4].Style.BackColor = Labels.StatusColor(p.XStatus);
                r.Cells[7].Style.BackColor = r.Cells[5].Style.BackColor = Labels.StatusColor(p.YStatus);
                if (p.BlockExcluded) r.ReadOnly = true;      // 除外したブロックの行は直せない（解除すれば直せる）
                if (p.Closing || p.Excluded) r.DefaultCellStyle.ForeColor = Color.Gray;
                else if (p.HasError) r.Cells[10].Style.BackColor = r.Cells[0].Style.BackColor = Color.FromArgb(250, 205, 205);
                else if (!p.Confirmed && p.Warnings.Count > 0) r.Cells[10].Style.BackColor = r.Cells[0].Style.BackColor = Color.FromArgb(255, 244, 200);
                if (p.Manual) r.Cells[0].Style.Font = new Font(Font, FontStyle.Bold);
                rows.Add(r);
            }
            g.Rows.AddRange(rows.ToArray());
            g.ClearSelection();
            filling = false;
        }

        private void FillDups()
        {
            filling = true;
            gridDup.Rows.Clear();
            if (doc != null)
                foreach (DupItem d in doc.Dups)
                {
                    int i = gridDup.Rows.Add(d.Kind, d.Label, d.Detail, d.Count, string.Join(" ", d.Where));
                    gridDup.Rows[i].Tag = d;
                    if (!d.Kind.StartsWith("完全重複")) gridDup.Rows[i].Cells[0].Style.BackColor = d.Kind.StartsWith("座標") ? Color.FromArgb(255, 244, 200) : Color.FromArgb(250, 205, 205);
                }
            gridDup.ClearSelection();
            filling = false;
        }

        private int dupStep;
        private void JumpDup(bool next)
        {
            if (filling || doc == null || gridDup.CurrentRow == null || !gridDup.Focused) return;
            var d = gridDup.CurrentRow.Tag as DupItem;
            if (d == null || d.Where.Count == 0) return;
            dupStep = next ? (dupStep + 1) % d.Where.Count : 0;
            PointRow p = doc.Find(d.Where[dupStep]);
            if (p != null) SelectPoint(p, null);
        }

        private void FillBlock(BlockInfo b, int row)
        {
            gridBlock.Columns.Clear();
            if (b == null) { lblBlock.Text = "ページ画像の赤枠か、表の行を選ぶと、そのブロックの全列の読みを表示します"; return; }
            string excluded = b.Excluded ? "   【除外中】" : "";
            string formulas = string.Join("   ", b.Formulas.Select(kv => "列" + (int.Parse(kv.Key) + 1) + " = " + kv.Value));
            lblBlock.Text = "p" + b.Page + " ブロック" + b.Index + "   様式: " + (b.Profile == "none" ? "見出しなし（位置から推定）" : b.Profile) + (formulas == "" ? "" : "   検算式: " + formulas) + excluded;
            for (int c = 0; c < b.Headers.Count; c++)
            {
                string role = c < b.Roles.Count ? b.Roles[c] : "IGNORE";
                var col = new DataGridViewTextBoxColumn { HeaderText = (b.Headers[c] == "" ? "—" : b.Headers[c]) + "\n[" + Labels.Role(role) + "]", Width = 120, SortMode = DataGridViewColumnSortMode.NotSortable };
                if (role != "IGNORE") col.DefaultCellStyle.BackColor = Color.FromArgb(232, 240, 252);
                gridBlock.Columns.Add(col);
            }
            foreach (List<string> r in b.Rows) gridBlock.Rows.Add(r.Cast<object>().ToArray());
            gridBlock.ClearSelection();
            if (row >= 1 && row <= gridBlock.Rows.Count)
            {
                gridBlock.Rows[row - 1].Selected = true;
                gridBlock.FirstDisplayedScrollingRowIndex = Math.Max(0, row - 4);
            }
        }

        // ================= ページと行の選択 =================

        private void ShowPage(int page, bool keepView)
        {
            if (pdf == null || page < 1 || page > pdf.PageCount) return;
            bool changed = page != currentPage;
            currentPage = page;
            if (changed || keepView || pageDirty)
            {
                pageDirty = false;
                FillPoints(gridPage, doc == null ? Enumerable.Empty<PointRow>() : doc.Points.Where(p => p.Page == page));
                tabPage.Text = "このページ (p" + page + ")";
                filling = true;
                foreach (ListViewItem it in pageList.Items)
                    if ((int)it.Tag == page) { it.Selected = true; it.EnsureVisible(); }
                filling = false;
            }
            List<BlockInfo> blocks = doc == null ? new List<BlockInfo>() : doc.BlocksOf(page);
            PageImage img = imageCache.FirstOrDefault(i => i.Page == page);
            if (img != null)
            {
                view.SetPage(img, blocks, !changed);      // 同じページなら表示位置と倍率を保つ
                ApplySelection();
                return;
            }
            view.SetBlocks(new List<BlockInfo>());
            loadingPage = page;
            PdfFile file = pdf;
            Task.Run(() =>
            {
                double dpi;
                Bitmap bmp = file.Render(page - 1, out dpi);
                return bmp == null ? null : new PageImage(page, bmp, dpi);
            }).ContinueWith(t => BeginInvoke((Action)(() =>
            {
                PageImage loaded = t.IsFaulted ? null : t.Result;
                if (loaded == null) return;
                if (file != pdf) { loaded.Dispose(); return; }
                imageCache.Add(loaded);
                while (imageCache.Count > 3)
                {
                    PageImage old = imageCache.First(i => i.Page != currentPage && i != loaded);
                    imageCache.Remove(old);
                    if (view.Image != old) old.Dispose();
                }
                if (loadingPage != page || currentPage != page) return;
                view.SetPage(loaded, doc == null ? new List<BlockInfo>() : doc.BlocksOf(page), false);
                ApplySelection();
            })));
        }

        private void SelectPoint(PointRow p, DataGridView source)
        {
            selected = p;
            plot.Selected = p;
            plot.Invalidate();
            ShowPage(p.Page, false);
            filling = true;
            foreach (DataGridView g in new[] { gridPage, gridReview, gridAll })
            {
                if (g == source) continue;
                foreach (DataGridViewRow r in g.Rows)
                    if ((r.Tag as PointRow)?.Key == p.Key)
                    {
                        g.CurrentCell = r.Cells[Math.Max(0, g.CurrentCell?.ColumnIndex ?? 4)];
                        break;
                    }
            }
            filling = false;
        }

        /// <summary>選んでいる行をページ画像の上で強調し、切り抜きと全列の読みを表示する。</summary>
        private void ApplySelection()
        {
            PageImage img = view.Image;
            view.Cells.Clear();
            view.RowBox = Rectangle.Empty;
            view.SelectedBlock = 0;
            if (selected == null || doc == null || img == null || img.Page != selected.Page)
            {
                strip.Set(null, Rectangle.Empty);
                if (selected == null) FillBlock(null, 0);
                view.Invalidate();
                return;
            }
            BlockInfo b = doc.BlockOf(selected);
            if (b == null) return;
            view.SelectedBlock = b.Index;
            view.RowBox = b.RowBox(selected.Row);
            foreach (string role in new[] { "NO", "NAME", "X", "Y" })
            {
                Rectangle? c = b.Cell(selected.Row, role);
                if (c.HasValue) view.Cells.Add(c.Value);
            }
            view.ShowRect(view.RowBox);
            strip.Set(img, view.RowBox);
            FillBlock(b, selected.Row);
        }

        private void OnBlockClicked(BlockInfo b, int row)
        {
            if (doc == null) return;
            PointRow p = doc.Points.FirstOrDefault(x => x.Page == b.Page && x.Block == b.Index && x.Row == Math.Max(1, row));
            if (p != null) SelectPoint(p, null);
            if (tabs.SelectedTab != tabPage && tabs.SelectedTab != tabBlock) tabs.SelectedTab = tabPage;
        }

        // ================= ブロックの除外 =================

        private void ShowBlockMenu(BlockInfo b, Point at)
        {
            var menu = new ContextMenuStrip { Name = "blockMenu" };
            if (b.Excluded) menu.Items.Add("このブロックの除外を解除\tIns", null, (s, e) => SetBlockExcluded(b, false));
            else menu.Items.Add("このブロックを除外\tDel", null, (s, e) => SetBlockExcluded(b, true));
            menu.Closed += (s, e) => BeginInvoke((Action)menu.Dispose);
            menu.Show(view, at);
        }

        /// <summary>ブロックごと出力の対象から外す（または戻す）。誤検出した表や、要らない表に使う。</summary>
        private void SetBlockExcluded(BlockInfo b, bool exclude)
        {
            if (doc == null || b.Excluded == exclude) return;
            string key = b.Page + "-" + b.Index + "-0";
            if (exclude)
                corrections[key] = new Dictionary<string, object> { { "page", b.Page }, { "block", b.Index }, { "row", 0 }, { "exclude_block", true }, { "rows", b.Rows.Count } };
            else
                corrections.Remove(key);
            SaveCorrections();
            lblStatus.Text = "p" + b.Page + " ブロック" + b.Index + (exclude ? " を除外しました（青枠。右クリックか Insert キーで解除）" : " の除外を解除しました");
            Reanalyze();
        }

        // ================= ページ指定・設定の保存 =================

        private void UpdatePagesLabel()
        {
            if (pdf == null) { lblPages.Text = ""; return; }
            List<int> t = PageSpec.Parse(txtPages.Text, pdf.PageCount);
            lblPages.ForeColor = t == null || t.Count == 0 ? Color.FromArgb(190, 30, 30) : SystemColors.GrayText;
            lblPages.Text = t == null ? "書き方を確認（例 1-5,100-）" : t.Count == 0 ? "該当ページなし（全 " + pdf.PageCount + "）"
                          : t.Count == pdf.PageCount ? "全 " + pdf.PageCount + " ページ" : t.Count + " / " + pdf.PageCount + " ページ";
        }

        private static Dictionary<string, object> globalSettings;
        private static string GlobalPath { get { return Path.Combine(Paths.AppData, "settings.json"); } }

        /// <summary>資料をまたぐ設定（最後に使った系・地図の種類など）。</summary>
        private static Dictionary<string, object> GlobalSettings()
        {
            if (globalSettings == null)
                globalSettings = File.Exists(GlobalPath) ? Json.Obj(Json.Load(GlobalPath)) : new Dictionary<string, object>();
            return globalSettings;
        }

        private void LoadState()
        {
            string st = Path.Combine(workDir, "app_state.json");
            Dictionary<string, object> d = File.Exists(st) ? Json.Obj(Json.Load(st)) : new Dictionary<string, object>();
            Dictionary<string, object> g = GlobalSettings();
            Func<string, int> num = k => d.ContainsKey(k) ? Json.I(d, k) : Json.I(g, k);
            loadingState = true;
            pagesSpec = Json.S(d, "pages");
            txtPages.Text = pagesSpec;
            cmbZone.SelectedIndex = Math.Max(0, Math.Min(19, num("zone")));
            int src = Array.FindIndex(Tiles.Sources, s => s.Id == (d.ContainsKey("map_source") ? Json.S(d, "map_source") : Json.S(g, "map_source")));
            cmbSource.SelectedIndex = Math.Max(0, src);
            cmbAlpha.SelectedIndex = Math.Max(0, Math.Min(3, num("map_transparency") / 25));
            chkMap.Checked = Json.B(d, "map") && Json.B(g, "map_notice_ok");
            loadingState = false;
            ApplyMapSettings();
            UpdatePagesLabel();
        }

        private void SaveState()
        {
            if (workDir == null) return;
            var d = new Dictionary<string, object>
            {
                { "pages", pagesSpec }, { "map", chkMap.Checked }, { "zone", cmbZone.SelectedIndex },
                { "map_source", Tiles.Sources[Math.Max(0, cmbSource.SelectedIndex)].Id }, { "map_transparency", cmbAlpha.SelectedIndex * 25 },
            };
            Json.Save(Path.Combine(workDir, "app_state.json"), d);
            Dictionary<string, object> g = GlobalSettings();
            foreach (string k in new[] { "zone", "map_source", "map_transparency" }) g[k] = d[k];
            Json.Save(GlobalPath, g);
        }

        private void ApplyMapSettings()
        {
            plot.MapOn = chkMap.Checked;
            plot.MapSource = Tiles.Sources[Math.Max(0, cmbSource.SelectedIndex)];
            plot.Zone = cmbZone.SelectedIndex;
            plot.Transparency = cmbAlpha.SelectedIndex * 25;
            plot.Invalidate();
        }

        private void MapSettingChanged(bool toggled)
        {
            if (loadingState) return;
            // 地図を出すと通信が起きるので、最初の1回だけ断る
            if (toggled && chkMap.Checked && !Json.B(GlobalSettings(), "map_notice_ok"))
            {
                DialogResult r = MessageBox.Show(this,
                    "背景地図を表示すると、表示している範囲の地図（タイル番号）を、国土地理院または OpenStreetMap のサーバーから取得します。\r\n" +
                    "どのあたりの地図を見ているかは配信元に伝わります。資料の画像・点名・座標値そのものは送りません。\r\n" +
                    "一度取得した地図はこのPCに保存し、次からは通信しません。\r\n\r\n背景地図を表示しますか？",
                    "背景地図", MessageBoxButtons.OKCancel, MessageBoxIcon.Information);
                if (r != DialogResult.OK) { loadingState = true; chkMap.Checked = false; loadingState = false; return; }
                GlobalSettings()["map_notice_ok"] = true;
            }
            ApplyMapSettings();
            SaveState();
        }

        // ================= 人の修正 =================

        private string CorrectionsPath { get { return Path.Combine(workDir, "corrections.json"); } }

        private Dictionary<string, Dictionary<string, object>> LoadCorrections()
        {
            var d = new Dictionary<string, Dictionary<string, object>>();
            if (!File.Exists(CorrectionsPath)) return d;
            foreach (object o in Json.Arr(Json.Load(CorrectionsPath)))
            {
                Dictionary<string, object> c = Json.Obj(o);
                d[Json.I(c, "page") + "-" + Json.I(c, "block") + "-" + Json.I(c, "row")] = c;
            }
            return d;
        }

        private void SaveCorrections() { Json.Save(CorrectionsPath, corrections.Values.ToArray()); }

        private void OnCellEdited(DataGridView g, int rowIndex, string col)
        {
            var p = g.Rows[rowIndex].Tag as PointRow;
            if (p == null || p.BlockExcluded) return;
            object raw = g.Rows[rowIndex].Cells[col].Value;
            string val = (raw as string ?? "").Trim();
            Dictionary<string, object> c;
            if (!corrections.TryGetValue(p.Key, out c))
                c = new Dictionary<string, object> { { "page", p.Page }, { "block", p.Block }, { "row", p.Row }, { "x_raw", p.XRaw }, { "y_raw", p.YRaw } };
            switch (col)
            {
                case "no": if (val == p.No) return; c["no"] = val; break;
                case "name_raw": if (val == p.NameRaw) return; c["name"] = val; break;
                case "x":
                case "y":
                    string cur = col == "x" ? (p.X != "" ? p.X : p.XRaw) : (p.Y != "" ? p.Y : p.YRaw);
                    if (val == cur) return;
                    if (!Regex.IsMatch(val, @"^-?\d+\.\d+$"))
                    {
                        // 入力の途中を止めないよう、ダイアログは出さずに元の値へ戻して知らせる
                        lblStatus.Text = "「" + val + "」は座標として読めないので元に戻しました。-6787.59 のように小数点つきの数で入力してください";
                        System.Media.SystemSounds.Exclamation.Play();
                        filling = true;
                        g.Rows[rowIndex].Cells[col].Value = cur;
                        filling = false;
                        return;
                    }
                    c[col] = val;
                    break;
                case "confirmed": c["confirmed"] = raw is bool b1 && b1; break;
                case "excluded": c["exclude"] = raw is bool b2 && b2; break;
                default: return;
            }
            corrections[p.Key] = c;
            SaveCorrections();
            selected = p;
            Reanalyze();
        }

        // ================= 項目対応 =================

        private List<Dictionary<string, object>> LoadProfiles()
        {
            string path = Paths.Profiles;
            return File.Exists(path) ? Json.Arr(Json.Load(path)).Select(Json.Obj).ToList() : new List<Dictionary<string, object>>();
        }

        private void FillProfiles()
        {
            filling = true;
            gridProf.Rows.Clear();
            if (doc != null)
            {
                List<Dictionary<string, object>> profs = LoadProfiles();
                foreach (var grp in doc.Blocks.Values.SelectMany(b => b).GroupBy(b => b.Profile).OrderByDescending(x => x.Count()))
                {
                    Dictionary<string, object> p = profs.FirstOrDefault(x => Json.S(x, "id") == grp.Key);
                    string map, state;
                    if (p == null) { state = "—"; map = "見出しがない表。X・Yは小数の列の並びから、点番号・点名はその左の列から推定しています"; }
                    else
                    {
                        List<string> sig = Json.SL(Json.Get(p, "header_signature")), roles = Json.SL(Json.Get(p, "roles"));
                        map = string.Join("   ", sig.Select((h, i) => (h == "" ? "（なし）" : h) + "→" + Labels.Role(i < roles.Count ? roles[i] : "IGNORE")).Where((s, i) => i < roles.Count && roles[i] != "IGNORE"));
                        state = Json.B(p, "confirmed") ? "確認済" : grp.All(b => b.Excluded) ? "除外" : "未確認";
                    }
                    int i2 = gridProf.Rows.Add(grp.Key == "none" ? "（見出しなし）" : grp.Key, state, grp.Count(), map);
                    gridProf.Rows[i2].Tag = grp.Key;
                    if (state == "未確認") gridProf.Rows[i2].DefaultCellStyle.BackColor = Color.FromArgb(255, 244, 200);
                }
                int n = gridProf.Rows.Cast<DataGridViewRow>().Count(r => (string)r.Cells["state"].Value == "未確認");
                tabProf.Text = n > 0 ? "項目対応 (未確認 " + n + ")" : "項目対応";
            }
            gridProf.ClearSelection();
            filling = false;
        }

        private void EditSelectedProfile()
        {
            string id = gridProf.CurrentRow?.Tag as string;
            if (id == null || id == "none") return;
            if (EditProfiles(new[] { id })) Reanalyze();
        }

        /// <summary>解析のあと、初めて見る見出しがあれば対応を確認してもらう。</summary>
        private void AskNewProfiles()
        {
            if (doc == null) return;
            List<Dictionary<string, object>> profs = LoadProfiles();
            // 除外したブロックだけの見出しは、もう聞かない
            List<string> ids = doc.Blocks.Values.SelectMany(b => b).Where(b => !b.Excluded).Select(b => b.Profile).Distinct()
                .Where(id => profs.Any(p => Json.S(p, "id") == id && !Json.B(p, "confirmed"))).ToList();
            if (ids.Count == 0) return;
            if (MessageBox.Show(this, "初めて見る項目名の表が " + ids.Count + " 種類あります。\r\nどの項目が点番号・点名・X・Yにあたるかを確認しますか？\r\n（あとで「項目対応」タブからも確認できます）",
                                Text, MessageBoxButtons.YesNo, MessageBoxIcon.Question) != DialogResult.Yes) return;
            if (EditProfiles(ids)) Reanalyze();
        }

        private bool EditProfiles(IEnumerable<string> ids)
        {
            List<Dictionary<string, object>> profs = LoadProfiles();
            bool changed = false, excluded = false;
            foreach (string id in ids)
            {
                Dictionary<string, object> p = profs.FirstOrDefault(x => Json.S(x, "id") == id);
                if (p == null) continue;
                int ncol = Json.SL(Json.Get(p, "header_signature")).Count;
                List<BlockInfo> uses = doc.Blocks.Values.SelectMany(b => b).Where(b => b.Profile == id).ToList();
                List<BlockInfo> live = uses.Where(b => !b.Excluded).ToList();
                Func<BlockInfo, string> key = b => b.Page + "-" + b.Index + "-0";
                Func<BlockInfo, Dictionary<string, object>> excl = b => new Dictionary<string, object> { { "page", b.Page }, { "block", b.Index }, { "row", 0 }, { "exclude_block", true }, { "rows", b.Rows.Count } };
              again:
                // 例に出すのは、まだ除外していない表（1つずつ除外しながら、残りを目で確かめられるように）
                BlockInfo sample = live.FirstOrDefault(b => b.Headers.Count == ncol) ?? live.FirstOrDefault() ?? uses.FirstOrDefault(b => b.Headers.Count == ncol) ?? uses.FirstOrDefault();
                string where = sample == null ? "" : "p" + sample.Page + " ブロック" + sample.Index + (live.Count > 1 ? " ほか " + (live.Count - 1) + " 件" : "");
                using (Bitmap crop = sample == null ? null : CropBlock(sample))
                using (var dlg = new ProfileDialog(p, sample, crop, live.Count, where))
                {
                    DialogResult r = dlg.ShowDialog(this);
                    if (r == DialogResult.OK) changed = true;
                    else if (r == DialogResult.Retry && sample != null)
                    {
                        // 表示した表だけを除外し、同じ見出しの次の表で続ける
                        corrections[key(sample)] = excl(sample);
                        excluded = true;
                        live.Remove(sample);
                        if (live.Count > 0) goto again;
                    }
                    else if (r == DialogResult.Abort)
                    {
                        // この見出しの表を出力の対象から外す（項目名の対応は記憶しない。除外を解除すればまた聞く）
                        foreach (BlockInfo b in live) corrections[key(b)] = excl(b);
                        excluded = true;
                    }
                    else if (r == DialogResult.Cancel && ids.Count() > 1 &&
                             MessageBox.Show(this, "残りの様式の確認を続けますか？", Text, MessageBoxButtons.YesNo) != DialogResult.Yes) break;
                }
            }
            if (changed) Json.Save(Paths.Profiles, profs.ToArray());
            if (excluded) SaveCorrections();
            return changed || excluded;
        }

        /// <summary>表の見出しと先頭の数行の画像。</summary>
        private Bitmap CropBlock(BlockInfo b)
        {
            Cursor = Cursors.WaitCursor;
            try
            {
                PageImage img = imageCache.FirstOrDefault(i => i.Page == b.Page);
                bool temp = img == null;
                if (temp)
                {
                    double dpi;
                    Bitmap bmp = pdf.Render(b.Page - 1, out dpi);
                    if (bmp == null) return null;
                    img = new PageImage(b.Page, bmp, dpi);
                }
                int head = (int)(img.Dpi * 0.55);
                Rectangle last = b.RowBox(Math.Min(6, b.CellBoxes.Count));
                Rectangle src = Rectangle.FromLTRB(b.Box.Left - 20, b.Box.Top - head, b.Box.Right + 20, (last.IsEmpty ? b.Box.Bottom : last.Bottom) + 10);
                src.Intersect(new Rectangle(0, 0, img.Width, img.Height));
                double k = Math.Min(1.0, 1700.0 / src.Width);
                var crop = new Bitmap(Math.Max(1, (int)(src.Width * k)), Math.Max(1, (int)(src.Height * k)));
                using (Graphics g = Graphics.FromImage(crop))
                {
                    g.Clear(Color.White);
                    img.Draw(g, new RectangleF(0, 0, crop.Width, crop.Height), src, k);
                }
                if (temp) img.Dispose();
                return crop;
            }
            finally
            {
                Cursor = Cursors.Default;
            }
        }

        // ================= CSV =================

        private void ExportCsv()
        {
            if (doc == null) return;
            int errors = doc.Points.Count(p => p.HasError && !p.Excluded && !p.Closing);
            int review = doc.Points.Count(p => p.NeedsReview && !p.HasError);
            int conflicts = doc.Dups.Count(d => d.Kind.StartsWith("点名の重複") || d.Kind.StartsWith("点番号の重複"));
            int exact = doc.Dups.Count(d => d.Kind.StartsWith("完全重複"));
            var notes = new List<string>();
            if (errors > 0) notes.Add("・読めなかった行が " + errors + " 行あります（CSVには出ません）");
            if (review > 0) notes.Add("・確認していない警告が " + review + " 行あります（CSVには出ます）");
            if (conflicts > 0) notes.Add("・点名・点番号の重複（内容が食い違うもの）が " + conflicts + " 件あります");
            if (exact > 0) notes.Add("・完全重複が " + exact + " 点あります（同じ点が複数行そのまま出ます）");
            // 出力の形（点番の列、並び順）を選んでもらう。選んだ内容は次回の初期値にする
            Dictionary<string, object> g = GlobalSettings();
            bool number, sort;
            long start;
            int warnH = notes.Count == 0 ? 0 : 20 * notes.Count + 14;
            using (var opt = new Form { Text = "CSV出力", Name = "dlgCsv", FormBorderStyle = FormBorderStyle.FixedDialog, StartPosition = FormStartPosition.CenterParent,
                                        ClientSize = new Size(500, 236 + warnH), MinimizeBox = false, MaximizeBox = false, ShowInTaskbar = false, Font = Font })
            {
                var warn = new Label { Name = "lblCsvWarn", Text = string.Join("\r\n", notes), Location = new Point(16, 12), Size = new Size(470, warnH), ForeColor = Color.FromArgb(160, 80, 0), Visible = notes.Count > 0 };
                int y = 14 + warnH;
                var chkNo = new CheckBox { Name = "chkCsvNumber", Text = "先頭に点番の列を付ける（連番）", Location = new Point(18, y), Size = new Size(260, 24), Checked = Json.B(g, "csv_number") };
                var lblStart = new Label { Text = "開始番号:", Location = new Point(290, y + 3), AutoSize = true };
                var numStart = new NumericUpDown { Name = "numCsvStart", Location = new Point(356, y), Width = 110, Minimum = 0, Maximum = 999999999, TextAlign = HorizontalAlignment.Right,
                                                   Value = g.ContainsKey("csv_start") ? Math.Max(0, Json.I(g, "csv_start")) : 1 };
                var grp = new GroupBox { Text = "並び順", Location = new Point(16, y + 36), Size = new Size(468, 80) };
                var rbPlain = new RadioButton { Name = "rbCsvPlain", Text = "並べ替えない（資料に出てくる順）", Location = new Point(14, 22), Size = new Size(430, 22), Checked = !Json.B(g, "csv_sort") };
                var rbSort = new RadioButton { Name = "rbCsvSort", Text = "点名で並べ替える（数字は数の大きさの順。例 9 → 10 → K2 → K10）", Location = new Point(14, 48), Size = new Size(440, 22), Checked = Json.B(g, "csv_sort") };
                grp.Controls.AddRange(new Control[] { rbPlain, rbSort });
                var lblCols = new Label { Name = "lblCsvCols", Location = new Point(18, y + 126), Size = new Size(460, 20), ForeColor = SystemColors.GrayText };
                Action upd = () =>
                {
                    lblStart.Enabled = numStart.Enabled = chkNo.Checked;
                    lblCols.Text = "出力する列:  " + (chkNo.Checked ? "点番, 点名, X, Y" : "点名, X, Y") + (chkNo.Checked && rbSort.Checked ? "    （点番は並べ替えた後の順に付けます）" : "");
                };
                chkNo.CheckedChanged += (s, e) => upd();
                rbSort.CheckedChanged += (s, e) => upd();
                upd();
                var ok = new Button { Name = "btnCsvOk", Text = "保存先を選ぶ…", DialogResult = DialogResult.OK, Location = new Point(262, y + 178), Size = new Size(120, 30) };
                var ng = new Button { Name = "btnCsvCancel", Text = "キャンセル", DialogResult = DialogResult.Cancel, Location = new Point(392, y + 178), Size = new Size(92, 30) };
                opt.Controls.AddRange(new Control[] { warn, chkNo, lblStart, numStart, grp, lblCols, ok, ng });
                opt.AcceptButton = ok; opt.CancelButton = ng;
                if (opt.ShowDialog(this) != DialogResult.OK) return;
                number = chkNo.Checked; sort = rbSort.Checked; start = (long)numStart.Value;
            }
            g["csv_number"] = number; g["csv_start"] = (int)start; g["csv_sort"] = sort;
            Json.Save(GlobalPath, g);

            using (var dlg = new SaveFileDialog { Filter = "CSV (*.csv)|*.csv", FileName = Path.GetFileNameWithoutExtension(pdfPath) + ".csv", Title = "CSVの保存先（" + (number ? "点番,点名,X,Y" : "点名,X,Y") + "）" })
            {
                if (dlg.ShowDialog(this) != DialogResult.OK) return;
                try
                {
                    int n = WriteCsv(Path.Combine(workDir, "points.csv"), dlg.FileName, number, start, sort);
                    lblStatus.Text = "CSVを出力しました: " + dlg.FileName + "（" + n + " 点" + (sort ? "、点名順" : "") + (number ? "、点番 " + start + "〜" + (start + n - 1) : "") + "）";
                }
                catch (Exception ex)
                {
                    MessageBox.Show(this, "CSVを保存できませんでした。\r\n" + ex.Message, "CSV出力", MessageBoxButtons.OK, MessageBoxIcon.Error);
                }
            }
        }

        /// <summary>コアが書いた points.csv（点名,X,Y）を、並べ替え・点番つきで保存先に書く。行の中身（X・Yの文字列）は変えない。</summary>
        private static int WriteCsv(string src, string dst, bool number, long start, bool sort)
        {
            byte[] raw = File.ReadAllBytes(src);
            bool bom = raw.Length >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF;
            List<string> lines = new UTF8Encoding(false).GetString(raw, bom ? 3 : 0, raw.Length - (bom ? 3 : 0))
                .Split(new[] { "\r\n", "\n" }, StringSplitOptions.None).Where(l => l != "").ToList();
            if (sort) lines = lines.OrderBy(CsvFirstField, Comparer<string>.Create(NaturalCompare)).ToList();   // OrderBy は同じ点名の元の順を保つ
            var sb = new StringBuilder();
            for (int i = 0; i < lines.Count; i++)
                sb.Append(number ? (start + i) + "," : "").Append(lines[i]).Append("\r\n");
            File.WriteAllText(dst, sb.ToString(), new UTF8Encoding(bom));
            return lines.Count;
        }

        /// <summary>CSVの1行の先頭の項目（点名）。引用符つきにも対応。</summary>
        private static string CsvFirstField(string line)
        {
            if (!line.StartsWith("\""))
            {
                int c = line.IndexOf(',');
                return c < 0 ? line : line.Substring(0, c);
            }
            var sb = new StringBuilder();
            for (int i = 1; i < line.Length; i++)
            {
                if (line[i] != '"') { sb.Append(line[i]); continue; }
                if (i + 1 < line.Length && line[i + 1] == '"') { sb.Append('"'); i++; continue; }
                break;
            }
            return sb.ToString();
        }

        /// <summary>数字の並びを数として比べる順序（9 < 10、K2 < K10）。それ以外は文字コード順。</summary>
        internal static int NaturalCompare(string a, string b)
        {
            int i = 0, j = 0;
            while (i < a.Length && j < b.Length)
            {
                if (char.IsDigit(a[i]) && char.IsDigit(b[j]))
                {
                    int i0 = i, j0 = j;
                    while (i < a.Length && char.IsDigit(a[i])) i++;
                    while (j < b.Length && char.IsDigit(b[j])) j++;
                    string x = a.Substring(i0, i - i0).TrimStart('0'), y = b.Substring(j0, j - j0).TrimStart('0');
                    int c = x.Length != y.Length ? x.Length.CompareTo(y.Length) : string.CompareOrdinal(x, y);
                    if (c != 0) return c;
                }
                else
                {
                    if (a[i] != b[j]) return a[i].CompareTo(b[j]);
                    i++; j++;
                }
            }
            int rest = (a.Length - i).CompareTo(b.Length - j);
            return rest != 0 ? rest : string.CompareOrdinal(a, b);
        }
    }
}
