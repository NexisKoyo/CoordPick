#include "verify.h"

#include <algorithm>
#include <regex>
#include <unordered_set>

#include "decimal.h"
#include "points.h"

namespace sokuryo {

namespace {

const std::regex RE_LEADING(R"(^\s*([+\-=~]?\d+(?:\s?[.,]\s?\d+)+))");

using OptStr = std::optional<std::string>;
enum Tri { T_NONE = -1, T_FALSE = 0, T_TRUE = 1 };

const int KX = -1, KY = -2;      // セルのキーの列。0以上は検算列の列番号

struct Key {
    int k, r;
    bool operator<(const Key& o) const { return k != o.k ? k < o.k : r < o.r; }
    bool operator==(const Key& o) const { return k == o.k && r == o.r; }
};

bool is_digit(char c) { return c >= '0' && c <= '9'; }
int frac_len(const std::string& v) { return static_cast<int>(v.size() - v.find('.') - 1); }

// 読みと、その1文字を替えた候補。edits が真なら1文字の脱落・挿入も候補にする
std::vector<std::string> variants(const OptStr& s0, int frac, bool edits) {
    if (!s0 || s0->empty()) return {};
    const std::string& s = *s0;
    std::vector<std::string> out{s};
    for (size_t i = 0; i < s.size(); ++i)
        if (is_digit(s[i]))
            for (char d = '0'; d <= '9'; ++d)
                if (d != s[i]) { std::string t = s; t[i] = d; out.push_back(std::move(t)); }
    out.push_back(s[0] == '-' ? s.substr(1) : "-" + s);
    if (edits) {
        size_t p = s.find_first_not_of('-');
        std::string body = p == std::string::npos ? "" : s.substr(p), sign = s.substr(0, s.size() - body.size());
        for (size_t i = 0; i < body.size(); ++i)
            if (is_digit(body[i])) out.push_back(sign + body.substr(0, i) + body.substr(i + 1));    // 余分な1文字（線を数字と読んだ）
        for (size_t i = 0; i <= body.size(); ++i)
            for (char d = '0'; d <= '9'; ++d) out.push_back(sign + body.substr(0, i) + d + body.substr(i));   // 落とした1文字
    }
    std::vector<std::string> res;
    std::unordered_set<std::string> seen;
    for (auto& v : out) {
        if (!seen.insert(v).second) continue;
        size_t a = v[0] == '-' ? 1 : 0, dot = v.find('.');
        if (dot == std::string::npos || dot == a || dot + 1 >= v.size()) continue;
        bool ok = true;
        for (size_t i = a; i < v.size() && ok; ++i) ok = i == dot || is_digit(v[i]);
        if (!ok) continue;
        if (static_cast<int>(v.size() - dot - 1) != frac) continue;
        if (dot - a != 1 && v[a] == '0') continue;
        res.push_back(v);
    }
    return res;
}

// 検算列の式。kind ごとに意味が違う。
//   diff: 列 = sign * (V[i+a] - V[i+b])
//   prod: 列 = sign * V[i] * (W[i-1] - W[i+1]) / div      （V, W は X, Y のどちらか）
//   dist: 列 = 点 i+a と点 i+b の距離
struct Formula {
    enum Kind { DIFF, PROD, DIST } kind;
    int v = KX, w = KX;
    int sign = 1, a = 0, b = 0, div = 1;

    static std::string ix(int o) { return o == 0 ? "i" : (o > 0 ? "i+" + std::to_string(o) : "i" + std::to_string(o)); }
    static std::string nm(int k) { return k == KX ? "X" : "Y"; }

    std::string name() const {
        std::string sg = sign > 0 ? "" : "-";
        if (kind == DIFF) return sg + "(" + nm(v) + "[" + ix(a) + "]-" + nm(v) + "[" + ix(b) + "])";
        if (kind == PROD) return sg + nm(v) + "[i]*(" + nm(w) + "[i-1]-" + nm(w) + "[i+1])" + (div != 1 ? "/" + std::to_string(div) : "");
        return "dist(" + ix(a) + "," + ix(b) + ")";
    }

