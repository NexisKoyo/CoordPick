#include "blocks.h"

#include <algorithm>
#include <map>
#include <regex>

#include "profile.h"

namespace sokuryo {

namespace {
const int MIN_ROWS = 3;              // ブロックとみなす最小の行数
const int MIN_DECIMAL_COLS = 2;      // 小数の列がこの数以上あること
const double ROW_GAP = 2.6;          // 行間がふつうの行間のこの倍率を超えたらブロックを切る
const double COL_GAP_MIN = 0.6;      // 列の区切りとみなす空白の最小幅（文字高さに対する倍率）
const double COL_FILL = 0.5;         // 列として認める充填率の目安
const double SPLIT_GAP_COLS = 10.0;  // 列の間がこの倍率以上空いていたら、別の表か無関係な文字
const double HEADER_SEARCH = 4.0;    // 見出しを探す範囲（行間に対する倍率）

// 小数らしい文字列。かすれで符号が '=' や '~' に化けることがある
const std::regex RE_DECIMAL(R"(^[+\-=~]?\d{1,3}(?:[.,]?\d{3})*[.,]\d{1,8}$|^[+\-=~]?\d+[.,]\d{1,8}$)");
const std::regex RE_INTEGER(R"(^[+\-]?\d+$)");

struct Line {
    double y = 0;
    std::vector<const Token*> tokens;
};

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

double token_height(const std::vector<const Token*>& tokens) {
    if (tokens.empty()) return 0.0;
    std::vector<double> hs;
    for (auto t : tokens) hs.push_back(t->y1 - t->y0);
    return median(hs);
}

double cy(const Token* t) { return (t->y0 + t->y1) / 2.0; }

std::vector<Line> make_lines(const std::vector<const Token*>& tokens) {
    std::vector<Line> lines;
    if (tokens.empty()) return lines;
    double h = token_height(tokens);
    std::vector<const Token*> toks = tokens;
    std::stable_sort(toks.begin(), toks.end(), [](const Token* a, const Token* b) { return cy(a) < cy(b); });
    for (auto t : toks) {
        double c = cy(t);
        if (!lines.empty() && std::abs(c - lines.back().y) < 0.45 * h) {
            Line& ln = lines.back();
            ln.tokens.push_back(t);
            double sum = 0;
            for (auto u : ln.tokens) sum += cy(u);
            ln.y = sum / ln.tokens.size();
        } else {
            lines.push_back({c, {t}});
        }
    }
    for (auto& ln : lines)
        std::stable_sort(ln.tokens.begin(), ln.tokens.end(), [](const Token* a, const Token* b) { return a->x0 < b->x0; });
    return lines;
}

int n_decimal(const std::vector<const Token*>& tokens) {
    int n = 0;
    for (auto t : tokens) if (is_decimal(t->ascii)) ++n;
    return n;
}

using Rows = std::vector<std::vector<const Token*>>;

// すべての行で空いている縦の帯を列の区切りとして、列の範囲を求める
std::vector<Column> find_columns(const Rows& rows, double h, const std::vector<int>* seps) {
    int xs0 = INT_MAX, xs1 = INT_MIN;
    for (auto& r : rows) for (auto t : r) { xs0 = std::min(xs0, t->x0); xs1 = std::max(xs1, t->x1); }
    int width = xs1 - xs0 + 1;
    std::vector<int> cover(width, 0);
    for (auto& r : rows) for (auto t : r) for (int x = t->x0 - xs0; x < t->x1 - xs0; ++x) cover[x] += 1;
    // 少数の行だけがはみ出している帯は空きとみなす（結合した領域や見出しの影響を抑える）
    int limit = rows.size() < 4 ? 1 : std::max(2, static_cast<int>(0.15 * rows.size() + 0.999));
    std::vector<Column> cols;
    int start = -1, run_empty = 0;
    double gap_min = COL_GAP_MIN * h;
    for (int x = 0; x < width; ++x) {
        if (cover[x] >= limit) {
            if (start < 0) start = x;
            run_empty = 0;
        } else {
            run_empty += 1;
            if (start >= 0 && run_empty >= gap_min) {
                Column c;
                c.x0 = xs0 + start;
                c.x1 = xs0 + x - run_empty + 1;
                cols.push_back(c);
                start = -1;
            }
        }
    }
    if (start >= 0) {
        Column c;
        c.x0 = xs0 + start;
        c.x1 = xs0 + width - run_empty;
        cols.push_back(c);
    }
    if (seps) {
        // 表の縦罫線の位置では、空白が狭くても列を分ける。罫線をまたぐ文字が多いときは分けない
        for (int s : *seps) {
            for (size_t i = 0; i < cols.size(); ++i) {
                if (!(cols[i].x0 + 0.5 * h < s && s < cols[i].x1 - 0.5 * h)) continue;
                int cross = 0, left = 0, right = 0;
                for (auto& r : rows) for (auto t : r) {
                    if (t->x1 <= cols[i].x0 || t->x0 >= cols[i].x1) continue;
                    if (t->x0 < s - 0.4 * h && t->x1 > s + 0.4 * h) ++cross;
                    else if ((t->x0 + t->x1) / 2.0 < s) ++left;
                    else ++right;
                }
                if (!left || !right || cross > 0.1 * (left + right)) continue;
                Column a = cols[i], b = cols[i];
                a.x1 = s;
                b.x0 = s;
                cols[i] = a;
                cols.insert(cols.begin() + i + 1, b);
                break;
            }
        }
    }
    return cols;
}

std::vector<std::vector<Cell>> assign(const Rows& rows, const std::vector<Column>& cols) {
    std::vector<std::vector<Cell>> grid;
    for (auto& r : rows) {
        std::vector<Cell> cells(cols.size());
        for (auto t : r) {
            int best = -1, best_ov = 0;
            for (int ci = 0; ci < static_cast<int>(cols.size()); ++ci) {
                int ov = std::min(t->x1, cols[ci].x1) - std::max(t->x0, cols[ci].x0);
                if (ov > best_ov) { best = ci; best_ov = ov; }
            }
            if (best >= 0) cells[best].push_back(t);
        }
        grid.push_back(std::move(cells));
    }
    return grid;
}

void type_columns(Block& b) {
    int n = static_cast<int>(b.rows.size());
    for (int ci = 0; ci < static_cast<int>(b.columns.size()); ++ci) {
        Column& col = b.columns[ci];
        std::vector<std::string> filled;
        for (int r = 0; r < n; ++r) {
            std::string s = b.cell_text(r, ci);
            if (!s.empty()) filled.push_back(s);
        }
        col.fill = n ? static_cast<double>(filled.size()) / n : 0.0;
        if (filled.empty()) { col.kind = "text"; continue; }
        std::vector<int> fr;
        int integer = 0;
        for (auto& s : filled) {
            if (is_decimal(s)) fr.push_back(frac_digits(s));
            if (is_integer(s)) ++integer;
        }
        if (fr.size() >= 0.6 * filled.size()) {
            col.kind = "decimal";
            std::map<int, int> cnt;
            for (int f : fr) cnt[f]++;
            int best = -1, bn = 0;
            for (auto [f, c] : cnt) if (c > bn) { best = f; bn = c; }
            col.frac = best;
        } else if (integer >= 0.6 * filled.size()) {
            col.kind = "integer";
        } else {
            col.kind = "text";
        }
    }
}

// 左右に並んだ2つの表がつながっている場合、分ける位置のX座標を返す。
// 広い空白の両側にそれぞれ小数の列が2本以上あるときだけ分ける
bool split_x(const Block& b, double h, double& sx) {
    auto is_dec = [](const Column& c) { return c.kind == "decimal" && c.fill >= 0.25; };
    const auto& cols = b.columns;
    for (size_t i = 0; i + 1 < cols.size(); ++i) {
        int gap = cols[i + 1].x0 - cols[i].x1;
        if (gap < SPLIT_GAP_COLS * h) continue;
        int left = 0, right = 0;
        for (size_t k = 0; k <= i; ++k) if (is_dec(cols[k])) ++left;
        for (size_t k = i + 1; k < cols.size(); ++k) if (is_dec(cols[k])) ++right;
        if (left >= MIN_DECIMAL_COLS && right >= MIN_DECIMAL_COLS) {
            sx = (cols[i].x1 + cols[i + 1].x0) / 2.0;
            return true;
        }
    }
    return false;
}

using Group = std::vector<std::pair<double, std::vector<const Token*>>>;

// データ行のまとまりからブロックを作る。
// 端の列のうち、表の本体から遠く離れていて中身の少ないもの（図面内の文字など）は取り除く
bool build(const Group& g, double h, Block& b, const std::vector<int>* seps) {
    Rows rows;
    for (auto& [y, s] : g) { rows.push_back(s); b.row_y.push_back(y); }
    b.columns = find_columns(rows, h, seps);
    b.rows = assign(rows, b.columns);
    type_columns(b);
    bool changed = true;
    while (changed && b.columns.size() > 2) {
        changed = false;
        int last = static_cast<int>(b.columns.size()) - 1;
        const int ends[2][2] = {{last, last - 1}, {0, 1}};
        for (auto& e : ends) {
            const Column& c = b.columns[e[0]];
            const Column& n = b.columns[e[1]];
            int gap = e[0] ? c.x0 - n.x1 : n.x0 - c.x1;
            if (gap >= SPLIT_GAP_COLS * h && c.fill < COL_FILL) {
                b.columns.erase(b.columns.begin() + e[0]);
                for (auto& r : b.rows) r.erase(r.begin() + e[0]);
                changed = true;
                break;
            }
        }
    }
    bool any = false;
    b.y0 = INT_MAX; b.y1 = INT_MIN;
    for (auto& r : b.rows) for (auto& c : r) for (auto t : c) { any = true; b.y0 = std::min(b.y0, t->y0); b.y1 = std::max(b.y1, t->y1); }
    if (!any) return false;
    b.x0 = INT_MAX; b.x1 = INT_MIN;
    for (auto& c : b.columns) { b.x0 = std::min(b.x0, c.x0); b.x1 = std::max(b.x1, c.x1); }
    return true;
}

bool header_has_xy(const Block& b) {
    bool x = false, y = false;
    for (auto& c : b.columns) {
        if (c.header.empty()) continue;
        std::string r = guess_role(c.header);
        x |= r == "X";
        y |= r == "Y";
    }
    return x && y;
}

// ブロックのすぐ上にあり、列と横位置が対応する行を見出しとする
void attach_header(Block& b, const std::vector<Line>& lines, double h, bool in_table) {
    double pitch = 2 * h;
    if (b.row_y.size() > 1) {
        std::vector<double> d;
        for (size_t i = 0; i + 1 < b.row_y.size(); ++i) d.push_back(b.row_y[i + 1] - b.row_y[i]);
        pitch = median(d);
    }
    double top = b.row_y[0], margin = 1.5 * h;
    std::vector<const Token*> best;
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        const Line& ln = *it;
        if (ln.y >= top - 0.5 * h) continue;
        // 表の枠の中では、枠の上端まで探す（帳票の見出しは、最初の行から離れていることがある）
        if (!in_table && top - ln.y > HEADER_SEARCH * std::max(pitch, 1.5 * h)) break;
        std::vector<const Token*> cand;
        for (auto t : ln.tokens) if (t->x1 > b.x0 - margin && t->x0 < b.x1 + margin) cand.push_back(t);
        if (cand.empty()) continue;
        // 見出しは小数ではない。小数が多い行は別の表のデータ行
        if (n_decimal(cand) >= std::max(2, static_cast<int>(cand.size()) / 2)) break;
        int hit = 0;
        for (auto& c : b.columns) {
            bool any = false;
            for (auto t : cand) if (std::min<double>(t->x1, c.x1 + margin) - std::max<double>(t->x0, c.x0 - margin) > 0) { any = true; break; }
            if (any) ++hit;
        }
        if (hit >= 2 && cand.size() >= 2) {
            // 見出しらしさ: XとYの両方を含む行を最優先、次にブロックに近い行
            bool hx = false, hy = false;
            for (auto t : cand) { std::string r = guess_role(t->text); hx |= r == "X"; hy |= r == "Y"; }
            if (hx && hy) { best = cand; break; }
            if (best.empty() && hit >= std::max(2, static_cast<int>(b.columns.size()) / 2)) best = cand;
        }
    }
    b.header_tokens = best;
    for (auto t : best) {
        // 横方向の重なりが最大の列。重ならなければ中心が最も近い列
        int ci = 0;
        double bo = -1e18, bd = -1e18;
        for (int i = 0; i < static_cast<int>(b.columns.size()); ++i) {
            const Column& c = b.columns[i];
            double ov = std::max(std::min(t->x1, c.x1) - std::max(t->x0, c.x0), 0);
            double dist = -std::abs((c.x0 + c.x1) / 2.0 - (t->x0 + t->x1) / 2.0);
            if (ov > bo || (ov == bo && dist > bd)) { ci = i; bo = ov; bd = dist; }
        }
        Column& col = b.columns[ci];
        col.header = strip(col.header + " " + t->text);
    }
}

// ブロックのすぐ下の数行（合計・面積など）を文字列として残す
void attach_footer(Block& b, const std::vector<Line>& lines, double h) {
    double bottom = b.row_y.back();
    for (auto& ln : lines) {
        if (ln.y <= bottom + 0.5 * h) continue;
        if (ln.y - bottom > 12 * h || b.footer.size() >= 4) break;
        std::string s;
        bool any = false;
        for (auto t : ln.tokens)
            if (t->x1 > b.x0 - 6 * h && t->x0 < b.x1 + 6 * h) {
                if (any) s += " ";
                s += t->text;
                any = true;
            }
        if (any) b.footer.push_back(s);
    }
}

// 同じ場所を指すブロックが複数できたら、1つだけ残す。
// 見出しのある方、次に行数の多い方を残す
std::vector<Block> drop_overlaps(std::vector<Block> blocks) {
    struct Rank { bool hdr; size_t rows; long long area; };
    auto rank = [](const Block& b) {
        bool hdr = false;
        for (auto& c : b.columns) hdr |= !c.header.empty();
        return Rank{hdr, b.rows.size(), static_cast<long long>(b.x1 - b.x0) * (b.y1 - b.y0)};
    };
    std::vector<int> order(blocks.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        Rank x = rank(blocks[a]), y = rank(blocks[b]);
        if (x.hdr != y.hdr) return x.hdr > y.hdr;
        if (x.rows != y.rows) return x.rows > y.rows;
        return x.area > y.area;
    });
    std::vector<int> keep;
    for (int i : order) {
        const Block& b = blocks[i];
        bool dup = false;
        for (int k : keep) {
            const Block& q = blocks[k];
            long long iw = std::min(b.x1, q.x1) - std::max(b.x0, q.x0);
            long long ih = std::min(b.y1, q.y1) - std::max(b.y0, q.y0);
            if (iw <= 0 || ih <= 0) continue;
            long long small = std::min(static_cast<long long>(b.x1 - b.x0) * (b.y1 - b.y0),
                                       static_cast<long long>(q.x1 - q.x0) * (q.y1 - q.y0));
            if (iw * ih > 0.5 * small) { dup = true; break; }
        }
        if (!dup) keep.push_back(i);
    }
    std::vector<Block> out;
    for (int i : keep) out.push_back(std::move(blocks[i]));
    std::stable_sort(out.begin(), out.end(), [](const Block& a, const Block& b) {
        return a.y0 != b.y0 ? a.y0 < b.y0 : a.x0 < b.x0;
    });
    return out;
}

