// 数値列の専用認識器の学習ツール（設計書 6.4、9.5）。試作 proto/tools/train_num.py に対応する。
//
//   sokuryo_trainer --data <学習データのフォルダ> [--data <もう1つ> ...] --out <出力フォルダ> --template <元にするONNX>
//                   [--base <出発点の重み.ckpt>] [--epochs N] [--lr 最大学習率] [--device auto|cpu|cuda]
//                   [--eval-only] [--seed N]
//
// 学習データ: <フォルダ> 以下の labels.jsonl（1行1セル: id, label, split）と、同じ場所の img/<id>.png。
//             フォルダの中に資料ごとのフォルダがいくつあってもよい。
// 出力:       model.onnx（推論用）、model.ckpt（次の学習の出発点）、result.json（評価結果）
// 進み具合:   標準出力に1行1件のJSONで出す（画面が読む）。
//
// 学習した重みは、元のONNXの重みの部分だけを書き換えて保存する。推論はこれまでどおり ONNX Runtime で行う。
// 学習前の重み（--base）と学習後の重みを、取り分けてある評価用のセルで比べる。差し替えるかどうかは呼び出し側が決める。
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <torch/torch.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

const std::string CHARS = "0123456789.-";
const int HEIGHT = 32;
const int STRIDE = 4;       // 横方向の縮小率（入力4画素が出力1コマ）
const int BATCH = 64;
const double BN_EPS = 1e-5;

std::string to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("ファイルを開けない: " + to_utf8(p.wstring()));
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void write_file(const fs::path& p, const std::string& data) {
    std::ofstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("ファイルに書けない: " + to_utf8(p.wstring()));
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
}

void emit(const json& j) {
    std::printf("%s\n", j.dump(-1, ' ', true).c_str());
    std::fflush(stdout);
}

// ---------------- 学習データ ----------------

struct Sample {
    std::string id, label;
    cv::Mat img;            // 濃淡画像（地が白）
    bool test = false;
    std::vector<int64_t> target;
};

bool known_chars(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return CHARS.find(c) != std::string::npos; });
}

void load_dir(const fs::path& dir, std::vector<Sample>& out) {
    std::istringstream lines(read_file(dir / "labels.jsonl"));
    std::string line;
    const std::string prefix = to_utf8(dir.filename().wstring()) + "/";
    while (std::getline(lines, line)) {
        if (line.find('{') == std::string::npos) continue;
        json j = json::parse(line);
        Sample s;
        s.id = j.at("id").get<std::string>();
        s.label = j.at("label").get<std::string>();
        s.test = j.value("split", std::string("train")) == "test";
        if (!known_chars(s.label)) continue;
        std::string bytes;
        try {
            bytes = read_file(dir / "img" / fs::u8path(s.id + ".png"));
        } catch (const std::exception&) {
            continue;
        }
        s.img = cv::imdecode(cv::Mat(1, static_cast<int>(bytes.size()), CV_8UC1, bytes.data()), cv::IMREAD_GRAYSCALE);
        if (s.img.empty() || s.img.rows < 4 || s.img.cols < 4) continue;
        for (char c : s.label) s.target.push_back(static_cast<int64_t>(CHARS.find(c)) + 1);
        s.id = prefix + s.id;
        out.push_back(std::move(s));
    }
}

std::vector<Sample> load_data(const fs::path& root, std::vector<Sample> out = {}) {
    std::vector<fs::path> dirs;
    if (fs::exists(root / "labels.jsonl")) dirs.push_back(root);
    for (const auto& e : fs::recursive_directory_iterator(root))
        if (e.is_directory() && fs::exists(e.path() / "labels.jsonl")) dirs.push_back(e.path());
    std::sort(dirs.begin(), dirs.end());
    for (const auto& d : dirs) load_dir(d, out);
    return out;
}

// 高さをそろえ、インクを1・地を0にする。コアの numrec.cpp と同じ処理にしておくこと
cv::Mat prep(const cv::Mat& img) {
    int nw = std::max(HEIGHT / 2, static_cast<int>(std::lround(static_cast<double>(img.cols) * HEIGHT / img.rows)));
    cv::Mat rs, f;
    cv::resize(img, rs, cv::Size(nw, HEIGHT), 0, 0, cv::INTER_AREA);
    rs.convertTo(f, CV_32FC1, -1.0 / 255.0, 1.0);
    return f;
}