    // この式が行 i で使う (列, 行のずれ)
    std::vector<std::pair<int, int>> offsets() const {
        if (kind == DIFF) return {{v, a}, {v, b}};
        if (kind == PROD) return {{v, 0}, {w, -1}, {w, 1}};
        return {{KX, a}, {KY, a}, {KX, b}, {KY, b}};
    }
};

const std::vector<Formula>& formula_library() {
    static const std::vector<Formula> lib = [] {
        std::vector<Formula> l;
        const int ab[3][2] = {{-1, 1}, {1, 0}, {0, -1}};
        for (int v : {KX, KY})
            for (auto& p : ab)
                for (int s : {1, -1}) l.push_back({Formula::DIFF, v, v, s, p[0], p[1], 1});
        for (auto& vw : {std::pair<int, int>{KX, KY}, std::pair<int, int>{KY, KX}})
            for (int s : {1, -1})
                for (int div : {1, 2}) l.push_back({Formula::PROD, vw.first, vw.second, s, 0, 0, div});
        l.push_back({Formula::DIST, KX, KX, 1, 0, 1, 1});
        l.push_back({Formula::DIST, KX, KX, 1, -1, 0, 1});
        return l;
    }();
    return lib;
}

struct Check {
    std::vector<Key> cells;     // 関係するセル
    bool exact = false;         // 厳密な等式か（辺長は許容差つきなので false）
    bool has_aux = false;
    Key aux{0, 0};              // 検算列のセル
    bool close = false;         // 閉合行と始点の一致
    int col = 0, row = 0;       // 式の検査: 検算列と行
    int k = KX;                 // 閉合の検査: X か Y か
};

// 個数が最も多い値。同数なら先に現れた方
int most_common(const std::vector<int>& v) {
    std::vector<std::pair<int, int>> cnt;
    for (int x : v) {
        auto it = std::find_if(cnt.begin(), cnt.end(), [&](auto& p) { return p.first == x; });
        if (it == cnt.end()) cnt.emplace_back(x, 1); else it->second++;
    }
    int best = 0, bn = 0;
    for (auto& [x, n] : cnt) if (n > bn) { best = x; bn = n; }
    return best;
}

// 1つの座標ブロックの検算
class Table {
public:
    Table(const Block& block, const std::vector<std::string>& roles, const Prefer* prefer) : block_(block) {
        if (prefer) prefer_ = *prefer;
        cx_ = static_cast<int>(std::find(roles.begin(), roles.end(), "X") - roles.begin());
        cy_ = static_cast<int>(std::find(roles.begin(), roles.end(), "Y") - roles.begin());
        nrows_ = static_cast<int>(block.rows.size());
        int ncols = static_cast<int>(block.columns.size());
        text_.assign(nrows_, std::vector<std::string>(ncols));
        aux_cache_.assign(nrows_, std::vector<OptStr>(ncols));
        for (int r = 0; r < nrows_; ++r)
            for (int c = 0; c < ncols; ++c) {
                text_[r][c] = block.cell_text(r, c);
                std::smatch m;
                if (std::regex_search(text_[r][c], m, RE_LEADING)) aux_cache_[r][c] = normalize_number(m[1].str());
            }
        frac_[KX] = std::max(0, block.columns[cx_].frac);
        frac_[KY] = std::max(0, block.columns[cy_].frac);
        for (auto [k, c] : {std::pair<int, int>{KX, cx_}, std::pair<int, int>{KY, cy_}}) {
            for (int r = 0; r < nrows_; ++r) {
                Key key{k, r};
                OptStr v = normalize_number(text_[r][c]);
                ocr_[key] = v;
                std::vector<std::string> cs = variants(v, frac_[k], true);
                bool has = false;
                std::string alt_text = block.cell_alt(r, c, has);
                OptStr alt = (has && !alt_text.empty()) ? normalize_number(alt_text) : std::nullopt;
                alt_[key] = alt;
                // もう一方の認識器の読みも候補にする
                if (alt && std::find(cs.begin(), cs.end(), *alt) == cs.end() && frac_len(*alt) == frac_[k]) cs.push_back(*alt);
                // 小数桁数が列と合わない読みは、そのままでは使わない
                val_[key] = (v && std::find(cs.begin(), cs.end(), *v) != cs.end()) ? v : std::nullopt;
                cand_[key] = std::move(cs);
                order_.push_back(key);
            }
        }
        // 検算列の候補: X・Y以外で、先頭が小数として読めるセルが半分以上ある列
        for (int c = 0; c < ncols; ++c) {
            if (c == cx_ || c == cy_) continue;
            std::vector<int> fr;
            for (int r = 0; r < nrows_; ++r) if (aux_cache_[r][c]) fr.push_back(frac_len(*aux_cache_[r][c]));
            if (fr.size() < std::max(2.0, 0.5 * (nrows_ - 1))) continue;
            aux_cols_.push_back(c);
            aux_frac_[c] = most_common(fr);
            for (int r = 0; r < nrows_; ++r) {
                set_aux(c, r, aux_cache_[r][c]);
                order_.push_back({c, r});
            }
        }
        // 閉合行: 最終行だけ検算列がすべて空で、座標が始点と同じ（1文字の読み違いまでは許す）。
        // 検算列が空でも始点と違う座標なら、次のページへ続く表の最終行（次の点の先出し）である
        closing_ = nrows_ >= 3 && !aux_cols_.empty();
        for (int c : aux_cols_) closing_ = closing_ && text_[nrows_ - 1][c].empty();
        closing_ = closing_ && same_or_near(KX) && same_or_near(KY);
        n_ = closing_ ? nrows_ - 1 : nrows_;
    }

