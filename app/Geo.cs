// 背景地図: 平面直角座標系 ⇔ 緯度経度の換算と、地図タイルの取得・保存。
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Threading;
using System.Threading.Tasks;

namespace CoordPick
{
    /// <summary>平面直角座標系（世界測地系、GRS80）と緯度経度の換算。X が北、Y が東。</summary>
    internal static class Geo
    {
        private const double A = 6378137.0, F = 1 / 298.257222101, K0 = 0.9999;
        private static readonly double N = F / (2 - F);
        private static readonly double Abar = A / (1 + N) * (1 + N * N / 4 + N * N * N * N / 64);
        private static readonly double E2 = 2 * Math.Sqrt(N) / (1 + N);
        private static readonly double[] Alpha = { N / 2 - 2 * N * N / 3 + 5 * N * N * N / 16, 13 * N * N / 48 - 3 * N * N * N / 5, 61 * N * N * N / 240 };
        private static readonly double[] Beta = { N / 2 - 2 * N * N / 3 + 37 * N * N * N / 96, N * N / 48 + N * N * N / 15, 17 * N * N * N / 480 };
        private static readonly double[] Delta = { 2 * N - 2 * N * N / 3 - 2 * N * N * N, 7 * N * N / 3 - 8 * N * N * N / 5, 56 * N * N * N / 15 };

        /// <summary>各系の原点（緯度, 経度）。1系〜19系。</summary>
        private static readonly double[,] Origins =
        {
            { 33, 129.5 }, { 33, 131 }, { 36, 132 + 10 / 60.0 }, { 33, 133.5 }, { 36, 134 + 20 / 60.0 }, { 36, 136 }, { 36, 137 + 10 / 60.0 },
            { 36, 138.5 }, { 36, 139 + 50 / 60.0 }, { 40, 140 + 50 / 60.0 }, { 44, 140.25 }, { 44, 142.25 }, { 44, 144.25 }, { 26, 142 },
            { 26, 127.5 }, { 26, 124 }, { 26, 131 }, { 20, 136 }, { 26, 154 },
        };

        public static readonly string[] ZoneNames =
        {
            "1系（長崎、鹿児島の一部）", "2系（福岡・佐賀・熊本・大分・宮崎・鹿児島）", "3系（山口・島根・広島）", "4系（香川・愛媛・徳島・高知）",
            "5系（兵庫・鳥取・岡山）", "6系（京都・大阪・福井・滋賀・三重・奈良・和歌山）", "7系（石川・富山・岐阜・愛知）", "8系（新潟・長野・山梨・静岡）",
            "9系（東京・福島・栃木・茨城・埼玉・千葉・群馬・神奈川）", "10系（青森・秋田・山形・岩手・宮城）", "11系（北海道 西部）", "12系（北海道 中央部）",
            "13系（北海道 東部）", "14系（小笠原）", "15系（沖縄本島）", "16系（沖縄 先島）", "17系（沖縄 大東）", "18系（沖ノ鳥島）", "19系（南鳥島）",
        };

        private static double Atanh(double x) { return 0.5 * Math.Log((1 + x) / (1 - x)); }
        private static double Rad(double d) { return d * Math.PI / 180; }

        /// <summary>緯度・原点からの経度差（ラジアン）→ 正規化した（北, 東）。</summary>
        private static void Forward(double lat, double dlon, out double xi, out double eta)
        {
            double s = Math.Sin(lat);
            double t = Math.Sinh(Atanh(s) - E2 * Atanh(E2 * s));
            double xi1 = Math.Atan2(t, Math.Cos(dlon));
            double eta1 = Atanh(Math.Sin(dlon) / Math.Sqrt(1 + t * t));
            xi = xi1; eta = eta1;
            for (int j = 1; j <= 3; j++)
            {
                xi += Alpha[j - 1] * Math.Sin(2 * j * xi1) * Math.Cosh(2 * j * eta1);
                eta += Alpha[j - 1] * Math.Cos(2 * j * xi1) * Math.Sinh(2 * j * eta1);
            }
        }

