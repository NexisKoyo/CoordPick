// コアが書き出した結果（JSON）を読み込んで、画面用のデータにする。
using System;
using System.Collections;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Web.Script.Serialization;

namespace CoordPick
{
    internal static class Json
    {
        private static JavaScriptSerializer Ser()
        {
            return new JavaScriptSerializer { MaxJsonLength = int.MaxValue, RecursionLimit = 200 };
        }

        public static object Parse(string text) { return Ser().DeserializeObject(text); }
        public static object Load(string path) { return Parse(File.ReadAllText(path, Encoding.UTF8)); }
        public static string Write(object o) { return Ser().Serialize(o); }
        public static void Save(string path, object o) { File.WriteAllText(path, Write(o), new UTF8Encoding(false)); }

        public static Dictionary<string, object> Obj(object o) { return o as Dictionary<string, object> ?? new Dictionary<string, object>(); }

        public static List<object> Arr(object o)
        {
            if (o is object[] a) return a.ToList();
            if (o is IEnumerable e && !(o is string) && !(o is IDictionary)) return e.Cast<object>().ToList();
            return new List<object>();
        }

        public static object Get(Dictionary<string, object> d, string k) { return d != null && d.TryGetValue(k, out object v) ? v : null; }
        public static string S(Dictionary<string, object> d, string k) { return Get(d, k) as string ?? (Get(d, k)?.ToString() ?? ""); }
        public static int I(Dictionary<string, object> d, string k) { object v = Get(d, k); return v == null ? 0 : Convert.ToInt32(v); }
        public static bool B(Dictionary<string, object> d, string k) { return Get(d, k) is bool b && b; }
        public static List<string> SL(object o) { return Arr(o).Select(x => x as string ?? "").ToList(); }
    }

    internal static class Paths
    {
        /// <summary>実行ファイルの場所から上へたどって、相対パス rel のフォルダまたはファイルを探す。</summary>
        public static string FindUp(string rel)
        {
            var dir = new DirectoryInfo(AppDomain.CurrentDomain.BaseDirectory);
            for (int i = 0; i < 7 && dir != null; i++, dir = dir.Parent)
            {
                string p = Path.Combine(dir.FullName, rel);
                if (Directory.Exists(p) || File.Exists(p)) return p;
            }
            return null;
        }

        public static string AppData
        {
            get
            {
                // 環境変数 SOKURYO_DATA があればそこを使う（動作確認で利用者のデータを汚さないため）
                string p = Environment.GetEnvironmentVariable("SOKURYO_DATA");
                if (p == null)
                {
                    string root = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
                    p = Path.Combine(root, "CoordPick");
                    // 名前を変える前（SokuryozuToCSV）のデータがあれば、そのまま引き継ぐ
                    string old = Path.Combine(root, "SokuryozuToCSV");
                    if (!Directory.Exists(p) && Directory.Exists(old))
                    {
                        try { Directory.Move(old, p); } catch { p = old; }
                    }
                }
                Directory.CreateDirectory(p);
                return p;
            }
        }

        public static string Models { get { return FindUp("models") ?? Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "models"); } }

        /// <summary>項目名の対応（プロファイル）の保存先。資料をまたいで覚える。初回は同梱の初期値を写す。</summary>
        public static string Profiles
        {
            get
            {
                string p = Path.Combine(AppData, "profiles.json");
                if (!File.Exists(p))
                {
                    string seed = FindUp(@"data\profiles.json") ?? FindUp("profiles_default.json");
                    if (seed != null) File.Copy(seed, p);
                }
                return p;
            }
        }

