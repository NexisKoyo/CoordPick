// 自前描画のコントロール: ページ表示（赤枠つき）、行の切り抜き表示、プロット。
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Globalization;
using System.Linq;
using System.Windows.Forms;

namespace CoordPick
{
    /// <summary>ページ画像。縮小表示を速くするため、1/2・1/4の画像も持つ。</summary>
    internal sealed class PageImage : IDisposable
    {
        public int Page;
        public double Dpi;
        public Bitmap Full;
        private readonly List<Bitmap> levels = new List<Bitmap>();     // levels[i] は 1/2^i

        public PageImage(int page, Bitmap full, double dpi)
        {
            Page = page; Full = full; Dpi = dpi;
            levels.Add(full);
            Bitmap cur = full;
            for (int i = 0; i < 2; i++)
            {
                var half = new Bitmap(Math.Max(1, cur.Width / 2), Math.Max(1, cur.Height / 2), PixelFormat.Format24bppRgb);
                using (Graphics g = Graphics.FromImage(half))
                {
                    g.InterpolationMode = InterpolationMode.HighQualityBilinear;
                    g.PixelOffsetMode = PixelOffsetMode.Half;
                    g.DrawImage(cur, new Rectangle(0, 0, half.Width, half.Height), 0, 0, cur.Width, cur.Height, GraphicsUnit.Pixel);
                }
                levels.Add(half);
                cur = half;
            }
        }

        public int Width { get { return Full.Width; } }
        public int Height { get { return Full.Height; } }

        /// <summary>画像上の範囲 src を dst に描く。</summary>
        public void Draw(Graphics g, RectangleF dst, RectangleF src, double zoom)
        {
            int lv = zoom <= 0.25 ? 2 : zoom <= 0.5 ? 1 : 0;
            float k = 1f / (1 << lv);
            g.InterpolationMode = zoom >= 1 ? InterpolationMode.NearestNeighbor : InterpolationMode.Bilinear;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            g.DrawImage(levels[lv], dst, new RectangleF(src.X * k, src.Y * k, src.Width * k, src.Height * k), GraphicsUnit.Pixel);
        }

        public void Dispose()
        {
            foreach (Bitmap b in levels) b.Dispose();
            levels.Clear();
        }
    }

    /// <summary>ページ表示。検出した座標ブロックを赤枠で重ねる。ホイールで拡大縮小、ドラッグで移動。</summary>
    internal sealed class PageView : Control
    {
        private PageImage image;
        private List<BlockInfo> blocks = new List<BlockInfo>();
        private double zoom = 0.2;
        private PointF origin;               // 左上に来る画像上の座標
        private Point dragFrom;
        private PointF dragOrigin;
        private bool dragging, moved;

        public int SelectedBlock;            // 1始まり。0は選択なし
        public Rectangle RowBox;             // 強調する行
        public List<Rectangle> Cells = new List<Rectangle>();
        public string Message = "PDFを開いて「解析」を押してください";

        /// <summary>ブロック（と行）がクリックされた。行は1始まり、行の外なら0。</summary>
        public event Action<BlockInfo, int> BlockClicked;
        /// <summary>ブロックの上で右クリックされた（またはメニューキー）。位置はこのコントロール上の座標。</summary>
        public event Action<BlockInfo, Point> BlockMenu;
        /// <summary>選んでいるブロックの上で Delete（除外）か Insert（除外の解除）が押された。true が除外。</summary>
        public event Action<BlockInfo, bool> BlockExcludeKey;
        public static readonly Color ExcludedColor = Color.FromArgb(0, 90, 230);

        public PageView()
        {
            DoubleBuffered = true;
            BackColor = Color.FromArgb(96, 96, 96);
            SetStyle(ControlStyles.ResizeRedraw | ControlStyles.Selectable, true);
        }

        public PageImage Image { get { return image; } }

        public void SetPage(PageImage img, List<BlockInfo> bs, bool keepView)
        {
            bool same = keepView && image != null && img != null && image.Width == img.Width && image.Height == img.Height;
            image = img;
            blocks = bs ?? new List<BlockInfo>();
            if (!same) Fit();
            Invalidate();
        }

        public void SetBlocks(List<BlockInfo> bs) { blocks = bs ?? new List<BlockInfo>(); Invalidate(); }