// in_table: 表の枠の中。行が空いていても同じ表とし、見出しは枠の上端まで探す
std::vector<Block> find_blocks_impl(const std::vector<const Token*>& tokens_all, double h, bool has_h, int depth,
                                    bool in_table, const std::vector<int>* seps) {
    // 帳票に刷られた文字（見出しなど）は、見出しを探すときだけ使う
    std::vector<const Token*> tokens;
    for (auto t : tokens_all) if (!t->form) tokens.push_back(t);
    std::vector<Line> lines = make_lines(tokens);
    if (lines.empty()) return {};
    if (!has_h) h = token_height(tokens);
    const bool has_form = tokens.size() != tokens_all.size();
    // 見出しは、帳票の刷りと印字の両方から探す（濃く刷られた見出しは印字の側に入る）
    std::vector<Line> hlines_buf;
    if (has_form) hlines_buf = make_lines(tokens_all);
    const std::vector<Line>& hlines = has_form ? hlines_buf : lines;

    // 1. 小数が2個以上ある行を「データ行」とする
    Group data;
    for (auto& ln : lines) if (n_decimal(ln.tokens) >= MIN_DECIMAL_COLS) data.emplace_back(ln.y, ln.tokens);
    std::stable_sort(data.begin(), data.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    // 2. 横方向に重なり、縦に連続するデータ行をまとめる
    std::vector<Group> groups;
    for (auto& [y, seg] : data) {
        int sx0 = 0, sx1 = 0;
        bool first = true;
        for (auto t : seg) if (is_decimal(t->ascii)) { if (first) { sx0 = t->x0; first = false; } sx1 = t->x1; }
        bool placed = false;
        for (auto& g : groups) {
            double gy = g.back().first;
            int gx0 = INT_MAX, gx1 = INT_MIN;
            for (auto& [yy, s] : g) for (auto t : s) if (is_decimal(t->ascii)) { gx0 = std::min(gx0, t->x0); gx1 = std::max(gx1, t->x1); }
            double pitch = 2.2 * h;
            if (g.size() >= 2) {
                std::vector<double> d;
                for (size_t i = 0; i + 1 < g.size(); ++i) d.push_back(g[i + 1].first - g[i].first);
                pitch = median(d);
            }
            int overlap = std::min(sx1, gx1) - std::max(sx0, gx0);
            // 間に文字だけの行（別の表の見出しなど）が挟まっていたら、別のブロックとする
            bool between = false;
            for (auto& ln : lines) {
                if (!(gy + 0.5 * h < ln.y && ln.y < y - 0.5 * h)) continue;
                int cnt = 0;
                for (auto t : ln.tokens) if (t->x1 > gx0 && t->x0 < gx1) ++cnt;
                if (cnt >= 2) { between = true; break; }
            }
            if (in_table) between = false;
            if (!between && 0 < y - gy && (in_table || y - gy <= ROW_GAP * std::max(pitch, 1.2 * h))
                && overlap > 0.5 * std::min(sx1 - sx0, gx1 - gx0)) {
                g.emplace_back(y, seg);
                placed = true;
                break;
            }
        }
        if (!placed) groups.push_back({{y, seg}});
    }

    std::vector<Block> blocks;
    for (auto& g : groups) {
        Block b;
        if (!build(g, h, b, seps)) continue;
        double sx = 0;
        bool may_split = depth < 3, force = false;
        if (may_split && in_table) {
            // 罫線の表は、見出しにXの列が2つ以上あるとき（点名・X・Yの組が左右に並んでいる）だけ、
            // 2つ目の組の手前で分ける。空欄の列が続いているだけの1つの表は分けない
            Block probe = b;
            attach_header(probe, hlines, h, true);
            std::vector<std::string> roles;
            for (auto& c : probe.columns) roles.push_back(c.header.empty() ? "IGNORE" : guess_role(c.header));
            int x1 = -1, x2 = -1;
            for (int i = 0; i < static_cast<int>(roles.size()); ++i)
                if (roles[i] == "X") { if (x1 < 0) x1 = i; else if (x2 < 0) x2 = i; }
            may_split = false;
            if (x2 >= 0) {
                int start = x2;
                for (int i = x2 - 1; i > x1 + 1; --i)
                    if (roles[i] == "NO" || roles[i] == "NAME") { start = i; break; }
                if (start >= 2) {
                    sx = (probe.columns[start - 1].x1 + probe.columns[start].x0) / 2.0;
                    force = true;
                }
            }
        }
        if (force || (may_split && split_x(b, h, sx))) {
            // 左右に並んだ表: 周辺（見出し・合計行を含む範囲）の領域を左右に分けてやり直す
            double ya = b.y0 - HEADER_SEARCH * 3 * h, yb = b.y1 + 12 * h;
            std::vector<const Token*> left, right;
            for (auto t : tokens_all) {
                if (!in_table && !(ya <= cy(t) && cy(t) <= yb)) continue;
                ((t->x0 + t->x1) / 2.0 < sx ? left : right).push_back(t);
            }
            for (auto& part : {left, right})
                for (auto& nb : find_blocks_impl(part, h, true, depth + 1, in_table, seps)) blocks.push_back(std::move(nb));
            continue;
        }
        int ndec = 0;
        for (auto& c : b.columns) if (c.kind == "decimal" && c.fill >= COL_FILL) ++ndec;
        if (ndec < MIN_DECIMAL_COLS) continue;
        attach_header(b, hlines, h, in_table);
        attach_footer(b, lines, h);
        // 行数の少ない表は、見出しにXとYがあるときだけ採用する（1行だけの成果簿など）
        if (static_cast<int>(b.rows.size()) < MIN_ROWS && !header_has_xy(b)) continue;
        blocks.push_back(std::move(b));
    }
    std::stable_sort(blocks.begin(), blocks.end(), [](const Block& a, const Block& b) {
        return a.y0 != b.y0 ? a.y0 < b.y0 : a.x0 < b.x0;
    });
    return depth == 0 ? drop_overlaps(std::move(blocks)) : blocks;
}

}  // namespace

