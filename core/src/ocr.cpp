#include "ocr.h"

#include <algorithm>
#include <map>
#include <numeric>

#include <opencv2/geometry/2d.hpp>   // OpenCV 5 では boundingRect がここにある
#include <opencv2/imgproc.hpp>

namespace sokuryo {

namespace {
// 検出器の設定
const int DET_TEXT_HEIGHT = 16;       // 検出器に入れるときの文字高さの目安（画素）
const float DET_THRESH = 0.3f;        // 確率マップの2値化しきい値
const double DET_BOX_THRESH = 0.45;   // 領域の平均確率の下限
const double DET_UNCLIP = 1.6;        // 検出領域の拡張率
const double DET_MAX_SIDE = 3200;

// 認識器の設定
const int REC_HEIGHT = 48;
const int REC_BATCH = 32;
const int REC_MAX_WIDTH = 1600;

const std::string ASCII_SET = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz+-.,/()=*: ";

const double SPLIT_GAP_FORM = 0.9;    // 帳票のページの印字（かすれていない）は、1文字ぶんの空白で領域を分ける
const double PAD = 0.3;           // 切り出すときに文字高さのこの割合だけ余白を付ける
const int STROKE_TOL = 7;         // 傾いた線を追うときに許す横ずれ（画素）
const int STROKE_MAX_W = 6;       // 線とみなす太さの上限（画素）
const int STROKE_BRIDGE = 5;      // 線の切れ目をつなぐ長さ（画素）

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}
}  // namespace

json Token::to_json() const {
    json c = json::array();
    for (const auto& alts : cands) {
        json a = json::array();
        for (const auto& [ch, p] : alts) a.push_back(json::array({ch, p}));
        c.push_back(a);
    }
    json d = {{"box", {x0, y0, x1, y1}}, {"text", text}, {"conf", round_n(conf, 4)}, {"ascii", ascii},
              {"cands", c}, {"det", round_n(det, 3)}, {"num", num}, {"num_conf", num_conf}};
    if (form) d["form"] = true;
    if (hw) d["hw"] = true;
    return d;
}

json Frame::to_json() const { return {{"box", {x0, y0, x1, y1}}, {"hy", hy}, {"vx", vx}, {"sep", sep}, {"table", table}}; }

Frame Frame::from_json(const json& d) {
    Frame f;
    const auto& b = d.at("box");
    f.x0 = b[0]; f.y0 = b[1]; f.x1 = b[2]; f.y1 = b[3];
    f.hy = d.at("hy").get<std::vector<int>>();
    f.vx = d.at("vx").get<std::vector<int>>();
    if (d.contains("sep")) f.sep = d.at("sep").get<std::vector<int>>();
    f.table = d.value("table", false);
    return f;
}

Token Token::from_json(const json& d) {
    Token t;
    const auto& b = d.at("box");
    t.x0 = b[0]; t.y0 = b[1]; t.x1 = b[2]; t.y1 = b[3];
    t.text = d.at("text").get<std::string>();
    t.conf = d.at("conf").get<double>();
    t.ascii = d.at("ascii").get<std::string>();
    for (const auto& alts : d.at("cands")) {
        std::vector<std::pair<std::string, double>> a;
        for (const auto& x : alts) a.emplace_back(x[0].get<std::string>(), x[1].get<double>());
        t.cands.push_back(std::move(a));
    }
    t.det = d.value("det", 0.0);
    t.num = d.value("num", std::string());
    t.num_conf = d.value("num_conf", 0.0);
    t.form = d.value("form", false);
    t.hw = d.value("hw", false);
    return t;
}

Ort::Env& ort_env() {
    // CUDAのDLLがない環境では、GPUを試した時点でライブラリがエラーを出力する。
    // それは想定内（CPUに切り替える）なので、出力は致命的なものだけにする
    static Ort::Env env(ORT_LOGGING_LEVEL_FATAL, "sokuryo");
    return env;
}

// GPUを使えなかったときのライブラリのメッセージに、利用者向けの説明を付ける
static std::string explain_gpu_error(const std::string& msg) {
    auto has = [&](const char* s) { return msg.find(s) != std::string::npos; };
    std::string hint;
    if (has("onnxruntime_providers_cuda") || has("onnxruntime_providers_shared") || has("Failed to load shared library"))
        hint = "GPU用のDLLを読み込めません。GPU追加パックが入っていないか、"
               "その中のDLL（gpu フォルダの CUDA・cuDNN）が見つかりません。";
    else if (has("driver version is insufficient") || has("CUDA driver version"))
        hint = "NVIDIAのドライバが古すぎます。CUDA 13 に対応したドライバ（580 以降）に更新してください。";
    else if (has("no CUDA-capable device") || has("CUDA failure 100"))
        hint = "CUDAを使えるGPUが見つかりません（NVIDIAのGPUがないか、ドライバが入っていません）。";
    else if (has("cudnn") || has("cuDNN"))
        hint = "cuDNN のDLLを読み込めません。GPU追加パックを入れ直してください。";
    else if (has("out of memory"))
        hint = "GPUのメモリが足りません。";
    else
        hint = "GPUを使う準備に失敗しました。";
    return hint + "\n（詳細: " + msg + "）";
}