        public void Fit()
        {
            if (image == null || Width < 10 || Height < 10) return;
            zoom = Math.Min((double)Width / image.Width, (double)Height / image.Height);
            origin = new PointF((float)(-(Width / zoom - image.Width) / 2), (float)(-(Height / zoom - image.Height) / 2));
            Invalidate();
        }

        /// <summary>範囲 r が見えるようにする。小さすぎて読めない倍率なら拡大する。</summary>
        public void ShowRect(Rectangle r)
        {
            if (image == null || r.IsEmpty) return;
            double want = Math.Min(1.0, Math.Min(Width * 0.9 / Math.Max(1, r.Width), Height * 0.5 / Math.Max(1, r.Height)));
            var view = new RectangleF(origin.X, origin.Y, (float)(Width / zoom), (float)(Height / zoom));
            bool visible = view.Contains(r) && zoom >= want * 0.6;
            if (visible) { Invalidate(); return; }
            if (zoom < want * 0.6 || zoom > want * 2.5) zoom = want;
            origin = new PointF((float)(r.X + r.Width / 2.0 - Width / zoom / 2), (float)(r.Y + r.Height / 2.0 - Height / zoom / 2));
            Invalidate();
        }

        private PointF ToImage(Point p) { return new PointF((float)(origin.X + p.X / zoom), (float)(origin.Y + p.Y / zoom)); }

        private RectangleF ToScreen(Rectangle r)
        {
            return new RectangleF((float)((r.X - origin.X) * zoom), (float)((r.Y - origin.Y) * zoom), (float)(r.Width * zoom), (float)(r.Height * zoom));
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            if (image == null)
            {
                TextRenderer.DrawText(g, Message, Font, ClientRectangle, Color.Gainsboro, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
                return;
            }
            var src = new RectangleF(origin.X, origin.Y, (float)(Width / zoom), (float)(Height / zoom));
            RectangleF clip = RectangleF.Intersect(src, new RectangleF(0, 0, image.Width, image.Height));
            if (clip.Width > 0 && clip.Height > 0)
            {
                var dst = new RectangleF((float)((clip.X - origin.X) * zoom), (float)((clip.Y - origin.Y) * zoom), (float)(clip.Width * zoom), (float)(clip.Height * zoom));
                image.Draw(g, dst, clip, zoom);
            }
            g.SmoothingMode = SmoothingMode.None;
            if (!RowBox.IsEmpty)
            {
                RectangleF r = ToScreen(Rectangle.Inflate(RowBox, 6, 4));
                using (var fill = new SolidBrush(Color.FromArgb(50, 255, 200, 0))) g.FillRectangle(fill, r);
                using (var pen = new Pen(Color.FromArgb(255, 140, 0), 2)) g.DrawRectangle(pen, r.X, r.Y, r.Width, r.Height);
            }
            using (var pen = new Pen(Color.FromArgb(0, 110, 255), 2))
                foreach (Rectangle c in Cells)
                {
                    RectangleF r = ToScreen(Rectangle.Inflate(c, 2, 2));
                    g.DrawRectangle(pen, r.X, r.Y, r.Width, r.Height);
                }
            using (var font = new Font(Font.FontFamily, 10f, FontStyle.Bold))
                foreach (BlockInfo b in blocks)
                {
                    RectangleF r = ToScreen(Rectangle.Inflate(b.Box, 8, 8));
                    Color color = b.Excluded ? ExcludedColor : Color.Red;      // 除外したブロックは青
                    using (var pen = new Pen(color, b.Index == SelectedBlock ? 4 : 2)) g.DrawRectangle(pen, r.X, r.Y, r.Width, r.Height);
                    string label = "ブロック" + b.Index + (b.Excluded ? "（除外）" : "");
                    Size sz = TextRenderer.MeasureText(label, font);
                    var tag = new Rectangle((int)r.X, (int)r.Y - sz.Height, sz.Width + 4, sz.Height);
                    using (var back = new SolidBrush(color)) g.FillRectangle(back, tag);
                    TextRenderer.DrawText(g, label, font, tag, Color.White, TextFormatFlags.Left);
                }
        }

        protected override void OnMouseWheel(MouseEventArgs e)
        {
            if (image == null) return;
            PointF at = ToImage(e.Location);
            zoom = Math.Max(0.03, Math.Min(6.0, zoom * (e.Delta > 0 ? 1.25 : 0.8)));
            origin = new PointF((float)(at.X - e.X / zoom), (float)(at.Y - e.Y / zoom));
            Invalidate();
        }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            Focus();
            if (e.Button == MouseButtons.Left || e.Button == MouseButtons.Middle)
            {
                dragging = true; moved = false; dragFrom = e.Location; dragOrigin = origin;
            }
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            if (!dragging) return;
            if (Math.Abs(e.X - dragFrom.X) + Math.Abs(e.Y - dragFrom.Y) > 4) moved = true;
            if (!moved) return;
            origin = new PointF((float)(dragOrigin.X - (e.X - dragFrom.X) / zoom), (float)(dragOrigin.Y - (e.Y - dragFrom.Y) / zoom));
            Invalidate();
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            bool click = dragging && !moved && e.Button == MouseButtons.Left;
            bool menu = e.Button == MouseButtons.Right;
            dragging = false;
            if (!click && !menu || image == null) return;
            PointF p = ToImage(e.Location);
            foreach (BlockInfo b in blocks)
            {
                if (!Rectangle.Inflate(b.Box, 8, 8).Contains((int)p.X, (int)p.Y)) continue;
                int row = 0;
                for (int r = 1; r <= b.CellBoxes.Count; r++)
                {
                    Rectangle rb = b.RowBox(r);
                    if (!rb.IsEmpty && p.Y >= rb.Top - 3 && p.Y <= rb.Bottom + 3) { row = r; break; }
                }
                // 右クリックでも、まずそのブロックを選ぶ（選んでいるブロックなら行はそのまま）
                if (click || b.Index != SelectedBlock) BlockClicked?.Invoke(b, row);
                if (menu) BlockMenu?.Invoke(b, e.Location);
                return;
            }
        }

