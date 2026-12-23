// SPDX-License-Identifier: GPL-3.0-or-later
// Of a vex what needs no game (mob_vex.cpp does it): how it steers (Vex.VexMoveControl.tick, 26.3) and how it withers (Vex.tick).
#pragma once

#include <cmath>

#include "base/types.hpp"
#include "phys/mth.hpp"

namespace server::vexes {

// One that is at `pos` and wants to be at `wanted`, at `speed`: what it makes of its velocity. False: it is there - nearer to it
// than it is large (`size`: AABB.getSize, the mean of its three sides) - and goes half as fast.
inline bool steer(const double pos[3], const double wanted[3], double speed, double size, double vel[3]) {
    const double delta[3] = {wanted[0] - pos[0], wanted[1] - pos[1], wanted[2] - pos[2]};
    const double length = std::sqrt(delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]);
    if (length < size) {
        for (u32 a = 0; a < 3; ++a) vel[a] = vel[a] * 0.5;
        return false;
    }
    const double by = speed * 0.05 / length;
    for (u32 a = 0; a < 3; ++a) vel[a] = vel[a] + delta[a] * by;
    return true;
}

// "-((float) Mth.atan2(x, z)) * 57.295776f": the way (x, z), as a yaw - whom it is after, or else where it goes.
inline float towards(double x, double z) { return -static_cast<float>(phys::mth_atan2(x, z)) * 57.295776f; }

// "if (hasLimitedLife && --limitedLifeTicks <= 0) { limitedLifeTicks = 20; hurt(...) }". True: it is hurt.
inline bool withers(bool limited, i32& life) {
    if (!limited) return false;
    life = java_sub(life, 1);
    if (life > 0) return false;
    life = 20;
    return true;
}

}  // namespace server::vexes
