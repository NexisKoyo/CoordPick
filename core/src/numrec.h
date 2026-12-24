// 数値列の専用認識器（試作 numrec.py に対応）。
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "ocr.h"

namespace sokuryo {

class NumRecognizer {
public:
    NumRecognizer(const std::string& model_path, bool use_gpu);
    // tokens の num / num_conf を埋める。num_conf は各文字の確率の最小値
    void recognize(const cv::Mat& gray, std::vector<Token*>& tokens);

private:
    std::unique_ptr<Ort::Session> sess_;
    std::string inp_, out_;
    std::string chars_;
    int height_ = 32, stride_ = 4;
};

// 専用認識器にかける領域か。既製OCRの読みの半分以上が数字のもの
bool looks_numeric(const std::string& ascii);

}  // namespace sokuryo