    // ---- 式の選択 ----
    void choose_formulas() {
        const auto& lib = formula_library();
        struct Best { int c, hits, f, inner; };
        std::vector<Best> best;
        auto find = [&](int c) { return std::find_if(best.begin(), best.end(), [&](const Best& b) { return b.c == c; }); };
        auto count = [&](const Formula& f, int c, int& hits, int& inner) {
            hits = inner = 0;
            for (int i = 0; i < n_; ++i) {
                if (holds(f, c, i, true) != T_TRUE) continue;
                ++hits;
                bool wraps = false;
                for (auto [k, o] : f.offsets()) wraps |= !(0 <= i + o && i + o < n_);
                if (!wraps) ++inner;
            }
        };
        for (int c : aux_cols_)
            for (int fi = 0; fi < static_cast<int>(lib.size()); ++fi) {
                int hits, inner;
                count(lib[fi], c, hits, inner);
                auto it = find(c);
                if (hits > (it == best.end() ? 0 : it->hits)) {
                    if (it == best.end()) best.push_back({c, hits, fi, inner}); else *it = {c, hits, fi, inner};
                }
            }
        int need = std::max(2, static_cast<int>(0.4 * n_ + 0.999));
        // 同じ様式の他の表で使われていた式は、かすれた表でも1行成り立てば採用する
        for (int c : aux_cols_) {
            auto pit = prefer_.find(c - cx_);
            if (pit == prefer_.end()) continue;
            for (int fi = 0; fi < static_cast<int>(lib.size()); ++fi) {
                if (lib[fi].name() != pit->second) continue;
                int hits, inner;
                count(lib[fi], c, hits, inner);
                auto it = find(c);
                if (hits >= 1 && (it == best.end() ? 0 : it->hits) < need) {
                    Best b{c, need + hits, fi, need + inner};
                    if (it == best.end()) best.push_back(b); else *it = b;
                }
            }
        }
        bool wrap_hit = false;
        for (auto& b : best)
            if (b.hits >= need) {
                formulas_.emplace_back(b.c, lib[b.f]);
                wrap_hit |= b.hits > b.inner;
            }
        // 採用した式の桁数でセルを読み直す（連結した領域から先頭の数を切り出す）
        for (auto& [c, f] : formulas_) {
            int nf = natural_frac(f, c);
            std::vector<OptStr> vals;
            std::vector<int> fr;
            for (int r = 0; r < nrows_; ++r) {
                vals.push_back(aux_at(r, c, nf));
                if (vals.back()) fr.push_back(frac_len(*vals.back()));
            }
            if (fr.empty()) continue;
            aux_frac_[c] = most_common(fr);
            for (int r = 0; r < nrows_; ++r) set_aux(c, r, vals[r]);
        }
        // 端の行で巡回させた式が1つも成り立たなければ、閉じた図形の表ではない
        cyclic_ = wrap_hit;
        for (auto& [c, f] : formulas_) {
            bool ex = is_exact(f, c);
            for (int i = 0; i < n_; ++i) {
                Check ch;
                ch.cells.push_back({c, i});
                bool skip = false;
                for (auto [k, o] : f.offsets()) {
                    int j = row(i, o);
                    if (j < 0) { skip = true; break; }
                    ch.cells.push_back({k, j});
                }
                if (skip) continue;
                ch.exact = ex;
                ch.has_aux = true;
                ch.aux = {c, i};
                ch.col = c;
                ch.row = i;
                checks_.push_back(std::move(ch));
            }
        }
        if (closing_)
            for (int k : {KX, KY}) {
                Check ch;
                ch.cells = {{k, 0}, {k, n_}};
                ch.exact = true;
                ch.close = true;
                ch.k = k;
                checks_.push_back(std::move(ch));
            }
        for (int ci = 0; ci < static_cast<int>(checks_.size()); ++ci)
            for (auto& key : checks_[ci].cells) by_cell_[key].push_back(ci);
    }

