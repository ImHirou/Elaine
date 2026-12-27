// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/interval.hpp"

#include <array>
#include <cmath>
#include <cstdio>

#include "worldgen/jmath.hpp"
#include "worldgen/mth.hpp"

namespace worldgen {

namespace {

constexpr float kEndless = std::numeric_limits<float>::infinity();

// Interval.mulBound: nothing times what has no end is nothing.
float mul_bound(float left, float right) { return left == 0.0f || right == 0.0f ? 0.0f : left * right; }

std::string shown(float v) {
    char text[32];
    std::snprintf(text, sizeof text, "%g", static_cast<double>(v));
    return text;
}

}  // namespace

Interval Intervals::end(std::string what) {
    if (threw.empty()) threw = std::move(what);
    return Interval::none();
}

Interval Intervals::of(float min, float max) {
    if (max < min) return end("max (" + shown(max) + ") < min (" + shown(min) + ")");
    if (min != min || max != max)
        return end("Bounds cannot include NaN [" + shown(min) + "; " + shown(max) + "]: use Interval.NaI explicitly");
    return {min, max};
}

Interval Intervals::encapsulating(std::span<const Interval> all) {
    float min = kEndless, max = -kEndless;
    for (const Interval& one : all) {
        if (one.is_none()) continue;
        min = java_min(one.min, min);
        max = java_max(one.max, max);
    }
    return max < min ? Interval::none() : of(min, max);
}
Interval Intervals::encapsulating(float first, float second) {
    const bool no_first = first != first, no_second = second != second;
    if (no_first && no_second) return Interval::none();
    if (no_first) return of_exact(second);
    if (no_second) return of_exact(first);
    return of(java_min(first, second), java_max(first, second));
}
Interval Intervals::encapsulating(Interval first, float second) {
    if (second != second) return first;
    if (first.is_none()) return of_exact(second);
    return of(java_min(first.min, second), java_max(first.max, second));
}

Interval Intervals::add(Interval a, Interval b) {
    const float min = a.min + b.min, max = a.max + b.max;
    return min != min || max != max ? Interval::none() : of(min, max);
}
Interval Intervals::sub(Interval a, Interval b) {
    const float min = a.min - b.max, max = a.max - b.min;
    return min != min || max != max ? Interval::none() : of(min, max);
}
Interval Intervals::mul(Interval a, Interval b) {
    if (a.is_none() || b.is_none()) return Interval::none();
    const float min_min = mul_bound(a.min, b.min), min_max = mul_bound(a.min, b.max);
    const float max_min = mul_bound(a.max, b.min), max_max = mul_bound(a.max, b.max);
    return of(java_min(java_min(min_min, min_max), java_min(max_min, max_max)),
              java_max(java_max(min_min, min_max), java_max(max_min, max_max)));
}
Interval Intervals::reciprocal(Interval input) {
    if (input.is_none() || (input.min == 0.0f && input.max == 0.0f)) return Interval::none();
    if (!input.contains(0.0f)) return of(1.0f / input.max, 1.0f / input.min);
    if (input.max == 0.0f) return of(-kEndless, 1.0f / input.min);
    if (input.min == 0.0f) return of(1.0f / input.max, kEndless);
    return Interval::infinite();
}
Interval Intervals::min(Interval a, Interval b) {
    if (a.is_none() || b.is_none()) return Interval::none();
    return of(java_min(a.min, b.min), java_min(a.max, b.max));
}
Interval Intervals::max(Interval a, Interval b) {
    if (a.is_none() || b.is_none()) return Interval::none();
    return of(java_max(a.min, b.min), java_max(a.max, b.max));
}
Interval Intervals::clamp(Interval input, float min, float max) {
    if (min > max) return end("min (" + shown(min) + ") > max (" + shown(max) + ")");
    if (input.is_none()) return Interval::none();
    if (input.min >= max) return of(max, max);
    if (input.max <= min) return of(min, min);
    return of(java_max(input.min, min), java_min(input.max, max));
}
Interval Intervals::abs(Interval input) {
    if (input.is_none()) return Interval::none();
    const float a = std::fabs(input.min), b = std::fabs(input.max), most = java_max(a, b);
    return of(input.contains(0.0f) ? 0.0f : java_min(a, b), most);
}
Interval Intervals::square(Interval input) {
    if (input.is_none()) return Interval::none();
    const float a = input.min * input.min, b = input.max * input.max, most = java_max(a, b);
    return of(input.contains(0.0f) ? 0.0f : java_min(a, b), most);
}

Interval Intervals::pow(Interval base, Interval exponent) {
    if (base.is_none() || exponent.is_none()) return Interval::none();
    if (base.min == base.max) return pow(base.min, exponent);
    const auto both = [&](Interval a, Interval b) { return encapsulating(std::span<const Interval>(std::array{a, b})); };
    const Interval at_min = pow(base.min, exponent), at_max = pow(base.max, exponent);
    Interval result = both(at_min, at_max);
    if (base.contains(0.0f)) {
        if (base.max > 0.0f) result = both(result, pow(0.0f, exponent));
        if (base.min < 0.0f) result = both(result, pow(-0.0f, exponent));
    }
    return result;
}
Interval Intervals::pow(float base, Interval exponent) {
    if (base != base || exponent.is_none()) return Interval::none();
    if (exponent.min == exponent.max) {
        const float value = jmath::powf(static_cast<double>(base), static_cast<double>(exponent.min));
        return value != value ? Interval::none() : of_exact(value);
    }
    if (base == 0.0f) return mul(pow_zero_base(exponent), of_exact(std::copysign(1.0f, base)));
    if (base == 1.0f) return of_exact(1.0f);
    return base > 0.0f ? pow_positive_base(base, exponent) : pow_negative_base(base, exponent);
}
Interval Intervals::pow_positive_base(float base, Interval exponent) {
    if (!std::isfinite(exponent.min) || !std::isfinite(exponent.max)) return pow_infinite_exponent(base, exponent);
    const double b = static_cast<double>(base);
    return encapsulating(jmath::powf(b, static_cast<double>(exponent.min)), jmath::powf(b, static_cast<double>(exponent.max)));
}
Interval Intervals::pow_zero_base(Interval exponent) {
    if (exponent.contains(0.0f)) {
        if (exponent.max == 0.0f) return of(1.0f, kEndless);
        if (exponent.min == 0.0f) return of(0.0f, 1.0f);
        return of(0.0f, kEndless);
    }
    return of_exact(exponent.max < 0.0f ? kEndless : 0.0f);
}
Interval Intervals::pow_infinite_exponent(float base, Interval exponent) {
    const bool no_least = std::isinf(exponent.min), no_most = std::isinf(exponent.max);
    if (no_least && no_most) return of(0.0f, kEndless);
    const float at_end = jmath::powf(static_cast<double>(base),
                                     static_cast<double>(no_least ? exponent.max : exponent.min));  // (the one there is)
    return no_least == (base < 1.0f) ? of(at_end, kEndless) : of(0.0f, at_end);
}
Interval Intervals::pow_negative_base(float base, Interval exponent) {
    const double b = static_cast<double>(base);
    const float least = static_cast<float>(std::ceil(static_cast<double>(exponent.min))),
                most = static_cast<float>(std::floor(static_cast<double>(exponent.max)));
    if (most < least) return Interval::none();
    const float at_least = jmath::powf(b, static_cast<double>(least)), at_most = jmath::powf(b, static_cast<double>(most));
    Interval result = encapsulating(at_least, at_most);
    if (std::isinf(least))
        result = encapsulating(result, -at_least);
    else if (least + 1.0f < most)
        result = encapsulating(result, jmath::powf(b, static_cast<double>(least + 1.0f)));
    if (std::isinf(most))
        result = encapsulating(result, -at_most);
    else if (most - 1.0f > least)
        result = encapsulating(result, jmath::powf(b, static_cast<double>(most - 1.0f)));
    return result;
}

Interval Intervals::log(Interval input) {
    if (input.max < 0.0f) return Interval::none();
    return map_monotonic(max(input, of_exact(0.0f)), [](float x) { return jmath::logf(static_cast<double>(x)); });
}
Interval Intervals::mapped(float min, float max) {
    if (min != min || max != max) return end("Monotonic operator should not produce NaN");
    return of(java_min(min, max), java_max(min, max));
}

Interval Intervals::lerp(Interval alpha, Interval first, Interval second) {
    if (alpha.is_none() || first.is_none() || second.is_none()) return Interval::none();
    const Interval all[4] = {lerp(alpha, first.min, second.min), lerp(alpha, first.max, second.min),
                             lerp(alpha, first.min, second.max), lerp(alpha, first.max, second.max)};
    return encapsulating(all);
}
Interval Intervals::lerp(Interval alpha, float first, float second) {
    // (lerpFiniteBounds, lerpInfiniteBounds)
    if (std::isfinite(first) && std::isfinite(second)) {
        const auto bound = [&](float a) { return first + mul_bound(a, second - first); };
        return encapsulating(bound(alpha.min), bound(alpha.max));
    }
    if (first == second) return of_exact(first);
    const auto bound = [&](float a) {
        const float of_first = mul_bound(1.0f - a, first), of_second = mul_bound(a, second);
        if (!std::isinf(of_first) || !std::isinf(of_second)) return of_first + of_second;
        if (a <= 0.0f) return second > first ? -kEndless : kEndless;
        if (a >= 1.0f) return second > first ? kEndless : -kEndless;
        return std::numeric_limits<float>::quiet_NaN();
    };
    const float at_min = bound(alpha.min), at_max = bound(alpha.max);
    return at_min != at_min || at_max != at_max ? Interval::none() : encapsulating(at_min, at_max);
}

Interval Intervals::sign(Interval input) {
    if (input.is_none()) return Interval::none();
    if (input.min == input.max) return of_exact(java_signum(input.min));
    if (input.contains(0.0f)) return of(input.min == 0.0f ? 0.0f : -1.0f, input.min != 0.0f && input.max == 0.0f ? 0.0f : 1.0f);
    return of_exact(input.min > 0.0f ? 1.0f : -1.0f);
}

}  // namespace worldgen
