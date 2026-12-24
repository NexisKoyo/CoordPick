#include "hw.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include <opencv2/imgproc.hpp>

namespace sokuryo {

namespace {

double median_of(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

// mask[i] が真の連なり [開始, 終了)
std::vector<std::pair<int, int>> runs(const std::vector<char>& mask) {
    std::vector<std::pair<int, int>> out;
    int s = -1;
    for (int i = 0; i <= static_cast<int>(mask.size()); ++i) {
        bool v = i < static_cast<int>(mask.size()) && mask[i];
        if (v && s < 0) s = i;
        if (!v && s >= 0) { out.push_back({s, i}); s = -1; }
    }
    return out;
}

cv::Mat ink_of(const cv::Mat& gray, double sigma, int below) {
    cv::Mat b, ink;
    cv::GaussianBlur(gray, b, cv::Size(0, 0), sigma);
    cv::threshold(b, ink, below - 1, 1, cv::THRESH_BINARY_INV);
    return ink;
}

// 傾き（度）。長い横線ごとに傾きを求め、その中央値
double skew_angle(const cv::Mat& gray, double dpi) {
    cv::Mat ink = ink_of(gray, 1.2, 170), d, h, lab, st, cen;
    int L = static_cast<int>(dpi * 0.5);
    cv::dilate(ink, d, cv::Mat::ones(1, 9, CV_8U));
    cv::morphologyEx(d, h, cv::MORPH_OPEN, cv::Mat::ones(1, L, CV_8U));
    int n = cv::connectedComponentsWithStats(h, lab, st, cen, 8);
    std::vector<double> angs;
    for (int i = 1; i < n; ++i) {
        int x = st.at<int>(i, cv::CC_STAT_LEFT), y = st.at<int>(i, cv::CC_STAT_TOP);
        int w = st.at<int>(i, cv::CC_STAT_WIDTH), hh = st.at<int>(i, cv::CC_STAT_HEIGHT);
        if (w < gray.cols * 0.25) continue;
        double sx = 0, sy = 0, sxx = 0, sxy = 0, m = 0;
        for (int yy = y; yy < y + hh; ++yy) {
            const int* lp = lab.ptr<int>(yy);
            for (int xx = x; xx < x + w; ++xx)
                if (lp[xx] == i) { sx += xx; sy += yy; sxx += static_cast<double>(xx) * xx; sxy += static_cast<double>(xx) * yy; ++m; }
        }
        double den = m * sxx - sx * sx;
        if (den <= 0) continue;
        angs.push_back(std::atan((m * sxy - sx * sy) / den) * 180.0 / CV_PI);
    }
    return median_of(angs);
}

struct Layout {
    bool ok = false;
    std::vector<int> ys, xs;            // 行の境界、縦線の位置（傾きを直した画像の座標）
    std::vector<int> fx, fy;            // X・Yの項目のマス（xs の番号、8個ずつ）
    double pitch = 0;
};

// 記入枠の位置。行は等間隔の横線から、項目は幅の狭いマス（2.5〜4.6mm）の並びから決める
Layout find_layout(const cv::Mat& g, double dpi) {
    Layout lo;
    const double mm = dpi / 25.4;
    cv::Mat ink = ink_of(g, 3.0, 225), h, v;
    int L = static_cast<int>(dpi * 0.5);
    cv::morphologyEx(ink, h, cv::MORPH_OPEN, cv::Mat::ones(1, L, CV_8U));
    cv::morphologyEx(ink, v, cv::MORPH_OPEN, cv::Mat::ones(L, 1, CV_8U));
    const int W = g.cols, H = g.rows;
    int xa0 = static_cast<int>(W * 0.35), xb0 = static_cast<int>(W * 0.9);
    std::vector<char> hm(H);
    for (int y = 0; y < H; ++y) hm[y] = cv::countNonZero(h.row(y).colRange(xa0, xb0)) > W * 0.55 * 0.5;
    std::vector<int> hy;
    for (auto [a, b] : runs(hm)) hy.push_back((a + b) / 2);
    std::vector<double> d;
    for (size_t i = 0; i + 1 < hy.size(); ++i) {
        double gap = hy[i + 1] - hy[i];
        if (gap >= 4 * mm && gap <= 6.5 * mm) d.push_back(gap);
    }
    if (d.size() < 5) return lo;
    double pitch = median_of(d);
    int B = -1;
    for (size_t i = 0; i + 1 < hy.size(); ++i)
        if (std::fabs(hy[i + 1] - hy[i] - pitch) < pitch * 0.15) B = std::max(B, hy[i + 1]);
    if (B < 0) return lo;
    for (int it = 0; it < 3; ++it) {      // 間隔を、下端から格子に乗る線で合わせ直す
        double sk = 0, sv = 0, skk = 0, skv = 0, m = 0;
        for (int y : hy) {
            if (y >= B) continue;
            double q = (B - y) / pitch, k = std::round(q);
            if (std::fabs(q - k) >= 0.12 || q > 30) continue;
            sk += k; sv += B - y; skk += k * k; skv += k * (B - y); ++m;
        }
        double den = m * skk - sk * sk;
        if (m >= 5 && den > 0) pitch = (m * skv - sk * sv) / den;
    }
    // 縦線は、表の下のほう（線が濃く残りやすい）で探す
    int low = std::max(0, static_cast<int>(B - 15 * pitch));
    std::vector<char> vm(W);
    for (int x = 0; x < W; ++x) vm[x] = cv::countNonZero(v.col(x).rowRange(low, B)) > (B - low) * 0.5;
    for (auto [a, b] : runs(vm)) lo.xs.push_back((a + b) / 2);
    const auto& xs = lo.xs;
    std::vector<char> narrow(xs.size(), 0);
    int first = -1, last = -1;
    for (int i = 0; i + 1 < static_cast<int>(xs.size()); ++i) {
        double gap = xs[i + 1] - xs[i];
        if (gap >= 2.5 * mm && gap <= 4.6 * mm) { narrow[i] = 1; if (first < 0) first = i; last = i; }
    }
    if (first < 0) return lo;
    // 狭いマスが5つ以上続く並びが項目。符号欄（広いマス）で区切られる
    std::vector<std::vector<int>> groups;
    std::vector<int> cur;
    for (int i = 0; i + 1 <= static_cast<int>(xs.size()); ++i) {
        if (i + 1 < static_cast<int>(xs.size()) && narrow[i]) { cur.push_back(i); continue; }
        if (cur.size() >= 5) groups.push_back(cur);
        cur.clear();
    }
    if (groups.size() < 2 || groups[0].size() < 8 || groups[1].size() < 8 || groups[0][0] < 2) return lo;
    // 上端: 行の中ほどの黒さ（狭いマスの縦線が通っている）が急に落ちる所まで
    int xa = xs[first], xb = xs[last + 1];
    std::vector<double> dark(H);
    for (int y = 0; y < H; ++y) {
        const uchar* p = g.ptr<uchar>(y);
        int c = 0;
        for (int x = xa; x < xb; ++x) c += p[x] < 200;
        dark[y] = static_cast<double>(c) / std::max(1, xb - xa);
    }
    std::vector<double> mids;
    for (int k = 1; k < 80; ++k) {
        double y = B - k * pitch;
        if (y < 0) break;
        int a = static_cast<int>(y + pitch * 0.3), b = static_cast<int>(y + pitch * 0.7);
        double s = 0;
        for (int yy = a; yy < b; ++yy) s += dark[yy];
        mids.push_back(b > a ? s / (b - a) : 0.0);
    }
    if (mids.size() < 10) return lo;
    double base = median_of(std::vector<double>(mids.begin(), mids.begin() + 10));
    int n = static_cast<int>(mids.size());
    for (int k = 0; k < static_cast<int>(mids.size()); ++k)
        if (mids[k] < base * 0.35) { n = k; break; }
    if (n < 5) return lo;
    auto snap = [&](double y, double tol) {
        int best = -1;
        for (int t : hy)
            if (std::fabs(t - y) < tol && (best < 0 || std::fabs(t - y) < std::fabs(best - y))) best = t;
        return best < 0 ? y : static_cast<double>(best);
    };
    double T = snap(B - n * pitch, pitch * 0.25);
    pitch = (B - T) / n;
    for (int k = 0; k <= n; ++k) lo.ys.push_back(static_cast<int>(std::lround(snap(T + k * pitch, pitch * 0.2))));
    lo.fx.assign(groups[0].begin(), groups[0].begin() + 8);
    lo.fy.assign(groups[1].begin(), groups[1].begin() + 8);
    lo.pitch = pitch;
    lo.ok = true;
    return lo;
}

// 各画素が属する黒の連なりの長さ（横方向）
cv::Mat run_len_h(const cv::Mat& b) {
    cv::Mat out = cv::Mat::zeros(b.size(), CV_32S);
    for (int y = 0; y < b.rows; ++y) {
        const uchar* p = b.ptr<uchar>(y);
        int* o = out.ptr<int>(y);
        int s = -1;
        for (int x = 0; x <= b.cols; ++x) {
            bool v = x < b.cols && p[x];
            if (v && s < 0) s = x;
            if (!v && s >= 0) { for (int k = s; k < x; ++k) o[k] = x - s; s = -1; }
        }
    }
    return out;
}

// 罫線を消した2値画像（0/1）。罫線の位置で、その線のふつうの太さ以下の連なりだけ消す。
// 線の真上に書かれた「1」は線が太くなった部分として残る。点々にしか写っていない薄い線は1〜2画素の点だけ消す
cv::Mat clean_form(const cv::Mat& g, const Layout& lo) {
    cv::Mat ink = ink_of(g, 0.8, 140);
    const int T = lo.ys.front(), B = lo.ys.back();
    const double pitch = lo.pitch;
    int y0 = std::max(0, static_cast<int>(T - pitch)), y1 = std::min(g.rows, static_cast<int>(B + pitch));
    cv::Mat sub = ink.rowRange(y0, y1).clone(), out = sub.clone();
    cv::Mat rh = run_len_h(sub), subT, rvT;
    cv::transpose(sub, subT);
    rvT = run_len_h(subT);
    cv::Mat rv;
    cv::transpose(rvT, rv);
    const int step = static_cast<int>(pitch);
    for (int x : lo.xs) {
        if (x - 5 < 0 || x + 6 > sub.cols) continue;
        std::vector<std::pair<int, int>> segs;
        for (int a = 0; a < sub.rows; a += step) {
            int b = std::min(sub.rows, a + step);
            int sum[11];
            for (int j = 0; j < 11; ++j) sum[j] = cv::countNonZero(sub.col(x - 5 + j).rowRange(a, b));
            int best = 0, bv = -1;
            for (int j = 0; j < 11; ++j) {
                int c = sum[j] + (j > 0 ? sum[j - 1] : 0) + (j < 10 ? sum[j + 1] : 0);
                if (c > bv) { bv = c; best = j; }
            }
            segs.push_back({a, x - 5 + best});
        }
        std::vector<double> ws;
        int total = 0;
        for (auto [a, cx] : segs)
            for (int yy = a; yy < std::min(sub.rows, a + step); ++yy) {
                ++total;
                int w = rh.at<int>(yy, cx);
                if (w > 0) ws.push_back(w);
            }
        double solid = total ? static_cast<double>(ws.size()) / total : 0.0;
        int med = ws.empty() ? 3 : static_cast<int>(median_of(ws));
        if (solid < 0.8) med = std::min(med, 2);
        for (auto [a, cx] : segs)
            for (int yy = a; yy < std::min(sub.rows, a + step); ++yy)
                for (int xx = std::max(0, cx - 2); xx < std::min(sub.cols, cx + 3); ++xx)
                    if (rh.at<int>(yy, xx) <= med) out.at<uchar>(yy, xx) = 0;
    }
    for (int y : lo.ys) {
        int yy = y - y0;
        if (yy - 5 < 0 || yy + 6 > sub.rows) continue;
        for (int a = 0; a < sub.cols; a += 60) {
            int b = std::min(sub.cols, a + 60);
            int sum[11];
            for (int j = 0; j < 11; ++j) sum[j] = cv::countNonZero(sub.row(yy - 5 + j).colRange(a, b));
            int best = 0, bv = -1;
            for (int j = 0; j < 11; ++j) {
                int c = sum[j] + (j > 0 ? sum[j - 1] : 0) + (j < 10 ? sum[j + 1] : 0);
                if (c > bv) { bv = c; best = j; }
            }
            int cy = yy - 5 + best, hit = 0;
            for (int xx = a; xx < b; ++xx) {
                bool any = false;
                for (int r = std::max(0, cy - 1); r < std::min(sub.rows, cy + 2); ++r) any |= sub.at<uchar>(r, xx) != 0;
                hit += any;
            }
            if (hit < 0.8 * (b - a)) continue;
            for (int r = std::max(0, cy - 2); r < std::min(sub.rows, cy + 3); ++r)
                for (int xx = a; xx < b; ++xx)
                    if (rv.at<int>(r, xx) <= 4) out.at<uchar>(r, xx) = 0;
        }
    }
    cv::Mat full = cv::Mat::zeros(ink.size(), CV_8U);
    out.copyTo(full.rowRange(y0, y1));
    return full;
}

struct Glyph { int x0, y0, x1, y1; cv::Mat mask; };

// 項目の範囲にある数字の候補（左から）
std::vector<Glyph> find_glyphs(const cv::Mat& cl, int xa, int xb, int ya, int yb, double pitch) {
    int my = static_cast<int>(pitch * 0.3);
    int X0 = std::max(0, xa - 12), X1 = std::min(cl.cols, xb + 14), Y0 = std::max(0, ya - my), Y1 = std::min(cl.rows, yb + my);
    std::vector<Glyph> out;
    if (X1 <= X0 || Y1 <= Y0) return out;
    cv::Mat sub = cl(cv::Rect(X0, Y0, X1 - X0, Y1 - Y0)), lab, st, cen;
    int n = cv::connectedComponentsWithStats(sub, lab, st, cen, 8);
    struct Part { int x0, y0, x1, y1; std::vector<int> ids; };
    std::vector<Part> parts;
    for (int j = 1; j < n; ++j) {
        int x = st.at<int>(j, cv::CC_STAT_LEFT), y = st.at<int>(j, cv::CC_STAT_TOP);
        int w = st.at<int>(j, cv::CC_STAT_WIDTH), h = st.at<int>(j, cv::CC_STAT_HEIGHT), a = st.at<int>(j, cv::CC_STAT_AREA);
        double cx = cen.at<double>(j, 0) + X0, cy = cen.at<double>(j, 1) + Y0;
        if (a < 14 || h < pitch * 0.25 || cy < ya - 2 || cy > yb + 2 || cx < xa - 4 || cx > xb + 4) continue;
        if (h > pitch * 0.75) continue;                         // 行をまたぐ線（チェックの跳ね、罫線の残り）
        if (h < pitch * 0.3 && w < pitch * 0.17) continue;      // 小さいかけら（印刷の区切り点、罫線の残り）
        if (x + X0 >= xb - (xb - xa) * 0.065) continue;         // 右端のチェック印
        parts.push_back({x, y, x + w, y + h, {j}});
    }
    std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.x0 < b.x0; });
    std::vector<Part> merged;
    for (auto& p : parts) {      // 横に重なるかけらは1文字にまとめる
        if (!merged.empty()) {
            Part& q = merged.back();
            int ov = std::min(q.x1, p.x1) - std::max(q.x0, p.x0);
            if (ov > 0.5 * std::min(q.x1 - q.x0, p.x1 - p.x0)) {
                q.x0 = std::min(q.x0, p.x0); q.y0 = std::min(q.y0, p.y0);
                q.x1 = std::max(q.x1, p.x1); q.y1 = std::max(q.y1, p.y1);
                q.ids.insert(q.ids.end(), p.ids.begin(), p.ids.end());
                continue;
            }
        }
        merged.push_back(p);
    }
    for (auto& p : merged) {
        cv::Mat m = cv::Mat::zeros(p.y1 - p.y0, p.x1 - p.x0, CV_8U);
        for (int yy = p.y0; yy < p.y1; ++yy)
            for (int xx = p.x0; xx < p.x1; ++xx) {
                int id = lab.at<int>(yy, xx);
                if (id && std::find(p.ids.begin(), p.ids.end(), id) != p.ids.end()) m.at<uchar>(yy - p.y0, xx - p.x0) = 1;
            }
        out.push_back({p.x0 + X0, p.y0 + Y0, p.x1 + X0, p.y1 + Y0, m});
    }
    return out;
}

// 学習データ（MNIST）と同じ置き方: 20x20 に収めて重心を中央へ。小さすぎれば空の Mat
cv::Mat norm28(const cv::Mat& mask) {
    if (cv::countNonZero(mask) < 6) return cv::Mat();
    int bx0 = mask.cols, by0 = mask.rows, bx1 = -1, by1 = -1;
    for (int y = 0; y < mask.rows; ++y)
        for (int x = 0; x < mask.cols; ++x)
            if (mask.at<uchar>(y, x)) { bx0 = std::min(bx0, x); bx1 = std::max(bx1, x); by0 = std::min(by0, y); by1 = std::max(by1, y); }
    cv::Rect bb(bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
    cv::Mat c;
    mask(bb).convertTo(c, CV_32F);
    double s = 20.0 / std::max(bb.width, bb.height);
    cv::Mat r;
    cv::resize(c, r, cv::Size(std::max(1, static_cast<int>(std::lround(bb.width * s))), std::max(1, static_cast<int>(std::lround(bb.height * s)))),
               0, 0, cv::INTER_AREA);
    double m00 = 0, m10 = 0, m01 = 0;
    for (int y = 0; y < r.rows; ++y)
        for (int x = 0; x < r.cols; ++x) { double v = r.at<float>(y, x); m00 += v; m10 += v * x; m01 += v * y; }
    if (m00 <= 0) return cv::Mat();
    int ox = static_cast<int>(std::lround(14 - m10 / m00)), oy = static_cast<int>(std::lround(14 - m01 / m00));
    ox = std::max(0, std::min(28 - r.cols, ox));
    oy = std::max(0, std::min(28 - r.rows, oy));
    cv::Mat out = cv::Mat::zeros(28, 28, CV_32F);
    r.copyTo(out(cv::Rect(ox, oy, r.cols, r.rows)));
    double mx;
    cv::minMaxLoc(out, nullptr, &mx);
    out /= std::max(mx, 1e-6);
    return out;
}

// 符号欄。短い横線があれば負、それに縦の線が交わっていれば正。何もなければ空
std::string sign_of(const cv::Mat& cl, int x0, int x1, int y0, int y1) {
    if (x1 - x0 < 12 || y1 - y0 < 10) return "";
    // 写しを取る。切り出したままだと、膨張のときに範囲の外の画素（罫線の残りなど）まで拾う
    cv::Mat sub = cl(cv::Rect(x0 + 4, y0 + 3, x1 - x0 - 8, y1 - y0 - 6)).clone(), d, lab, st, cen;
    const int H = sub.rows, W = sub.cols;
    cv::dilate(sub, d, cv::Mat::ones(1, 9, CV_8U));      // かすれた横線をつなぐ
    int n = cv::connectedComponentsWithStats(d, lab, st, cen, 8);
    bool hor = false;
    for (int j = 1; j < n; ++j) {
        double cy = cen.at<double>(j, 1);
        hor |= st.at<int>(j, cv::CC_STAT_WIDTH) - 8 >= W * 0.12 && st.at<int>(j, cv::CC_STAT_HEIGHT) <= H * 0.35 && H * 0.3 <= cy && cy <= H * 0.8;
    }
    if (!hor) return "";
    // 縦の線: 欄の中ほどの列に、縦に続く黒がある（横線の太さより十分長い）
    for (int x = static_cast<int>(W * 0.3); x < static_cast<int>(W * 0.85); ++x) {
        int run = 0;
        for (int y = 0; y < H; ++y) {
            run = sub.at<uchar>(y, x) ? run + 1 : 0;
            if (run >= H * 0.22) return "+";
        }
    }
    return "-";
}

// 傾きを直した画像の矩形を、元の画像の矩形（外接）に戻す
cv::Rect back(const cv::Mat& inv, int x0, int y0, int x1, int y1, const cv::Size& size) {
    double xs[2] = {static_cast<double>(x0), static_cast<double>(x1)}, ys[2] = {static_cast<double>(y0), static_cast<double>(y1)};
    double ax = 1e9, ay = 1e9, bx = -1e9, by = -1e9;
    for (double x : xs)
        for (double y : ys) {
            double u = inv.at<double>(0, 0) * x + inv.at<double>(0, 1) * y + inv.at<double>(0, 2);
            double v = inv.at<double>(1, 0) * x + inv.at<double>(1, 1) * y + inv.at<double>(1, 2);
            ax = std::min(ax, u); bx = std::max(bx, u); ay = std::min(ay, v); by = std::max(by, v);
        }
    cv::Rect r(cv::Point(static_cast<int>(std::floor(ax)), static_cast<int>(std::floor(ay))),
               cv::Point(static_cast<int>(std::ceil(bx)), static_cast<int>(std::ceil(by))));
    return r & cv::Rect(0, 0, size.width, size.height);
}

cv::Mat deskew(const cv::Mat& gray, double dpi, cv::Mat& inv) {
    double a = skew_angle(gray, dpi);
    // 画像の中心まわりの回転（getRotationMatrix2D と同じ向き）と、その逆
    double cx = gray.cols / 2.0, cy = gray.rows / 2.0, co = std::cos(a * CV_PI / 180.0), si = std::sin(a * CV_PI / 180.0);
    double mv[6] = {co, si, (1 - co) * cx - si * cy, -si, co, si * cx + (1 - co) * cy};
    double iv[6] = {co, -si, (1 - co) * cx + si * cy, si, co, -si * cx + (1 - co) * cy};
    cv::Mat M = cv::Mat(2, 3, CV_64F, mv).clone(), g;
    cv::warpAffine(gray, g, M, gray.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar(255));
    inv = cv::Mat(2, 3, CV_64F, iv).clone();
    return g;
}

}  // namespace

HwDigits::HwDigits(const std::string& model_path, bool use_gpu) {
    sess_ = make_session(model_path, use_gpu);
    Ort::AllocatorWithDefaultOptions alloc;
    inp_ = sess_->GetInputNameAllocated(0, alloc).get();
    out_ = sess_->GetOutputNameAllocated(0, alloc).get();
}

std::vector<std::pair<int, double>> HwDigits::classify(const std::vector<cv::Mat>& tiles) {
    std::vector<std::pair<int, double>> res;
    if (tiles.empty()) return res;
    size_t n = tiles.size();
    std::vector<float> x(n * 28 * 28);
    for (size_t k = 0; k < n; ++k)
        for (int y = 0; y < 28; ++y) std::copy_n(tiles[k].ptr<float>(y), 28, x.data() + (k * 28 + y) * 28);
    Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    int64_t shape[4] = {static_cast<int64_t>(n), 1, 28, 28};
    Ort::Value in = Ort::Value::CreateTensor<float>(mem, x.data(), x.size(), shape, 4);
    const char* in_names[] = {inp_.c_str()};
    const char* out_names[] = {out_.c_str()};
    auto outs = sess_->Run(Ort::RunOptions{nullptr}, in_names, &in, 1, out_names, 1);
    int C = static_cast<int>(outs[0].GetTensorTypeAndShapeInfo().GetShape()[1]);
    const float* lg = outs[0].GetTensorData<float>();
    for (size_t k = 0; k < n; ++k) {
        const float* row = lg + k * C;
        int best = static_cast<int>(std::max_element(row, row + C) - row);
        double sum = 0;
        for (int j = 0; j < C; ++j) sum += std::exp(static_cast<double>(row[j] - row[best]));
        res.push_back({best, 1.0 / sum});
    }
    return res;
}

bool is_hw_form(const cv::Mat& gray, double dpi) {
    cv::Mat inv;
    cv::Mat g = deskew(gray, dpi, inv);
    return find_layout(g, dpi).ok;
}

HwForm read_hw_form(const cv::Mat& gray, double dpi, HwDigits& model) {
    HwForm form;
    cv::Mat inv;
    cv::Mat g = deskew(gray, dpi, inv);
    Layout lo = find_layout(g, dpi);
    if (!lo.ok) return form;
    cv::Mat cl = clean_form(g, lo);
    const auto& xs = lo.xs;
    const auto& ys = lo.ys;
    const double pitch = lo.pitch;
    const int nrow = static_cast<int>(ys.size()) - 1;
    const std::vector<int>* fields[2] = {&lo.fx, &lo.fy};
    // 数字の候補をすべて拾い、幅のある数字から上端・下端の高さを求める。
    // そこから外れた細い縦線は罫線の残りとみなす
    std::vector<std::vector<Glyph>> all(nrow * 2);
    std::vector<double> tops, bots;
    for (int k = 0; k < nrow; ++k)
        for (int fi = 0; fi < 2; ++fi) {
            const auto& f = *fields[fi];
            all[k * 2 + fi] = find_glyphs(cl, xs[f.front()], xs[f.back() + 1], ys[k], ys[k + 1], pitch);
            for (auto& d : all[k * 2 + fi])
                if (d.x1 - d.x0 >= pitch * 0.25) { tops.push_back(d.y0 - ys[k]); bots.push_back(d.y1 - ys[k]); }
        }
    if (tops.size() < 10) return form;      // 記入がほとんどない
    double mt = median_of(tops), mb = median_of(bots);
    int name0 = xs[lo.fx.front() - 2], name1 = xs[lo.fx.front() - 1];
    for (int k = 0; k < nrow; ++k) {
        HwRow row;
        row.name_cell = back(inv, name0, ys[k], name1, ys[k + 1], gray.size());
        for (int fi = 0; fi < 2; ++fi) {
            const auto& f = *fields[fi];
            int xa = xs[f.front()], xb = xs[f.back() + 1];
            std::vector<cv::Mat> tiles;
            std::vector<const Glyph*> used;
            for (auto& d : all[k * 2 + fi]) {
                int w = d.x1 - d.x0, h = d.y1 - d.y0;
                if (d.x0 - xa >= (xb - xa) * 0.895 || h > pitch * 0.75) continue;
                if (w < pitch * 0.2 && (std::fabs(d.y1 - ys[k] - mb) > pitch * 0.17 || d.y0 - ys[k] < mt - pitch * 0.2)) continue;
                cv::Mat t = norm28(d.mask);
                if (t.empty()) continue;
                tiles.push_back(t);
                used.push_back(&d);
            }
            std::string txt;
            int gx0 = xb, gy0 = ys[k + 1], gx1 = xa, gy1 = ys[k];
            auto cls = model.classify(tiles);
            for (size_t i = 0; i < cls.size(); ++i) {
                if (cls[i].first >= 10) continue;       // 数字でないもの
                txt.push_back(static_cast<char>('0' + cls[i].first));
                gx0 = std::min(gx0, used[i]->x0); gy0 = std::min(gy0, used[i]->y0);
                gx1 = std::max(gx1, used[i]->x1); gy1 = std::max(gy1, used[i]->y1);
            }
            HwField& fld = fi == 0 ? row.x : row.y;
            if (txt.empty()) continue;
            std::string sign = sign_of(cl, xs[f.front() - 1], xs[f.front()], ys[k], ys[k + 1]);
            // この帳票はcmまで書くので、最後の2桁を小数とする
            fld.value = txt.size() >= 3 ? (sign == "-" ? "-" : "") + txt.substr(0, txt.size() - 2) + "." + txt.substr(txt.size() - 2) : txt;
            fld.box = back(inv, xs[f.front() - 1], std::min(gy0, ys[k]), std::max(gx1, xb), std::max(gy1, ys[k + 1]), gray.size());
        }
        form.rows.push_back(row);
    }
    int left = name0, right = xs[lo.fy.back() + 1];
    int head = static_cast<int>(pitch * 1.6);      // 刷られた見出しの行（区分・点名・X・Y）を覆う
    form.header = back(inv, left, ys.front() - head, right, ys.front() - 4, gray.size());
    form.area = back(inv, left, ys.front() - head - 6, right, ys.back() + 4, gray.size());
    // 区切りは1本の縦線として渡す。傾いたページでは上と下で位置がずれるので、その中ほどを取る
    cv::Rect sx = back(inv, name1, ys.front(), name1 + 1, ys.back(), gray.size());
    form.sep_x = sx.x + sx.width / 2;
    int ysep = xs[lo.fy.front() - 1];
    cv::Rect sy = back(inv, ysep, ys.front(), ysep + 1, ys.back(), gray.size());
    form.sep_y = sy.x + sy.width / 2;
    for (int y : ys) form.row_y.push_back(back(inv, left, y, right, y + 1, gray.size()).y);
    form.found = true;
    return form;
}

}  // namespace sokuryo
