#include "pipeline.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <stdexcept>

#include <sys/stat.h>

#include <opencv2/imgcodecs.hpp>

#include "blocks.h"
#include "hw.h"
#include "numrec.h"
#include "ocr.h"
#include "pdfio.h"
#include "points.h"
#include "profile.h"
#include "verify.h"

namespace sokuryo {

namespace {

struct PageData {
    int index = 0;
    double dpi = 0;
    std::vector<Token> tokens;
    std::vector<Frame> frames;
};

struct Summary {
    int page = 0, block = 0, rows = 0, cols = 0, points = 0, errors = 0;
    std::string profile;
};

std::string page_file(int index) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "p%04d.json", index + 1);
    return buf;
}

std::string stem_of(const std::string& path) { return to_utf8(u8path(path).stem().wstring()); }
std::string name_of(const std::string& path) { return to_utf8(u8path(path).filename().wstring()); }
bool exists(const std::string& path) { return std::filesystem::exists(u8path(path)); }

// 専用認識器のモデルを差し替えたらやり直すための目印（試作と同じ形: ファイル名:更新時刻）
std::string model_tag(const std::string& path) {
    struct _stat64 st{};
    if (_wstat64(to_wide(path).c_str(), &st) != 0) return {};
    return name_of(path) + ":" + std::to_string(static_cast<long long>(st.st_mtime));
}

// 学習データにする1セル
struct TrainCell {
    int page_index = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::string id, label, role, read, source;
};

// 評価用に取り分けるページ（5ページに1ページ）。ページ単位で分けるので、評価用のページの画像は学習に入らない
const int FRAMES_V = 2;       // 枠の見つけ方の版。変えたら、保存済みのページの枠だけ作り直す
const int HW_V = 3;           // 手書きの記入枠の読み方の版。変えたら、該当するページを読み直す

// 手書きの記入枠のページ: 記入枠の中の文字（汎用OCRの読み）を、枠から読んだX・Yと置いた見出しに差し替える。
// 点名欄は、欄ごとに汎用OCRで読み直したもの（names）を入れる。枠は、点名・X・Yの3列の表1つにする
void apply_hw(const HwForm& hw, std::vector<Token>& tokens, std::vector<Frame>& frames, std::vector<Token>& names) {
    const cv::Rect& a = hw.area;
    const int top = hw.row_y.front();
    std::vector<Token> out;
    for (auto& t : tokens) {
        int cx = (t.x0 + t.x1) / 2, cy = (t.y0 + t.y1) / 2;
        bool inside = a.x <= cx && cx < a.x + a.width && a.y <= cy && cy < a.y + a.height;
        if (inside) continue;
        out.push_back(std::move(t));
    }
    for (auto& t : names) out.push_back(std::move(t));
    auto put = [&](int x0, int y0, int x1, int y1, const std::string& s, double conf = 0.5) {
        Token t;
        t.x0 = x0; t.y0 = y0; t.x1 = x1; t.y1 = y1;
        t.text = s; t.ascii = s; t.conf = conf; t.det = 1.0; t.hw = true;
        out.push_back(std::move(t));
    };
    const int hy0 = a.y + 6, hy1 = top - 6, right = a.x + a.width;
    put(a.x + 30, hy0, hw.sep_x - 30, hy1, "点名");
    put(hw.sep_x + 30, hy0, hw.sep_y - 30, hy1, "X");
    put(hw.sep_y + 30, hy0, right - 30, hy1, "Y");
    for (size_t k = 0; k < hw.rows.size(); ++k) {
        int y0 = hw.row_y[k] + 5, y1 = hw.row_y[k + 1] - 5;
        const HwRow& r = hw.rows[k];
        // 数として読めたのは、小数点まで組み立てられた値だけ。片方だけ読めた行は、行が一覧から消えないよう、
        // 読めなかった側に仮の値（確信度0）を置く。点の一覧では「読めなかった」というエラーになる。
        // 両方とも読めない行（空欄の汚れを拾っただけ）は出さない
        bool vx = r.x.value.find('.') != std::string::npos, vy = r.y.value.find('.') != std::string::npos;
        if (!vx && !vy) continue;
        if (vx) put(std::max(r.x.box.x, hw.sep_x + 2), y0, std::min(r.x.box.x + r.x.box.width, hw.sep_y - 2), y1, r.x.value);
        else put(hw.sep_x + 2, y0, hw.sep_y - 2, y1, "0.00", 0.0);
        if (vy) put(std::max(r.y.box.x, hw.sep_y + 2), y0, std::min(r.y.box.x + r.y.box.width, right - 2), y1, r.y.value);
        else put(hw.sep_y + 2, y0, right - 2, y1, "0.00", 0.0);
    }
    tokens = std::move(out);
    Frame f;
    f.x0 = a.x; f.y0 = a.y; f.x1 = right; f.y1 = a.y + a.height;
    f.sep = {hw.sep_x, hw.sep_y};
    f.table = true;
    frames = {f};
}