    // 式が成り立たないセルを、候補の中から直す。
    // 受け入れるのは、いま成り立っている式を1つも壊さず、成り立つ式を増やす候補だけにする。
    // 「成り立つ式が増える」だけで受け入れると、誤りのあるセルの隣のセルを書き換えてしまう
    // （4点の表では X[0] と X[2] が同じ式にしか現れないので、どちらを直しても座標差の式は合う。
    // 正しい方のセルを書き換えると、それまで合っていた辺長の式が壊れるので区別できる）。
    void solve() {
        if (checks_.empty()) return;
        for (int iter = 0; iter < 6; ++iter) {
            derive();
            bool changed = false;
            for (const Key& key : order_) {
                const auto& cs = cand_[key];
                auto bc = by_cell_.find(key);
                if (cs.empty() || bc == by_cell_.end()) continue;
                OptStr keep = val_[key];
                std::vector<Tri> base = keep ? results(key) : std::vector<Tri>(bc->second.size(), T_NONE);
                if (keep && std::find(base.begin(), base.end(), T_FALSE) == base.end()) continue;
                int t0 = static_cast<int>(std::count(base.begin(), base.end(), T_TRUE));
                OptStr best = keep;
                int best_t = t0;
                for (const auto& v : cs) {
                    if (keep && v == *keep) continue;
                    val_[key] = v;
                    std::vector<Tri> res = results(key);
                    bool breaks = false;
                    for (size_t q = 0; q < base.size() && !breaks; ++q) breaks = base[q] == T_TRUE && res[q] != T_TRUE;
                    if (breaks) continue;
                    int t = static_cast<int>(std::count(res.begin(), res.end(), T_TRUE));
                    if (t > best_t) { best = v; best_t = t; }
                }
                val_[key] = best;
                changed |= best != keep;
            }
            if (!changed) break;
        }
        // OCRの読みを変えた X・Y は、検算済の条件を満たし、かつ候補が1つに決まるときだけ採用する
        for (const Key& key : order_) {
            if (key.k >= 0 || val_[key] == ocr_[key]) continue;
            if (support(key, true) && unique(key) && modest(key) && !sign_outlier(key)) continue;
            const auto& cs = cand_[key];
            const OptStr& o = ocr_[key];
            val_[key] = (o && std::find(cs.begin(), cs.end(), *o) != cs.end()) ? o : std::nullopt;
        }
    }

    VerifyResult result() {
        VerifyResult res;
        res.closing = closing_;
        res.cyclic = cyclic_;
        for (auto& [c, f] : formulas_) {
            res.formulas.emplace_back(c, f.name());
            res.offsets.emplace_back(c - cx_, f.name());
        }
        for (int r = 0; r < nrows_; ++r) {
            res.x.push_back(val_[{KX, r}]);
            res.y.push_back(val_[{KY, r}]);
            res.x_status.push_back(status({KX, r}));
            res.y_status.push_back(status({KY, r}));
        }
        // 値が確かめられたセル。X・Y は検算済または訂正済のもの。検算列は、厳密な式が成り立ち、
        // 式に出てくる X・Y がすべて裏付けられているもの。辺長の列は、許容差の中で末尾の桁を
        // 読み違えても式が成り立つので入れない
        for (auto [k, c] : {std::pair<int, int>{KX, cx_}, std::pair<int, int>{KY, cy_}})
            for (int r = 0; r < nrows_; ++r) {
                const std::string& st = k == KX ? res.x_status[r] : res.y_status[r];
                if ((st == VERIFIED || st == CORRECTED) && val_[{k, r}]) res.trusted.push_back({r, c, *val_[{k, r}]});
            }
        for (const Check& ch : checks_) {
            if (!ch.has_aux || ch.close || !ch.exact || !val_[ch.aux] || eval(ch) != T_TRUE) continue;
            bool ok = true;
            for (const Key& key : ch.cells)
                if (key.k < 0 && !support(key, true)) { ok = false; break; }
            if (ok) res.trusted.push_back({ch.row, ch.col, *val_[ch.aux]});
        }
        return res;
    }

private:
    void set_aux(int c, int r, const OptStr& v) {
        int fr = aux_frac_[c];
        bool ok = v && frac_len(*v) == fr;
        Key key{c, r};
        ocr_[key] = ok ? v : std::nullopt;
        val_[key] = ok ? v : std::nullopt;
        cand_[key] = ok ? variants(v, fr, false) : std::vector<std::string>{};
    }

    bool same_or_near(int k) {
        const OptStr& a = ocr_[{k, 0}];
        const OptStr& b = ocr_[{k, nrows_ - 1}];
        if (!a || !b) return false;
        const auto& ca = cand_[{k, 0}];
        const auto& cb = cand_[{k, nrows_ - 1}];
        return *a == *b || std::find(ca.begin(), ca.end(), *b) != ca.end() || std::find(cb.begin(), cb.end(), *a) != cb.end();
    }