struct Rng {
    std::mt19937 g;
    explicit Rng(unsigned seed) : g(seed) {}
    double uni(double a, double b) { return std::uniform_real_distribution<double>(a, b)(g); }
    double rnd() { return uni(0.0, 1.0); }
    int randint(int a, int b) { return std::uniform_int_distribution<int>(a, b)(g); }     // 両端を含む
};

// 原稿の劣化を模擬する。入力・出力とも 0-255 の濃淡画像（地が白）
cv::Mat augment(const cv::Mat& src, Rng& r) {
    int h = src.rows, w = src.cols;
    // 伸縮・傾き・ずれ
    double sx = r.uni(0.9, 1.1), sy = r.uni(0.9, 1.1), sh = r.uni(-0.12, 0.12), ang = r.uni(-1.5, 1.5) * CV_PI / 180.0;
    cv::Mat m = cv::Mat::zeros(2, 3, CV_64FC1);
    m.at<double>(0, 0) = sx * std::cos(ang);
    m.at<double>(0, 1) = sh - std::sin(ang);
    m.at<double>(1, 0) = std::sin(ang);
    m.at<double>(1, 1) = sy * std::cos(ang);
    int nw = static_cast<int>(w * sx + std::abs(sh) * h + 4), nh = static_cast<int>(h * sy + 4);
    m.at<double>(0, 2) = (nw - (m.at<double>(0, 0) * w + m.at<double>(0, 1) * h)) / 2 + r.uni(-2, 2);
    m.at<double>(1, 2) = (nh - (m.at<double>(1, 0) * w + m.at<double>(1, 1) * h)) / 2 + r.uni(-2, 2);
    cv::Mat img;
    cv::warpAffine(src, img, m, cv::Size(nw, nh), cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar(255));
    // 線の太り・やせ
    double t = r.rnd();
    cv::Mat k2 = cv::Mat::ones(2, 2, CV_8UC1);
    if (t < 0.25) cv::erode(img, img, k2);            // 白地なので erode で線が太る
    else if (t < 0.5) cv::dilate(img, img, k2);
    // かすれ: インクの画素をまばらに消す。まとまって消える場合も入れる
    cv::RNG cr(static_cast<uint64_t>(r.g()));
    cv::Mat noise(img.size(), CV_32FC1);
    if (r.rnd() < 0.6) {
        cr.fill(noise, cv::RNG::UNIFORM, 0.0, 1.0);
        img.setTo(255, noise < r.uni(0.02, 0.25));
    }
    if (r.rnd() < 0.3) {
        int n = r.randint(1, 3);
        for (int i = 0; i < n; ++i)
            cv::circle(img, cv::Point(r.randint(0, img.cols - 1), r.randint(0, img.rows - 1)), r.randint(2, 5), cv::Scalar(255), -1);
    }
    // 地の汚れ（点と横線）
    if (r.rnd() < 0.4) {
        cr.fill(noise, cv::RNG::UNIFORM, 0.0, 1.0);
        img.setTo(0, noise < r.uni(0.001, 0.01));
    }
    if (r.rnd() < 0.15) {
        int y = r.randint(0, img.rows - 1), x0 = r.randint(0, img.cols - 1), x1 = std::min(img.cols, x0 + r.randint(5, 40));
        img.row(y).colRange(x0, x1).setTo(0);
    }
    if (r.rnd() < 0.3) cv::GaussianBlur(img, img, cv::Size(3, 3), r.uni(0.3, 0.9));
    return img;
}