bool train_test_page(int page) { return page % 5 == 0; }

bool num_chars(const std::string& s) {
    return !s.empty() && s.find_first_not_of("0123456789.-") == std::string::npos;
}

void write_bytes(const std::string& path, const std::vector<uchar>& buf) {
    FILE* f = _wfopen(to_wide(path).c_str(), L"wb");
    if (!f) throw std::runtime_error("ファイルに書けない: " + path);
    std::fwrite(buf.data(), 1, buf.size(), f);
    std::fclose(f);
}

// セルの画像を切り出して書く。画像は認識のときと同じ、罫線と手書き線を消したもの
json write_train(const RunOptions& opt, const std::vector<TrainCell>& cells) {
    std::error_code ec;
    std::filesystem::remove_all(u8path(opt.train_out + "/img"), ec);
    std::filesystem::create_directories(u8path(opt.train_out + "/img"));
    std::string labels;
    int n = 0, ntest = 0, nhuman = 0;
    std::unique_ptr<PdfDoc> doc;
    cv::Mat gray, clean, ink, vert;
    int loaded = -1;
    for (const auto& c : cells) {
        if (c.page_index != loaded) {
            if (!doc) doc = std::make_unique<PdfDoc>(opt.pdf);
            double dpi = 0;
            gray = doc->page_gray(c.page_index, dpi);
            clean_page(work_image(gray), dpi, clean, ink, vert);
            loaded = c.page_index;
        }
        cv::Rect rc = cv::Rect(c.x0, c.y0, c.x1 - c.x0, c.y1 - c.y0) & cv::Rect(0, 0, clean.cols, clean.rows);
        if (rc.width < 4 || rc.height < 4) continue;
        std::vector<uchar> png;
        if (!cv::imencode(".png", clean(rc), png)) continue;
        write_bytes(opt.train_out + "/img/" + c.id + ".png", png);
        bool test = train_test_page(c.page_index + 1);
        labels += json{{"id", c.id}, {"label", c.label}, {"page", c.page_index + 1}, {"role", c.role}, {"read", c.read},
                       {"source", c.source}, {"split", test ? "test" : "train"}}.dump() + "\n";
        ++n;
        ntest += test;
        nhuman += c.source == "human";
    }
    write_text(opt.train_out + "/labels.jsonl", labels);
    return {{"cells", n}, {"test", ntest}, {"human", nhuman}};
}

double seconds_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