    // 検算列のセルを、小数 nf 桁の数として読む。
    // かすれた原稿では、隣の列（倍面積と辺長など）が1つの領域に連結することがある
    // （'-153424.04290127.18 119 1 18' など）。式から決まる桁数で先頭を切り出す
    OptStr aux_at(int r, int c, int nf) const {
        const OptStr& v = aux_cache_[r][c];
        if (v && frac_len(*v) == nf) return v;
        if (nf <= 0) return v;
        std::string t = replace_all(remove_spaces(text_[r][c]), ",", ".");
        if (t.empty()) return v;
        if (t[0] == '=' || t[0] == '~') t[0] = '-';
        size_t i = t[0] == '-' ? 1 : 0, a = i;
        while (i < t.size() && is_digit(t[i])) ++i;
        if (i == a || i >= t.size() || t[i] != '.') return v;
        size_t f0 = ++i;
        while (i < t.size() && i - f0 < static_cast<size_t>(nf) && is_digit(t[i])) ++i;
        if (i - f0 != static_cast<size_t>(nf)) return v;
        return t.substr(0, i);
    }

    // 式から決まる小数桁数。辺長は決まらないので列の桁数を使う
    int natural_frac(const Formula& f, int c) {
        if (f.kind == Formula::DIFF) return frac_[f.v];
        if (f.kind == Formula::PROD) return frac_[f.v] + frac_[f.w] + (f.div == 2 ? 1 : 0);
        return aux_frac_[c];
    }

    std::optional<Dec> d(int k, int r) const {
        auto it = val_.find({k, r});
        if (it == val_.end() || !it->second) return std::nullopt;
        return Dec::parse(*it->second);
    }

    // ---- 式の評価 ----
    int row(int i, int off) const {
        int j = i + off;
        if (0 <= j && j < n_) return j;
        return cyclic_ ? ((j % n_) + n_) % n_ : -1;
    }

    std::optional<Dec> g(int k, int i, int off) const {
        int j = row(i, off);
        return j < 0 ? std::nullopt : d(k, j);
    }

    Tri holds(const Formula& f, int c, int i, bool probe) {
        // probe: 式を選んでいる途中。式から決まる桁数でセルを読み直して確かめる
        std::optional<Dec> aux;
        if (probe) {
            OptStr s = aux_at(i, c, natural_frac(f, c));
            if (s) aux = Dec::parse(*s);
        } else {
            aux = d(c, i);
        }
        if (f.kind == Formula::DIST) {
            auto xa = g(KX, i, f.a), ya = g(KY, i, f.a), xb = g(KX, i, f.b), yb = g(KY, i, f.b);
            if (!aux || !xa || !ya || !xb || !yb) return T_NONE;
            // |距離 - 読み| <= 1.1 × 表示の最小単位。平方根を取らず、2乗どうしで比べる
            Dec dx = *xb - *xa, dy = *yb - *ya;
            Dec sq = dx * dx + dy * dy;
            Dec margin{I128(11), aux->s + 1};
            Dec lo = *aux - margin, hi = *aux + margin;
            bool ok_hi = !hi.neg() && sq <= hi * hi;
            bool ok_lo = lo.neg() || lo.zero() || lo * lo <= sq;
            return ok_hi && ok_lo ? T_TRUE : T_FALSE;
        }
        std::optional<Dec> v;
        if (f.kind == Formula::DIFF) {
            auto p = g(f.v, i, f.a), q = g(f.v, i, f.b);
            if (p && q) v = (*p - *q) * f.sign;
        } else {
            auto x = g(f.v, i, 0), p = g(f.w, i, -1), q = g(f.w, i, 1);
            if (x && p && q) v = div_small(*x * (*p - *q) * f.sign, f.div);
        }
        if (!aux || !v) return T_NONE;
        if (fits(*v, aux->s)) return *v == *aux ? T_TRUE : T_FALSE;
        return abs(*v - *aux) <= ulp(aux->s) ? T_TRUE : T_FALSE;      // 表示桁で丸められている列
    }

    bool is_exact(const Formula& f, int c) {
        if (f.kind == Formula::DIST) return false;
        int full = frac_[f.v] + (f.kind == Formula::PROD ? frac_[f.w] + (f.div == 2 ? 1 : 0) : 0);
        return aux_frac_[c] >= full;
    }

    const Formula& formula_of(int c) const {
        for (auto& [cc, f] : formulas_) if (cc == c) return f;
        return formulas_.front().second;
    }

    Tri eval(const Check& ch) {
        if (ch.close) {
            const OptStr& a = val_[{ch.k, 0}];
            const OptStr& b = val_[{ch.k, n_}];
            if (!a || !b) return T_NONE;
            return *a == *b ? T_TRUE : T_FALSE;
        }
        return holds(formula_of(ch.col), ch.col, ch.row, false);
    }