// 画像を幅の最大に合わせて並べる。lens は各画像の出力コマ数
torch::Tensor collate(const std::vector<cv::Mat>& ims, std::vector<int64_t>& lens) {
    int maxw = 0;
    for (const auto& im : ims) maxw = std::max(maxw, im.cols);
    maxw = (maxw + STRIDE - 1) / STRIDE * STRIDE;
    torch::Tensor x = torch::zeros({static_cast<int64_t>(ims.size()), 1, HEIGHT, maxw});
    float* p = x.data_ptr<float>();
    lens.clear();
    for (size_t k = 0; k < ims.size(); ++k) {
        for (int y = 0; y < HEIGHT; ++y)
            std::copy_n(ims[k].ptr<float>(y), ims[k].cols, p + (k * HEIGHT + y) * static_cast<size_t>(maxw));
        lens.push_back(std::max(1, ims[k].cols / STRIDE));
    }
    return x;
}

// ---------------- モデル ----------------

// 畳み込みだけの小型CTCモデル。前後の文字から推測する層（LSTMや注意機構）は持たない（設計書 6.2）
struct NetImpl : torch::nn::Module {
    std::vector<torch::nn::Conv2d> conv;
    std::vector<torch::nn::BatchNorm2d> bn;
    torch::nn::Conv1d h0{nullptr}, h3{nullptr};
    torch::nn::Dropout drop{nullptr};

    explicit NetImpl(int n_out) {
        const int ch[9] = {1, 32, 32, 64, 64, 128, 128, 160, 160};
        for (int i = 0; i < 8; ++i) {
            conv.push_back(register_module("conv" + std::to_string(i),
                torch::nn::Conv2d(torch::nn::Conv2dOptions(ch[i], ch[i + 1], 3).padding(1).bias(false))));
            bn.push_back(register_module("bn" + std::to_string(i), torch::nn::BatchNorm2d(ch[i + 1])));
        }
        conv.push_back(register_module("conv8",
            torch::nn::Conv2d(torch::nn::Conv2dOptions(160, 192, {2, 3}).padding({0, 1}).bias(false))));
        bn.push_back(register_module("bn8", torch::nn::BatchNorm2d(192)));
        h0 = register_module("h0", torch::nn::Conv1d(torch::nn::Conv1dOptions(192, 192, 3).padding(1)));
        h3 = register_module("h3", torch::nn::Conv1d(torch::nn::Conv1dOptions(192, n_out, 1)));
        drop = register_module("drop", torch::nn::Dropout(0.2));
    }

    torch::Tensor forward(torch::Tensor x) {           // x: (N, 1, 32, W)
        for (int b = 0; b < 4; ++b) {
            x = torch::relu(bn[2 * b]->forward(conv[2 * b]->forward(x)));
            x = torch::relu(bn[2 * b + 1]->forward(conv[2 * b + 1]->forward(x)));
            x = b < 2 ? torch::max_pool2d(x, {2, 2}) : torch::max_pool2d(x, {2, 1});
        }
        x = torch::relu(bn[8]->forward(conv[8]->forward(x))).squeeze(2);      // (N, C, W/4)
        x = h3->forward(drop->forward(torch::relu(h0->forward(x))));
        return x.permute({0, 2, 1});                   // (N, W/4, クラス数)。0番がCTCの空白
    }

    // 重みの名前は試作（PyTorchの state_dict）と同じにしてある
    std::vector<std::pair<std::string, torch::Tensor>> named() {
        std::vector<std::pair<std::string, torch::Tensor>> v;
        for (int i = 0; i < 9; ++i) {
            std::string c = i < 8 ? "features." + std::to_string(i / 2) + "." + std::to_string(i % 2 ? 3 : 0) : std::string("features.4");
            std::string b = i < 8 ? "features." + std::to_string(i / 2) + "." + std::to_string(i % 2 ? 4 : 1) : std::string("features.5");
            v.push_back({c + ".weight", conv[i]->weight});
            v.push_back({b + ".weight", bn[i]->weight});
            v.push_back({b + ".bias", bn[i]->bias});
            v.push_back({b + ".running_mean", bn[i]->running_mean});
            v.push_back({b + ".running_var", bn[i]->running_var});
        }
        v.push_back({"head.0.weight", h0->weight});
        v.push_back({"head.0.bias", h0->bias});
        v.push_back({"head.3.weight", h3->weight});
        v.push_back({"head.3.bias", h3->bias});
        return v;
    }
};
TORCH_MODULE(Net);

// 重みのファイル（proto/tools/export_ckpt.py と同じ形式）
const char CKPT_MAGIC[] = "SKCK1\n";