        private static double OriginXi(int zone)
        {
            double xi, eta;
            Forward(Rad(Origins[zone - 1, 0]), 0, out xi, out eta);
            return xi;
        }

        /// <summary>緯度経度（度）→ 平面直角座標（m）。</summary>
        public static void FromLatLon(int zone, double lat, double lon, out double x, out double y)
        {
            double xi, eta;
            Forward(Rad(lat), Rad(lon - Origins[zone - 1, 1]), out xi, out eta);
            x = K0 * Abar * (xi - OriginXi(zone));
            y = K0 * Abar * eta;
        }

        /// <summary>平面直角座標（m）→ 緯度経度（度）。</summary>
        public static void ToLatLon(int zone, double x, double y, out double lat, out double lon)
        {
            double xi = x / (K0 * Abar) + OriginXi(zone), eta = y / (K0 * Abar);
            double xi1 = xi, eta1 = eta;
            for (int j = 1; j <= 3; j++)
            {
                xi1 -= Beta[j - 1] * Math.Sin(2 * j * xi) * Math.Cosh(2 * j * eta);
                eta1 -= Beta[j - 1] * Math.Cos(2 * j * xi) * Math.Sinh(2 * j * eta);
            }
            double chi = Math.Asin(Math.Max(-1, Math.Min(1, Math.Sin(xi1) / Math.Cosh(eta1))));
            double phi = chi;
            for (int j = 1; j <= 3; j++) phi += Delta[j - 1] * Math.Sin(2 * j * chi);
            lat = phi * 180 / Math.PI;
            lon = Origins[zone - 1, 1] + Math.Atan2(Math.Sinh(eta1), Math.Cos(xi1)) * 180 / Math.PI;
        }

        // ---- 地図タイル（Webメルカトル）の番号 ----
        public static double TileX(double lon, int z) { return (lon + 180) / 360 * (1 << z); }

        public static double TileY(double lat, int z)
        {
            double r = Rad(Math.Max(-85, Math.Min(85, lat)));
            return (1 - Math.Log(Math.Tan(r) + 1 / Math.Cos(r)) / Math.PI) / 2 * (1 << z);
        }

        public static double TileLon(double tx, int z) { return tx / (1 << z) * 360 - 180; }
        public static double TileLat(double ty, int z) { return Math.Atan(Math.Sinh(Math.PI * (1 - 2 * ty / (1 << z)))) * 180 / Math.PI; }
    }

    internal sealed class TileSource
    {
        public string Id, Name, Url, Ext, Credit;
        public int MinZ, MaxZ;
    }

    /// <summary>地図タイルの取得。一度取ったタイルは利用者のフォルダに保存し、次からは通信しない。</summary>
    internal static class Tiles
    {
        public static readonly TileSource[] Sources =
        {
            new TileSource { Id = "gsi_std", Name = "地理院地図（標準）", Url = "https://cyberjapandata.gsi.go.jp/xyz/std/{z}/{x}/{y}.png", Ext = "png", MinZ = 5, MaxZ = 18, Credit = "地理院タイル" },
            new TileSource { Id = "gsi_pale", Name = "地理院地図（淡色）", Url = "https://cyberjapandata.gsi.go.jp/xyz/pale/{z}/{x}/{y}.png", Ext = "png", MinZ = 5, MaxZ = 18, Credit = "地理院タイル" },
            new TileSource { Id = "gsi_photo", Name = "地理院地図（写真）", Url = "https://cyberjapandata.gsi.go.jp/xyz/seamlessphoto/{z}/{x}/{y}.jpg", Ext = "jpg", MinZ = 5, MaxZ = 18, Credit = "地理院タイル（写真）" },
            new TileSource { Id = "osm", Name = "OpenStreetMap", Url = "https://tile.openstreetmap.org/{z}/{x}/{y}.png", Ext = "png", MinZ = 2, MaxZ = 19, Credit = "© OpenStreetMap contributors" },
        };

        private sealed class Entry { public Bitmap Image; public long Used; }

