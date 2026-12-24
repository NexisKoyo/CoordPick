// 手書きの記入枠の帳票（1桁ごとのマスに手で数字を書く成果簿）の読み取り。試作 proto/hw に対応。
// 罫線の格子から行とX・Yの記入枠を見つけ、罫線を消して数字を1つずつ拾い、手書き数字の認識器で読む。
#pragma once
#include <memory>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "ocr.h"

namespace sokuryo {

// 手書き数字1文字の認識器（28x28、数字10種＋数字でないもの）
class HwDigits {
public:
    HwDigits(const std::string& model_path, bool use_gpu);
    // tiles: 28x28 の CV_32F（インクが1）。戻り値: 各画像のクラス（0〜9、10は数字でない）と確信度
    std::vector<std::pair<int, double>> classify(const std::vector<cv::Mat>& tiles);

private:
    std::unique_ptr<Ort::Session> sess_;
    std::string inp_, out_;
};

struct HwField {
    std::string value;      // 「-7998.26」の形。読めなければ空
    cv::Rect box;           // 元の画像での範囲（符号欄を含む）
};

struct HwRow {
    HwField x, y;
    cv::Rect name_cell;     // 点名欄（元の画像での範囲）
};

struct HwForm {
    bool found = false;
    cv::Rect area;              // 表の範囲（見出しを置く帯を含む。元の画像の座標）
    cv::Rect header;            // 見出しを置く帯
    std::vector<HwRow> rows;
    std::vector<int> row_y;     // 行の境界（元の画像のY）
    int sep_x = 0, sep_y = 0;   // 点名とX、XとYの区切りのX
};

// ページが手書きの記入枠の帳票なら読む。そうでなければ found=false
HwForm read_hw_form(const cv::Mat& gray, double dpi, HwDigits& model);
// 記入枠の帳票かどうかだけ調べる（認識器を読み込む前の判定用）
bool is_hw_form(const cv::Mat& gray, double dpi);

}  // namespace sokuryo
