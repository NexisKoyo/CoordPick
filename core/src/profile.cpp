#include "profile.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace sokuryo {

namespace {
const double GAP_COST = 0.55;     // 見出しの対応付けで、相手のいない列1つあたりの損失
const double MATCH_MIN = 0.62;    // プロファイルを適用する類似度の下限
const double FORM_MIN = 0.7;      // 見出し全体の文字列で同じ様式とみなす類似度の下限

struct Synonym { const char* role; std::vector<std::string> names; };
const std::vector<Synonym>& synonyms() {
    static const std::vector<Synonym> s = {
        {"NO", {"NO", "NO.", "番号", "点番", "点番号", "測点"}},
        {"NAME", {"NAME", "点名", "点名称", "座標点", "座標名"}},
        {"X", {"X", "XN", "X座標", "X座標値"}},
        {"Y", {"Y", "YN", "Y座標", "Y座標値"}},
    };
    return s;
}

bool is_space(char32_t c) {
    return c == U' ' || (c >= 0x09 && c <= 0x0D) || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000 ||
           (c >= 0x1C && c <= 0x1F);
}

double sim32(const std::u32string& a, const std::u32string& b) {
    if (a.empty() && b.empty()) return 1.0;
    return 1.0 - static_cast<double>(edit_distance(a, b)) / std::max(a.size(), b.size());
}

// 2つの見出し列を順序を保って対応付ける。mapping は sig の各列に対応する ref の列番号（対応なしは -1）。
// OCRの揺れで列が結合・欠落して列数が変わっても、残りの列を正しく対応付けるためのもの
double align(const std::vector<std::string>& sig, const std::vector<std::string>& ref, std::vector<int>& mapping) {
    int n = static_cast<int>(sig.size()), m = static_cast<int>(ref.size());
    const double INF = 1e9;
    std::vector<std::vector<double>> cost(n + 1, std::vector<double>(m + 1, INF));
    std::vector<std::vector<int>> back(n + 1, std::vector<int>(m + 1, 0));
    cost[0][0] = 0.0;
    for (int i = 0; i <= n; ++i)
        for (int j = 0; j <= m; ++j) {
            double c = cost[i][j];
            if (c >= INF) continue;
            if (i < n && j < m) {
                double v = c + 1.0 - similarity(sig[i], ref[j]);
                if (v < cost[i + 1][j + 1]) { cost[i + 1][j + 1] = v; back[i + 1][j + 1] = 0; }
            }
            if (i < n && c + GAP_COST < cost[i + 1][j]) { cost[i + 1][j] = c + GAP_COST; back[i + 1][j] = 1; }
            if (j < m && c + GAP_COST < cost[i][j + 1]) { cost[i][j + 1] = c + GAP_COST; back[i][j + 1] = 2; }
        }
    mapping.assign(n, -1);
    int i = n, j = m;
    while (i > 0 || j > 0) {
        int k = back[i][j];
        if (k == 0) {
            // 似ていない組は対応なしとして扱う
            if (similarity(sig[i - 1], ref[j - 1]) >= 0.5) mapping[i - 1] = j - 1;
            --i; --j;
        } else if (k == 1) {
            --i;
        } else {
            --j;
        }
    }
    return 1.0 - cost[n][m] / std::max({n, m, 1});
}

std::vector<std::string> str_list(const ojson& a) {
    std::vector<std::string> out;
    for (const auto& x : a) out.push_back(x.get<std::string>());
    return out;
}

int index_of(const std::vector<std::string>& v, const std::string& s) {
    auto it = std::find(v.begin(), v.end(), s);
    return it == v.end() ? -1 : static_cast<int>(it - v.begin());
}

// 見出しから役割が決まらない列を、列の中身と位置から推定する。
// - 同じ役割が複数の列に付いた場合は左の列だけ残す。
// - XまたはYが欠けたら、小数桁数が同じで隣り合う小数列の組を X, Y とみなす。
// - 点番号も点名も見出しから決まらないときは、X列より左にある小数でない列を探す。
//   点名・点番号が座標値の右側に来ることはないので、左側だけを見る。
// - 点名の列はあるのに点番号の列がないときは、X列より左の整数の列を点番号とする。
//   free を渡したときは、プロファイルの見出しと対応が付かなかった列だけを対象にする
//   （ユーザが「無視」と決めた列を勝手に使わない）。
std::vector<std::string> fill_xy_by_position(const Block& block, std::vector<std::string> roles, const std::set<int>* free_cols) {
    for (const char* role : {"NO", "NAME", "X", "Y"}) {
        bool seen = false;
        for (auto& r : roles)
            if (r == role) { if (seen) r = "IGNORE"; seen = true; }
    }
    const auto& cols = block.columns;
    int n = static_cast<int>(cols.size());
    int ix = index_of(roles, "X"), iy = index_of(roles, "Y");
    if (ix >= 0 && iy < 0) {
        if (ix + 1 < n && cols[ix + 1].kind == "decimal" && roles[ix + 1] == "IGNORE") roles[ix + 1] = "Y";
    } else if (iy >= 0 && ix < 0) {
        if (iy - 1 >= 0 && cols[iy - 1].kind == "decimal" && roles[iy - 1] == "IGNORE") roles[iy - 1] = "X";
    } else if (ix < 0 && iy < 0) {
        for (int i = 0; i + 1 < n; ++i) {
            const Column& a = cols[i];
            const Column& b = cols[i + 1];
            if (a.kind == "decimal" && b.kind == "decimal" && a.frac == b.frac && roles[i] == "IGNORE" && roles[i + 1] == "IGNORE") {
                roles[i] = "X";
                roles[i + 1] = "Y";
                break;
            }
        }
    }
    ix = index_of(roles, "X");
    if (ix >= 0 && index_of(roles, "NO") < 0 && index_of(roles, "NAME") < 0) {
        for (int i = ix - 1; i >= 0; --i) {
            const Column& c = cols[i];
            if (roles[i] == "IGNORE" && (c.kind == "integer" || c.kind == "text") && c.fill >= 0.5) {
                roles[i] = c.kind == "integer" ? "NO" : "NAME";
                break;
            }
        }
    }
    if (ix >= 0 && index_of(roles, "NO") < 0 && index_of(roles, "NAME") >= 0) {
        for (int i = ix - 1; i >= 0; --i) {
            const Column& c = cols[i];
            if (roles[i] == "IGNORE" && c.kind == "integer" && c.fill >= 0.5 && (!free_cols || free_cols->count(i))) {
                roles[i] = "NO";
                break;
            }
        }
    }
    return roles;
}

std::string flat(const std::vector<std::string>& sig) {
    std::string s;
    for (auto& x : sig) s += x;
    return replace_all(replace_all(s, "(", ""), ")", "");
}

}  // namespace