        private static readonly Dictionary<string, Entry> memory = new Dictionary<string, Entry>();       // 画面のスレッドだけが触る
        private static readonly ConcurrentDictionary<string, Bitmap> arrived = new ConcurrentDictionary<string, Bitmap>();
        private static readonly ConcurrentDictionary<string, DateTime> pending = new ConcurrentDictionary<string, DateTime>();
        private static readonly ConcurrentDictionary<string, DateTime> failed = new ConcurrentDictionary<string, DateTime>();
        private static readonly SemaphoreSlim gate = new SemaphoreSlim(2);      // 同時に取りに行くのは2枚まで（配信元の利用規約）
        private static readonly HttpClient http = MakeClient();
        private static long clock;

        /// <summary>タイルが届いた（画面のスレッドではない）。</summary>
        public static event Action Loaded;

        private static HttpClient MakeClient()
        {
            ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
            var c = new HttpClient { Timeout = TimeSpan.FromSeconds(20) };
            c.DefaultRequestHeaders.UserAgent.ParseAdd("CoordPick/" + typeof(Tiles).Assembly.GetName().Version.ToString(3));
            return c;
        }

        private static string CachePath(TileSource s, int z, int x, int y)
        {
            return Path.Combine(Paths.AppData, "tiles", s.Id, z.ToString(), x.ToString(), y + "." + s.Ext);
        }

        /// <summary>タイルの画像。まだ手元になければ null を返し、裏で取りに行く（届いたら Loaded）。画面のスレッドから呼ぶ。</summary>
        public static Bitmap Get(TileSource s, int z, int x, int y)
        {
            string key = s.Id + "/" + z + "/" + x + "/" + y;
            Entry e;
            if (memory.TryGetValue(key, out e)) { e.Used = ++clock; return e.Image; }
            Bitmap got;
            if (arrived.TryRemove(key, out got))
            {
                memory[key] = new Entry { Image = got, Used = ++clock };
                if (memory.Count > 400)
                    foreach (string old in memory.OrderBy(kv => kv.Value.Used).Take(100).Select(kv => kv.Key).ToList())
                    {
                        memory[old].Image.Dispose();
                        memory.Remove(old);
                    }
                return got;
            }
            DateTime when;
            if (failed.TryGetValue(key, out when) && (DateTime.Now - when).TotalSeconds < 60) return null;
            if (pending.Count >= 48 || !pending.TryAdd(key, DateTime.Now)) return null;
            Task.Run(() => Fetch(s, z, x, y, key));
            return null;
        }

        private static async Task Fetch(TileSource s, int z, int x, int y, string key)
        {
            try
            {
                string path = CachePath(s, z, x, y);
                byte[] data = null;
                if (File.Exists(path)) data = File.ReadAllBytes(path);
                else
                {
                    await gate.WaitAsync().ConfigureAwait(false);
                    try
                    {
                        string url = s.Url.Replace("{z}", z.ToString()).Replace("{x}", x.ToString()).Replace("{y}", y.ToString());
                        using (HttpResponseMessage res = await http.GetAsync(url).ConfigureAwait(false))
                        {
                            if (res.IsSuccessStatusCode) data = await res.Content.ReadAsByteArrayAsync().ConfigureAwait(false);
                        }
                    }
                    finally { gate.Release(); }
                    if (data != null)
                    {
                        Directory.CreateDirectory(Path.GetDirectoryName(path));
                        File.WriteAllBytes(path, data);
                    }
                }
                if (data == null) { failed[key] = DateTime.Now; return; }
                using (var ms = new MemoryStream(data))
                using (var raw = new Bitmap(ms))
                    arrived[key] = new Bitmap(raw);       // ストリームから切り離した写し
                failed.TryRemove(key, out _);
            }
            catch (Exception)
            {
                failed[key] = DateTime.Now;      // 通信できない・壊れた画像。しばらく取りに行かない
            }
            finally
            {
                pending.TryRemove(key, out _);
                Loaded?.Invoke();
            }
        }
    }
}