// GPUに要るDLLが揃っているか。足りなければ利用者向けの説明を返す（揃っていれば空）。
// cuDNN が欠けていると、準備は通っても最初の推論でエラーになり解析ごと止まるので、先に調べる。
// 結果は変わらないので1回だけ調べる
static const std::string& gpu_dll_problem() {
    static const std::string problem = [] {
        std::vector<std::string> miss = missing_gpu_dlls();
        if (miss.empty()) return std::string();
        std::string s = "GPU用のDLLを読み込めません。GPU追加パックが入っていないか、"
                        "その中のDLL（gpu フォルダの CUDA・cuDNN）が見つかりません。\n読み込めないDLL:";
        for (const auto& m : miss) s += "\n  " + m;
        return s;
    }();
    return problem;
}

std::unique_ptr<Ort::Session> make_session(const std::string& path, bool use_gpu, bool* used_gpu,
                                           std::string* gpu_error) {
    std::wstring wpath = to_wide(path);
    if (used_gpu) *used_gpu = false;
    if (gpu_error) gpu_error->clear();
    // 先にライブラリの環境（ログの出力先）を作っておく。ないうちにGPUの準備が失敗すると、
    // 本当の理由ではなく「ログの出力先がない」という例外になってしまう
    ort_env();
    if (use_gpu && !gpu_dll_problem().empty()) {
        if (gpu_error) *gpu_error = gpu_dll_problem();
    } else if (use_gpu) {
        // CUDAのDLLやGPUが1つでも欠けていれば例外になる。その場合はCPUで動かす（エラーにしない）
        try {
            Ort::SessionOptions opts;
            opts.SetLogSeverityLevel(3);
            OrtCUDAProviderOptions cuda{};
            opts.AppendExecutionProvider_CUDA(cuda);
            auto s = std::make_unique<Ort::Session>(ort_env(), wpath.c_str(), opts);
            if (used_gpu) *used_gpu = true;
            return s;
        } catch (const std::exception& e) {
            if (gpu_error) *gpu_error = explain_gpu_error(e.what());
        }
    }
    Ort::SessionOptions opts;
    opts.SetLogSeverityLevel(3);
    return std::make_unique<Ort::Session>(ort_env(), wpath.c_str(), opts);
}

// ---------- 検出 ----------

Detector::Detector(const std::string& model_path, bool use_gpu) {
    sess_ = make_session(model_path, use_gpu, &gpu, &gpu_error);
    Ort::AllocatorWithDefaultOptions alloc;
    inp_ = sess_->GetInputNameAllocated(0, alloc).get();
    out_ = sess_->GetOutputNameAllocated(0, alloc).get();
}

std::vector<Box> Detector::detect(const cv::Mat& gray, double scale) {
    int h = gray.rows, w = gray.cols;
    double s = std::min(scale, DET_MAX_SIDE / std::max(h, w));
    int nw = std::max(32, iround(w * s / 32) * 32);
    int nh = std::max(32, iround(h * s / 32) * 32);
    cv::Mat small;
    cv::resize(gray, small, cv::Size(nw, nh), 0, 0, cv::INTER_AREA);
    const float mean[3] = {0.485f, 0.456f, 0.406f}, stdv[3] = {0.229f, 0.224f, 0.225f};
    std::vector<float> x(static_cast<size_t>(3) * nh * nw);
    for (int c = 0; c < 3; ++c) {
        float* dst = x.data() + static_cast<size_t>(c) * nh * nw;
        for (int yy = 0; yy < nh; ++yy) {
            const uchar* row = small.ptr<uchar>(yy);
            for (int xx = 0; xx < nw; ++xx) dst[static_cast<size_t>(yy) * nw + xx] = (row[xx] / 255.0f - mean[c]) / stdv[c];
        }
    }
    int64_t shape[4] = {1, 3, nh, nw};
    Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    Ort::Value in = Ort::Value::CreateTensor<float>(mem, x.data(), x.size(), shape, 4);
    const char* in_names[] = {inp_.c_str()};
    const char* out_names[] = {out_.c_str()};
    auto outs = sess_->Run(Ort::RunOptions{nullptr}, in_names, &in, 1, out_names, 1);
    cv::Mat prob(nh, nw, CV_32FC1, outs[0].GetTensorMutableData<float>());

    cv::Mat mask = prob > DET_THRESH;      // 0 / 255
    mask = mask / 255;
    cv::dilate(mask, mask, cv::Mat::ones(2, 2, CV_8U));
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(mask, contours, cv::RETR_LIST, cv::CHAIN_APPROX_SIMPLE);
    double sx = static_cast<double>(w) / nw, sy = static_cast<double>(h) / nh;
    std::vector<Box> boxes;
    for (const auto& c : contours) {
        cv::Rect r = cv::boundingRect(c);
        if (r.width < 3 || r.height < 3) continue;
        cv::Mat m = cv::Mat::zeros(r.height, r.width, CV_8U);
        cv::drawContours(m, std::vector<std::vector<cv::Point>>{c}, -1, cv::Scalar(1), -1, cv::LINE_8, cv::noArray(),
                         INT_MAX, cv::Point(-r.x, -r.y));
        double score = cv::mean(prob(r), m)[0];
        if (score < DET_BOX_THRESH) continue;
        double d = (static_cast<double>(r.width) * r.height) * DET_UNCLIP / (2.0 * (r.width + r.height));
        Box b;
        b.x0 = std::max(0, static_cast<int>(std::floor((r.x - d) * sx)));
        b.y0 = std::max(0, static_cast<int>(std::floor((r.y - d) * sy)));
        b.x1 = std::min(w, static_cast<int>(std::ceil((r.x + r.width + d) * sx)));
        b.y1 = std::min(h, static_cast<int>(std::ceil((r.y + r.height + d) * sy)));
        b.score = score;
        boxes.push_back(b);
    }
    return boxes;
}