// OCR。保存済みのページは読むだけ。新しく処理したページ数を返す
int ocr_pages(const RunOptions& opt, const std::vector<int>& pages, std::vector<PageData>& out, bool& used_gpu,
              std::string& gpu_error) {
    const std::string dir = opt.cache + "/" + stem_of(opt.pdf);
    const std::string num_path = opt.num_model.empty() ? opt.models + "/lineprinter_num.onnx" : opt.num_model;
    // 差し替えた版は、どれもファイル名が同じなので、フォルダ名（版の名前）も目印に入れる
    const std::string tag = !exists(num_path) ? std::string()
                          : opt.num_model.empty() ? model_tag(num_path)
                          : to_utf8(u8path(num_path).parent_path().filename().wstring()) + "/" + model_tag(num_path);
    std::unique_ptr<PdfDoc> doc;
    std::unique_ptr<OcrEngine> eng;
    std::unique_ptr<NumRecognizer> num;
    std::unique_ptr<HwDigits> hwd;
    const std::string hw_path = opt.models + "/handwritten_digit.onnx";
    const bool hw_ok = exists(hw_path);
    int done = 0, fresh = 0;
    for (int i : pages) {
        const std::string path = dir + "/" + page_file(i);
        json d;
        bool cached = !opt.force_ocr && exists(path);
        if (cached) d = json::parse(read_text(path));
        std::unique_ptr<cv::Mat> page;       // 描画したページ（必要になったときだけ）
        double page_dpi = 0;
        auto render = [&]() -> const cv::Mat& {
            if (!page) {
                if (!doc) doc = std::make_unique<PdfDoc>(opt.pdf);
                page = std::make_unique<cv::Mat>(doc->page_gray(i, page_dpi));
            }
            return *page;
        };
        // 枠の情報を持たない古い保存結果: 帳票のページは読み方が変わったので読み直す。それ以外は枠だけ足す
        bool add_frames = false;
        if (cached && !d.contains("frames")) {
            if (is_form_page(render())) cached = false;
            else add_frames = true;
        } else if (cached && d.value("frames_v", 1) != FRAMES_V && !d.value("hw", false)) {
            add_frames = true;          // 枠の見つけ方が変わった。文字は読み直さない
        }
        // 手書きの記入枠として読んだページは、読み方の版が変わったら文字から読み直す
        if (cached && hw_ok && d.value("hw", false) && d.value("hw_v", 0) != HW_V) cached = false;
        bool need_hw = hw_ok && (!cached || d.value("hw_v", 0) != HW_V);
        bool need_num = !tag.empty() && (!cached || d.value("num_model", std::string()) != tag);
        PageData pd;
        pd.index = i;
        if (cached) {
            pd.dpi = d.at("dpi").get<double>();
            for (const auto& t : d.at("tokens")) pd.tokens.push_back(Token::from_json(t));
            if (!add_frames) for (const auto& f : d.at("frames")) pd.frames.push_back(Frame::from_json(f));
        }
        if (!cached || need_num || add_frames || need_hw) {
            cv::Mat gray = render(), clean, ink, vert;
            pd.dpi = page_dpi;
            if (!cached || add_frames) {
                pd.frames = find_frames(gray, pd.dpi);
                json fr = json::array();
                for (const auto& f : pd.frames) fr.push_back(f.to_json());
                d["frames"] = fr;
                d["frames_v"] = FRAMES_V;
            }
            if (!cached) {
                if (!eng) {
                    eng = std::make_unique<OcrEngine>(opt.models + "/PP-OCRv6_det_small.onnx",
                                                      opt.models + "/PP-OCRv6_rec_small.onnx", opt.use_gpu);
                    used_gpu = eng->gpu();
                    gpu_error = eng->gpu_error();
                }
                pd.tokens = eng->run(gray, pd.dpi, &clean);
                json fr = d["frames"];
                d = {{"pdf", name_of(opt.pdf)}, {"page", i + 1}, {"dpi", pd.dpi}, {"width", gray.cols}, {"height", gray.rows}, {"frames", fr}, {"frames_v", FRAMES_V}};
                ++fresh;
            } else if (need_num) {
                clean_page(work_image(gray), pd.dpi, clean, ink, vert);
            }
            if (need_num) {
                // 数字が半分以上を占める領域すべてにかける。どの読みを使うかは、表のプロファイルが決める
                if (!num) num = std::make_unique<NumRecognizer>(num_path, opt.use_gpu);
                std::vector<Token*> target;
                for (auto& t : pd.tokens) {
                    t.num.clear();
                    t.num_conf = 0.0;
                    if (!t.form && !t.hw && looks_numeric(t.ascii)) target.push_back(&t);
                }
                if (!target.empty()) num->recognize(clean, target);
                d["num_model"] = tag;
            }
            if (need_hw) {
                if (!hwd) hwd = std::make_unique<HwDigits>(hw_path, false);
                HwForm hw = read_hw_form(gray, pd.dpi, *hwd);
                if (hw.found) {
                    // 点名欄を、値のある行だけ読む。欄の左の刷られた行番号（幅の約1/4）と罫線は外す
                    if (!eng) {
                        eng = std::make_unique<OcrEngine>(opt.models + "/PP-OCRv6_det_small.onnx",
                                                          opt.models + "/PP-OCRv6_rec_small.onnx", opt.use_gpu);
                        used_gpu = eng->gpu();
                        gpu_error = eng->gpu_error();
                    }
                    std::vector<Token> names;
                    for (const HwRow& r : hw.rows) {
                        if (r.x.value.find('.') == std::string::npos && r.y.value.find('.') == std::string::npos) continue;
                        const cv::Rect& c = r.name_cell;
                        Token t;
                        t.x0 = c.x + static_cast<int>(c.width * 0.24); t.x1 = c.x + c.width - 6;
                        t.y0 = c.y + 7; t.y1 = c.y + c.height - 7;
                        t.det = 1.0; t.hw = true;
                        if (t.x1 - t.x0 >= 20 && t.y1 - t.y0 >= 10) names.push_back(t);
                    }
                    std::vector<Token*> np;
                    for (auto& t : names) np.push_back(&t);
                    if (!np.empty()) eng->recognize(gray, np);
                    // 読んだあとで、欄の範囲を区切りの手前に収める（傾いたページで、隣のXの列にはみ出すと表として拾えない）
                    for (auto& t : names) t.x1 = std::max(t.x0 + 10, std::min(t.x1, hw.sep_x - 4));
                    names.erase(std::remove_if(names.begin(), names.end(), [](const Token& t) { return remove_spaces(t.text).empty(); }), names.end());
                    apply_hw(hw, pd.tokens, pd.frames, names);
                    json fr = json::array();
                    for (const auto& f : pd.frames) fr.push_back(f.to_json());
                    d["frames"] = fr;
                }
                d["hw"] = hw.found;
                d["hw_v"] = HW_V;
            }
            json toks = json::array();
            for (const auto& t : pd.tokens) toks.push_back(t.to_json());
            d["tokens"] = toks;
            std::filesystem::create_directories(u8path(dir));
            write_text(path, d.dump());
        }
        out.push_back(std::move(pd));
        ++done;
        if (opt.progress && !opt.progress(done, static_cast<int>(pages.size()))) throw std::runtime_error("中断しました");
    }
    return fresh;
}

