// SPDX-License-Identifier: GPL-3.0-or-later
// java.lang.Math.clamp of floats and doubles, which 26.4 holds its numbers by where it had Mth.clamp.
#pragma once

#include <concepts>

namespace base {

// "Math.min(max, Math.max(value, min))": what is no number stays none, and of two noughts the one without a sign is the greater -
// so that a -0.0 which a tag, a packet or a command says is 0.0 where nought is the least. (Mth.clamp left it as it was:
// "value < min ? min : Math.min(value, max)".) Java throws where min is more than max; nobody here asks with such.
template <std::floating_point T>
constexpr T java_clamp(T value, T min, T max) {
    return value <= min ? min : value > max ? max : value;
}

}  // namespace base