void save_ckpt(Net& net, const fs::path& path) {
    std::string out(CKPT_MAGIC, 6);
    auto put = [&](const void* p, size_t n) { out.append(static_cast<const char*>(p), n); };
    for (auto& [name, t] : net->named()) {
        torch::Tensor c = t.detach().to(torch::kCPU, torch::kFloat32).contiguous();
        uint32_t nl = static_cast<uint32_t>(name.size()), nd = static_cast<uint32_t>(c.dim());
        put(&nl, 4); put(name.data(), nl); put(&nd, 4);
        for (int64_t d : c.sizes()) put(&d, 8);
        put(c.data_ptr<float>(), static_cast<size_t>(c.numel()) * 4);
    }
    write_file(path, out);
}

void load_ckpt(Net& net, const fs::path& path) {
    std::string buf = read_file(path);
    if (buf.size() < 6 || buf.compare(0, 6, CKPT_MAGIC, 6) != 0) throw std::runtime_error("重みのファイルの形式が違う");
    std::map<std::string, std::pair<std::vector<int64_t>, const float*>> items;
    size_t pos = 6;
    auto need = [&](size_t n) { if (pos + n > buf.size()) throw std::runtime_error("重みのファイルが途中で切れている"); };
    while (pos < buf.size()) {
        uint32_t nl, nd;
        need(4); std::memcpy(&nl, buf.data() + pos, 4); pos += 4;
        need(nl); std::string name = buf.substr(pos, nl); pos += nl;
        need(4); std::memcpy(&nd, buf.data() + pos, 4); pos += 4;
        std::vector<int64_t> dims(nd);
        need(8ull * nd); std::memcpy(dims.data(), buf.data() + pos, 8ull * nd); pos += 8ull * nd;
        size_t n = 1;
        for (int64_t d : dims) n *= static_cast<size_t>(d);
        need(n * 4);
        items[name] = {dims, reinterpret_cast<const float*>(buf.data() + pos)};
        pos += n * 4;
    }
    torch::NoGradGuard ng;
    for (auto& [name, t] : net->named()) {
        auto it = items.find(name);
        if (it == items.end()) throw std::runtime_error("重みがない: " + name);
        if (it->second.first != std::vector<int64_t>(t.sizes().begin(), t.sizes().end())) throw std::runtime_error("重みの形が違う: " + name);
        torch::Tensor src = torch::from_blob(const_cast<float*>(it->second.second), it->second.first, torch::kFloat32).clone();
        t.copy_(src);
    }
}

// ---------------- ONNXへの書き込み ----------------
// ONNXはprotobufの形式。元のファイルを項目の並びに分解し、重み（initializer）の中身だけを入れ替えて書き戻す。
// 使う項目番号: ModelProto.graph=7 / GraphProto.node=1, initializer=5 / NodeProto.input=1, op_type=4 / TensorProto.name=8, raw_data=9

struct Field { uint32_t no; int wt; std::string data; };       // wt=2 は中身、それ以外は符号化済みの値

uint64_t read_varint(const std::string& s, size_t& pos) {
    uint64_t v = 0;
    for (int shift = 0; pos < s.size(); shift += 7) {
        uint8_t b = static_cast<uint8_t>(s[pos++]);
        v |= static_cast<uint64_t>(b & 0x7F) << shift;
        if (!(b & 0x80)) return v;
    }
    throw std::runtime_error("ONNXを読めない（可変長の数が途中で切れている）");
}

void put_varint(std::string& out, uint64_t v) {
    while (v >= 0x80) { out.push_back(static_cast<char>(v | 0x80)); v >>= 7; }
    out.push_back(static_cast<char>(v));
}

std::vector<Field> pb_parse(const std::string& s) {
    std::vector<Field> fields;
    size_t pos = 0;
    while (pos < s.size()) {
        uint64_t tag = read_varint(s, pos);
        Field f{static_cast<uint32_t>(tag >> 3), static_cast<int>(tag & 7), {}};
        size_t start = pos, n = 0;
        if (f.wt == 0) { read_varint(s, pos); n = pos - start; }
        else if (f.wt == 1) n = 8;
        else if (f.wt == 5) n = 4;
        else if (f.wt == 2) { n = static_cast<size_t>(read_varint(s, pos)); start = pos; }
        else throw std::runtime_error("ONNXを読めない（知らない項目の形式）");
        if (start + n > s.size()) throw std::runtime_error("ONNXを読めない（項目が途中で切れている）");
        f.data = s.substr(start, n);
        pos = start + n;
        fields.push_back(std::move(f));
    }
    return fields;
}

