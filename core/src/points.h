// セルの文字列から点の一覧を作る（正規化）と、重複チェック。試作 points.py に対応する。
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "blocks.h"
#include "profile.h"
#include "verify.h"

namespace sokuryo {

struct Point {
    std::string pdf;
    int page = 0, block = 0, row = 0;
    std::string no, name_raw, name, x, y, x_raw, y_raw;
    bool closing = false;                 // 表の最終行に始点が繰り返されたもの
    std::vector<std::string> errors, warnings;
    std::string x_status = UNCHECKED, y_status = UNCHECKED;
    std::string x_ocr, y_ocr;             // 検算で訂正する前の読み（訂正したときだけ）
    std::string match;                    // 同一点の照合の結果
    bool split = false;                   // 認識器の間で読みが割れた項目がある
    double no_conf = 1.0;                 // 専用認識器が点番号を読んだときの確信度
    bool excluded = false;                // 人が「CSVに出さない」とした行
    bool confirmed = false;               // 人が「この行は正しい」と確認した行
    bool manual = false;                  // 人が値を直した行

    // CSVに出し、重複チェックと照合の対象にする行か
    bool use() const { return errors.empty() && !closing && !excluded; }

    bool ok() const { return errors.empty(); }
    std::string key_xy() const;           // 数値として等しい座標は同じ文字列になる
    json to_json() const;
};

// '+730.001' '-8,543.937' '967,77' '=6932.07' などを '-8543.937' の形にそろえる。読めなければ空
std::optional<std::string> normalize_number(const std::string& s);

std::vector<Point> block_points(const Block& block, const ProfileRef& profile, const std::string& pdf, int page,
                                int block_index, const VerifyResult* ver);

// 人の修正を1行に反映する。c は {"no","name","x","y","exclude","confirmed","x_raw","y_raw"} のうち必要なもの。
// x_raw / y_raw が今の読みと違うとき（OCRをやり直して行がずれたなど）は反映せず false を返す
bool apply_correction(Point& p, const json& c, const std::vector<std::string>& null_names);

// 重複チェック。点名・点番号は文字列の完全一致、座標はXとYの両方が完全一致（10進数で比較）
json check_duplicates(const std::vector<Point>& points);

}  // namespace sokuryo