// ---------- 認識 ----------

Recognizer::Recognizer(const std::string& model_path, bool use_gpu) {
    sess_ = make_session(model_path, use_gpu);
    Ort::AllocatorWithDefaultOptions alloc;
    inp_ = sess_->GetInputNameAllocated(0, alloc).get();
    out_ = sess_->GetOutputNameAllocated(0, alloc).get();
    auto meta = sess_->GetModelMetadata();
    std::string character = meta.LookupCustomMetadataMapAllocated("character", alloc).get();
    chars_.push_back("");                               // 0番はCTCの空白記号
    for (auto& c : split(character, '\n')) chars_.push_back(c);
    chars_.push_back(" ");
    std::map<std::string, int> index;
    for (int i = 0; i < static_cast<int>(chars_.size()); ++i) index[chars_[i]] = i;
    ascii_idx_.push_back(0);
    ascii_chars_.push_back("");
    for (char ch : ASCII_SET) {
        auto it = index.find(std::string(1, ch));
        if (it != index.end()) {
            ascii_idx_.push_back(it->second);
            ascii_chars_.push_back(std::string(1, ch));
        }
    }
}

void Recognizer::recognize(const cv::Mat& gray, std::vector<Token*>& tokens) {
    std::vector<int> order(tokens.size());
    std::iota(order.begin(), order.end(), 0);
    auto ratio = [&](int i) {
        const Token& t = *tokens[i];
        return static_cast<double>(t.x1 - t.x0) / std::max(1, t.y1 - t.y0);
    };
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return ratio(a) < ratio(b); });
    Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    for (size_t s = 0; s < order.size(); s += REC_BATCH) {
        size_t n = std::min<size_t>(REC_BATCH, order.size() - s);
        std::vector<cv::Mat> imgs(n);
        int maxw = 0;
        for (size_t k = 0; k < n; ++k) {
            const Token& t = *tokens[order[s + k]];
            cv::Mat crop = gray(cv::Rect(t.x0, t.y0, t.x1 - t.x0, t.y1 - t.y0));
            int nw = static_cast<int>(std::min<double>(REC_MAX_WIDTH,
                         std::max<double>(REC_HEIGHT / 2, round_even(static_cast<double>(crop.cols) * REC_HEIGHT / crop.rows))));
            cv::Mat rs;
            cv::resize(crop, rs, cv::Size(nw, REC_HEIGHT), 0, 0, cv::INTER_LINEAR);
            cv::Mat f(REC_HEIGHT, nw, CV_32FC1);
            for (int yy = 0; yy < REC_HEIGHT; ++yy) {
                const uchar* src = rs.ptr<uchar>(yy);
                float* dst = f.ptr<float>(yy);
                for (int xx = 0; xx < nw; ++xx) dst[xx] = (src[xx] / 255.0f - 0.5f) / 0.5f;
            }
            imgs[k] = f;
            maxw = std::max(maxw, nw);
        }
        std::vector<float> batch(n * 3 * REC_HEIGHT * maxw, 1.0f);      // 余白は白
        for (size_t k = 0; k < n; ++k)
            for (int c = 0; c < 3; ++c)
                for (int yy = 0; yy < REC_HEIGHT; ++yy)
                    std::copy_n(imgs[k].ptr<float>(yy), imgs[k].cols,
                                batch.data() + ((k * 3 + c) * REC_HEIGHT + yy) * static_cast<size_t>(maxw));
        int64_t shape[4] = {static_cast<int64_t>(n), 3, REC_HEIGHT, maxw};
        Ort::Value in = Ort::Value::CreateTensor<float>(mem, batch.data(), batch.size(), shape, 4);
        const char* in_names[] = {inp_.c_str()};
        const char* out_names[] = {out_.c_str()};
        auto outs = sess_->Run(Ort::RunOptions{nullptr}, in_names, &in, 1, out_names, 1);
        auto oshape = outs[0].GetTensorTypeAndShapeInfo().GetShape();
        int T = static_cast<int>(oshape[1]), C = static_cast<int>(oshape[2]);
        const float* out = outs[0].GetTensorData<float>();
        for (size_t k = 0; k < n; ++k) {
            // 余白部分の出力は使わない
            int steps = std::max(1, static_cast<int>(std::ceil(static_cast<double>(T) * imgs[k].cols / maxw)));
            decode(out + k * static_cast<size_t>(T) * C, steps, C, *tokens[order[s + k]]);
        }
    }
}

