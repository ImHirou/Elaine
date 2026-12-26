// SPDX-License-Identifier: GPL-3.0-or-later
#include "base/java_number.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace base {

namespace {

// The digits of `v` (positive, finite, not zero) and the power of ten of the first one:
// d.ddd x 10^exp. The digits are the shortest that read back as `v`; where that is one digit,
// Java takes the two-digit decimal nearest to `v` among those that read back (Double.toString's
// contract: "4.9E-324", not "5.0E-324").
template <class T>
void shortest(T v, std::string& digits, int& exp) {
    char buf[64];
    auto r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::scientific);
    const auto split = [&](const char* end) {
        digits.clear();
        const char* e = buf;
        while (e < end && *e != 'e') {
            if (*e != '.') digits += *e;
            ++e;
        }
        exp = 0;
        std::from_chars(e + 1 + (e[1] == '+'), end, exp);
    };
    split(r.ptr);
    if (digits.size() > 1) return;
    char two[64];
    const auto r2 = std::to_chars(two, two + sizeof two, v, std::chars_format::scientific, 1);
    T back{};
    std::from_chars(two, r2.ptr, back);
    if (back != v) return;  // the nearest pair of digits is another number: the single digit stands
    std::memcpy(buf, two, static_cast<usize>(r2.ptr - two));
    split(buf + (r2.ptr - two));
}

template <class T>
std::string java_number(T v) {
    if (v != v) return "NaN";
    if (std::isinf(v)) return v < 0 ? "-Infinity" : "Infinity";
    std::string out = std::signbit(v) ? "-" : "";
    const T a = std::fabs(v);
    if (a == 0) return out + "0.0";
    std::string digits;
    int exp = 0;
    shortest(a, digits, exp);
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    if (exp >= -3 && exp < 7) {  // 10^-3 <= the decimal < 10^7: written out
        if (exp < 0) {           // 0.00ddd
            out += "0.";
            out.append(static_cast<usize>(-exp - 1), '0');
            out += digits;
        } else {
            const usize whole = static_cast<usize>(exp) + 1;
            if (digits.size() <= whole) {
                out += digits;
                out.append(whole - digits.size(), '0');
                out += ".0";
            } else {
                out.append(digits, 0, whole);
                out += '.';
                out.append(digits, whole);
            }
        }
        return out;
    }
    out += digits[0];
    out += '.';
    if (digits.size() > 1) {
        out.append(digits, 1);
    } else {
        out += '0';
    }
    out += 'E';
    out += std::to_string(exp);
    return out;
}

}  // namespace

std::string java_double(double v) { return java_number(v); }
std::string java_float(float v) { return java_number(v); }

std::string java_format_fixed(double v, u32 decimals) {
    if (v != v) return "NaN";
    if (std::isinf(v)) return v < 0 ? "-Infinity" : "Infinity";
    char buf[400];  // the longest fixed form of a double has 309 digits before the point
    const auto r = std::to_chars(buf, buf + sizeof buf, v < 0 ? -v : v, std::chars_format::fixed);  // shortest digits
    std::string digits(buf, r.ptr);
    usize dot = digits.find('.');
    if (dot == std::string::npos) {
        dot = digits.size();
        digits += '.';
    }
    const bool up = digits.size() > dot + 1 + decimals && digits[dot + 1 + decimals] >= '5';
    digits.resize(dot + 1 + decimals, '0');
    if (up) {
        usize i = digits.size();
        while (i-- > 0) {
            if (digits[i] == '.') continue;
            if (digits[i] != '9') {
                ++digits[i];
                break;
            }
            digits[i] = '0';
            if (i == 0) digits.insert(digits.begin(), '1');
        }
    }
    if (decimals == 0) digits.pop_back();  // "%.0f" has no point
    return std::signbit(v) ? "-" + digits : digits;
}

std::string java_decimal(double v) {
    constexpr int kDecimals = 15;
    if (v != v) return "NaN";
    std::string out = std::signbit(v) ? "-" : "";
    if (std::isinf(v)) return out + "\u221e";
    const double a = std::fabs(v);
    if (a == 0) return out + "0";
    std::string digits;
    int exp = 0, bits = 0;
    std::frexp(a, &bits);  // 2^(bits - 1) <= a
    if (a == std::floor(a) && bits > 54 && bits <= 63) {
        // FloatingDecimal, of a whole number that a long holds and a double does not hold every one of: the long's own digits,
        // less as many as the bits that are not there could change (insignificantDigitsForPow2), rounded half up.
        const int unsure = bits - 55;
        const int drop = unsure > 1 ? static_cast<int>(unsure * 0.30103) : 0;
        u64 ten = 1;
        for (int i = 0; i < drop; ++i) ten *= 10;
        const u64 whole = static_cast<u64>(a);
        digits = std::to_string(whole / ten + (drop > 0 && whole % ten >= ten / 2));
        exp = static_cast<int>(digits.size()) - 1 + drop;
    } else {
        char buf[64];
        const auto r = std::to_chars(buf, buf + sizeof buf, a, std::chars_format::scientific);
        const char* e = buf;
        for (; *e != 'e'; ++e)
            if (*e != '.') digits += *e;
        std::from_chars(e + 1 + (e[1] == '+'), r.ptr, exp);
    }
    int point = exp + 1;                 // how many of them stand before the point
    const int keep = point + kDecimals;  // ...and how many are kept
    if (keep < static_cast<int>(digits.size())) {
        bool up = false;
        if (keep >= 0) {
            const usize next = static_cast<usize>(keep);
            up = digits[next] > '5' || (digits[next] == '5' && next + 1 < digits.size());
            if (digits[next] == '5' && next + 1 == digits.size()) {
                // Half, as it is written: is it more, or less, or half to the bit? (A double has 1074 digits behind the point.)
                char exact[1500];
                std::snprintf(exact, sizeof exact, "%.1100f", a);
                std::string all;
                for (const char* p = exact; *p; ++p)
                    if (*p != '.') all += *p;
                all.erase(0, all.find_first_not_of('0'));
                const int more = all.compare(0, digits.size(), digits);
                if (next == 0)
                    up = false;  // (5.0E-16, the one number of which it is the first digit: the JDK makes nought of it)
                else if (more == 0 && all.find_first_not_of('0', digits.size()) == std::string::npos)
                    up = (digits[next - 1] - '0') % 2 != 0;
                else
                    up = more >= 0;
            }
        }
        digits.resize(static_cast<usize>(std::max(keep, 0)));
        if (up) {
            usize i = digits.size();
            while (i > 0 && digits[i - 1] == '9') digits[--i] = '0';
            if (i > 0)
                ++digits[i - 1];
            else
                digits.insert(digits.begin(), '1'), ++point;
        }
    }
    while (!digits.empty() && digits.back() == '0') digits.pop_back();
    if (digits.empty()) return out + "0";
    const usize before = static_cast<usize>(std::max(point, 0));
    out.append(digits, 0, before);
    if (digits.size() < before) out.append(before - digits.size(), '0');
    if (digits.size() > before) {
        out += '.';
        if (point < 0) out.append(static_cast<usize>(-point), '0');
        out.append(digits, before);
    }
    return out;
}

}  // namespace base
