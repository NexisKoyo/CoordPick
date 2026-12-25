// 共通の小道具。文字列はすべて UTF-8 の std::string で持つ。
#pragma once
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace sokuryo {

using json = nlohmann::json;

// Python の round() と numpy.round は「偶数への丸め」。試作と同じ結果にするためこれを使う
inline double round_even(double x) { return std::nearbyint(x); }
inline int iround(double x) { return static_cast<int>(std::nearbyint(x)); }
inline double round_n(double x, int n) {
    double m = std::pow(10.0, n);
    return std::nearbyint(x * m) / m;
}

std::wstring to_wide(const std::string& s);
std::string to_utf8(const std::wstring& w);
// GPUで動かすのに要るDLLのうち、読み込めないものを並べる（ドライバ、ONNX RuntimeのCUDA用DLL、CUDA、cuDNN）
std::vector<std::string> missing_gpu_dlls();
std::u32string to_u32(const std::string& s);
std::string from_u32(const std::u32string& s);
std::filesystem::path u8path(const std::string& s);

std::vector<unsigned char> read_file(const std::string& path);
std::string read_text(const std::string& path);          // BOM があれば取り除く
void write_text(const std::string& path, const std::string& text);

std::vector<std::string> split(const std::string& s, char sep);
std::string replace_all(std::string s, const std::string& a, const std::string& b);
std::string strip(const std::string& s);                 // 前後の空白を除く
std::string remove_spaces(const std::string& s);         // 半角空白をすべて除く

// '32-150,153' のような指定を0始まりの番号の列にする
std::vector<int> parse_pages(const std::string& spec, int n);

// NFKC 正規化して大文字にする（見出しの照合用）
std::u32string nfkc_upper(const std::string& s);

}  // namespace sokuryo