void Recognizer::decode(const float* p, int steps, int C, Token& tok) const {
    // 制限なしの貪欲復号
    std::string text;
    std::vector<double> confs;
    int prev = 0;
    for (int t = 0; t < steps; ++t) {
        const float* row = p + static_cast<size_t>(t) * C;
        int i = static_cast<int>(std::max_element(row, row + C) - row);
        if (i != 0 && i != prev) {
            text += chars_[i];
            confs.push_back(row[i]);
        }
        prev = i;
    }
    tok.text = text;
    tok.conf = confs.empty() ? 0.0 : std::accumulate(confs.begin(), confs.end(), 0.0) / confs.size();

    // 英数字・記号に制限した復号。各文字の上位3候補を残す（検算での桁の入れ替えに使う）
    int A = static_cast<int>(ascii_idx_.size());
    std::vector<float> q(A);
    std::string ascii;
    tok.cands.clear();
    prev = 0;
    for (int t = 0; t < steps; ++t) {
        const float* row = p + static_cast<size_t>(t) * C;
        float sum = 0.0f;
        for (int j = 0; j < A; ++j) { q[j] = row[ascii_idx_[j]]; sum += q[j]; }
        float den = std::max(sum, 1e-9f);
        for (int j = 0; j < A; ++j) q[j] /= den;
        int i = static_cast<int>(std::max_element(q.begin(), q.end()) - q.begin());
        if (i != 0 && i != prev) {
            std::vector<int> idx(A);
            std::iota(idx.begin(), idx.end(), 0);
            std::sort(idx.begin(), idx.end(), [&](int a, int b) { return q[a] != q[b] ? q[a] > q[b] : a > b; });
            std::vector<std::pair<std::string, double>> alts;
            for (int k = 0; k < std::min(4, A) && alts.size() < 3; ++k)
                if (idx[k] != 0) alts.emplace_back(ascii_chars_[idx[k]], round_n(q[idx[k]], 3));
            ascii += ascii_chars_[i];
            tok.cands.push_back(std::move(alts));
        }
        prev = i;
    }
    tok.ascii = ascii;
}

// ---------- 線の除去 ----------

void find_rules(const cv::Mat& ink, double dpi, cv::Mat& vert, cv::Mat& horiz) {
    // 文字の縦棒より十分長い連続線だけを罫線とみなす。かすれて途切れた点線は対象外
    int length = std::max(20, iround(dpi * 0.25));
    cv::morphologyEx(ink, vert, cv::MORPH_OPEN, cv::Mat::ones(length, 1, CV_8U));
    cv::morphologyEx(ink, horiz, cv::MORPH_OPEN, cv::Mat::ones(1, length, CV_8U));
}

