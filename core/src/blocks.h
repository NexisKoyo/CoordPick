// 座標ブロック抽出（数値整列方式）。試作 blocks.py に対応する。
// OCRで得た文字列領域の並び方から、座標表の塊を見つけて行・列に分解する。
// 画像から見つけた罫線の枠があれば、枠ごとに分けて調べる（図面の中の表、罫線帳票）。
#pragma once
#include <set>
#include <string>
#include <vector>

#include "ocr.h"

namespace sokuryo {

struct Column {
    int x0 = 0, x1 = 0;
    std::string kind;       // decimal / integer / text
    int frac = -1;          // 小数の桁数（最頻値）
    std::string header;
    double fill = 0.0;
};

using Cell = std::vector<const Token*>;

struct Block {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::vector<Column> columns;
    std::vector<std::vector<Cell>> rows;     // rows[r][c] はそのセルの領域の列
    std::vector<double> row_y;
    std::vector<const Token*> header_tokens;
    std::vector<std::string> footer;
    std::set<int> num_cols;                  // 専用認識器の読みを使う列

    std::string cell_text(int r, int c, bool restricted = true) const;
    // もう一方の認識器（汎用）の読み。専用認識器を使っていないセルでは has=false
    std::string cell_alt(int r, int c, bool& has) const;
    // 数値の列（点番号、X、Y、小数の検算列）に専用認識器の読みを使う
    void use_recognizer(const std::vector<std::string>& roles);
};

bool is_decimal(const std::string& s);
bool is_integer(const std::string& s);
int frac_digits(const std::string& s);

// frames: 罫線の枠（なければ空）。枠の中と外は別々に調べる
std::vector<Block> find_blocks(const std::vector<const Token*>& tokens, const std::vector<Frame>& frames = {});
json block_to_json(const Block& b);

}  // namespace sokuryo
