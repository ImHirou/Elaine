// SPDX-License-Identifier: GPL-3.0-or-later
// Of an evoker's fangs what needs no game: where a spell puts them (Evoker.EvokerAttackSpellGoal.performSpellCasting, 26.3), and
// what one of them does in which of its ticks (EvokerFangs.tick). mob_evoker.cpp and evoker_fangs.cpp do it.
#pragma once

#include <algorithm>

#include "base/types.hpp"
#include "phys/mth.hpp"

namespace server::fangs {

struct Place {
    double x, z;
    float angle;  // the way it is turned, in radians
    i32 delay;    // ...and in how many ticks it is there
};
inline constexpr u32 kMost = 16;  // of a line; two rings are thirteen

// From an evoker at `from` at one that is at `to`: how many, into `out`, in the order they are made. Within three blocks two
// rings about itself - five at a block and a half, at once, and eight at two and a half, three ticks later and two fifths of a
// turn on -, else a line, each a block and a quarter and a tick behind the last.
inline u32 laid(const double from[3], const double to[3], Place out[kMost]) {
    constexpr float kPi = 3.1415927f;  // (float) Math.PI
    const float towards = static_cast<float>(phys::mth_atan2(to[2] - from[2], to[0] - from[0]));
    u32 n = 0;
    const auto at = [&](float angle, double reach, i32 delay) {
        const double way = static_cast<double>(angle);
        out[n++] = {from[0] + static_cast<double>(phys::mth_cos(way)) * reach,
                    from[2] + static_cast<double>(phys::mth_sin(way)) * reach, angle, delay};
    };
    const double dx = from[0] - to[0], dy = from[1] - to[1], dz = from[2] - to[2];
    if (dx * dx + dy * dy + dz * dz < 9.0) {
        for (i32 i = 0; i < 5; ++i) at(towards + static_cast<float>(i) * kPi * 0.4f, 1.5, 0);
        for (i32 i = 0; i < 8; ++i) at(towards + static_cast<float>(i) * kPi * 2.0f / 8.0f + 1.2566371f, 2.5, 3);
    } else {
        for (i32 i = 0; i < 16; ++i) at(towards, 1.25 * static_cast<double>(i + 1), i);
    }
    return n;
}

struct Life {
    i32 warmup = 0;     // warmupDelayTicks: until they are there - and, below nought, for how long they have been
    i32 left = 22;      // lifeTicks: how much longer they are, once they are
    bool told = false;  // sentSpikeEvent
};
// What a tick of one brings, in this order: it bites (dealDamageTo), it is told to come out (event 4), it is gone.
inline constexpr u8 kBites = 1, kComesOut = 2, kGone = 4;

inline u8 tick(Life& f) {
    f.warmup = java_sub(f.warmup, 1);
    if (f.warmup >= 0) return 0;
    u8 does = f.warmup == -8 ? kBites : 0;
    if (!f.told) f.told = true, does |= kComesOut;
    f.left = java_sub(f.left, 1);
    if (f.left < 0) does |= kGone;
    return does;
}

}  // namespace server::fangs
