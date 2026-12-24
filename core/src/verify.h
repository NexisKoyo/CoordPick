// 検算による検証と訂正（設計書 6.5）、同一点の照合（6.6）。試作 verify.py に対応する。
//
// 座標表には、座標から計算した列（座標差、倍面積、辺長など）が付いていることが多い。
// どの列がどの式かは帳票ごとに違うので、式の候補を実データに当てはめて、
// 多くの行で成り立つものをその列の式として採用する。
#pragma once
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "blocks.h"

namespace sokuryo {

struct Point;

// 検算の状態
inline const char* const VERIFIED = "verified";      // 検算済: 厳密な式が成り立つ
inline const char* const CORRECTED = "corrected";    // 検算で訂正: OCRの読みを直したら式が成り立った
inline const char* const CONSISTENT = "consistent";  // 辺長など、許容差つきの式とだけ合う
inline const char* const CONFLICT = "conflict";      // 検算不一致
inline const char* const UNCHECKED = "unchecked";    // 検算できる列がない
inline const char* const MATCHED = "matched";        // 他の表で検算済の同じ点と座標が一致する

inline const char* const MANUAL = "manual";          // 人が値を直した

// 状態の表示名（報告書に出す順）
const std::vector<std::pair<std::string, std::string>>& status_labels();

// 検算で値が確かめられたセル。専用認識器の学習データに使う（設計書 6.3）
struct TrustedCell { int row = 0, col = 0; std::string value; };

struct VerifyResult {
    std::vector<std::optional<std::string>> x, y;     // 行ごとの値（訂正後）。読めなければ空
    std::vector<std::string> x_status, y_status;
    bool closing = false;                             // 最終行が始点の繰り返し
    std::vector<std::pair<int, std::string>> formulas;   // 列番号 -> 式の名前
    std::vector<std::pair<int, std::string>> offsets;    // X列からの列のずれ -> 式の名前
    bool cyclic = false;
    std::vector<TrustedCell> trusted;
};

using Prefer = std::map<int, std::string>;     // X列からの列のずれ -> 式の名前

// X・Y の列がない、または3行未満の表では検算しない（空を返す）
std::optional<VerifyResult> verify_block(const Block& block, const std::vector<std::string>& roles,
                                         const Prefer* prefer = nullptr);

struct CrossStat { int coord_outlier = 0, label_split = 0, agree = 0, matched = 0; };
// 同じ点が複数の場所に出ているときの食い違いを調べ、警告を付ける。値は書き換えない
CrossStat cross_check(std::vector<Point>& points);

}  // namespace sokuryo
