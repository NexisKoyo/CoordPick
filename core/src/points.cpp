#include "points.h"
#include <cmath>
#include <cstdio>

#include <algorithm>
#include <map>

#include "decimal.h"

namespace sokuryo {

namespace {
const double NO_CONF_MIN = 0.99;    // 専用認識器の点番号の読みを、汎用OCRと食い違っても黙って採用する確信度

std::string normalize_label(const std::string& s) { return strip(remove_spaces(s)); }

bool all_digits(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// KOUTEN など「空欄と同じ」とみなす点名か。かすれによる読み違いを2文字まで許す
bool is_null_name(const std::string& s, const std::vector<std::string>& null_names) {
    std::string u = s;
    for (auto& c : u) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    std::u32string uu = to_u32(u);
    for (const auto& n : null_names) {
        std::u32string nu = to_u32(n);
        int dl = std::abs(static_cast<int>(uu.size()) - static_cast<int>(nu.size()));
        if (u == n || (nu.size() >= 5 && dl <= 1 && edit_distance(uu, nu) <= 2)) return true;
    }
    return false;
}

// 列 c のうち、幅がほぼ同じ他のセルと文字数が違う行の番号を返す。
// 数字の幅はほぼ一定なので、同じ幅なら同じ文字数になるはず
std::vector<int> odd_length_rows(const Block& block, int c) {
    struct Item { int r, w, n; };
    std::vector<Item> items;
    for (int r = 0; r < static_cast<int>(block.rows.size()); ++r) {
        const Cell& cell = block.rows[r][c];
        if (cell.size() != 1) continue;
        int n = static_cast<int>(remove_spaces(cell[0]->ascii).size());
        if (n) items.push_back({r, cell[0]->x1 - cell[0]->x0, n});
    }
    std::vector<int> odd;
    for (const auto& it : items) {
        std::map<int, int> peers;
        int total = 0;
        for (const auto& q : items)
            if (q.r != it.r && std::abs(q.w - it.w) <= 0.08 * it.w) { peers[q.n]++; ++total; }
        if (total < 2) continue;
        int best = 0;
        for (auto& [n, cnt] : peers) best = std::max(best, cnt);
        // 最多の文字数が2件以上あり、この行と同じ文字数の行が1つもない
        if (best >= 2 && !peers.count(it.n)) odd.push_back(it.r);
    }
    return odd;
}

int role_col(const std::vector<std::string>& roles, const char* role) {
    auto it = std::find(roles.begin(), roles.end(), role);
    return it == roles.end() ? -1 : static_cast<int>(it - roles.begin());
}

// 現れた順を保つグループ分け
template <class K>
struct Groups {
    std::vector<std::pair<K, std::vector<const Point*>>> items;
    std::map<K, size_t> index;
    void add(const K& k, const Point* p) {
        auto it = index.find(k);
        if (it == index.end()) { index[k] = items.size(); items.push_back({k, {p}}); }
        else items[it->second].second.push_back(p);
    }
};

std::string where(const Point* p) {
    return "p" + std::to_string(p->page) + "-b" + std::to_string(p->block) + "-r" + std::to_string(p->row);
}

// 座標値の表示。先頭の余分な0は落とす（試作の Decimal の文字列表現と同じ）
std::string shown(const std::string& v) {
    auto d = Dec::parse(v);
    if (!d) return v;
    size_t dot = v.find('.');
    auto s = format(*d, dot == std::string::npos ? 0 : static_cast<int>(v.size() - dot - 1));
    if (!s) return v;
    return (v[0] == '-' && (*s)[0] != '-') ? "-" + *s : *s;
}

json where_list(const std::vector<const Point*>& g) {
    json a = json::array();
    for (auto p : g) a.push_back(where(p));
    return a;
}

}  // namespace

std::string Point::key_xy() const {
    auto a = Dec::parse(x), b = Dec::parse(y);
    return (a ? canonical(*a) : x) + "," + (b ? canonical(*b) : y);
}

json Point::to_json() const {
    return {{"pdf", pdf}, {"page", page}, {"block", block}, {"row", row}, {"no", no}, {"name_raw", name_raw},
            {"name", name}, {"x", x}, {"y", y}, {"x_raw", x_raw}, {"y_raw", y_raw}, {"closing", closing},
            {"errors", errors}, {"warnings", warnings}, {"x_status", x_status}, {"y_status", y_status},
            {"x_ocr", x_ocr}, {"y_ocr", y_ocr}, {"match", match}, {"split", split}, {"no_conf", no_conf},
            {"excluded", excluded}, {"confirmed", confirmed}, {"manual", manual}};
}

std::optional<std::string> normalize_number(const std::string& s0) {
    // 最後に現れる区切り記号を小数点とみなし、それより前の区切りは桁区切りとして捨てる
    std::string s = remove_spaces(s0);
    if (s.empty()) return std::nullopt;
    std::string sign;
    if (s[0] == '-' || s[0] == '=' || s[0] == '~') { sign = "-"; s = s.substr(1); }
    else if (s[0] == '+') s = s.substr(1);
    while (s.find("..") != std::string::npos) s = replace_all(s, "..", ".");
    size_t a = s.rfind('.'), b = s.rfind(',');
    int last = std::max(a == std::string::npos ? -1 : static_cast<int>(a), b == std::string::npos ? -1 : static_cast<int>(b));
    if (last < 0) return std::nullopt;
    std::string intpart, frac = s.substr(last + 1);
    for (int i = 0; i < last; ++i) if (s[i] != '.' && s[i] != ',') intpart.push_back(s[i]);
    auto digits = [](const std::string& t) {
        return !t.empty() && std::all_of(t.begin(), t.end(), [](char c) { return c >= '0' && c <= '9'; });
    };
    if (!digits(intpart) || !digits(frac)) return std::nullopt;
    return sign + intpart + "." + frac;
}

std::vector<Point> block_points(const Block& block, const ProfileRef& profile, const std::string& pdf, int page,
                                int block_index, const VerifyResult* ver) {
    const auto& roles = profile.roles;
    int c_no = role_col(roles, "NO"), c_name = role_col(roles, "NAME"), c_x = role_col(roles, "X"), c_y = role_col(roles, "Y");
    std::vector<Point> pts;
    if (c_x < 0 || c_y < 0) return pts;
    for (int r = 0; r < static_cast<int>(block.rows.size()); ++r) {
        Point p;
        p.pdf = pdf; p.page = page; p.block = block_index; p.row = r + 1;
        p.x_raw = block.cell_text(r, c_x);
        p.y_raw = block.cell_text(r, c_y);
        if (c_no >= 0) {
            p.no = normalize_label(block.cell_text(r, c_no));
            if (block.num_cols.count(c_no)) {
                bool any = false;
                double mn = 1e9;
                for (auto t : block.rows[r][c_no]) if (!t->num.empty()) { any = true; mn = std::min(mn, t->num_conf); }
                if (any) p.no_conf = mn;
            }
        }
        if (c_name >= 0) p.name_raw = normalize_label(block.cell_text(r, c_name));
        std::string name = is_null_name(p.name_raw, profile.null_names) ? "" : p.name_raw;
        p.name = name.empty() ? p.no : name;
        std::optional<std::string> x = normalize_number(p.x_raw), y = normalize_number(p.y_raw);
        if (ver) {
            p.x_status = ver->x_status[r];
            p.y_status = ver->y_status[r];
            if (p.x_status == CORRECTED) { p.x_ocr = x ? *x : p.x_raw; x = ver->x[r]; }
            if (p.y_status == CORRECTED) { p.y_ocr = y ? *y : p.y_raw; y = ver->y[r]; }
            if (p.x_status == CONFLICT) p.warnings.push_back("Xが検算と合わない");
            if (p.y_status == CONFLICT) p.warnings.push_back("Yが検算と合わない");
        }
        if (!x) p.errors.push_back("Xを数値として読めない");
        if (!y) p.errors.push_back("Yを数値として読めない");
        p.x = x ? *x : "";
        p.y = y ? *y : "";
        if (p.name.empty()) p.errors.push_back("点番号も点名もない");
        // 合議: 2つの認識器の読みが食い違うセルを知らせる（検算で決着したX・Yは除く）。
        // 点番号は、専用認識器の確信度が高ければ知らせない。実測では食い違いの大半で専用認識器が正しく、
        // 残りは同一点の照合で拾えるので、全部に警告を出すと確認の手間だけが増える
        struct R { const char* role; int col; const std::string* st; };
        static const std::string none;
        for (const R& q : {R{"NO", c_no, &none}, R{"X", c_x, &p.x_status}, R{"Y", c_y, &p.y_status}}) {
            if (q.col < 0 || *q.st == VERIFIED || *q.st == CORRECTED) continue;
            bool has = false;
            std::string alt = block.cell_alt(r, q.col, has);
            if (!has) continue;
            std::string cur = block.cell_text(r, q.col);
            bool is_no = std::string(q.role) == "NO";
            bool same = is_no ? normalize_label(alt) == normalize_label(cur) : normalize_number(alt) == normalize_number(cur);
            if (!same && !(is_no && p.no_conf >= NO_CONF_MIN)) {
                p.warnings.push_back(std::string(is_no ? "点番号" : q.role) + "の読みが認識器の間で割れている: 専用=" + cur + " 汎用=" + alt);
                p.split = true;
            }
        }
        // 手書きの記入枠から読んだ値は、検算の手がかりがなく読み誤りも多いので、すべて確認の対象にする。
        // 項目名で始めてあるので、人がその項目を直せば消える（確認済みにしても消える）
        for (auto [role, c] : {std::pair<const char*, int>{"X", c_x}, std::pair<const char*, int>{"Y", c_y}}) {
            bool hw = false, unread = false;
            for (auto t : block.rows[r][c]) { hw |= t->hw; unread |= t->hw && t->conf == 0.0; }
            if (unread) {
                // 読めなかった側に置いた仮の値。値は空にして、入力を求める
                p.errors.push_back(std::string(role) + "を読めなかった（手書き。原稿を見て入力する）");
                (c == c_x ? p.x : p.y).clear();
                (c == c_x ? p.x_raw : p.y_raw).clear();
            } else if (hw) {
                p.warnings.push_back(std::string(role) + "は手書きの読み（原稿と見比べて確かめる）");
            }
        }
        pts.push_back(std::move(p));
    }
    // 文字数と幅の食い違い: 同じ列で幅がほぼ同じなのに文字数が違うセルは、
    // 余分な線を数字として読んだ（または文字を落とした）疑いがある
    for (auto [role, c] : {std::pair<const char*, int>{"X", c_x}, std::pair<const char*, int>{"Y", c_y}})
        for (int r : odd_length_rows(block, c))
            pts[r].warnings.push_back(std::string(role) + "の文字数が同じ幅の他の行と合わない（余分な線の誤読の疑い）");
    // 上位の桁の省略: 手書きの表などでは、上位の桁（と負号）を最初の行にだけ書き、後の行では省くことがある
    // （-6541.511 の次が 555.555 で、意味は -6555.555）。整数部の桁数が列で最も多い行を基準にし、
    // それより後ろの桁の少ない行について、基準の上位の桁を補った値のほうが基準にずっと近ければ知らせる。
    // 値がばらついているだけの表（0をまたぐX、順不同の点）を拾わないよう、基準の行が少ない（全体の1/4以下。
    // 省略する表では書き直すのは上位の桁が変わるときだけ）ことと、直前の行（補ったとみなした値）に
    // 10倍以上近づくことを条件にする。
    // 補うのは人がする（画面の「上位の桁を補う」）。警告は項目名で始めるので、直せば消える
    for (int k = 0; k < 2; ++k) {
        auto val = [&](Point& p) -> std::string& { return k == 0 ? p.x : p.y; };
        auto status = [&](Point& p) -> std::string& { return k == 0 ? p.x_status : p.y_status; };
        auto int_len = [](const std::string& v) {
            size_t a = v[0] == '-' ? 1 : 0, d = v.find('.');
            return static_cast<int>((d == std::string::npos ? v.size() : d) - a);
        };
        int most = 0;
        for (auto& p : pts) if (!val(p).empty()) most = std::max(most, int_len(val(p)));
        int n_long = 0, n_all = 0;
        for (auto& p : pts) if (!val(p).empty()) { ++n_all; n_long += int_len(val(p)) == most; }
        if (n_all < 3 || n_long > std::max(1, n_all / 4)) continue;
        const Point* ref = nullptr;
        double prev = 0;
        for (auto& p : pts) {
            const std::string& v = val(p);
            if (v.empty()) continue;
            int n = int_len(v);
            if (n == most) { ref = &p; prev = std::stod(v); continue; }
            if (!ref || v[0] == '-' || status(p) == VERIFIED || status(p) == CORRECTED) continue;
            const std::string& rv = k == 0 ? ref->x : ref->y;
            double r = std::stod(rv), a = std::stod(v), unit = std::pow(10.0, n);
            double upper = std::floor(std::fabs(r) / unit) * unit;
            double merged = (r < 0 ? -1 : 1) * (upper + a);
            bool hit = std::fabs(merged - prev) * 10 < std::fabs(a - prev);
            prev = hit ? merged : a;
            if (hit) {
                char buf[64];
                std::snprintf(buf, sizeof buf, "%.0f", (r < 0 ? -1 : 1) * upper);
                p.warnings.push_back(std::string(k == 0 ? "X" : "Y") + "の上位の桁が省略されている疑い（上の行は " + rv + "。" + buf + " を補うと近い値になる）");
            }
        }
    }
    // 点番号の形: 列の大半が同じ桁数の数字なのに、桁数が違う・数字以外が混ざる行は読み誤りの疑い
    if (c_no >= 0) {
        std::map<int, int> cnt;
        int total = 0;
        for (auto& p : pts) if (all_digits(p.no)) { cnt[static_cast<int>(p.no.size())]++; ++total; }
        if (total >= 3) {
            int common = 0, bn = 0;
            for (auto& [len, n] : cnt) if (n > bn) { common = len; bn = n; }
            if (bn >= 0.7 * pts.size())
                for (auto& p : pts)
                    if (!p.no.empty() && (!all_digits(p.no) || static_cast<int>(p.no.size()) != common))
                        p.warnings.push_back("点番号の形が他の行と違う（他は数字" + std::to_string(common) + "桁）");
        }
    }
    // 閉合行: 最終行が先頭行と同じ点
    if (pts.size() >= 3 && pts.front().ok() && pts.back().ok()) {
        const Point& a = pts.front();
        Point& b = pts.back();
        if (a.name == b.name && a.key_xy() == b.key_xy()) b.closing = true;
    }
    // 検算列が最終行だけ空の表も、最終行は始点の繰り返し
    if (ver && ver->closing && !pts.empty()) pts.back().closing = true;
    return pts;
}

bool apply_correction(Point& p, const json& c, const std::vector<std::string>& null_names) {
    auto str = [&](const char* k) -> std::optional<std::string> {
        if (!c.contains(k) || !c[k].is_string()) return std::nullopt;
        return c[k].get<std::string>();
    };
    if (auto v = str("x_raw"); v && *v != p.x_raw) return false;
    if (auto v = str("y_raw"); v && *v != p.y_raw) return false;
    std::vector<std::string> fixed;     // 直した項目の警告は消す（警告は項目名で始まる）
    if (auto v = str("no")) { p.no = normalize_label(*v); fixed.push_back("点番号"); }
    if (auto v = str("name")) { p.name_raw = normalize_label(*v); fixed.push_back("点名"); }
    if (!fixed.empty()) {
        std::string name = is_null_name(p.name_raw, null_names) ? "" : p.name_raw;
        p.name = name.empty() ? p.no : name;
        p.manual = true;
    }
    if (auto v = str("x"))
        if (auto x = normalize_number(*v)) { p.x = *x; p.x_status = MANUAL; p.manual = true; fixed.push_back("X"); }
    if (auto v = str("y"))
        if (auto y = normalize_number(*v)) { p.y = *y; p.y_status = MANUAL; p.manual = true; fixed.push_back("Y"); }
    p.errors.clear();
    if (p.x.empty()) p.errors.push_back("Xを数値として読めない");
    if (p.y.empty()) p.errors.push_back("Yを数値として読めない");
    if (p.name.empty()) p.errors.push_back("点番号も点名もない");
    std::vector<std::string> keep;
    for (auto& w : p.warnings) {
        bool drop = false;
        for (auto& f : fixed) drop |= w.rfind(f, 0) == 0;
        if (!drop) keep.push_back(w);
    }
    p.warnings = keep;
    p.excluded = c.value("exclude", false);
    p.confirmed = c.value("confirmed", false);
    if (p.confirmed) p.warnings.clear();
    return true;
}

json check_duplicates(const std::vector<Point>& points) {
    // 閉合行は対象から外す
    Groups<std::string> by_name, by_no, by_xy;
    for (const auto& p : points) {
        if (!p.use()) continue;
        by_name.add(p.name, &p);
        if (!p.no.empty()) by_no.add(p.no, &p);
        by_xy.add(p.key_xy(), &p);
    }
    json exact = json::array(), name_conflict = json::array(), no_conflict = json::array(), xy_dup = json::array();
    for (auto& [name, group] : by_name.items) {
        Groups<std::string> coords;
        for (auto p : group) coords.add(p->key_xy(), p);
        for (auto& [xy, g] : coords.items)
            if (g.size() > 1)
                exact.push_back({{"name", name}, {"x", shown(g[0]->x)}, {"y", shown(g[0]->y)}, {"count", g.size()}, {"where", where_list(g)}});
        if (coords.items.size() > 1) {
            json variants = json::array();
            for (auto& [xy, g] : coords.items)
                variants.push_back({{"x", shown(g[0]->x)}, {"y", shown(g[0]->y)}, {"count", g.size()}, {"where", where_list(g)}});
            name_conflict.push_back({{"name", name}, {"variants", variants}});
        }
    }
    for (auto& [no, group] : by_no.items) {
        Groups<std::string> variants;
        for (auto p : group) variants.add(p->name + "\x1f" + p->key_xy(), p);
        if (variants.items.size() > 1) {
            json vs = json::array();
            for (auto& [k, g] : variants.items)
                vs.push_back({{"name", g[0]->name}, {"x", shown(g[0]->x)}, {"y", shown(g[0]->y)}, {"count", g.size()}, {"where", where_list(g)}});
            no_conflict.push_back({{"no", no}, {"variants", vs}});
        }
    }
    for (auto& [xy, group] : by_xy.items) {
        std::set<std::string> names;
        for (auto p : group) names.insert(p->name);
        if (names.size() > 1)
            xy_dup.push_back({{"x", shown(group[0]->x)}, {"y", shown(group[0]->y)}, {"names", names}, {"where", where_list(group)}});
    }
    return {{"exact", exact}, {"name_conflict", name_conflict}, {"no_conflict", no_conflict}, {"xy_duplicate", xy_dup}};
}

}  // namespace sokuryo