std::string norm_header(const std::string& s) {
    std::u32string u = nfkc_upper(s), t;
    for (char32_t c : u) if (!is_space(c)) t.push_back(c);
    if (t.size() >= 2 && t.front() == U'(' && t.back() == U')' && std::count(t.begin(), t.end(), U'(') == 1)
        t = t.substr(1, t.size() - 2);
    return from_u32(t);
}

int edit_distance(const std::u32string& a, const std::u32string& b) {
    std::vector<int> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = static_cast<int>(j);
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = static_cast<int>(i);
        for (size_t j = 1; j <= b.size(); ++j)
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] != b[j - 1] ? 1 : 0)});
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

int edit_distance(const std::string& a, const std::string& b) { return edit_distance(to_u32(a), to_u32(b)); }

double similarity(const std::string& a, const std::string& b) { return sim32(to_u32(a), to_u32(b)); }

std::string guess_role(const std::string& header) {
    std::string h = norm_header(header);
    for (const auto& s : synonyms())
        if (std::find(s.names.begin(), s.names.end(), h) != s.names.end()) return s.role;
    // OCRの読み違いを許して照合するのは点番号と点名だけ。X・Yは1文字なので完全一致だけにする
    std::u32string hu = to_u32(h);
    // 添字付きの X1・Y2 など（1行に複数の点を書く計算書）。左の組だけが使われる
    if (hu.size() == 2 && (hu[0] == U'X' || hu[0] == U'Y') && hu[1] >= U'1' && hu[1] <= U'9')
        return hu[0] == U'X' ? "X" : "Y";
    for (const auto& s : synonyms()) {
        std::string role = s.role;
        if (role != "NO" && role != "NAME") continue;
        for (const auto& name : s.names) {
            std::u32string nu = to_u32(name);
            if (nu.size() >= 2 && hu.size() == nu.size() && edit_distance(hu, nu) <= 1) return role;
        }
    }
    return "IGNORE";
}

ProfileStore::ProfileStore(const std::string& path) : path_(path) {
    if (std::filesystem::exists(u8path(path))) profiles = ojson::parse(read_text(path));
}

