// 見出しと列の役割の対応付け（プロファイル）。試作 profile.py に対応する。
// 初めて見る見出しは同義語から役割を推定して「未確認」として保存する。
// ユーザが確認したものは confirmed=true になり、次回から問い合わせない。
#pragma once
#include <set>
#include <string>
#include <vector>

#include "blocks.h"

namespace sokuryo {

using ojson = nlohmann::ordered_json;

struct ProfileRef {
    std::string id;
    std::vector<std::string> roles;          // NO / NAME / X / Y / IGNORE
    std::vector<std::string> null_names;
    bool confirmed = false;
    std::string recognizer;
};

std::string norm_header(const std::string& s);
int edit_distance(const std::u32string& a, const std::u32string& b);
int edit_distance(const std::string& a, const std::string& b);     // UTF-8 を文字単位で比べる
double similarity(const std::string& a, const std::string& b);
std::string guess_role(const std::string& header);

class ProfileStore {
public:
    explicit ProfileStore(const std::string& path);
    void save() const;
    // ブロックに適用する列の役割を返す
    ProfileRef resolve(const Block& block);

    ojson profiles = ojson::array();

private:
    int match(const std::vector<std::string>& sig, std::vector<int>& mapping) const;
    int match_form(const std::vector<std::string>& sig) const;
    std::string path_;
};

}  // namespace sokuryo