        /// <summary>資料ごとの作業フォルダ（OCR結果、解析結果、人の修正）。</summary>
        public static string WorkDir(string pdf)
        {
            var fi = new FileInfo(pdf);
            string key = fi.FullName.ToLowerInvariant() + "|" + fi.Length + "|" + fi.LastWriteTimeUtc.Ticks;
            string hash;
            using (var sha = SHA1.Create())
                hash = BitConverter.ToString(sha.ComputeHash(Encoding.UTF8.GetBytes(key))).Replace("-", "").Substring(0, 8);
            string p = Path.Combine(AppData, "work", Path.GetFileNameWithoutExtension(pdf) + "_" + hash);
            Directory.CreateDirectory(p);
            return p;
        }
    }

    /// <summary>ページ指定。プリンターの書き方と同じで、"1-5,100-" は「1〜5ページと100ページ以降」。空欄は全ページ。</summary>
    internal static class PageSpec
    {
        /// <summary>全角の数字や記号、かっこ、空白を、コアが読める形にそろえる。</summary>
        public static string Normalize(string s)
        {
            s = (s ?? "").Normalize(NormalizationForm.FormKC);
            foreach (char c in "〜～ー―‐−") s = s.Replace(c, '-');
            s = s.Replace('、', ',').Replace("(", "").Replace(")", "");
            return new string(s.Where(c => !char.IsWhiteSpace(c)).ToArray()).Trim(',');
        }

        /// <summary>対象のページ（1始まり、ページ順）。書き方が誤っていれば null。</summary>
        public static List<int> Parse(string spec, int count)
        {
            spec = Normalize(spec);
            if (spec == "") return Enumerable.Range(1, count).ToList();
            var on = new SortedSet<int>();
            foreach (string part in spec.Split(','))
            {
                System.Text.RegularExpressions.Match m = System.Text.RegularExpressions.Regex.Match(part, @"^(\d{1,7})?(-)?(\d{1,7})?$");
                if (!m.Success || part == "" || part == "-") return null;
                int a = m.Groups[1].Success ? int.Parse(m.Groups[1].Value) : 1;
                int b = m.Groups[3].Success ? int.Parse(m.Groups[3].Value) : m.Groups[2].Success ? count : a;
                for (int p = Math.Max(1, a); p <= Math.Min(count, b); p++) on.Add(p);
            }
            return on.ToList();
        }
    }

    internal sealed class PointRow
    {
        public int Page, Block, Row;
        public string No, NameRaw, Name, X, Y, XRaw, YRaw, XStatus, YStatus, XOcr, YOcr;
        public bool Closing, Excluded, Confirmed, Manual;
        public bool BlockExcluded;      // ブロックごと除外されている（行は編集できない）
        public List<string> Errors, Warnings;

        public string Key { get { return Page + "-" + Block + "-" + Row; } }
        public string Where { get { return "p" + Page + "-b" + Block + "-r" + Row; } }
        public bool HasError { get { return Errors.Count > 0; } }
        /// <summary>CSVに出る行か。</summary>
        public bool Use { get { return !HasError && !Closing && !Excluded; } }
        public bool Conflict { get { return XStatus == "conflict" || YStatus == "conflict"; } }
        /// <summary>人が見るべき行か。</summary>
        public bool NeedsReview { get { return !Closing && !Excluded && !Confirmed && (HasError || Warnings.Count > 0 || Conflict); } }
        /// <summary>確認の優先順位。小さいほど先。</summary>
        public int Priority { get { return HasError ? 0 : Conflict ? 1 : 2; } }

        public string Note
        {
            get
            {
                var parts = new List<string>();
                if (Closing) parts.Add("閉合行（始点の繰り返し。CSVには出さない）");
                if (BlockExcluded) parts.Add("ブロックごと除外（ページ画像の青枠を右クリックするか、選んで Insert キーで解除）");
                else if (Excluded) parts.Add("除外");
                parts.AddRange(Errors.Select(e => "エラー: " + e));
                parts.AddRange(Warnings);
                if (XOcr != "") parts.Add("Xを検算で訂正（読みは " + XOcr + "）");
                if (YOcr != "") parts.Add("Yを検算で訂正（読みは " + YOcr + "）");
                return string.Join(" / ", parts);
            }
        }

        public static PointRow From(Dictionary<string, object> d)
        {
            return new PointRow
            {
                Page = Json.I(d, "page"), Block = Json.I(d, "block"), Row = Json.I(d, "row"),
                No = Json.S(d, "no"), NameRaw = Json.S(d, "name_raw"), Name = Json.S(d, "name"),
                X = Json.S(d, "x"), Y = Json.S(d, "y"), XRaw = Json.S(d, "x_raw"), YRaw = Json.S(d, "y_raw"),
                XStatus = Json.S(d, "x_status"), YStatus = Json.S(d, "y_status"), XOcr = Json.S(d, "x_ocr"), YOcr = Json.S(d, "y_ocr"),
                Closing = Json.B(d, "closing"), Excluded = Json.B(d, "excluded"), Confirmed = Json.B(d, "confirmed"), Manual = Json.B(d, "manual"),
                Errors = Json.SL(Json.Get(d, "errors")), Warnings = Json.SL(Json.Get(d, "warnings")),
            };
        }
    }

    internal sealed class BlockInfo
    {
        public int Page, Index;
        public Rectangle Box;
        public string Profile;
        public bool Excluded;           // 人がブロックごと除外した
        public List<string> Headers, Roles, Kinds;
        public List<List<string>> Rows;
        public List<List<Rectangle?>> CellBoxes;
        public Dictionary<string, object> Formulas;

        public int Col(string role) { return Roles.IndexOf(role); }

        /// <summary>行全体の範囲（1始まりの行番号）。</summary>
        public Rectangle RowBox(int row)
        {
            if (row < 1 || row > CellBoxes.Count) return Rectangle.Empty;
            Rectangle r = Rectangle.Empty;
            foreach (Rectangle? c in CellBoxes[row - 1])
                if (c.HasValue) r = r.IsEmpty ? c.Value : Rectangle.Union(r, c.Value);
            if (r.IsEmpty) return r;
            return Rectangle.FromLTRB(Box.Left, r.Top, Box.Right, r.Bottom);
        }

        public Rectangle? Cell(int row, string role)
        {
            int c = Col(role);
            if (c < 0 || row < 1 || row > CellBoxes.Count) return null;
            return CellBoxes[row - 1][c];
        }

        private static Rectangle Rect(object o)
        {
            List<object> a = Json.Arr(o);
            if (a.Count < 4) return Rectangle.Empty;
            return Rectangle.FromLTRB(Convert.ToInt32(a[0]), Convert.ToInt32(a[1]), Convert.ToInt32(a[2]), Convert.ToInt32(a[3]));
        }

        public static BlockInfo From(int page, int index, Dictionary<string, object> d)
        {
            var b = new BlockInfo { Page = page, Index = index, Box = Rect(d["box"]), Profile = Json.S(d, "profile"), Excluded = Json.B(d, "excluded") };
            List<Dictionary<string, object>> cols = Json.Arr(d["columns"]).Select(Json.Obj).ToList();
            b.Headers = cols.Select(c => Json.S(c, "header")).ToList();
            b.Kinds = cols.Select(c => Json.S(c, "kind")).ToList();
            b.Roles = Json.SL(Json.Get(d, "roles"));
            b.Rows = Json.Arr(d["rows"]).Select(Json.SL).ToList();
            b.CellBoxes = Json.Arr(d["cell_boxes"]).Select(r => Json.Arr(r).Select(c => c == null ? (Rectangle?)null : Rect(c)).ToList()).ToList();
            b.Formulas = Json.Obj(Json.Get(d, "formulas"));
            return b;
        }
    }

    internal sealed class DupItem
    {
        public string Kind, Label, Detail;
        public int Count;
        public List<string> Where;
    }

    /// <summary>1つの資料の解析結果。</summary>
    internal sealed class DocResult
    {
        public List<PointRow> Points = new List<PointRow>();
        public Dictionary<int, List<BlockInfo>> Blocks = new Dictionary<int, List<BlockInfo>>();
        public List<int> Pages = new List<int>();          // 解析したページ（1始まり）
        public List<DupItem> Dups = new List<DupItem>();

        public static bool Exists(string dir) { return File.Exists(Path.Combine(dir, "points_all.json")); }

        public List<BlockInfo> BlocksOf(int page) { return Blocks.TryGetValue(page, out List<BlockInfo> b) ? b : new List<BlockInfo>(); }

        public BlockInfo BlockOf(PointRow p) { return BlocksOf(p.Page).FirstOrDefault(b => b.Index == p.Block); }

        public static DocResult Load(string dir)
        {
            var r = new DocResult();
            r.Points = Json.Arr(Json.Load(Path.Combine(dir, "points_all.json"))).Select(o => PointRow.From(Json.Obj(o))).ToList();
            foreach (string f in Directory.GetFiles(Path.Combine(dir, "blocks"), "p*.json").OrderBy(x => x))
            {
                Dictionary<string, object> d = Json.Obj(Json.Load(f));
                int page = Json.I(d, "page");
                r.Pages.Add(page);
                List<object> bs = Json.Arr(d["blocks"]);
                r.Blocks[page] = bs.Select((o, i) => BlockInfo.From(page, i + 1, Json.Obj(o))).ToList();
            }
            foreach (PointRow p in r.Points) p.BlockExcluded = r.BlockOf(p)?.Excluded ?? false;
            string dp = Path.Combine(dir, "duplicates.json");
            if (File.Exists(dp)) r.LoadDups(Json.Obj(Json.Load(dp)));
            return r;
        }

        private void LoadDups(Dictionary<string, object> d)
        {
            foreach (object o in Json.Arr(Json.Get(d, "name_conflict")))
            {
                Dictionary<string, object> e = Json.Obj(o);
                List<Dictionary<string, object>> vs = Json.Arr(e["variants"]).Select(Json.Obj).ToList();
                Dups.Add(new DupItem
                {
                    Kind = "点名の重複（座標が違う）", Label = Json.S(e, "name"),
                    Detail = string.Join("  ／  ", vs.Select(v => "X=" + Json.S(v, "x") + " Y=" + Json.S(v, "y") + "（" + Json.I(v, "count") + "か所）")),
                    Count = vs.Sum(v => Json.I(v, "count")), Where = vs.SelectMany(v => Json.SL(v["where"])).ToList(),
                });
            }
            foreach (object o in Json.Arr(Json.Get(d, "no_conflict")))
            {
                Dictionary<string, object> e = Json.Obj(o);
                List<Dictionary<string, object>> vs = Json.Arr(e["variants"]).Select(Json.Obj).ToList();
                Dups.Add(new DupItem
                {
                    Kind = "点番号の重複（点名か座標が違う）", Label = Json.S(e, "no"),
                    Detail = string.Join("  ／  ", vs.Select(v => "点名=" + Json.S(v, "name") + " X=" + Json.S(v, "x") + " Y=" + Json.S(v, "y") + "（" + Json.I(v, "count") + "か所）")),
                    Count = vs.Sum(v => Json.I(v, "count")), Where = vs.SelectMany(v => Json.SL(v["where"])).ToList(),
                });
            }
            foreach (object o in Json.Arr(Json.Get(d, "xy_duplicate")))
            {
                Dictionary<string, object> e = Json.Obj(o);
                List<string> where = Json.SL(e["where"]);
                Dups.Add(new DupItem
                {
                    Kind = "座標の重複（点名が違う）", Label = string.Join(", ", Json.SL(e["names"])),
                    Detail = "X=" + Json.S(e, "x") + " Y=" + Json.S(e, "y"), Count = where.Count, Where = where,
                });
            }
            foreach (object o in Json.Arr(Json.Get(d, "exact")))
            {
                Dictionary<string, object> e = Json.Obj(o);
                Dups.Add(new DupItem
                {
                    Kind = "完全重複（点名も座標も同じ）", Label = Json.S(e, "name"),
                    Detail = "X=" + Json.S(e, "x") + " Y=" + Json.S(e, "y"), Count = Json.I(e, "count"), Where = Json.SL(e["where"]),
                });
            }
        }

        /// <summary>'p51-b1-r3' の形から行を探す。</summary>
        public PointRow Find(string where)
        {
            string[] t = where.Split('-');
            if (t.Length != 3) return null;
            int p = int.Parse(t[0].Substring(1)), b = int.Parse(t[1].Substring(1)), r = int.Parse(t[2].Substring(1));
            return Points.FirstOrDefault(x => x.Page == p && x.Block == b && x.Row == r);
        }
    }

    internal static class Labels
    {
        public static readonly string[] Roles = { "NO", "NAME", "X", "Y", "IGNORE" };
        public static readonly string[] RoleNames = { "点番号", "点名", "X", "Y", "（使わない）" };

        public static string Role(string r)
        {
            int i = Array.IndexOf(Roles, r);
            return i < 0 ? r : RoleNames[i];
        }

        public static string Status(string s)
        {
            switch (s)
            {
                case "verified": return "検算済";
                case "corrected": return "検算で訂正";
                case "consistent": return "辺長と整合";
                case "conflict": return "検算不一致";
                case "matched": return "他の表と一致";
                case "manual": return "人が修正";
                default: return "検算なし";
            }
        }

        public static Color StatusColor(string s)
        {
            switch (s)
            {
                case "verified": return Color.FromArgb(214, 240, 214);
                case "corrected": return Color.FromArgb(205, 225, 250);
                case "consistent": return Color.FromArgb(236, 244, 208);
                case "conflict": return Color.FromArgb(250, 205, 205);
                case "matched": return Color.FromArgb(208, 240, 236);
                case "manual": return Color.FromArgb(230, 215, 245);
                default: return Color.White;
            }
        }
    }
}