std::string csv_field(const std::string& s) {
    if (s.find_first_of(",\"\r\n") == std::string::npos) return s;
    return "\"" + replace_all(s, "\"", "\"\"") + "\"";
}

std::string join(const std::vector<std::string>& v, const std::string& sep) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) out += (i ? sep : "") + v[i];
    return out;
}

std::string where(const Point& p) {
    return "p" + std::to_string(p.page) + "-b" + std::to_string(p.block) + "-r" + std::to_string(p.row);
}

// CSVに出る行の X・Y を検算の状態ごとに数える
std::map<std::string, int> status_counts(const std::vector<Point>& points) {
    std::map<std::string, int> c;
    for (const auto& p : points)
        if (p.use()) { c[p.x_status]++; c[p.y_status]++; }
    return c;
}

void write_report(const std::string& path, const std::string& name, size_t npages, const std::vector<Summary>& summary,
                  const std::vector<Point>& points, const json& dups, const ProfileStore& store, const CrossStat& xstat) {
    std::vector<std::string> L;
    std::set<int> with_block;
    int nblocks = 0, nerr = 0, nclosing = 0;
    for (const auto& s : summary) if (s.block) { with_block.insert(s.page); ++nblocks; }
    for (const auto& p : points) { nerr += !p.ok(); nclosing += p.closing; }
    auto n = [](auto v) { return std::to_string(v); };
    L.push_back("資料: " + name);
    L.push_back("対象ページ数: " + n(npages) + "  ブロックのあるページ: " + n(with_block.size()) + "  ブロック数: " + n(nblocks));
    L.push_back("行数: " + n(points.size()) + "  うちエラー: " + n(nerr) + "  閉合行: " + n(nclosing) + "  CSV出力: " +
                n(static_cast<int>(points.size()) - nerr - nclosing));
    L.push_back("");
    L.push_back("== 検算（CSVに出る行の X・Y の個数） ==");
    auto sc = status_counts(points);
    for (const auto& [k, label] : status_labels()) {
        if (k == MANUAL && !sc.count(k)) continue;      // 人の修正がなければ行を出さない（試作の報告書と同じ形にする）
        L.push_back(label + ": " + n(sc.count(k) ? sc[k] : 0));
    }
    L.push_back("");
    L.push_back("== 同一点の照合 ==");
    L.push_back("座標の読み誤りの疑い: " + n(xstat.coord_outlier) + "  点名・点番号の読みが割れている行: " + n(xstat.label_split));
    L.push_back("");
    L.push_back("== 検算で訂正した値 ==");
    for (const auto& p : points) {
        if (!p.x_ocr.empty()) L.push_back(where(p) + " X: " + p.x_ocr + " → " + p.x);
        if (!p.y_ocr.empty()) L.push_back(where(p) + " Y: " + p.y_ocr + " → " + p.y);
    }
    L.push_back("");
    L.push_back("== 警告行 ==");
    for (const auto& p : points)
        if (p.ok() && !p.warnings.empty())
            L.push_back(where(p) + ": " + join(p.warnings, " / ") + "  [点名=" + p.name + " X=" + p.x + " Y=" + p.y + "]");
    L.push_back("");
    L.push_back("== 重複チェック ==");
    L.push_back("完全重複（点名も座標も一致）: " + n(dups["exact"].size()) + " 点");
    L.push_back("点名の重複（座標が不一致）: " + n(dups["name_conflict"].size()) + " 件");
    L.push_back("点番号の重複（点名または座標が不一致）: " + n(dups["no_conflict"].size()) + " 件");
    L.push_back("座標の重複（点名が不一致）: " + n(dups["xy_duplicate"].size()) + " 件");
    L.push_back("");
    L.push_back("== 未確認のプロファイル（項目名の対応を確認してください） ==");
    for (const auto& p : store.profiles) {
        if (p.value("confirmed", false)) continue;
        std::vector<std::string> sig, pairs;
        for (const auto& h : p["header_signature"]) sig.push_back(h.get<std::string>());
        for (size_t i = 0; i < sig.size() && i < p["roles"].size(); ++i) {
            std::string r = p["roles"][i].get<std::string>();
            if (r != "IGNORE") pairs.push_back((sig[i].empty() ? std::string("（なし）") : sig[i]) + "→" + r);
        }
        L.push_back(p["id"].get<std::string>() + " (" + n(p.value("seen", 0)) + "ブロック): " + join(sig, " | "));
        L.push_back("    推定: " + (pairs.empty() ? std::string("座標列を特定できない") : join(pairs, ", ")));
    }
    L.push_back("");
    L.push_back("== エラー行 ==");
    for (const auto& p : points)
        if (!p.ok())
            L.push_back(where(p) + ": " + join(p.errors, " / ") + "  [NO=" + p.no + " NAME=" + p.name_raw + " X=" + p.x_raw + " Y=" + p.y_raw + "]");
    L.push_back("");
    L.push_back("== ページごとのブロック ==");
    for (const auto& s : summary)
        if (s.block)
            L.push_back("p" + n(s.page) + "-b" + n(s.block) + ": " + n(s.rows) + "行x" + n(s.cols) + "列 " + s.profile +
                        " 点" + n(s.points) + " エラー" + n(s.errors));
    write_text(path, join(L, "\n") + "\n");
}

}  // namespace