    std::vector<Tri> results(const Key& key) {
        std::vector<Tri> out;
        auto it = by_cell_.find(key);
        if (it == by_cell_.end()) return out;
        for (int ci : it->second) out.push_back(eval(checks_[ci]));
        return out;
    }

    int count_true(const Key& key) {
        auto res = results(key);
        return static_cast<int>(std::count(res.begin(), res.end(), T_TRUE));
    }

    // ---- 逆算による候補 ----
    // 式を X・Y について解いた値を候補に加える（2文字以上の誤りや読めなかった値のため）
    void derive() {
        for (auto& [c, f] : formulas_) {
            if (f.kind == Formula::DIST) continue;
            for (int i = 0; i < n_; ++i) {
                auto aux = d(c, i);
                if (!aux) continue;
                bool missing = false;
                for (auto [k, o] : f.offsets()) missing |= row(i, o) < 0;
                if (missing) continue;
                if (f.kind == Formula::DIFF) {
                    int ra = row(i, f.a), rb = row(i, f.b);
                    auto p = d(f.v, ra), q = d(f.v, rb);
                    if (q) add(f.v, ra, *aux * f.sign + *q);
                    if (p) add(f.v, rb, *p - *aux * f.sign);
                } else {
                    int rp = row(i, -1), rq = row(i, 1);
                    auto v = d(f.v, i), p = d(f.w, rp), q = d(f.w, rq);
                    Dec num = *aux * (f.div * f.sign);
                    if (p && q && !(*p == *q)) add(f.v, i, div_at(num, *p - *q, frac_[f.v]));
                    if (v && !v->zero()) {
                        // 座標差 dw が座標と同じ桁数で割り切れるときだけ候補にする
                        auto dw = div_at(num, *v, frac_[f.w]);
                        if (dw && q) add(f.w, rp, *dw + *q);
                        if (dw && p) add(f.w, rq, *p - *dw);
                    }
                }
            }
        }
    }

    void add(int k, int r, const std::optional<Dec>& v) {
        if (!v) return;
        auto s = format(*v, frac_[k]);
        if (!s) return;
        auto& cs = cand_[{k, r}];
        if (std::find(cs.begin(), cs.end(), *s) == cs.end()) cs.push_back(*s);
    }

    // 符号だけが他の行と食い違っているか。
    // 倍面積の式は、座標と検算列の両方で符号を読み落とすと成り立ってしまうので、符号の検証にならない。
    // 符号を反転すれば同じ列の他の値の範囲に入り、そのままでは外れる値を、符号の誤りの疑いとする
    bool sign_outlier(const Key& key) {
        auto v = d(key.k, key.r);
        std::vector<Dec> others;
        for (int i = 0; i < nrows_; ++i) {
            if (i == key.r) continue;
            auto o = d(key.k, i);
            if (o) others.push_back(*o);
        }
        if (!v || others.size() < 2 || v->zero()) return false;
        // 符号を読み落とした行が複数あっても範囲が広がらないよう、多数派の符号の値だけで範囲を決める
        std::vector<Dec> neg, pos;
        for (auto& o : others) (o.neg() ? neg : pos).push_back(o);
        if (neg.size() >= 0.7 * others.size() && neg.size() >= 2) others = neg;
        else if (pos.size() >= 0.7 * others.size() && pos.size() >= 2) others = pos;
        Dec lo = others[0], hi = others[0];
        for (auto& o : others) { if (o < lo) lo = o; if (hi < o) hi = o; }
        Dec m = div_small(hi - lo, 5), one{I128(1), 0};
        if (m < one) m = one;
        Dec a = lo - m, b = hi + m, nv = -*v;
        bool in = a <= *v && *v <= b, in_neg = a <= nv && nv <= b;
        return !in && in_neg;
    }

    // 読めていた値を大きく書き換えない。
    // 式から逆算した値は、読めなかったセルの穴埋めと、2文字までの読み違いの訂正にだけ使う。
    // 読みとまったく違う値になるときは、表の構造の取り違えを疑って人の確認に回す
    bool modest(const Key& key) {
        const OptStr& o = ocr_[key];
        const OptStr& v = val_[key];
        if (v == alt_[key]) return true;             // もう一方の認識器がそう読んでいる
        if (!o) return count_true(key) >= 2;
        int lo = static_cast<int>(o->size()), lv = static_cast<int>(v->size());
        if (std::abs(lo - lv) > 1) return false;
        if (lo != lv) {
            auto vs = variants(o, frac_[key.k], true);
            return std::find(vs.begin(), vs.end(), *v) != vs.end();
        }
        int diff = 0;
        for (int i = 0; i < lo; ++i) diff += (*o)[i] != (*v)[i];
        return diff <= 2;
    }

