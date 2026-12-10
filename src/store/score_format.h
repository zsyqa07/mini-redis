#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace mini_redis {

namespace detail {

// 把指数部分的零去掉：printf 给 "1e-07"，Redis 给 "1e-7"。
inline std::string normalizeExponent(std::string s) {
    const auto e = s.find('e');
    if (e == std::string::npos) return s;

    const std::string mant = s.substr(0, e);
    const char sign = s[e + 1];
    std::string digits = s.substr(e + 2);
    std::size_t i = 0;
    while (i + 1 < digits.size() && digits[i] == '0') ++i;
    digits = digits.substr(i);
    return mant + "e" + sign + digits;
}

}  // namespace detail

// 把分数格式化成 Redis 的样子。规则是照着真 Redis 的行为实测出来的：
//   1. 0 -> "0"；无穷 -> "inf" / "-inf"
//   2. |v| < 2^62 的整数值直接打整数（1e18 -> "1000000000000000000"）
//   3. [1e-6, 2^62) 用定点（0.00001 而不是 1e-05）
//   4. 其余用科学计数法，指数不带前导零（"1e-7"、"1e+20"）
// 已知差异：极小且位数很多的分数（如 1.2345678901234567e-6）
inline std::string formatScore(double v) {
    if (v == 0.0) return "0";                       // 顺手把 -0 规范成 0
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";

    char buf[64];
    const double absv = std::fabs(v);
    constexpr double kIntegerLimit = 4.611686018427387904e18;   // 2^62

    if (absv < kIntegerLimit && v == std::floor(v)) {
        std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(v));
        return buf;
    }

    if (absv >= 1e-6 && absv < kIntegerLimit) {
        for (int precision = 0; precision <= 24; ++precision) {
            std::snprintf(buf, sizeof buf, "%.*f", precision, v);
            if (std::strtod(buf, nullptr) == v) return buf;
        }
    }

    for (int precision = 1; precision <= 17; ++precision) {
        std::snprintf(buf, sizeof buf, "%.*g", precision, v);
        if (std::strtod(buf, nullptr) == v) return detail::normalizeExponent(buf);
    }
    std::snprintf(buf, sizeof buf, "%.17g", v);
    return detail::normalizeExponent(buf);
}

}  // namespace mini_redis