json run(const RunOptions& opt) {
    auto log = [&](const std::string& s) { if (opt.log) opt.log(s); };
    int npages = 0;
    {
        PdfDoc doc(opt.pdf);
        npages = doc.page_count();
    }
    std::vector<int> pages = parse_pages(opt.pages, npages);

    auto t0 = std::chrono::steady_clock::now();
    std::vector<PageData> data;
    data.reserve(pages.size());
    bool used_gpu = false;
    std::string gpu_error;
    int fresh = ocr_pages(opt, pages, data, used_gpu, gpu_error);
    double t_ocr = seconds_since(t0);
    if (fresh) log("OCR: " + std::to_string(fresh) + "ページ (" + (used_gpu ? "GPU" : "CPU") + ")");
    if (fresh && !gpu_error.empty()) log("GPUを使えなかった理由: " + gpu_error);

    auto t1 = std::chrono::steady_clock::now();
    ProfileStore store(opt.profiles);
    std::filesystem::create_directories(u8path(opt.out + "/blocks"));
    {   // 前回の解析で書いたページを消す（ページ指定を狭めたとき、対象外のページが残らないように）
        std::vector<std::filesystem::path> old;
        for (const auto& e : std::filesystem::directory_iterator(u8path(opt.out + "/blocks")))
            if (e.path().extension() == ".json") old.push_back(e.path());
        std::error_code ec;
        for (const auto& f : old) std::filesystem::remove(f, ec);
    }
    const std::string name = name_of(opt.pdf);

    // 1回目: ブロックと項目対応を決め、様式ごとの検算式を集める
    struct Found {
        std::vector<Block> blocks;
        std::vector<ProfileRef> profs;
    };
    std::vector<Found> found(data.size());
    struct Vote { std::string name; int n; };
    std::map<std::string, std::vector<std::pair<int, std::vector<Vote>>>> votes;     // 様式 -> 列のずれ -> 式の票
    for (size_t k = 0; k < data.size(); ++k) {
        std::vector<const Token*> toks;
        for (const auto& t : data[k].tokens) toks.push_back(&t);
        Found& f = found[k];
        f.blocks = find_blocks(toks, data[k].frames);
        for (auto& b : f.blocks) {
            ProfileRef prof = store.resolve(b);
            if (opt.use_num && !prof.recognizer.empty()) b.use_recognizer(prof.roles);
            if (auto ver = verify_block(b, prof.roles)) {
                auto& offs = votes[prof.id];
                for (const auto& [off, fname] : ver->offsets) {
                    auto it = std::find_if(offs.begin(), offs.end(), [&](auto& p) { return p.first == off; });
                    if (it == offs.end()) { offs.push_back({off, {}}); it = offs.end() - 1; }
                    auto vt = std::find_if(it->second.begin(), it->second.end(), [&](auto& v) { return v.name == fname; });
                    if (vt == it->second.end()) it->second.push_back({fname, 1}); else vt->n++;
                }
            }
            f.profs.push_back(std::move(prof));
        }
    }
    // 同じ様式で2つ以上の表が採用した式を、その様式の式とする。かすれて式を選べなかった表に使う
    std::map<std::string, Prefer> prefer;
    for (const auto& [pid, offs] : votes) {
        if (pid == "none") continue;
        Prefer& pf = prefer[pid];
        for (const auto& [off, vs] : offs) {
            const Vote* best = nullptr;
            for (const auto& v : vs) if (!best || v.n > best->n) best = &v;
            if (best && best->n >= 2) pf[off] = best->name;
        }
    }

    // 人の修正。行は（ページ, ブロック, 行）で指す
    std::map<std::string, json> fixes;
    if (!opt.corrections.empty() && exists(opt.corrections))
        for (const auto& c : json::parse(read_text(opt.corrections)))
            fixes[std::to_string(c.value("page", 0)) + "-" + std::to_string(c.value("block", 0)) + "-" + std::to_string(c.value("row", 0))] = c;
    int fixed = 0, stale = 0;

    // 2回目: 検算して点の一覧を作る
    std::vector<Point> all_points;
    std::vector<Summary> summary;
    std::vector<TrainCell> train_cells;
    for (size_t k = 0; k < data.size(); ++k) {
        Found& f = found[k];
        int page = data[k].index + 1;
        json entries = json::array();
        for (size_t bi = 0; bi < f.blocks.size(); ++bi) {
            const Block& b = f.blocks[bi];
            const ProfileRef& prof = f.profs[bi];
            auto pit = prefer.find(prof.id);
            auto ver = verify_block(b, prof.roles, pit == prefer.end() ? nullptr : &pit->second);
            std::vector<Point> pts = block_points(b, prof, name, page, static_cast<int>(bi) + 1, ver ? &*ver : nullptr);
            for (auto& p : pts) {
                auto it = fixes.find(std::to_string(p.page) + "-" + std::to_string(p.block) + "-" + std::to_string(p.row));
                if (it == fixes.end()) continue;
                if (apply_correction(p, it->second, prof.null_names)) ++fixed; else ++stale;
            }
            // 学習データ: 専用認識器を使う様式の表で、値を確かめられたセル（検算、または人の確認・修正）
            if (!opt.train_out.empty() && !prof.recognizer.empty()) {
                std::map<std::pair<int, int>, TrainCell> picked;
                auto add = [&](int r, int c, const std::string& label, const char* role, const char* source) {
                    if (r < 0 || r >= static_cast<int>(b.rows.size()) || c < 0 || c >= static_cast<int>(b.columns.size())) return;
                    const Cell& cell = b.rows[r][c];
                    if (cell.size() != 1 || !num_chars(label)) return;
                    char id[64];
                    std::snprintf(id, sizeof(id), "p%04d_b%d_r%02d_c%d", page, static_cast<int>(bi) + 1, r + 1, c);
                    const Token& t = *cell[0];
                    picked[{r, c}] = TrainCell{data[k].index, t.x0, t.y0, t.x1, t.y1, id, label, role, b.cell_text(r, c), source};
                };
                int cx = -1, cy = -1, cno = -1;
                for (size_t c = 0; c < prof.roles.size(); ++c) {
                    if (prof.roles[c] == "X" && cx < 0) cx = static_cast<int>(c);
                    if (prof.roles[c] == "Y" && cy < 0) cy = static_cast<int>(c);
                    if (prof.roles[c] == "NO" && cno < 0) cno = static_cast<int>(c);
                }
                if (ver)
                    for (const auto& tc : ver->trusted) {
                        bool xy = tc.col == cx || tc.col == cy;
                        // 検算列は、領域に数値だけが入っているものに限る（角度などと連結した領域は使わない）
                        if (!xy && normalize_number(b.cell_text(tc.row, tc.col)) != std::optional<std::string>(tc.value)) continue;
                        add(tc.row, tc.col, tc.value, tc.col == cx ? "X" : tc.col == cy ? "Y" : "AUX", "verify");
                    }
                // 人が確認した行・直した行は、点番号も正解として使える（点番号は検算できないので、ここでしか集まらない）
                for (const auto& p : pts) {
                    if (!(p.confirmed || p.manual) || p.excluded || !p.ok()) continue;
                    add(p.row - 1, cx, p.x, "X", "human");
                    add(p.row - 1, cy, p.y, "Y", "human");
                    if (cno >= 0) add(p.row - 1, cno, p.no, "NO", "human");
                }
                for (auto& [rc, cell] : picked) train_cells.push_back(std::move(cell));
            }
            // ブロックごとの除外（行 0 の修正）。行数が変わっていたら、別の表になっているので当てない
            bool block_excluded = false;
            if (auto it = fixes.find(std::to_string(page) + "-" + std::to_string(bi + 1) + "-0"); it != fixes.end() && it->second.value("exclude_block", false)) {
                if (it->second.value("rows", -1) == static_cast<int>(b.rows.size())) {
                    block_excluded = true;
                    ++fixed;
                    for (auto& p : pts) p.excluded = true;
                } else {
                    ++stale;
                }
            }
            json j = block_to_json(b);
            j["excluded"] = block_excluded;
            j["profile"] = prof.id;
            j["roles"] = prof.roles;
            json fm = json::object();
            if (ver) for (const auto& [c, fname] : ver->formulas) fm[std::to_string(c)] = fname;
            j["formulas"] = fm;
            entries.push_back(std::move(j));
            Summary s;
            s.page = page; s.block = static_cast<int>(bi) + 1;
            s.rows = static_cast<int>(b.rows.size()); s.cols = static_cast<int>(b.columns.size());
            s.profile = prof.id; s.points = static_cast<int>(pts.size());
            for (const auto& p : pts) s.errors += !p.ok();
            summary.push_back(s);
            for (auto& p : pts) all_points.push_back(std::move(p));
        }
        json pj = {{"pdf", name}, {"page", page}, {"dpi", data[k].dpi}, {"blocks", entries}};
        write_text(opt.out + "/blocks/" + page_file(data[k].index), pj.dump());
        if (f.blocks.empty()) { Summary s; s.page = page; summary.push_back(s); }
    }
    store.save();

    CrossStat xstat = cross_check(all_points);
    for (auto& p : all_points) if (p.confirmed) p.warnings.clear();      // 人が確認した行には照合の警告も出さない
    std::string csv = "\xEF\xBB\xBF";
    int good = 0;
    json all = json::array();
    for (const auto& p : all_points) {
        all.push_back(p.to_json());
        if (!p.use()) continue;
        ++good;
        csv += csv_field(p.name) + "," + csv_field(p.x) + "," + csv_field(p.y) + "\r\n";
    }
    write_text(opt.out + "/points.csv", csv);
    write_text(opt.out + "/points_all.json", all.dump(1));
    json dups = check_duplicates(all_points);
    write_text(opt.out + "/duplicates.json", dups.dump(1));
    write_report(opt.out + "/report.txt", name, pages.size(), summary, all_points, dups, store, xstat);
    double t_analyze = seconds_since(t1);

    int nblocks = 0;
    for (const auto& s : summary) nblocks += s.block ? 1 : 0;
    json verify = json::object();
    for (const auto& [k, v] : status_counts(all_points)) verify[k] = v;
    json dn = json::object();
    for (auto it = dups.begin(); it != dups.end(); ++it) dn[it.key()] = it.value().size();
    json train = nullptr;
    if (!opt.train_out.empty()) train = write_train(opt, train_cells);
    return {{"train", train},{"pages", pages.size()}, {"blocks", nblocks}, {"points", all_points.size()}, {"good", good},
            {"verify", verify},
            {"cross", {{"coord_outlier", xstat.coord_outlier}, {"label_split", xstat.label_split},
                       {"agree", xstat.agree}, {"matched", xstat.matched}}},
            {"dups", dn}, {"corrections", {{"applied", fixed}, {"stale", stale}}}, {"ocr_pages", fresh}, {"gpu", used_gpu},
            {"gpu_error", gpu_error},
            {"seconds", {{"ocr", round_n(t_ocr, 2)}, {"analyze", round_n(t_analyze, 2)}}}};
}