cv::Mat find_slanted_strokes(const cv::Mat& ink, double dpi) {
    // 少し傾いた細長い縦線（手書きの線など）。数字の列を貫く線が残ると、数字の間の線が「1」と読まれる。
    // 太らせてから縦の連続性を調べ、線の中心を直線で当てはめて、線の太さの分だけを消す
    int length = std::max(20, iround(dpi * 0.25));
    cv::Mat wide, band, lab, stats, cent;
    cv::dilate(ink, wide, cv::Mat::ones(STROKE_BRIDGE, STROKE_TOL, CV_8U));
    cv::morphologyEx(wide, band, cv::MORPH_OPEN, cv::Mat::ones(length, 1, CV_8U));
    int n = cv::connectedComponentsWithStats(band, lab, stats, cent, 8, CV_32S);
    cv::Mat mask = cv::Mat::zeros(ink.size(), CV_8U);
    for (int i = 1; i < n; ++i) {
        int x = stats.at<int>(i, cv::CC_STAT_LEFT), y = stats.at<int>(i, cv::CC_STAT_TOP);
        int w = stats.at<int>(i, cv::CC_STAT_WIDTH), h = stats.at<int>(i, cv::CC_STAT_HEIGHT);
        if (h < length || w > 8 * STROKE_TOL) continue;
        std::vector<double> cnt(h, 0.0), csum(h, 0.0);
        for (int r = 0; r < h; ++r) {
            const uchar* ip = ink.ptr<uchar>(y + r) + x;
            const int* lp = lab.ptr<int>(y + r) + x;
            for (int c = 0; c < w; ++c)
                if (ip[c] && lp[c] == i) { cnt[r] += 1; csum[r] += c; }
        }
        std::vector<double> ys, centers, tcnt;
        for (int r = 0; r < h; ++r)
            if (cnt[r] > 0 && cnt[r] <= STROKE_MAX_W) {
                ys.push_back(r);
                centers.push_back(csum[r] / cnt[r]);
                tcnt.push_back(cnt[r]);
            }
        if (ys.size() < 0.5 * h) continue;          // 細い線ではない（塗りつぶしや太い文字）
        // 1次式の最小二乗
        double m = static_cast<double>(ys.size());
        double my = std::accumulate(ys.begin(), ys.end(), 0.0) / m;
        double mc = std::accumulate(centers.begin(), centers.end(), 0.0) / m;
        double sxx = 0, sxy = 0;
        for (size_t k = 0; k < ys.size(); ++k) { sxx += (ys[k] - my) * (ys[k] - my); sxy += (ys[k] - my) * (centers[k] - mc); }
        double a = sxx > 0 ? sxy / sxx : 0.0, b = mc - a * my;
        std::vector<double> res(ys.size());
        for (size_t k = 0; k < ys.size(); ++k) res[k] = std::abs(centers[k] - (a * ys[k] + b));
        if (median(res) > 2.0) continue;            // 直線に乗らない
        double wl = median(tcnt);
        for (int r = 0; r < h; ++r) {
            double c = a * r + b;
            int lo = iround(c - wl / 2 - 1), hi = iround(c + wl / 2 + 1);
            uchar* mp = mask.ptr<uchar>(y + r) + x;
            for (int cc = std::max(0, lo); cc <= std::min(w - 1, hi); ++cc) mp[cc] = 1;
        }
    }
    return mask;
}

// ---------- 帳票の刷りと印字の分離、枠の検出 ----------

namespace {
const int FORM_LO = 128, FORM_HI = 230;   // 帳票の刷り（淡い色）とみなす濃さの範囲
const double FORM_RATIO = 0.04;           // その濃さの画素がこの割合を超えたら帳票のページ
const int DATA_CORE = 105;                // 印字の芯とみなす濃さ
const int DATA_EDGE = 185;                // 印字の縁として残す濃さの上限
const int FORM_INK = 200;                 // 濃淡を強めた帳票の画像で、線・文字とみなす濃さ
const int FRAME_INK_FORM = 215;           // 帳票のページで罫線を探すときの濃さ
}  // namespace

bool is_form_page(const cv::Mat& gray) {
    int hist[256] = {0};
    for (int y = 0; y < gray.rows; ++y) {
        const uchar* p = gray.ptr<uchar>(y);
        for (int x = 0; x < gray.cols; ++x) hist[p[x]]++;
    }
    long long n = 0;
    for (int v = FORM_LO; v < FORM_HI; ++v) n += hist[v];
    return n > FORM_RATIO * gray.total();
}

void split_layers(const cv::Mat& gray, cv::Mat& data, cv::Mat& form) {
    // 印字は濃く、帳票の刷りは淡い。濃い芯とそのすぐ隣の画素だけを印字とする
    cv::Mat core = gray < DATA_CORE, near, m, wide;
    cv::dilate(core, near, cv::Mat::ones(3, 3, CV_8U));
    m = near & (gray < DATA_EDGE);
    data = cv::Mat(gray.size(), CV_8U, cv::Scalar(255));
    gray.copyTo(data, m);
    cv::dilate(m, wide, cv::Mat::ones(3, 3, CV_8U));
    cv::Mat rest = gray.clone();
    rest.setTo(255, wide);
    // 淡い文字を読みやすくするため、濃淡を広げる
    rest.convertTo(form, CV_8U, 255.0 / (235 - 110), -110 * 255.0 / (235 - 110));
}

cv::Mat work_image(const cv::Mat& gray) {
    if (!is_form_page(gray)) return gray;
    cv::Mat data, form;
    split_layers(gray, data, form);
    return data;
}