bool is_decimal(const std::string& s) { return std::regex_match(remove_spaces(s), RE_DECIMAL); }
bool is_integer(const std::string& s) { return std::regex_match(remove_spaces(s), RE_INTEGER); }

int frac_digits(const std::string& s0) {
    std::string s = remove_spaces(s0);
    size_t a = s.rfind('.'), b = s.rfind(',');
    int m = std::max(a == std::string::npos ? -1 : static_cast<int>(a), b == std::string::npos ? -1 : static_cast<int>(b));
    return m >= 0 ? static_cast<int>(s.size()) - m - 1 : 0;
}

std::string Block::cell_text(int r, int c, bool restricted) const {
    std::string s;
    bool first = true;
    bool use_num = restricted && num_cols.count(c) > 0;
    for (auto t : rows[r][c]) {
        if (!first) s += " ";
        first = false;
        if (use_num) s += t->num.empty() ? t->ascii : t->num;
        else s += restricted ? t->ascii : t->text;
    }
    return strip(s);
}

std::string Block::cell_alt(int r, int c, bool& has) const {
    has = false;
    if (!num_cols.count(c)) return {};
    for (auto t : rows[r][c]) if (!t->num.empty()) has = true;
    if (!has) return {};
    std::string s;
    bool first = true;
    for (auto t : rows[r][c]) {
        if (!first) s += " ";
        first = false;
        s += t->ascii;
    }
    return strip(s);
}