        // Delete / Insert / メニューキーを受け取る
        protected override bool IsInputKey(Keys keyData)
        {
            Keys k = keyData & Keys.KeyCode;
            return k == Keys.Delete || k == Keys.Insert || base.IsInputKey(keyData);
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            BlockInfo b = blocks.FirstOrDefault(x => x.Index == SelectedBlock);
            if (b == null) return;
            if (e.KeyCode == Keys.Delete && !b.Excluded) { BlockExcludeKey?.Invoke(b, true); e.Handled = true; }
            else if (e.KeyCode == Keys.Insert && b.Excluded) { BlockExcludeKey?.Invoke(b, false); e.Handled = true; }
            else if (e.KeyCode == Keys.Apps || e.KeyCode == Keys.F10 && e.Shift)
            {
                RectangleF r = ToScreen(b.Box);
                BlockMenu?.Invoke(b, new Point((int)Math.Max(4, Math.Min(Width - 40, r.X + 12)), (int)Math.Max(4, Math.Min(Height - 40, r.Y + 12))));
                e.Handled = true;
            }
        }

        protected override void OnMouseDoubleClick(MouseEventArgs e) { Fit(); }
        protected override void OnResize(EventArgs e) { base.OnResize(e); if (image != null && zoom <= 0) Fit(); }
    }

    /// <summary>選んだ行の元画像の切り抜き。読みと見比べるためのもの。</summary>
    internal sealed class StripView : Control
    {
        private PageImage image;
        private Rectangle box;

        public StripView() { DoubleBuffered = true; BackColor = Color.White; SetStyle(ControlStyles.ResizeRedraw, true); }

        public void Set(PageImage img, Rectangle r) { image = img; box = r; Invalidate(); }

        protected override void OnPaint(PaintEventArgs e)
        {
            if (image == null || box.IsEmpty)
            {
                TextRenderer.DrawText(e.Graphics, "行を選ぶと、元の画像をここに表示します", Font, ClientRectangle, Color.Gray, TextFormatFlags.VerticalCenter | TextFormatFlags.Left);
                return;
            }
            Rectangle src = Rectangle.Intersect(Rectangle.Inflate(box, 12, 10), new Rectangle(0, 0, image.Width, image.Height));
            if (src.Width <= 0 || src.Height <= 0) return;
            double k = Math.Min((double)Width / src.Width, (double)Height / src.Height);
            var dst = new RectangleF(0, (float)((Height - src.Height * k) / 2), (float)(src.Width * k), (float)(src.Height * k));
            image.Draw(e.Graphics, dst, src, k);
        }
    }

