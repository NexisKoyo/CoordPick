// PDFのページをグレースケール画像として取り出す（試作 pdfio.py に対応）。
#pragma once
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace sokuryo {

class PdfDoc {
public:
    explicit PdfDoc(const std::string& path);
    ~PdfDoc();
    PdfDoc(const PdfDoc&) = delete;
    PdfDoc& operator=(const PdfDoc&) = delete;

    int page_count() const;
    // index は0始まり。戻り値はグレースケール画像。dpi に描画解像度を返す
    cv::Mat page_gray(int index, double& dpi) const;

private:
    std::vector<unsigned char> data_;   // PDFium は文書を開いている間このバッファを参照する
    void* doc_ = nullptr;
};

}  // namespace sokuryo
