// コマンドライン版。試作 proto/sokuryo/cli.py に対応する。
//
//   sokuryo_cli run <pdf> --out <出力先> --cache <OCR結果の保存先> --profiles <profiles.json>
//                   [--pages 32-150] [--cpu] [--no-num] [--force-ocr] [--models <dir>]
//       座標ブロックの抽出から points.csv の出力まで（試作の python -m sokuryo.cli と同じ出力）
//
//                   [--num-model <専用認識器のONNX>] [--train-out <学習データの出力先>]
//       --train-out を付けると、値を確かめられたセルの画像と値を学習データとして書く
//
//   sokuryo_cli evalnum <専用認識器のONNX> <学習データのフォルダ> [--cpu]
//       専用認識器で学習データのセルを読み、正解と一致した数を出す
//
//   sokuryo_cli ocr <pdf> <出力ディレクトリ> [--pages 32-41] [--cpu] [--models <dir>]
//       ページごとのOCR結果を pNNNN.json に書く（試作の work/ocr と同じ形式）
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include <windows.h>

#include "numrec.h"
#include "ocr.h"
#include "pdfio.h"
#include "pipeline.h"
#include "util.h"

using namespace sokuryo;

namespace {

struct Args {
    std::vector<std::string> pos;
    std::string pages, models, out, profiles, cache, num_model, train_out, corrections;
    bool cpu = false, no_num = false, force_ocr = false;
};

Args parse_args(int argc, wchar_t** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        std::string s = to_utf8(argv[i]);
        auto next = [&]() { return i + 1 < argc ? to_utf8(argv[++i]) : std::string(); };
        if (s == "--pages") a.pages = next();
        else if (s == "--models") a.models = next();
        else if (s == "--out") a.out = next();
        else if (s == "--profiles") a.profiles = next();
        else if (s == "--cache") a.cache = next();
        else if (s == "--num-model") a.num_model = next();
        else if (s == "--train-out") a.train_out = next();
        else if (s == "--corrections") a.corrections = next();
        else if (s == "--cpu") a.cpu = true;
        else if (s == "--no-num") a.no_num = true;
        else if (s == "--force-ocr") a.force_ocr = true;
        else a.pos.push_back(s);
    }
    return a;
}

std::string exe_dir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return to_utf8(std::filesystem::path(buf).parent_path().wstring());
}

// モデルの置き場所。指定がなければ、実行ファイルから上へたどって models フォルダを探す
std::string find_models(const std::string& given) {
    if (!given.empty()) return given;
    std::filesystem::path p = u8path(exe_dir());
    for (int i = 0; i < 6; ++i) {
        if (std::filesystem::exists(p / "models" / "PP-OCRv6_det_small.onnx")) return to_utf8((p / "models").wstring());
        p = p.parent_path();
    }
    return "models";
}

std::string page_name(int index) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "p%04d.json", index + 1);
    return buf;
}

int cmd_ocr(const Args& a) {
    if (a.pos.size() < 3) { std::cerr << "使い方: sokuryo_cli ocr <pdf> <出力ディレクトリ> [--pages ...] [--cpu]\n"; return 2; }
    const std::string pdf = a.pos[1], out = a.pos[2];
    std::string models = find_models(a.models);
    std::filesystem::create_directories(u8path(out));
    PdfDoc doc(pdf);
    OcrEngine eng(models + "/PP-OCRv6_det_small.onnx", models + "/PP-OCRv6_rec_small.onnx", !a.cpu);
    std::unique_ptr<NumRecognizer> num;
    if (!a.no_num && std::filesystem::exists(u8path(models + "/lineprinter_num.onnx")))
        num = std::make_unique<NumRecognizer>(models + "/lineprinter_num.onnx", !a.cpu);
    std::cout << (eng.gpu() ? "GPU (CUDA)" : "CPU") << " で実行\n";
    auto t0 = std::chrono::steady_clock::now();
    auto pages = parse_pages(a.pages, doc.page_count());
    for (int i : pages) {
        double dpi = 0;
        cv::Mat gray = doc.page_gray(i, dpi);
        cv::Mat clean;
        std::vector<Token> tokens = eng.run(gray, dpi, &clean);
        if (num) {
            std::vector<Token*> target;
            for (auto& t : tokens) if (looks_numeric(t.ascii)) target.push_back(&t);
            if (!target.empty()) num->recognize(clean, target);
        }
        json toks = json::array();
        for (const auto& t : tokens) toks.push_back(t.to_json());
        json d = {{"pdf", to_utf8(u8path(pdf).filename().wstring())}, {"page", i + 1}, {"dpi", dpi},
                  {"width", gray.cols}, {"height", gray.rows}, {"tokens", toks}};
        write_text(out + "/" + page_name(i), d.dump());
    }
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%d ページ, %.2f 秒 (1ページ %.2f 秒)\n", static_cast<int>(pages.size()), sec, pages.empty() ? 0.0 : sec / pages.size());
    return 0;
}

int cmd_run(const Args& a) {
    if (a.pos.size() < 2 || a.out.empty()) { std::cerr << "使い方: sokuryo_cli run <pdf> --out <出力先> [--cache ...] [--profiles ...]\n"; return 2; }
    RunOptions opt;
    opt.pdf = a.pos[1];
    opt.pages = a.pages;
    opt.out = a.out;
    opt.cache = a.cache.empty() ? a.out + "/ocr" : a.cache;
    opt.profiles = a.profiles.empty() ? a.out + "/profiles.json" : a.profiles;
    opt.models = find_models(a.models);
    opt.use_gpu = !a.cpu;
    opt.use_num = !a.no_num;
    opt.force_ocr = a.force_ocr;
    opt.num_model = a.num_model;
    opt.train_out = a.train_out;
    opt.corrections = a.corrections;
    opt.log = [](const std::string& s) { std::cout << s << "\n"; };
    json res = run(opt);
    std::cout << res.dump() << "\n" << "出力先: " << opt.out << "\n";
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    try {
        Args a = parse_args(argc, argv);
        if (!a.pos.empty() && a.pos[0] == "ocr") return cmd_ocr(a);
        if (!a.pos.empty() && a.pos[0] == "run") return cmd_run(a);
        if (a.pos.size() >= 3 && a.pos[0] == "evalnum") {
            json r = eval_num(a.pos[1], a.pos[2], !a.cpu);
            r.erase("miss");
            std::cout << r.dump() << "\n";
            return 0;
        }
        std::cerr << "使い方: sokuryo_cli run <pdf> --out <出力先> ...  /  sokuryo_cli ocr <pdf> <出力ディレクトリ> ...\n";
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "エラー: " << e.what() << "\n";
        return 1;
    }
}