std::string pb_write(const std::vector<Field>& fields) {
    std::string out;
    for (const auto& f : fields) {
        put_varint(out, (static_cast<uint64_t>(f.no) << 3) | static_cast<uint64_t>(f.wt));
        if (f.wt == 2) put_varint(out, f.data.size());
        out += f.data;
    }
    return out;
}

std::string floats(const torch::Tensor& t) {
    torch::Tensor c = t.detach().to(torch::kCPU, torch::kFloat32).contiguous();
    return std::string(reinterpret_cast<const char*>(c.data_ptr<float>()), static_cast<size_t>(c.numel()) * 4);
}

// 元のONNXは、書き出すときに正規化層が畳み込みにたたみ込まれている。同じ計算で重みを作る
void write_onnx(Net& net, const fs::path& tmpl, const fs::path& out) {
    std::vector<Field> model = pb_parse(read_file(tmpl));
    auto git = std::find_if(model.begin(), model.end(), [](const Field& f) { return f.no == 7 && f.wt == 2; });
    if (git == model.end()) throw std::runtime_error("元のONNXに計算グラフがない");
    std::vector<Field> graph = pb_parse(git->data);

    // 畳み込みを出てくる順に並べる（特徴抽出の9個、そのあと出力側の2個）
    std::vector<std::pair<std::string, std::string>> convs;      // 重みの名前, バイアスの名前
    for (const auto& f : graph) {
        if (f.no != 1 || f.wt != 2) continue;
        std::vector<std::string> inputs;
        std::string op;
        for (const auto& nf : pb_parse(f.data)) {
            if (nf.no == 1 && nf.wt == 2) inputs.push_back(nf.data);
            if (nf.no == 4 && nf.wt == 2) op = nf.data;
        }
        if (op == "Conv") {
            if (inputs.size() != 3) throw std::runtime_error("元のONNXの畳み込みの形が想定と違う");
            convs.push_back({inputs[1], inputs[2]});
        }
    }
    if (convs.size() != 11) throw std::runtime_error("元のONNXの構成が想定と違う（畳み込みの数）");

    std::map<std::string, std::string> repl;
    for (int i = 0; i < 9; ++i) {
        auto& b = net->bn[i];
        torch::Tensor s = b->weight / torch::sqrt(b->running_var + BN_EPS);
        repl[convs[i].first] = floats(net->conv[i]->weight * s.view({-1, 1, 1, 1}));
        repl[convs[i].second] = floats(b->bias - b->running_mean * s);
    }
    repl[convs[9].first] = floats(net->h0->weight);
    repl[convs[9].second] = floats(net->h0->bias);
    repl[convs[10].first] = floats(net->h3->weight);
    repl[convs[10].second] = floats(net->h3->bias);

    size_t done = 0;
    for (auto& f : graph) {
        if (f.no != 5 || f.wt != 2) continue;
        std::vector<Field> tensor = pb_parse(f.data);
        auto name = std::find_if(tensor.begin(), tensor.end(), [](const Field& x) { return x.no == 8 && x.wt == 2; });
        if (name == tensor.end()) continue;
        auto it = repl.find(name->data);
        if (it == repl.end()) continue;
        auto raw = std::find_if(tensor.begin(), tensor.end(), [](const Field& x) { return x.no == 9 && x.wt == 2; });
        if (raw == tensor.end() || raw->data.size() != it->second.size())
            throw std::runtime_error("元のONNXの重みの大きさが想定と違う: " + name->data);
        raw->data = it->second;
        f.data = pb_write(tensor);
        ++done;
    }
    if (done != repl.size()) throw std::runtime_error("元のONNXに書き込めない重みがある");
    git->data = pb_write(graph);
    write_file(out, pb_write(model));
}