    // このセルの値を裏付ける式があるか。
    // 数えるのは、検算列をOCRの読みのまま使った厳密な式だけにする。
    // 検算列を読み替えて合わせた式は数えない。符号を落とした読みが隣り合うと、検算列の符号を
    // 読み替えるだけで式が合ってしまうためである（実測で起きた）。辺長の式も、符号の誤りや
    // 末尾の桁の誤りを見逃すので数えない。
    // 閉合行と始点の一致は、相手のセルが他の式で裏付けられているときだけ数える
    // （同じ読み誤りをした2つのセルが互いを保証しないように）。
    bool support(const Key& key, bool use_close) {
        auto it = by_cell_.find(key);
        if (it == by_cell_.end()) return false;
        for (int ci : it->second) {
            const Check& ch = checks_[ci];
            if (eval(ch) != T_TRUE) continue;
            if (ch.close) {
                const Key& other = ch.cells[0] == key ? ch.cells[1] : ch.cells[0];
                if (use_close && support(other, false)) return true;
                continue;
            }
            if (ch.exact && (!ch.has_aux || val_[ch.aux] == ocr_[ch.aux])) return true;
        }
        return false;
    }

    // 同じだけ式が成り立つ候補が他にないか
    bool unique(const Key& key) {
        OptStr keep = val_[key];
        int target = count_true(key), n = 0;
        for (const auto& v : cand_[key]) {
            val_[key] = v;
            if (count_true(key) >= target) ++n;
        }
        val_[key] = keep;
        return n == 1;
    }

    std::string status(const Key& key) {
        auto it = by_cell_.find(key);
        bool has_checks = it != by_cell_.end() && !it->second.empty();
        if (!val_[key]) return has_checks ? CONFLICT : UNCHECKED;
        if (!has_checks && sign_outlier(key)) return CONFLICT;
        std::vector<Tri> res = results(key);
        if (std::all_of(res.begin(), res.end(), [](Tri t) { return t == T_NONE; })) return UNCHECKED;
        if (sign_outlier(key)) return CONFLICT;
        if (support(key, true)) return val_[key] != ocr_[key] ? CORRECTED : VERIFIED;
        if (std::find(res.begin(), res.end(), T_FALSE) != res.end()) return CONFLICT;
        return CONSISTENT;
    }