void Block::use_recognizer(const std::vector<std::string>& roles) {
    num_cols.clear();
    for (int c = 0; c < static_cast<int>(roles.size()); ++c) {
        const std::string& role = roles[c];
        if (role == "NO" || role == "X" || role == "Y" || (role == "IGNORE" && columns[c].kind == "decimal")) num_cols.insert(c);
    }
}

std::vector<Block> find_blocks(const std::vector<const Token*>& tokens_in, const std::vector<Frame>& frames_all) {
    // 同じ文字を二重に検出した領域（大きな図面の小さな文字で起きる）は、片方だけ残す
    std::vector<const Token*> tokens;
    for (auto t : tokens_in) {
        bool dup = false;
        for (auto u : tokens) {
            if (u->form != t->form || u->text != t->text) continue;
            long long iw = std::min(t->x1, u->x1) - std::max(t->x0, u->x0);
            long long ih = std::min(t->y1, u->y1) - std::max(t->y0, u->y0);
            if (iw <= 0 || ih <= 0) continue;
            long long small = std::min(static_cast<long long>(t->x1 - t->x0) * (t->y1 - t->y0),
                                       static_cast<long long>(u->x1 - u->x0) * (u->y1 - u->y0));
            if (iw * ih >= 0.6 * small) { dup = true; break; }
        }
        if (!dup) tokens.push_back(t);
    }
    // 表の枠だけを使う。表でない枠（図面の外枠の切れ端、欄の囲みなど）で分けると、枠をまたぐ表が割れる
    std::vector<Frame> frames;
    for (const auto& f : frames_all) if (f.table) frames.push_back(f);
    if (!frames.empty()) {
        // 文字を、それを含む最も小さい枠に入れる。枠ごと、枠の外、と分けて調べる
        std::vector<std::vector<const Token*>> in(frames.size());
        std::vector<const Token*> rest;
        for (auto t : tokens) {
            double cx = (t->x0 + t->x1) / 2.0, yy = cy(t);
            int best = -1;
            double ba = 0;
            for (size_t i = 0; i < frames.size(); ++i) {
                const Frame& f = frames[i];
                if (!(f.x0 <= cx && cx <= f.x1 && f.y0 <= yy && yy <= f.y1)) continue;
                double a = static_cast<double>(f.x1 - f.x0) * (f.y1 - f.y0);
                if (best < 0 || a < ba) { best = static_cast<int>(i); ba = a; }
            }
            (best < 0 ? rest : in[best]).push_back(t);
        }
        std::vector<Block> all = find_blocks_impl(rest, 0.0, false, 0, false, nullptr);
        for (size_t i = 0; i < frames.size(); ++i) {
            const Frame& f = frames[i];
            // 列の区切り: 帳票では区切りと分かった線、ふつうの罫線の表では縦罫線すべて
            const std::vector<int>* seps = !f.table ? nullptr : !f.sep.empty() ? &f.sep : &f.vx;
            for (auto& b : find_blocks_impl(in[i], 0.0, false, 0, f.table, seps)) all.push_back(std::move(b));
        }
        std::stable_sort(all.begin(), all.end(), [](const Block& a, const Block& b) {
            return a.y0 != b.y0 ? a.y0 < b.y0 : a.x0 < b.x0;
        });
        return all;
    }
    return find_blocks_impl(tokens, 0.0, false, 0, false, nullptr);
}