void ProfileStore::save() const {
    auto parent = u8path(path_).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent);
    write_text(path_, profiles.dump(2));
}

// 見出しが十分似ているプロファイルの番号と、列の対応を返す。確認済みのものを優先する
int ProfileStore::match(const std::vector<std::string>& sig, std::vector<int>& mapping) const {
    int best = -1;
    bool best_conf = false;
    double best_score = 0;
    for (int k = 0; k < static_cast<int>(profiles.size()); ++k) {
        const auto& p = profiles[k];
        std::vector<int> mp;
        double score = align(sig, str_list(p["header_signature"]), mp);
        if (score < MATCH_MIN) continue;
        bool conf = p.value("confirmed", false);
        if (best < 0 || conf > best_conf || (conf == best_conf && score > best_score)) {
            best = k; best_conf = conf; best_score = score; mapping = mp;
        }
    }
    return best;
}

// 見出し全体をつなげた文字列が、確認済みのプロファイルと十分似ていればその番号を返す。
// かすれた原稿では隣の見出しが1つの領域に連結し（'(NAME) (X)' など）、列ごとの対応付けが
// 成り立たなくなる。それでも同じ様式の帳票であることは、見出し全体の文字列から分かる
int ProfileStore::match_form(const std::vector<std::string>& sig) const {
    std::string cur = flat(sig);
    int best = -1;
    double best_sc = 0;
    for (int k = 0; k < static_cast<int>(profiles.size()); ++k) {
        const auto& p = profiles[k];
        if (!p.value("confirmed", false)) continue;
        double sc = similarity(cur, flat(str_list(p["header_signature"])));
        if (sc >= FORM_MIN && (best < 0 || sc > best_sc)) { best = k; best_sc = sc; }
    }
    return best;
}

ProfileRef ProfileStore::resolve(const Block& block) {
    std::vector<std::string> sig;
    bool any = false;
    for (const auto& c : block.columns) {
        sig.push_back(norm_header(c.header));
        any |= !sig.back().empty();
    }
    auto guessed = [&]() {
        std::vector<std::string> roles;
        for (const auto& c : block.columns) roles.push_back(c.header.empty() ? "IGNORE" : guess_role(c.header));
        return roles;
    };
    auto names = [](const ojson& p) { return p.contains("null_names") ? str_list(p["null_names"]) : std::vector<std::string>{}; };
    if (any) {
        std::vector<int> mapping;
        int m = match(sig, mapping);
        int form = (m >= 0 && profiles[m].value("confirmed", false)) ? -1 : match_form(sig);
        if (form >= 0) {
            // 様式は分かったが列の対応が取れない。役割は見出しと列の中身から決め直す
            auto& p = profiles[form];
            p["seen"] = p.value("seen", 0) + 1;
            return {p["id"].get<std::string>(), fill_xy_by_position(block, guessed(), nullptr), names(p), true,
                    p.value("recognizer", std::string())};
        }
        if (m >= 0) {
            auto& p = profiles[m];
            std::vector<std::string> proles = str_list(p["roles"]), roles;
            std::set<int> free_cols;
            for (int i = 0; i < static_cast<int>(mapping.size()); ++i) {
                roles.push_back(mapping[i] >= 0 ? proles[mapping[i]] : "IGNORE");
                if (mapping[i] < 0) free_cols.insert(i);
            }
            p["seen"] = p.value("seen", 0) + 1;
            return {p["id"].get<std::string>(), fill_xy_by_position(block, roles, &free_cols), names(p),
                    p.value("confirmed", false), p.value("recognizer", std::string())};
        }
    }
    std::vector<std::string> roles = fill_xy_by_position(block, guessed(), nullptr);
    ProfileRef ref;
    ref.roles = roles;
    ref.null_names = {"KOUTEN"};
    if (any && index_of(roles, "X") >= 0 && index_of(roles, "Y") >= 0) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "auto-%03d", static_cast<int>(profiles.size()) + 1);
        ref.id = buf;
        ojson p;
        p["id"] = ref.id;
        p["header_signature"] = sig;
        p["roles"] = roles;
        p["null_names"] = ref.null_names;
        p["confirmed"] = false;
        p["seen"] = 1;
        profiles.push_back(p);
    } else {
        ref.id = "none";      // 見出しがない、または座標列を特定できない。登録しない
    }
    return ref;
}

}  // namespace sokuryo
