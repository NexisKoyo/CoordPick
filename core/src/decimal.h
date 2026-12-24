// 誤差のない10進数。検算（座標差・倍面積など）は等号で判定するので、浮動小数点は使わない。
// 試作の Python の Decimal に相当する。値は「整数 m × 10^-s」で持ち、m は128ビット。
#pragma once
#include <cstdint>
#include <optional>
#include <string>

namespace sokuryo {

struct I128 {
    uint64_t lo = 0;
    int64_t hi = 0;

    I128() = default;
    I128(int64_t v) : lo(static_cast<uint64_t>(v)), hi(v < 0 ? -1 : 0) {}
    bool neg() const { return hi < 0; }
    bool zero() const { return lo == 0 && hi == 0; }
};

I128 operator+(const I128& a, const I128& b);
I128 operator-(const I128& a, const I128& b);
I128 operator-(const I128& a);
I128 operator*(const I128& a, const I128& b);
int cmp(const I128& a, const I128& b);
// 絶対値が64ビットに収まる除数での割り算。割り切れたら商を返す
std::optional<I128> div_exact(const I128& a, const I128& b);

struct Dec {
    I128 m;
    int s = 0;      // 小数の桁数

    static std::optional<Dec> parse(const std::string& text);   // '-123.450' の形だけを受け付ける
    bool zero() const { return m.zero(); }
    bool neg() const { return m.neg(); }
};

Dec operator+(const Dec& a, const Dec& b);
Dec operator-(const Dec& a, const Dec& b);
Dec operator-(const Dec& a);
Dec operator*(const Dec& a, const Dec& b);
Dec operator*(const Dec& a, int k);
int cmp(const Dec& a, const Dec& b);
inline bool operator==(const Dec& a, const Dec& b) { return cmp(a, b) == 0; }
inline bool operator<(const Dec& a, const Dec& b) { return cmp(a, b) < 0; }
inline bool operator<=(const Dec& a, const Dec& b) { return cmp(a, b) <= 0; }
Dec abs(const Dec& a);
Dec div_small(const Dec& a, int k);                    // k は 1, 2, 5 のいずれか（10進で割り切れる）
Dec ulp(int scale);                                    // 10^-scale

// 小数 scale 桁で誤差なく表せるか
bool fits(const Dec& a, int scale);
// a / b が小数 scale 桁で割り切れるときだけ値を返す
std::optional<Dec> div_at(const Dec& a, const Dec& b, int scale);
// 小数 scale 桁の文字列。表せなければ空
std::optional<std::string> format(const Dec& a, int scale);
// 末尾の0を除いた文字列（数値として等しければ同じ文字列になる。辞書のキーに使う）
std::string canonical(const Dec& a);

}  // namespace sokuryo