// ---------------- 評価 ----------------

struct EvalResult {
    int ok = 0, total = 0;
    json miss = json::array();
};

EvalResult evaluate(Net& net, const std::vector<const Sample*>& test, const torch::Device& dev) {
    EvalResult res;
    net->eval();
    torch::NoGradGuard ng;
    // 幅の近いものをまとめる（コアの認識と同じ順）
    std::vector<const Sample*> order = test;
    std::stable_sort(order.begin(), order.end(), [](const Sample* a, const Sample* b) {
        return static_cast<double>(a->img.cols) / a->img.rows < static_cast<double>(b->img.cols) / b->img.rows;
    });
    for (size_t s = 0; s < order.size(); s += BATCH) {
        size_t n = std::min<size_t>(BATCH, order.size() - s);
        std::vector<cv::Mat> ims;
        for (size_t k = 0; k < n; ++k) ims.push_back(prep(order[s + k]->img));
        std::vector<int64_t> lens;
        torch::Tensor idx = net->forward(collate(ims, lens).to(dev)).argmax(-1).to(torch::kCPU);
        for (size_t k = 0; k < n; ++k) {
            std::string pred;
            int64_t prev = 0;
            for (int64_t t = 0; t < lens[k]; ++t) {
                int64_t i = idx[static_cast<int64_t>(k)][t].item<int64_t>();
                if (i != 0 && i != prev) pred.push_back(CHARS[static_cast<size_t>(i - 1)]);
                prev = i;
            }
            ++res.total;
            if (pred == order[s + k]->label) ++res.ok;
            else if (res.miss.size() < 200) res.miss.push_back({{"id", order[s + k]->id}, {"label", order[s + k]->label}, {"read", pred}});
        }
    }
    return res;
}

struct Args {
    std::vector<fs::path> data;
    fs::path out, base, tmpl;
    int epochs = 0;
    double lr = 0.0;
    std::string device = "auto";
    bool eval_only = false;
    unsigned seed = 0;
};

