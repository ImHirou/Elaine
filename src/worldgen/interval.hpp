// SPDX-License-Identifier: GPL-3.0-or-later
// What a density function can come to, by vanilla's own reckoning (net.minecraft.util.Interval of the 26.3 jar): the range that
// each has of those it is made of. It is no bound - a noise's is six of its deviations, and a noise goes beyond them -, but it
// decides what is compiled: a `min` whose two sides do not meet is one of them (compile.cpp). So this is vanilla's arithmetic,
// float for float and in its order, and no better one.
//
// Vanilla ends some of these with an exception, and with it the start of a server that has such a function: `threw` says which.
#pragma once

#include <limits>
#include <span>
#include <string>

#include "base/types.hpp"

namespace worldgen {

struct Interval {
    float min, max;

    // Interval.NaI: "not an interval". (Vanilla asks for the one object; no other has a NaN in it.)
    static constexpr Interval none() {
        return {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()};
    }
    static constexpr Interval infinite() {
        return {-std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity()};
    }
    constexpr bool is_none() const { return min != min; }
    constexpr bool contains(float v) const { return !(v < min) && !(v > max); }
};

// The static methods of Interval, for one function that is being compiled. `threw`: what the first of them that ends in an
// exception says; from then on what they answer means nothing.
class Intervals {
  public:
    std::string threw;

    Interval of(float min, float max);
    Interval of_exact(float value) { return of(value, value); }
    Interval of_symmetric(float range) { return of(-range, range); }
    Interval encapsulating(std::span<const Interval> all);
    Interval encapsulating(float first, float second);

    Interval add(Interval a, Interval b);
    Interval sub(Interval a, Interval b);
    Interval mul(Interval a, Interval b);
    Interval div(Interval a, Interval b) { return mul(a, reciprocal(b)); }
    Interval min(Interval a, Interval b);
    Interval max(Interval a, Interval b);
    Interval reciprocal(Interval of);
    Interval clamp(Interval of, float min, float max);
    Interval abs(Interval of);
    Interval square(Interval of);
    Interval pow(Interval base, Interval exponent);
    Interval log(Interval of);
    Interval sign(Interval of);
    Interval lerp(Interval alpha, Interval first, Interval second);
    // mapMonotonic: of a function that keeps the order of numbers, or turns it about.
    template <class F>
    Interval map_monotonic(Interval of, F&& f) {
        if (of.is_none()) return Interval::none();
        return mapped(f(of.min), f(of.max));
    }

  private:
    Interval mapped(float min, float max);
    Interval encapsulating(Interval first, float second);
    Interval pow(float base, Interval exponent);
    Interval pow_positive_base(float base, Interval exponent);
    Interval pow_infinite_exponent(float base, Interval exponent);
    Interval pow_negative_base(float base, Interval exponent);
    Interval pow_zero_base(Interval exponent);
    Interval lerp(Interval alpha, float first, float second);
    Interval end(std::string what);
};

}  // namespace worldgen