    /// <summary>点のプロット。測量座標系に合わせ、X（北）を上、Y（東）を右に描く。</summary>
    internal sealed class PlotView : Control
    {
        public sealed class Item
        {
            public PointRow Row;
            public double X, Y;
            public bool Problem;        // 重複・矛盾・警告のある点
        }

        private List<Item> items = new List<Item>();
        private double scale = 1, cx, cy;      // 画面中央に来る座標（cx=東, cy=北）
        private Point dragFrom;
        private double dragCx, dragCy;
        private bool dragging, moved;
        private Item hover;
        private readonly ToolTip tip = new ToolTip();

        public PointRow Selected;
        public event Action<PointRow> PointClicked;

        // ---- 背景地図 ----
        public bool MapOn;
        public TileSource MapSource = Tiles.Sources[0];
        public int Zone;                    // 平面直角座標系の系（1〜19）。0は未選択
        public int Transparency;            // 地図の透明度（%）。0で不透明

        public PlotView()
        {
            DoubleBuffered = true; BackColor = Color.White; SetStyle(ControlStyles.ResizeRedraw, true);
            Tiles.Loaded += OnTileLoaded;
        }

        private int repaintQueued;
        private void OnTileLoaded()
        {
            if (!MapOn || !IsHandleCreated || System.Threading.Interlocked.Exchange(ref repaintQueued, 1) == 1) return;
            try { BeginInvoke((Action)(() => { repaintQueued = 0; Invalidate(); })); }
            catch (InvalidOperationException) { repaintQueued = 0; }
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing) Tiles.Loaded -= OnTileLoaded;
            base.Dispose(disposing);
        }

        private PointF WorldToScreen(double north, double east) { return new PointF((float)(Width / 2.0 + (east - cx) * scale), (float)(Height / 2.0 - (north - cy) * scale)); }

