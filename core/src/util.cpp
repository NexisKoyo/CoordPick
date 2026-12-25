#include "util.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include <windows.h>

namespace sokuryo {

std::vector<std::string> missing_gpu_dlls() {
    std::vector<std::string> miss;
    auto loadable = [](const wchar_t* name) {
        HMODULE h = LoadLibraryExW(name, nullptr, 0);
        if (!h) return false;
        FreeLibrary(h);
        return true;
    };
    // ドライバ。なければNVIDIAのドライバが入っていない
    if (!loadable(L"nvcuda.dll")) miss.push_back("nvcuda.dll（NVIDIAのドライバ）");
    // ONNX Runtime のCUDA用DLLは onnxruntime.dll と同じフォルダから読まれる
    wchar_t buf[MAX_PATH] = {};
    HMODULE ort = GetModuleHandleW(L"onnxruntime.dll");
    if (ort && GetModuleFileNameW(ort, buf, MAX_PATH)) {
        std::filesystem::path dir = std::filesystem::path(buf).parent_path();
        for (const wchar_t* n : {L"onnxruntime_providers_shared.dll", L"onnxruntime_providers_cuda.dll"})
            if (!std::filesystem::exists(dir / n)) miss.push_back(to_utf8(n) + "（GPU追加パック）");
    }
    for (const wchar_t* n : {L"cudart64_13.dll", L"cublas64_13.dll", L"cublasLt64_13.dll", L"cufft64_12.dll",
                             L"cudnn64_9.dll", L"cudnn_graph64_9.dll", L"cudnn_ops64_9.dll", L"cudnn_cnn64_9.dll"})
        if (!loadable(n)) miss.push_back(to_utf8(n) + "（GPU追加パックの gpu フォルダ）");
    return miss;
}

std::wstring to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::u32string to_u32(const std::string& s) {
    std::u32string out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        char32_t cp;
        int len;
        if (c < 0x80) { cp = c; len = 1; }
        else if ((c >> 5) == 0x6) { cp = c & 0x1F; len = 2; }
        else if ((c >> 4) == 0xE) { cp = c & 0x0F; len = 3; }
        else if ((c >> 3) == 0x1E) { cp = c & 0x07; len = 4; }
        else { cp = 0xFFFD; len = 1; }
        for (int k = 1; k < len && i + k < s.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        out.push_back(cp);
        i += len;
    }
    return out;
}

std::string from_u32(const std::u32string& s) {
    std::string out;
    for (char32_t cp : s) {
        if (cp < 0x80) out.push_back(static_cast<char>(cp));
        else if (cp < 0x800) { out.push_back(static_cast<char>(0xC0 | (cp >> 6))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
        else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

std::filesystem::path u8path(const std::string& s) { return std::filesystem::path(to_wide(s)); }

std::vector<unsigned char> read_file(const std::string& path) {
    std::ifstream f(u8path(path), std::ios::binary);
    if (!f) throw std::runtime_error("ファイルを開けない: " + path);
    return std::vector<unsigned char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::string read_text(const std::string& path) {
    auto b = read_file(path);
    size_t off = (b.size() >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) ? 3 : 0;
    return std::string(b.begin() + off, b.end());
}

void write_text(const std::string& path, const std::string& text) {
    std::ofstream f(u8path(path), std::ios::binary);
    if (!f) throw std::runtime_error("ファイルに書けない: " + path);
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t p = s.find(sep, start);
        if (p == std::string::npos) { out.push_back(s.substr(start)); break; }
        out.push_back(s.substr(start, p - start));
        start = p + 1;
    }
    return out;
}

std::string replace_all(std::string s, const std::string& a, const std::string& b) {
    if (a.empty()) return s;
    size_t p = 0;
    while ((p = s.find(a, p)) != std::string::npos) { s.replace(p, a.size(), b); p += b.size(); }
    return s;
}

std::string strip(const std::string& s) {
    const char* ws = " \t\r\n\f\v";
    size_t a = s.find_first_not_of(ws);
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(ws);
    return s.substr(a, b - a + 1);
}

std::string remove_spaces(const std::string& s) {
    std::string out;
    for (char c : s) if (c != ' ') out.push_back(c);
    return out;
}

// プリンターのページ指定と同じ書き方。"1-5,100-" は「1〜5ページと100ページ以降」、"-3" は「3ページまで」。
// 空欄は全ページ。結果はページ順で、同じページは1回だけ。
std::vector<int> parse_pages(const std::string& spec0, int n) {
    std::string spec;
    for (char c : spec0)
        if (c != ' ' && c != '\t' && c != '(' && c != ')') spec += c;
    std::vector<bool> on(n > 0 ? n : 0, spec.empty());
    auto num = [&](const std::string& s, int def) {
        if (s.empty()) return def;
        for (char c : s)
            if (c < '0' || c > '9') throw std::runtime_error("ページ指定を読めない: " + spec0);
        return s.size() > 8 ? 99999999 : std::stoi(s);
    };
    for (const auto& part : split(spec, ',')) {
        if (part.empty()) continue;
        size_t d = part.find('-');
        int a, b;
        if (d == std::string::npos) a = b = num(part, 0);
        else { a = num(part.substr(0, d), 1); b = num(part.substr(d + 1), n); }
        for (int p = std::max(a, 1); p <= std::min(b, n); ++p) on[p - 1] = true;
    }
    std::vector<int> out;
    for (int i = 0; i < n; ++i) if (on[i]) out.push_back(i);
    return out;
}

std::u32string nfkc_upper(const std::string& s) {
    std::wstring w = to_wide(s);
    if (w.empty()) return {};
    int n = NormalizeString(NormalizationKC, w.data(), static_cast<int>(w.size()), nullptr, 0);
    std::wstring norm(n > 0 ? n : 0, L'\0');
    if (n > 0) {
        n = NormalizeString(NormalizationKC, w.data(), static_cast<int>(w.size()), norm.data(), n);
        norm.resize(n > 0 ? n : 0);
    }
    if (norm.empty()) norm = w;
    std::wstring up(norm.size(), L'\0');
    int m = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, norm.data(), static_cast<int>(norm.size()),
                          up.data(), static_cast<int>(up.size()), nullptr, nullptr, 0);
    if (m > 0) up.resize(m); else up = norm;
    return to_u32(to_utf8(up));
}

}  // namespace sokuryo