    const Block& block_;
    Prefer prefer_;
    int cx_ = 0, cy_ = 0, nrows_ = 0, n_ = 0;
    bool closing_ = false, cyclic_ = true;
    std::map<int, int> frac_, aux_frac_;
    std::vector<std::vector<std::string>> text_;
    std::vector<std::vector<OptStr>> aux_cache_;
    std::map<Key, OptStr> ocr_, val_, alt_;
    std::map<Key, std::vector<std::string>> cand_;
    std::vector<Key> order_;                         // セルを登録した順（試作の辞書の順）
    std::vector<int> aux_cols_;
    std::vector<std::pair<int, Formula>> formulas_;
    std::vector<Check> checks_;
    std::map<Key, std::vector<int>> by_cell_;
};

// 1文字の読み違いで説明できるほど近い文字列か
bool near(const std::string& a, const std::string& b) {
    if (a.size() != b.size() || a == b) return false;
    int n = 0;
    for (size_t i = 0; i < a.size(); ++i) n += a[i] != b[i];
    return n == 1;
}

// 現れた順を保つグループ分け
template <class K>
struct Groups {
    std::vector<std::pair<K, std::vector<Point*>>> items;
    std::map<K, size_t> index;
    void add(const K& k, Point* p) {
        auto it = index.find(k);
        if (it == index.end()) { index[k] = items.size(); items.push_back({k, {p}}); }
        else items[it->second].second.push_back(p);
    }
};

// 票の集計。個数の多い順（同数なら現れた順）
template <class K>
struct Votes {
    std::vector<std::pair<K, int>> items;
    void add(const K& k, int w) {
        for (auto& it : items) if (it.first == k) { it.second += w; return; }
        items.emplace_back(k, w);
    }
    std::vector<std::pair<K, int>> most_common() const {
        auto v = items;
        std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
        return v;
    }
};

}  // namespace

const std::vector<std::pair<std::string, std::string>>& status_labels() {
    static const std::vector<std::pair<std::string, std::string>> v = {
        {VERIFIED, "検算済"}, {CORRECTED, "検算で訂正"}, {CONSISTENT, "辺長と整合"},
        {CONFLICT, "検算不一致"}, {UNCHECKED, "検算なし"}, {MATCHED, "他の表の検算済の値と一致"}, {MANUAL, "人が修正"}};
    return v;
}

std::optional<VerifyResult> verify_block(const Block& block, const std::vector<std::string>& roles, const Prefer* prefer) {
    bool has_x = std::find(roles.begin(), roles.end(), "X") != roles.end();
    bool has_y = std::find(roles.begin(), roles.end(), "Y") != roles.end();
    if (!has_x || !has_y || block.rows.size() < 3) return std::nullopt;
    Table t(block, roles, prefer);
    t.choose_formulas();
    t.solve();
    return t.result();
}

CrossStat cross_check(std::vector<Point>& points) {
    std::vector<Point*> pts;
    for (auto& p : points) if (p.use()) pts.push_back(&p);
    CrossStat stat;
    auto strong = [](const Point* p) {
        return (p->x_status == VERIFIED || p->x_status == CORRECTED) && (p->y_status == VERIFIED || p->y_status == CORRECTED);
    };

    Groups<std::string> by_name;
    for (auto p : pts) by_name.add(p->name, p);
    // 検算列のない表の点でも、同じ点名の点が他の表で検算済で、座標が数値として等しければ確かめられたとみなす
    // （座標一覧は小数3桁、面積計算書は2桁、のように桁数が違っても比べられる）
    for (auto& [name, g] : by_name.items) {
        std::set<std::string> proven;
        for (auto p : g) if (strong(p)) proven.insert(p->key_xy());
        for (auto p : g) {
            if (!proven.count(p->key_xy())) continue;
            for (std::string* st : {&p->x_status, &p->y_status})
                if (*st == UNCHECKED || *st == CONSISTENT) { *st = MATCHED; stat.matched++; }
        }
    }
    using XY = std::pair<std::string, std::string>;
    for (auto& [name, g] : by_name.items) {
        if (g.size() < 2) continue;
        Votes<XY> votes;
        for (auto p : g) votes.add({p->x, p->y}, strong(p) ? 3 : 1);
        if (votes.items.size() == 1) {
            for (auto p : g) p->match = "agree";
            stat.agree += static_cast<int>(g.size());
            continue;
        }
        auto mc = votes.most_common();
        if (mc[0].second == mc[1].second) continue;      // 多数派が決まらない。重複チェックの報告に任せる
        const XY& top = mc[0].first;
        for (auto p : g) {
            if (p->x == top.first && p->y == top.second) {
                p->match = "agree";
            } else if ((near(p->x, top.first) && p->y == top.second) || (near(p->y, top.second) && p->x == top.first)) {
                // 1文字違いだけを読み誤りの疑いとする。まったく違う座標は、同名の別の点かもしれない
                p->match = "coord_outlier";
                p->warnings.push_back("同じ点名の他の箇所では X=" + top.first + " Y=" + top.second + "（読み誤りの疑い）");
                stat.coord_outlier++;
            }
        }
    }

    // 点名・点番号は検算できず、同じ読み誤りが繰り返されることもある（実測で、3か所のうち2か所が
    // 同じ誤りだった）。多数決で正解を決めず、読みが割れている箇所をすべて知らせる
    Groups<XY> by_xy;
    for (auto p : pts) by_xy.add({p->x, p->y}, p);
    for (auto& [xy, g] : by_xy.items) {
        if (g.size() < 2) continue;
        for (int fld = 0; fld < 2; ++fld) {
            auto get = [&](const Point* p) -> const std::string& { return fld == 0 ? p->no : p->name_raw; };
            // 空欄扱いの点名（KOUTEN とその読み違い）は比べない
            auto used = [&](const Point* p) { return fld == 0 || p->name == p->name_raw; };
            Votes<std::string> votes;
            for (auto p : g) if (!get(p).empty() && used(p)) votes.add(get(p), 1);
            std::set<std::string> nr;
            for (auto& [v, n1] : votes.items)
                for (auto& [u, n2] : votes.items) if (near(u, v)) nr.insert(v);
            if (nr.empty()) continue;
            std::string summary;
            for (auto& [v, n] : votes.most_common()) {
                if (!nr.count(v)) continue;
                if (!summary.empty()) summary += "、";
                summary += v + "（" + std::to_string(n) + "か所）";
            }
            for (auto p : g)
                if (nr.count(get(p)) && used(p)) {
                    p->match = "label_split";
                    p->warnings.push_back(std::string("同じ座標の点で") + (fld == 0 ? "点番号" : "点名") + "の読みが割れている: " + summary);
                    stat.label_split++;
                }
        }
    }
    return stat;
}

}  // namespace sokuryo