json eval_num(const std::string& model, const std::string& data, bool use_gpu) {
    NumRecognizer rec(model, use_gpu);
    std::vector<std::filesystem::path> dirs;
    std::filesystem::path root = u8path(data);
    if (std::filesystem::exists(root / "labels.jsonl")) dirs.push_back(root);
    for (const auto& e : std::filesystem::recursive_directory_iterator(root))
        if (e.is_directory() && std::filesystem::exists(e.path() / "labels.jsonl")) dirs.push_back(e.path());
    std::sort(dirs.begin(), dirs.end());
    int ok = 0, total = 0, test_ok = 0, test_total = 0;
    json miss = json::array();
    for (const auto& dir : dirs) {
        std::istringstream lines(read_text(to_utf8((dir / "labels.jsonl").wstring())));
        std::string line;
        while (std::getline(lines, line)) {
            if (line.find('{') == std::string::npos) continue;
            json j = json::parse(line);
            std::string id = j.value("id", std::string()), label = j.value("label", std::string());
            if (!num_chars(label)) continue;
            std::string bytes;
            try { bytes = read_text(to_utf8((dir / "img" / u8path(id + ".png")).wstring())); } catch (const std::exception&) { continue; }
            cv::Mat img = cv::imdecode(cv::Mat(1, static_cast<int>(bytes.size()), CV_8UC1, bytes.data()), cv::IMREAD_GRAYSCALE);
            if (img.empty() || img.rows < 4 || img.cols < 4) continue;
            Token t;
            t.x1 = img.cols;
            t.y1 = img.rows;
            std::vector<Token*> one{&t};
            rec.recognize(img, one);
            bool hit = t.num == label, test = j.value("split", std::string("train")) == "test";
            ++total; ok += hit;
            if (test) { ++test_total; test_ok += hit; }
            if (!hit && test && miss.size() < 200)
                miss.push_back({{"id", to_utf8(dir.filename().wstring()) + "/" + id}, {"label", label}, {"read", t.num}});
        }
    }
    return {{"ok", ok}, {"total", total}, {"test_ok", test_ok}, {"test_total", test_total}, {"miss", miss}};
}

}  // namespace sokuryo