std::vector<Frame> find_frames(const cv::Mat& gray, double dpi) {
    const bool form_page = is_form_page(gray);
    cv::Mat ink = (gray < (form_page ? FRAME_INK_FORM : 128)) / 255;
    int length = std::max(20, iround(dpi * 0.3));
    cv::Mat vert, horiz, all, lab, stats, cent;
    cv::morphologyEx(ink, vert, cv::MORPH_OPEN, cv::Mat::ones(length, 1, CV_8U));
    cv::morphologyEx(ink, horiz, cv::MORPH_OPEN, cv::Mat::ones(1, length, CV_8U));
    // 線の小さな切れ目をつないでから、つながった線のまとまりを1つの枠とする
    int k = std::max(3, iround(dpi * 0.03)) | 1;
    cv::dilate(vert | horiz, all, cv::Mat::ones(k, k, CV_8U));
    int n = cv::connectedComponentsWithStats(all, lab, stats, cent, 8, CV_32S);
    std::vector<Frame> frames(n);
    std::vector<char> keep(n, 0);
    struct VLine { int x, top; };
    std::vector<std::vector<VLine>> vlines(n);
    for (int i = 1; i < n; ++i) {
        Frame& f = frames[i];
        f.x0 = stats.at<int>(i, cv::CC_STAT_LEFT);
        f.y0 = stats.at<int>(i, cv::CC_STAT_TOP);
        f.x1 = f.x0 + stats.at<int>(i, cv::CC_STAT_WIDTH);
        f.y1 = f.y0 + stats.at<int>(i, cv::CC_STAT_HEIGHT);
        keep[i] = f.x1 - f.x0 >= dpi * 0.8 && f.y1 - f.y0 >= dpi * 0.25;
    }
    // 線を1本ずつ取り出し、属する枠に入れる
    for (int dir = 0; dir < 2; ++dir) {
        cv::Mat l2, s2, c2;
        int m = cv::connectedComponentsWithStats(dir == 0 ? horiz : vert, l2, s2, c2, 8, CV_32S);
        for (int j = 1; j < m; ++j) {
            int x = s2.at<int>(j, cv::CC_STAT_LEFT), y = s2.at<int>(j, cv::CC_STAT_TOP);
            int w = s2.at<int>(j, cv::CC_STAT_WIDTH), h = s2.at<int>(j, cv::CC_STAT_HEIGHT);
            int id = lab.at<int>(y + h / 2, x + w / 2);
            if (id <= 0 || !keep[id]) continue;
            Frame& f = frames[id];
            if (dir == 0 && w >= 0.6 * (f.x1 - f.x0)) f.hy.push_back(y + h / 2);
            if (dir == 1 && h >= 0.5 * (f.y1 - f.y0)) {
                f.vx.push_back(x + w / 2);
                vlines[id].push_back({x + w / 2, y});
            }
        }
    }
    auto uniq = [&](std::vector<int>& v) {
        std::sort(v.begin(), v.end());
        std::vector<int> out;
        int tol = std::max(3, iround(dpi * 0.02));
        for (int a : v) if (out.empty() || a - out.back() > tol) out.push_back(a);
        v = out;
    };
    const double page = static_cast<double>(gray.rows) * gray.cols;
    std::vector<Frame> out;
    for (int i = 1; i < n; ++i) {
        if (!keep[i]) continue;
        Frame& f = frames[i];
        uniq(f.hy);
        uniq(f.vx);
        if (form_page) {
            // 帳票には、列を区切る線のほかに、桁ごとの細い線がある。桁の線は見出しの下から始まるので、
            // 枠の上端から始まる線と、桁の線より上から始まる線だけを列の区切りとする
            int bin = std::max(2, iround(dpi * 0.04));
            std::map<int, int> cnt;
            for (const auto& v : vlines[i]) if (v.top > f.y0 + dpi * 0.15) cnt[v.top / bin]++;
            int mode = -1, mn = 0;
            for (auto [b, c] : cnt) if (c > mn) { mode = b; mn = c; }
            for (const auto& v : vlines[i])
                if (v.top <= f.y0 + dpi * 0.15 || (mode >= 0 && v.top < mode * bin - bin)) f.sep.push_back(v.x);
            uniq(f.sep);
        }
        // 表: 横罫線が狭い間隔（約11mm以下）で3本以上並び、縦罫線も3本以上ある
        if (f.hy.size() >= 3 && f.vx.size() >= 3) {
            std::vector<double> d;
            for (size_t a = 0; a + 1 < f.hy.size(); ++a) d.push_back(f.hy[a + 1] - f.hy[a]);
            f.table = median(d) <= dpi * 0.45;
        }
        // 横罫線のない表（縦罫線だけで列を区切り、行は詰めて書く。図面の中の成果表に多い）
        if (!f.table && f.vx.size() >= 5 && f.hy.size() <= 2) f.table = true;
        // 図面の外枠のような大きな枠は、表でなければ枠として扱わない
        double area = static_cast<double>(f.x1 - f.x0) * (f.y1 - f.y0);
        if (!f.table && area > 0.25 * page) continue;
        out.push_back(std::move(f));
    }
    std::sort(out.begin(), out.end(), [](const Frame& a, const Frame& b) { return a.y0 != b.y0 ? a.y0 < b.y0 : a.x0 < b.x0; });
    return out;
}