json block_to_json(const Block& b) {
    json cols = json::array();
    for (auto& c : b.columns)
        cols.push_back({{"x0", c.x0}, {"x1", c.x1}, {"kind", c.kind}, {"frac", c.frac}, {"header", c.header}, {"fill", round_n(c.fill, 2)}});
    json rows = json::array(), raw = json::array(), boxes = json::array(), cands = json::array();
    for (int r = 0; r < static_cast<int>(b.rows.size()); ++r) {
        json jr = json::array(), jw = json::array(), jb = json::array(), jc = json::array();
        for (int c = 0; c < static_cast<int>(b.columns.size()); ++c) {
            jr.push_back(b.cell_text(r, c));
            jw.push_back(b.cell_text(r, c, false));
            const Cell& cell = b.rows[r][c];
            if (cell.empty()) {
                jb.push_back(nullptr);
            } else {
                int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN;
                for (auto t : cell) { x0 = std::min(x0, t->x0); y0 = std::min(y0, t->y0); x1 = std::max(x1, t->x1); y1 = std::max(y1, t->y1); }
                jb.push_back({x0, y0, x1, y1});
            }
            json cc = json::array();
            for (auto t : cell) cc.push_back(t->to_json()["cands"]);
            jc.push_back(cc);
        }
        rows.push_back(jr); raw.push_back(jw); boxes.push_back(jb); cands.push_back(jc);
    }
    return {{"box", {b.x0, b.y0, b.x1, b.y1}}, {"columns", cols}, {"rows", rows}, {"rows_raw", raw},
            {"cell_boxes", boxes}, {"cell_cands", cands}, {"footer", b.footer}};
}

}  // namespace sokuryo
