#include "decimal.h"

#include <algorithm>
#include <intrin.h>

namespace sokuryo {

I128 operator+(const I128& a, const I128& b) {
    I128 r;
    r.lo = a.lo + b.lo;
    uint64_t carry = r.lo < a.lo ? 1 : 0;
    r.hi = static_cast<int64_t>(static_cast<uint64_t>(a.hi) + static_cast<uint64_t>(b.hi) + carry);
    return r;
}

I128 operator-(const I128& a) {
    I128 r;
    r.lo = ~a.lo + 1;
    r.hi = static_cast<int64_t>(~static_cast<uint64_t>(a.hi) + (r.lo == 0 ? 1 : 0));
    return r;
}

I128 operator-(const I128& a, const I128& b) { return a + (-b); }

I128 operator*(const I128& a, const I128& b) {
    // 2の補数の下位128ビット
    I128 r;
    uint64_t h;
    r.lo = _umul128(a.lo, b.lo, &h);
    h += a.lo * static_cast<uint64_t>(b.hi) + static_cast<uint64_t>(a.hi) * b.lo;
    r.hi = static_cast<int64_t>(h);
    return r;
}

int cmp(const I128& a, const I128& b) {
    if (a.hi != b.hi) return a.hi < b.hi ? -1 : 1;
    if (a.lo != b.lo) return a.lo < b.lo ? -1 : 1;
    return 0;
}

std::optional<I128> div_exact(const I128& a, const I128& b) {
    I128 ua = a.neg() ? -a : a, ub = b.neg() ? -b : b;
    if (ub.hi != 0 || ub.lo == 0) return std::nullopt;
    uint64_t d = ub.lo;
    uint64_t qh = static_cast<uint64_t>(ua.hi) / d, rh = static_cast<uint64_t>(ua.hi) % d, rem;
    uint64_t ql = _udiv128(rh, ua.lo, d, &rem);
    if (rem != 0) return std::nullopt;
    I128 q;
    q.lo = ql;
    q.hi = static_cast<int64_t>(qh);
    return a.neg() != b.neg() ? -q : q;
}

namespace {
I128 pow10(int k) {
    I128 r(1);
    for (int i = 0; i < k; ++i) r = r * I128(10);
    return r;
}

I128 scaled(const Dec& a, int s) { return a.m * pow10(s - a.s); }    // s >= a.s
}  // namespace

std::optional<Dec> Dec::parse(const std::string& t) {
    size_t i = 0;
    bool neg = false;
    if (i < t.size() && t[i] == '-') { neg = true; ++i; }
    I128 m(0);      // 連結した領域を読んだ長い数（20桁以上）も、そのままの値で扱う
    int digits = 0, frac = 0;
    bool dot = false;
    for (; i < t.size(); ++i) {
        char c = t[i];
        if (c == '.' && !dot) { dot = true; continue; }
        if (c < '0' || c > '9') return std::nullopt;
        if (++digits > 36) return std::nullopt;
        m = m * I128(10) + I128(c - '0');
        if (dot) ++frac;
    }
    if (digits == 0) return std::nullopt;
    Dec d;
    d.m = neg ? -m : m;
    d.s = frac;
    return d;
}

Dec operator+(const Dec& a, const Dec& b) {
    int s = std::max(a.s, b.s);
    return {scaled(a, s) + scaled(b, s), s};
}

Dec operator-(const Dec& a) { return {-a.m, a.s}; }
Dec operator-(const Dec& a, const Dec& b) { return a + (-b); }
Dec operator*(const Dec& a, const Dec& b) { return {a.m * b.m, a.s + b.s}; }
Dec operator*(const Dec& a, int k) { return {a.m * I128(k), a.s}; }

int cmp(const Dec& a, const Dec& b) {
    int s = std::max(a.s, b.s);
    return cmp(scaled(a, s), scaled(b, s));
}

Dec abs(const Dec& a) { return a.neg() ? -a : a; }

Dec div_small(const Dec& a, int k) {
    if (k == 2) return {a.m * I128(5), a.s + 1};
    if (k == 5) return {a.m * I128(2), a.s + 1};
    return a;
}

Dec ulp(int scale) { return {I128(1), scale}; }

bool fits(const Dec& a, int scale) {
    if (a.s <= scale) return true;
    return div_exact(a.m, pow10(a.s - scale)).has_value();
}

std::optional<Dec> div_at(const Dec& a, const Dec& b, int scale) {
    if (b.zero()) return std::nullopt;
    int e = scale + b.s - a.s;
    I128 num = a.m, den = b.m;
    if (e >= 0) num = num * pow10(e); else den = den * pow10(-e);
    auto q = div_exact(num, den);
    if (!q) return std::nullopt;
    return Dec{*q, scale};
}

std::optional<std::string> format(const Dec& a, int scale) {
    I128 m;
    if (a.s <= scale) {
        m = scaled(a, scale);
    } else {
        auto q = div_exact(a.m, pow10(a.s - scale));
        if (!q) return std::nullopt;
        m = *q;
    }
    bool neg = m.neg();
    I128 u = neg ? -m : m;
    if (u.hi != 0) return std::nullopt;
    std::string digits = std::to_string(u.lo);
    if (static_cast<int>(digits.size()) <= scale) digits = std::string(scale + 1 - digits.size(), '0') + digits;
    std::string out = neg ? "-" : "";
    out += digits.substr(0, digits.size() - scale);
    if (scale > 0) out += "." + digits.substr(digits.size() - scale);
    return out;
}

std::string canonical(const Dec& a) {
    Dec d = a;
    while (d.s > 0) {
        auto q = div_exact(d.m, I128(10));
        if (!q) break;
        d.m = *q;
        --d.s;
    }
    auto s = format(d, d.s);
    if (s && d.zero()) return "0";
    return s ? *s : std::string("?");
}

}  // namespace sokuryo
