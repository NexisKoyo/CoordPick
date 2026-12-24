#include "capi.h"

#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

#include "pdfio.h"
#include "pipeline.h"

using namespace sokuryo;

namespace {
char* dup(const std::string& s) {
    char* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (p) std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

unsigned char* render(const PdfDoc& doc, int index, int* width, int* height, double* dpi) {
    double d = 0;
    cv::Mat gray = doc.page_gray(index, d);
    auto* buf = static_cast<unsigned char*>(std::malloc(static_cast<size_t>(gray.cols) * gray.rows));
    if (!buf) return nullptr;
    for (int y = 0; y < gray.rows; ++y) std::memcpy(buf + static_cast<size_t>(y) * gray.cols, gray.ptr(y), gray.cols);
    if (width) *width = gray.cols;
    if (height) *height = gray.rows;
    if (dpi) *dpi = d;
    return buf;
}

std::string error_json(const std::string& msg) { return json{{"ok", false}, {"error", msg}}.dump(); }
}  // namespace

// 例外をDLLの外に出さない。失敗はすべて戻り値で伝える

const char* __stdcall sokuryo_version(void) { return "0.8.1"; }

char* __stdcall sokuryo_run(const char* options_json, sokuryo_progress progress, void* user) {
    try {
        json o = json::parse(options_json ? options_json : "{}");
        RunOptions opt;
        opt.pdf = o.value("pdf", std::string());
        opt.pages = o.value("pages", std::string());
        opt.out = o.value("out", std::string());
        opt.cache = o.value("cache", opt.out + "/ocr");
        opt.profiles = o.value("profiles", opt.out + "/profiles.json");
        opt.models = o.value("models", std::string("models"));
        opt.use_gpu = o.value("use_gpu", true);
        opt.use_num = o.value("use_num", true);
        opt.force_ocr = o.value("force_ocr", false);
        opt.corrections = o.value("corrections", std::string());
        opt.num_model = o.value("num_model", std::string());
        opt.train_out = o.value("train_out", std::string());
        if (opt.pdf.empty() || opt.out.empty()) return dup(error_json("pdf と out を指定してください"));
        if (progress) opt.progress = [=](int done, int total) { return progress(done, total, user) != 0; };
        return dup(json{{"ok", true}, {"result", run(opt)}}.dump());
    } catch (const std::exception& e) {
        return dup(error_json(e.what()));
    } catch (...) {
        return dup(error_json("不明なエラー"));
    }
}

char* __stdcall sokuryo_eval_num(const char* model, const char* data, int use_gpu) {
    try {
        return dup(json{{"ok", true}, {"result", eval_num(model ? model : "", data ? data : "", use_gpu != 0)}}.dump());
    } catch (const std::exception& e) {
        return dup(error_json(e.what()));
    } catch (...) {
        return dup(error_json("不明なエラー"));
    }
}

int __stdcall sokuryo_page_count(const char* pdf) {
    try {
        return PdfDoc(pdf ? pdf : "").page_count();
    } catch (...) {
        return -1;
    }
}

unsigned char* __stdcall sokuryo_render_page(const char* pdf, int index, int* width, int* height, double* dpi) {
    try {
        PdfDoc doc(pdf ? pdf : "");
        return render(doc, index, width, height, dpi);
    } catch (...) {
        return nullptr;
    }
}

void __stdcall sokuryo_free(void* p) { std::free(p); }

void* __stdcall sokuryo_pdf_open(const char* pdf) {
    try {
        return new PdfDoc(pdf ? pdf : "");
    } catch (...) {
        return nullptr;
    }
}

int __stdcall sokuryo_pdf_page_count(void* doc) {
    try {
        return doc ? static_cast<PdfDoc*>(doc)->page_count() : -1;
    } catch (...) {
        return -1;
    }
}

unsigned char* __stdcall sokuryo_pdf_render(void* doc, int index, int* width, int* height, double* dpi) {
    try {
        return doc ? render(*static_cast<PdfDoc*>(doc), index, width, height, dpi) : nullptr;
    } catch (...) {
        return nullptr;
    }
}

void __stdcall sokuryo_pdf_close(void* doc) { delete static_cast<PdfDoc*>(doc); }