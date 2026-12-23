// SPDX-License-Identifier: GPL-3.0-or-later
// RandomSource, as whoever owns the generator hands it in: what draws in src/ai is handed its draws, and knows no game.
#pragma once

#include "base/types.hpp"

namespace ai {

struct Random {
    void* rng = nullptr;
    u32 (*next_int)(void* rng, u32 bound) = nullptr;
    float (*next_float)(void* rng) = nullptr;
    double (*next_double)(void* rng) = nullptr;
    u32 int_below(u32 bound) const { return next_int(rng, bound); }
};

}  // namespace ai