void clean_page(const cv::Mat& gray, double dpi, cv::Mat& clean, cv::Mat& ink, cv::Mat& vert, int ink_below) {
    ink = (gray < ink_below) / 255;
    cv::Mat horiz, rules, strokes;
    find_rules(ink, dpi, vert, horiz);
    cv::dilate(vert | horiz, rules, cv::Mat::ones(3, 3, CV_8U));
    clean = gray.clone();
    clean.setTo(255, rules > 0);
    ink.setTo(0, rules > 0);
    strokes = find_slanted_strokes(ink, dpi);
    clean.setTo(255, strokes > 0);
    ink.setTo(0, strokes > 0);
}

std::vector<Box> split_box(const cv::Mat& ink, const Box& box, const cv::Mat* vert, double split_gap) {
    // 検出領域を、広い空白のところで左右に分ける。各片は文字の外接矩形に詰める。
    // 1文字ぶんの空きでは分けない。かすれて文字が1つ消えた場合に数値を割らないため
    int x0 = box.x0, y0 = box.y0, x1 = box.x1, y1 = box.y1;
    int bw = x1 - x0, bh = y1 - y0;
    if (bw <= 0 || bh <= 0) return {};
    std::vector<double> rs(bh, 0.0);
    double total = 0;
    for (int r = 0; r < bh; ++r) {
        const uchar* p = ink.ptr<uchar>(y0 + r) + x0;
        int sum = 0;
        for (int c = 0; c < bw; ++c) sum += p[c];
        rs[r] = sum;
        total += sum;
    }
    if (total == 0) return {};
    // 文字の高さ: 行方向の黒画素分布の主要部分（上下の飛び点を除く）
    std::vector<double> cum(bh);
    double acc = 0;
    for (int r = 0; r < bh; ++r) { acc += rs[r]; cum[r] = acc / total; }
    int top = static_cast<int>(std::lower_bound(cum.begin(), cum.end(), 0.03) - cum.begin());
    int bot = static_cast<int>(std::lower_bound(cum.begin(), cum.end(), 0.97) - cum.begin()) + 1;
    int gh = std::max(4, bot - top);
    std::vector<int> xs;
    for (int c = 0; c < bw; ++c) {
        bool any = false;
        for (int r = top; r < std::min(bot, bh) && !any; ++r) any = ink.at<uchar>(y0 + r, x0 + c) != 0;
        if (any) xs.push_back(c);
    }
    if (xs.empty()) return {};
    double gap_min = split_gap * gh;
    // 縦罫線が領域を貫いている位置では、空白の幅によらず必ず分ける
    std::vector<int> rule_before;
    if (vert) {
        rule_before.assign(bw + 1, 0);
        for (int c = 0; c < bw; ++c) {
            int sum = 0;
            for (int r = 0; r < bh; ++r) sum += vert->at<uchar>(y0 + r, x0 + c);
            rule_before[c + 1] = rule_before[c] + (sum >= 0.7 * bh ? 1 : 0);
        }
    }
    std::vector<std::pair<int, int>> pieces;
    int start = xs[0], prev = xs[0];
    for (size_t k = 1; k < xs.size(); ++k) {
        int x = xs[k];
        bool crossed = vert && rule_before[x] - rule_before[prev] > 0;
        if (x - prev > gap_min || (crossed && x - prev > 1)) {
            pieces.emplace_back(start, prev + 1);
            start = x;
        }
        prev = x;
    }
    pieces.emplace_back(start, prev + 1);
    int pad = iround(PAD * gh);
    std::vector<Box> out;
    for (auto [a, b] : pieces) {
        if (b - a < 2) continue;
        out.push_back({std::max(0, x0 + a - pad), std::max(0, y0 + top - pad),
                       std::min(ink.cols, x0 + b + pad), std::min(ink.rows, y0 + bot + pad), box.score});
    }
    return out;
}