        /// <summary>背景地図を描く。描けない理由があれば、その説明を返す。</summary>
        private string DrawMap(Graphics g)
        {
            if (Zone < 1 || Zone > 19) return "背景地図: 座標系（何系か）を選んでください";
            if (!(scale > 1e-9) || double.IsInfinity(scale)) return null;
            double lat, lon;
            Geo.ToLatLon(Zone, cy, cx, out lat, out lon);
            if (double.IsNaN(lat) || lat < 20 || lat > 46 || lon < 122 || lon > 155 || Math.Abs(cx) > 400000 || Math.Abs(cy) > 700000)
                return "背景地図: この座標は、選んだ系では日本の範囲から外れます（系が違うか、任意座標の可能性があります）";
            int z = (int)Math.Round(Math.Log(156543.03392 * Math.Cos(lat * Math.PI / 180) * scale, 2));
            z = Math.Max(MapSource.MinZ, Math.Min(MapSource.MaxZ, z));
            int x0, x1, y0, y1;
            while (true)
            {
                double tx0 = double.MaxValue, tx1 = double.MinValue, ty0 = double.MaxValue, ty1 = double.MinValue;
                foreach (Point c in new[] { new Point(0, 0), new Point(Width, 0), new Point(0, Height), new Point(Width, Height) })
                {
                    double la, lo;
                    Geo.ToLatLon(Zone, cy - (c.Y - Height / 2.0) / scale, cx + (c.X - Width / 2.0) / scale, out la, out lo);
                    double tx = Geo.TileX(lo, z), ty = Geo.TileY(la, z);
                    tx0 = Math.Min(tx0, tx); tx1 = Math.Max(tx1, tx); ty0 = Math.Min(ty0, ty); ty1 = Math.Max(ty1, ty);
                }
                int n = 1 << z;
                x0 = Math.Max(0, (int)Math.Floor(tx0)); x1 = Math.Min(n - 1, (int)Math.Floor(tx1));
                y0 = Math.Max(0, (int)Math.Floor(ty0)); y1 = Math.Min(n - 1, (int)Math.Floor(ty1));
                if ((long)(x1 - x0 + 1) * (y1 - y0 + 1) <= 64 || z <= MapSource.MinZ) break;
                z--;
            }
            if ((long)(x1 - x0 + 1) * (y1 - y0 + 1) > 64) return "背景地図: 表示範囲が広すぎます。拡大してください";

            using (var attrs = new ImageAttributes())
            {
                var m = new ColorMatrix { Matrix33 = 1f - Math.Max(0, Math.Min(100, Transparency)) / 100f };
                attrs.SetColorMatrix(m);
                attrs.SetWrapMode(WrapMode.TileFlipXY);       // タイルの継ぎ目が薄くならないように
                g.InterpolationMode = InterpolationMode.Bilinear;
                g.PixelOffsetMode = PixelOffsetMode.Half;
                g.SmoothingMode = SmoothingMode.None;
                for (int ty = y0; ty <= y1; ty++)
                    for (int tx = x0; tx <= x1; tx++)
                    {
                        Bitmap bmp = Tiles.Get(MapSource, z, tx, ty);
                        if (bmp == null) continue;
                        // タイルの3隅を平面直角座標に直して、平行四辺形として貼る（真北と座標北のずれもこれで合う）
                        var corner = new PointF[3];
                        int[,] at = { { 0, 0 }, { 1, 0 }, { 0, 1 } };
                        for (int i = 0; i < 3; i++)
                        {
                            double north, east;
                            Geo.FromLatLon(Zone, Geo.TileLat(ty + at[i, 1], z), Geo.TileLon(tx + at[i, 0], z), out north, out east);
                            corner[i] = WorldToScreen(north, east);
                        }
                        g.DrawImage(bmp, corner, new Rectangle(0, 0, bmp.Width, bmp.Height), GraphicsUnit.Pixel, attrs);
                    }
            }
            // 出典の表示（配信元の利用条件）
            Size sz = TextRenderer.MeasureText(MapSource.Credit, Font);
            var box = new Rectangle(Width - sz.Width - 10, Height - sz.Height - 6, sz.Width + 6, sz.Height + 2);
            using (var back = new SolidBrush(Color.FromArgb(215, 255, 255, 255))) g.FillRectangle(back, box);
            TextRenderer.DrawText(g, MapSource.Credit, Font, box, Color.FromArgb(50, 50, 50), TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            return null;
        }

        public void SetPoints(IEnumerable<PointRow> points, HashSet<string> problems, bool fit = true)
        {
            items = new List<Item>();
            foreach (PointRow p in points)
            {
                double x, y;
                if (!double.TryParse(p.X, NumberStyles.Float, CultureInfo.InvariantCulture, out x)) continue;
                if (!double.TryParse(p.Y, NumberStyles.Float, CultureInfo.InvariantCulture, out y)) continue;
                items.Add(new Item { Row = p, X = x, Y = y, Problem = p.NeedsReview || problems.Contains(p.Where) });
            }
            if (fit) Fit(); else Invalidate();
        }

        public void Fit()
        {
            if (items.Count == 0 || Width < 20 || Height < 20) { Invalidate(); return; }
            // 外れ値（読み誤りで桁が違う点）に引きずられないよう、両端の2%を除いた範囲に合わせる
            List<double> xs = items.Select(i => i.X).OrderBy(v => v).ToList(), ys = items.Select(i => i.Y).OrderBy(v => v).ToList();
            int a = (int)(items.Count * 0.02), b = items.Count - 1 - a;
            double x0 = xs[a], x1 = xs[b], y0 = ys[a], y1 = ys[b];
            cx = (y0 + y1) / 2; cy = (x0 + x1) / 2;
            scale = Math.Min((Width - 60) / Math.Max(1e-6, y1 - y0), (Height - 60) / Math.Max(1e-6, x1 - x0)) * 0.9;
            Invalidate();
        }

        private PointF ToScreen(Item i) { return new PointF((float)(Width / 2.0 + (i.Y - cx) * scale), (float)(Height / 2.0 - (i.X - cy) * scale)); }

        protected override void OnPaint(PaintEventArgs e)
        {
            Graphics g = e.Graphics;
            if (items.Count == 0)
            {
                TextRenderer.DrawText(g, "表示する点がありません", Font, ClientRectangle, Color.Gray, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
                return;
            }
            string mapNote = MapOn ? DrawMap(g) : null;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            var bounds = new RectangleF(-20, -20, Width + 40, Height + 40);
            List<Item> visible = items.Where(i => bounds.Contains(ToScreen(i))).ToList();
            bool labels = visible.Count <= 250;
            using (var normal = new SolidBrush(Color.FromArgb(40, 90, 160)))
            using (var bad = new SolidBrush(Color.FromArgb(215, 40, 40)))
                foreach (Item i in visible.OrderBy(v => v.Problem))
                {
                    PointF p = ToScreen(i);
                    float r = i.Problem ? 4f : 3f;
                    g.FillEllipse(i.Problem ? bad : normal, p.X - r, p.Y - r, 2 * r, 2 * r);
                    if (labels) TextRenderer.DrawText(g, i.Row.Name, Font, new Point((int)p.X + 5, (int)p.Y - 7), i.Problem ? Color.FromArgb(170, 20, 20) : Color.FromArgb(60, 60, 60));
                }
            Item sel = Selected == null ? null : items.FirstOrDefault(i => i.Row.Key == Selected.Key);
            if (sel != null)
            {
                PointF p = ToScreen(sel);
                using (var pen = new Pen(Color.FromArgb(255, 140, 0), 3)) g.DrawEllipse(pen, p.X - 9, p.Y - 9, 18, 18);
            }
            // 方位と縮尺
            // 地図の上でも読めるよう、文字の下に白を敷く
            Action<string, Point, Color> text = (s, at, c) =>
            {
                Size sz = TextRenderer.MeasureText(s, Font);
                if (MapOn) using (var back = new SolidBrush(Color.FromArgb(215, 255, 255, 255))) g.FillRectangle(back, at.X - 2, at.Y - 1, sz.Width + 2, sz.Height + 2);
                TextRenderer.DrawText(g, s, Font, at, c);
            };
            text("↑ X（北）   → Y（東）   点 " + items.Count + "   赤: 要確認・重複", new Point(8, 6), Color.DimGray);
            if (mapNote != null) text(mapNote, new Point(8, 28), Color.FromArgb(170, 20, 20));
            double len = NiceLength(120 / scale);
            float w = (float)(len * scale);
            text(len.ToString("0.###", CultureInfo.InvariantCulture) + " m", new Point(12, Height - 38), Color.DimGray);
            using (var pen = new Pen(Color.FromArgb(40, 40, 40), 2)) g.DrawLine(pen, 12, Height - 16, 12 + w, Height - 16);
        }

        private static double NiceLength(double v)
        {
            double p = Math.Pow(10, Math.Floor(Math.Log10(Math.Max(v, 1e-9))));
            double m = v / p;
            return (m >= 5 ? 5 : m >= 2 ? 2 : 1) * p;
        }

        private Item Nearest(Point at)
        {
            Item best = null;
            double bd = 100;
            foreach (Item i in items)
            {
                PointF p = ToScreen(i);
                double d = (p.X - at.X) * (p.X - at.X) + (p.Y - at.Y) * (p.Y - at.Y);
                if (d < bd) { bd = d; best = i; }
            }
            return best;
        }

        protected override void OnMouseWheel(MouseEventArgs e)
        {
            double wx = cx + (e.X - Width / 2.0) / scale, wy = cy - (e.Y - Height / 2.0) / scale;
            scale *= e.Delta > 0 ? 1.25 : 0.8;
            cx = wx - (e.X - Width / 2.0) / scale;
            cy = wy + (e.Y - Height / 2.0) / scale;
            Invalidate();
        }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            Focus();
            dragging = true; moved = false; dragFrom = e.Location; dragCx = cx; dragCy = cy;
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            if (dragging)
            {
                if (Math.Abs(e.X - dragFrom.X) + Math.Abs(e.Y - dragFrom.Y) > 4) moved = true;
                if (!moved) return;
                cx = dragCx - (e.X - dragFrom.X) / scale;
                cy = dragCy + (e.Y - dragFrom.Y) / scale;
                Invalidate();
                return;
            }
            Item n = Nearest(e.Location);
            if (n == hover) return;
            hover = n;
            tip.SetToolTip(this, n == null ? "" : n.Row.Name + "  X=" + n.Row.X + "  Y=" + n.Row.Y + "  (" + n.Row.Where + ")");
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            bool click = dragging && !moved;
            dragging = false;
            if (!click) return;
            Item n = Nearest(e.Location);
            if (n != null) PointClicked?.Invoke(n.Row);
        }

        protected override void OnMouseDoubleClick(MouseEventArgs e) { Fit(); }
    }
}