int run(const Args& a) {
    auto t0 = std::chrono::steady_clock::now();
    torch::manual_seed(a.seed);
    Rng rng(a.seed);
    bool cuda = a.device != "cpu" && torch::cuda::is_available();
    if (a.device == "cuda" && !cuda) throw std::runtime_error("CUDAを使えない");
    torch::Device dev(cuda ? torch::kCUDA : torch::kCPU);

    std::vector<Sample> all;
    for (const auto& d : a.data) all = load_data(d, std::move(all));
    std::vector<const Sample*> train, test;
    for (const auto& s : all) (s.test ? test : train).push_back(&s);
    emit({{"event", "start"}, {"train", train.size()}, {"test", test.size()}, {"device", cuda ? "cuda" : "cpu"}});

    Net net(static_cast<int>(CHARS.size()) + 1);
    bool has_base = !a.base.empty();
    EvalResult before;
    if (has_base) {
        load_ckpt(net, a.base);
        net->to(dev);
        before = evaluate(net, test, dev);
        emit({{"event", "base"}, {"ok", before.ok}, {"total", before.total}});
    } else {
        net->to(dev);
    }
    if (a.eval_only) {
        emit({{"event", "done"}, {"old_ok", before.ok}, {"test", before.total}, {"miss", before.miss}});
        return 0;
    }
    if (train.empty()) throw std::runtime_error("学習用のセルがない");

    // 出発点の重みがあるときは、学習率を下げ、回数も減らす（覚えたことを壊さないように）
    int epochs = a.epochs > 0 ? a.epochs : (has_base ? 20 : 60);
    double max_lr = a.lr > 0 ? a.lr : (has_base ? 5e-4 : 3e-3);
    int64_t per_epoch = static_cast<int64_t>(train.size() / BATCH + 1), steps = epochs * per_epoch, step = 0;
    torch::optim::AdamW opt(net->parameters(), torch::optim::AdamWOptions(max_lr / 25).weight_decay(1e-4));
    // 学習率は、全体の3割で最大まで上げ、残りで余弦の形に下げる（試作の OneCycleLR と同じ形）
    auto lr_at = [&](int64_t s) {
        double up = 0.3 * steps - 1, lo = max_lr / 25, end = lo / 1e4;
        auto cosv = [](double from, double to, double pct) { return to + (from - to) / 2.0 * (std::cos(CV_PI * pct) + 1.0); };
        if (s <= up) return cosv(lo, max_lr, up > 0 ? s / up : 1.0);
        return cosv(max_lr, end, (s - up) / std::max(1.0, steps - 1 - up));
    };
    std::vector<size_t> order(train.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    for (int ep = 0; ep < epochs; ++ep) {
        net->train();
        std::shuffle(order.begin(), order.end(), rng.g);
        double tot = 0.0;
        int nb = 0;
        for (size_t s = 0; s < order.size(); s += BATCH) {
            size_t n = std::min<size_t>(BATCH, order.size() - s);
            std::vector<cv::Mat> ims;
            std::vector<int64_t> targets, tlens, lens;
            for (size_t k = 0; k < n; ++k) {
                const Sample& smp = *train[order[s + k]];
                ims.push_back(prep(augment(smp.img, rng)));
                targets.insert(targets.end(), smp.target.begin(), smp.target.end());
                tlens.push_back(static_cast<int64_t>(smp.target.size()));
            }
            torch::Tensor x = collate(ims, lens).to(dev);
            for (auto& g : opt.param_groups()) static_cast<torch::optim::AdamWOptions&>(g.options()).lr(lr_at(step));
            torch::Tensor lp = torch::log_softmax(net->forward(x), -1).permute({1, 0, 2});
            torch::Tensor loss = torch::ctc_loss(lp, torch::tensor(targets), torch::tensor(lens), torch::tensor(tlens), 0,
                                                 torch::Reduction::Mean, true);
            opt.zero_grad();
            loss.backward();
            torch::nn::utils::clip_grad_norm_(net->parameters(), 5.0);
            opt.step();
            ++step;
            tot += loss.item<double>();
            ++nb;
        }
        emit({{"event", "epoch"}, {"epoch", ep + 1}, {"epochs", epochs}, {"loss", tot / std::max(1, nb)}});
    }

    EvalResult after = evaluate(net, test, dev);
    fs::create_directories(a.out);
    net->to(torch::kCPU);
    save_ckpt(net, a.out / "model.ckpt");
    write_onnx(net, a.tmpl, a.out / "model.onnx");
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    json result = {{"event", "done"}, {"train", train.size()}, {"test", test.size()}, {"epochs", epochs}, {"lr", max_lr},
                   {"device", cuda ? "cuda" : "cpu"}, {"seconds", std::round(sec * 10) / 10},
                   {"has_base", has_base}, {"old_ok", before.ok}, {"new_ok", after.ok},
                   {"old_miss", before.miss}, {"new_miss", after.miss}};
    write_file(a.out / "result.json", result.dump(1, ' ', true));
    result.erase("old_miss");
    result.erase("new_miss");
    emit(result);
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        Args a;
        for (int i = 1; i < argc; ++i) {
            std::wstring k = argv[i];
            auto val = [&]() -> std::wstring {
                if (i + 1 >= argc) throw std::runtime_error("引数の値がない: " + to_utf8(k));
                return argv[++i];
            };
            if (k == L"--data") a.data.push_back(val());
            else if (k == L"--out") a.out = val();
            else if (k == L"--base") a.base = val();
            else if (k == L"--template") a.tmpl = val();
            else if (k == L"--epochs") a.epochs = std::stoi(val());
            else if (k == L"--lr") a.lr = std::stod(val());
            else if (k == L"--device") a.device = to_utf8(val());
            else if (k == L"--seed") a.seed = static_cast<unsigned>(std::stoul(val()));
            else if (k == L"--eval-only") a.eval_only = true;
            else throw std::runtime_error("知らない引数: " + to_utf8(k));
        }
        if (a.data.empty()) throw std::runtime_error("--data を指定してください");
        if (!a.eval_only && (a.out.empty() || a.tmpl.empty())) throw std::runtime_error("--out と --template を指定してください");
        return run(a);
    } catch (const std::exception& e) {
        emit({{"event", "error"}, {"message", e.what()}});
        return 1;
    }
}