std::vector<Box> split_tall(const cv::Mat& ink, const Box& box, double gh_ref) {
    // 縦に並んだ複数行が1つの領域になっているとき、行ごとに分ける。
    // 点番号のような1文字だけの列は、検出器が縦書きの1行とみなしてまとめてしまう
    int x0 = box.x0, y0 = box.y0, bw = box.x1 - box.x0, bh = box.y1 - box.y0;
    std::vector<int> ys;
    for (int r = 0; r < bh; ++r) {
        const uchar* p = ink.ptr<uchar>(y0 + r) + x0;
        for (int c = 0; c < bw; ++c)
            if (p[c]) { ys.push_back(r); break; }
    }
    if (ys.empty()) return {box};
    double gap_min = std::max(3.0, 0.2 * gh_ref);
    std::vector<std::pair<int, int>> segs;
    int start = ys[0], prev = ys[0];
    for (size_t k = 1; k < ys.size(); ++k) {
        if (ys[k] - prev > gap_min) { segs.emplace_back(start, prev + 1); start = ys[k]; }
        prev = ys[k];
    }
    segs.emplace_back(start, prev + 1);
    std::vector<std::pair<int, int>> keep;
    for (auto s : segs) if (s.second - s.first >= 0.4 * gh_ref) keep.push_back(s);
    if (keep.size() < 2) return {box};
    std::vector<Box> out;
    for (auto [a, b] : keep) {
        int first = -1, last = -1;
        for (int c = 0; c < bw; ++c) {
            bool any = false;
            for (int r = a; r < b && !any; ++r) any = ink.at<uchar>(y0 + r, x0 + c) != 0;
            if (any) { if (first < 0) first = c; last = c; }
        }
        int pad = iround(PAD * (b - a));
        out.push_back({std::max(0, x0 + first - pad), std::max(0, y0 + a - pad),
                       std::min(ink.cols, x0 + last + 1 + pad), std::min(ink.rows, y0 + b + pad), box.score});
    }
    return out;
}

// ---------- 全体 ----------

OcrEngine::OcrEngine(const std::string& det_path, const std::string& rec_path, bool use_gpu)
    : det_(det_path, use_gpu), rec_(rec_path, use_gpu) {}

std::vector<Token> OcrEngine::run(const cv::Mat& gray, double dpi, cv::Mat* clean_out) {
    if (!is_form_page(gray)) return run_one(gray, dpi, 128, clean_out);
    // 淡い色で刷られた帳票: 濃い印字と帳票の刷りを分けて、別々に読む。
    // 重ねたまま読むと、罫線やあらかじめ刷られた小数点が数字に混ざる（486.220 が 486..220 になる）
    cv::Mat data, form;
    split_layers(gray, data, form);
    // 列を区切る線をまたぐ領域は、空白が狭くても分ける（印字の画像には線が残っていない）
    cv::Mat vsep = cv::Mat::zeros(gray.size(), CV_8U);
    for (const Frame& f : find_frames(gray, dpi))
        for (int x : f.sep)
            vsep(cv::Rect(std::max(0, x - 2), f.y0, std::min(5, gray.cols - std::max(0, x - 2)), f.y1 - f.y0)).setTo(1);
    std::vector<Token> out = run_one(data, dpi, 128, clean_out, &vsep, SPLIT_GAP_FORM);
    for (Token& t : run_one(form, dpi, FORM_INK, nullptr)) {
        t.form = true;
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<Token> OcrEngine::run_one(const cv::Mat& gray, double dpi, int ink_below, cv::Mat* clean_out,
                                      const cv::Mat* extra_vert, double split_gap) {
    // 帳票の文字高さは約2.5mm。検出器に入れるときに DET_TEXT_HEIGHT 画素程度になる倍率にする
    double text_h = dpi * 2.5 / 25.4;
    double scale = std::min(1.0, DET_TEXT_HEIGHT / text_h);
    cv::Mat clean, ink, vert;
    clean_page(gray, dpi, clean, ink, vert, ink_below);
    if (extra_vert) vert |= *extra_vert;
    std::vector<Box> pieces;
    for (const Box& b : det_.detect(clean, scale))
        for (const Box& pc : split_box(ink, b, &vert, split_gap)) pieces.push_back(pc);
    // 文字高さの中央値より明らかに背の高い領域は、縦に並んだ複数行の可能性がある
    std::vector<Token> tokens;
    if (!pieces.empty()) {
        std::vector<double> ghs;
        for (const Box& pc : pieces) ghs.push_back((pc.y1 - pc.y0) / (1 + 2 * PAD));
        std::sort(ghs.begin(), ghs.end());
        double gh_ref = ghs[ghs.size() / 2];
        for (const Box& pc : pieces) {
            double gh = (pc.y1 - pc.y0) / (1 + 2 * PAD);
            std::vector<Box> parts = gh > 1.8 * gh_ref ? split_tall(ink, pc, gh_ref) : std::vector<Box>{pc};
            for (const Box& p : parts) {
                Token t;
                t.x0 = p.x0; t.y0 = p.y0; t.x1 = p.x1; t.y1 = p.y1; t.det = pc.score;
                tokens.push_back(t);
            }
        }
    }
    std::vector<Token*> ptrs;
    for (auto& t : tokens) ptrs.push_back(&t);
    rec_.recognize(clean, ptrs);
    std::vector<Token> out;
    for (auto& t : tokens)
        if (!t.text.empty() || !t.ascii.empty()) out.push_back(std::move(t));
    if (clean_out) *clean_out = clean;
    return out;
}

}  // namespace sokuryo
