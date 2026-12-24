#include "pdfio.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <stdexcept>

#include <fpdf_edit.h>
#include <fpdfview.h>

#include "util.h"

namespace sokuryo {

namespace {
const double MIN_DPI = 200, MAX_DPI = 400, DEFAULT_DPI = 300;

// PDFium は複数のスレッドから同時に呼べない。画面の描画と解析が重なるので、呼び出しを1本にまとめる
std::recursive_mutex& pdf_mutex() {
    static std::recursive_mutex m;
    return m;
}

void init_pdfium() {
    static std::once_flag once;
    std::call_once(once, [] {
        FPDF_LIBRARY_CONFIG cfg{};
        cfg.version = 2;
        FPDF_InitLibraryWithConfig(&cfg);
    });
}

// ページの大半を覆う埋め込み画像があれば、その解像度を返す。なければ既定値。
// スキャンPDFは1ページ1画像なので、その解像度で描画すれば再サンプリングによる劣化をほぼ避けられる
double native_dpi(FPDF_PAGE page) {
    double pw = FPDF_GetPageWidthF(page), ph = FPDF_GetPageHeightF(page);
    bool found = false;
    double best_cover = 0, best_dpi = 0;
    int n = FPDFPage_CountObjects(page);
    for (int i = 0; i < n; ++i) {
        FPDF_PAGEOBJECT obj = FPDFPage_GetObject(page, i);
        if (FPDFPageObj_GetType(obj) != FPDF_PAGEOBJ_IMAGE) continue;
        float l, b, r, t;
        FPDF_IMAGEOBJ_METADATA meta{};
        if (!FPDFPageObj_GetBounds(obj, &l, &b, &r, &t)) continue;
        if (!FPDFImageObj_GetImageMetadata(obj, page, &meta)) continue;
        double cover = (static_cast<double>(r) - l) * (static_cast<double>(t) - b) / (pw * ph);
        if (cover < 0.6 || meta.width == 0) continue;
        double dpi = meta.width / ((static_cast<double>(r) - l) / 72.0);
        if (!found || cover > best_cover) { found = true; best_cover = cover; best_dpi = dpi; }
    }
    if (!found) return DEFAULT_DPI;
    return std::min(MAX_DPI, std::max(MIN_DPI, round_even(best_dpi)));
}
}  // namespace

PdfDoc::PdfDoc(const std::string& path) {
    std::lock_guard<std::recursive_mutex> lock(pdf_mutex());
    init_pdfium();
    // 日本語を含むパスでも開けるよう、ファイルを読み込んでから渡す
    data_ = read_file(path);
    doc_ = FPDF_LoadMemDocument64(data_.data(), data_.size(), nullptr);
    if (!doc_) throw std::runtime_error("PDFを開けない: " + path);
}

PdfDoc::~PdfDoc() {
    std::lock_guard<std::recursive_mutex> lock(pdf_mutex());
    if (doc_) FPDF_CloseDocument(static_cast<FPDF_DOCUMENT>(doc_));
}

int PdfDoc::page_count() const {
    std::lock_guard<std::recursive_mutex> lock(pdf_mutex());
    return FPDF_GetPageCount(static_cast<FPDF_DOCUMENT>(doc_));
}

cv::Mat PdfDoc::page_gray(int index, double& dpi) const {
    std::lock_guard<std::recursive_mutex> lock(pdf_mutex());
    FPDF_PAGE page = FPDF_LoadPage(static_cast<FPDF_DOCUMENT>(doc_), index);
    if (!page) throw std::runtime_error("ページを開けない: " + std::to_string(index + 1));
    dpi = native_dpi(page);
    double scale = dpi / 72.0;
    int w = static_cast<int>(std::ceil(FPDF_GetPageWidthF(page) * scale));
    int h = static_cast<int>(std::ceil(FPDF_GetPageHeightF(page) * scale));
    FPDF_BITMAP bmp = FPDFBitmap_CreateEx(w, h, FPDFBitmap_Gray, nullptr, 0);
    FPDFBitmap_FillRect(bmp, 0, 0, w, h, 0xFFFFFFFF);
    FPDF_RenderPageBitmap(bmp, page, 0, 0, w, h, 0, FPDF_ANNOT | FPDF_GRAYSCALE);
    cv::Mat out(h, w, CV_8UC1);
    const unsigned char* src = static_cast<const unsigned char*>(FPDFBitmap_GetBuffer(bmp));
    int stride = FPDFBitmap_GetStride(bmp);
    for (int y = 0; y < h; ++y) std::memcpy(out.ptr(y), src + static_cast<size_t>(y) * stride, w);
    FPDFBitmap_Destroy(bmp);
    FPDF_ClosePage(page);
    return out;
}

}  // namespace sokuryo
